#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>

#include "HookThreads.h"
#include "OwnUpdate.h"

// Game state is the main thread's: everything that touches the game runs there, in the tick the frame hook gives
// (GameThread.h). The one set of rules for all code, after F4Multiplayer's src/MainThread.h:
//   - IsMain: whether the caller is on the game's main thread (the one the plugin was loaded on).
//   - Post: work from any other thread (the developer channel's listener, a Papyrus callback) run on the main thread
//     at the start of the next tick, in the order posted, never dropped.
//   - Allowed: asked first by every place that writes the game; off the main thread it says no, the place leaves the
//     game alone, and it is logged as an error (each place once) and counted (`status` offThread= and dropped=).
//   - MayWrite: the same for what our hook of an actor's own update writes on that actor: also yes there, on the job
//     thread that updates it (MainThread::OwnUpdate).
//   - Assert: the same log and count, and the call goes on: only where leaving the write out does more harm than the
//     wrong thread (what a save or a world's end takes back).
//   - Saw: a hook notes the thread it runs on (HookThreads.h; `status` hooks=).
// tools/lint-threads.sh finds a function that writes the game and asks none of them. docs/DESIGN.md, "Which thread a
// hook runs on", has the engine's side.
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

	// Whether a_where may write the game now: true on the main thread. Off it: logged once a place, counted, and false:
	// the caller must not write.
	[[nodiscard]] bool Allowed(std::string_view a_where);

	// The same for a write on a_object by our hook of its own update, on the thread that runs that update (OwnUpdate.h:
	// `const MainThread::OwnUpdate own{ a_this };` in the hook).
	using OwnUpdate = ::OwnUpdate;
	[[nodiscard]] bool MayWrite(const void* a_object, std::string_view a_where);

	// What a command answers when Allowed said no.
	inline constexpr const char* REFUSED = "error: asked off the game's main thread; nothing was done";

	// How many calls Assert, Allowed and MayWrite found on a wrong thread, and how many of them were left out.
	[[nodiscard]] std::uint64_t OffThread();
	[[nodiscard]] std::uint64_t Dropped();

	// a_hook runs now, on this thread. Cheap enough for a hook that runs for every actor each frame.
	using Hook = HookThreads::Hook;
	void                      Saw(Hook a_hook);
	[[nodiscard]] std::string HooksText();
}
