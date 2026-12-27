#pragma once

#include <string>

// Our player shut in behind a friend who went on, brought to them, or outside when there is none (docs/DESIGN.md, "Shut in at the embassy"; the rules are
// src/game/ShutInRules.h). Main thread.
namespace ShutIn
{
	// Each tick, in a session or not: a save keeps them there.
	void Frame();
	// Into a session or out of it, a load, a new game.
	void Clear();
	// For the developer channel.
	std::string Describe();
}
