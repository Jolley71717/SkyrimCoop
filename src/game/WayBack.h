#pragma once

#include <cstdint>
#include <string>

// Our player let out again by the door they came in by, when a quest's invisible wall stands before it (docs/DESIGN.md,
// "Quests", "The way back"; the rules are src/game/WayBackRule.h). In a session only.
//
// Main thread.
namespace WayBack
{
	// Each tick.
	void Frame();
	// A load, a new game: where our player is, is to be looked at again.
	void ForgetWorld();
	// Whether this game took that wall away: no effect of a mechanism our player used, so no friend's game is told.
	[[nodiscard]] bool Opened(std::uint32_t a_ref);
	// For the developer channel.
	std::string Describe();
}
