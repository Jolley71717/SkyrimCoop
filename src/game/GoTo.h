#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// Go to a friend (docs/DESIGN.md, "Go to a friend"; the rules are src/game/GoRules.h): the menu's row on a friend's page
// moves our player to them, as Bring moves one who was asked (Bring::Move), or says why not. The friend is told nothing.
// Main thread.
namespace GoTo
{
	// Our player goes to this one, once the menu has closed.
	void Ask(std::uint32_t a_playerId);
	// Each frame while in the session, after Bring::Frame.
	void Frame();
	// Leaving the session, or into its world.
	void Clear();
	// Where this friend is there may be no way out for one who only came to them: the menu asks first. False when unknown.
	[[nodiscard]] bool ClosedIn(std::uint32_t a_playerId);
	// Dev channel `goto <player> | status`: `goto 2` goes to player 2 as the menu's yes does, `goto status` the counts and,
	// for each friend, whether they can be gone to and whether there is a way out there.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
