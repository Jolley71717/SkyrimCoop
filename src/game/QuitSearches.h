#pragma once

// Quitting while a path search runs on another thread. The game's shutdown frees its index of walking maps (+4C78B0) and stops the
// searches only later in the same function (+11F3000, from +654E43). One that crosses from one walking map to the next in between
// asks the freed index through a null pointer (+11DFA9A), and the quit ends as a crash.
namespace QuitSearches
{
	// Puts the searches on hold the way the game does before it saves: no new one starts, and those that run are waited for. We wait
	// for a second at most (QuitSearchRules.h); a call of the game that itself waits for a lock is not covered by that. Only searches
	// that run as jobs (+11F44D0) are held, as the one of the crash was. On the main thread, at the quit, before the game takes
	// anything down.
	void Hold();
}
