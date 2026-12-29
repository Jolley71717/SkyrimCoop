#pragma once

#include <string>

// Our player shut in behind a friend who went on: brought to them, or out when there is none. And our player shut out of a room
// a friend is in: let through its locked door when they use it. docs/DESIGN.md, "Shut in behind a friend"; the rules are
// src/game/ShutInRules.h. Main thread.
namespace ShutIn
{
	// Once, as the data is loaded: hears our player use a door.
	void Install();
	// Each tick, in a session or not: a save keeps them there.
	void Frame();
	// A load, a new game. Not at a session's end: that a friend was past the doors still counts.
	void ForgetWorld();
	// For the developer channel.
	std::string Describe();
}
