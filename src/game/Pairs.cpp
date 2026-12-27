#include "game/Pairs.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "game/Allies.h"
#include "game/Furniture.h"
#include "game/CallHook.h"
#include "game/HookTarget.h"
#include "game/NpcSync.h"
#include "game/PairRules.h"
#include "game/PeaceRules.h"
#include "game/RemotePlayers.h"
#include "game/Riding.h"
#include "game/StateBuffer.h"
#include "net/FormsCommand.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Pairs
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using namespace std::chrono_literals;
		using Side = Protocol::PairSide;
		using Shown = PairRules::Shown;
		using Verdict = PairRules::Verdict;

		// Pair events the hooks heard, for the tick to say (each by the next frame).
		constexpr std::size_t MAX_NOTED = 64;

		std::atomic<bool>          active{ false };
		std::atomic<std::uint32_t> ourId{ 0 };

		// ---- what the graph notify hooks (any thread) and the tick share ----
		struct NotedEvent
		{
			RE::FormID        id = 0;  // looked up by the tick (no handle made on a job thread)
			std::string       event;
			Clock::time_point at;
		};
		std::mutex                                           lock;
		std::vector<NotedEvent>                              noted;           // attackers' events to say
		std::unordered_map<RE::FormID, Clock::time_point>    lastPairEvent;   // each actor's last pair event
		PairRules::KillMoves                                 killMoves;       // whose kill move each victim is in or was just in (KillBy)
		std::atomic<bool>                                    anyPairEvent{ false };
		std::atomic<std::uint64_t>                           eventsKept{ 0 };  // graph events not sent: an actor in a pair
		std::atomic<std::uint64_t>                           notedLost{ 0 };
		std::array<std::atomic<std::uint64_t>, 4>            heardByRole{};    // none, attacker, victim, end

		// ---- actors held by pairs played here: written by the tick, read by the update hooks with no lock ----
		PeaceRules::IdSet<PairRules::MAX_HELD> heldIds;
		std::atomic<bool>                      anyHeld{ false };
		PeaceRules::IdSet<PairRules::MAX_HELD> laidBy;  // attackers of friends' kill moves whose victim was laid down in it
		std::atomic<std::uint64_t>             stopsKept{ 0 };

		// ---- the tick's own ----
		struct Played
		{
			std::uint32_t                  sender = 0;
			RE::ActorHandle                attacker;
			RE::ActorHandle                victim;
			RE::FormID                     attackerId = 0;
			RE::FormID                     victimId = 0;
			std::uint32_t                  attackerPlayer = 0;  // a stand-in's player (0: a copy or an NPC we run)
			std::uint32_t                  victimPlayer = 0;
			bool                           kill = false;
			bool                           took = false;
			// A pair the engine plays here on one of ours (the attacker side here) with a copy (the victim side): only the
			// copy is held, so its runner's states do not pull it out of the engine's pairing (HoldPartner).
			bool                           ours = false;
			bool                           sawA = false;  // the attacker side was seen in it (its kill move flag)
			bool                           sawV = false;  // ... the victim side
			float                          apartMax = -1.0f;  // u: the most the two were apart while both were in it (-1: never both)
			PairRules::Apart               apart;             // ... and at its begin, a second in, at its end
			PairRules::Alone               alone;  // the attacker out of it, the victim alive and still in it
			std::optional<bool>            inNow;  // Tend: either actor in it now (none: an actor is gone)
			Clock::time_point              since;
			std::optional<Clock::time_point> laidAt;  // its victim laid down in it (VictimLaid)
			std::string                    event;
		};
		std::vector<Played> played;
		// Victims of our kill moves on copies, let go: killed at `at` if the move did not do it (PairRules::LateKill).
		struct Owed
		{
			RE::ActorHandle   attacker;
			RE::ActorHandle   victim;
			Clock::time_point at{};
			std::string       event;
		};
		std::vector<Owed> owed;
		std::string         lastHoldTheirs = "none";  // the last pair played here that was let go (`pairs holds`)
		std::string         lastHoldOurs = "none";    // ... the last copy held as our actor's partner

		std::size_t HeldCount()
		{
			std::size_t n = 0;
			for (const auto& pair : played) {
				n += pair.ours ? 1 : 2;
			}
			return n;
		}

		PairRules::Outbox     outbox;
		PairRules::Inbox      inbox;
		PairRules::EventIndex index;

		// The load order's paired idles (an attacker's event), for `pairs find`.
		struct Idle
		{
			RE::FormID  id = 0;
			std::string event;
			std::string editor;
		};
		std::vector<Idle> idles;

		std::unordered_map<RE::FormID, Clock::time_point> flagSince;    // ours in a kill move, since
		std::unordered_set<RE::FormID>                    flagTried;    // ... and judged by its flag once
		std::unordered_set<RE::FormID>                    partnerHeld;  // ... and its copy partner held once (HoldPartner)
		PairRules::IdleMemory                             idleMemory;   // ours' idles at rest (JudgeByFlag's freshness)

		struct Counts
		{
			std::uint64_t byEvent = 0, byFlag = 0, ambiguous = 0, notPaired = 0, stale = 0, heldNotSaid = 0, noPartner = 0, victimStandIn = 0, alliesSpared = 0, unshared = 0, tooFar = 0, gone = 0;
			std::uint64_t copyHolds = 0, copyHoldsEnded = 0, holdFull = 0;
			std::uint64_t heard = 0, failed = 0, took = 0, ended = 0, noTake = 0, gaveUp = 0, cut = 0, released = 0, playedOnOurs = 0;
			PairRules::KindCounts    said;
			PairRules::KindCounts    playedKinds;
			PairRules::VerdictCounts verdicts;
		};
		Counts counts;

		std::string lastSaid = "none";
		std::string lastPlayed = "none";

		std::string SideText(const Side& a_side)
		{
			if (a_side.player != 0) {
				return std::format("player:{}", a_side.player);
			}
			return a_side.npc.IsSpawn() ? std::format("npc:{:08X}@{}", a_side.npc.id, a_side.npc.spawner) : std::format("npc:{:08X}", a_side.npc.id);
		}

		std::string PairText(const Protocol::Pair& a_pair)
		{
			return std::format("attacker={} victim={} idle={:08X} event={} kind={}", SideText(a_pair.attacker), SideText(a_pair.victim), a_pair.idle, a_pair.event,
				PairRules::NameOf(PairRules::KindOf(a_pair.flags)));
		}

		void Publish()
		{
			std::vector<std::uint32_t> ids;
			std::vector<std::uint32_t> attackers;
			ids.reserve(played.size() * 2);
			for (const auto& pair : played) {
				if (pair.laidAt) {
					attackers.push_back(pair.attackerId);
				}
				if (!pair.ours) {
					ids.push_back(pair.attackerId);
				}
				ids.push_back(pair.victimId);
			}
			if (!heldIds.Assign(ids)) {
				// (never: a friend's pair is not played and a copy not held past MAX_HELD)
				logs::warn("Pairs: more actors held by pairs than {}: the rest are placed by their states", PairRules::MAX_HELD);
			}
			static_cast<void>(laidBy.Assign(attackers));  // (never more than are held)
			anyHeld.store(!played.empty(), std::memory_order_release);
		}

		void LetGoAll()
		{
			counts.released += played.size();
			played.clear();
			Publish();
		}

		// ---- the actors ----

		// The idle a_actor's process played last (none: no process, or none played).
		RE::TESIdleForm* LastIdle(RE::Actor* a_actor)
		{
			const auto process = a_actor ? a_actor->GetActorRuntimeData().currentProcess : nullptr;
			return process && process->middleHigh ? process->middleHigh->lastIdlePlayed : nullptr;
		}

		std::string_view EventOf(const RE::TESIdleForm* a_idle)
		{
			return a_idle && a_idle->animEventName.c_str() ? std::string_view{ a_idle->animEventName.c_str() } : std::string_view{};
		}

		// The victim the engine marked in a kill move by a_actor: on a "pa_Kill" event the graph's handler (+6E2250 at 1.7.104,
		// ID 38048 +63D0F0 at 1.5.97) calls SetInKillMove (+6CC740, ID 37659 +6280D0) on the attacker with no one and on the
		// event's target with the attacker, which sets its kill move flag and its myKiller to the attacker. A kill move the
		// player does, or one not begun from combat (the rig's dev play), has no process target; this one is the engine's own.
		RE::NiPointer<RE::Actor> MarkedVictimOf(RE::Actor* a_actor)
		{
			const auto marked = [&](RE::Actor* a_other) {
				if (!a_other || a_other == a_actor || !a_other->IsInKillMove()) {
					return false;
				}
				const auto killer = a_other->GetActorRuntimeData().myKiller.get();
				return killer && killer.get() == a_actor;
			};
			if (const auto player = RE::PlayerCharacter::GetSingleton(); marked(player)) {
				return RE::NiPointer<RE::Actor>{ player };
			}
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
					for (const auto& handle : *handles) {
						if (auto other = handle.get(); other && marked(other.get())) {
							return other;
						}
					}
				}
			}
			return {};
		}

		// The other actor of a pair a_actor is in: its process's target, else the victim the engine marked as its kill move's.
		// The process's target (AIProcess +0x114) is a handle to any reference, not only an actor: an NPC at a furniture
		// has the furniture. CommonLib's Actor::LookupByHandle casts what it finds unchecked, and reading such a "partner"'s
		// process crashed the tick (the rig at 12:58, pairs: 000D2C52, no actor, read as one).
		RE::NiPointer<RE::Actor> PartnerOf(RE::Actor* a_actor)
		{
			const auto process = a_actor ? a_actor->GetActorRuntimeData().currentProcess : nullptr;
			if (process && process->target != 0) {
				if (const auto ref = RE::TESObjectREFR::LookupByHandle(process->target)) {
					if (const auto partner = ref->As<RE::Actor>(); partner && partner != a_actor) {
						return RE::NiPointer<RE::Actor>{ partner };
					}
				}
			}
			return a_actor ? MarkedVictimOf(a_actor) : RE::NiPointer<RE::Actor>{};
		}

		// The side a_actor is as this game says its own: our player, or an NPC this game runs.
		std::optional<Side> OursOf(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			if (a_actor == a_player) {
				return Side{ .player = ourId.load() };
			}
			if (const auto key = NpcSync::KeyOf(a_actor); key && NpcSync::RunnerOf(*key) == ourId.load()) {
				return Side{ .npc = *key };
			}
			return std::nullopt;
		}

		enum class How : std::uint8_t
		{
			kEvent,
			kFlag,
		};

		bool HeldHere(RE::FormID a_id)
		{
			return std::ranges::any_of(played, [&](const Played& a_pair) { return a_pair.victimId == a_id || (!a_pair.ours && a_pair.attackerId == a_id); });
		}

		void SeenKillMove(RE::FormID a_victim, RE::FormID a_attacker, bool a_ours, Clock::time_point a_now)
		{
			std::scoped_lock l{ lock };
			killMoves.Seen(a_victim, a_attacker, a_ours, a_now);
		}

		// How far from its attacker a victim may stand: two people's reach, more for bigger bodies (the engine's own bounds).
		float ReachOf(RE::Actor* a_attacker, RE::Actor* a_victim)
		{
			const auto half = [](RE::Actor* a_actor) {
				const auto from = a_actor->GetBoundMin();
				const auto to = a_actor->GetBoundMax();
				return (std::max)({ std::fabs(from.x), std::fabs(from.y), std::fabs(to.x), std::fabs(to.y) });
			};
			return PairRules::PAIR_REACH + PairRules::MoreReach(half(a_attacker), half(a_victim));
		}

		// The engine plays a pair here on a_ours (our player or an NPC we run) and a_partner. When a_partner is a copy (an
		// NPC another game runs, placed by its runner's states: the victim of our player's sneak kill on an NPC the other
		// game runs, of our follower's kill move, or one handed over mid-move), it is held like a friend's pair played here:
		// not placed, its walk not told and its runner's actions dropped (NpcSync::UpdateCopy), the engine's update run, by
		// HoldStep's rules. True when it is held now (or was already).
		bool HoldPartner(RE::Actor* a_ours, RE::Actor* a_partner, std::string_view a_event, bool a_kill, Clock::time_point a_now)
		{
			if (!a_ours || !a_partner || !NpcSync::Mirrored(a_partner)) {
				return false;
			}
			if (!(a_ours->GetPosition().GetDistance(a_partner->GetPosition()) <= ReachOf(a_ours, a_partner))) {
				return false;  // marked, but too far to be in it (Say)
			}
			const auto id = a_partner->GetFormID();
			if (HeldHere(id)) {
				return true;
			}
			if (HeldCount() + 1 > PairRules::MAX_HELD) {
				++counts.holdFull;
				logs::info("Pairs: {:08X} in a pair with {:08X} here, not held: {} actors held already", id, a_ours->GetFormID(), PairRules::MAX_HELD);
				return false;
			}
			played.push_back({ .attacker = a_ours->GetHandle(),
				.victim = a_partner->GetHandle(),
				.attackerId = a_ours->GetFormID(),
				.victimId = id,
				.kill = a_kill,
				.ours = true,
				.since = a_now,
				.event = std::string{ a_event } });
			Publish();
			if (a_kill) {
				SeenKillMove(id, a_ours->GetFormID(), true, a_now);
			}
			++counts.copyHolds;
			logs::info("Pairs: the copy {:08X} held while in a pair with {:08X} here ({})", id, a_ours->GetFormID(), a_event.empty() ? "by its flag" : a_event);
			return true;
		}

		// A pair of ours not said, and why: the first few logged (the counts in `pairs` say how many).
		std::uint64_t notSaidTold = 0;
		void NotSaid(RE::Actor* a_actor, std::string_view a_event, How a_how, std::string_view a_why)
		{
			if (++notSaidTold <= 20) {
				logs::info("Pairs: {:08X}'s {} not said ({}): {}", a_actor->GetFormID(), a_event.empty() ? "-" : a_event, a_how == How::kFlag ? "by its flag" : "by its event", a_why);
			}
		}

		// Events heard with no partner yet, asked again each tick for PairRules::PARTNER_WAIT.
		std::vector<NotedEvent> waiting;

		// a_actor (ours) began a pair, by a_event: said, with its partner as the session names it.
		void Say(RE::Actor* a_actor, const Side& a_side, std::string_view a_event, How a_how, Clock::time_point a_now, Clock::time_point a_heard = {})
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto partner = PartnerOf(a_actor);
			if (!partner && a_how == How::kEvent && PairRules::PartnerWaits(a_heard == Clock::time_point{} ? a_now : a_heard, a_now)) {
				waiting.push_back({ a_actor->GetFormID(), std::string{ a_event }, a_heard == Clock::time_point{} ? a_now : a_heard });
				return;
			}
			if (!partner) {
				++counts.noPartner;
				NotSaid(a_actor, a_event, a_how, "no partner: its process has no target");
				return;
			}
			// The engine marks both of a kill move wherever they stand, and plays it on the attacker alone when the other is out of
			// its reach: no pair, and nothing to show.
			if (const auto apart = a_actor->GetPosition().GetDistance(partner->GetPosition()), reach = ReachOf(a_actor, partner.get()); !(apart <= reach)) {
				++counts.tooFar;
				NotSaid(a_actor, a_event, a_how, std::format("its partner {:08X} is {:.0f} u away, past {:.0f}", partner->GetFormID(), apart, reach));
				return;
			}
			const bool kill = a_actor->IsInKillMove() || partner->IsInKillMove() || PairRules::Lower(a_event).find("killmove") != std::string::npos;
			// A copy partner is held from now, whatever is said (the engine's pairing places it here, not its runner's states).
			HoldPartner(a_actor, partner.get(), a_event, kill, a_now);
			if (kill && Allies::Between(a_actor, partner.get())) {
				// Ours on a friend's companion: friendly fire is off. It dies neither here (NpcSync's kill hook) nor there.
				++counts.alliesSpared;
				NotSaid(a_actor, a_event, a_how, "a friend's companion");
				return;
			}
			Side victim;
			if (partner.get() == player) {
				victim.player = ourId.load();
			} else if (RemotePlayers::PlayerOf(partner.get()) != 0) {
				// A friend's stand-in. An NPC here may fight one (PeaceRules::Foe), but no kill move is picked on it (PickKillHook).
				++counts.victimStandIn;
				NotSaid(a_actor, a_event, a_how, "its partner is a friend's stand-in");
				return;
			} else if (const auto key = NpcSync::KeyOf(partner.get())) {
				victim.npc = *key;
			} else {
				++counts.unshared;  // an actor the session does not share (a quest's, made as it ran)
				NotSaid(a_actor, a_event, a_how, std::format("its partner {:08X} is not shared", partner->GetFormID()));
				return;
			}
			Protocol::Pair pair{ .attacker = a_side, .victim = victim, .sentMs = Protocol::SentMs(a_now), .event = std::string{ a_event } };
			if (pair.event.size() > Protocol::MAX_EVENT_NAME) {
				pair.event.resize(Protocol::MAX_EVENT_NAME);
			}
			// The idle: the one its process played last when it is this event's; else the load order's by the event.
			if (const auto last = LastIdle(a_actor); last && PairRules::Lower(EventOf(last)) == PairRules::Lower(a_event)) {
				pair.idle = last->GetFormID();
			} else {
				pair.idle = index.Find(a_event).value_or(0);
			}
			pair.flags = static_cast<std::uint8_t>((kill ? Protocol::kPairKill : 0) | (a_actor->IsSneaking() ? Protocol::kPairSneak : 0));
			const auto at = a_actor->GetPosition();
			pair.x = at.x;
			pair.y = at.y;
			pair.z = at.z;
			pair.heading = a_actor->GetAngleZ();
			if (!Protocol::PairHolds(pair)) {
				NotSaid(a_actor, a_event, a_how, "the pair does not hold (Protocol::PairHolds)");
				return;
			}
			if (outbox.Say(pair, a_now)) {
				++(a_how == How::kEvent ? counts.byEvent : counts.byFlag);
				counts.said.Add(PairRules::KindOf(pair.flags));
				lastSaid = PairText(pair);
				logs::info("Pairs: said {}{}", lastSaid, a_how == How::kFlag ? " (by its kill move flag)" : "");
			}
		}

		void SayOurs(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			std::vector<NotedEvent> fresh;
			fresh.swap(waiting);
			{
				std::scoped_lock l{ lock };
				fresh.insert(fresh.end(), std::make_move_iterator(noted.begin()), std::make_move_iterator(noted.end()));
				noted.clear();
				std::erase_if(lastPairEvent, [&](const auto& a_entry) { return a_now - a_entry.second > PairRules::EVENT_HOLD; });
				anyPairEvent.store(!lastPairEvent.empty(), std::memory_order_release);
			}
			for (const auto& one : fresh) {
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(one.id);
				if (!actor) {
					++counts.gone;
					continue;
				}
				// One a pair played here holds is in a friend's pair (an NPC we run, its victim): never said back.
				if (Held(actor)) {
					++counts.heldNotSaid;
					continue;
				}
				if (const auto side = OursOf(actor, player)) {
					Say(actor, *side, one.event, How::kEvent, a_now, one.at);
				}
			}
			// Ours: each one's idle at rest noted (JudgeByFlag's freshness), and each in a kill move its copy partner held
			// (HoldPartner) and, when its event was never heard, said by the idle its process played last.
			std::vector<RE::NiPointer<RE::Actor>> ours;
			if (player) {
				ours.emplace_back(player);
			}
			for (auto& [key, actor] : NpcSync::RunActors()) {
				if (actor) {
					ours.push_back(actor);
				}
			}
			std::unordered_set<RE::FormID> oursIds;
			std::unordered_set<RE::FormID> inKill;
			for (const auto& actor : ours) {
				const auto id = actor->GetFormID();
				const bool up = actor->IsInKillMove();
				const auto idle = LastIdle(actor.get());
				oursIds.insert(id);
				idleMemory.Note(id, up, idle ? idle->GetFormID() : 0, PairRules::RoleOf(EventOf(idle)) == PairRules::Role::kAttacker);
				if (up) {
					inKill.insert(id);
				}
			}
			idleMemory.Forget([&](std::uint32_t a_id) { return !oursIds.contains(a_id); });
			const auto flagSideOf = [&](RE::Actor* a_actor) {
				const auto idle = LastIdle(a_actor);
				PairRules::FlagSide side{ .idle = idle ? idle->GetFormID() : 0, .event = EventOf(idle), .inKillMove = a_actor->IsInKillMove(), .held = Held(a_actor) };
				if (OursOf(a_actor, player)) {
					side.fresh = idleMemory.Fresh(a_actor->GetFormID(), side.idle);
				}
				return side;
			};
			for (const auto& actor : ours) {
				const auto id = actor->GetFormID();
				if (!inKill.contains(id)) {
					continue;
				}
				const auto since = flagSince.try_emplace(id, a_now).first->second;
				const auto partner = PartnerOf(actor.get());
				// Its copy partner held once while its flag is up (from its say, or now: our follower's kill move, a hand-over).
				if (partner && !partnerHeld.contains(id) && (HoldPartner(actor.get(), partner.get(), EventOf(LastIdle(actor.get())), true, a_now) || HeldHere(partner->GetFormID()))) {
					partnerHeld.insert(id);
				}
				const auto side = OursOf(actor.get(), player);
				if (!side || flagTried.contains(id) || a_now - since < PairRules::FLAG_GRACE || outbox.SaidLately(*side, a_now) || outbox.VictimLately(*side, a_now)) {
					continue;
				}
				flagTried.insert(id);
				const auto own = flagSideOf(actor.get());
				const auto other = partner ? flagSideOf(partner.get()) : PairRules::FlagSide{};
				switch (PairRules::JudgeByFlag(own, other)) {
				case PairRules::ByFlag::kSay:
					Say(actor.get(), *side, own.event, How::kFlag, a_now);
					break;
				case PairRules::ByFlag::kAmbiguous:
					++counts.ambiguous;
					NotSaid(actor.get(), own.event, How::kFlag, "ambiguous: its partner's last idle is a pair's too");
					break;
				case PairRules::ByFlag::kNotPaired:
					++counts.notPaired;
					NotSaid(actor.get(), own.event, How::kFlag, std::format("its last idle {:08X} is no pair's attacker idle", own.idle));
					break;
				case PairRules::ByFlag::kStale:
					++counts.stale;
					NotSaid(actor.get(), own.event, How::kFlag, std::format("its last idle {:08X} is not fresh (the same since its flag was last down)", own.idle));
					break;
				case PairRules::ByFlag::kHeld:
					++counts.heldNotSaid;
					break;
				}
			}
			std::erase_if(flagSince, [&](const auto& a_entry) { return !inKill.contains(a_entry.first); });
			std::erase_if(flagTried, [&](RE::FormID a_id) { return !inKill.contains(a_id); });
			std::erase_if(partnerHeld, [&](RE::FormID a_id) { return !inKill.contains(a_id); });
			outbox.Prune(a_now);
			for (auto& msg : outbox.Take()) {
				a_send(Protocol::Encode(msg), true);
			}
		}

		// ---- a friend's ----

		struct Here
		{
			Shown                    shown = Shown::kNone;
			RE::NiPointer<RE::Actor> actor;
			std::uint32_t            player = 0;  // a stand-in's player
			std::string              why;         // shown is kNone: why, for the log
		};

		// Why the one a side names is not shown here.
		std::string WhyNone(const Side& a_side, RE::Actor* a_actor)
		{
			if (a_actor) {
				return a_actor->IsDisabled() ? "disabled here" : "not drawn here";
			}
			if (a_side.player != 0) {
				return "no stand-in here";
			}
			if (a_side.npc.IsSpawn()) {
				return "no copy of it here";
			}
			const auto own = RE::TESForm::LookupByID<RE::Actor>(a_side.npc.id);
			if (!own) {
				return "no such actor here";
			}
			const auto cell = own->GetParentCell();
			return std::format("this game's own is {}{}", own->IsDisabled() ? "disabled" : own->Is3DLoaded() ? "drawn, no copy" : "not loaded",
				cell ? std::format(", in cell {:08X}", cell->GetFormID()) : std::string{});
		}

		Here HereOf(const Side& a_side)
		{
			Here here;
			if (a_side.player != 0) {
				if (a_side.player == ourId.load()) {
					here.shown = Shown::kOurPlayer;
					here.actor = RE::NiPointer<RE::Actor>{ RE::PlayerCharacter::GetSingleton() };
					return here;
				}
				here.actor = RemotePlayers::StandInOf(a_side.player);
				here.shown = here.actor ? Shown::kStandIn : Shown::kNone;
				here.player = a_side.player;
			} else {
				here.actor = NpcSync::ActorOf(a_side.npc);
				here.shown = !here.actor ? Shown::kNone : NpcSync::RunnerOf(a_side.npc) == ourId.load() ? Shown::kRunHere : Shown::kCopy;
			}
			if (!here.actor || here.actor->IsDisabled() || !here.actor->Is3DLoaded()) {
				here = { .why = WhyNone(a_side, here.actor.get()) };
			}
			return here;
		}

		bool Busy(RE::Actor* a_actor)
		{
			return a_actor->IsInKillMove() || Held(a_actor) || Furniture::Held(a_actor) || Riding::Seated(a_actor) || a_actor->IsOnMount();
		}

		RE::TESIdleForm* IdleFor(const Protocol::Pair& a_pair)
		{
			if (a_pair.idle != 0) {
				if (const auto idle = RE::TESForm::LookupByID<RE::TESIdleForm>(a_pair.idle)) {
					return idle;
				}
			}
			const auto id = index.Find(a_pair.event);
			return id ? RE::TESForm::LookupByID<RE::TESIdleForm>(*id) : nullptr;
		}

		// What the engine's play of an idle asks of an actor first (+6F0A20; SE +64B140), for the log when it refuses.
		std::string StateText(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			const auto package = a_actor->GetCurrentPackage();
			const auto idle = LastIdle(a_actor);
			return std::format("{:08X} (sit {}, knock {}, life {}, weapon {}, process {}, package {:08X}, last idle {:08X})", a_actor->GetFormID(),
				state ? static_cast<int>(state->GetSitSleepState()) : -1, state ? static_cast<int>(state->GetKnockState()) : -1,
				state ? static_cast<int>(state->GetLifeState()) : -1, state ? static_cast<int>(state->GetWeaponState()) : -1,
				process ? static_cast<int>(process->processLevel.underlying()) : -1, package ? package->GetFormID() : 0, idle ? idle->GetFormID() : 0);
		}

		// ---- the room for a pair ----
		// Before a pair plays, the engine asks whether the one placed against the other has a clear way to its place there and room
		// in it: +54E170 (ID 32792; SE +4EBAD0, 32039), called by the pair's begin (+54FAC0), asks that body's controller
		// (+1063E80, ID 78260; SE +DBE770, 76421) for walls, furniture and ground (+10669F0: other bodies do not count), and a no
		// refuses the whole pair. The one call there is hooked. A pair can begin on another thread, once its clip is loaded
		// (+703360), so the two bodies are remembered, not the call.
		using RoomFn = bool (*)(void*, const float*, const std::uint8_t*, bool);
		RoomFn                     originalRoom = nullptr;
		std::mutex                 roomLock;
		PairRules::RoomLent        roomLent;
		std::atomic<std::uint64_t> roomNone{ 0 };    // times the engine found no room for a pair's body
		std::atomic<std::uint64_t> roomGiven{ 0 };   // ... and the pair was a friend's: played all the same
		std::atomic<std::uint64_t> handBacks{ 0 };     // bodies a pair gave back to their states (NoteHandBack)
		std::atomic<std::uint64_t> handBacksFar{ 0 };  // ... too far off for a way back: put in place at once
		std::atomic<std::uint64_t> lifted{ 0 };        // ... still under their place at its end: put there

		// ---- which of the engine's checks said no ----
		// While it is asked to play a pair (PlayPaired): what the begin's check of place answered (+54E170, one call of it, in
		// +54FAC0, ID 32803; SE +4ED090, 32049), with how many clips the pair had (its list's count, +0x70 in both), whether room
		// was wanting, and which event a graph did not take (Answered, from the graph notify hooks).
		using PlaceFn = bool (*)(std::uint8_t*);
		PlaceFn           originalPlace = nullptr;
		std::mutex        askLock;
		thread_local bool asking = false;  // this thread is asking now: another's pair is not this one's answer
		PairRules::Asked  asked;

		bool PlaceHook(std::uint8_t* a_pair)
		{
			const bool placed = originalPlace(a_pair);
			if (asking) {
				std::uint32_t clips = 0;
				std::memcpy(&clips, a_pair + 0x70, sizeof(clips));
				std::scoped_lock l{ askLock };
				asked.began = true;
				asked.clips = (std::max)(asked.clips, clips);
				asked.placed = asked.placed || placed;
			}
			return placed;
		}

		bool RoomHook(void* a_body, const float* a_place, const std::uint8_t* a_layers, bool a_way)
		{
			if (originalRoom(a_body, a_place, a_layers, a_way)) {
				return true;
			}
			roomNone.fetch_add(1, std::memory_order_relaxed);
			if (asking) {
				std::scoped_lock l{ askLock };
				asked.noRoom = true;
			}
			std::scoped_lock l{ roomLock };
			if (!active.load(std::memory_order_relaxed) || !roomLent.Has(reinterpret_cast<std::uintptr_t>(a_body), Clock::now())) {
				return false;
			}
			roomGiven.fetch_add(1, std::memory_order_relaxed);
			return true;
		}

		void HookRoom()
		{
			if (originalRoom) {
				return;
			}
			const auto room = REL::RelocationID(76421, 78260).address();  // +1063E80; SE +DBE770
			const auto site = CallHook::Where(REL::RelocationID(32039, 32792).address(), REL::Relocate(0x5C7, 0x5E9), room);  // +54E170+5E9; SE +4EBAD0+5C7
			std::uint8_t code[5]{};
			std::memcpy(code, reinterpret_cast<const void*>(site), sizeof(code));
			if (HookTarget::CallTarget(site, code) != room) {
				logs::warn("Pairs: the game's begin of a pair does not ask for room as it should: not hooked, a friend's kill move beside a wall or a table may not be shown");
				return;
			}
			originalRoom = reinterpret_cast<RoomFn>(room);
			SKSE::GetTrampoline().write_call<5>(site, &RoomHook);
			logs::info("Pairs: hooked the room asked for a pair");
		}

		void HookPlace()
		{
			if (originalPlace) {
				return;
			}
			const auto place = REL::RelocationID(32039, 32792).address();  // +54E170; SE +4EBAD0
			const auto site = CallHook::Where(REL::RelocationID(32049, 32803).address(), REL::Relocate(0x122, 0x118), place);  // +54FAC0+118; SE +4ED090+122
			std::uint8_t code[5]{};
			std::memcpy(code, reinterpret_cast<const void*>(site), sizeof(code));
			if (HookTarget::CallTarget(site, code) != place) {
				logs::warn("Pairs: the game's begin of a pair does not check its place as it should: not hooked, why the engine refuses one is not said in full");
				return;
			}
			originalPlace = reinterpret_cast<PlaceFn>(place);
			SKSE::GetTrampoline().write_call<5>(site, &PlaceHook);
		}

		// ---- a clip not in memory ----
		// The engine's loader of animation files counts who wants each. As a pair begins it is asked for the pair's clip (+BE8630,
		// ID 63981; SE +B09FB0, 63069), which asks for the file by +BE8F30 (ID 63989; SE +B0A820, 63076: 1 it is there, -1 it cannot
		// be, else it will come); the pair refused, the clip's end takes that back by +BE90E0 (ID 63990; SE +B0A9C0, 63077), and the
		// file never comes. While we ask for a pair, one count more is taken, in the same call, and given back later the same way.
		using WantFn = int (*)(RE::AnimationFileManagerSingleton*, std::uint32_t*);
		using LeaveFn = void (*)(RE::AnimationFileManagerSingleton*, std::uint32_t*);
		WantFn                             originalWant = nullptr;
		RE::AnimationFileManagerSingleton* files = nullptr;  // under clipLock: the game's one loader, as it called
		std::mutex                         clipLock;
		PairRules::ClipHolds               clips;
		std::atomic<std::uint64_t>         clipsHeld{ 0 };

		int WantHook(RE::AnimationFileManagerSingleton* a_files, std::uint32_t* a_file)
		{
			const int there = originalWant(a_files, a_file);
			if (!asking || there == 1 || there == -1) {
				return there;
			}
			{
				std::scoped_lock l{ askLock };
				asked.cold = true;
			}
			bool take = false;
			{
				std::scoped_lock l{ clipLock };
				files = a_files;
				take = clips.Hold({ a_file[0], a_file[1], a_file[2] }, Clock::now());
			}
			if (take) {
				clipsHeld.fetch_add(1, std::memory_order_relaxed);
				(void)originalWant(a_files, a_file);  // under the loader's own lock, which the caller holds
			}
			return there;
		}

		void HookClips()
		{
			if (originalWant) {
				return;
			}
			const auto want = REL::RelocationID(63076, 63989).address();  // +BE8F30; SE +B0A820
			const auto site = CallHook::Where(REL::RelocationID(63069, 63981).address(), REL::Relocate(0xE3, 0xE5), want);  // +BE8630+E5; SE +B09FB0+E3
			std::uint8_t code[5]{};
			std::memcpy(code, reinterpret_cast<const void*>(site), sizeof(code));
			if (HookTarget::CallTarget(site, code) != want) {
				logs::warn("Pairs: the game's loader of animations does not ask for a file as it should: not hooked, a friend's kill move not seen before may not be shown");
				return;
			}
			originalWant = reinterpret_cast<WantFn>(want);
			SKSE::GetTrampoline().write_call<5>(site, &WantHook);
		}

		// The files held long enough (a_all: every one) given back, under the loader's lock as its own calls are (+BE8940).
		void LeaveClips(Clock::time_point a_now, bool a_all)
		{
			RE::AnimationFileManagerSingleton*       from = nullptr;
			std::vector<PairRules::ClipHolds::File>  over;
			{
				std::scoped_lock l{ clipLock };
				over = clips.Take(a_now, a_all);
				from = files;
			}
			if (over.empty() || !from) {
				return;
			}
			static const REL::Relocation<LeaveFn> leave{ REL::RelocationID(63077, 63990) };  // +BE90E0; SE +B0A9C0
			RE::BSSpinLockGuard l{ from->lockB };
			for (auto& file : over) {
				alignas(8) std::uint32_t name[4]{ file[0], file[1], file[2], 0 };  // read as eight bytes and four
				leave(from, name);
			}
		}

		// ---- no kill move is picked on a friend's stand-in, nor on a body a friend has up ----
		// Whether an actor's next blow would kill another, so that it may be a kill move: +6C9200 (ID 38559; SE +625000, 37606). It
		// passes over one kept from dying (+674030), which a stand-in is not. Two of its three calls are hooked: the idles' condition
		// ShouldAttackKill (+33E920, ID 21744; SE +2E2340, 21285), which every kill move of the game's own and its DLCs' under an attack
		// asks (in the game's five files 267 of 337, by themselves or a parent, "= 1" each; the other 70 have no parent, and no attack
		// comes to them), and the combat's own choice (+8AC6E0, ID 48846; SE +800810, 47745). The third (+8063A0; SE +7576D0) asks it only of our player.
		using PickKillFn = bool (*)(RE::Actor*, RE::Actor*);
		PickKillFn                originalPickKill = nullptr;
		std::atomic<std::uint64_t> standInsSpared{ 0 };  // times the engine would have had a kill move on a stand-in
		std::atomic<std::uint64_t> raisedSpared{ 0 };    // ... on a body a friend has up
		std::atomic<std::int64_t>  sparedSaid{ 0 };      // when that was last logged (ms)

		// On any thread: the conditions are read by the combat's jobs too.
		bool PickKillHook(RE::Actor* a_attacker, RE::Actor* a_victim)
		{
			const bool says = originalPickKill(a_attacker, a_victim);
			if (!says || !a_victim) {
				return says;
			}
			const bool raised = NpcSync::RaisedElsewhere(a_victim);
			if (PairRules::MayPickKill(says, RemotePlayers::IsStandInId(a_victim->GetFormID()), raised, asking)) {
				return true;
			}
			(raised ? raisedSpared : standInsSpared).fetch_add(1, std::memory_order_relaxed);
			const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
			if (auto last = sparedSaid.load(); now - last >= 1000 && sparedSaid.compare_exchange_strong(last, now)) {
				logs::info("Pairs: no kill move of {:08X} on {} {:08X}", a_attacker ? a_attacker->GetFormID() : 0, raised ? "the body a friend has up," : "the friend's stand-in", a_victim->GetFormID());
			}
			return false;
		}

		void HookPickKill()
		{
			if (originalPickKill) {
				return;
			}
			const auto pick = REL::RelocationID(37606, 38559).address();  // +6C9200; SE +625000
			const std::array sites{
				CallHook::Where(REL::RelocationID(21285, 21744).address(), 0x3B, pick),                       // +33E920+3B; SE +2E2340+3B
				CallHook::Where(REL::RelocationID(47745, 48846).address(), REL::Relocate(0x12C, 0xF6), pick),  // +8AC6E0+F6; SE +800810+12C
			};
			for (const auto site : sites) {
				std::uint8_t code[5]{};
				std::memcpy(code, reinterpret_cast<const void*>(site), sizeof(code));
				if (HookTarget::CallTarget(site, code) != pick) {
					logs::warn("Pairs: the game does not ask for a kill move as it should: not hooked, an enemy may do one on a friend's stand-in");
					return;
				}
			}
			originalPickKill = reinterpret_cast<PickKillFn>(pick);
			for (const auto site : sites) {
				SKSE::GetTrampoline().write_call<5>(site, &PickKillHook);
			}
			logs::info("Pairs: hooked the choice of a kill move");
		}

		void LendRoom(RE::Actor* a_attacker, RE::Actor* a_victim)
		{
			const auto       now = Clock::now();
			std::scoped_lock l{ roomLock };
			for (const auto actor : { a_attacker, a_victim }) {
				roomLent.Lend(reinterpret_cast<std::uintptr_t>(actor->GetCharController()), now);
			}
		}

		void TakeRoomBack()
		{
			std::scoped_lock l{ roomLock };
			roomLent.Clear();
		}

		// The engine plays a_idle on the two. Its own conditions are not asked (the fifth argument of SetupSpecialIdle, +6F0A20,
		// ID 39256; SE +64B140, ID 38290; AIProcess::PlayIdle always asks them): the game it began in chose it by them already,
		// and most kill moves have a throw of the dice among them (GetRandomPercent), which would refuse it here every other time.
		bool PlayPaired(RE::Actor* a_attacker, RE::TESIdleForm* a_idle, RE::Actor* a_victim)
		{
			const auto process = a_attacker->GetActorRuntimeData().currentProcess;
			{
				std::scoped_lock l{ askLock };
				asked = { .heard = originalPlace != nullptr };
			}
			asking = true;
			// as the game plays one first, and only when that is refused, over what the attacker is doing (the sixth argument)
			const bool plays = process && (process->SetupSpecialIdle(a_attacker, RE::DEFAULT_OBJECT::kActionIdle, a_idle, false, false, a_victim) ||
											  process->SetupSpecialIdle(a_attacker, RE::DEFAULT_OBJECT::kActionIdle, a_idle, false, true, a_victim));
			asking = false;
			return plays;
		}

		// Whether the pair just refused waits for a clip.
		bool WasCold()
		{
			std::scoped_lock l{ askLock };
			return asked.cold;
		}

		std::string WhyRefused()
		{
			std::scoped_lock l{ askLock };
			return PairRules::WhyNot(asked);
		}

		// a_actor's kill move flag dropped, as the engine drops it when the move's time is up (+728EC0, ID 40050) and as it kills one
		// in a move (KillImpl, +6A9E50, ID 37896; SE +603B30).
		void OutOfKillMove(RE::Actor* a_actor)
		{
			// engine-direct: the engine's own raw write of the same field, +728EC0
			a_actor->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kIsInKillMove);
		}

		// A pair that did not end by itself: both told so, in the engine's words for a pair whose clip is over (+54F110).
		void EndPair(const Played& a_pair)
		{
			for (const auto& handle : { a_pair.attacker, a_pair.victim }) {
				const auto actor = handle.get();
				if (!actor || actor->IsDead()) {
					continue;
				}
				ActionLog::Often("animation event to", actor);
				// engine-direct: as the engine itself ends a pair whose clip stopped, PairEnd and else PairedStop, +54F110
				if (!actor->NotifyAnimationGraph("PairEnd")) {
					ActionLog::Often("animation event to", actor);
					// engine-direct: the same, +54F110
					actor->NotifyAnimationGraph("PairedStop");
				}
				// A friend's: nothing here waits on its flag any more (a copy's death would: CopyHealth::Copy::Look).
				if (!a_pair.ours && a_pair.kill) {
					OutOfKillMove(actor.get());
				}
			}
		}

		// A friend's pair the engine would not play, tried again each tick (a clip not loaded yet, a step or a turn in the way).
		struct Again
		{
			std::uint32_t     sender = 0;
			Protocol::Pair    pair;
			Clock::time_point since{};
			bool              cold = false;  // it waits for its clip
		};
		std::vector<Again> again;

		// False when the engine would not play it; a_last: this is its last try, said in the log.
		bool Play(std::uint32_t a_sender, const Protocol::Pair& a_pair, bool a_last)
		{
			const auto attacker = HereOf(a_pair.attacker);
			const auto victim = HereOf(a_pair.victim);
			const auto idle = IdleFor(a_pair);
			PairRules::Facts facts{ .attacker = attacker.shown,
				.victim = victim.shown,
				.kill = (a_pair.flags & Protocol::kPairKill) != 0,
				.idleFound = idle != nullptr,
				.full = HeldCount() + 2 > PairRules::MAX_HELD };
			if (attacker.actor && victim.actor) {
				facts.attackerAlive = !attacker.actor->IsDead();
				facts.victimAlive = !victim.actor->IsDead();
				facts.victimEssential = victim.actor->IsEssential();
				facts.attackerBusy = Busy(attacker.actor.get());
				facts.victimBusy = Busy(victim.actor.get());
				facts.apart = attacker.actor->GetPosition().GetDistance(victim.actor->GetPosition());
				facts.more = ReachOf(attacker.actor.get(), victim.actor.get()) - PairRules::PAIR_REACH;
				facts.drift = attacker.actor->GetPosition().GetDistance({ a_pair.x, a_pair.y, a_pair.z });
			}
			const auto verdict = PairRules::Judge(facts);
			counts.verdicts.Add(verdict);
			if (verdict != Verdict::kPlay) {
				const auto why = PairRules::NameOf(verdict);  // (outside the log call: its guard reads "NameOf(" as a player's name)
				// Only what was measured: the two actors' places when both are here, and our player's distance when one is (it began in this space then).
				std::string how;
				if (attacker.actor && victim.actor) {
					how = std::format("{:.0f} u apart, {:.0f} u from where it began", facts.apart, facts.drift);
				} else {
					how = (attacker.actor ? std::string{} : "attacker: " + attacker.why) + (attacker.actor || victim.actor ? "" : ", ") + (victim.actor ? std::string{} : "victim: " + victim.why);
				}
				const auto player = RE::PlayerCharacter::GetSingleton();
				const auto from = player && (attacker.actor || victim.actor) ? std::format("our player {:.0f} u from it", player->GetPosition().GetDistance({ a_pair.x, a_pair.y, a_pair.z })) :
				                                                               std::string{ "our player's distance not known" };
				logs::info("Pairs: not played ({}): {} from player {} ({}; {})", why, PairText(a_pair), a_sender, how, from);
				return true;
			}
			LendRoom(attacker.actor.get(), victim.actor.get());
			if (!PlayPaired(attacker.actor.get(), idle, victim.actor.get())) {
				if (a_last) {
					++counts.failed;
					logs::info("Pairs: the engine would not play {} from player {} ({}): attacker {}, victim {}", PairText(a_pair), a_sender, WhyRefused(),
						StateText(attacker.actor.get()), StateText(victim.actor.get()));
				}
				return false;
			}
			const auto now = Clock::now();
			if (facts.kill) {
				SeenKillMove(victim.actor->GetFormID(), attacker.actor->GetFormID(), false, now);
			}
			counts.playedKinds.Add(PairRules::KindOf(a_pair.flags));
			counts.playedOnOurs += victim.shown == Shown::kRunHere ? 1 : 0;
			played.push_back({ .sender = a_sender,
				.attacker = attacker.actor->GetHandle(),
				.victim = victim.actor->GetHandle(),
				.attackerId = attacker.actor->GetFormID(),
				.victimId = victim.actor->GetFormID(),
				.attackerPlayer = attacker.player,
				.victimPlayer = victim.player,
				.kill = facts.kill,
				.since = now,
				.event = a_pair.event });
			Publish();
			lastPlayed = std::format("{} on {:08X} and {:08X}", PairText(a_pair), attacker.actor->GetFormID(), victim.actor->GetFormID());
			logs::info("Pairs: played {} from player {}", lastPlayed, a_sender);
			return true;
		}

		// The kill our move owed and did not deal, dealt here, once: the attacker its killer, as the engine deals it (+668030 to
		// KillImpl). NpcSync's kill hook knows it for the move's (KillBy) and says it to whoever runs the victim now.
		void PayOwed(Clock::time_point a_now)
		{
			for (std::size_t i = 0; i < owed.size();) {
				const auto attacker = owed[i].attacker.get();
				const auto victim = owed[i].victim.get();
				const auto late = victim && attacker ? PairRules::LateKill(owed[i].at, victim->IsDead(), victim->IsEssential() || (victim->IsProtected() && !attacker->IsPlayerRef()), a_now) : PairRules::Late::kLetBe;
				if (late == PairRules::Late::kWait) {
					++i;
					continue;
				}
				const auto event = std::move(owed[i].event);
				owed.erase(owed.begin() + static_cast<std::ptrdiff_t>(i));
				if (late == PairRules::Late::kKill) {
					SeenKillMove(victim->GetFormID(), attacker->GetFormID(), true, a_now);
					const bool died = KillForMove(victim.get(), attacker.get());
					logs::info("Pairs: {:08X} outlived the kill move {} of {:08X}, ours: {}", victim->GetFormID(), event, attacker->GetFormID(), died ? "killed for it" : "its kill was refused");
				}
			}
		}

		// The pairs played here, each let go when it is over.
		void Tend(Clock::time_point a_now)
		{
			const auto before = played.size();
			// Each pair's actors read first (whether either is in it now), then the pairs that are over go.
			for (auto& pair : played) {
				const auto attacker = pair.attacker.get();
				const auto victim = pair.victim.get();
				if (!attacker || !victim || attacker->GetFormID() != pair.attackerId || victim->GetFormID() != pair.victimId) {
					pair.inNow.reset();
					continue;
				}
				const bool inA = attacker->IsInKillMove();
				const bool inV = victim->IsInKillMove();
				const bool in = inA || inV;
				if (in && !pair.took) {
					pair.took = true;
					counts.took += pair.ours ? 0 : 1;
				}
				pair.sawA = pair.sawA || inA;
				pair.sawV = pair.sawV || inV;
				// Both in it: the pairing places the second against the first (the rig reads the most they were apart).
				if (inA && inV) {
					const auto units = attacker->GetPosition().GetDistance(victim->GetPosition());
					pair.apartMax = (std::max)(pair.apartMax, units);
					pair.apart.Seen(units, a_now - pair.since);
				}
				pair.inNow = in;
				pair.alone.Seen(inA, inV, victim->IsDead(), a_now);
				if (PairRules::StillItsMove(pair.kill, inV, pair.laidAt.has_value())) {
					SeenKillMove(pair.victimId, pair.attackerId, pair.ours, a_now);
				}
			}
			// What each pair let go was, for `pairs holds`.
			const auto summary = [&](const Played& a_pair, std::string_view a_end) {
				auto& last = a_pair.ours ? lastHoldOurs : lastHoldTheirs;
				last = std::format("event={} attacker={:08X} victim={:08X} kill={} took={} sawA={} sawV={} apartMax={} apart={} ms={} end={}", a_pair.event.empty() ? "-" : a_pair.event,
					a_pair.attackerId, a_pair.victimId, a_pair.kill ? 1 : 0, a_pair.took ? 1 : 0, a_pair.sawA ? 1 : 0, a_pair.sawV ? 1 : 0,
					a_pair.apartMax < 0.0f ? std::string{ "none" } : std::format("{:.0f}", a_pair.apartMax), a_pair.apart.Text(),
					std::chrono::duration_cast<std::chrono::milliseconds>(a_now - a_pair.since).count(), a_end);
				if (a_pair.ours) {
					++counts.copyHoldsEnded;
				}
				logs::info("Pairs: let go {} {}", a_pair.ours ? "ours" : "theirs", last);
			};
			const auto owe = [&](const Played& a_pair) {
				const auto attacker = a_pair.attacker.get();
				const auto victim = a_pair.victim.get();
				if (attacker && victim && !victim->IsDead() && owed.size() < PairRules::MAX_HELD &&
					PairRules::OwesKill(a_pair.ours, a_pair.kill, a_pair.alone.For(), attacker->IsDead(), Allies::Between(attacker.get(), victim.get()))) {
					owed.push_back({ a_pair.attacker, a_pair.victim, PairRules::LateKillAt(a_now, true, a_now), a_pair.event });
				}
			};
			std::vector<Played> stuck;
			std::erase_if(played, [&](const Played& a_pair) {
				const auto in = a_pair.inNow;
				if (!in) {
					counts.released += a_pair.ours ? 0 : 1;
					summary(a_pair, "released");
					return true;
				}
				if (a_pair.ours && a_pair.kill && a_pair.alone.For() >= PairRules::LEFT_ALONE) {
					summary(a_pair, "leftAlone");
					owe(a_pair);
					stuck.push_back(a_pair);
					return true;
				}
				switch (PairRules::HoldStep(a_pair.since, a_now, a_pair.kill, *in, a_pair.took, a_pair.ours, a_pair.laidAt)) {
				case PairRules::Hold::kHold:
					return false;
				case PairRules::Hold::kEnded:
					counts.ended += a_pair.ours ? 0 : 1;
					summary(a_pair, "ended");
					owe(a_pair);
					return true;
				case PairRules::Hold::kNoTake:
					counts.noTake += a_pair.ours ? 0 : 1;
					summary(a_pair, "noTake");
					logs::info("Pairs: {} on {:08X} and {:08X} never took (neither in a kill move); let go", a_pair.event, a_pair.attackerId, a_pair.victimId);
					return true;
				case PairRules::Hold::kGaveUp:
					counts.gaveUp += a_pair.ours ? 0 : 1;
					summary(a_pair, "gaveUp");
					logs::info("Pairs: {} on {:08X} and {:08X} still playing after {} s; ended and let go", a_pair.event, a_pair.attackerId, a_pair.victimId,
						std::chrono::duration_cast<std::chrono::seconds>(a_now - a_pair.since).count());
					stuck.push_back(a_pair);
					return true;
				case PairRules::Hold::kCut:
					++counts.cut;
					summary(a_pair, "cut");
					stuck.push_back(a_pair);
					return true;
				}
				return true;
			});
			if (played.size() != before) {
				Publish();
			}
			for (const auto& pair : stuck) {
				EndPair(pair);
			}
			PayOwed(a_now);
			std::scoped_lock l{ lock };
			killMoves.Forget(a_now);
		}

		std::string Report()
		{
			return std::format(
				"pairs ours attackerEvents={} victimEvents={} endEvents={} said={} byEvent={} byFlag={} saidKinds={} coalesced={} outboxDropped={} ambiguous={} notPaired={} "
				"stale={} heldNotSaid={} noPartner={} victimStandIn={} standInsSpared={} raisedSpared={} alliesSpared={} unshared={} tooFar={} gone={} notedLost={} eventsKept={} copyHolds={} copyHoldsEnded={} holdFull={} | theirs heard={} "
				"played={} playedKinds={} refused={} failed={} noRoom={} roomGiven={} clipsHeld={} took={} ended={} noTake={} gaveUp={} cut={} stopsKept={} released={} playedOnOurs={} heldNow={} waiting={} late={} dropped={} handBacks={} handBacksFar={} lifted={} "
				"| idles={} events={}",
				heardByRole[1].load(), heardByRole[2].load(), heardByRole[3].load(), outbox.said, counts.byEvent, counts.byFlag, counts.said.Line(), outbox.coalesced,
				outbox.dropped, counts.ambiguous, counts.notPaired, counts.stale, counts.heldNotSaid, counts.noPartner, counts.victimStandIn, standInsSpared.load(), raisedSpared.load(), counts.alliesSpared, counts.unshared, counts.tooFar, counts.gone,
				notedLost.load(), eventsKept.load(), counts.copyHolds, counts.copyHoldsEnded, counts.holdFull, counts.heard, counts.playedKinds.Total(), counts.playedKinds.Line(), counts.verdicts.Refused(), counts.failed, roomNone.load(), roomGiven.load(), clipsHeld.load(), counts.took, counts.ended,
				counts.noTake, counts.gaveUp, counts.cut, stopsKept.load(), counts.released, counts.playedOnOurs, played.size(), inbox.Size(), inbox.late, inbox.dropped, handBacks.load(), handBacksFar.load(), lifted.load(), idles.size(), index.Size());
		}

		std::string List()
		{
			const auto now = Clock::now();
			std::string out = std::format("held={}", played.size());
			for (const auto& pair : played) {
				const auto attacker = pair.attacker.get();
				const auto victim = pair.victim.get();
				const auto apart = attacker && victim ? std::format("{:.0f}", attacker->GetPosition().GetDistance(victim->GetPosition())) : std::string{ "none" };
				out += std::format(" | event={} attacker={:08X} victim={:08X} {} ageMs={} kill={} took={} inA={} inV={} sawA={} sawV={} apart={} deadV={}",
					pair.event.empty() ? "-" : pair.event, pair.attackerId, pair.victimId, pair.ours ? std::string{ "from=here copy=held" } : std::format("from={}", pair.sender),
					std::chrono::duration_cast<std::chrono::milliseconds>(now - pair.since).count(), pair.kill ? 1 : 0, pair.took ? 1 : 0,
					attacker && attacker->IsInKillMove() ? 1 : 0, victim && victim->IsInKillMove() ? 1 : 0, pair.sawA ? 1 : 0, pair.sawV ? 1 : 0, apart,
					victim && victim->IsDead() ? 1 : 0);
			}
			return out;
		}

		// An idle's own conditions and those of every idle above it in the idle tree (ANAM: KillMoveShortBlade00 above
		// KillMoveShortB00, KillMoveShortRoot00 above that), which the engine's choice of a kill move reads from the root
		// down: true for that attacker on that victim (the run-on-target ones read the victim). Each is read FITS_READS
		// times, so one behind a GetRandomPercent counts only when it held every time. The rig's dual-wield pick
		// (KillMoveDualWield, 0001BBC2: both hands a sword or a dagger, GetEquippedItemType 1-2) was refused for a player
		// and NPCs holding one weapon.
		constexpr int FITS_READS = 5;
		bool Fits(RE::TESIdleForm* a_idle, RE::Actor* a_attacker, RE::Actor* a_victim)
		{
			int depth = 0;
			for (auto idle = a_idle; idle && depth < 32; idle = idle->parentIdle, ++depth) {
				for (int i = 0; i < FITS_READS; ++i) {
					if (!idle->conditions.IsTrue(a_attacker, a_victim)) {
						return false;
					}
				}
			}
			return true;
		}

		// `pairs find <kill|feed|any> [<attacker> <victim>]`: the lowest-id paired idle of that kind; with the two actors
		// (local ids, hex; 14 is our player), the lowest-id one whose conditions hold for them (Fits): fits= how many did.
		std::string Find(std::string_view a_kind, RE::Actor* a_attacker = nullptr, RE::Actor* a_victim = nullptr)
		{
			const auto wanted = [&](const Idle& a_idle) {
				const auto event = PairRules::Lower(a_idle.event);
				if (a_kind == "kill") {
					return event.find("killmove") != std::string::npos;
				}
				if (a_kind == "feed") {
					return event.find("feed") != std::string::npos;
				}
				return true;
			};
			const bool  judged = a_attacker && a_victim;
			const Idle* best = nullptr;
			std::size_t of = 0;
			std::size_t fits = 0;
			for (const auto& idle : idles) {
				if (!wanted(idle)) {
					continue;
				}
				++of;
				if (judged) {
					const auto form = RE::TESForm::LookupByID<RE::TESIdleForm>(idle.id);
					if (!form || !Fits(form, a_attacker, a_victim)) {
						continue;
					}
					++fits;
				}
				if (!best || idle.id < best->id) {
					best = &idle;
				}
			}
			const auto fitsText = judged ? std::format(" fits={}", fits) : std::string{};
			if (!best) {
				return std::format("none of={}{} idles={}", of, fitsText, idles.size());
			}
			return std::format("idle id={:08X} event={} editor={} of={}{}", best->id, best->event, best->editor.empty() ? "-" : best->editor, of, fitsText);
		}

		// `pairs play <idle> <victim> [<attacker>]`: the rig's set-up (an injected attack).
		std::string PlayCommand(const std::vector<std::string_view>& a_words)
		{
			if (a_words.size() < 3 || a_words.size() > 4) {
				return "usage: pairs play <idle id> <victim local id> [<attacker local id>]";
			}
			const auto idleId = FormsCommand::ParseHex(a_words[1]);
			const auto victimId = FormsCommand::ParseHex(a_words[2]);
			const auto attackerId = a_words.size() == 4 ? FormsCommand::ParseHex(a_words[3]) : std::optional<std::uint32_t>{ 0x14 };
			if (!idleId || !victimId || !attackerId) {
				return "usage: pairs play <idle id> <victim local id> [<attacker local id>] (hex)";
			}
			const auto idle = RE::TESForm::LookupByID<RE::TESIdleForm>(*idleId);
			const auto victim = RE::TESForm::LookupByID<RE::Actor>(*victimId);
			const auto attacker = RE::TESForm::LookupByID<RE::Actor>(*attackerId);
			if (!idle) {
				return std::format("refused: no idle {:08X}", *idleId);
			}
			if (!victim || !attacker || victim == attacker) {
				return "refused: no such actors";
			}
			if (victim->IsDead() || attacker->IsDead() || !victim->Is3DLoaded() || !attacker->Is3DLoaded()) {
				return "refused: an actor is dead or not loaded";
			}
			if (const auto apart = attacker->GetPosition().GetDistance(victim->GetPosition()), reach = ReachOf(attacker, victim); !(apart <= reach)) {
				return std::format("refused: {:.0f} u apart, past {:.0f}: bring them together first", apart, reach);
			}
			const bool ok = PlayPaired(attacker, idle, victim);
			const auto why = ok ? std::string{} : std::format("{}; attacker {}, victim {}", WhyRefused(), StateText(attacker), StateText(victim));
			logs::info("Pairs: the developer channel played {:08X} ({}) on {:08X} with {:08X}: {}", idle->GetFormID(), EventOf(idle), attacker->GetFormID(), victim->GetFormID(),
				ok ? std::string{ "played" } : "refused by the engine: " + why);
			return ok ? std::format("played idle={:08X} event={} attacker={:08X} victim={:08X}", idle->GetFormID(), EventOf(idle), attacker->GetFormID(), victim->GetFormID()) :
			            "refused: the engine would not play it: " + why;
		}
	}

	bool Install()
	{
		HookPlace();
		HookRoom();
		HookClips();
		HookPickKill();
		idles.clear();
		index.Clear();
		// Every form of the game, not the data handler's array of idles: the game keeps its idles in a list of their own as it
		// loads them (+3B6F40 hands each to +3B8480), and the rig found that array empty with Skyrim.esm loaded.
		std::size_t seen = 0;
		if (const auto [map, mapLock] = RE::TESForm::GetAllForms(); map) {
			RE::BSReadLockGuard guard{ mapLock };
			for (const auto& [id, form] : *map) {
				const auto idle = form && form->GetFormType() == RE::FormType::Idle ? form->As<RE::TESIdleForm>() : nullptr;
				if (!idle) {
					continue;
				}
				++seen;
				const auto event = EventOf(idle);
				if (PairRules::RoleOf(event) != PairRules::Role::kAttacker) {
					continue;
				}
				const auto editor = idle->GetFormEditorID();
				idles.push_back({ idle->GetFormID(), std::string{ event }, editor ? std::string{ editor } : std::string{} });
				index.Add(event, idle->GetFormID());
			}
		}
		std::ranges::sort(idles, {}, &Idle::id);
		if (idles.empty()) {
			logs::warn("Pairs: no paired idle in the load order (no kill move's event found in {} idles): a friend's kill moves are played only by their idle record", seen);
			return false;
		}
		logs::info("Pairs: {} paired idles of {} idles in the load order, {} events", idles.size(), seen, index.Size());
		return true;
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		active = true;
	}

	void Frame(const SendFn& a_send)
	{
		if (!active) {
			return;
		}
		const auto now = Clock::now();
		SayOurs(a_send, now);
		std::erase_if(again, [&](Again& a_again) {
			const bool last = PairRules::GivesUp(a_again.since, a_again.cold, now);
			if (Play(a_again.sender, a_again.pair, last) || last) {
				return true;
			}
			a_again.cold = a_again.cold || WasCold();
			return false;
		});
		for (auto& due : inbox.Take(now - StateBuffer::Buffer::Delay())) {
			if (!Play(due.sender, due.pair, false)) {
				again.push_back({ due.sender, due.pair, now, WasCold() });
			}
		}
		Tend(now);
		LeaveClips(now, false);
	}

	void Heard(const Protocol::Pairs& a_msg)
	{
		if (!active) {
			return;
		}
		const auto now = Clock::now();
		for (const auto& pair : a_msg.pairs) {
			++counts.heard;
			const auto at = pair.attacker.player != 0 ? RemotePlayers::SenderTime(pair.attacker.player, pair.sentMs) : NpcSync::SenderTime(pair.attacker.npc, pair.sentMs);
			inbox.Push(pair, a_msg.sender, at, now);
		}
	}

	void Left(std::uint32_t a_playerId)
	{
		inbox.Forget(a_playerId);
		std::erase_if(again, [&](const Again& a_again) { return a_again.sender == a_playerId; });
		const auto before = played.size();
		std::erase_if(played, [&](const Played& a_pair) { return a_pair.sender == a_playerId || a_pair.attackerPlayer == a_playerId || a_pair.victimPlayer == a_playerId; });
		if (played.size() != before) {
			counts.released += before - played.size();
			Publish();
		}
	}

	void Clear()
	{
		LetGoAll();
		owed.clear();
		LeaveClips(Clock::now(), true);
		outbox.Clear();
		inbox.Clear();
		again.clear();
		TakeRoomBack();
		flagSince.clear();
		flagTried.clear();
		partnerHeld.clear();
		idleMemory.Clear();
		waiting.clear();
		{
			std::scoped_lock l{ lock };
			noted.clear();
			lastPairEvent.clear();
			killMoves.Clear();
			anyPairEvent = false;
		}
		active = false;
		ourId = 0;
	}

	void ForgetWorld()
	{
		LetGoAll();
		owed.clear();
		LeaveClips(Clock::now(), true);
		inbox.Clear();
		again.clear();
		TakeRoomBack();
		flagSince.clear();
		flagTried.clear();
		partnerHeld.clear();
		idleMemory.Clear();
		waiting.clear();
		std::scoped_lock l{ lock };
		noted.clear();
		lastPairEvent.clear();
		killMoves.Clear();
		anyPairEvent = false;
	}

	void BeforeSave()
	{
		LetGoAll();
	}

	void Release(RE::Actor* a_actor)
	{
		if (!a_actor || played.empty()) {
			return;
		}
		const auto id = a_actor->GetFormID();
		const auto before = played.size();
		std::erase_if(played, [&](const Played& a_pair) { return a_pair.attackerId == id || a_pair.victimId == id; });
		if (played.size() != before) {
			counts.released += before - played.size();
			Publish();
		}
	}

	void Noted(RE::Actor* a_actor, std::string_view a_event)
	{
		if (!a_actor || !active.load(std::memory_order_relaxed)) {
			return;
		}
		const auto role = PairRules::RoleOf(a_event);
		if (role == PairRules::Role::kNone) {
			return;
		}
		heardByRole[static_cast<std::size_t>(role)].fetch_add(1, std::memory_order_relaxed);
		std::scoped_lock l{ lock };
		const auto now = Clock::now();
		lastPairEvent[a_actor->GetFormID()] = now;
		anyPairEvent.store(true, std::memory_order_release);
		if (role != PairRules::Role::kAttacker) {
			return;
		}
		if (noted.size() >= MAX_NOTED) {
			notedLost.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		noted.push_back({ a_actor->GetFormID(), std::string{ a_event }, now });
	}

	bool EventsStay(RE::Actor* a_actor)
	{
		if (!a_actor || !active.load(std::memory_order_relaxed)) {
			return false;
		}
		std::optional<Clock::time_point> last;
		if (anyPairEvent.load(std::memory_order_acquire)) {
			std::scoped_lock l{ lock };
			if (const auto it = lastPairEvent.find(a_actor->GetFormID()); it != lastPairEvent.end()) {
				last = it->second;
			}
		}
		if (PairRules::EventsStayHere(a_actor->IsInKillMove(), last, Held(a_actor), Clock::now())) {
			eventsKept.fetch_add(1, std::memory_order_relaxed);
			return true;
		}
		return false;
	}

	void Answered(RE::FormID a_id, const char* a_event, bool a_taken)
	{
		if (a_taken || !a_event || !asking) {
			return;
		}
		const auto name = PairRules::Lower(a_event);
		if (name.find("killmove") == std::string::npos && name.find("feed") == std::string::npos && !name.starts_with("pa")) {
			return;
		}
		std::scoped_lock l{ askLock };
		asked.turnedAway = std::format("{:08X} {}", a_id, a_event);
	}

	bool Held(const RE::Actor* a_actor)
	{
		return a_actor && anyHeld.load(std::memory_order_acquire) && heldIds.Contains(a_actor->GetFormID());
	}

	void NoteHandBack(const RE::Actor* a_actor, const EngineDrive::HandBack::Left& a_left)
	{
		const auto count = ++handBacks;
		if (a_left.seconds <= 0.0f) {
			++handBacksFar;
		}
		if (count > 20) {
			return;
		}
		const auto way = a_left.seconds > 0.0f ? std::format("goes there in {:.2f} s", a_left.seconds) : std::string{ "too far, put in place" };
		logs::info("Pairs: {:08X} given back {:.0f} u off its place, {:.0f} up, {:.0f} degrees: {} ({} so far)", a_actor->GetFormID(), a_left.across, a_left.up,
			a_left.turn * 180.0f / std::numbers::pi_v<float>, way, count);
	}

	void NoteLifted(const RE::Actor* a_actor, float a_up)
	{
		if (const auto count = ++lifted; count <= 20) {
			logs::info("Pairs: {:08X} was still {:.0f} u under its place after its way back: put there ({} so far)", a_actor->GetFormID(), a_up, count);
		}
	}

	void VictimLaid(RE::Actor* a_victim)
	{
		OutOfKillMove(a_victim);
		for (auto& pair : played) {
			if (pair.victimId == a_victim->GetFormID() && !pair.ours && pair.kill) {
				pair.laidAt = pair.laidAt.value_or(Clock::now());
			}
		}
		Publish();
	}

	bool KeptFromAttacker(RE::FormID a_actor, const char* a_event)
	{
		if (!a_event || !anyHeld.load(std::memory_order_acquire) || !PairRules::KeptFromAttacker(a_event, laidBy.Contains(a_actor))) {
			return false;
		}
		stopsKept.fetch_add(1, std::memory_order_relaxed);
		return true;
	}

	bool KillForMove(RE::Actor* a_victim, RE::Actor* a_attacker)
	{
		using HeldFn = bool (*)(RE::Actor*);
		using LiftFn = void (*)(RE::Actor*, bool);
		static const REL::Relocation<HeldFn> held{ REL::RelocationID(37665, 38619) };  // +6CC970; SE +6282C0
		static const REL::Relocation<LiftFn> lift{ REL::RelocationID(37664, 38618) };  // +6CC950; SE +6282A0
		if (held(a_victim)) {
			lift(a_victim, false);
		}
		ActionLog::Did("kill", a_victim);
		a_victim->KillImpl(a_attacker, 0.0f, true, false);
		return a_victim->IsDead();
	}

	PairRules::Whose KillBy(const RE::Actor* a_victim, const RE::Actor* a_attacker)
	{
		if (!a_victim || !a_attacker || !active.load(std::memory_order_relaxed)) {
			return PairRules::Whose::kNone;
		}
		std::scoped_lock l{ lock };
		return killMoves.Of(a_victim->GetFormID(), a_attacker->GetFormID(), Clock::now());
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty()) {
			return Report();
		}
		if (words[0] == "last") {
			return std::format("said {} | played {}", lastSaid, lastPlayed);
		}
		if (words[0] == "list") {
			return List();
		}
		if (words[0] == "holds") {
			return std::format("holds theirs {} | ours {}", lastHoldTheirs, lastHoldOurs);
		}
		if (words[0] == "find") {
			if ((words.size() != 2 && words.size() != 4) || (words[1] != "kill" && words[1] != "feed" && words[1] != "any")) {
				return "usage: pairs find <kill|feed|any> [<attacker> <victim>]";
			}
			if (words.size() == 2) {
				return Find(words[1]);
			}
			const auto attackerId = FormsCommand::ParseHex(words[2]);
			const auto victimId = FormsCommand::ParseHex(words[3]);
			const auto attacker = attackerId ? RE::TESForm::LookupByID<RE::Actor>(*attackerId) : nullptr;
			const auto victim = victimId ? RE::TESForm::LookupByID<RE::Actor>(*victimId) : nullptr;
			if (!attacker || !victim || attacker == victim) {
				return "refused: no such actors";
			}
			return Find(words[1], attacker, victim);
		}
		if (words[0] == "play") {
			return PlayCommand(words);
		}
		return "usage: pairs [last | list | holds | find <kill|feed|any> [<attacker> <victim>] | play <idle> <victim> [attacker]]";
	}
}
