#include "game/NpcSync.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/Allies.h"
#include "game/CopyHealth.h"
#include "game/Damage.h"
#include "game/Guards.h"
#include "game/Knocks.h"
#include "game/NpcRules.h"
#include "game/NpcSyncParts.h"
#include "game/PairRules.h"
#include "game/Pairs.h"
#include "game/PeaceRules.h"
#include "game/RemotePlayers.h"
#include "game/StoryLives.h"
#include "game/VtableHook.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <span>
#include <unordered_map>

// Kills (docs/DESIGN.md, "NPC health and deaths"; CopyHealth.h), the game's side: a copy dies here only on its runner's word, so a kill
// of one is held (KillHook), what is owed of it is kept until its runner has it, and the session's kills are put through here.
// The hooks run on any thread; the rest on the main one.
namespace NpcSync
{
	inline namespace Parts
	{
		// This thread kills a copy on its runner's (or the session's) word: the kill hook lets it through (KillHook).
		thread_local bool killingOnWord = false;
		OnWord::OnWord() { killingOnWord = true; }
		OnWord::~OnWord() { killingOnWord = false; }

		std::mutex            heldLock;  // taken after copyLock, never before it
		CopyHealth::HeldKills held;      // under heldLock: what is owed of the kills held here (KillHook)
		CopyHealth::ScriptLifts  lifts;    // under heldLock: the scripts' runs that end an NPC's protection and kill it
		CopyHealth::NobodysKills nobodys;  // under heldLock: kills with nobody behind them, of NPCs we run and of copies
		std::unordered_map<RE::FormID, Clock::time_point> npcMoves;  // under heldLock: copies a kill move of an NPC we run killed here, not said yet

		// ---- a copy dies here only on its runner's word (CopyHealth::DiesHere) ----

		// Actor::KillImpl, hooked in Character's vtable (any thread: the engine's damage jobs, scripts). A copy of an NPC
		// another game runs that something here would kill (an NPC's blow of this game, a friend's stand-in's shot, a fall,
		// a script's Kill, our player's blow) is held at one point of health instead: its own death scripts would run at
		// once (a dragon's soul given and its skin turned to bones, a kill counted, a quest stage) for an NPC that lives in
		// its runner's game, and it would be raised REVIVE_AFTER later. Our player's held blow goes to the runner as a
		// killing blow (CopyHealth::Seen::heldByUs); the copy dies when its runner says its NPC died (killed OnWord). A kill
		// no blow explains (its health not brought to nothing: a script's Kill or KillEssential, a scene's execution, the
		// console's kill) is owed until the NPC dies (CopyHealth::HeldKills): sent to its runner as a death, and put on here
		// if this game comes to run it. A kill move of ours with it (our player's, an NPC's we run) is let through: the paired
		// move kills its victim, and its runner is told (our player's killing blow as ever; our NPC's as a death that names
		// nobody). The engine deals that kill after the move, its flag down and the victim's health untouched: Pairs::KillBy
		// tells it from a script's. A friend's kill move played here kills no copy: its runner's word does, and until it comes
		// the copy is laid down where this kill would have dropped it (Knocks::StayDown). No kill move kills a
		// stand-in, which is no NPC any game runs.
		using KillFn = void (*)(RE::Actor*, RE::Actor*, float, bool, bool);
		constexpr std::size_t       KILL_INDEX = 0x10E;  // Actor::KillImpl
		KillFn                      originalKill = nullptr;
		std::atomic<std::uint64_t>  deathsHeld{ 0 };        // kills of copies held here
		std::atomic<std::uint64_t>  deathsHeldOurs{ 0 };    // of them, our player's blow
		std::atomic<std::uint64_t>  deathsLetMoves{ 0 };    // our player's kill moves on copies, let through
		std::atomic<std::uint64_t>  deathsHeldScript{ 0 };  // of them, kills no blow explains (a script's, the console's)
		std::atomic<std::uint64_t>  owedKillsPut{ 0 };      // of those, put on here when this game came to run the NPC
		std::atomic<std::uint64_t>  deathsHeldEssential{ 0 };  // kills no blow explains of copies essential here: refused, owing nothing
		std::atomic<std::uint64_t>  scriptKillsRefused{ 0 };   // a friend's such kill of an NPC we run, essential here, refused

		// The base record the engine reads whether the NPC is essential from (+673F30): the one its extra data names, else its own.
		RE::TESActorBase* EssentialBase(RE::Actor* a_actor)
		{
			const auto leveled = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>();
			return leveled && leveled->originalBase ? leveled->originalBase : a_actor->GetActorBase();
		}

		// Whether the scripts' Kill refuses it before any kill is asked for (+A0E5A0, SE +95D0E0): invulnerable, and no ghost.
		bool NativeRefusesKill(RE::Actor* a_actor)
		{
			return a_actor->AsMagicTarget()->IsInvulnerable() && !a_actor->IsGhost();
		}

		// Whether it is essential by what the engine's kill reads as it starts (+673F30, called by +6A9E50). Actor::IsEssential
		// is what it read last, a frame ago or longer for one far away: too old just after a script took the protection off.
		bool EssentialNow(RE::Actor* a_actor)
		{
			if (const auto base = EssentialBase(a_actor); base && base->IsEssential()) {
				return true;
			}
			const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!held) {
				return false;
			}
			RE::BSReadLockGuard l{ held->lock };
			return std::ranges::any_of(held->aliases, [](const auto* a_instance) { return a_instance && a_instance->alias && a_instance->alias->IsEssential(); });
		}

		// ... and protected, by the same (+673F30 reads both in one go): one just loaded has not been read at all yet.
		bool ProtectedNow(RE::Actor* a_actor)
		{
			if (const auto base = EssentialBase(a_actor); base && base->IsProtected()) {
				return true;
			}
			const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!held) {
				return false;
			}
			RE::BSReadLockGuard l{ held->lock };
			return std::ranges::any_of(held->aliases, [](const auto* a_instance) { return a_instance && a_instance->alias && a_instance->alias->IsProtected(); });
		}

		std::unordered_map<RE::FormID, NpcRules::Kill> lastKills;  // under heldLock: the load order's NPCs whose last kill here was a script's or our player's
		std::atomic<std::uint64_t>  standInMoves{ 0 };  // kill moves' kills of stand-ins, never dealt

		// The engine's count of the dead of a_base (GetDeadCount; TES+0x150, a list of base and count, which the save keeps,
		// +1A73E0): none, no one of it died.
		std::uint16_t* DeadCountOf(const RE::TESForm* a_base)
		{
			const auto tes = a_base ? RE::TES::GetSingleton() : nullptr;
			if (tes) {
				for (const auto entry : tes->GetRuntimeData2().deadCount) {
					if (entry && entry->first == a_base) {
						return &entry->second;
					}
				}
			}
			return nullptr;
		}

		// The kill of a body placed again (Copy::asBody), which died and counted before; or of a copy placed for an NPC of the load
		// order (NpcRules::WhoShows): our own dies of the same death when it
		// loads, and that is the one that counts, for the dead of its base (+1A4A30, KillImpl's last step but the scripts', of
		// the leveled creature's base or its own) and for the Story Manager's kill event (a_sendEvent), as without a copy.
		void KillPlaced(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage, bool a_ragdollInstant)
		{
			const auto                            leveled = a_this->extraList.GetByType<RE::ExtraLeveledCreature>();
			std::array<const RE::TESForm*, 3>     bases{ a_this->GetObjectReference(), leveled ? leveled->originalBase : nullptr, leveled ? leveled->templateBase : nullptr };
			std::array<std::uint16_t, 3>          before{};
			for (std::size_t i = 0; i < bases.size(); ++i) {
				if (std::find(bases.begin(), bases.begin() + static_cast<std::ptrdiff_t>(i), bases[i]) != bases.begin() + static_cast<std::ptrdiff_t>(i)) {
					bases[i] = nullptr;  // looked at once
				}
				const auto count = DeadCountOf(bases[i]);
				before[i] = count ? *count : std::uint16_t{ 0 };
			}
			originalKill(a_this, a_attacker, a_damage, false, a_ragdollInstant);
			for (std::size_t i = 0; i < bases.size(); ++i) {
				if (const auto count = DeadCountOf(bases[i])) {
					*count = NpcRules::DeadCountKept(before[i], *count);  // engine-direct: its own call (+1A4A30) has no id
				}
			}
		}

		// Whether a kill of an NPC that lives, about to go through, is one no blow explains: a blow, a burn or a fall brings its
		// health to nothing before the kill, a script's or the console's leaves it as it was. One in a kill move is the move's.
		bool NoBlowBefore(RE::Actor* a_this)
		{
			const auto  values = a_this->AsActorValueOwner();
			const float health = values ? values->GetActorValue(RE::ActorValue::kHealth) : 0.0f;
			return std::isfinite(health) && health > 0.0f && !a_this->IsInKillMove();
		}

		// A kill that goes through here of an NPC of the load order: whether no blow explains it, or it is our player's (both told
		// as a copy's are, below: a blow brings the health to nothing before the kill, a script's or the console's leaves it).
		// a_word: the session's word, or a pair's kill, which is said another way.
		void NoteKill(RE::Actor* a_this, RE::Actor* a_attacker, bool a_word)
		{
			const auto     player = RE::PlayerCharacter::GetSingleton();
			NpcRules::Kill kill;
			kill.noBlow = !a_word && NoBlowBefore(a_this);
			kill.ours = !killingOnWord && player && (a_attacker == player || (!a_attacker && Damage::InOurEffect())) && !Allies::IsFriends(a_this->GetFormID());
			std::scoped_lock l{ heldLock };
			if (kill.noBlow || kill.ours) {
				lastKills[a_this->GetFormID()] = kill;
			} else {
				lastKills.erase(a_this->GetFormID());
			}
		}

		void KillHook(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage, bool a_sendEvent, bool a_ragdollInstant)
		{
			const auto move = a_this && a_attacker && !killingOnWord ? Pairs::KillBy(a_this, a_attacker) : PairRules::Whose::kNone;
			if (move != PairRules::Whose::kNone && RemotePlayers::PlayerOf(a_this) != 0) {
				if (standInMoves.fetch_add(1) < 20) {
					logs::info("NPCs: a kill move's kill of the stand-in {:08X} is not dealt: its player's game says what became of them", a_this->GetFormID());
				}
				return;
			}
			if (a_this && !killingOnWord && othersCopyIds.Contains(a_this->GetFormID()) && !a_this->IsDead()) {
				const auto player = RE::PlayerCharacter::GetSingleton();
				const bool friends = Allies::IsFriends(a_this->GetFormID());
				const auto moveKill = PairRules::OnMoveKill(move, false, friends);
				const bool raised = Reanimated(a_this);  // a friend's spell, or their NPC's, has it up
				const bool ourMove = moveKill == PairRules::MoveKill::kDies || InKillMoveWith(player, a_this);
				// A leader of a story each world has to itself, whom our world's story lets die: at once, as alone. (Not by a blow of
				// a stand-in's or another game's copy, which may have missed there, unless the story had it essential here before.)
				const bool friendsBlow = a_attacker && a_attacker != player && (RemotePlayers::PlayerOf(a_attacker) != 0 || othersCopyIds.Contains(a_attacker->GetFormID()));
				const bool ourStory = !friends && !raised && storyCopyIds.Contains(a_this->GetFormID()) &&
				                      StoryLives::DiesInOurs(true, storyGuardedIds.Contains(a_this->GetFormID()), EssentialNow(a_this),
										  move != PairRules::Whose::kNone && moveKill != PairRules::MoveKill::kDies, friendsBlow);
				if (!ourStory && !CopyHealth::DiesHere(false, ourMove, friends, raised)) {
					// A blow brings its health to nothing before the kill; a script's (or the console's) kill leaves it as it
					// was. One in a kill move (a friend's stand-in's) is the move's, whose killing blow its runner gets.
					const bool noBlow = NoBlowBefore(a_this) && moveKill == PairRules::MoveKill::kNotOne;
					if (const auto values = a_this->AsActorValueOwner()) {
						const float health = values->GetActorValue(RE::ActorValue::kHealth);
						if (std::isfinite(health) && health < 1.0f) {
							values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(1.0f - health, 0.0f, "a copy's last health"));
						}
					}
					// Our player's: their blow, or a burn of theirs the engine names no attacker for (an effect not flagged hostile).
					// Never on a friend's companion (friendly fire is off): no blow there is owed.
					const bool ours = player && (a_attacker == player || (!a_attacker && Damage::InOurEffect())) && !friends;
					const bool ourNpcs = raised && moveKill == PairRules::MoveKill::kDies && a_attacker != player;
					// Essential here (read after a KillEssential has taken the flag off): the engine's refusal, owing
					// nothing; Skyrim alone would only knock it down.
					bool lifted = false;
					if (noBlow) {
						std::scoped_lock l{ heldLock };
						lifted = lifts.Take(a_this->GetFormID(), Clock::now());
					}
					const bool refusedHere = noBlow && !CopyHealth::OwesScriptKill(lifted ? EssentialNow(a_this) : a_this->IsEssential());
					bool       dropped = false;
					{
						std::scoped_lock l{ heldLock };
						if (refusedHere) {
							++deathsHeldEssential;
						} else if (noBlow) {
							dropped = !held.Script(a_this->GetFormID(), ours, lifted);
							++deathsHeldScript;
						} else if (ours) {
							held.Blow(a_this->GetFormID(), Clock::now());
							++deathsHeldOurs;
						} else if (ourNpcs) {
							(void)held.Script(a_this->GetFormID(), false, false);  // its runner hears of a death that names nobody
						}
					}
					if (PairRules::StaysDown(move)) {
						Knocks::StayDown(a_this->GetFormID());  // this kill is what would have dropped it
					} else if (raised && ourMove && !friends) {
						Knocks::StayDown(a_this->GetFormID(), a_attacker ? a_attacker : player);  // ... once they are out of the move
					}
					const auto n = deathsHeld.fetch_add(1);
					if (refusedHere) {
						logs::info("NPCs: copy {:08X} is essential here: a kill no blow explains (a script's or the console's) is refused, as alone, and owes nothing",
							a_this->GetFormID());
					} else if (dropped) {
						logs::warn("NPCs: copy {:08X}: a kill no blow explains is held but not owed: {} kills owed already", a_this->GetFormID(), CopyHealth::HeldKills::MOST);
					} else if (n < 20 || noBlow) {
						logs::info("NPCs: copy {:08X} would have died here ({}): held at one point until its runner says it died", a_this->GetFormID(),
							moveKill == PairRules::MoveKill::kHeld ? "a kill move's end: its runner's word kills it" :
							noBlow ? "a kill no blow explains, a script's or the console's: sent to its runner as a death" :
							ours   ? "our player's blow, sent as a killing blow" :
							a_attacker ? "another's blow, its runner's to deal" : "no attacker");
					}
					return;
				}
				const bool byStory = ourStory && !ourMove;
				if (byStory) {
					logs::info("NPCs: copy {:08X} dies here of our own world's story, which not everybody is on one side of: its runner is told, and may keep it alive there", a_this->GetFormID());
				} else {
					++deathsLetMoves;
					logs::info("NPCs: copy {:08X} dies here in the kill move of {:08X}, ours: its runner is told", a_this->GetFormID(), a_attacker ? a_attacker->GetFormID() : 0);
				}
				if ((moveKill == PairRules::MoveKill::kDies || byStory) && (a_attacker != player || (byStory && NoBlowBefore(a_this)))) {
					std::scoped_lock l{ heldLock };
					npcMoves[a_this->GetFormID()] = Clock::now();
				}
			}
			// A kill no blow explains that names nobody (a quest's, the console's), of an NPC no other game runs: its death is
			// nobody's, though a friend hit it a moment ago. (One with no health left, an essential one down, is not told from
			// a burn's death: its death still names who hit it last.)
			if (a_this && active && !killingOnWord && !a_attacker && !a_this->IsDead()) {
				if (CopyHealth::IsNobodysKill(NoBlowBefore(a_this), false, Damage::InOurEffect())) {
					std::scoped_lock l{ heldLock };
					nobodys.Add(a_this->GetFormID(), Clock::now());
				}
			}
			if (a_this && placedCopyIds.Contains(a_this->GetFormID()) && !a_this->IsDead()) {
				KillPlaced(a_this, a_attacker, a_damage, a_ragdollInstant);
				return;
			}
			if (a_this && !FormIds::IsRuntime(a_this->GetFormID()) && !a_this->IsDead() && !Reanimated(a_this)) {
				NoteKill(a_this, a_attacker, killingOnWord || move != PairRules::Whose::kNone);
			}
			originalKill(a_this, a_attacker, a_damage, a_sendEvent, a_ragdollInstant);
		}

		// The natives a script ends an NPC's protection and kills it with, seen as they are called with the stack that calls
		// them (NativeFunctionBase::MarshallAndDispatch, slot 0x16; the ordinary call gives it the stack's id, +14A9C10,
		// SE +12507F0): ActorBase.SetEssential (+A3E0B0, SE +98C1A0), ReferenceAlias.Clear (+A1B5D0, SE +969F60), Actor.Kill and
		// KillSilent (+A0E5A0, SE +95D0E0). One vtable serves every native of its shape: the name tells. What happened is read,
		// not what was asked: a flag that was on and is off, an alias that held it and does not.
		using DispatchFn = bool (*)(const RE::BSScript::NF_util::NativeFunctionBase*, RE::BSScript::Variable&, RE::BSScript::Internal::VirtualMachine&, RE::VMStackID,
			RE::BSScript::Variable&, const RE::BSScript::StackFrame&);
		constexpr std::size_t DISPATCH_INDEX = 0x16;
		DispatchFn            originalBase = nullptr;
		DispatchFn            originalAlias = nullptr;
		DispatchFn            originalKillNative = nullptr;

		bool BaseHook(const RE::BSScript::NF_util::NativeFunctionBase* a_this, RE::BSScript::Variable& a_self, RE::BSScript::Internal::VirtualMachine& a_vm, RE::VMStackID a_stack,
			RE::BSScript::Variable& a_result, const RE::BSScript::StackFrame& a_frame)
		{
			const bool invulnerable = active && a_this->GetName() == "SetInvulnerable";
			const auto base = active && (invulnerable || a_this->GetName() == "SetEssential") ? a_self.Unpack<RE::TESNPC*>() : nullptr;
			const bool was = base && base->IsEssential();
			const bool did = originalBase(a_this, a_self, a_vm, a_stack, a_result, a_frame);
			if (base) {
				Guards::Called(invulnerable ? Protocol::Guard::kInvulnerable : Protocol::Guard::kEssential, base->GetFormID(),
					base->actorData.actorBaseFlags.all(invulnerable ? RE::ACTOR_BASE_DATA::Flag::kInvulnerable : RE::ACTOR_BASE_DATA::Flag::kEssential));
			}
			if (was && !base->IsEssential()) {
				std::scoped_lock l{ heldLock };
				lifts.Lifted(a_stack, base->GetFormID());
			}
			return did;
		}

		bool AliasHook(const RE::BSScript::NF_util::NativeFunctionBase* a_this, RE::BSScript::Variable& a_self, RE::BSScript::Internal::VirtualMachine& a_vm, RE::VMStackID a_stack,
			RE::BSScript::Variable& a_result, const RE::BSScript::StackFrame& a_frame)
		{
			const auto alias = active && a_this->GetName() == "Clear" ? a_self.Unpack<RE::BGSRefAlias*>() : nullptr;
			const auto held = alias && alias->IsEssential() ? alias->GetReference() : nullptr;
			const auto id = held ? held->GetFormID() : 0;
			const bool did = originalAlias(a_this, a_self, a_vm, a_stack, a_result, a_frame);
			if (id != 0 && !alias->GetReference()) {
				std::scoped_lock l{ heldLock };
				lifts.Lifted(a_stack, id);
			}
			return did;
		}

		bool KillNativeHook(const RE::BSScript::NF_util::NativeFunctionBase* a_this, RE::BSScript::Variable& a_self, RE::BSScript::Internal::VirtualMachine& a_vm,
			RE::VMStackID a_stack, RE::BSScript::Variable& a_result, const RE::BSScript::StackFrame& a_frame)
		{
			if (active && (a_this->GetName() == "Kill" || a_this->GetName() == "KillSilent")) {
				if (const auto actor = a_self.Unpack<RE::Actor*>(); actor && !NativeRefusesKill(actor)) {
					std::array<std::uint32_t, 4> ids{ actor->GetFormID() };
					std::size_t                  count = 1;
					const auto                   add = [&](const RE::TESActorBase* a_base) {
						if (a_base) {
							ids[count++] = a_base->GetFormID();
						}
					};
					add(actor->GetActorBase());
					if (const auto leveled = actor->extraList.GetByType<RE::ExtraLeveledCreature>()) {
						add(leveled->templateBase);
						add(leveled->originalBase);
					}
					std::scoped_lock l{ heldLock };
					// Before the call: the engine may kill at once.
					if (lifts.Kill(a_stack, actor->GetFormID(), std::span{ ids }.first(count), Clock::now())) {
						auto caller = a_frame.previousFrame;
						if (caller && caller->owningFunction && caller->owningFunction->GetName() == "KillEssential") {
							caller = caller->previousFrame;
						}
						logs::info("NPCs: script {} took {:08X}'s protection off and kills it", caller && caller->owningObjectType ? caller->owningObjectType->GetName() : "?",
							actor->GetFormID());
					}
				}
			}
			return originalKillNative(a_this, a_self, a_vm, a_stack, a_result, a_frame);
		}

		void NobodyKills(RE::FormID a_id, Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			nobodys.Add(a_id, a_now);
		}

		bool TakeNobodys(RE::FormID a_id, Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			return nobodys.Take(a_id, a_now);
		}

		// What is owed of the kills held of a living copy, at a look with (a_canSend) or without its runner's word.
		CopyHealth::HeldKills::Due LookHeld(RE::FormID a_id, bool a_canSend, Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			return held.Look(a_id, a_canSend, a_now);
		}

		// Whether a kill move of an NPC we run just killed the copy a_id here; taken.
		bool TakeNpcMove(RE::FormID a_id)
		{
			std::scoped_lock l{ heldLock };
			return npcMoves.erase(a_id) != 0;
		}

		void HeldDead(RE::FormID a_id)
		{
			std::scoped_lock l{ heldLock };
			held.Dead(a_id);
		}

		// The actor that shows a copy here (0: none), and the form id a load-order NPC has whether shown or not.
		std::array<RE::FormID, 2> CopyIdsOf(const Key& a_key)
		{
			std::array<RE::FormID, 2> ids{ a_key.IsSpawn() ? 0 : a_key.id, 0 };
			std::scoped_lock          l{ copyLock };
			if (const auto it = copies.find(a_key); it != copies.end() && it->second.actorId != ids[0]) {
				ids[1] = it->second.actorId;
			}
			return ids;
		}

		void HeldDeadKey(const Key& a_key)
		{
			const auto       ids = CopyIdsOf(a_key);
			std::scoped_lock l{ heldLock };
			for (const auto id : ids) {
				if (id != 0) {
					held.Dead(id);
				}
			}
			held.Ended({ a_key.id, a_key.spawner });
		}

		// This game runs the NPC now: a kill held here no blow explained, still owed (true: our player its killer).
		std::optional<bool> OwedKill(RE::FormID a_id, bool a_dead, Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			const auto       owed = held.Run(a_id, a_dead, a_now);
			if (owed) {
				++owedKillsPut;
			}
			return owed;
		}

		struct DeathHold
		{
			std::uint32_t waiting = 0;  // the kills that wait, one for the hold itself
			std::uint8_t  whose = 0;    // CopyHealth::SCRIPTS_HOLD, or the engine's
		};
		DeathHold DeathHoldOn(RE::Actor* a_actor)
		{
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			const auto high = process ? process->middleHigh : nullptr;
			return high ? DeathHold{ high->unk2F8, *reinterpret_cast<const std::uint8_t*>(&high->inDeferredKill) } : DeathHold{};
		}

		// A quest's script may hold an actor's death back (its StartDeferredKill) until it says so, a boss's in every game as his hall
		// loads: the engine's kill only counts then and leaves it alive (+6A9E50, ID 37896; SE +603B30, ID 36872). For one that died
		// in its runner's game the script here never says so: ended by the engine's own function, as the script's end is, before
		// the kill, so that one names its killer. A hold that is not a script's is left as it is (CopyHealth::HeldByScript).
		void EndDeferredKill(RE::Actor* a_actor)
		{
			using EndFn = void (*)(RE::Actor*, std::uint8_t);
			static REL::Relocation<EndFn> end{ REL::RelocationID(37664, 38618) };  // +6CC950; SE +6282A0
			if (const auto hold = DeathHoldOn(a_actor); CopyHealth::HeldByScript(hold.waiting, hold.whose)) {
				logs::info("NPCs: {:08X}'s death was held back by a script here: it dies as its runner says", a_actor->GetFormID());
				a_actor->GetActorRuntimeData().currentProcess->middleHigh->unk2F8 = 1;  // engine-direct: the hold alone. With a kill waiting its end kills at once, in our own player's name (+728620); the kill after this names who did it
				end(a_actor, CopyHealth::SCRIPTS_HOLD);
			}
		}

		// Kills an NPC essential here as the game's own KillEssential does, whose script takes the flag off a unique NPC's base
		// record and calls the ordinary kill (CopyHealth::OnLiftedKill). Empty: it took; else why not, and its flag
		// and health are as they were (one only our player may kill the engine itself has put down). The flag is written as it is because the engine's setter (+1DD2C0) records the change for the save at once, and
		// this one is recorded only once the kill took.
		std::string KillEssential(RE::Actor* a_actor, RE::Actor* a_killer, float a_damage)
		{
			if (NativeRefusesKill(a_actor)) {
				return "it is invulnerable";
			}
			const auto  base = EssentialBase(a_actor);
			const bool  ofBase = base && base->IsEssential();
			std::string holds;
			if (const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard l{ held->lock };
				for (const auto* instance : held->aliases) {
					if (instance && instance->alias && instance->alias->IsEssential()) {
						holds += std::format("{}alias {} of quest {:08X}", holds.empty() ? "" : ", ", instance->alias->aliasID, instance->quest ? instance->quest->GetFormID() : 0);
					}
				}
			}
			switch (CopyHealth::OnLiftedKill(ofBase, base && base->IsUnique(), !holds.empty())) {
			case CopyHealth::LiftedKill::kQuestHolds:
				return "a running quest here needs it alive: " + holds;
			case CopyHealth::LiftedKill::kSharedRecord:
				return "its base record protects other NPCs too";
			case CopyHealth::LiftedKill::kKill:
				break;
			}
			if (ofBase) {
				base->actorData.actorBaseFlags.reset(RE::ACTOR_BASE_DATA::Flag::kEssential);
			}
			const bool down = a_actor->AsActorState()->GetLifeState() == RE::ACTOR_LIFE_STATE::kEssentialDown;
			if (down) {
				a_actor->SetLifeState(RE::ACTOR_LIFE_STATE::kAlive);  // stood up first, as the scripts' Kill does (+A0E5A0)
			}
			{
				const OnWord word;
				ActionLog::Did("kill", a_actor);
				a_actor->KillImpl(a_killer, a_damage, true, false);
			}
			if (!a_actor->IsDead()) {
				if (ofBase) {
					base->actorData.actorBaseFlags.set(RE::ACTOR_BASE_DATA::Flag::kEssential);
				}
				if (down) {
					a_actor->SetLifeState(RE::ACTOR_LIFE_STATE::kEssentialDown);
				}
				return "the engine did not let it die (a child, one only our player may kill, or a kill it defers)";
			}
			if (ofBase) {
				base->AddChange(RE::TESNPC::ChangeFlags::kBaseData);
			}
			logs::info("NPCs: {:08X}, essential here, killed as a friend's quest's script did it", a_actor->GetFormID());
			return {};
		}

		// Kills a_actor, dead by the session's word or by a friend's own player's blow, by a_by (none: nobody). One only a player may
		// kill dies too (CopyHealth::OnSaidKill). a_blow: a friend's fresh blow, not the session's word. Inside OnWord.
		void KillAsSaid(RE::Actor* a_actor, RE::Actor* a_by, float a_damage, bool a_blow)
		{
			const auto how = CopyHealth::OnSaidKill(EssentialNow(a_actor), ProtectedNow(a_actor), a_by && a_by->IsPlayerRef());
			// The kill works the actor's own flags out anew as it starts, from the base record and the aliases (+673F30, called by
			// +6A9E50): off on the record for this kill, and on again after it.
			const auto base = how == CopyHealth::SaidKill::kUnprotected ? EssentialBase(a_actor) : nullptr;
			const bool ofBase = base && base->IsProtected();
			if (ofBase) {
				base->actorData.actorBaseFlags.reset(RE::ACTOR_BASE_DATA::Flag::kProtected);
			}
			a_actor->KillImpl(a_by, a_damage, true, false);
			if (ofBase) {
				base->actorData.actorBaseFlags.set(RE::ACTOR_BASE_DATA::Flag::kProtected);
			}
			if (how == CopyHealth::SaidKill::kUnprotected) {
				// Protected by a quest's alias as well: the kill that asks nobody, now and not at the next try.
				const auto hold = DeathHoldOn(a_actor);
				const bool again = CopyHealth::KillsPastAlias(a_actor->IsDead(), a_blow, hold.waiting, hold.whose, a_actor->IsChild());
				if (again) {
					a_actor->KillImmediate();
				}
				if (!a_actor->IsDead()) {
					logs::info("NPCs: {:08X}, which only a player may kill, lives on: {}", a_actor->GetFormID(),
						again ? "no kill took" : a_actor->IsChild() ? "it is a child" : hold.whose == CopyHealth::SCRIPTS_HOLD ? "a script holds its death back" : "the engine holds its death back, in flight or in a pair");
					return;
				}
				logs::info("NPCs: {:08X}, which only a player may kill, killed as the session has it{}: dead={}", a_actor->GetFormID(), again ? " (an alias protects it)" : "", a_actor->IsDead());
			}
		}

		// What the last kill here of an NPC of the load order was (NoteKill).
		NpcRules::Kill LastKill(RE::FormID a_id)
		{
			std::scoped_lock l{ heldLock };
			const auto       it = lastKills.find(a_id);
			return it != lastKills.end() ? it->second : NpcRules::Kill{};
		}

		// The actor id is no copy's any more (or a spawn's of ours that is no more). a_key: the NPC it showed, whose next copy owes the kill still held.
		void HeldIdGone(RE::FormID a_id, const Key* a_key)
		{
			std::scoped_lock l{ heldLock };
			if (a_key) {
				held.Away(a_id, { a_key->id, a_key->spawner });
			}
			CopyHealth::IdGone(a_id, held, lifts, nobodys, npcMoves);
		}

		void HeldAway(RE::FormID a_id, const Key& a_key)
		{
			std::scoped_lock l{ heldLock };
			held.Away(a_id, { a_key.id, a_key.spawner });
		}

		// The actor shows a_key now.
		void HeldBack(RE::FormID a_id, const Key& a_key)
		{
			std::scoped_lock l{ heldLock };
			CopyHealth::IdGone(a_id, held, lifts, nobodys, npcMoves);  // (whatever had this id before)
			held.Back(a_id, { a_key.id, a_key.spawner });
		}

		void HeldSent(RE::FormID a_id, std::uint32_t a_seq, bool a_essential)
		{
			std::scoped_lock l{ heldLock };
			held.Sent(a_id, a_seq, a_essential);
		}

		// A runner's answer to our hit on a copy (none: ours now).
		void TakeAnswer(CopyHealth::Copy* a_copy, const Protocol::NpcHitAnswer& a_answer, bool a_runs)
		{
			std::scoped_lock l{ heldLock };
			CopyHealth::TakeAnswer(held, a_copy, a_answer, a_runs, healthCounts);
		}

		// After every look over the copies.
		void ForgetOldKills(Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			held.Forget(a_now);
			nobodys.Forget(a_now);
			lifts.Forget(a_now);
			std::erase_if(npcMoves, [&](const auto& a_move) { return a_now - a_move.second > PairRules::KILL_AFTER; });
		}

		// Clear's.
		void ClearKills()
		{
			std::scoped_lock l{ heldLock };
			held.Clear();
			nobodys.Clear();
			lifts.Clear();
			npcMoves.clear();
			lastKills.clear();
		}

		// ForgetWorld's.
		void KillsWorldGone()
		{
			std::scoped_lock r{ raiseLock, heldLock };
			CopyHealth::WorldGone(raises, held);
			nobodys.Clear();
			lifts.Clear();
			npcMoves.clear();
			lastKills.clear();
		}

		// Install's.
		void InstallKills()
		{
			// The three natives' calls (SE slot 0x16 too: +98CB20, +96AE60, +95DEC0). Without one of them no kill is known to end a
			// protection, and an essential NPC stays alive in its runner's game, as before.
			const auto native = [](const auto& a_vtable, DispatchFn a_hook, DispatchFn& a_original, std::string_view a_what) {
				VtableHook::Slot<DispatchFn>(REL::Relocation<std::uintptr_t>{ a_vtable[0] }.address(), DISPATCH_INDEX, a_hook, a_original, "NPCs", a_what);
			};
			native(RE::VTABLE_BSScript__NativeFunction1_TESNPC_void_bool_, &BaseHook, originalBase, "scripts' SetEssential and SetInvulnerable");
			native(RE::VTABLE_BSScript__NativeFunction0_BGSRefAlias_void_, &AliasHook, originalAlias, "scripts' alias Clear");
			native(RE::VTABLE_BSScript__NativeFunction1_Actor_void_Actor___, &KillNativeHook, originalKillNative, "scripts' Kill");
			if (!VtableHook::Slot<KillFn>(REL::Relocation<std::uintptr_t>{ RE::VTABLE_Character[0] }.address(), KILL_INDEX, &KillHook, originalKill, "NPCs", "Character's kill")) {
				logs::warn("NPCs: without the kill hook, a copy something here kills dies here before its runner's NPC (and is raised after)");
			}
		}
	}
}
