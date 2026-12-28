#pragma once

#include <string>

// Someone a quest has waiting for our player, put there when a friend's game did what brings them (docs/DESIGN.md, "Who a quest
// has waiting"; the rules are src/game/AwaitedRule.h). In a session or not: a save made without them has them missing still.
//
// Main thread.
namespace Awaited
{
	// Each tick.
	void Frame();
	// A load, a new game.
	void ForgetWorld();
	// For the developer channel.
	std::string Describe();
}
