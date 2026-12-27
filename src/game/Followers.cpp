#include "game/Followers.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "MainThread.h"
#include "Numbers.h"
#include "Text.h"
#include "net/FormsCommand.h"
#include "game/Conversations.h"
#include "game/FollowerRules.h"
#include "game/Furniture.h"
#include "game/HookTarget.h"
#include "game/Knocks.h"
#include "game/LocalPlayer.h"
#include "game/OutOfSight.h"
#include "game/Pairs.h"
#include "game/RemotePlayers.h"
#include "game/Riding.h"

#include <Windows.h>

#include <array>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace Followers
{
	namespace
	{
		using Clock = FollowerRules::Clock;
		using namespace std::chrono_literals;

		// The game's follower quest (Skyrim.esm). Follower mods keep to it: its faction and its counts are what the game's own
		// dialogue asks.
		constexpr RE::FormID FOLLOWER_QUEST = 0x000750BA;    // DialogueFollower
		constexpr RE::FormID CURRENT_FOLLOWER = 0x0005C84E;  // CurrentFollowerFaction: who its aliases hold
		constexpr RE::FormID HIRE_COUNTS[] = { 0x000BCC98, 0x0005C84A };  // PlayerFollowerCount, PlayerAnimalCount
		constexpr RE::FormID ACTOR_TYPE_NPC = 0x00013794;    // the keyword every race a person is of has

		// Said again now and then: the server drops one past its budget.
		constexpr auto SAY_AGAIN = 30s;
		// The follower quest's alias starts its own clock as one that waits unloads (Papyrus, a few frames later).
		constexpr auto WAIT_CLOCK_STARTS = 5s;

		struct Held
		{
			bool                             loaded = false;
			std::optional<Clock::time_point> stopClockAt;
		};

		bool                                   active = false;
		std::uint32_t                          ourId = 0;
		std::map<std::uint32_t, std::uint32_t> owners;
		FollowerRules::Roster                  roster;
		std::optional<std::set<std::uint32_t>> said;
		Clock::time_point                      saidAt{};
		Clock::time_point                      nextLook{};
		std::map<std::uint32_t, Held>          held;     // ours, told to wait for a friend's
		std::map<std::uint32_t, std::uint32_t> noticed;  // ... and whose our player was told they are
		std::set<std::uint32_t>                apart;    // friends' followers a placed copy shows, not ours (FollowerRules::Apart)
		std::size_t                            tooMany = 0;   // our player's followers past what a message holds, said once for each number
		std::uint32_t                          talked = 0;    // the friend's follower our player talks with, or did last
		std::array<FollowerRules::HireGate, std::size(HIRE_COUNTS)> gates;

		FollowerRules::Unseen                  unseen;        // ours out of sight while a copy of the friend's is near
		std::map<std::uint32_t, float>         healths;       // of ours in a fight, at the last tick

		RE::Actor* ActorById(std::uint32_t a_id)
		{
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
			return actor && !actor->IsDeleted() ? actor : nullptr;
		}

		std::uint32_t OwnerOf(std::uint32_t a_id)
		{
			const auto it = owners.find(a_id);
			return it == owners.end() ? 0 : it->second;
		}

		bool Waits(RE::Actor* a_actor)
		{
			const auto values = a_actor->AsActorValueOwner();
			return values && values->GetActorValue(RE::ActorValue::kWaitingForPlayer) != 0.0f;
		}

		// As the follower quest's own scripts do it: the value its package asks (0005C84B: it follows at 0, waits at 1), then
		// the package looked at again.
		void TellToWait(RE::Actor* a_actor, bool a_wait)
		{
			if (const auto values = a_actor->AsActorValueOwner()) {
				values->SetActorValue(RE::ActorValue::kWaitingForPlayer, a_wait ? 1.0f : 0.0f);
				ActionLog::Did("evaluate the package of", a_actor);
				a_actor->EvaluatePackage(false, false);
			}
		}

		// The quests' aliases that hold an actor.
		std::vector<std::pair<RE::TESQuest*, const RE::BGSBaseAlias*>> AliasesOf(RE::Actor* a_actor)
		{
			std::vector<std::pair<RE::TESQuest*, const RE::BGSBaseAlias*>> out;
			if (const auto extra = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard l{ extra->lock };
				for (const auto data : extra->aliases) {
					if (data && data->alias && data->quest) {
						out.emplace_back(data->quest, data->alias);
					}
				}
			}
			return out;
		}

		// Whether a quest of ours needs them seen and spoken to now, by the game's own data: a scene has them, or a running quest
		// does (one of its aliases holds them) with an objective in our journal, whatever that one points to: a talk with them may
		// be what it asks for all the same. Not the follower quest, which has every follower.
		bool QuestNeeds(RE::Actor* a_actor)
		{
			if (a_actor->GetCurrentScene()) {
				return true;
			}
			for (const auto& [quest, alias] : AliasesOf(a_actor)) {
				if (quest->GetFormID() == FOLLOWER_QUEST || !quest->IsEnabled()) {
					continue;
				}
				for (const auto objective : quest->objectives) {
					if (objective && objective->state.get() == RE::QUEST_OBJECTIVE_STATE::kDisplayed) {
						return true;
					}
				}
			}
			return false;
		}

		// The quest dismisses one that waited three game days away from the player: its alias's script starts that clock as
		// they unload (OnUnload, then OnUpdateGameTime). Ours waits for a friend, not on our player's word, so the clock is
		// stopped by the script's own call, and no hire lapses by it.
		void StopWaitClock(RE::Actor* a_actor)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return;
			}
			for (const auto& [quest, alias] : AliasesOf(a_actor)) {
				if (quest->GetFormID() != FOLLOWER_QUEST) {
					continue;
				}
				const auto handle = policy->GetHandleForObject(alias->GetVMTypeID(), alias);
				if (handle == policy->EmptyHandle()) {
					continue;
				}
				for (const auto script : { "FollowerAliasScript", "TrainedAnimalScript" }) {
					RE::BSTSmartPointer<IStackCallbackFunctor> none;
					vm->DispatchMethodCall2(handle, script, "UnregisterForUpdateGameTime", RE::MakeFunctionArguments(), none);
				}
			}
		}

		std::string NameOfPlayer(std::uint32_t a_player)
		{
			auto name = RemotePlayers::NameOf(a_player);
			return name.empty() ? Text::Get("talk.another") : name;
		}

		std::string NameOfActor(RE::Actor* a_actor)
		{
			const auto name = a_actor->GetDisplayFullName();
			return name ? name : "";
		}

		void Notice(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str(), nullptr, false);
		}

		// Every follower of our player's, wherever they are: the game keeps each actor that has an AI, near or far, in one of
		// four lists. One known before is asked by itself, whatever list it left.
		void LookForOurs(Clock::time_point a_now)
		{
			std::set<std::uint32_t> living;
			std::set<std::uint32_t> dead;
			std::set<std::uint32_t> more;
			const auto look = [&](RE::Actor* a_actor) {
				if (!a_actor || a_actor->IsPlayerRef() || a_actor->IsDeleted() || FormIds::IsRuntime(a_actor->GetFormID())) {
					return;
				}
				if (a_actor->IsDead()) {
					dead.insert(a_actor->GetFormID());
				} else if (a_actor->IsPlayerTeammate() && !living.contains(a_actor->GetFormID())) {
					(living.size() < Protocol::MAX_FOLLOWERS ? living : more).insert(a_actor->GetFormID());
				}
			};
			for (const auto id : roster.Living()) {
				look(ActorById(id));
			}
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto handles : { &lists->highActorHandles, &lists->middleHighActorHandles, &lists->middleLowActorHandles, &lists->lowActorHandles }) {
					for (const auto& handle : *handles) {
						look(handle.get().get());
					}
				}
			}
			roster.Look(living, dead, a_now);
			if (std::exchange(tooMany, more.size()) != more.size() && !more.empty()) {
				logs::warn("Followers: our player has {} followers; {} past the first {} are not said, so they have no owner in the session", living.size() + more.size(), more.size(),
					Protocol::MAX_FOLLOWERS);
			}
		}

		// Ours that a friend has wait, and follow again once the friend let go.
		void TendOurs(Clock::time_point a_now)
		{
			const auto faction = RE::TESForm::LookupByID<RE::TESFaction>(CURRENT_FOLLOWER);
			auto       ids = roster.Living();
			for (const auto& [id, one] : held) {
				ids.insert(id);
			}
			for (const auto id : ids) {
				const auto actor = ActorById(id);
				if (!actor) {
					held.erase(id);
					continue;
				}
				const FollowerRules::Facts facts{
					.teammate = roster.Living().contains(id),
					.waits = faction && actor->IsInFaction(faction),
					.owner = OwnerOf(id),
					.us = ourId,
					.held = held.contains(id),
					.waiting = Waits(actor),
				};
				switch (FollowerRules::Judge(facts)) {
				case FollowerRules::Do::kWait:
					TellToWait(actor, true);
					held.try_emplace(id, Held{ .loaded = actor->Is3DLoaded() });
					logs::info("Followers: our {:08X} waits: player {} has them", id, facts.owner);
					if (std::exchange(noticed[id], facts.owner) != facts.owner) {
						Notice(Text::Format("follow.taken", { { "name", NameOfActor(actor) }, { "player", NameOfPlayer(facts.owner) } }));
					}
					break;
				case FollowerRules::Do::kGoOn:
					TellToWait(actor, false);
					held.erase(id);
					noticed.erase(id);
					logs::info("Followers: our {:08X} follows again: no friend has them", id);
					Notice(Text::Format("follow.back", { { "name", NameOfActor(actor) } }));
					break;
				case FollowerRules::Do::kForget:
					held.erase(id);
					noticed.erase(id);
					break;
				case FollowerRules::Do::kNothing:
					break;
				}
				if (const auto it = held.find(id); it != held.end()) {
					const bool loaded = actor->Is3DLoaded();
					if (it->second.loaded && !loaded) {
						it->second.stopClockAt = a_now + WAIT_CLOCK_STARTS;
					}
					it->second.loaded = loaded;
					if (it->second.stopClockAt && a_now >= *it->second.stopClockAt) {
						it->second.stopClockAt.reset();
						StopWaitClock(actor);
					}
				}
			}
		}

		// The friend's follower our player talked with is our player's as well now: a script hired them past the dialogue. Which
		// of the two counts they are in: people's or animals'.
		bool HiredMeanwhile(std::size_t a_index)
		{
			const auto actor = talked != 0 ? ActorById(talked) : nullptr;
			if (!actor || !actor->IsPlayerTeammate()) {
				return false;
			}
			const auto person = RE::TESForm::LookupByID<RE::BGSKeyword>(ACTOR_TYPE_NPC);
			return (person && actor->HasKeyword(person)) == (a_index == 0);
		}

		void SetHireCount(std::size_t a_index, bool a_withFriends)
		{
			const auto global = RE::TESForm::LookupByID<RE::TESGlobal>(HIRE_COUNTS[a_index]);
			if (!global) {
				return;
			}
			if (const auto value = gates[a_index].Look(a_withFriends, global->value, HiredMeanwhile(a_index))) {
				global->value = Numbers::Or(*value, global->value, "the count of followers");
				logs::info("Followers: the game's count {:08X} of our followers is {:.0f} {}", HIRE_COUNTS[a_index], *value,
					a_withFriends ? "while our player talks with a friend's" : "again");
			}
		}

		// Whose own we show and whose a copy shows, by what the game holds of each now.
		void SortApart()
		{
			apart.clear();
			for (const auto& [id, owner] : owners) {
				const auto actor = owner != ourId ? ActorById(id) : nullptr;
				if (!actor) {
					continue;
				}
				const FollowerRules::ApartFacts facts{
					.friends = true,
					.ours = actor->IsPlayerTeammate(),
					.waits = Waits(actor),
					.dead = actor->IsDead(),
					.needed = QuestNeeds(actor),
				};
				if (FollowerRules::Apart(facts)) {
					apart.insert(id);
				}
			}
		}

		// ---- ours out of sight ----

		// A blow in their fight now: they strike, or they have less health than at the last tick.
		bool Blow(RE::Actor* a_actor)
		{
			const auto  values = a_actor->AsActorValueOwner();
			const float health = values ? values->GetActorValue(RE::ActorValue::kHealth) : 0.0f;
			const auto [it, first] = healths.try_emplace(a_actor->GetFormID(), health);
			const float before = std::exchange(it->second, health);
			const auto  state = a_actor->AsActorState();
			return health < before || (state && state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone);
		}

		void TendUnseen(const std::set<std::uint32_t>& a_near)
		{
			const auto now = Clock::now();
			auto       ids = a_near;
			ids.merge(unseen.Known());
			for (const auto id : ids) {
				const auto actor = ActorById(id);
				if (!actor || actor->IsDisabled()) {
					healths.erase(id);
					unseen.Forget(id);  // gone from our world, or switched off by the game: neither is ours to change
					continue;
				}
				const bool was = unseen.Has(id);
				const bool fighting = !was && actor->IsInCombat();
				const bool blow = fighting && Blow(actor);
				if (!fighting) {
					healths.erase(id);
				}
				const bool is = unseen.Tend(id,
					{ .copyNear = a_near.contains(id), .apart = apart.contains(id) && !actor->IsDead(), .drawn = actor->Is3DLoaded(), .free = Free(actor), .fighting = fighting, .blow = blow }, now);
				if (is && !was) {
					logs::info("Followers: our {:08X} is out of sight: a copy of the friend's is near{}", id, fighting ? " (their fight had no blow in it for a while)" : "");
				} else if (was && !is) {
					logs::info("Followers: our {:08X} is back in sight, where they were", id);
				}
			}
			OutOfSight::Keep(unseen.Known());
		}

		void ShowAll()
		{
			unseen.Clear();
			healths.clear();
			OutOfSight::Keep({});
		}

		void Forget()
		{
			roster.Clear();
			said.reset();
			held.clear();
			noticed.clear();
			apart.clear();
			tooMany = 0;
			talked = 0;
			for (auto& gate : gates) {
				gate.Forget();
			}
			nextLook = {};
		}

		// What the session did to our world, undone.
		void Undo()
		{
			for (std::size_t i = 0; i < gates.size(); ++i) {
				SetHireCount(i, false);
			}
			for (const auto& [id, one] : held) {
				if (const auto actor = ActorById(id); actor && Waits(actor)) {
					TellToWait(actor, false);
				}
			}
		}
	}

	namespace
	{
		// ---- a fast travel's own save ----

		// With "save on travel" on, a fast travel (+744600, ID 40445; SE +69D9A0, ID 39373) writes an autosave first (its call of
		// +623160, ID 35732; SE +587580, ID 34822) and then, in the same call, takes along each actor whose procedure follows our
		// player (+781980, ID 41347, by +69FF80, ID 37715). BeforeSave has just let ours go for that save, and no frame of ours
		// comes between: so they are told again as the save returns. That only marks them to be thought about anew, which the same
		// call does before it takes anyone along (+679D50). Only a trip off the world map saves there, not Game.FastTravel's, whose
		// move isn't marked for it (+A240A0). A door's autosave comes after the arrival (+743090).
		constexpr std::uintptr_t                 TRAVEL_SAVE_CALL = 0x6A;  // in both versions
		using AutosaveFn = std::uint64_t (*)(void*);
		AutosaveFn nextAutosave = nullptr;
		std::uint64_t TravelSaveCall(void* a_manager)
		{
			const auto saved = nextAutosave(a_manager);
			AfterTravelSave();
			return saved;
		}

		void HookTravelSave()
		{
			const auto   site = REL::RelocationID(39373, 40445).address() + TRAVEL_SAVE_CALL;  // +744600; SE +69D9A0
			const auto   expected = REL::RelocationID(34822, 35732).address();                 // +623160; SE +587580
			std::uint8_t call[5]{};
			std::memcpy(call, reinterpret_cast<const void*>(site), sizeof(call));
			const auto               target = HookTarget::CallTarget(site, call);
			MEMORY_BASIC_INFORMATION info{};
			const bool               queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
			const bool               inGame = queried && info.AllocationBase == ::GetModuleHandleW(nullptr);
			const auto               verdict = HookTarget::JudgeCall(target, expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
			if (verdict == HookTarget::CallVerdict::kNotTheCall) {
				logs::warn("Followers: a fast travel's own save is not as it should be: not hooked, a follower who waits for a friend's sake may be taken along on one");
				return;
			}
			nextAutosave = reinterpret_cast<AutosaveFn>(target);
			SKSE::GetTrampoline().write_call<5>(site, &TravelSaveCall);
			logs::info("Followers: hooked a fast travel's own save{}", verdict == HookTarget::CallVerdict::kChained ? ", in front of another plugin's hook of the same call" : "");
		}
	}

	bool Free(RE::Actor* a_actor)
	{
		const auto               player = RE::PlayerCharacter::GetSingleton();
		RE::NiPointer<RE::Actor> mount;
		if (player && player->IsOnMount() && player->GetMount(mount) && mount.get() == a_actor) {
			return false;  // our player rides them
		}
		return Conversations::TalkTarget() != a_actor->GetFormID() && !Riding::Seated(a_actor) && !a_actor->IsOnMount() && !Furniture::Held(a_actor) &&
		       !Pairs::Held(a_actor) && !Knocks::Held(a_actor) && !a_actor->IsInKillMove();
	}

	void Install()
	{
		OutOfSight::Install();
		HookTravelSave();
	}

	void Started(std::uint32_t a_ourId)
	{
		// A session come back to: whose each is comes anew (nothing when nobody has any).
		ourId = a_ourId;
		owners.clear();
		said.reset();
		nextLook = {};
		active = true;
	}

	void Heard(const Protocol::FollowerOwners& a_msg)
	{
		if (!active) {
			return;
		}
		owners.clear();
		for (const auto& one : a_msg.owners) {
			owners[one.id] = one.player;
		}
		nextLook = {};
	}

	void Frame(const SendFn& a_send)
	{
		if (!active || !LocalPlayer::InWorld()) {
			return;
		}
		MainThread::Assert("Followers: followers told to wait, out of sight or counted");
		const auto now = Clock::now();
		if (now >= nextLook) {
			nextLook = now + FollowerRules::LOOK_EVERY;
			LookForOurs(now);
			auto ours = roster.Said();
			if (!said || *said != ours || now - saidAt >= SAY_AGAIN) {
				Protocol::Followers msg;
				msg.ids.assign(ours.begin(), ours.end());
				a_send(Protocol::Encode(msg), true);
				said = std::move(ours);
				saidAt = now;
			}
			TendOurs(now);
			SortApart();
		}
		const auto with = Conversations::TalkTarget();
		const bool friends = with != 0 && IsFriends(with) && !roster.Living().contains(with);
		if (friends) {
			talked = with;
		}
		for (std::size_t i = 0; i < gates.size(); ++i) {
			SetHireCount(i, friends);
		}
	}

	void KeepUnseen(const std::set<std::uint32_t>& a_near)
	{
		if (active && OutOfSight::Ready()) {
			TendUnseen(a_near);
		}
	}

	bool IsUnseen(std::uint32_t a_id)
	{
		return OutOfSight::Has(a_id);
	}

	void BeforeSave()
	{
		if (active) {
			Undo();  // done again at the next look
			nextLook = {};
		}
	}

	void AfterTravelSave()
	{
		if (!active) {
			return;
		}
		MainThread::Assert("Followers: told to wait again after a fast travel's save");
		for (const auto& [id, one] : held) {
			if (const auto actor = ActorById(id); actor && !Waits(actor)) {
				TellToWait(actor, true);
				logs::info("Followers: our {:08X} waits again: a fast travel saved the game", id);
			}
		}
	}

	void BeforeLoad()
	{
		if (active) {
			ShowAll();
			Undo();
		}
	}

	void Clear()
	{
		if (active) {
			ShowAll();
			Undo();
		}
		Forget();
		active = false;
		ourId = 0;
		owners.clear();
	}

	void ForgetWorld()
	{
		Forget();
		ShowAll();
	}

	bool IsFollower(std::uint32_t a_id)
	{
		return active && OwnerOf(a_id) != 0;
	}

	bool IsFriends(std::uint32_t a_id)
	{
		const auto owner = active ? OwnerOf(a_id) : 0;
		return owner != 0 && owner != ourId;
	}

	bool Apart(std::uint32_t a_id)
	{
		return active && apart.contains(a_id);
	}

	std::string Command(std::string_view a_args)
	{
		if (a_args.starts_with("hire ")) {
			// As a talk ends that hires them: the follower quest's own function, which puts them in its alias, whose package walks
			// them after our player. For the lanes, which can't rely on whose turn a topic is.
			const auto actor = ActorById(FormsCommand::ParseHex(a_args.substr(5)).value_or(0));
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(FOLLOWER_QUEST);
			if (!actor || !policy || !quest) {
				return "error: usage: followers [hire <hex id of an actor>]";
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			return vm->DispatchMethodCall2(policy->GetHandleForObject(quest->GetFormType(), quest), "DialogueFollowerScript", "SetFollower",
					   RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(actor)), none) ?
			           "asked" :
			           "error: the script took no call";
		}
		const auto list = [](const auto& a_items, const auto& a_text) {
			std::string out;
			for (const auto& item : a_items) {
				out += (out.empty() ? "" : ",") + a_text(item);
			}
			return out.empty() ? std::string{ "none" } : out;
		};
		const auto id = [](std::uint32_t a_id) { return std::format("{:08X}", a_id); };
		const auto count = RE::TESForm::LookupByID<RE::TESGlobal>(HIRE_COUNTS[0]);
		return std::format("us={} ours={} waiting={} owners={} apart={} unseen={} {} hired={:.0f}", ourId, list(roster.Living(), id), list(held, [](const auto& a_one) {
				const auto actor = ActorById(a_one.first);
				const auto values = actor ? actor->AsActorValueOwner() : nullptr;
				return std::format("{:08X}:{:.0f}", a_one.first, values ? values->GetActorValue(RE::ActorValue::kWaitingForPlayer) : -1.0f);
			}),
			list(owners, [](const auto& a_one) { return std::format("{:08X}:{}", a_one.first, a_one.second); }), list(apart, id), list(unseen.Known(), id), OutOfSight::Describe(), count ? count->value : -1.0f);
	}
}
