#include "game/StandInPeace.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "game/Allies.h"
#include "game/Crime.h"
#include "game/Duels.h"
#include "game/Effects.h"
#include "game/EntryHook.h"
#include "game/NpcSync.h"
#include "game/OutOfSight.h"
#include "game/PeaceRules.h"
#include "game/RemotePlayers.h"
#include "game/Trade.h"
#include "game/Shots.h"
#include "game/VtableHook.h"
#include "net/FormsCommand.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <unordered_map>

namespace StandInPeace
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Ask = PeaceRules::Ask;
		constexpr std::size_t ASKS = static_cast<std::size_t>(Ask::kCount);

		// Character's functions the engine calls to ask an actor's AI about another (Actor's virtuals, Skyrim SE/AE
		// slots as CommonLibSSE-NG lists them).
		constexpr std::size_t CHECK_VALID_TARGET_INDEX = 0xD6;  // bool CheckValidTarget(TESObjectREFR& target)
		constexpr std::size_t INITIATE_DIALOGUE_INDEX = 0xD8;   // void InitiateDialogue(Actor* target, PackageLocation*, PackageLocation*)
		constexpr std::size_t INITIATE_SPECTATOR_INDEX = 0xDC;  // void InitiateSpectator(Actor* target)
		constexpr std::size_t INITIATE_FLEE_INDEX = 0xDD;       // void InitiateFlee(TESObjectREFR* fleeRef, ...)

		using CheckTargetFn = bool (*)(RE::Actor*, RE::TESObjectREFR&);
		using DialogueFn = void (*)(RE::Actor*, RE::Actor*, RE::PackageLocation*, RE::PackageLocation*);
		using SpectatorFn = void (*)(RE::Actor*, RE::Actor*);
		using FleeFn = void (*)(RE::Actor*, RE::TESObjectREFR*, bool, bool, bool, RE::TESObjectCELL*, RE::TESObjectREFR*, float, float);
		CheckTargetFn originalCheckTarget = nullptr;
		DialogueFn    originalDialogue = nullptr;
		SpectatorFn   originalSpectator = nullptr;
		FleeFn        originalFlee = nullptr;

		// Actor::CanAttackActor (+68C060, ID 37532; SE +5E7500, ID 36532; CommonLib's Actor::CanAttackActor): whether a_this may attack a_target at
		// all. A creature never asks CheckValidTarget on its way to a fight: what the rig saw (a wolf on the stand-in in 9 of
		// 15 reads, the target check asked once). Its fight is its combat group's: CombatGroup::AddTarget (+818870, 44704)
		// puts an actor on the group's target list only if every member may attack it (+818D90, 44708, asks this of each),
		// and every actor's target selector (CombatTargetSelectorStandard, +862040; its pick +8622E0) chooses among that
		// list alone. Every way an actor comes to a target goes through AddTarget: the combat manager's start of a fight
		// (+852060, 46873, which also asks this before it makes the controller), Actor::StartCombat with a fight going
		// (+6C93B0 -> +560FC0), a group's merging (+8198E0) and our player's (+854300). A member's joining asks it of each
		// target (+819430), a hit's reaction asks it of the attacker (+6CCC50), the group's detection of the rest
		// (+6FDE70). Refused here, a stand-in is on no group's list, so no actor of any kind can pick it, nor be made to by
		// a console's startcombat. The entry: mov [rsp+8], rbx; push rdi, on both game lines (+68C060; SE +5E7500).
		constexpr std::array<std::uint8_t, 6> CAN_ATTACK_START{ 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57 };
		using CanAttackFn = bool (*)(RE::Actor*, RE::Actor*);
		CanAttackFn originalCanAttack = nullptr;

		// Actor::IsHostileToActor (+68C9D0, ID 37537; SE +5E7E40, ID 36537): whether a_this is an enemy of a_target. It asks a_this's
		// fight, then the engine's judge of the two (+68C170, ID 37534; SE +5E7610, ID 36534), then a creature's aggro radius. The crosshair's
		// and the aim's pick of a target (+776FC0) and a shot's or an area's (+7EF290) ask it. The entry: mov [rsp+10h], rbx, on
		// both game lines.
		constexpr std::array<std::uint8_t, 5> IS_HOSTILE_START{ 0x48, 0x89, 0x5C, 0x24, 0x10 };
		CanAttackFn originalIsHostile = nullptr;
		bool        hostileHooked = false;

		// A friend's companion in one of those two questions (PeaceRules::JudgeCompanion), by answer. Any thread.
		std::array<std::atomic<std::uint64_t>, 4>  companionAsks{};
		AllyRules::Struck<PeaceRules::MAX_WATCHED> struck;  // whom one of them struck here
		std::atomic<std::uint64_t>                 strikes{ 0 };          // how often
		std::uint64_t                              companionsCalmed = 0;  // fights between them and ours ended by the sweep

		// Per kind of asking (PeaceRules::Ask): hooked, asked at all, turned away (any thread).
		std::array<bool, ASKS>                       hooked{};
		std::array<std::atomic<std::uint64_t>, ASKS> asked{};
		std::array<std::atomic<std::uint64_t>, ASKS> refused{};
		std::array<std::atomic<bool>, ASKS>          refusalTold{};
		std::atomic<RE::FormID>                      lastAsker{ 0 };
		std::atomic<RE::FormID>                      lastStandIn{ 0 };
		std::atomic<std::uint8_t>                    lastAsk{ static_cast<std::uint8_t>(Ask::kCount) };

		// The NPCs this game runs that may fight a friend's stand-in (PeaceRules::Foe), read by the hooks with no lock;
		// written on the main thread alone (Frame, TurnOn). Their asking whether a stand-in is a target is let through.
		PeaceRules::IdSet<PeaceRules::MAX_FOES> foes;
		std::atomic<std::uint64_t>              foeAsksLet{ 0 };
		std::atomic<bool>                       foeTold{ false };
		std::size_t                             foesNow = 0;   // at the last sweep
		std::uint64_t                           turnedOn = 0;  // foes told to fight a friend's stand-in that struck them
		// A friend's applied hit asked TurnOn (turnAsked=), and why nothing was done: the striker no stand-in here, the NPC
		// no foe (PeaceRules::Foe), or on the stand-in already (turnNoStandIn=, turnNoFoe=, turnAlready=).
		std::uint64_t                           turnAsked = 0;
		std::uint64_t                           turnNoStandIn = 0;
		std::uint64_t                           turnNoFoe = 0;
		std::uint64_t                           turnAlready = 0;
		RE::FormID                              lastTurnedOn = 0;

		// A foe's turn on a friend's stand-in, held (PeaceRules: TURN_PRIORITY): the engine's CombatTargetSelectorFixed, as
		// its constructor (+862A40, ID 47197; SE ID 45924) lays it out: NiRefObject (vtable 00, refCount 08), its combat
		// controller 10 (nulled by the controller's teardown, +560370), its target's handle 18, its priority 1C, its flags
		// 20 (1 on; 2 skipped: its target is off the group's list, +862AD0). Its virtual 5 (+862AD0) is that check, which
		// the engine's ordered attack (+763170) runs once it is made. Main thread.
		struct FixedSelector
		{
			void*                  vtable;      // 00
			std::uint32_t          refCount;    // 08
			std::uint32_t          pad0C;       // 0C
			RE::CombatController*  controller;  // 10
			std::uint32_t          target;      // 18 - ActorHandle
			std::int32_t           priority;    // 1C
			std::uint32_t          flags;       // 20
			std::uint32_t          pad24;       // 24
		};
		static_assert(offsetof(FixedSelector, controller) == 0x10 && offsetof(FixedSelector, flags) == 0x20 && sizeof(FixedSelector) == 0x28);
		constexpr std::uint32_t FIXED_SKIPPED = 2;
		constexpr std::size_t   FIXED_CHECK_INDEX = 5;

		struct Turn
		{
			RE::ActorHandle npc;
			RE::FormID      standIn = 0;
			FixedSelector*  selector = nullptr;  // one reference ours
		};
		std::unordered_map<RE::FormID, Turn> turns;
		std::uint64_t                        turnsReleased = 0;  // let go: the engine let the stand-in go, the fight ended, the foe gone
		std::uint64_t                        turnsReplaced = 0;  // on another friend's stand-in now
		std::uint64_t                        turnsFull = 0;      // MAX_TURNS held: started the fight only
		std::uint64_t                        turnNoFight = 0;    // no combat controller after StartCombat: started nothing to steer

		void Release(Turn& a_turn)
		{
			if (a_turn.selector) {
				// The last reference: its destructor (+862C30) takes it off the controller it is still on, and frees it.
				reinterpret_cast<RE::NiRefObject*>(a_turn.selector)->DecRefCount();
				a_turn.selector = nullptr;
			}
		}

		// Whether a held turn still steers its foe: on the foe's controller now, and not skipped.
		bool Live(const Turn& a_turn, RE::Actor* a_npc)
		{
			const auto controller = a_npc ? a_npc->GetActorRuntimeData().combatController : nullptr;
			return a_turn.selector && controller && a_turn.selector->controller == controller && (a_turn.selector->flags & FIXED_SKIPPED) == 0;
		}

		// A fixed selector on a_standIn joins a_controller's (CombatTargetSelectorFixed's constructor adds it, +561900).
		FixedSelector* MakeFixed(RE::CombatController* a_controller, RE::Actor* a_standIn)
		{
			using MakeFn = FixedSelector*(FixedSelector*, RE::CombatController*, RE::Actor*, std::int32_t);
			static REL::Relocation<MakeFn*> make{ REL::RelocationID(45924, 47197) };  // +862A40; SE +7B6810
			auto* memory = static_cast<FixedSelector*>(RE::malloc(sizeof(FixedSelector)));  // the engine's heap, as +763170's
			if (!memory) {
				return nullptr;
			}
			auto* selector = make(memory, a_controller, a_standIn, PeaceRules::TURN_PRIORITY);
			reinterpret_cast<RE::NiRefObject*>(selector)->IncRefCount();
			using CheckFn = void (*)(FixedSelector*);
			(*reinterpret_cast<CheckFn* const*>(selector))[FIXED_CHECK_INDEX](selector);
			return selector;
		}


		// The ghost flag (AfterUpdate): set again after an update had it off, and stand-ins with no process to hold it.
		std::atomic<std::uint64_t> ghostSet{ 0 };
		std::atomic<std::uint64_t> noProcess{ 0 };
		std::atomic<bool>          ghostTold{ false };

		// The sweep (main thread).
		PeaceRules::CalmBook book;
		Clock::time_point    nextSweep{};
		std::uint64_t        sweeps = 0;
		std::uint64_t        calmed = 0;
		std::uint64_t        givenUp = 0;
		std::size_t          targeting = 0;  // at the last sweep
		std::size_t          standInsFighting = 0;  // stand-ins in combat at the last sweep (none expected)
		std::uint64_t        standInsStopped = 0;   // stand-ins found in combat and taken out of it
		RE::FormID           lastStandInStopped = 0;
		RE::FormID           lastCalmed = 0;
		RE::FormID           lastCalmedFrom = 0;

		bool IsStandIn(const RE::TESObjectREFR* a_ref)
		{
			return a_ref && RemotePlayers::IsStandInId(a_ref->GetFormID());
		}

		// TESNPC::GetActivateText (+3C1000, AE ID 24716; a virtual, CommonLib's slot 4C): the crosshair's prompt (+757A70, AE ID
		// 40621) shows what it gives. Its reference is the person looked at: it reads that actor's own word on talking to the
		// player. It asks none of the reference's activation blocks, so it gave "Pickpocket" to a sneaking player and "Search"
		// over a friend who lay. A stand-in is given none: no, and the text left as it came, the game not asked. The crosshair's
		// pick is made elsewhere and still names the stand-in: our heals and the name over its head go by it.
		constexpr std::size_t ACTIVATE_TEXT_INDEX = 0x4C;
		using ActivateTextFn = bool (*)(RE::TESNPC*, RE::TESObjectREFR*, RE::BSString&);
		ActivateTextFn             originalActivateText = nullptr;
		bool                       promptHooked = false;
		std::atomic<std::uint64_t> promptsAsked{ 0 };   // of anyone
		std::atomic<std::uint64_t> promptsHidden{ 0 };  // of a stand-in

		bool ActivateText(RE::TESNPC* a_base, RE::TESObjectREFR* a_ref, RE::BSString& a_text)
		{
			promptsAsked.fetch_add(1, std::memory_order_relaxed);
			if (IsStandIn(a_ref)) {
				if (const auto give = Trade::Prompt(a_ref); !give.empty()) {
					a_text = give.c_str();
					return true;
				}
			}
			if (!PeaceRules::ShowsPrompt(IsStandIn(a_ref), true)) {
				if (promptsHidden.fetch_add(1, std::memory_order_relaxed) == 0) {
					logs::info("Peace: no prompt shown over stand-in {:08X}, the first", a_ref->GetFormID());
				}
				return false;
			}
			return originalActivateText(a_base, a_ref, a_text);
		}

		// Whether the engine's asking a_asker about a_other is turned away (PeaceRules::Refused); counted. Any thread.
		bool Turned(Ask a_ask, const RE::Actor* a_asker, const RE::TESObjectREFR* a_other, bool a_friendsDeed = false)
		{
			const auto i = static_cast<std::size_t>(a_ask);
			asked[i].fetch_add(1, std::memory_order_relaxed);
			// One of ours out of sight is left alone by all, and leaves all alone (OutOfSight.h).
			if ((a_asker && OutOfSight::Has(a_asker->GetFormID())) || (a_other && OutOfSight::Has(a_other->GetFormID()))) {
				refused[i].fetch_add(1, std::memory_order_relaxed);
				return true;
			}
			if (!RemotePlayers::AnyStandIn()) {
				return false;
			}
			const bool askerIs = IsStandIn(a_asker);
			const bool otherIs = IsStandIn(a_other);
			const bool askerFoe = otherIs && !askerIs && PeaceRules::FoeMayAsk(a_ask) && a_asker && foes.Contains(a_asker->GetFormID());
			if (!PeaceRules::Refused(askerIs, otherIs, a_friendsDeed, askerFoe)) {
				if (askerFoe && otherIs) {
					foeAsksLet.fetch_add(1, std::memory_order_relaxed);
					if (!foeTold.exchange(true)) {
						logs::info("Peace: {:08X}, an enemy this game runs, asked to {} stand-in {:08X}: let through (it may fight the friend here)",
							a_asker->GetFormID(), PeaceRules::Name(a_ask), a_other->GetFormID());
					}
				}
				return false;
			}
			refused[i].fetch_add(1, std::memory_order_relaxed);
			const auto asker = a_asker ? a_asker->GetFormID() : 0u;
			const auto standIn = askerIs ? asker : (a_other ? a_other->GetFormID() : 0u);
			lastAsker.store(asker, std::memory_order_relaxed);
			lastStandIn.store(standIn, std::memory_order_relaxed);
			lastAsk.store(static_cast<std::uint8_t>(a_ask), std::memory_order_relaxed);
			if (!refusalTold[i].exchange(true)) {
				logs::info("Peace: {:08X} asked to {} stand-in {:08X}{}: turned away (the first of its kind; counted in `peace`)", asker, PeaceRules::Name(a_ask),
					standIn, askerIs ? " (the stand-in itself asking)" : "");
			}
			return true;
		}

		bool CheckTarget(RE::Actor* a_this, RE::TESObjectREFR& a_target)
		{
			// A friend's deed, not the stand-in's AI, so let through (PeaceRules::Refused):
			// - Effects::Applying (thread_local): a friend's effect being put on an NPC we run, their stand-in its caster;
			//   Character's AddTarget (+6D7B90) asks the caster this before a hostile effect takes hold.
			// - Shots::InImpactOf (thread_local): the hits of a friend's arrow launched here from their stand-in, made in its
			//   move (slot 0xBE, +8009C0, ID 44204) or its impacts (+7FA910, 44123); each asks its shooter this (+802F40,
			//   ID 44218) before it makes the hit (+6CD2F0, 38627). Refused, a friend's arrow struck and never hit.
			// - What they do to our player when they may (Duels::Harms): a spell, a hazard, an explosion's own enchantment, each
			//   by AddTarget. What of it harms is judged after this, by effect (LetMagic) and by blow (Damage).
			const bool deed = PeaceRules::FriendsDeed(Effects::Applying(), Shots::InImpactOf(a_this), a_target.IsPlayerRef(),
				a_this && Duels::Harms(a_this->GetFormID()));
			if (Turned(Ask::kTarget, a_this, &a_target, deed)) {
				return false;
			}
			return originalCheckTarget(a_this, a_target);
		}

		PeaceRules::Side SideOf(const RE::Actor* a_actor, bool a_friends)
		{
			using Side = PeaceRules::Side;
			return a_friends ? Side::kFriends :
			       a_actor->IsPlayerRef() || Allies::IsOurs(a_actor->GetFormID()) ? Side::kOurs :
			       IsStandIn(a_actor) ? Side::kStandIn :
			                            Side::kOther;
		}

		struct Meeting
		{
			PeaceRules::Judged       judged = PeaceRules::Judged::kEngine;
			bool                     askerIs = false;  // the companion is the asker (kAsStandIn: whose place the stand-in takes)
			RE::NiPointer<RE::Actor> standIn;
		};

		// Whether that companion lately struck a comrade of a_asker's that this game runs (PeaceRules::Comrades). Any thread: the
		// engine's judge asks the same reaction of the same actor in the same question (+68C170), and the group is only told
		// from another's, never read into.
		bool ComradeStruck(RE::Actor* a_asker, std::uint32_t a_companion, Clock::time_point a_now)
		{
			return struck.LatelyBy(a_companion, a_now, [&](std::uint32_t a_victim, std::uint32_t a_handle) {
				RE::NiPointer<RE::Actor> victim;
				if (!RE::LookupReferenceByHandle(a_handle, victim) || !victim || victim->GetFormID() != a_victim) {
					return false;
				}
				using ReactionFn = std::uint32_t (*)(RE::Actor*, RE::Actor*, bool);  // FIGHT_REACTION, by factions and relationship
				static REL::Relocation<ReactionFn> reaction{ REL::RelocationID(36659, 37667) };  // +69CAD0; SE +5F7200
				const auto                         group = a_asker->GetCombatGroup();
				return PeaceRules::Comrades(group && group == victim->GetCombatGroup(), reaction(a_asker, victim.get(), false));
			});
		}

		// Two actors the engine asks about, when one may be a friend's companion (Allies::MayBeFriends, asked before this). a_groups:
		// the asker's own combat group is read too. Not from CanAttack: the engine asks that while it holds that very group
		// (+818D90, +819430), and reads only the target's there itself (+68C170 asks Actor::IsCombatTarget of the target).
		// CanAttack's yes to one struck is a yes to his comrades: his group takes the companion as a target only if each of its
		// members may attack it (+818D90; SE +76A720), and one who joins or brings a group along is asked the same (+818F00,
		// +8198E0; SE +76A890, +76B160). That begins no fight: whose enemy it is (IsHostile) stays between it and the one struck, and those in that fight.
		Meeting Meet(RE::Actor* a_asker, RE::Actor* a_other, bool a_groups)
		{
			Meeting    out;
			const auto asker = Allies::FriendsOf(a_asker->GetFormID());
			const auto other = Allies::FriendsOf(a_other->GetFormID());
			if (!asker && !other) {
				return out;
			}
			out.askerIs = asker.has_value();
			const auto& theirs = asker ? *asker : *other;
			const auto  companion = asker ? a_asker : a_other;
			const auto  against = asker ? a_other : a_asker;
			if (theirs.standIn != 0) {
				RE::NiPointer<RE::Actor> ref;
				if (RE::LookupReferenceByHandle(theirs.standIn, ref) && IsStandIn(ref.get())) {
					out.standIn = std::move(ref);
				}
			}
			const auto standIn = out.standIn.get();
			const auto sideOfAsker = SideOf(a_asker, asker.has_value());
			const auto sideOfOther = SideOf(a_other, other.has_value());
			bool       fighting = false;
			bool       foe = false;
			if (sideOfAsker == PeaceRules::Side::kOther || sideOfOther == PeaceRules::Side::kOther) {
				const auto target = against->GetActorRuntimeData().currentCombatTarget.get();
				const auto inFight = [&](const RE::Actor* a_one, RE::Actor* a_foe) {
					return a_one && a_foe && (a_groups || a_one != a_asker) && a_one->IsCombatTarget(a_foe);
				};
				const auto now = Clock::now();
				fighting = struck.Lately(against->GetFormID(), theirs.actor, now) || (!a_groups && !asker && ComradeStruck(a_asker, theirs.actor, now)) ||
				           (target && (target.get() == companion || target.get() == standIn)) ||
				           inFight(companion, against) || inFight(standIn, against) || inFight(against, companion) || inFight(against, standIn);
				foe = foes.Contains(against->GetFormID());
			}
			out.judged = PeaceRules::JudgeCompanion(sideOfAsker, sideOfOther, standIn && Duels::Harms(standIn->GetFormID()), fighting, foe);
			if (out.judged == PeaceRules::Judged::kAsStandIn && !standIn) {
				out.judged = PeaceRules::Judged::kEngine;  // the friend is not here: nobody to judge it by
			}
			return out;
		}

		// The engine's answer (a_original), or the one a friend's companion has by its leader. Any thread.
		bool Answer(RE::Actor* a_asker, RE::Actor* a_other, bool a_groups, CanAttackFn a_ask, CanAttackFn a_original)
		{
			if (!a_asker || !a_other || a_asker == a_other || !Allies::MayBeFriends(a_asker->GetFormID(), a_other->GetFormID())) {
				return a_original(a_asker, a_other);
			}
			const auto met = Meet(a_asker, a_other, a_groups);
			companionAsks[static_cast<std::size_t>(met.judged)].fetch_add(1, std::memory_order_relaxed);
			switch (met.judged) {
			case PeaceRules::Judged::kNo:
				return false;
			case PeaceRules::Judged::kYes:
				return true;
			case PeaceRules::Judged::kAsStandIn:
				return met.askerIs ? a_ask(met.standIn.get(), a_other) : a_ask(a_asker, met.standIn.get());
			default:
				return a_original(a_asker, a_other);
			}
		}

		bool CanAttack(RE::Actor* a_this, RE::Actor* a_target)
		{
			if (Turned(Ask::kAttack, a_this, a_target)) {
				return false;
			}
			// (asked as the stand-in: this again, which turns a stand-in away as ever)
			return Answer(a_this, a_target, false, &CanAttack, originalCanAttack);
		}

		bool IsHostile(RE::Actor* a_this, RE::Actor* a_target)
		{
			return Answer(a_this, a_target, true, originalIsHostile, originalIsHostile);
		}

		// Whether a_actor fights a_other though one is a friend's companion and the other on our side (PeaceRules::Apart): begun
		// before this game knew whose it is, for nothing here begins one. Main thread, no combat group held.
		bool FightsAFriend(RE::Actor* a_actor, RE::Actor* a_other)
		{
			if (!Allies::MayBeFriends(a_actor->GetFormID(), a_other->GetFormID())) {
				return false;
			}
			const auto met = Meet(a_actor, a_other, false);
			const auto target = a_actor->GetActorRuntimeData().currentCombatTarget.get();
			return PeaceRules::Apart(met.judged, SideOf(met.askerIs ? a_other : a_actor, false), target.get() == a_other, a_actor->IsCombatTarget(a_other));
		}

		void Dialogue(RE::Actor* a_this, RE::Actor* a_target, RE::PackageLocation* a_first, RE::PackageLocation* a_second)
		{
			if (Turned(Ask::kTalk, a_this, a_target)) {
				return;
			}
			originalDialogue(a_this, a_target, a_first, a_second);
		}

		void Spectator(RE::Actor* a_this, RE::Actor* a_target)
		{
			if (Turned(Ask::kWatch, a_this, a_target)) {
				return;
			}
			originalSpectator(a_this, a_target);
		}

		void Flee(RE::Actor* a_this, RE::TESObjectREFR* a_fleeRef, bool a_runOnce, bool a_knows, bool a_combatMode, RE::TESObjectCELL* a_cell, RE::TESObjectREFR* a_ref,
			float a_fleeFromDist, float a_fleeToDist)
		{
			if (Turned(Ask::kFlee, a_this, a_fleeRef)) {
				return;
			}
			originalFlee(a_this, a_fleeRef, a_runOnce, a_knows, a_combatMode, a_cell, a_ref, a_fleeFromDist, a_fleeToDist);
		}

		template <class Fn>
		bool HookSlot(std::uintptr_t a_vtable, std::size_t a_index, Fn a_hook, Fn& a_original, std::string_view a_what)
		{
			return VtableHook::Slot(a_vtable, a_index, a_hook, a_original, "Peace", a_what);
		}

		// Our player's bounty, every crime faction's together (the rig's: a stand-in hit or witnessed makes none).
		std::int64_t Bounty()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data || !RE::PlayerCharacter::GetSingleton()) {
				return -1;
			}
			std::int64_t total = 0;
			for (const auto faction : data->GetFormArray<RE::TESFaction>()) {
				if (faction && faction->TracksCrimes()) {
					total += faction->GetCrimeGold();
				}
			}
			return total;
		}

		// Whether a_npc, an NPC this game runs, may fight a friend's stand-in now (PeaceRules::Foe). Main thread.
		// Actor::IsHostileToActor (+68C9D0, ID 37537) asks its combat group, its factions' reaction with its aggression
		// (+68C170), a crime on the player (told from the rest by Crime::OursAlone); Actor::IsGuard reads the guard bit of its bool bits.
		bool IsFoe(RE::Actor* a_npc)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!a_npc || !player) {
				return false;
			}
			const bool hostile = a_npc->IsHostileToActor(player);
			if (!hostile) {
				Crime::Calm(a_npc);
			}
			return PeaceRules::Foe(!a_npc->IsDead(), a_npc->IsGuard(), a_npc->IsPlayerTeammate(), hostile, hostile && Crime::OursAlone(a_npc));
		}

		// Whom the combat group of a_actor has for targets, for the reader (`peace hostile`): ids, or none. Main thread.
		std::string Listed(const RE::Actor* a_actor)
		{
			std::string out;
			if (const auto group = a_actor->GetCombatGroup()) {
				RE::BSReadLockGuard reading{ group->lock };
				for (const auto& target : group->targets) {
					const auto actor = target.targetHandle.get();
					out += std::format("{}{:08X}", out.empty() ? "" : ",", actor ? actor->GetFormID() : 0u);
				}
			}
			return out.empty() ? "none" : out;
		}

		struct Fighter
		{
			RE::NiPointer<RE::Actor> actor;
			RE::FormID               standIn = 0;
		};

		// Every actor in high and middle-high process whose combat target is a stand-in, and the stand-ins in combat.
		// a_apart: those in a fight between a friend's companion and our side (FightsAFriend).
		std::vector<Fighter> FightersOfStandIns(std::vector<RE::NiPointer<RE::Actor>>* a_standInsFighting, std::vector<RE::NiPointer<RE::Actor>>* a_apart = nullptr)
		{
			std::vector<Fighter>                  out;
			std::vector<RE::NiPointer<RE::Actor>> fighting;
			std::vector<RE::NiPointer<RE::Actor>> theirs;  // friends' companions, and those on our side with our player
			std::vector<RE::NiPointer<RE::Actor>> ours;
			const auto                            lists = RE::ProcessLists::GetSingleton();
			const auto           player = RE::PlayerCharacter::GetSingleton();
			const bool           friends = a_apart && player && Allies::AnyFriends();
			if (lists) {
				for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
					for (const auto& handle : *handles) {
						const auto actor = handle.get();
						if (!actor || actor.get() == player || actor->IsDeleted() || actor->IsDisabled()) {
							continue;
						}
						if (IsStandIn(actor.get())) {
							if (actor->IsInCombat()) {
								fighting.push_back(actor);
							}
							continue;
						}
						const auto target = actor->GetActorRuntimeData().currentCombatTarget.get();
						if (target && IsStandIn(target.get())) {
							out.push_back({ actor, target->GetFormID() });
						} else if (friends) {
							if (Allies::FriendsOf(actor->GetFormID())) {
								theirs.push_back(actor);
							} else if (Allies::IsOurs(actor->GetFormID())) {
								ours.push_back(actor);
							}
						}
					}
				}
			}
			if (!theirs.empty()) {
				const auto fightsOne = [](const RE::NiPointer<RE::Actor>& a_one, const auto& a_others) {
					return std::ranges::any_of(a_others, [&](const auto& a_other) { return FightsAFriend(a_one.get(), a_other.get()); });
				};
				std::ranges::copy_if(ours, std::back_inserter(*a_apart), [&](const auto& a_one) { return fightsOne(a_one, theirs); });
				ours.emplace_back(player);  // whom they may fight, never told to stop
				std::ranges::copy_if(theirs, std::back_inserter(*a_apart), [&](const auto& a_one) { return fightsOne(a_one, ours); });
			}
			if (a_standInsFighting) {
				*a_standInsFighting = std::move(fighting);
			}
			return out;
		}

		// Those told to stop, by the same book as those who fight a stand-in.
		void StopApart(const std::vector<RE::NiPointer<RE::Actor>>& a_apart, Clock::time_point a_now)
		{
			for (const auto& actor : a_apart) {
				if (book.Seen(actor->GetFormID(), a_now) == PeaceRules::Calm::kStop) {
					ActionLog::Did("stop the combat of", actor);
					actor->StopCombat();
					if (++companionsCalmed == 1) {
						logs::info("Peace: {:08X} was in a fight between a friend's companion and our side: told to stop (the first)", actor->GetFormID());
					}
				}
			}
		}

		// The actors on the cast line from our player through a stand-in (PeaceRules::OnLine), alive, never our player or a
		// stand-in: whom a spell passing through it would hit.
		struct Bystander
		{
			RE::FormID id = 0;
			float      along = 0.0f;  // how far from our player
		};

		std::vector<Bystander> OnTheLine(const RE::NiPoint3& a_from, const RE::NiPoint3& a_through, float a_beyond, float a_width)
		{
			std::vector<Bystander> out;
			const auto             player = RE::PlayerCharacter::GetSingleton();
			const auto             lists = RE::ProcessLists::GetSingleton();
			if (!player || !lists) {
				return out;
			}
			const PeaceRules::Flat from{ a_from.x, a_from.y };
			const PeaceRules::Flat through{ a_through.x, a_through.y };
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& handle : *handles) {
					const auto actor = handle.get();
					if (!actor || actor.get() == player || actor->IsDeleted() || actor->IsDisabled() || actor->IsDead() || IsStandIn(actor.get())) {
						continue;
					}
					const auto at = actor->GetPosition();
					if (PeaceRules::OnLine(from, through, { at.x, at.y }, a_beyond, a_width)) {
						out.push_back({ actor->GetFormID(), at.GetDistance(a_from) });
					}
				}
			}
			return out;
		}
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_Character[0] };
		const auto                      address = vtable.address();
		hooked[static_cast<std::size_t>(Ask::kTarget)] =
			HookSlot<CheckTargetFn>(address, CHECK_VALID_TARGET_INDEX, &CheckTarget, originalCheckTarget, "Character combat target check");
		hooked[static_cast<std::size_t>(Ask::kTalk)] = HookSlot<DialogueFn>(address, INITIATE_DIALOGUE_INDEX, &Dialogue, originalDialogue, "Character dialogue start");
		hooked[static_cast<std::size_t>(Ask::kWatch)] = HookSlot<SpectatorFn>(address, INITIATE_SPECTATOR_INDEX, &Spectator, originalSpectator, "Character spectator start");
		hooked[static_cast<std::size_t>(Ask::kFlee)] = HookSlot<FleeFn>(address, INITIATE_FLEE_INDEX, &Flee, originalFlee, "Character flee start");
		hooked[static_cast<std::size_t>(Ask::kAttack)] = EntryHook::Hook<CanAttackFn>(REL::RelocationID(36532, 37532).address(),  // +68C060; SE +5E7500
			CAN_ATTACK_START, &CanAttack,
			originalCanAttack, "Peace", "actor's may-it-attack check", "a creature may still make a friend's stand-in or companion its combat target; the sweep tells it to stop, a companion's only if it is on our side");
		hostileHooked = EntryHook::Hook<CanAttackFn>(REL::RelocationID(36537, 37537).address(),  // +68C9D0; SE +5E7E40
			IS_HOSTILE_START, &IsHostile,
			originalIsHostile, "Peace", "actor's is-it-an-enemy check", "the aim may still take a friend's summon or raised body for an enemy");
		if (!hooked[static_cast<std::size_t>(Ask::kTarget)]) {
			logs::warn("Peace: NPCs here may pick a friend's stand-in as a combat target; the sweep tells them to stop");
		}
		REL::Relocation<std::uintptr_t> person{ RE::VTABLE_TESNPC[0] };
		promptHooked = HookSlot<ActivateTextFn>(person.address(), ACTIVATE_TEXT_INDEX, &ActivateText, originalActivateText, "person's activation prompt");
		if (!promptHooked) {
			logs::warn("Peace: a Pickpocket or Search prompt may show over a friend's stand-in (it does nothing)");
		}
	}

	void AfterUpdate(RE::Actor* a_standIn)
	{
		if (!a_standIn) {
			return;
		}
		const auto process = a_standIn->GetActorRuntimeData().currentProcess;
		const auto cached = process ? process->cachedValues : nullptr;
		if (!cached) {
			noProcess.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		// The game's own SetGhost (+675770, ID 37276; SE +5D25E0, ID 36287), as the console's SetGhost (+35C1E0): Actor::IsGhost (+6756B0, ID 37275), which
		// the hit and combat code asks, reads the cached flag only while the reference holds ExtraGhost (0x1F); the flag alone
		// left IsGhost false on the rig, and a wolf's bite landed. SetGhost adds the extra, sets the flag and marks the change.
		if (!a_standIn->IsGhost()) {
			using SetGhostFn = void(RE::Actor*, bool);
			static REL::Relocation<SetGhostFn*> setGhost{ REL::RelocationID(36287, 37276) };  // +675770; SE +5D25E0
			setGhost(a_standIn, true);
			cached->flags.set(RE::CachedValues::Flags::kActorIsGhost);
			if (ghostSet.fetch_add(1, std::memory_order_relaxed) == 0 && !ghostTold.exchange(true)) {
				logs::info("Peace: stand-in {:08X} made a ghost here (weapons and spells pass through it)", a_standIn->GetFormID());
			}
		}
	}

	void Frame()
	{
		const auto now = Clock::now();
		if (now < nextSweep) {
			return;
		}
		nextSweep = now + PeaceRules::SWEEP_EVERY;
		if (!RemotePlayers::AnyStandIn()) {
			targeting = 0;
			standInsFighting = 0;
			foes.Assign({});  // an enemy of the players is renewed below: none is kept from when a friend was here
			foesNow = 0;
			// A friend who is elsewhere can have a companion here all the same.
			if (Allies::AnyFriends()) {
				book.Age(now);
				std::vector<RE::NiPointer<RE::Actor>> apart;
				(void)FightersOfStandIns(nullptr, &apart);
				StopApart(apart, now);
			} else if (book.Size() != 0) {
				book.Clear();
			}
			return;
		}
		++sweeps;
		book.Age(now);
		// The NPCs we run that may fight a stand-in: before the sweep, which leaves their fights with stand-ins alone.
		{
			std::vector<std::uint32_t> ids;
			for (const auto& [key, actor] : NpcSync::RunActors()) {
				if (IsFoe(actor.get())) {
					ids.push_back(actor->GetFormID());
				}
			}
			foes.Assign(ids);
			foesNow = std::min(ids.size(), PeaceRules::MAX_FOES);
		}
		// The turns held: let go once they no longer steer their foe (PeaceRules::KeepTurn).
		for (auto it = turns.begin(); it != turns.end();) {
			const auto npc = it->second.npc.get();
			if (PeaceRules::KeepTurn(npc && npc->Is3DLoaded(), npc && IsFoe(npc.get()), npc && Live(it->second, npc.get()))) {
				++it;
				continue;
			}
			Release(it->second);
			it = turns.erase(it);
			++turnsReleased;
		}
		std::vector<RE::NiPointer<RE::Actor>> standInsInCombat;
		std::vector<RE::NiPointer<RE::Actor>> apart;
		const auto                            fighters = FightersOfStandIns(&standInsInCombat, &apart);
		StopApart(apart, now);
		targeting = fighters.size();
		standInsFighting = standInsInCombat.size();
		// A stand-in in combat itself (its engine-run furniture update put it there, or a console's startcombat named it):
		// its AI never runs, so it would never leave that state on its own. Taken out of it, by the same book.
		for (const auto& standIn : standInsInCombat) {
			switch (book.Seen(standIn->GetFormID(), now)) {
			case PeaceRules::Calm::kStop:
				ActionLog::Did("stop the combat of", standIn);
				standIn->StopCombat();
				++standInsStopped;
				lastStandInStopped = standIn->GetFormID();
				if (standInsStopped == 1 || standInsStopped % 50 == 0) {
					logs::info("Peace: stand-in {:08X} was in a fight here: taken out of it ({} so far)", lastStandInStopped, standInsStopped);
				}
				break;
			case PeaceRules::Calm::kGiveUp:
				++givenUp;
				logs::warn("Peace: stand-in {:08X} is in a fight again each time it is taken out ({} times in {} s): left for {} s", standIn->GetFormID(), PeaceRules::CALM_TRIES,
					std::chrono::duration_cast<std::chrono::seconds>(PeaceRules::CALM_WINDOW).count(),
					std::chrono::duration_cast<std::chrono::seconds>(PeaceRules::CALM_REST).count());
				break;
			case PeaceRules::Calm::kWait:
				break;
			}
		}
		for (const auto& fighter : fighters) {
			if (foes.Contains(fighter.actor->GetFormID())) {
				continue;  // an enemy we run, fighting the friend here: its fight (PeaceRules::Foe)
			}
			switch (book.Seen(fighter.actor->GetFormID(), now)) {
			case PeaceRules::Calm::kStop:
				ActionLog::Did("stop the combat of", fighter.actor);
				fighter.actor->StopCombat();
				++calmed;
				lastCalmed = fighter.actor->GetFormID();
				lastCalmedFrom = fighter.standIn;
				if (calmed == 1 || calmed % 50 == 0) {
					logs::info("Peace: {:08X} was fighting stand-in {:08X}: told to stop ({} told so far)", lastCalmed, fighter.standIn, calmed);
				}
				break;
			case PeaceRules::Calm::kGiveUp:
				++givenUp;
				logs::warn("Peace: {:08X} fights stand-in {:08X} again each time it is told to stop ({} times in {} s): left alone for {} s", fighter.actor->GetFormID(),
					fighter.standIn, PeaceRules::CALM_TRIES, std::chrono::duration_cast<std::chrono::seconds>(PeaceRules::CALM_WINDOW).count(),
					std::chrono::duration_cast<std::chrono::seconds>(PeaceRules::CALM_REST).count());
				break;
			case PeaceRules::Calm::kWait:
				break;
			}
		}
	}

	void Struck(RE::Actor* a_attacker, RE::Actor* a_target)
	{
		if (!a_attacker || !a_target || !Allies::MayBeFriends(a_attacker->GetFormID(), 0) || !Allies::FriendsOf(a_attacker->GetFormID())) {
			return;
		}
		if (SideOf(a_target, Allies::IsFriends(a_target->GetFormID())) == PeaceRules::Side::kOther) {
			// A copy's fight is its own game's: ours have no part in it for its sake.
			struck.Note(a_target->GetFormID(), a_attacker->GetFormID(), Clock::now(), NpcSync::OthersCopy(a_target) ? 0u : a_target->GetHandle().native_handle());
			strikes.fetch_add(1, std::memory_order_relaxed);
		}
	}

	bool TurnOn(RE::Actor* a_npc, RE::Actor* a_standIn)
	{
		++turnAsked;
		if (!a_npc || !a_standIn || !IsStandIn(a_standIn)) {
			++turnNoStandIn;
			return false;
		}
		if (!IsFoe(a_npc)) {
			++turnNoFoe;
			return false;
		}
		foes.Add(a_npc->GetFormID());
		const auto id = a_npc->GetFormID();
		const auto standIn = a_standIn->GetFormID();
		// Actor::StartCombat (+6C93B0, ID 38561): with a fight going it adds the target to its combat group (+560FC0, then
		// CombatGroup::AddTarget +818870, which asks CanAttackActor of each member: a foe's asking is let through); with
		// none it starts one on it. It refuses a dead or player asker; a ghost target it does not check (Actor::IsGhost
		// +6756B0 is asked by the hit code, +6CBEE0 and +6CD2F0, not the target selection). On the group's list, the fixed
		// selector made below makes it the target (PeaceRules, TURN_PRIORITY): the standard pick (+8622E0) alone kept the
		// player it was fighting.
		a_npc->StartCombat(a_standIn);
		auto       it = turns.find(id);
		const bool held = it != turns.end();
		switch (PeaceRules::TurnOf(held, held && Live(it->second, a_npc), held && it->second.standIn == standIn, turns.size())) {
		case PeaceRules::Turn::kAlready:
			++turnAlready;
			return false;  // fighting the friend already
		case PeaceRules::Turn::kFull:
			++turnsFull;
			return true;
		case PeaceRules::Turn::kReplace:
			Release(it->second);
			turns.erase(it);
			++turnsReplaced;
			break;
		case PeaceRules::Turn::kNew:
			break;
		}
		const auto controller = a_npc->GetActorRuntimeData().combatController;
		if (!controller) {
			++turnNoFight;
			return false;
		}
		const auto selector = MakeFixed(controller, a_standIn);
		if (!selector) {
			++turnNoFight;
			return false;
		}
		turns[id] = Turn{ .npc = a_npc->GetHandle(), .standIn = standIn, .selector = selector };
		++turnedOn;
		lastTurnedOn = id;
		if (turnedOn == 1 || turnedOn % 50 == 0) {
			logs::info("Peace: {:08X} turns on stand-in {:08X}, who struck it ({} so far; its fixed selector {})", lastTurnedOn, standIn, turnedOn,
				selector->flags & FIXED_SKIPPED ? "skipped: the stand-in is not on its group's list" : "steers it");
		}
		return true;
	}

	bool IsFoeId(RE::FormID a_id)
	{
		return foes.Contains(a_id);
	}

	void Clear()
	{
		for (auto& [id, turn] : turns) {
			Release(turn);
		}
		turns.clear();
		foes.Assign({});
		foesNow = 0;
		struck.Clear();
		book.Clear();
		targeting = 0;
		standInsFighting = 0;
	}

	std::string Command(std::string_view a_args)
	{
		if (a_args == "targeting") {
			std::vector<RE::NiPointer<RE::Actor>> fighting;
			const auto                            fighters = FightersOfStandIns(&fighting);
			std::string                           out = std::format("targeting={} standInsFighting={}", fighters.size(), fighting.size());
			for (const auto& fighter : fighters) {
				const auto base = fighter.actor->GetActorBase();
				out += std::format(" | {:08X} base={:08X} standIn={:08X} dead={}", fighter.actor->GetFormID(), base ? base->GetFormID() : 0u, fighter.standIn,
					fighter.actor->IsDead() ? 1 : 0);
			}
			return out;
		}
		// peace hostile <a> <b>: whether the first is an enemy of the second as the engine is answered, and may attack it, and by
		// what (PeaceRules::Judged; engine: neither is a friend's companion); aTargets, bTargets: whom their combat groups fight.
		if (const auto words = DevLine::Words(a_args); !words.empty() && words[0] == "hostile") {
			const auto one = words.size() == 3 ? FormsCommand::ParseHex(words[1]) : std::nullopt;
			const auto two = words.size() == 3 ? FormsCommand::ParseHex(words[2]) : std::nullopt;
			if (!one || !two) {
				return "usage: peace hostile <actor hex> <actor hex>";
			}
			const auto a = RE::TESForm::LookupByID<RE::Actor>(*one);
			const auto b = RE::TESForm::LookupByID<RE::Actor>(*two);
			if (!a || !b) {
				return std::format("hostile none ({:08X} is no actor here)", a ? *two : *one);
			}
			const auto judged = Allies::MayBeFriends(*one, *two) ? Meet(a, b, true).judged : PeaceRules::Judged::kEngine;
			return std::format("hostile={} mayAttack={} by={} a={:08X} b={:08X} aCombat={} bCombat={} aTargets={} bTargets={}", a->IsHostileToActor(b) ? 1 : 0, a->CanAttackActor(b) ? 1 : 0,
				PeaceRules::Name(judged), *one, *two, a->IsInCombat() ? 1 : 0, b->IsInCombat() ? 1 : 0, Listed(a), Listed(b));
		}
		// peace find <base> [radius]: the nearest actor of that base to our player (the rig's creature, placed with the
		// console), alive or dead, never a stand-in: its id, how far, whether it is dead or in combat, and its target.
		const auto words = DevLine::Words(a_args);
		// peace line <stand-in> [beyond] [width]: the actors on the line from our player through that stand-in (whom a
		// spell passing through it would hit; the rig casts only on a clear line).
		if (!words.empty() && words[0] == "line") {
			const auto id = words.size() > 1 ? FormsCommand::ParseHex(words[1]) : std::nullopt;
			const auto beyond = words.size() > 2 ? DevLine::Number(words[2]) : std::optional<std::uint64_t>{ static_cast<std::uint64_t>(PeaceRules::LINE_BEYOND) };
			const auto width = words.size() > 3 ? DevLine::Number(words[3]) : std::optional<std::uint64_t>{ static_cast<std::uint64_t>(PeaceRules::LINE_WIDTH) };
			if (!id || !beyond || !width || words.size() > 4) {
				return "usage: peace line <stand-in hex> [beyond] [width]";
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto standIn = RE::TESForm::LookupByID<RE::Actor>(*id);
			if (!player || !standIn || !IsStandIn(standIn)) {
				return std::format("line none ({:08X} is no stand-in here)", *id);
			}
			const auto bystanders = OnTheLine(player->GetPosition(), standIn->GetPosition(), static_cast<float>(*beyond), static_cast<float>(*width));
			std::string out = std::format("line clear={} n={} standIn={:08X} beyond={} width={}", bystanders.empty() ? 1 : 0, bystanders.size(), *id, *beyond, *width);
			for (const auto& bystander : bystanders) {
				out += std::format(" | {:08X} along={:.0f}", bystander.id, bystander.along);
			}
			return out;
		}
		if (!words.empty() && words[0] == "find") {
			const auto base = words.size() > 1 ? FormsCommand::ParseHex(words[1]) : std::nullopt;
			const auto radius = words.size() > 2 ? DevLine::Number(words[2]) : std::optional<std::uint64_t>{ 2000 };
			// a fourth word: "all" lists the ids of every one (the rig tells the one its placeatme made by those new since),
			// or an id reads that one alone (a wolf an earlier leg left is not it: the rig judged the wrong wolf so)
			const bool all = words.size() > 3 && words[3] == "all";
			const auto only = words.size() > 3 && !all ? FormsCommand::ParseHex(words[3]) : std::nullopt;
			if (!base || !radius || words.size() > 4 || (words.size() > 3 && !all && !only)) {
				return "usage: peace find <base hex> [radius] [all | <id hex>]";
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto lists = RE::ProcessLists::GetSingleton();
			if (!player || !lists) {
				return "actor none (not in the world)";
			}
			const auto               from = player->GetPosition();
			// The nearest living one, else the nearest dead one: a corpse of that base near the player (a wild wolf the
			// scene's guards killed) must not stand for the one the rig just placed (it read as dead at once on the rig).
			RE::NiPointer<RE::Actor> best;
			float                    bestDistance = static_cast<float>(*radius);
			bool                     bestDead = true;
			std::string              ids;
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& handle : *handles) {
					const auto actor = handle.get();
					if (!actor || actor.get() == player || actor->IsDeleted() || actor->IsDisabled() || IsStandIn(actor.get())) {
						continue;
					}
					const auto actorBase = actor->GetActorBase();
					if (!actorBase || actorBase->GetFormID() != *base || (only && actor->GetFormID() != *only)) {
						continue;
					}
					if (all && actor->GetPosition().GetDistance(from) <= static_cast<float>(*radius)) {
						ids += std::format("{}{:08X}", ids.empty() ? "" : ",", actor->GetFormID());
					}
					const auto distance = actor->GetPosition().GetDistance(from);
					const bool dead = actor->IsDead();
					if (distance > static_cast<float>(*radius) || (dead && !bestDead)) {
						continue;
					}
					if (!best || (bestDead && !dead) || distance <= bestDistance) {
						best = actor;
						bestDistance = distance;
						bestDead = dead;
					}
				}
			}
			if (all) {
				return std::format("actors base={:08X} ids={}", *base, ids.empty() ? "-" : ids);
			}
			if (!best) {
				return std::format("actor none (no {:08X} within {})", *base, *radius);
			}
			const auto target = best->GetActorRuntimeData().currentCombatTarget.get();
			return std::format("actor id={:08X} base={:08X} dist={:.0f} dead={} combat={} target={:08X} targetStandIn={}", best->GetFormID(), *base, bestDistance,
				best->IsDead() ? 1 : 0, best->IsInCombat() ? 1 : 0, target ? target->GetFormID() : 0u, target && IsStandIn(target.get()) ? 1 : 0);
		}
		if (!a_args.empty()) {
			return "usage: peace [targeting | hostile <a hex> <b hex> | find <base hex> [radius] [all | <id hex>] | line <stand-in hex> [beyond] [width]]";
		}
		std::string hooks;
		std::string asks;
		for (std::size_t i = 0; i < ASKS; ++i) {
			const auto name = PeaceRules::Name(static_cast<Ask>(i));
			hooks += std::format("{}{}:{}", i == 0 ? "" : ",", name, hooked[i] ? 1 : 0);
			asks += std::format(" {}Asked={} {}Refused={}", name, asked[i].load(std::memory_order_relaxed), name, refused[i].load(std::memory_order_relaxed));
		}
		const auto last = lastAsk.load(std::memory_order_relaxed);
		return std::format("peace hooks={}{} sweeps={} calmed={} givenUp={} targeting={} standInsFighting={} standInsStopped={} lastStandInStopped={:08X} book={} bookGivenUp={} "
						   "foes={} foeAsksLet={} turnedOn={} lastTurnedOn={:08X} turnAsked={} turnNoStandIn={} turnNoFoe={} turnAlready={} turnsHeld={} turnsReplaced={} turnsReleased={} turnsFull={} turnNoFight={} "
						   "lastAsker={:08X} lastAsk={} lastStandIn={:08X} lastCalmed={:08X} lastCalmedFrom={:08X} hostileHooked={} companionEngine={} companionNo={} companionYes={} companionAsStandIn={} companionStrikes={} companionsCalmed={} ghostSet={} noProcess={} promptHooked={} promptsAsked={} promptsHidden={} bounty={}{}",
			hooks, asks, sweeps, calmed, givenUp, targeting, standInsFighting, standInsStopped, lastStandInStopped, book.Size(), book.GivenUp(), foesNow,
			foeAsksLet.load(std::memory_order_relaxed), turnedOn, lastTurnedOn, turnAsked, turnNoStandIn, turnNoFoe, turnAlready, turns.size(), turnsReplaced, turnsReleased, turnsFull, turnNoFight,
			lastAsker.load(std::memory_order_relaxed),
			last < ASKS ? PeaceRules::Name(static_cast<Ask>(last)) : std::string_view{ "none" }, lastStandIn.load(std::memory_order_relaxed), lastCalmed, lastCalmedFrom,
			hostileHooked ? 1 : 0, companionAsks[0].load(std::memory_order_relaxed), companionAsks[1].load(std::memory_order_relaxed),
			companionAsks[2].load(std::memory_order_relaxed), companionAsks[3].load(std::memory_order_relaxed), strikes.load(std::memory_order_relaxed), companionsCalmed,
			ghostSet.load(std::memory_order_relaxed), noProcess.load(std::memory_order_relaxed), promptHooked ? 1 : 0,
			promptsAsked.load(std::memory_order_relaxed), promptsHidden.load(std::memory_order_relaxed), Bounty(), RemotePlayers::Peace());
	}
}
