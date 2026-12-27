#pragma once

#include <cstdint>
#include <optional>

// An actor this game moves by its position alone (a friend's stand-in, the copy of an NPC another game runs: their AI,
// which would change their cell as they walk, never runs) kept in the cell under it (docs/DESIGN.md, "The other
// players": "When it is there"). The engine does not take a change of position as a change of cell, so as the group walks
// on, the cell such an actor was placed in is let go under it and takes its 3D. Once a second each is moved into the
// loaded cell under it. One the game holds somewhere else is not moved itself: a rider in the saddle goes with its mount,
// which is moved instead; one in furniture or a paired animation stays where those put it. The rules are
// src/game/SpaceRules.h (Recell, Whom). Main thread.
namespace CellKeep
{
	struct Moved
	{
		std::uint32_t actor = 0;  // the actor moved (a_actor, or the mount it rides)
		std::uint32_t from = 0;
		std::uint32_t to = 0;
		bool          mount = false;
	};

	// Moves a_actor (or the mount it is seated on) into the loaded exterior cell under it when that is another: what was
	// moved, or none. a_waits: whether another cell is under it that it could not be moved into yet (not attached, or a cell
	// concerned only just): to be asked again in a moment.
	std::optional<Moved> Keep(RE::Actor* a_actor, bool* a_waits = nullptr);

	// Puts an actor into another space, loaded here or not, as a script's MoveTo does: inside (a_cell) or outside (a_world, the
	// cell found by the place). It is taken out of its furniture, its 3D goes or comes with the cell it is in, and its AI goes on
	// from there. False: this game lacks the place, or a cell concerned was attached only just (ask again in a moment).
	// a_atOnce: that is not waited for (a save is written now); no more than a quest's script does as its cell loads.
	bool PutInto(RE::Actor* a_actor, std::uint32_t a_cell, std::uint32_t a_world, const RE::NiPoint3& a_position, float a_heading, bool a_atOnce = false);
}
