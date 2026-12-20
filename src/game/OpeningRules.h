#pragma once

#include <cstdint>

// The NPCs of the opening of a new game started together (docs/DESIGN.md, "Start new with friends"; GatherRules.h):
// who runs them, and whose deaths are the session's. Every game plays its own opening (its quest, scenes and timers are
// its own), and runs its own opening's NPCs from its own scenes while it runs (Role): none is shared, so no copy, claim,
// relayed death or relayed idle touches them until that game's opening is over. Its scripts' deaths (Helgen's
// executions, the dragon's attack: MQ101's Kill calls) come in every game, each at its own moment. While our opening
// runs (NewGame::OpeningRuns: a run is on and its opening quest runs), a kill no blow explains is the game's own:
// - a copy (a friend's spawn's) dies of it here, owing its runner nothing (it is not sent as a death), and a copy dead
//   here is not raised while the opening runs;
// - an NPC this game runs that dies of it is not said dead until the opening is over here (the others' own scripts
//   kill it in theirs); then its death goes out as any other.
// After the opening every death goes as ever. Our player's down (DownsOn) and friends' stand-ins in the ride
// (HidesStandIn) are this game's own too.
// No game here: tests/NpcTests.cpp, tests/RoomTests.cpp.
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

	// Who runs the NPCs in our opening (NpcRules::Decide). Every game runs its own opening's NPCs from its own scenes
	// while its opening runs (2026-12-19: with the host's game running them, a friend's cart riders were copies of the
	// host's: their seated idles from their own scene were turned away, and a death in the host's game was applied in
	// the friend's). So while our opening runs, this game asks for no NPC of its world (a spawn, made as a game ran, is
	// its maker's as ever), lets go of any it runs, makes no copy of one another game runs, and applies no death or idle
	// of another game's to one. Once our opening is over the ordinary rules hand them over (the session's word: who runs
	// each, and the deaths said meanwhile).
	enum class Role : std::uint8_t
	{
		kNone,  // no opening of ours runs: the ordinary rules
		kOwn,   // our opening runs: our world's NPCs are this game's own, none shared
	};

	[[nodiscard]] constexpr Role RoleOf(bool a_opening)
	{
		return a_opening ? Role::kOwn : Role::kNone;
	}

	// While our opening runs, an NPC of our world (no spawn) another game runs is shown by our own game, never as a copy
	// of theirs: no copy is made of it, and no state, gear, action or death of theirs is applied to it.
	[[nodiscard]] constexpr bool CopiesHere(bool a_opening, bool a_spawn)
	{
		return !a_opening || a_spawn;
	}

	// Our player's down (DownRules.h) is no part of the opening: nobody can come to help in a cart or a scene, and a
	// hit there is no fight. While our opening runs our player is not made essential for the others to help up.
	[[nodiscard]] constexpr bool DownsOn(bool a_opening)
	{
		return !a_opening;
	}

	// A friend's stand-in in our game while a run's ride goes on (GatherRules: a point with vehicles, the cart). Seated in
	// our cart it was put on its path into our riders and our player (2026-12-19: our player took a burst of collision
	// hits and was downed as the cart started, and a rider died). So while our game rides (a_ourRideOver: the riders
	// were let off, or our game reached the next point, or our opening is over), no friend's stand-in is drawn here: it
	// is not placed (nothing drawn, no collision, no movement), and one placed is taken away. It appears once our ride is
	// over AND that friend's ride is over too (a_friendRideOver: their game reached the next point, or the run went on
	// without them), set on free ground clear of every vehicle near our cart. No run, or none of ours: shown as ever.
	[[nodiscard]] constexpr bool HidesStandIn(bool a_runOn, bool a_ourRideOver, bool a_friendRideOver)
	{
		return a_runOn && !(a_ourRideOver && a_friendRideOver);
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
