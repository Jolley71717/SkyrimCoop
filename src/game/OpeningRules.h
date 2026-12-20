#pragma once

#include <cstdint>

// The NPCs of the opening of a new game started together (docs/DESIGN.md, "Start new with friends"; GatherRules.h):
// who runs them, and whose deaths are the session's. Every game plays its own opening (its quest, scenes and timers are
// its own), so the deaths its scripts deal (Helgen's executions, the dragon's attack: MQ101's Kill calls) come in every
// game, each at its own moment. Relayed, one game's scripted death kills the NPC early in every other game (a scream
// out of nowhere, a prisoner dead in the cart). So while our opening runs (NewGame::OpeningRuns: a run is on and its
// opening quest runs), a kill no blow explains is the game's own:
// - a copy of an NPC another game runs dies of it here, owing its runner nothing (it is not sent as a death), and a
//   copy dead here is not raised while the opening runs (its runner's own script kills it there in its time);
// - an NPC this game runs that dies of it is not said dead until the opening is over here (the others' own scripts
//   kill it in theirs); then its death goes out as any other.
// A blow (our player's, a friend's stand-in's, an NPC's) is no script's: it goes as ever, so a fight in the opening
// (the keep) is the session's. After the opening every death goes as ever.
// And the host's game runs the opening's NPCs: a friend whose world loaded first never asks for one nobody runs (only
// one it fights or that follows its player), and lets go of one it runs once the host's player is in its space; the
// host's game asks for any nobody runs at once.
// No game here: tests/NpcTests.cpp.
namespace OpeningRules
{
	// A kill (Actor::KillImpl) no blow explains while our opening runs: the opening's own. a_noBlow: its health was not
	// brought to nothing first (a script's Kill or KillEssential, the console's kill); never our player.
	[[nodiscard]] constexpr bool OpeningsKill(bool a_opening, bool a_noBlow, bool a_player)
	{
		return a_opening && a_noBlow && !a_player;
	}

	// A copy dead here while its runner's NPC lives may be raised (CopyHealth::REVIVE_AFTER): not while our opening runs.
	[[nodiscard]] constexpr bool MayRaiseCopy(bool a_opening)
	{
		return !a_opening;
	}

	// An NPC we run that died here: said dead now (true), or kept until our opening is over (an opening's kill).
	[[nodiscard]] constexpr bool SaysDeathNow(bool a_opening, bool a_openingsKill)
	{
		return !(a_opening && a_openingsKill);
	}

	// Who this game is in our opening, for who runs its NPCs (NpcRules::Decide).
	enum class Role : std::uint8_t
	{
		kNone,    // no opening of ours runs: the ordinary rules
		kHost,    // the host's game: asks for any NPC nobody runs at once
		kFriend,  // a friend's: leaves them to the host's game
	};

	[[nodiscard]] constexpr Role RoleOf(bool a_opening, bool a_host)
	{
		if (!a_opening) {
			return Role::kNone;
		}
		return a_host ? Role::kHost : Role::kFriend;
	}

	// The opening's hood (a sack over the head of everyone in the cart, Skyrim.esm's ExecutionHood): our player wears it
	// from the opening's start until our race menu first opens (the character is made with the face seen), and never
	// once our run is over another way (out of the session, our game let go without, the opening over). A stand-in needs
	// no rule of its own: it wears what its friend wears (the hood is playable armor), so its hood comes off at its
	// friend's own race menu.
	[[nodiscard]] constexpr bool WearsHood(bool a_runOn, bool a_openingRuns, bool a_raceMenuOpened, bool a_weDropped)
	{
		return a_runOn && a_openingRuns && !a_raceMenuOpened && !a_weDropped;
	}

	enum class HoodStep : std::uint8_t
	{
		kNone,
		kPutOn,    // added and worn (once a run)
		kTakeOff,  // taken off and out of the inventory: nothing left behind
	};

	// What to do with the hood now: a_on, it is on now; a_putOnBefore, it was put on in this run already (never twice).
	[[nodiscard]] constexpr HoodStep StepHood(bool a_wants, bool a_on, bool a_putOnBefore)
	{
		if (a_wants && !a_on && !a_putOnBefore) {
			return HoodStep::kPutOn;
		}
		if (!a_wants && a_on) {
			return HoodStep::kTakeOff;
		}
		return HoodStep::kNone;
	}
}
