#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>

// Game state is the main thread's: everything that touches the game runs there, in the tick the frame hook gives
// (GameThread.h). The one set of rules for all code, after F4Multiplayer's src/MainThread.h:
//   - IsMain: whether the caller is on the game's main thread (the one the plugin was loaded on).
//   - Post: work from any other thread (the developer channel's listener, a Papyrus callback) run on the main thread
//     at the start of the next tick, in the order posted, never dropped.
//   - Assert: a place that writes the game says so; off the main thread it is logged as an error (each place once) and
//     counted (`status` offThread=, and each module's own reply's offmain=). The call goes on.
// There is no other way onto the main thread: SKSE's task queue runs on the game's job threads once a world is loaded.
namespace MainThread
{
	// The thread the plugin is loaded on, the game's main thread (SKSEPluginLoad, first).
	void NoteMain();
	[[nodiscard]] bool IsMain();

	// Runs a_work on the main thread at the start of the next tick. Work posted while the queue is drained waits for
	// the tick after.
	void Post(std::function<void()> a_work);

	// The tick's share (main.cpp's OnFrame, first): runs what was posted. How many ran.
	std::size_t Drain();

	// The most pieces of work ever waiting at once, and how many wait now.
	[[nodiscard]] std::size_t PostedMost();
	[[nodiscard]] std::size_t Waiting();

	// a_where writes the game (a module's name and what it does): off the main thread it is logged, once a place, and
	// counted.
	void Assert(std::string_view a_where);

	// How many calls Assert found off the main thread.
	[[nodiscard]] std::uint64_t OffThread();
}
