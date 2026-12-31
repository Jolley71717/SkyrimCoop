#include "game/RemotePlayers.h"

#include "Numbers.h"
#include "game/Allies.h"
#include "game/Changes.h"
#include "game/Damage.h"
#include "game/Duels.h"
#include "game/EffectRules.h"
#include "game/Effects.h"
#include "game/NpcSync.h"
#include "game/PeaceRules.h"
#include "game/PlayerHits.h"
#include "game/RemotePlayersParts.h"
#include "game/SpellRules.h"
#include "game/StandInPeace.h"
#include "game/StandInRules.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <format>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

// What a stand-in deals and takes here: the effects put on it and by it, the health a blow of it takes, and the deeds of our own
// player's on it. The hooks run on any thread.
namespace RemotePlayers
{
	inline namespace Parts
	{
		// ---- a stand-in deals nothing here (StandInRules::MagicKept; docs/DESIGN.md, "Players") ----
		// Its friend's game deals every blow, shot and spell of theirs; one dealt here too would land twice. Its weapons do
		// no damage (kAttackDamageMult 0, Neutralise), and the effects of its spells, enchantments, poisons and shouts are
		// refused as they are put on an actor: MagicTarget::AddTarget (slot 1 of an actor's magic target vtable), hooked
		// for Character (read from a stand-in, a Character, when the first is placed) and for our player (read from the
		// player). Any health its blows still take (an arrow, say) is given back and counted (HandleHealthDamage).
		using AddTargetFn = bool (*)(RE::MagicTarget*, RE::MagicTarget::AddTargetData&);
		constexpr std::size_t ADD_TARGET_INDEX = 1;
		std::atomic<std::uint64_t> alliesSpared{ 0 };     // effects of a friend on a friend's companion, or of theirs on ours, refused
		std::atomic<std::uint64_t> allyBlowsSpared{ 0 };  // ... and blows, given back
		std::atomic<std::uint64_t> friendsHelped{ 0 };    // friends' spells that helped our player
		std::atomic<std::uint64_t> friendsHurt{ 0 };      // friends' spells and blows that hurt our player, friendly fire on
		AddTargetFn           originalCharacterAddTarget = nullptr;
		AddTargetFn           originalPlayerAddTarget = nullptr;
		bool                  characterMagicTried = false;
		std::atomic<bool>     characterMagicHooked{ false };
		std::atomic<bool>     playerMagicHooked{ false };

		// Whether an effect takes hold on a_target by its own conditions, which the engine asks after this (+5D1DA0, by +5D1C10). A
		// cloak's is tried on everybody near its bearer each second (+5C41B0), and its harm asks whether that one is an enemy
		// (IsHostileToActor): a friend's flame atronach strikes nobody by walking past. Asked on the engine's own thread for it.
		bool EffectHolds(const RE::Effect& a_effect, RE::Actor* a_target, RE::Actor* a_caster)
		{
			const auto holds = [&](const RE::TESCondition& a_conditions) { return !a_conditions.head || a_conditions.IsTrue(a_target, a_caster); };
			return (!a_effect.baseEffect || holds(a_effect.baseEffect->conditions)) && holds(a_effect.conditions);
		}

		// Whether an effect may take hold on a_this (PeaceRules::JudgeMagic): a stand-in's on anyone else is refused (its
		// friend's game deals it), and so is anyone's on a stand-in (a spell, a shout, a trap's, a hazard's, our player's
		// heal: its friend is not here; what is meant for them goes to their game, PlayerHits); a stand-in's own on itself, of
		// a kind MagicKept keeps, holds. Counted on its stand-in. On whatever thread the game adds effects; the lock is
		// taken only when one of the two is a stand-in or on its way out (watchedIds, read with no lock).
		bool LetMagic(RE::MagicTarget* a_this, const RE::MagicTarget::AddTargetData& a_data)
		{
			if (!a_this || Effects::Applying() || PlayerHits::Applying()) {
				return true;  // (Applying: a friend's effect on an NPC we run, or their Slow Time, put on by Effects with their stand-in as caster; or
				              // an NPC's hit on our player that its runner's game sent, put on by PlayerHits)
			}
			if (!Watching()) {
				return true;
			}
			// The caster when it is an actor (a trap or a hazard casts too: never a stand-in).
			const auto casterRef = a_data.caster;
			const auto caster = casterRef && casterRef->IsActor() ? static_cast<RE::Actor*>(casterRef) : nullptr;
			const auto targetRef = a_this->MagicTargetIsActor() ? a_this->GetTargetStatsObject() : nullptr;
			const auto target = targetRef && targetRef->IsActor() ? static_cast<RE::Actor*>(targetRef) : nullptr;
			const bool onItself = caster && caster->AsMagicTarget() == a_this;
			const bool casterWatched = caster && watchedIds.Contains(caster->GetFormID());
			const bool targetWatched = !onItself && target && watchedIds.Contains(target->GetFormID());
			const auto base = a_data.effect ? a_data.effect->baseEffect : nullptr;
			const auto archetype = base ? static_cast<std::int32_t>(std::to_underlying(base->GetArchetype())) : StandInRules::kArchNone;
			// A copy of an NPC another game runs makes or moves nothing here (SpellRules::JudgeCopyMagic): its runner's
			// game makes the real summon, the real raised corpse. Asked only of the archetypes that would (NpcSync's
			// lookup of its copies takes no lock: an id set).
			if (caster && !casterWatched && SpellRules::Judged(archetype) && NpcSync::RefusesCopyMagic(caster, archetype)) {
				return false;
			}
			if (target && Changes::Unseen(target->GetFormID())) {
				return false;  // it is something else in its runner's game: nobody is there
			}
			const bool harmful = base && base->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kHostile, RE::EffectSetting::EffectSettingData::Flag::kDetrimental);
			// Friendly fire is off: our player's or their companions' spell, its blast, its burn and the hazard it leaves do
			// nothing to a friend's companion, nor a friend's companion's to ours.
			if (harmful && Allies::Between(caster, target)) {
				alliesSpared.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			if (harmful && caster && target && Allies::IsFriends(caster->GetFormID()) && EffectHolds(*a_data.effect, target, caster)) {
				StandInPeace::Struck(caster, target);
			}
			// Our player's on a copy of an NPC another game runs: what that game deals (all but an absorb and what makes or moves
			// something here) is held back, or taken here too, and sent to it (Effects.h). Our player's on themselves: a Slow
			// Time is said.
			if (onItself) {
				Effects::NoteSelf(caster, a_data, archetype);
			} else if (caster && target && Effects::Forwards(caster, target, a_data, archetype)) {
				return false;
			}
			// One pipe for a target-actor effect on a player (PlayerHitRules): a copy's or a stand-in's on our player is its own
			// game's to send, and an NPC of ours's, or our player's own that helps (Healing Hands), on a friend's stand-in is sent
			// to that friend's game (it is refused here below, as every effect on a stand-in is).
			if (caster && target && !onItself) {
				if (target->IsPlayerRef() && PlayerHits::RefusesFromCopy(caster, a_data)) {
					return false;
				}
				if (targetWatched && !casterWatched) {
					PlayerHits::NoteOnStandIn(caster, target, a_data);
				}
			}
			if (!casterWatched && !targetWatched) {
				return true;
			}
			std::scoped_lock l{ lock };
			const auto       leaving = [](RE::Actor* a_actor) {
				const auto gone = a_actor ? retiring.find(a_actor) : retiring.end();
				return gone != retiring.end() && gone->second == a_actor->GetFormID();
			};
			if (leaving(caster) || (!onItself && leaving(target))) {
				return false;  // on its way out: nothing of it takes hold anywhere, and nothing takes hold on it
			}
			const auto casterRemote = caster ? RemoteOf(caster) : nullptr;
			const auto targetRemote = !onItself && target ? RemoteOf(target) : nullptr;
			const bool helpsUs = casterRemote && target && target->IsPlayerRef() &&
			                     EffectRules::HelpsPlayer(archetype, harmful, a_data.magicItem && a_data.magicItem->GetCastingType() == RE::MagicSystem::CastingType::kConstantEffect);
			switch (PeaceRules::JudgeMagic(casterRemote != nullptr, targetRemote != nullptr, onItself, StandInRules::MagicKept(onItself, archetype), helpsUs,
				casterRemote && harmful && target && target->IsPlayerRef() && Duels::EffectHarms(casterRemote->standInId, archetype))) {
			case PeaceRules::Magic::kHarms:
				if (friendsHurt.fetch_add(1, std::memory_order_relaxed) == 0) {
					logs::info("Players: stand-in {:08X}'s spell harms our player, the first (friendly fire is on, or a duel)", casterRemote->standInId);
				}
				return true;
			case PeaceRules::Magic::kHelps:
				if (friendsHelped.fetch_add(1, std::memory_order_relaxed) == 0) {
					logs::info("Players: stand-in {:08X}'s spell helps our player, the first (a friend's heal)", casterRemote->standInId);
				}
				return true;
			case PeaceRules::Magic::kKept:
				++casterRemote->magicKept;
				return true;
			case PeaceRules::Magic::kRefused:
				++casterRemote->magicRefused;
				return false;
			case PeaceRules::Magic::kRefusedOn:
				if (++targetRemote->magicOnRefused == 1) {
					logs::info("Players: stand-in {:08X}: an effect put on it here was refused, the first (its friend is not here; counted in `peace`)", targetRemote->standInId);
				}
				if (casterRemote) {
					++casterRemote->magicRefused;  // one stand-in's on another: its friend's game deals it, too
				}
				return false;
			case PeaceRules::Magic::kLet:
				break;
			}
			return true;
		}

		bool CharacterAddTarget(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData& a_data)
		{
			if (!LetMagic(a_this, a_data) || !originalCharacterAddTarget(a_this, a_data)) {
				return false;
			}
			Changes::Touched(a_this, a_data);
			Effects::NoteLook(a_this, a_data);
			return true;
		}

		bool PlayerAddTarget(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData& a_data)
		{
			if (!LetMagic(a_this, a_data) || !originalPlayerAddTarget(a_this, a_data)) {
				return false;
			}
			Effects::NoteLook(a_this, a_data);
			return true;
		}

		// Character's magic target vtable, read from a placed stand-in (a Character: Place checks), so no index into the
		// class's list of vtables is assumed. Main thread, once a run.
		void HookCharacterMagic(RE::Actor* a_standIn)
		{
			if (characterMagicTried) {
				return;
			}
			characterMagicTried = true;
			const auto target = a_standIn->AsMagicTarget();
			if (!target) {
				logs::warn("Players: a stand-in has no magic target: its spells' effects are not held back");
				return;
			}
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(target);
			REL::Relocation<std::uintptr_t> listed{ RE::VTABLE_Character[4] };
			if (vtable != listed.address()) {
				logs::info("Players: Character's magic target vtable is not its fifth listed one (game+{:X} vs game+{:X}); the object's is hooked",
					vtable - REL::Module::get().base(), listed.address() - REL::Module::get().base());
			}
			characterMagicHooked = HookSlot<AddTargetFn>(vtable, ADD_TARGET_INDEX, &CharacterAddTarget, originalCharacterAddTarget, "Character magic target's add");
			if (!characterMagicHooked) {
				logs::warn("Players: stand-ins' spells, enchantments and shouts take hold on NPCs here as well as in their friend's game");
			}
		}

		void HookPlayerMagic()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto target = player ? player->AsMagicTarget() : nullptr;
			if (!target) {
				logs::warn("Players: no player magic target yet: stand-ins' spells may take hold on our player");
				return;
			}
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(target);
			playerMagicHooked = HookSlot<AddTargetFn>(vtable, ADD_TARGET_INDEX, &PlayerAddTarget, originalPlayerAddTarget, "player's magic target's add");
			if (!playerMagicHooked) {
				logs::warn("Players: stand-ins' spells, enchantments and shouts take hold on our player");
			}
		}

		HealthDamageFn        originalCharacterHealthDamage = nullptr;
		HealthDamageFn        originalPlayerHealthDamage = nullptr;

		// Health a stand-in's blow took here: counted, and given back (its friend's game deals that blow), before the
		// engine's own handling of it (+6CC3D0), which kills one whose health is gone. An effect's is let be: the only ones
		// of a stand-in that take hold are its friend's, put on an NPC we run by their game's word (Effects), and its own.
		void BeforeHealthDamage(RE::Actor* a_target, RE::Actor* a_attacker, float a_damage)
		{
			if (!a_attacker || a_attacker == a_target || a_damage == 0.0f || Damage::InEffect()) {
				return;
			}
			// A friend's companion's blow on our player or on ours (its effects are refused as they land, LetMagic). Our
			// own side's blow on a friend's companion falls on a copy: set back with the rest of it (DamageRules::Judge).
			if (Allies::IsFriends(a_attacker->GetFormID()) && Allies::Between(a_attacker, a_target)) {
				allyBlowsSpared.fetch_add(1, std::memory_order_relaxed);
				if (const auto values = a_target->AsActorValueOwner(); values && !a_target->IsDead()) {
					values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(std::abs(a_damage), 0.0f, "a friend's blow taken back"));
				}
				return;
			}
			if (!Watching()) {
				return;
			}
			if (a_target->IsPlayerRef() && Duels::Harms(a_attacker->GetFormID()) && watchedIds.Contains(a_attacker->GetFormID())) {
				friendsHurt.fetch_add(1, std::memory_order_relaxed);
				return;  // it counts here: no other game deals it
			}
			const float amount = std::abs(a_damage);
			{
				std::scoped_lock l{ lock };
				const auto       remote = RemoteOf(a_attacker);
				if (!remote) {
					return;
				}
				++remote->damaged;
				remote->dealt += amount;
				if (remote->damaged == 1) {
					logs::warn("Players: stand-in {:08X} took {:.1f} health from {:08X} here; given back (its friend's game deals its blows)", remote->standInId, amount,
						a_target->GetFormID());
				}
			}
			const auto values = a_target->AsActorValueOwner();
			if (values && !a_target->IsDead()) {
				values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(amount, 0.0f, "a stand-in's blow taken back"));
				std::scoped_lock l{ lock };
				if (const auto remote = RemoteOf(a_attacker)) {
					remote->undone += amount;
				}
			}
		}

		// Our player's hits that landed on an actor that is no stand-in while stand-ins are here (TESHitEvent; under lock):
		// the rig tells a bystander its spell passed through a stand-in into from a crime of the stand-in's (`peace`).
		std::uint64_t ourHitsElsewhere = 0;
		RE::FormID    lastHitElsewhere = 0;

		// All the health a stand-in has lost here, given back (its damage modifier to 0): how much. Its friend's game is the
		// one that is hurt; here it never weakens, kneels or falls. Any thread (the engine's hit and damage jobs).
		float GiveBackHealth(RE::Actor* a_standIn)
		{
			const auto values = a_standIn->AsActorValueOwner();
			if (!values || a_standIn->IsDead()) {
				return 0.0f;
			}
			const float lost = -a_standIn->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth);
			if (lost <= 0.0f) {
				return 0.0f;
			}
			values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(lost, 0.0f, "a stand-in's health"));
			return lost;
		}

		// A wound on a stand-in (any attacker, none included: a trap, a hazard, a fall), its health given back: counted on it.
		void CountWound(RE::Actor* a_standIn, RE::Actor* a_attacker, float a_damage, float a_back)
		{
			std::scoped_lock l{ lock };
			const auto       remote = RemoteOf(a_standIn);
			if (!remote) {
				return;  // on its way out: given back all the same
			}
			remote->healthBack += a_back;
			if (++remote->woundsOn == 1) {
				logs::warn("Players: stand-in {:08X} lost {:.1f} health here to {:08X}; given back (weapons should pass through it; counted in `peace`)", remote->standInId,
					std::abs(a_damage), a_attacker ? a_attacker->GetFormID() : 0u);
			}
		}

		void CharacterHealthDamage(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
		{
			// A stand-in hurt here by anyone or anything (the ghost flag should let no weapon reach it; this holds when it
			// does not): its health given back before the engine's own handling, which then sees it whole (no kneeling, no
			// fall, no kill move), and again after, for anything that handling took. Its friend's game is the one hurt.
			const bool standIn = a_this && a_damage != 0.0f && watched.load(std::memory_order_relaxed) != 0 && watchedIds.Contains(a_this->GetFormID());
			float      back = standIn ? GiveBackHealth(a_this) : 0.0f;
			if (!standIn) {
				BeforeHealthDamage(a_this, a_attacker, a_damage);
			}
			originalCharacterHealthDamage(a_this, a_attacker, a_damage);
			if (standIn) {
				back += GiveBackHealth(a_this);
				CountWound(a_this, a_attacker, a_damage, back);
			}
		}

		void PlayerHealthDamage(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
		{
			BeforeHealthDamage(a_this, a_attacker, a_damage);
			originalPlayerHealthDamage(a_this, a_attacker, a_damage);
		}

		DeedSink deedSink;
	}

	void HookMagic(RE::Actor* a_character)
	{
		if (a_character && !a_character->IsPlayerRef()) {
			HookCharacterMagic(a_character);
		}
	}

	std::string Peace()
	{
		// What each stand-in's game objects say, read before the lock (the engine's own reads).
		struct Read
		{
			int        ghost = -1;         // the engine's Actor::IsGhost
			int        processGhost = -1;  // the flag StandInPeace keeps on, in its process's cached values (-1: no process)
			int        inCombat = -1;
			RE::FormID target = 0;  // its own combat target (none expected: it picks none)
			RE::FormID crime = 0;   // its crime faction (its preset's)
			float      health = -1.0f;  // its health now and at most (kept full: KeepFull, the health damage hook)
			float      healthMax = -1.0f;
			int        dead = -1;
			int        bleedout = -1;  // kneeling (an essential actor brought down)
		};
		std::unordered_map<std::uint32_t, Read> reads;
		for (const auto& [id, remote] : players) {
			if (const auto actor = remote.standIn.get(); actor && actor->GetFormID() == remote.standInId) {
				const auto process = actor->GetActorRuntimeData().currentProcess;
				const auto cached = process ? process->cachedValues : nullptr;
				const auto target = actor->GetActorRuntimeData().currentCombatTarget.get();
				const auto crime = actor->GetCrimeFaction();
				const auto values = actor->AsActorValueOwner();
				const auto state = actor->AsActorState();
				reads[id] = { actor->IsGhost() ? 1 : 0, cached ? (cached->flags.all(RE::CachedValues::Flags::kActorIsGhost) ? 1 : 0) : -1, actor->IsInCombat() ? 1 : 0,
					target ? target->GetFormID() : 0u, crime ? crime->GetFormID() : 0u, values ? values->GetActorValue(RE::ActorValue::kHealth) : -1.0f,
					actor->GetActorValueMax(RE::ActorValue::kHealth), actor->IsDead() ? 1 : 0, state ? (state->IsBleedingOut() ? 1 : 0) : -1 };
			}
		}
		std::scoped_lock l{ lock };
		std::string      out = std::format(" ourHitsElsewhere={} lastHitElsewhere={:08X} alliesSpared={} allyBlowsSpared={} friendsHelped={} friendsHurt={}", ourHitsElsewhere, lastHitElsewhere,
			alliesSpared.load(), allyBlowsSpared.load(), friendsHelped.load(), friendsHurt.load());
		for (const auto& [id, remote] : players) {
			const auto read = reads.contains(id) ? reads[id] : Read{};
			out += std::format(" | standin player={} id={:08X} ghost={} processGhost={} inCombat={} combatTarget={:08X} crimeFaction={:08X} hp={:.1f} hpMax={:.1f} dead={}"
							   " bleedout={} hitsOn={} woundsOn={} healthBack={:.1f} magicOn={} blows={} magicRefused={} fell={} fellWaits={} lastFall={}",
				id, remote.standInId, read.ghost, read.processGhost, read.inCombat, read.target, read.crime, read.health, read.healthMax, read.dead, read.bleedout,
				remote.hitsOn, remote.woundsOn, remote.healthBack, remote.magicOnRefused, remote.blows, remote.magicRefused, remote.falls.total, remote.falls.waits,
				StandInRules::FallName(remote.lastFall));
		}
		return out;
	}
}
