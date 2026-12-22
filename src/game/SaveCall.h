#pragma once

#include <cstdint>

// The game's own call that writes the world into a save: BGSSaveLoadManager's Save (+6227F0, ID 35727; SE +586DE0,
// 34818) calls BGSSaveLoadGame's (+618260, ID 35599; SE +57CCC0, 34676) at +622AA3 (SE +586F6B), and nowhere else. By
// then the save is certain (the refusals, "You cannot save right now", come first and return), and scripts, pathing and the job
// threads are paused; the world is read and written there, on the main thread, with no frame drawn in between. What it
// wrote is in memory as it returns: a quick or an autosave goes to the disk after it. SKSE hooks the same call to send its
// kSaveGame, so ours, put on later, is around SKSE's: what kSaveGame's handlers place for the save is taken out again
// as the call returns, whatever became of the save.
namespace SaveCall
{
	using Fn = void (*)();

	// From the call's start to its return: +2B3 of Save; SE +18B.
	inline constexpr std::uintptr_t SITE = 0x2B3;
	inline constexpr std::uintptr_t SITE_SE = 0x18B;

	// Once, at data loaded: a_after is run as each such call returns. False (and said) when the game's code does not make the
	// call where it was read, or another plugin has what is no code there: nothing is hooked, and Inside is never true.
	bool Install(Fn a_after);

	// Whether we are in that call now, with a_after still to come: only then may a thing be placed for the save.
	[[nodiscard]] bool Inside();
}
