#pragma once

#include <cstdint>
#include <set>
#include <string>

// Actors of ours kept out of sight for a while, each where they stand, with nothing written that a save keeps (docs/DESIGN.md,
// "Followers"). They stay enabled, with their things, their hire and their quests. What is changed is only in their 3D and in
// what the engine is told when it asks about them, so what a missed undo leaves behind is gone with their 3D at the latest
// (one of it a save would hold: BeforeSave):
//
// - Not drawn: the root of their 3D is culled (NiAVObject's kHidden).
// - In nobody's way: their character controller has the engine's own flag for one other characters walk through.
// - Doing nothing: their update is the engine's no-AI one, as a stand-in's and a copy's is (RemotePlayers' update hook), and
//   the movement step moves them nowhere (ActorEngine).
// - Hit by nothing: Actor::IsGhost, which weapons, spells, arrows and blasts ask, says yes.
// - Neither seen nor heard, and seeing and hearing nobody: there is no detection between them and anyone.
// - Not under the crosshair, so not talked to, robbed or told anything: its pick passes over them, as over one a perk filters.
// - Let alone: nobody makes them a target, talks to them or flees from them (StandInPeace).
//
// The game's own ghost flag and its block of activation are not used: both are in the save (OutOfSight.cpp).
namespace OutOfSight
{
	// Main thread. False: a hook is missing, and nobody may be kept out of sight.
	bool Install();
	[[nodiscard]] bool Ready();

	// Main thread. All of the above but for being unseen: these stay as they are drawn, and their controller is not touched
	// (the figures of friends in our opening: OpeningGhosts.h).
	void KeepDrawn(const std::set<std::uint32_t>& a_ids);

	// Main thread. Who is out of sight from now on; anyone else is back at once.
	void Keep(const std::set<std::uint32_t>& a_ids);
	// The same, beside those of Keep: our bodies a friend's spell has up somewhere else (docs/DESIGN.md, "Raised dead").
	void KeepBodies(const std::set<std::uint32_t>& a_ids);
	// And our world's horses while a copy of the same one, a friend's own, is near (docs/DESIGN.md, "Your own horse").
	void KeepHorses(const std::set<std::uint32_t>& a_ids);
	// Main thread, every frame: 3D made anew since is hidden as well.
	void Frame();
	// SKSE's kSaveGame, main thread: the one mark a save would hold is off them; the next frame puts it on again.
	void BeforeSave();

	// Any thread, no lock.
	[[nodiscard]] bool Has(std::uint32_t a_id) noexcept;

	// Developer channel: "asks=ghost:n,detect:n,watch:n,pick:n" turned away so far (in `followers`).
	[[nodiscard]] std::string Describe();
}
