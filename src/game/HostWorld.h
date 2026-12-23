#pragma once

#include <cstdint>
#include <string_view>

// Which character's world our game is in, and whether a load or a new game while hosting went to another one's
// (OldWords.h, docs/DESIGN.md "Another character while hosting"). Main thread.
namespace HostWorld
{
	void Welcomed(bool a_host);
	void Clear();

	// Each frame in a world.
	void Playing();
	// SKSE's kPreLoadGame, with the save's name, and kPostLoadGame, with whether the load worked: true when our game hosts and
	// this is another character's world.
	void Loading(std::string_view a_save);
	[[nodiscard]] bool Loaded(bool a_worked);
	// A new game: another world, always.
	[[nodiscard]] bool New();

	// Our game hosts, went to another character's world, and the server has not come to it yet: what it passes on is of the world before.
	[[nodiscard]] bool Late();
}
