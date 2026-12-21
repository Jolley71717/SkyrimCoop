#pragma once

// The game's main thread, once a frame: where everything that touches the game runs (reading the player, moving the
// other players' stand-ins, Steam's callbacks, the developer channel's commands and the console commands they run).
//
// The frame hook (docs/PORTING.md, "The frame"): a call near the end of the game's main update (Main::Update) made a call
// of ours, which runs the tick and then the call it replaced. Written once at the plugin's load, on the main thread,
// before the game's loop runs; the tick it calls is set at kDataLoaded (Install). A game whose code is not as read
// (another version, a call another plugin made something else) has no tick: multiplayer is off for that run, said in
// the log. There is no stand-in: SKSE's task queue runs on the game's job threads once a world is loaded (the rig's
// logs: the ticks ran on three threads, none the main one), and every game write of the tick would race the engine.
// The rules for the main thread (IsMain, Allowed, Post, Assert) are MainThread.h's.
namespace GameThread
{
	using Tick = void (*)();

	// The frame hook written (SKSEPluginLoad, after the Address Library is found). False: no tick this run (multiplayer
	// is off); the reason is in the log.
	bool HookFrame();

	// From now on a_tick is called once a frame on the game's main thread. False when the frame hook is not written:
	// nothing of the plugin runs each frame, multiplayer is off for this run (said in the log, once).
	bool Install(Tick a_tick);

	// Whether the tick runs from the frame hook.
	[[nodiscard]] bool FromFrame();

	// The frame hook: "hooked", "pending" (not tried yet) or "failed" (multiplayer is off this run). For `status`.
	[[nodiscard]] const char* HookState();

	// How many times the tick has run.
	[[nodiscard]] std::uint64_t Ticks();

	// Whether the tick runs at this moment, asked from any thread (which hooks run beside it: HookThreads.h).
	[[nodiscard]] bool Ticking();

	// Where the tick is now, for the stall warning: a tick that does not end names the part of it (and the form, when one
	// is given) it was in. a_stage must be a string literal (it is kept as a pointer). 0 is no form.
	void Stage(const char* a_stage, std::uint32_t a_form = 0);
}
