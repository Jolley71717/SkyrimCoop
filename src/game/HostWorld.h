#pragma once

#include <cstdint>
#include <string_view>

// Which character's save our game loaded, and whether that is another one's than before (OldWords.h, docs/DESIGN.md "Another
// character while hosting"). It counts only for a save that does not say its world's number (WorldRecord). Main thread.
namespace HostWorld
{
	// Each frame in a world.
	void Playing();
	// SKSE's kPreLoadGame, with the save's name, and kPostLoadGame, with whether the load worked: true when the save is known to
	// be another character's.
	void Loading(std::string_view a_save);
	[[nodiscard]] bool Loaded(bool a_worked);
	// A new game: nobody's yet.
	void New();
}
