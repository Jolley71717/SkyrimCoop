#include "game/Crossings.h"

#include "ActionLog.h"
#include "Config.h"
#include "Text.h"
#include "game/Apocrypha.h"
#include "game/Bring.h"
#include "game/CrossingRules.h"
#include "game/Followers.h"
#include "game/GoTo.h"
#include "game/LocalPlayer.h"
#include "game/MapShare.h"
#include "game/Menu.h"
#include "game/PexRead.h"
#include "game/QuestFlags.h"
#include "game/QuestSync.h"
#include "game/RemotePlayers.h"
#include "game/WorldObjects.h"
#include "net/Session.h"

#undef GetObject  // the Windows headers' macro over the script engine's own name

#include <atomic>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace Crossings
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using namespace std::chrono_literals;
		using namespace CrossingRules;
		using VM = RE::BSScript::Internal::VirtualMachine;

		constexpr RE::FormID PLAYER_REF = 0x14;
		constexpr auto       LOOK_EVERY = 1s;
		constexpr auto       RUN_AFTER = 1s;        // the stage's own fragment first
		constexpr auto       RUN_MOST = 60s;        // a run not heard to end is taken to have
		constexpr auto       FOLLOW_WITHIN = 120s;  // our player's followers come to them once they have arrived
		constexpr auto       ASK_HOME_EVERY = 300s;
		constexpr auto       SHUT_IN_AGAIN = 60s;
		constexpr auto       OLDER_AFTER = 5s;      // after a load, or once in a session
		constexpr std::size_t MOST_LATER = 32;
		constexpr std::size_t MOST_STACKS = 16;

		struct Later  // who was in a fight as a run would have moved them
		{
			std::uint32_t who = 0;
			std::uint32_t to = 0;
		};

		std::mutex                    lock;  // these, for the script engine's threads
		Book                          book;
		std::vector<Later>            later;
		std::map<std::uint32_t, Spot> stacks;  // that moved our player, and from where

		// What a quest's scripts were found to hold, by the reading thread.
		struct Found
		{
			std::string script;
			Shape       shape;
		};
		struct Reads
		{
			std::mutex                                 lock;
			std::map<std::uint32_t, std::size_t>       left;  // files to come
			std::map<std::uint32_t, std::vector<Found>> found;
		};
		const auto                                  reads = std::make_shared<Reads>();
		std::set<std::uint32_t>                     asked;   // of this world: read, or being read
		std::map<std::uint32_t, std::vector<Found>> known;   // read whole

		struct Offered
		{
			std::uint32_t     by = 0;    // the friend who set the stage
			Spot              ours;      // where our player stood then
			Clock::time_point since{};
		};
		std::map<std::uint32_t, Offered> offers;
		std::set<std::uint32_t>          told;  // that our player may go there
		std::uint32_t                    toldHome = 0;
		Leavings                         leavings;

		struct Run
		{
			std::uint32_t     quest = 0;
			std::uint16_t     stage = 0;
			Clock::time_point since{};
		};
		std::optional<Run>               running;
		std::atomic<std::uint64_t>       ended{ 0 };  // the number of the last run that ended
		std::uint64_t                    runs = 0;
		std::map<std::uint32_t, Clock::time_point> madeAt;

		std::optional<Clock::time_point> carrierGone;  // whoever sails home has been missing since
		std::optional<Clock::time_point> askedHome;
		std::vector<RE::ObjectRefHandle> following;
		Place                            followTo;
		Clock::time_point                followUntil{};

		std::optional<Clock::time_point> outSince;  // our player is where followers left behind can come to them

		std::optional<Clock::time_point> fightSince;
		std::optional<Clock::time_point> heldSince;
		Clock::time_point                lastLook{};
		std::optional<Clock::time_point> olderAt;
		bool                             inSession = false;
		Place                            shutIn;  // the last place looked at in which nothing here leads home
		bool                             noWayOut = false;  // ... and it has none
		Clock::time_point                shutInAt{};        // ... and every quest was read for it
		bool                             wanted = false;
		std::uint32_t                    openQuest = 0;
		Open                             open;
		std::string                      last = "none";

		void Show(const std::string& a_text) { RE::SendHUDMessage::ShowHUDMessage(a_text.c_str()); }

		Spot SpotOf(const RE::TESObjectREFR* a_ref)
		{
			if (!a_ref) {
				return {};
			}
			const auto at = a_ref->GetPosition();
			return { GoTo::PlaceOf(a_ref), at.x, at.y, at.z, a_ref->GetAngleZ() };
		}

		Spot SpotOfState(const Protocol::PlayerState& a_state)
		{
			return { { .cell = a_state.cell, .world = a_state.worldspace }, a_state.x, a_state.y, a_state.z, a_state.heading };
		}

		bool Has(const Place& a_place)
		{
			if (a_place.cell != 0) {
				const auto cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(a_place.cell);
				return cell && cell->IsInteriorCell();
			}
			return RE::TESForm::LookupByID<RE::TESWorldSpace>(a_place.world) != nullptr;
		}

		std::string PlaceName(const Place& a_place)
		{
			const auto  cell = a_place.cell != 0 ? RE::TESForm::LookupByID<RE::TESObjectCELL>(a_place.cell) : nullptr;
			const auto  world = a_place.cell == 0 ? RE::TESForm::LookupByID<RE::TESWorldSpace>(a_place.world) : nullptr;
			const char* name = cell ? cell->GetFullName() : world ? world->GetFullName() : nullptr;
			return name && *name ? name : Text::Get("crossing.somewhere");
		}

		std::string EditorId(const RE::TESQuest* a_quest)
		{
			const auto name = a_quest ? a_quest->GetFormEditorID() : nullptr;
			return name ? name : "";
		}

		bool Done(const RE::TESQuest* a_quest, std::uint16_t a_stage) { return QuestSync::DidStage(EditorId(a_quest), a_stage); }

		// ---- what a quest's scripts hold ----

		// Its own scripts that may hold such a function; its fragments' file holds none.
		std::vector<std::string> ScriptsOf(const RE::TESQuest* a_quest)
		{
			std::vector<std::string> out;
			const auto               vm = VM::GetSingleton();
			const auto               policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto               handle = policy ? policy->GetHandleForObject(a_quest->GetFormType(), a_quest) : 0;
			if (!policy || handle == policy->EmptyHandle()) {
				return out;
			}
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			if (const auto it = vm->attachedScripts.find(handle); it != vm->attachedScripts.end()) {
				for (const auto& script : it->second) {
					const auto object = script.get();
					const auto type = object ? object->GetTypeInfo() : nullptr;
					if (type && type->GetName() && !PexRead::Starts(type->GetName(), "QF_") && !PexRead::Lowered(type->GetName()).contains("_qf_")) {
						out.emplace_back(type->GetName());
					}
				}
			}
			return out;
		}

		void Read(const RE::TESQuest* a_quest)
		{
			const auto id = a_quest->GetFormID();
			if (asked.contains(id)) {
				return;
			}
			auto scripts = ScriptsOf(a_quest);
			if (scripts.empty() && !QuestFlags::Runs(*a_quest)) {
				return;  // none attached yet, as far as anybody can tell: asked again, never taken for a quest that holds nothing
			}
			asked.insert(id);
			{
				std::scoped_lock guard{ reads->lock };
				reads->left[id] = scripts.size();
				reads->found[id].clear();
			}
			WorldObjects::ReadScripts(std::move(scripts), [id, of = reads](const std::string& a_type, const PexRead::Script* a_script, double) {
				auto             shapes = a_script ? ShapesOf(*a_script) : std::vector<Shape>{};
				std::scoped_lock guard{ of->lock };
				for (auto& shape : shapes) {
					of->found[id].push_back({ a_type, std::move(shape) });
				}
				if (auto& left = of->left[id]; left != 0) {
					--left;
				}
			});
		}

		// The reference one of a quest's script's variables holds, itself or by an alias.
		RE::TESObjectREFR* Held(const RE::TESQuest* a_quest, const std::string& a_script, const std::string& a_variable)
		{
			const auto vm = VM::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto handle = policy ? policy->GetHandleForObject(a_quest->GetFormType(), a_quest) : 0;
			RE::BSTSmartPointer<RE::BSScript::Object> object;
			if (!policy || handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, a_script.c_str(), object) || !object) {
				return nullptr;
			}
			const auto held = object->GetVariable(RE::BSFixedString{ a_variable.c_str() });
			const auto holds = held && held->IsObject() ? held->GetObject() : nullptr;
			if (!holds) {
				return nullptr;
			}
			if (policy->HandleIsType(RE::BGSRefAlias::VMTYPEID, holds->GetHandle())) {
				const auto alias = static_cast<RE::BGSBaseAlias*>(policy->GetObjectForHandle(RE::BGSRefAlias::VMTYPEID, holds->GetHandle()));
				return alias ? static_cast<RE::BGSRefAlias*>(alias)->GetReference() : nullptr;
			}
			return held->Unpack<RE::TESObjectREFR*>();
		}

		void Learn(const RE::TESQuest* a_quest)
		{
			const auto       id = a_quest->GetFormID();
			const auto&      found = known[id];
			std::vector<Leg> legs;
			for (const auto& one : found) {
				Leg leg{ .stage = one.shape.stage, .function = one.shape.function };
				if (const auto marker = Held(a_quest, one.script, one.shape.marker)) {
					leg.marker = marker->GetFormID();
					leg.at = SpotOf(marker);
					leg.away = leg.at.Known() && GoTo::ShutIn(leg.at.place);
				}
				if (std::ranges::find(legs, leg.stage, &Leg::stage) == legs.end()) {
					legs.push_back(std::move(leg));
				}
			}
			std::ranges::sort(legs, {}, &Leg::stage);
			// The sign of a world that got its stages from an older version: all that the function switches off is there, and on. Who sailed
			// themself and is home again has the ship back, but not the rest of it. (What it switches on says nothing: Japhet's Folly is on from the start.)
			const bool                        shared = !legs.empty() && QuestFlags::Runs(*a_quest) && QuestSync::SharesQuest(id);
			std::map<std::uint16_t, std::pair<bool, bool>> state;  // done, all still on
			for (const auto& one : shared ? found : std::vector<Found>{}) {
				bool left = !one.shape.takesOff.empty();
				for (const auto& what : one.shape.takesOff) {
					const auto ref = left ? Held(a_quest, one.script, what) : nullptr;
					left = ref && !ref->IsDisabled();
				}
				state[one.shape.stage] = { Done(a_quest, one.shape.stage), left };
			}
			std::lock_guard guard{ lock };
			book.Learned(id, legs);
			if (shared) {
				book.Older(id, [&](std::uint16_t a_stage) { return state[a_stage].first; }, [&](std::uint16_t a_stage) { return state[a_stage].second; });
			}
			for (const auto& leg : legs) {
				logs::info("Crossings: {}: {} takes its player to {:08X}/{:08X} at stage {}{}", EditorId(a_quest), leg.function, leg.at.place.cell, leg.at.place.world, leg.stage,
					leg.away ? ", with no way out" : "");
			}
		}

		void TakeReads()
		{
			std::vector<std::uint32_t> whole;
			{
				std::scoped_lock guard{ reads->lock };
				for (auto it = reads->left.begin(); it != reads->left.end();) {
					if (it->second != 0) {
						++it;
						continue;
					}
					known[it->first] = std::move(reads->found[it->first]);
					reads->found.erase(it->first);
					whole.push_back(it->first);
					it = reads->left.erase(it);
				}
			}
			for (const auto id : whole) {
				if (const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(id)) {
					Learn(quest);
				}
				if (known[id].empty() && !LandingOf(EditorId(RE::TESForm::LookupByID<RE::TESQuest>(id)))) {
					offers.erase(id);
					madeAt.erase(id);
				}
			}
		}

		// Every quest that runs here, or (a_shutIn) every one there is.
		void ReadAll(bool a_shutIn)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return;
			}
			for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
				if (!quest || !MustRead(QuestFlags::Runs(*quest), a_shutIn)) {
					continue;
				}
				if (known.contains(quest->GetFormID())) {
					if (!known[quest->GetFormID()].empty()) {
						Learn(quest);
					}
				} else {
					Read(quest);
				}
			}
		}

		// ---- the run for the world ----

		class AfterRun final : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit AfterRun(std::uint64_t a_number) : number(a_number) {}
			void operator()(RE::BSScript::Variable) override { ended = number; }
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::uint64_t number;
		};

		void RunOwed(Clock::time_point a_now)
		{
			if (running) {
				if (ended != runs && a_now - running->since < RUN_MOST) {
					return;
				}
				logs::info("Crossings: {:08X} stage {}: the world's part {}", running->quest, running->stage, ended == runs ? "is done" : "was not heard to end");
				std::lock_guard guard{ lock };
				book.Ran(running->quest, running->stage);
				running.reset();
			}
			std::optional<std::pair<std::uint32_t, Leg>> next;
			{
				std::lock_guard guard{ lock };
				next = book.Next();
			}
			if (!next) {
				return;
			}
			const auto& [id, leg] = *next;
			const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(id);
			if (!quest) {
				return;
			}
			if (const auto it = madeAt.find(id); it != madeAt.end() && a_now - it->second < RUN_AFTER) {
				return;
			}
			if (!known.contains(id)) {
				Read(quest);
				return;
			}
			const auto& found = known[id];
			const auto  one = std::ranges::find_if(found, [&](const Found& a_one) { return a_one.shape.stage == leg.stage; });
			if (one == found.end() || !QuestFlags::Runs(*quest)) {  // over: its aliases hold nothing to switch any more
				logs::info("Crossings: {} stage {}: the quest is over here, so the world's part is left out", EditorId(quest), leg.stage);
				std::lock_guard guard{ lock };
				book.Ran(id, leg.stage);
				return;
			}
			const auto vm = VM::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto handle = policy ? policy->GetHandleForObject(quest->GetFormType(), quest) : 0;
			if (!policy || handle == policy->EmptyHandle()) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> then{ new AfterRun(++runs) };
			if (vm->DispatchMethodCall2(handle, RE::BSFixedString{ one->script.c_str() }, RE::BSFixedString{ leg.function.c_str() }, RE::MakeFunctionArguments(), then)) {
				running = Run{ id, leg.stage, a_now };
				last = std::format("{} {} run for the world", EditorId(quest), leg.function);
				logs::info("Crossings: {} stage {} is a friend's: {} runs here for the world, our player left where they are", EditorId(quest), leg.stage, leg.function);
			}
		}

		void MoveLater()
		{
			std::vector<Later> all;
			{
				std::lock_guard guard{ lock };
				all = later;
			}
			for (const auto& one : all) {
				const auto who = RE::TESForm::LookupByID<RE::Actor>(one.who);
				const auto to = RE::TESForm::LookupByID<RE::TESObjectREFR>(one.to);
				if (who && to && !who->IsDead() && who->IsInCombat()) {
					continue;
				}
				if (who && to && !who->IsDead()) {
					ActionLog::Did("move to a reference", who);
					who->MoveTo(to);
					logs::info("Crossings: {:08X}'s fight is over: moved where the quest wants them", one.who);
				}
				std::lock_guard guard{ lock };
				std::erase_if(later, [&](const Later& a_one) { return a_one.who == one.who; });
			}
		}

		// ---- our player ----

		std::optional<Spot> MarkerNow(const Leg* a_leg)
		{
			const auto marker = a_leg && a_leg->marker != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_leg->marker) : nullptr;
			return marker && !marker->IsDeleted() ? std::optional{ SpotOf(marker) } : std::nullopt;
		}

		// A place on our player's map with a way out: the last resort.
		std::optional<Spot> AnyPlace()
		{
			for (const auto id : MapShare::Places()) {
				const auto spot = SpotOf(RE::TESForm::LookupByID<RE::TESObjectREFR>(id));
				if (spot.Known() && !GoTo::ShutIn(spot.place)) {
					return spot;
				}
			}
			return std::nullopt;
		}

		bool EnemyNear(RE::PlayerCharacter* a_player)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			return lists && std::ranges::any_of(lists->highActorHandles, [&](const auto& a_handle) {
				const auto actor = a_handle.get();
				return actor && actor.get() != a_player && !actor->IsDead() && actor->IsInCombat() && actor->IsHostileToActor(a_player) &&
				       actor->GetPosition().GetDistance(a_player->GetPosition()) <= REACH;
			});
		}

		bool Waits(RE::Actor* a_actor)
		{
			const auto values = a_actor->AsActorValueOwner();
			return values && values->GetActorValue(RE::ActorValue::kWaitingForPlayer) != 0.0f;
		}

		// Our player's followers who are with them: in the same place, or in one that only leads back there.
		std::vector<RE::ObjectRefHandle> WithUs(const Place& a_place, bool a_home)
		{
			std::vector<RE::ObjectRefHandle> out;
			const auto                       lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				return out;
			}
			for (const auto handles : { &lists->highActorHandles, &lists->middleHighActorHandles, &lists->middleLowActorHandles, &lists->lowActorHandles }) {
				for (const auto& handle : *handles) {
					const auto actor = handle.get();
					if (actor && !actor->IsPlayerRef() && actor->IsPlayerTeammate() && !actor->IsDead() && !Followers::IsFriends(actor->GetFormID()) &&
						ComesAlong(a_home, Waits(actor.get())) &&
						GoTo::LeadsBackTo(GoTo::PlaceOf(actor.get()), a_place)) {
						out.push_back(actor->GetHandle());
					}
				}
			}
			return out;
		}

		BringRules::Answer HomeNow(RE::PlayerCharacter* a_player, const BringRules::State& a_state, Clock::time_point a_now)
		{
			const auto since = [&](const auto& a_since) { return a_since ? Seconds{ a_now - *a_since } : Seconds{ 0 }; };
			return Refuse(a_state, { .enemyNear = EnemyNear(a_player), .fight = since(fightSince), .held = since(heldSince) });
		}

		// Whether one whom the quest's way home takes along is there to be talked to (Now::carried).
		bool Carried(const RE::TESQuest* a_quest, const Leg* a_home, const Place& a_there)
		{
			const auto it = a_quest && a_home ? known.find(a_quest->GetFormID()) : known.end();
			return it != known.end() && std::ranges::any_of(it->second, [&](const Found& a_one) {
				return a_one.shape.stage == a_home->stage && std::ranges::any_of(a_one.shape.along, [&](const std::string& a_who) {
					const auto ref = Held(a_quest, a_one.script, a_who);
					const auto actor = ref ? ref->As<RE::Actor>() : nullptr;
					return actor && !actor->IsDead() && !actor->IsDisabled() && !actor->IsPlayerTeammate() && GoTo::LeadsBackTo(GoTo::PlaceOf(actor), a_there);
				});
			});
		}

		// Those of our player's followers who are by them now and were not told to wait: a move of the mod's leaves them here.
		void LeaveBehind()
		{
			std::set<std::uint32_t> who;
			for (const auto& handle : WithUs(GoTo::PlaceOf(RE::PlayerCharacter::GetSingleton()), false)) {
				if (const auto actor = handle.get(); actor && actor->Is3DLoaded()) {
					who.insert(actor->GetFormID());
				}
			}
			outSince.reset();
			if (!who.empty()) {
				logs::info("Crossings: {} followers of our player's stay behind", who.size());
				std::lock_guard guard{ lock };
				book.Leave(who);
			}
		}

		void Go(Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			std::optional<Crossing> one;
			{
				std::lock_guard guard{ lock };
				if (const auto it = book.Find(openQuest)) {
					one = *it;
				}
			}
			if (!player || !one || (!open.go && !open.leave)) {
				return;
			}
			const auto out = one->Out();
			const auto to = open.leave ? WayHome(*one, MarkerNow(one->Home()), AnyPlace(), Has) : MarkerNow(out).value_or(out ? out->at : Spot{});
			auto       state = Bring::Ours({ to ? to->place.cell : 0, to ? to->place.world : 0, to ? to->x : 0.0f, to ? to->y : 0.0f, to ? to->z : 0.0f, 0.0f });
			state.placeKnown = to && to->Known() && Has(to->place);
			const auto answer = open.leave ? HomeNow(player, state, a_now) : BringRules::Refuse(state);
			if (answer != BringRules::Answer::kCame) {
				last = std::format("refused ({})", BringRules::AnswerName(answer));
				logs::info("Crossings: our player stays where they are ({})", BringRules::AnswerName(answer));
				Show(Text::Format("crossing.cant", { { "why", Text::Get(BringRules::WhyText(answer)) } }));
				return;
			}
			const auto from = SpotOf(player);
			following = open.landing ? std::vector<RE::ObjectRefHandle>{} : WithUs(open.leave && out ? out->at.place : from.place, open.leave);
			followTo = to->place;
			followUntil = a_now + FOLLOW_WITHIN;
			if (open.go) {
				std::lock_guard guard{ lock };
				book.Went(one->quest, from);
			}
			if (open.go) {
				Apocrypha::BeforeMove();
			}
			if (open.landing) {
				LeaveBehind();
			}
			ActionLog::Did("move to a reference", player);
			Bring::MoveOurs(player, to->place.cell != 0 ? RE::TESForm::LookupByID<RE::TESObjectCELL>(to->place.cell) : nullptr,
				to->place.cell == 0 ? RE::TESForm::LookupByID<RE::TESWorldSpace>(to->place.world) : nullptr, { to->x, to->y, to->z }, to->heading);
			last = std::format("{} to {:08X}/{:08X} with {} followers", open.leave ? "home" : "there", to->place.cell, to->place.world, following.size());
			logs::info("Crossings: {:08X}: our player crosses: {}", one->quest, last);
			open = {};
			openQuest = 0;
			lastLook = a_now + 2s;  // the engine moves them at their next update
		}

		void Arrive(RE::PlayerCharacter* a_player, Clock::time_point a_now)
		{
			if (following.empty()) {
				return;
			}
			if (followUntil == Clock::time_point{}) {  // from a save made on the way
				followUntil = a_now + FOLLOW_WITHIN;
			}
			if (GoTo::PlaceOf(a_player) != followTo) {
				if (a_now > followUntil) {
					following.clear();
				}
				return;
			}
			for (const auto& handle : following) {
				if (const auto ref = handle.get(); ref && !ref->IsDead()) {
					ActionLog::Did("move to a reference", ref.get());
					ref->MoveTo(a_player);
				}
			}
			logs::info("Crossings: {} followers of our player's brought after them", following.size());
			following.clear();
		}

		// ---- the landings ----

		struct Ground  // a landing in this game
		{
			const Landing* landing = nullptr;
			std::uint32_t  quest = 0;
			std::uint32_t  marker = 0;
			Spot           at;

			[[nodiscard]] bool Holds(const Spot& a_spot) const
			{
				if (!a_spot.Known()) {
					return false;
				}
				const float x = a_spot.x - at.x, y = a_spot.y - at.y;
				return landing->within == 0.0f ? GoTo::LeadsBackTo(a_spot.place, at.place) : a_spot.place == at.place && x * x + y * y <= landing->within * landing->within;
			}
		};

		std::optional<Ground> GroundOf(const Landing& a_landing)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_landing.quest);
			const auto marker = data ? data->LookupForm<RE::TESObjectREFR>(a_landing.marker, a_landing.plugin) : nullptr;
			const auto at = SpotOf(marker);
			return quest && at.Known() ? std::optional{ Ground{ &a_landing, quest->GetFormID(), marker->GetFormID(), at } } : std::nullopt;
		}

		void Land(const Ground& a_ground)
		{
			std::lock_guard guard{ lock };
			if (const auto one = book.Find(a_ground.quest); !one || !one->Out()) {
				book.Land(a_ground.quest, a_ground.landing->stage, a_ground.marker, a_ground.at);
			}
		}

		void LookLandings(const Spot& a_here, const std::vector<RemotePlayers::Friend>& a_friends, std::map<std::uint32_t, Ground>& a_out)
		{
			for (const auto& landing : LANDINGS) {
				const auto ground = GroundOf(landing);
				const auto stages = ground ? QuestSync::StagesHere(landing.quest, landing.stage, landing.over) : std::nullopt;
				if (!stages) {
					continue;
				}
				a_out[ground->quest] = *ground;
				if (stages->first || offers.contains(ground->quest) || ground->Holds(a_here) ||
					(landing.within == 0.0f && std::ranges::any_of(a_friends, [&](const auto& a_one) { return a_one.state && ground->Holds(SpotOfState(*a_one.state)); }))) {
					Land(*ground);
				}
			}
		}

		// Followers who stayed behind come to our player, whichever way led out: the book, the portal, a friend, a load.
		void FetchLeft(RE::PlayerCharacter* a_player, const Spot& a_here, const std::map<std::uint32_t, Ground>& a_grounds, Clock::time_point a_now)
		{
			std::set<std::uint32_t> left;
			{
				std::lock_guard guard{ lock };
				left = book.LeftBehind();
			}
			if (left.empty() || !a_here.Known() || GoTo::ShutIn(a_here.place) ||
				std::ranges::any_of(a_grounds, [&](const auto& a_one) { return a_one.second.Holds(a_here); })) {
				outSince.reset();
				return;
			}
			outSince = outSince.value_or(a_now);
			const bool out = Seconds{ a_now - *outSince } >= CrossingRules::FETCH_AFTER;
			const bool free = BringRules::Refuse(Bring::Ours({ a_here.place.cell, a_here.place.world, a_here.x, a_here.y, a_here.z, 0.0f })) == BringRules::Answer::kCame;
			for (const auto id : left) {
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(id);
				const bool ours = actor && actor->IsPlayerTeammate() && !actor->IsDead() && !actor->IsDisabled() && !actor->IsDeleted();
				const auto what = CrossingRules::OfLeft({ .ours = ours,
					.friends = ours && Followers::IsFriends(id),
					.waits = ours && Waits(actor),
					.here = ours && actor->Is3DLoaded() && GoTo::PlaceOf(actor) == a_here.place,
					.out = out,
					.free = free });
				if (what == CrossingRules::Left::kKeep) {
					continue;
				}
				if (what == CrossingRules::Left::kFetch) {
					ActionLog::Did("move to a reference", actor);
					actor->MoveTo(a_player);
					logs::info("Crossings: {:08X}, who stayed behind, brought to our player", id);
				}
				std::lock_guard guard{ lock };
				book.Settled(id);
			}
		}

		void Look(RE::PlayerCharacter* a_player, Clock::time_point a_now)
		{
			const auto here = SpotOf(a_player);
			if (!here.Known()) {
				return;
			}
			const auto friends = Session::Now().welcomed ? RemotePlayers::Friends() : std::vector<RemotePlayers::Friend>{};
			for (const auto& one : friends) {
				if (one.state) {
					leavings.Look(one.id, SpotOfState(*one.state));
				}
			}
			std::map<std::uint32_t, Ground> grounds;
			LookLandings(here, friends, grounds);
			FetchLeft(a_player, here, grounds, a_now);
			std::map<std::uint32_t, Crossing> all;
			{
				std::lock_guard guard{ lock };
				all = book.All();
			}
			Open          next;
			std::uint32_t nextQuest = 0;
			bool          sailed = false;
			for (const auto& [id, one] : all) {
				const auto out = one.Out();
				if (!out) {
					continue;
				}
				const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(id);
				const auto home = one.Home();
				const auto ground = grounds.find(id);
				const auto landing = ground != grounds.end() ? ground->second.landing : nullptr;
				const auto there = [&](const Spot& a_spot) { return landing ? ground->second.Holds(a_spot) : a_spot.Known() && GoTo::LeadsBackTo(a_spot.place, out->at.place); };
				const auto who = std::ranges::find_if(friends, [&](const auto& a_one) { return a_one.state && there(SpotOfState(*a_one.state)); });
				bool carried = false;
				if (one.sailed && there(here)) {
					sailed = true;
					if (Carried(quest, home, out->at.place)) {
						carrierGone.reset();
					} else if (!carrierGone) {
						carrierGone = a_now;
					}
					carried = !carrierGone || a_now - *carrierGone < CARRIER_LATE;
				}
				const auto   stages = landing ? QuestSync::StagesHere(landing->quest, landing->stage, landing->over) : std::nullopt;
				const bool   runs = quest && QuestFlags::Runs(*quest);
				const LandNow landed{ .there = there(here),
					.groupThere = who != friends.end(),
					.offered = offers.contains(id),
					.reached = stages && (stages->first || stages->current >= landing->stage),
					.runs = runs,
					.over = stages && stages->second,
					.brought = one.back.Known() };
				const CrossingRules::Now now{ .there = there(here),
					.groupThere = who != friends.end(),
					.runs = runs,
					.homeDone = home && (home->part != Part::kNone || (quest && Done(quest, home->stage))),
					.carried = carried };
				if (landing ? MayLeave(*landing, landed) : MayLeave(one, now)) {
					next = { .leave = true, .place = PlaceName(out->at.place) };
					nextQuest = id;
					break;  // home before anything else
				}
				if ((nextQuest != 0 && (who == friends.end() || !next.who.empty())) || !(landing ? MayGo(*landing, landed) : MayGo(one, now))) {
					continue;
				}
				next = { .go = true, .place = PlaceName(out->at.place), .who = who != friends.end() ? who->name : std::string{} };
				if (landing) {
					next.landing = true;
					next.later = stages->current < landing->before;
					next.book = !landing->home;
				}
				nextQuest = id;
				if (told.contains(id) || who == friends.end()) {
					continue;
				}
				const auto offer = offers.find(id);
				// a landing is asked about wherever our player is: they could not have come along
				const bool near_ = offer != offers.end() && (landing || Near(offer->second.ours, leavings.Before(offer->second.by, out->at.place)));
				const auto free = BringRules::Refuse(Bring::Ours({ out->at.place.cell, out->at.place.world, out->at.x, out->at.y, out->at.z, 0.0f })) == BringRules::Answer::kCame;
				switch (Offers(near_, !free || Menu::IsOpen(), offer != offers.end() ? Seconds{ a_now - offer->second.since } : Seconds{ 0 })) {
				case Offer::kWait:
					break;
				case Offer::kAsk:
					open = next;
					openQuest = id;
					if (Menu::OpenCrossing()) {
						told.insert(id);
						logs::info("Crossings: {:08X}: our player is asked whether they go too", id);
					}
					break;
				case Offer::kTell:
					told.insert(id);
					Show(Text::Format("crossing.open", { { "player", next.who }, { "place", next.place } }));
					logs::info("Crossings: {:08X}: our player may go there from the menu", id);
					break;
				}
			}
			if (!sailed) {
				carrierGone.reset();  // away again: whoever sails home has their minute anew the next time
			}
			if (next.leave && toldHome != nextQuest) {
				Show(Text::Format("crossing.home", { { "place", next.place } }));
				logs::info("Crossings: {:08X}: our player may go home from the menu", nextQuest);
			}
			toldHome = next.leave ? nextQuest : 0;
			open = std::move(next);
			openQuest = nextQuest;
			// Who has no key for the menu is asked, now and then.
			if (!open.leave) {
				askedHome.reset();
			} else if (Config::Get().menuKey == 0 && !Menu::IsOpen() && (!askedHome || a_now - *askedHome >= ASK_HOME_EVERY) &&
				HomeNow(a_player, Bring::Ours({ here.place.cell, here.place.world, here.x, here.y, here.z, 0.0f }), a_now) == BringRules::Answer::kCame && Menu::OpenCrossing()) {
				askedHome = a_now;
			}
			// Shut in with nothing here that leads home: a quest that was over before any of this was kept may be what brought them.
			// Again each minute, for a quest whose scripts were not attached yet.
			if (!open.leave && (here.place != shutIn || (noWayOut && a_now - shutInAt >= SHUT_IN_AGAIN)) &&
				std::ranges::none_of(all, [&](const auto& a_one) { return a_one.second.Out() && a_one.second.Out()->at.place == here.place; })) {
				const bool first = here.place != shutIn;
				shutIn = here.place;
				noWayOut = GoTo::ShutIn(here.place);
				if (noWayOut) {
					shutInAt = a_now;
					ReadAll(true);
					if (first) {
						logs::info("Crossings: no way out of {:08X}/{:08X} is known: the scripts of {} quests are looked at for one", here.place.cell, here.place.world, asked.size());
					}
				}
			}
		}

		void Forget()
		{
			{
				std::lock_guard guard{ lock };
				book.Clear();
				later.clear();
				stacks.clear();
			}
			offers.clear();
			told.clear();
			toldHome = 0;
			leavings.Clear();
			running.reset();
			madeAt.clear();
			following.clear();
			followTo = {};
			followUntil = {};
			carrierGone.reset();
			askedHome.reset();
			outSince.reset();
			fightSince.reset();
			heldSince.reset();
			olderAt.reset();
			shutIn = {};
			noWayOut = false;
			wanted = false;
			open = {};
			openQuest = 0;
			known.clear();  // the variables' references are the world's
			asked.clear();
			std::scoped_lock guard{ reads->lock };
			reads->left.clear();
			reads->found.clear();
		}
	}

	void Made(std::uint32_t a_quest, std::uint16_t a_stage, std::uint32_t a_reporter)
	{
		const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(a_quest);
		if (!quest || !QuestSync::SharesQuest(a_quest)) {
			return;
		}
		// Before what the scripts say: a landing's own move is in a stage's fragment, which the search leaves out.
		if (const auto landing = LandingOf(EditorId(quest))) {
			// Near our player: the fragment that runs next takes them along. They did not fly there of themselves, and may go home.
			const auto ground = landing->home && landing->stage == a_stage && a_reporter != 0 ? GroundOf(*landing) : std::nullopt;
			const auto from = SpotOf(RE::PlayerCharacter::GetSingleton());
			if (ground && from.Known() && !ground->Holds(from)) {
				Land(*ground);
				LeaveBehind();
				std::lock_guard guard{ lock };
				book.Went(a_quest, from);
			}
			return;
		}
		if (const auto it = known.find(a_quest); it != known.end() && it->second.empty()) {
			return;
		}
		{
			std::lock_guard guard{ lock };
			book.Made(a_quest, a_stage);
		}
		const auto now = Clock::now();
		madeAt[a_quest] = now;
		if (a_reporter != 0) {
			offers.insert_or_assign(a_quest, Offered{ a_reporter, SpotOf(RE::PlayerCharacter::GetSingleton()), now });
		}
		Read(quest);
	}

	void Heard(std::uint32_t a_quest, std::uint16_t a_stage, std::uint32_t a_reporter)
	{
		const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(a_quest);
		const auto landing = quest && a_reporter != 0 ? LandingOf(EditorId(quest)) : nullptr;
		if (!landing || landing->stage != a_stage) {
			return;
		}
		offers.insert_or_assign(a_quest, Offered{ a_reporter, SpotOf(RE::PlayerCharacter::GetSingleton()), Clock::now() });
		told.erase(a_quest);
		logs::info("Crossings: player {} has landed where {} took them", a_reporter, landing->quest);
	}

	void BeforeMove(std::uint32_t a_cell, std::uint32_t a_world, float a_x, float a_y)
	{
		const auto from = SpotOf(RE::PlayerCharacter::GetSingleton());
		for (const auto& landing : LANDINGS) {
			const auto ground = GroundOf(landing);
			if (!ground || !from.Known() || ground->Holds(from) || !ground->Holds({ { .cell = a_cell, .world = a_world }, a_x, a_y, 0.0f, 0.0f })) {
				continue;
			}
			LeaveBehind();
			if (landing.home) {
				Land(*ground);
				std::lock_guard guard{ lock };
				book.Went(ground->quest, from);
			}
		}
	}

	bool OurRun(std::uint32_t a_quest, std::string_view a_function)
	{
		std::lock_guard guard{ lock };
		return book.IsLeg(a_quest, a_function);
	}

	bool MayMove(RE::TESObjectREFR* a_who, RE::TESObjectREFR* a_to)
	{
		const auto actor = a_who ? a_who->As<RE::Actor>() : nullptr;
		if (!actor) {
			return true;
		}
		const auto id = actor->GetFormID();
		switch (CrossingRules::MayMove(id == PLAYER_REF, actor->IsPlayerTeammate(), actor->IsInCombat())) {
		case Move::kMade:
			{
				std::lock_guard guard{ lock };
				std::erase_if(later, [&](const Later& a_one) { return a_one.who == id; });  // the way home after the way there
			}
			return true;
		case Move::kLater:
			if (a_to) {
				std::lock_guard guard{ lock };
				std::erase_if(later, [&](const Later& a_one) { return a_one.who == id; });
				if (later.size() < MOST_LATER) {
					later.push_back({ id, a_to->GetFormID() });
				}
			}
			return false;
		case Move::kNever:
			break;
		}
		return false;
	}

	void MovedOurs(std::uint32_t a_stack)
	{
		const auto      from = SpotOf(RE::PlayerCharacter::GetSingleton());
		std::lock_guard guard{ lock };
		if (stacks.size() >= MOST_STACKS) {
			stacks.clear();
		}
		stacks[a_stack] = from;
	}

	void SetStage(std::uint32_t a_stack, std::uint32_t a_quest, std::uint16_t a_stage)
	{
		std::lock_guard guard{ lock };
		if (const auto it = stacks.find(a_stack); it != stacks.end()) {
			book.Ours(a_quest, a_stage, it->second);
			stacks.erase(it);
		}
	}

	const Open& Now() { return open; }

	void Cross() { wanted = true; }

	void Frame()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !LocalPlayer::InWorld()) {
			return;
		}
		const auto now = Clock::now();
		if (std::exchange(inSession, Session::Now().welcomed) != inSession && inSession) {
			olderAt = now + OLDER_AFTER;
		}
		if (wanted && !Menu::IsOpen()) {
			wanted = false;
			Go(now);
		}
		Arrive(player, now);
		if (now - lastLook < LOOK_EVERY) {
			return;
		}
		lastLook = now;
		const auto state = Bring::Ours({});
		fightSince = state.combat ? fightSince.value_or(now) : std::optional<Clock::time_point>{};
		heldSince = state.controlsOff || state.seating ? heldSince.value_or(now) : std::optional<Clock::time_point>{};
		std::vector<std::uint32_t> unread;
		{
			std::lock_guard guard{ lock };
			for (const auto& [id, one] : book.All()) {
				if (!asked.contains(id)) {
					unread.push_back(id);
				}
			}
		}
		for (const auto id : unread) {  // from a save, or our own player's run
			if (const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(id)) {
				Read(quest);
			} else {
				asked.insert(id);
			}
		}
		if (olderAt && now >= *olderAt) {
			olderAt.reset();
			ReadAll(false);
		}
		TakeReads();
		RunOwed(now);
		MoveLater();
		Look(player, now);
	}

	void AfterLoad()
	{
		olderAt = Clock::now() + OLDER_AFTER;
		lastLook = {};
	}

	void RevertCoSave() { Forget(); }

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::vector<std::uint8_t> bytes;
		{
			std::lock_guard guard{ lock };
			if (book.All().empty() && book.LeftBehind().empty() && later.empty() && following.empty()) {
				return;
			}
			const auto put = [&](std::uint32_t a_n) {
				for (int i = 0; i < 4; ++i) {
					bytes.push_back(static_cast<std::uint8_t>(a_n >> (8 * i)));
				}
			};
			put(static_cast<std::uint32_t>(later.size()));
			for (const auto& one : later) {
				put(one.who);
				put(one.to);
			}
			std::vector<std::uint32_t> along;
			for (const auto& handle : following) {
				if (const auto ref = handle.get()) {
					along.push_back(ref->GetFormID());
				}
			}
			put(static_cast<std::uint32_t>(along.size()));
			for (const auto id : along) {
				put(id);
			}
			put(followTo.cell);
			put(followTo.world);
			// The script engine's save has the run that goes on now, and ends it after a load: it is not owed once more.
			auto as = book;
			if (running) {
				as.Ran(running->quest, running->stage);
			}
			const auto rest = as.Save();
			bytes.insert(bytes.end(), rest.begin(), rest.end());
		}
		if (!a_intf->OpenRecord(COSAVE_CROSSINGS, COSAVE_CROSSINGS_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			logs::warn("Co-save: could not write the quests' crossings");
		}
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::uint32_t   MOST = 1024 * 1024;
		std::vector<std::uint8_t> bytes;
		if (a_version == COSAVE_CROSSINGS_VERSION && a_length <= MOST) {
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		const auto now = [&](std::uint32_t a_saved) -> std::uint32_t {
			RE::FormID id = 0;
			return a_intf->ResolveFormID(a_saved, id) ? id : 0;
		};
		std::size_t at = 0;
		const auto  get = [&]() -> std::uint32_t {
            if (bytes.size() - at < 4) {
                at = bytes.size();
                return 0;
            }
            std::uint32_t n = 0;
            for (int i = 0; i < 4; ++i) {
                n |= static_cast<std::uint32_t>(bytes[at++]) << (8 * i);
            }
            return n;
		};
		std::vector<Later> waiting;
		const auto         count = get();
		for (std::uint32_t i = 0; i < count && at < bytes.size(); ++i) {
			const Later one{ now(get()), now(get()) };
			if (one.who != 0 && one.to != 0 && waiting.size() < MOST_LATER) {
				waiting.push_back(one);
			}
		}
		std::vector<RE::ObjectRefHandle> along;
		const auto                       many = get();
		for (std::uint32_t i = 0; i < many && at < bytes.size(); ++i) {
			const auto id = now(get());
			if (const auto ref = id != 0 ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr) {
				along.push_back(ref->GetHandle());
			}
		}
		const auto cell = get(), world = get();
		followTo = { .cell = cell != 0 ? now(cell) : 0, .world = world != 0 ? now(world) : 0 };
		following = std::move(along);
		followUntil = {};
		std::lock_guard guard{ lock };
		later = std::move(waiting);
		if (!book.Load({ bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end() }, now)) {
			logs::warn("Co-save: the record of the quests' crossings can't be read (version {}, {} bytes): it starts empty", a_version, a_length);
		}
	}

	std::string Command(std::string_view a_args)
	{
		if (a_args == "cross") {
			Cross();
			return "asked (once the menu is closed)";
		}
		if (!a_args.empty() && a_args != "status") {
			return "error: usage: crossings [status | cross]";
		}
		auto out = std::format("go={} leave={} quest={:08X} running={} last={}", open.go ? 1 : 0, open.leave ? 1 : 0, openQuest, running ? 1 : 0, last);
		std::lock_guard guard{ lock };
		out += std::format(" later={} left={}", later.size(), book.LeftBehind().size());
		for (const auto& [id, one] : book.All()) {
			out += std::format(" | quest={:08X} sailed={} back={:08X}/{:08X}", id, one.sailed ? 1 : 0, one.back.place.cell, one.back.place.world);
			for (const auto& leg : one.legs) {
				out += std::format(" {}={}{}", leg.stage, leg.part == Part::kRun ? "run" : leg.part == Part::kOwed ? "owed" : "none", !leg.known ? "?" : leg.away ? ",away" : "");
			}
		}
		return out;
	}
}
