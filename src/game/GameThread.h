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
// The rules for the main thread (IsMain, Post, Assert) are MainThread.h's.
namespace GameThread
{
	using Tick = void (*)();

	// The frame hook written (SKSEPluginLoad, after the Address Library is found). False: no tick this run (multiplayer
	// is off); the reason is in the log.
	bool HookFrame();

	// The game's end (SKSEPluginLoad, on the main thread before the game's loop runs): no frame after the window was closed,
	// as the game crashes in it, and Install's a_quit before the shutdown. A call that is not as read is left alone, and said.
	void HookQuit();

	// From now on a_tick is called once a frame on the game's main thread, and a_quit once there as the game ends, by whichever
	// way, before anything of it is taken down; no tick comes after. False when the frame hook is not written:
	// nothing of the plugin runs each frame, multiplayer is off for this run (said in the log, once).
	bool Install(Tick a_tick, Tick a_quit);

	// Whether the tick runs from the frame hook.
	[[nodiscard]] bool FromFrame();

	// The frame hook: "hooked", "pending" (not tried yet) or "failed" (multiplayer is off this run). For `status`.
	[[nodiscard]] const char* HookState();

	// How many times the tick has run.
	[[nodiscard]] std::uint64_t Ticks();

	// Where the tick is now, for the stall warning: a tick that does not end names the part of it (and the form, when one
	// is given) it was in. a_stage must be a string literal (it is kept as a pointer). 0 is no form.
	void Stage(const char* a_stage, std::uint32_t a_form = 0);

	// What became of a message (Message).
	enum class Heard : std::uint8_t
	{
		kRead,
		kSkipped,       // left out
		kFirstSkipped,  // so too, the first of this session: the player is told
		kEnds,          // the session can't go on without it: nothing after it is to be read
	};

	// Part's and Message's own.
	void               PartFailed(const char* a_name, bool a_session, const char* a_why);
	[[nodiscard]] Heard MessageFailed(std::uint32_t a_kind, bool a_vital, const char* a_why);
	template <class F>
	void Guarded(const char* a_name, bool a_session, F&& a_run)
	{
		Stage(a_name);
		try {
			a_run();
		} catch (const std::exception& e) {
			PartFailed(a_name, a_session, e.what());
		} catch (...) {
			PartFailed(a_name, a_session, "no word why");
		}
	}

	// A part of the tick under its own guard: when it fails (throws), the parts after it run all the same. Said once with its
	// name. a_name: as Stage's. So too a module's turn at a load, a new game, a save or the game's reset (main.cpp), which are on the
	// main thread as the tick is and never at the same time. What is thrown is caught, and nothing else: a fault inside the engine
	// (an access violation) ends the game as ever.
	template <class F>
	void Part(const char* a_name, F&& a_run)
	{
		Guarded(a_name, false, std::forward<F>(a_run));
	}

	// So too, a part of the session's own tick, which runs in no other: one that goes on failing ends the session (TickRules.h, Broken).
	template <class F>
	void SessionPart(const char* a_name, F&& a_run)
	{
		Guarded(a_name, true, std::forward<F>(a_run));
	}

	// The same for one message of the session, by its kind: one that fails is left out, and the others that came with it are read.
	// a_vital: the session can't go on without it (net/VitalKinds.h).
	template <class F>
	[[nodiscard]] Heard Message(std::uint32_t a_kind, bool a_vital, F&& a_read)
	{
		try {
			a_read();
			return Heard::kRead;
		} catch (const std::exception& e) {
			return MessageFailed(a_kind, a_vital, e.what());
		} catch (...) {
			return MessageFailed(a_kind, a_vital, "no word why");
		}
	}

	// Whether a part of the session's went on failing since the last call: the session is to end.
	[[nodiscard]] bool Broken();
	// A session begins or is over: failures are counted and said afresh.
	void ForgetFailures();

	// A save (SaveTrouble.h): it begins; something of it failed (a part's failure says so itself); it is over, and whether the player
	// is to be told that something did.
	void               SaveBegun();
	void               SaveFailed();
	[[nodiscard]] bool SaveOver();
}
