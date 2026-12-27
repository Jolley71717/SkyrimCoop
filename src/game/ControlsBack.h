#pragma once

#include <string>

// Our player's controls given back when the quest that took them never will (docs/DESIGN.md, "Quests", "Controls a quest never
// gives back"; the rules are src/game/ControlsRule.h). In a session or not: a save made without controls keeps them so.
//
// Main thread.
namespace ControlsBack
{
	// Each tick.
	void Frame();
	// All of them now, as a stage left out here would have.
	void GiveAll();
	// A load, a new game: what was seen is of the world before.
	void ForgetWorld();
	// For the developer channel.
	std::string Describe();
}
