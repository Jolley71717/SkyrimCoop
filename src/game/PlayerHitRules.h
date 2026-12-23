#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string_view>
#include <utility>

// One pipe for what NPCs do to players (docs/DESIGN.md, "Combat"): which game decides each hit on a player, so every hit
// has one source. The game's side is src/game/PlayerHits.cpp; no game here: tests/PlayerHitTests.cpp.
//
// The victim's own game decides its player's damage: it holds the player's armor, perks, resistances, wards, block and
// god mode, and it shows the player the NPC's swing and spell where the player sees them. What reaches our player there
// comes from the copy of the NPC, by the engine's own paths: its blow (HitData::Populate +7EFCA0 reckons the attacker's
// weapon and perks and our player's armor, block and incoming-damage perks; +6CA640 takes the hit), its projectile
// (launched from the copy by Shots at its runner's aim, the copy's own native ended), its area and cloak (the copy casts
// them here), each effect through MagicTarget::AddTarget (+6D7B90). In the runner's game the same deeds on the friend's
// stand-in are refused (StandInPeace, PeaceRules): the stand-in is a ghost there.
//
// One kind no copy replays: a spell whose delivery is "target actor" (a script's Cast, a mod's, an AI package's): it has
// no projectile, no area and no animation the copy plays, so the friend's game would never see it. That kind alone goes
// the other way: refused on the stand-in in the runner's game, sent to the friend's game as a numbered hit, and put on its
// real player there with its copy of the NPC as the caster (AddTarget again, so its own resistances and wards apply). In
// the victim's game the same kind from a copy is refused: its runner sends it. One delivery, one source.
//
// A player's own spell of that kind that helps (Healing Hands, Heal Other: both are delivered to a target actor) goes the
// same way, and only so: their stand-in replaying it finds no target. The engine takes a target actor (+5CEFC0, AE 34457;
// SE 33677) from the crosshair for the player and from its combat target for anyone else, and a stand-in fights no one.
// What a friend's stand-in casts at a place, around itself or aims (Grand Healing, Courage) still reaches our player from
// its replay.
namespace PlayerHitRules
{
	// MagicSystem::Delivery, as the game numbers it.
	enum class Delivery : std::uint8_t
	{
		kSelf = 0,
		kTouch = 1,
		kAimed = 2,
		kTargetActor = 3,
		kTargetLocation = 4,
		kNone = 5,
	};

	enum class Pipe : std::uint8_t
	{
		kVictim,  // the victim's game sees it from its copy (a blow, a projectile, an area, a cloak, a touch)
		kRunner,  // only the NPC's runner's game sees it: sent from there
	};

	// What decides an effect on a player: by the item's delivery. A constant effect (an ability, a worn enchantment) is the
	// wearer's own and never sent.
	[[nodiscard]] constexpr Pipe PipeOf(std::uint8_t a_delivery, bool a_constant)
	{
		return !a_constant && a_delivery == static_cast<std::uint8_t>(Delivery::kTargetActor) ? Pipe::kRunner : Pipe::kVictim;
	}

	// In the runner's game: an effect put on a friend's stand-in.
	enum class AtRunner : std::uint8_t
	{
		kNotOurs,  // not ours to send: its caster is no NPC this game runs, or the friend's game sees it from its copy
		kSend,     // refused on the stand-in (as every effect on one is) and sent to the friend's game
		kSpared,   // our player's companion's harm on a friend: friendly fire is off, nothing sent
	};

	[[nodiscard]] constexpr AtRunner JudgeAtRunner(bool a_casterRunHere, bool a_casterOurAlly, Pipe a_pipe, bool a_harmful)
	{
		if (!a_casterRunHere || a_pipe != Pipe::kRunner) {
			return AtRunner::kNotOurs;
		}
		return a_casterOurAlly && a_harmful ? AtRunner::kSpared : AtRunner::kSend;
	}

	// In the caster's game: our own player's effect on a friend's stand-in. Only one that helps (EffectRules::HelpsPlayer)
	// is sent, or with friendly fire on (HostRules) one that harms too.
	[[nodiscard]] constexpr AtRunner JudgeOurs(Pipe a_pipe, bool a_helps, bool a_harmsAllowed = false)
	{
		return a_pipe == Pipe::kRunner && (a_helps || a_harmsAllowed) ? AtRunner::kSend : AtRunner::kNotOurs;
	}

	// In the caster's game: how much stronger than the spell's own magnitude our player's cast is: the caster's perks (a_perked
	// of a_base, the engine's own reckoning) and a dual cast's (a_dual, the engine's factor; 1 for one hand). Sent as the hit's
	// power, which the friend's game multiplies the magnitude by (+5BADA0): the stand-in casting there has no perks.
	[[nodiscard]] constexpr float CasterPower(float a_base, float a_perked, float a_dual)
	{
		const float perks = a_base > 0.0f && a_perked > 0.0f ? a_perked / a_base : 1.0f;
		return perks * (a_dual > 1.0f ? a_dual : 1.0f);
	}

	// In the victim's game, an effect on our player from a friend's stand-in or a copy of an NPC another game runs: refused when its runner's game
	// sends that kind (the same deed would count twice, or once from a copy whose AI ran while its runner's states were late
	// and never did it there).
	[[nodiscard]] constexpr bool RefusesFromCopy(bool a_casterIsShown, Pipe a_pipe)
	{
		return a_casterIsShown && a_pipe == Pipe::kRunner;
	}

	// In the victim's game, a melee blow of a copy of another game's NPC that the engine is about to land on our player.
	// The engine's own hit (Actor's hit on a target, +6CD2F0, AE 38627) lands an NPC's blow on whoever stands in its swing
	// (+6CBEE0, AE 38603, takes the nearest actor in reach and cone, +866260), and refuses it only when the attacker is in
	// combat and its combat group does not hold the target (+5610D0, AE 33230): a fighter harms only those it fights. A
	// copy is in no fight here (its AI is off; its runner's game fights), so that check never runs for it, and a copy
	// swinging at its runner's player, whom our player stood beside, struck our player: run B of f10, a Riverwood
	// townsman fighting the VM's player (a pickpocket it caught) downed the host's. So the check is made here instead:
	// the blow lands only on a player it fights here. That is one it is hostile to (a bandit: its factions or a crime
	// here), or one who fought it (our player's blow on it lately), or its own combat target here (a copy whose AI ran).
	// Its runner's game refuses the same blow on our stand-in in any case (StandInPeace: a ghost, its wounds given back;
	// a foe there may fight it, never hurt it).
	[[nodiscard]] constexpr bool CopyBlowLands(bool a_hostileToUs, bool a_weStruckIt, bool a_targetsUs)
	{
		return a_hostileToUs || a_weStruckIt || a_targetsUs;
	}

	// In the victim's game, a blow of a friend's stand-in the engine is about to land on our player: with friendly fire on it
	// takes what the stand-in's weapon does. Its damage is off otherwise (RemotePlayers' Neutralise), so on is for this blow alone:
	// what the same swing does to anyone else is still dealt in the friend's game.
	[[nodiscard]] constexpr bool StandInBlowCounts(bool a_attackerIsStandIn, bool a_onOurPlayer, bool a_friendlyFire)
	{
		return a_attackerIsStandIn && a_onOurPlayer && a_friendlyFire;
	}

	// How much stronger than their stand-in's such a blow is: the stand-in holds the friend's weapon, with none of their
	// skill, perks, temper or enchantments. a_theirs: what their own game says the hand's blow does (Protocol::BlowDamage);
	// a_standIns: the same reckoning here of the stand-in's own (PlayerCharacter::GetDamage, +739980). Their quotient is the
	// stand-in's kAttackDamageMult for that hit, which the engine multiplies the blow by before our player's armor (+7F17C0).
	// Either unknown (an older word, a hand that does nothing): the weapon as the stand-in has it.
	[[nodiscard]] constexpr float BlowScale(float a_theirs, float a_standIns)
	{
		constexpr float LEAST = 0.05f, MOST = 100.0f;
		if (!(a_theirs > 0.0f) || !(a_standIns > 0.0f)) {
			return 1.0f;
		}
		const float scale = a_theirs / a_standIns;
		return scale < LEAST ? LEAST : scale > MOST ? MOST : scale;
	}

	// In the victim's game, a hit its friend's game sent.
	enum class Heard : std::uint8_t
	{
		kApply,     // put on our player
		kDupe,      // heard already (its number)
		kFriendly,  // its caster is a friend, or a friend's companion, and it does not help: friendly fire is off
		kNoPlayer,  // our player is not there to take it (dead, no 3D, a load)
		kCount,
	};

	// a_fromPlayer: the friend's own effect (not an NPC's); a_helps: EffectRules::HelpsPlayer of it; a_friendlyFire: the host's
	// rule here, the victim's game (a companion's harm is refused either way).
	[[nodiscard]] constexpr Heard JudgeHeard(bool a_fresh, bool a_casterFriendAlly, bool a_harmful, bool a_playerReady, bool a_fromPlayer = false, bool a_helps = false,
		bool a_friendlyFire = false)
	{
		if (!a_fresh) {
			return Heard::kDupe;
		}
		if ((a_casterFriendAlly && a_harmful) || (a_fromPlayer && !a_helps && !(a_friendlyFire && a_harmful))) {
			return Heard::kFriendly;
		}
		return a_playerReady ? Heard::kApply : Heard::kNoPlayer;
	}

	[[nodiscard]] constexpr std::string_view Name(Heard a_heard)
	{
		constexpr std::array<std::string_view, static_cast<std::size_t>(Heard::kCount)> NAMES{ "applied", "dupes", "friendly", "noPlayer" };
		return a_heard < Heard::kCount ? NAMES[static_cast<std::size_t>(a_heard)] : "?";
	}

	// The numbers heard from each sender's run: a hit's number seen before, or older than the window kept, is a dupe. A
	// sender's game numbers from 1 in each run (a new run number), so a game started again is never taken for its old self.
	class SeqBook
	{
	public:
		static constexpr std::uint32_t WINDOW = 64;
		static constexpr std::size_t   MAX_RUNS = 32;

		[[nodiscard]] bool Fresh(std::uint32_t a_sender, std::uint32_t a_run, std::uint32_t a_seq)
		{
			if (a_seq == 0) {
				return false;
			}
			const auto key = std::make_pair(a_sender, a_run);
			auto       it = runs.find(key);
			if (it == runs.end()) {
				if (runs.size() >= MAX_RUNS) {
					runs.erase(runs.begin());
				}
				runs.emplace(key, Seen{ a_seq, 1 });
				return true;
			}
			auto& seen = it->second;
			if (a_seq > seen.top) {
				const auto shift = a_seq - seen.top;
				seen.bits = shift >= WINDOW ? 1 : (seen.bits << shift) | 1;
				seen.top = a_seq;
				return true;
			}
			const auto back = seen.top - a_seq;
			if (back >= WINDOW) {
				return false;
			}
			const std::uint64_t bit = std::uint64_t{ 1 } << back;
			if ((seen.bits & bit) != 0) {
				return false;
			}
			seen.bits |= bit;
			return true;
		}

		void Forget(std::uint32_t a_sender) { std::erase_if(runs, [&](const auto& a_one) { return a_one.first.first == a_sender; }); }
		void Clear() { runs.clear(); }

	private:
		struct Seen
		{
			std::uint32_t top = 0;
			std::uint64_t bits = 0;  // bit n: top - n heard
		};
		std::map<std::pair<std::uint32_t, std::uint32_t>, Seen> runs;
	};
}
