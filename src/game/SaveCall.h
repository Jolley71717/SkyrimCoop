#pragma once

#include <cstdint>

// The game's own call that writes the world into a save: BGSSaveLoadManager's Save (+6227F0, ID 35727; SE +586DE0,
// 34818) calls BGSSaveLoadGame's (+618260, ID 35599; SE +57CCC0, 34676) at +622AA3 (SE +586F6B), and nowhere else on
// 1.7.104; 1.5.97 has a second caller, +5875F0 (ID 34823, at +587728), for the queue's 0xF0000080 and 0xF0000800: a script's
// save (Game.RequestSave). SKSE 2.0.20 hooks both and tells of both alike, co-save and all, so both are ours too (SaveRound.h). By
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

	// Once, at data loaded: hooks 1.5.97's other call as Install does the first, and runs a_before before the world is written by
	// either: a net, should SKSE not tell of one. True when every call of the game's that writes the world is known then: the
	// game's code is looked through for others, so a version nobody read says so by itself.
	inline constexpr std::uintptr_t OTHER_SITE_SE = 0x948;  // from Save's start, SE +586DE0: +587728, in the function behind it
	bool                            InstallOther(Fn a_before);

	// Whether we are in that call now, with a_after still to come: only then may a thing be placed for the save.
	[[nodiscard]] bool Inside();
}
