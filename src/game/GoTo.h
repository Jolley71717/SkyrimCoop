#pragma once

#include "game/GoRules.h"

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
	// Where a reference is; whether there is no way out from a place, as for a friend who can't be reached; and whether one leads
	// back to another and nowhere else (GoRules::LeadsBackTo).
	[[nodiscard]] GoRules::Place PlaceOf(const RE::TESObjectREFR* a_ref);
	[[nodiscard]] bool           ShutIn(const GoRules::Place& a_place);
	[[nodiscard]] bool           LeadsBackTo(const GoRules::Place& a_from, const GoRules::Place& a_to);
	// Dev channel `goto <player> | status`: `goto 2` goes to player 2 as the menu's yes does, `goto status` the counts and,
	// for each friend, whether they can be gone to and whether there is a way out there and our player is there already.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
