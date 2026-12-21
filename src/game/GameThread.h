#pragma once

// The game's main thread, once a frame: where everything that touches the game runs (reading the player, moving the
// other players' stand-ins, Steam's callbacks, the developer channel's commands and the console commands they run).
//
// The frame hook (docs/PORTING.md, "The frame"): a call near the end of the game's main update (Main::Update) made a call
// of ours, which runs the tick and then the call it replaced. Written once at the plugin's load, on the main thread,
// before the game's loop runs; the tick it calls is set at kDataLoaded (Install). A game whose code is not as read
// (another version, a call another plugin made something else) gets the stand-in instead: a thread of ours queues the
// tick on SKSE's task queue every ~16 ms, which needs no engine address, but SKSE runs that queue on the game's job
// threads once a world is loaded (the rig's logs: the ticks ran on three threads, none the main one), so every game
// write of the tick would be made off the main thread.
namespace GameThread
{
	using Tick = void (*)();

	// The frame hook written (SKSEPluginLoad, after the Address Library is found). False: the stand-in at Install; the
	// reason is in the log.
	bool HookFrame();

	// From now on a_tick is called about once a frame on the game's main thread. False when that can't be set up; the
	// reason is in the log.
	bool Install(Tick a_tick);

	// Whether the tick runs from the frame hook (true) or the stand-in's SKSE task queue (false).
	[[nodiscard]] bool FromFrame();

	// How many times the tick has run.
	[[nodiscard]] std::uint64_t Ticks();

	// The id of the thread the plugin was loaded on (the game's main thread). For checks, not for work.
	void               NoteLoadThread();
	[[nodiscard]] bool IsLoadThread();

	// Where the tick is now, for the stall warning: a tick that does not end names the part of it (and the form, when one
	// is given) it was in. a_stage must be a string literal (it is kept as a pointer). 0 is no form.
	void Stage(const char* a_stage, std::uint32_t a_form = 0);
}
