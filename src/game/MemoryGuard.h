#pragma once

#include "PoolRules.h"

#include <cstdint>
#include <string>
#include <string_view>

struct _EXCEPTION_POINTERS;

// The memory guard in the game (docs/DESIGN.md, "The memory guard"): PoolGuard.h put in front of the game's pool of small
// blocks and HeapGuard.h before its heaps, by their own function tables (+1A22910, +1A22590), and RefWatch.h over
// every reference. Only with the developer channel on, only in 1.7.104, whose code it was read in; off for players, whose game it
// never touches. Every finding is an error in the log, and so fails the lane or the soak it is seen in, also where the guard kept
// the game from crashing of it; all but what GuardBlame.h knows for another plugin's own, which is a warning.
namespace MemoryGuard
{
	// At plugin load, after CrashWatch::Install. a_wanted: sMemoryGuard's mode, kOff without the developer channel; a_testedGame:
	// this is 1.7.104. Says in the log whether it is in and in which mode; with the developer channel on it also starts the
	// ring of the mod's last actions (ActionLog.h) and makes the crash dump ready (CrashDump.h).
	void Install(bool a_testRun, PoolRules::Mode a_wanted, std::uint32_t a_pageSize, bool a_testedGame);

	// Once the game's data is loaded: whether the guard has seen the pool at work, for the log.
	void OnDataReady();

	// The game's quit begins.
	void AtQuit();

	// On the crashing thread, its report written (CrashWatch.cpp): what is known of each block the exception and the
	// registers point into and the last actions, each piece handed to a_write; and then the dump. Nothing without the
	// developer channel.
	void AtCrash(_EXCEPTION_POINTERS* a_info, void (*a_write)(std::string_view a_text));

	// The developer channel's `memguard`: its state and cost, or a fault planted to see it found (DevCommands.cpp).
	std::string Command(std::string_view a_args);
}
