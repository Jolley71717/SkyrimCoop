#include "game/Horses.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/ActorEngine.h"
#include "game/DragonSeat.h"
#include "game/FollowerRules.h"
#include "game/Followers.h"
#include "game/HorseRules.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/OutOfSight.h"
#include "game/Pairs.h"
#include "game/PeaceRules.h"
#include "game/QuestFlags.h"
#include "game/RemotePlayers.h"
#include "game/Riding.h"
#include "game/VtableHook.h"
#include "MainThread.h"
#include "Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <set>

namespace Horses
{
	namespace
	{
		using Clock = HorseRules::Clock;
		using namespace std::chrono_literals;

		constexpr RE::FormID PLAYER_BASE = 0x7;
		constexpr RE::FormID PLAYER_FACTION = 0x000DB1;
		constexpr RE::FormID PLAYER_HORSES = 0x068D78;  // PlayerHorseFaction: rank 1 as a stable sells one; a homestead's by its base
		constexpr RE::FormID SHADOWMERE = 0x09CCD8;     // no owner and no faction of ours says she is

		constexpr float BEHIND = 200.0f;  // where one that comes to our side stands

		constexpr auto LOOK_EVERY = 2s;
		constexpr auto SAY_AGAIN = 30s;  // the server drops one past its budget

		bool                                   active = false;
		std::uint32_t                          ourId = 0;
		std::set<std::uint32_t>                known;  // ours at the last look, asked by themselves whatever list of the engine's they left
		std::map<std::uint32_t, HorseRules::Facts> ours;
		std::set<std::uint32_t>                named;  // as NpcSync names them: `ours`, and those of them that lie dead
		FollowerRules::Unseen                  unseen;
		std::optional<std::set<std::uint32_t>> said;
		Clock::time_point                      saidAt{};
		Clock::time_point                      nextLook{};
		std::size_t                            tooMany = 0;
		std::uint32_t                          inUse = 0;    // a horse of the world's our player rides or rode last
		bool                                   anew = true;  // the server hasn't heard of this world's horses: another save's, or the first
		std::vector<Protocol::HorseOwner>      book;

		// A friend's horse our player rides.
		HorseRules::Loan          loan;
		HorseRules::GetOn         getOn;
		HorseRules::LastMount     lastMount;
		HorseRules::SitsOnNothing sitsOnNothing;
		std::uint32_t             borrowed = 0;     // the copy, ours for so long
		bool                      ownPinned = false;  // the one ridden before is kept in memory as the engine keeps the last one
		bool                      saved = false;    // the last ridden one was set for a save
		bool                      asks = false;     // said with the next frame
		bool                      owes = false;     // ... that we give back
		bool                      pressHooked = false;

		// Ours that friends ride, and where the copy of the one they ride stood last.
		struct Lent
		{
			std::uint32_t                    by = 0;
			std::optional<Protocol::NpcKey>  ridden;  // as their game names it
			std::optional<Clock::time_point> seenAt;
			RE::NiPoint3                     at;
			std::uint32_t                    space = 0;
		};
		std::map<std::uint32_t, Lent> lent;
		HorseRules::SetAside          aside;
		HorseRules::OldLoans          oldLoans;
		bool                          callsBack = false;

		PeaceRules::IdSet<Protocol::MAX_HORSE_OWNERS> open;  // copies of friends' horses open to a press (any thread)

		std::uint32_t LastRidden()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto last = player ? player->QLastRiddenMount().get() : RE::NiPointer<RE::Actor>{};
			return last ? last->GetFormID() : 0;
		}

		void SetLastRidden(std::uint32_t a_id)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto horse = a_id != 0 ? RE::TESForm::LookupByID<RE::Actor>(a_id) : nullptr;
			if (!player) {
				return;
			}
			// The game's takes the address of a handle (+772B20; SE +6CBD20). The library's declaration hands over the handle itself, which
			// the game then reads as an address: a crash.
			const auto handle = horse ? horse->GetHandle() : RE::ActorHandle{};
			using SetFn = void (*)(RE::PlayerCharacter*, const RE::ActorHandle*);
			(*reinterpret_cast<SetFn* const*>(player))[0x113](player, &handle);
		}

		// What the engine does beside noting the handle as our player gets on: the new one stays in memory wherever they go
		// (+2049C0), and the one before does no longer (+204BA0).
		void Pin(std::uint32_t a_id, bool a_on)
		{
			const auto horse = a_id != 0 ? RE::TESForm::LookupByID<RE::Actor>(a_id) : nullptr;
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto pins = RE::BGSDynamicPersistenceManager::GetSingleton();
			if (!horse || horse->IsDeleted() || !player || !pins) {
				return;
			}
			if (a_on) {
				pins->PromoteReference(horse, player);
			} else {
				pins->DemoteReference(horse, player);
			}
		}

		std::uint32_t SpaceOf(const RE::TESObjectREFR* a_ref)
		{
			if (const auto world = a_ref->GetWorldspace()) {
				return world->GetFormID();
			}
			const auto cell = a_ref->GetParentCell();
			return cell ? cell->GetFormID() : 0;
		}

		// Ours that the book has with a friend.
		std::set<std::uint32_t> LentInBook()
		{
			std::set<std::uint32_t> out;
			for (const auto& one : book) {
				if (one.player == ourId && one.by != 0 && one.by != ourId) {
					out.insert(one.id);
				}
			}
			return out;
		}

		std::optional<float> LandAt(const RE::NiPoint3& a_at)
		{
			const auto tes = RE::TES::GetSingleton();
			float      land = 0.0f;
			return tes && tes->GetLandHeight(a_at, land) && std::isfinite(land) ? std::optional{ land } : std::nullopt;
		}

		HorseRules::Facts Read(RE::Actor* a_actor, std::uint32_t a_last, const RE::TESFaction* a_horses)
		{
			const auto id = a_actor->GetFormID();
			const auto race = a_actor->GetRace();
			const auto extra = a_actor->extraList.GetByType<RE::ExtraOwnership>();
			const auto owner = extra && extra->owner ? extra->owner->GetFormID() : 0;
			const bool us = owner == PLAYER_BASE || owner == PLAYER_FACTION;
			return {
				.mount = a_actor->IsAMount() && !(race && race->data.flags.all(RE::RACE_DATA::Flag::kFlies)),
				.dead = a_actor->IsDead(),
				.commanded = static_cast<bool>(a_actor->GetCommandingActor()),
				.raised = a_actor->AsActorState() && a_actor->AsActorState()->IsReanimated(),
				.borrowed = FormIds::IsRuntime(id) && !NpcSync::StaysInSave(a_actor),  // any copy we placed, one on its way out as well
				.gone = a_actor->IsDisabled() || a_actor->IsDeleted(),
				.ownerUs = us,
				.horseFaction = a_horses && a_actor->IsInFaction(a_horses),
				.given = id == SHADOWMERE,
				.ownerOther = owner != 0 && !us,
				.lastRidden = id == a_last,
			};
		}

		bool Note(std::uint32_t a_id, const HorseRules::Facts& a_facts)
		{
			const bool is = HorseRules::Named(a_facts);
			if (is) {
				named.insert(a_id);
			} else {
				named.erase(a_id);
			}
			return is;
		}

		// The game keeps each actor that has an AI, near or far, in one of four lists.
		void LookForOurs()
		{
			const auto last = LastRidden();
			const auto faction = RE::TESForm::LookupByID<RE::TESFaction>(PLAYER_HORSES);
			std::map<std::uint32_t, HorseRules::Facts> now;
			std::size_t                                more = 0;
			const auto look = [&](RE::Actor* a_actor) {
				if (!a_actor || !a_actor->IsAMount() || now.contains(a_actor->GetFormID())) {
					return;
				}
				const auto facts = Read(a_actor, last, faction);
				Note(a_actor->GetFormID(), facts);
				if (HorseRules::Ours(facts)) {
					if (now.size() < Protocol::MAX_HORSES) {
						now.emplace(a_actor->GetFormID(), facts);
					} else {
						++more;
					}
				} else if (HorseRules::InUse(facts)) {
					inUse = a_actor->GetFormID();
				}
			};
			inUse = 0;
			auto ids = known;
			ids.insert({ last, SHADOWMERE });
			ids.insert(named.begin(), named.end());
			for (const auto id : ids) {
				look(id != 0 ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr);
			}
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto handles : { &lists->highActorHandles, &lists->middleHighActorHandles, &lists->middleLowActorHandles, &lists->lowActorHandles }) {
					for (const auto& handle : *handles) {
						look(handle.get().get());
					}
				}
			}
			known.clear();
			for (const auto& [id, facts] : now) {
				known.insert(id);
			}
			// A lent one whose place unloaded here is ours still: left out, its loan would end and throw the friend off.
			for (const auto& [id, one] : lent) {
				if (known.size() < Protocol::MAX_HORSES && !RE::TESForm::LookupByID(id)) {
					known.insert(id);
				}
			}
			ours = std::move(now);
			if (std::exchange(tooMany, more) != more && more != 0) {
				logs::warn("Horses: our player has {} horses; those past the first {} are not said, so they are nobody's in the session", ours.size() + more, Protocol::MAX_HORSES);
			}
		}

		bool QuestWants(RE::Actor* a_actor)
		{
			const auto extra = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!extra) {
				return false;
			}
			RE::BSReadLockGuard l{ extra->lock };
			for (const auto data : extra->aliases) {
				if (!data || !data->alias || !data->quest) {
					continue;
				}
				HorseRules::QuestFacts facts{ .running = QuestFlags::Runs(*data->quest), .questObject = data->alias->IsQuestObject() };
				for (const auto objective : data->quest->objectives) {
					facts.objective = facts.objective || (objective && HorseRules::ObjectiveOpen(static_cast<int>(std::to_underlying(objective->state.get()))));
				}
				if (HorseRules::QuestWants(facts)) {
					return true;
				}
			}
			return false;
		}

		std::string Marks(const HorseRules::Facts& a_facts)
		{
			std::string out;
			const auto  add = [&](bool a_is, std::string_view a_name) {
				if (a_is) {
					out += out.empty() ? "" : "+";
					out += a_name;
				}
			};
			add(a_facts.ownerUs, "owner");
			add(a_facts.horseFaction, "faction");
			add(a_facts.given, "given");
			add(a_facts.lastRidden, "last");
			return out;
		}

		std::string Describe()
		{
			std::string out;
			for (const auto& [id, facts] : ours) {
				out += std::format("{}{:08X}:{}", out.empty() ? "" : ",", id, Marks(facts));
			}
			return out.empty() ? "none" : out;
		}

		void Notice(std::string_view a_text, std::uint32_t a_owner)
		{
			auto name = RemotePlayers::NameOf(a_owner);
			RE::SendHUDMessage::ShowHUDMessage(Text::Format(a_text, { { "player", name.empty() ? Text::Get("talk.another") : name } }).c_str(), nullptr, false);
		}

		// ---- the press ----

		// TESNPC::Activate (vtable slot 37, called by ActivateRef +2F11B0, ID 19796; SE ID 19369). A friend's horse is open to
		// activation, so the crosshair names it, and the press is ours here. We say false: on a true ActivateRef itself has the activator
		// get on, once this returns (+6A77C0, ID 37864; SE ID 36840), before the server's word.
		constexpr std::size_t ACTIVATE_INDEX = 0x37;
		using ActivateFn = bool (*)(RE::TESNPC*, RE::TESObjectREFR*, RE::TESObjectREFR*, std::uint8_t, RE::TESBoundObject*, std::int32_t);
		ActivateFn originalActivate = nullptr;

		bool Busy(RE::PlayerCharacter* a_player)
		{
			const auto state = a_player->AsActorState();
			return a_player->IsOnMount() || (state && (state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal || state->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive)) || a_player->GetCurrentScene() || a_player->IsInKillMove() ||
			       a_player->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount) || Pairs::Held(a_player);
		}

		bool ActivateHook(RE::TESNPC* a_this, RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_by, std::uint8_t a_arg3, RE::TESBoundObject* a_object, std::int32_t a_count)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			// An NPC of our world that wants a mount leaves a friend's alone; the stand-in or the copy that rides it there gets on. Their
			// packages get on by another way as well (+6ABE40 itself): KeepOpen has those off.
			if (a_target && a_by && a_by != player && open.Contains(a_target->GetFormID()) && !RemotePlayers::IsStandInId(a_by->GetFormID()) && !NpcSync::OthersCopy(a_by->As<RE::Actor>())) {
				return false;
			}
			// A dragon a friend rides, or is about to: the engine would offer it to our player, and does something to it when it is taken.
			if (const auto dragon = a_target ? a_target->As<RE::Actor>() : nullptr; dragon && DragonSeatRules::KeepsOff(player && a_by == player, DragonSeat::Marked(dragon->GetFormID()), dragon->IsDead())) {
				return false;
			}
			if (player && a_by == player && a_target && MainThread::IsMain() && active) {
				const auto horse = a_target->As<RE::Actor>();
				const auto key = horse && horse->IsAMount() && !NpcSync::StaysInSave(horse) ? NpcSync::KeyOf(horse) : std::nullopt;
				if (key) {
					RE::NiPointer<RE::Actor> rider;
					const HorseRules::PressFacts facts{ .friends = Friends(*key), .dead = horse->IsDead(), .ridden = horse->GetMountedBy(rider) && rider, .busy = Busy(player) };
					switch (HorseRules::OnPress(facts)) {
					case HorseRules::Press::kEngine:
						break;
					case HorseRules::Press::kAsk:
						asks = loan.Press(*key, Clock::now()) || asks;
						return false;
					case HorseRules::Press::kNothing:
						return false;
					}
				}
			}
			return originalActivate(a_this, a_target, a_by, a_arg3, a_object, a_count);
		}

		// ---- a friend's, borrowed ----

		RE::NiPointer<RE::Actor> OurMount()
		{
			RE::NiPointer<RE::Actor> mount;
			const auto               player = RE::PlayerCharacter::GetSingleton();
			return player && player->GetMount(mount) ? mount : RE::NiPointer<RE::Actor>{};
		}

		// Our copy goes, our player off it first, and their own is the last ridden one again.
		void EndLoan()
		{
			const auto last = LastRidden();
			const auto before = lastMount.Before();
			if (const auto was = lastMount.Returned(last, borrowed)) {
				SetLastRidden(*was);
				Pin(borrowed, false);
			} else if (ownPinned && before && last != *before) {
				Pin(*before, false);  // a third one was ridden since: the engine let go of the borrowed one then, not of this
			}
			NpcSync::EndBorrowed();
			borrowed = 0;
			ownPinned = false;
			saved = false;
			getOn = {};
		}

		void TendLoan(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (saved) {
				saved = false;
				if (const auto last = lastMount.AfterSave(LastRidden(), borrowed)) {
					SetLastRidden(*last);
				}
			}
			const auto horse = borrowed != 0 ? NpcSync::Borrowed() : RE::NiPointer<RE::Actor>{};
			const bool there = horse && !horse->IsDead() && !horse->IsDisabled() && !horse->IsDeleted();
			const bool on = there && OurMount().get() == horse.get();
			if (there && loan.Now() == HorseRules::Loan::State::kGettingOn && !on && player && getOn.Tick(horse->GetPosition().GetDistance(player->GetPosition()), Busy(player), a_now)) {
				logs::info("Horses: our player gets on {:08X}, lent by player {} (try {})", borrowed, loan.Horse().spawner, getOn.Tries());
				ActionLog::Did("have our player use", horse);
				horse->ActivateRef(player, 0, nullptr, 0, false);
			}
			if (const auto before = lastMount.Before(); before && *before != 0 && !ownPinned && LastRidden() == borrowed) {
				Pin(*before, true);  // the engine let go of it as our player got on this one
				ownPinned = true;
			}
			if (loan.Tick({ .on = on, .there = there }, a_now) == HorseRules::Loan::Do::kGiveBack) {
				logs::info("Horses: {:08X} goes back to player {}", borrowed, loan.Horse().spawner);
				owes = true;
				EndLoan();
			}
			if (std::exchange(owes, false)) {
				a_send(Protocol::Encode(Protocol::HorseAsk{}), true);
			}
			if (std::exchange(asks, false) && loan.Now() == HorseRules::Loan::State::kAsked) {
				a_send(Protocol::Encode(Protocol::HorseAsk{ loan.Horse().spawner, loan.Horse().id }), true);
			}
		}

		// ---- ours, lent ----

		// Whether the engine keeps it in memory by itself: our player's last ridden one, or the one that is it again in a while.
		bool IsLast(std::uint32_t a_id) { return a_id == LastRidden() || a_id == aside.Aside() || lastMount.Before() == a_id; }

		void ComesBack(std::uint32_t a_id, const Lent& a_was, Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const RE::NiPointer<RE::Actor> horse{ RE::TESForm::LookupByID<RE::Actor>(a_id) };  // held: the move may let go of it
			if (!player || !horse || horse->IsDead() || horse->IsDisabled() || horse->IsDeleted()) {
				logs::warn("Horses: our {:08X} is no longer lent, and {}: left as it is", a_id, !horse ? "isn't in memory here" : "is dead or gone");
				return;
			}
			const auto cell = player->GetParentCell();
			const auto at = player->GetPosition();
			const auto space = SpaceOf(player);
			const bool known = a_was.seenAt && a_now - *a_was.seenAt <= HorseRules::LEFT_KNOWN && a_was.space == space;
			RE::NiPointer<RE::Actor> rider;
			const bool ridden = (horse->GetMountedBy(rider) && rider) || horse->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount);
			const HorseRules::BackFacts facts{
				.leftFrom = known && HorseRules::ByLand(a_was.at.z, LandAt(a_was.at)) ? std::optional{ a_was.at.GetDistance(at) } : std::nullopt,
				.standsFrom = SpaceOf(horse.get()) == space ? std::optional{ horse->GetPosition().GetDistance(at) } : std::nullopt,
				.lastRidden = aside.Aside() == a_id || LastRidden() == a_id,
				.outdoors = cell && !cell->IsInteriorCell(),
				.held = horse->GetCurrentScene() || QuestWants(horse.get()) || ridden,
			};
			const auto back = HorseRules::GoesBack(facts);
			if (back == HorseRules::Back::kStays) {
				logs::info("Horses: our {:08X} is back, where it stood", a_id);
				return;
			}
			auto to = a_was.at;
			if (back == HorseRules::Back::kToUs) {
				const auto heading = player->GetAngleZ();
				to = { at.x - std::sin(heading) * BEHIND, at.y - std::cos(heading) * BEHIND, at.z };
				// On a slope the ground is there; on a bridge or a roof it is far below, and our player's own place is the safe one.
				const auto land = LandAt(to);
				to = HorseRules::ByLand(at.z, land) ? RE::NiPoint3{ to.x, to.y, *land } : at;
			}
			// The scripts' MoveTo with the place itself: the move alone puts it in the right cell, SetPosition after it would not. `to` is by
			// land that is loaded, or our player's own place.
			using MoveFn = void (*)(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*, const RE::NiPoint3&, const RE::NiPoint3&);
			static REL::Relocation<MoveFn> move{ REL::RelocationID(56227, 56626) };  // +A5D370; SE +9AE5C0
			ActionLog::Did("move", horse);
			move(horse.get(), player->GetHandle(), cell, player->GetWorldspace(), Numbers::Point(to, at, "our horse's place"), RE::NiPoint3{ 0.0f, 0.0f, player->GetAngleZ() });
			ActorEngine::NotePlaced(horse.get());
			logs::info("Horses: our {:08X} is back, {}", a_id, back == HorseRules::Back::kToUs ? "at our side" : "where its rider got off");
		}

		void TendLent(const SendFn& a_send, Clock::time_point a_now)
		{
			std::map<std::uint32_t, std::uint32_t> now;
			for (const auto& one : book) {
				if (one.player == ourId && one.by != 0 && one.by != ourId && !oldLoans.Has(one.id)) {
					now[one.id] = one.by;
				}
			}
			for (auto it = lent.begin(); it != lent.end();) {
				if (now.contains(it->first)) {
					++it;
					continue;
				}
				ComesBack(it->first, it->second, a_now);
				if (!IsLast(it->first)) {
					Pin(it->first, false);
				}
				it = lent.erase(it);
			}
			for (const auto& [id, by] : now) {
				auto& one = lent[id];
				if (one.by != by) {
					one = { .by = by };
					Pin(id, true);  // out of a place that unloads it would be gone, and never come back
					logs::info("Horses: our {:08X} is with player {}", id, by);
				}
				if (const auto mount = Riding::MountKeyOf(by); mount && mount->spawner == by) {
					one.ridden = mount;
				}
				const auto shown = one.ridden ? NpcSync::ActorOf(*one.ridden) : RE::NiPointer<RE::Actor>{};
				if (shown && shown->Is3DLoaded()) {
					one.seenAt = a_now;
					one.at = shown->GetPosition();
					one.space = SpaceOf(shown.get());
				}
			}
			const auto before = aside.Aside();
			const auto last = LastRidden();
			const auto set = aside.Tick(last, borrowed, [](std::uint32_t a_id) { return IsLent(a_id); });
			if (before != 0 && last != 0 && last != before && last != borrowed) {
				// Another was ridden meanwhile: the engine would have let go of this one. One a friend has is kept until it is back.
				if (!lent.contains(before)) {
					Pin(before, false);
				}
			}
			if (set) {
				SetLastRidden(*set);
			}
			if (std::exchange(callsBack, false)) {
				for (const auto& [id, one] : lent) {
					logs::info("Horses: our player calls {:08X} back from player {}", id, one.by);
					a_send(Protocol::Encode(Protocol::HorseAsk{ ourId, id }), true);
				}
			}
		}
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> person{ RE::VTABLE_TESNPC[0] };
		pressHooked = VtableHook::Slot<ActivateFn>(person.address(), ACTIVATE_INDEX, &ActivateHook, originalActivate, "Horses", "press on an actor");
		if (!pressHooked) {
			logs::warn("Horses: our player can't ride a friend's horse");
		}
	}

	bool MayPress() { return active && pressHooked; }

	void KeepOpen(const std::vector<std::uint32_t>& a_ids)
	{
		static std::set<std::pair<RE::FormID, RE::FormID>> said;  // who sat on which at the last tick: said once, one still climbing on is there for a while
		std::set<std::pair<RE::FormID, RE::FormID>>        on;
		open.Assign(a_ids);
		for (const auto id : a_ids) {
			const auto               horse = RE::TESForm::LookupByID<RE::Actor>(id);
			RE::NiPointer<RE::Actor> rider;
			if (!horse || !horse->GetMountedBy(rider) || !rider || rider->IsPlayerRef() || RemotePlayers::IsStandInId(rider->GetFormID()) || NpcSync::OthersCopy(rider.get())) {
				continue;
			}
			if (on.emplace(rider->GetFormID(), id); !said.contains({ rider->GetFormID(), id })) {
				logs::info("Horses: our NPC {:08X} got on a friend's horse {:08X}: off it", rider->GetFormID(), id);
			}
			rider->StopInteractingQuick(true);  // engine-direct: at once, a friend may ride it in the next moment, +6AC260
		}
		said = std::move(on);
	}

	void CallBack() { callsBack = active && !lent.empty(); }

	bool AnyLent() { return active && !lent.empty(); }

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		book.clear();
		said.reset();
		nextLook = {};
		active = true;
	}

	void Heard(const Protocol::HorseOwners& a_msg)
	{
		if (active) {
			book = a_msg.horses;
			if (anew) {
				oldLoans.Loaded(LentInBook());  // said before the server heard that our player loaded a world
			}
			oldLoans.Heard(LentInBook());
		}
	}

	void Answered(const Protocol::HorseAnswer& a_msg)
	{
		if (!active) {
			return;
		}
		const Protocol::NpcKey horse{ .id = a_msg.id, .spawner = a_msg.owner };
		if (a_msg.word == Protocol::HorseWord::kEnded) {
			if (loan.Ended(horse)) {
				logs::info("Horses: the loan of player {}'s {:08X} is over: the server ended it", a_msg.owner, a_msg.id);
				Notice("horse.ended", a_msg.owner);
				EndLoan();
			}
			return;
		}
		const bool asked = loan.Now() == HorseRules::Loan::State::kAsked && loan.Horse() == horse;
		const auto now = Clock::now();
		switch (loan.Answered(horse, a_msg.word == Protocol::HorseWord::kLent, now)) {
		case HorseRules::Loan::Do::kGetOn:
			lastMount.Borrowed(aside.Aside() != 0 && LastRidden() == 0 ? aside.Aside() : LastRidden());  // ours that a friend has is ours still
			borrowed = NpcSync::Borrow(horse);  // none here any more: the next tick gives it back
			getOn.Begin(now);
			logs::info("Horses: player {}'s {:08X} is lent to us: our copy {:08X}", a_msg.owner, a_msg.id, borrowed);
			break;
		case HorseRules::Loan::Do::kGiveBack:
			owes = true;
			break;
		case HorseRules::Loan::Do::kNothing:
			break;
		}
		if (asked && (a_msg.word == Protocol::HorseWord::kRidden || a_msg.word == Protocol::HorseWord::kTaken)) {
			Notice("horse.taken", a_msg.owner);
		} else if (asked && a_msg.word == Protocol::HorseWord::kUnknown) {
			Notice("horse.ended", a_msg.owner);  // called back from us a moment ago, or not theirs any more
		}
	}

	bool IsLent(std::uint32_t a_id) { return lent.contains(a_id) && !(OurMount() && OurMount()->GetFormID() == a_id); }

	bool Friends(const Protocol::NpcKey& a_key)
	{
		return active && a_key.spawner != 0 && a_key.spawner != ourId &&
		       std::ranges::any_of(book, [&](const Protocol::HorseOwner& a_one) { return a_one.player == a_key.spawner && a_one.id == a_key.id; });
	}

	std::uint32_t LentTo(const Protocol::NpcKey& a_key)
	{
		const auto it = std::ranges::find_if(book, [&](const Protocol::HorseOwner& a_one) { return a_one.player == a_key.spawner && a_one.id == a_key.id; });
		return active && a_key.spawner != 0 && it != book.end() ? it->by : 0;
	}

	bool Name(RE::Actor* a_actor)
	{
		if (!active || !a_actor || !a_actor->IsAMount()) {
			return false;
		}
		return Note(a_actor->GetFormID(), Read(a_actor, LastRidden(), RE::TESForm::LookupByID<RE::TESFaction>(PLAYER_HORSES)));
	}

	bool Named(std::uint32_t a_id) { return named.contains(a_id); }

	bool IsUnseen(std::uint32_t a_id) { return unseen.Has(a_id); }

	void KeepUnseen(const std::set<std::uint32_t>& a_near)
	{
		if (!OutOfSight::Ready()) {
			return;
		}
		const auto now = Clock::now();
		auto       ids = a_near;
		ids.merge(unseen.Known());
		for (const auto& [id, one] : lent) {
			ids.insert(id);
		}
		for (const auto id : ids) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!actor || actor->IsDeleted() || actor->IsDisabled()) {
				unseen.Forget(id);
				continue;
			}
			const bool was = unseen.Has(id);
			const bool drawn = actor->Is3DLoaded();
			// The one our player rode last stays: they left it there and may want it again.
			const bool free = id != LastRidden() && !actor->GetCurrentScene() && Followers::Free(actor);
			// Ours that a friend rides goes whatever else holds it, but not from under somebody who sits on it here.
			RE::NiPointer<RE::Actor> rider;
			const bool               away = IsLent(id) && !(actor->GetMountedBy(rider) && rider);
			const HorseRules::RefFacts facts{ .ours = Named(id), .lent = away, .friendsNear = true, .free = free, .needed = QuestWants(actor) };
			const bool apart = !actor->IsDead() && HorseRules::ShownAs(facts) == HorseRules::Shown::kUnseen;
			const bool is = unseen.Tend(id, { .copyNear = (away || a_near.contains(id)) && drawn, .apart = apart, .drawn = drawn, .free = true, .fighting = !was && !away && actor->IsInCombat() }, now);
			if (is != was) {
				logs::info("Horses: our world's {:08X} is {}", id, is ? (away ? "out of sight: a friend rides it" : "out of sight: a friend's own of the same is near") : "back in sight, where it was");
			}
		}
		OutOfSight::KeepHorses(unseen.Known());
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		if (!active || !LocalPlayer::InWorld()) {
			return;
		}
		TendLoan(a_send, now);
		TendLent(a_send, now);
		if (now < nextLook) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		LookForOurs();
		const bool news = !said || *said != known;
		if (news || now - saidAt >= SAY_AGAIN) {
			if (news && (said || !known.empty())) {
				logs::info("Horses: our player's are {}", Describe());
			}
			a_send(Protocol::Encode(Protocol::Horses{ { known.begin(), known.end() }, std::exchange(anew, false), !OutOfSight::Ready() }), true);
			said = known;
			saidAt = now;
		}
	}

	void Loaded() { sitsOnNothing.Loaded(); }

	void Tick()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto state = player && LocalPlayer::InWorld() ? player->AsActorState() : nullptr;
		if (!state) {
			return;
		}
		const auto mount = OurMount();
		const HorseRules::SitsOnNothing::See see{ .sitting = state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal,
			.mount = mount && !mount->IsDisabled() && !mount->IsDeleted(),
			.furniture = static_cast<bool>(player->GetOccupiedFurniture()) };
		if (sitsOnNothing.Tick(see, Clock::now())) {
			logs::warn("Horses: our player sits on nothing after the load: got up");
			player->StopInteractingQuick(true);  // engine-direct: the slow way off plays with the mount, and there is none, +6AC260
		}
	}

	void BeforeSave()
	{
		if (const auto last = lastMount.ForSave(LastRidden(), borrowed)) {
			SetLastRidden(*last);
			saved = true;
		}
		if (const auto last = aside.ForSave(LastRidden())) {
			SetLastRidden(*last);  // set aside again at the next tick
		}
	}

	void ForgetWorld()
	{
		owes = loan.Drop() || owes;  // said with the next frame: the world the copy was in is gone, and no copy to take away
		lastMount.Forget();
		getOn = {};
		borrowed = 0;
		ownPinned = false;
		saved = false;
		asks = false;
		lent.clear();
		callsBack = false;
		aside.Forget();
		oldLoans.Loaded(LentInBook());
		known.clear();
		ours.clear();
		named.clear();
		unseen.Clear();
		OutOfSight::KeepHorses({});
		said.reset();
		tooMany = 0;
		inUse = 0;
		anew = true;
		nextLook = {};
	}

	void Clear()
	{
		if (loan.Drop()) {
			EndLoan();
		}
		if (const auto last = aside.ForSave(LastRidden())) {
			SetLastRidden(*last);
		}
		for (const auto& [id, one] : lent) {
			if (!IsLast(id)) {
				Pin(id, false);
			}
		}
		const bool heardOf = !anew;
		ForgetWorld();
		anew = !heardOf;  // the same world goes on: back in the session, a friend still rides ours
		oldLoans.Forget();
		open.Assign({});
		active = false;
		ourId = 0;
		owes = false;
		book.clear();
	}

	std::string Command(std::string_view)
	{
		std::string all;
		std::string hidden;
		for (const auto id : unseen.Known()) {
			hidden += std::format("{}{:08X}", hidden.empty() ? "" : ",", id);
		}
		for (const auto& one : book) {
			all += std::format("{}{}:{:08X}:{}", all.empty() ? "" : ",", one.player, one.id, one.by);
		}
		std::string away;
		for (const auto& [id, one] : lent) {
			away += std::format("{}{:08X}:{}", away.empty() ? "" : ",", id, one.by);
		}
		static constexpr std::array<std::string_view, 4> STATES{ "none", "asked", "getting-on", "riding" };
		return std::format("us={} ours={} last={:08X} inuse={:08X} unseen={} owners={} loan={} horse={}:{:08X} copy={:08X} on={} tries={} before={:08X} lent={} aside={:08X} press={}", ourId, Describe(),
			LastRidden(), inUse, hidden.empty() ? "none" : hidden, all.empty() ? "none" : all, STATES[std::to_underlying(loan.Now())], loan.Horse().spawner, loan.Horse().id, borrowed,
			borrowed != 0 && OurMount() && OurMount()->GetFormID() == borrowed ? 1 : 0, getOn.Tries(), lastMount.Before().value_or(0), away.empty() ? "none" : away, aside.Aside(), pressHooked ? 1 : 0);
	}
}
