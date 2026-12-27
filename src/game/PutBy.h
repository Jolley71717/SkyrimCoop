#pragma once

#include <string>

// What our player put by in a holder that a quest had emptied already, moved on to where they can get at it (docs/DESIGN.md,
// "What was put by for the embassy"; the rules are src/game/PutByRules.h). In a session or not: a save keeps it there.
//
// Main thread.
namespace PutBy
{
	// Each tick.
	void Frame();
	// A load, a new game.
	void ForgetWorld();
	// For the developer channel.
	std::string Describe();
}
