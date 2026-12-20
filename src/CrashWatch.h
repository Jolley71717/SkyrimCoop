#pragma once

#include "CrashReport.h"

#include <cstdint>

// The crash report's exception filter (CrashReport.h says what it writes and why). Windows calls the unhandled-exception
// filter on the thread that crashed, with its heap and locks in whatever state the crash left them: so everything the
// filter touches was set aside at Install (buffers, the folder, the version), and it uses system calls only. Then the
// exception goes on to the filter installed before (a crash logger's, when one loaded before the plugin), or to
// Windows. Nothing is swallowed, nothing retried; the game closes as it would have.
// An abort() is no exception: it ends the process with a fast fail that no filter and no crash logger sees (a game
// gone with nothing but Windows' Application log entry, ucrtbase.dll 0xc0000409). So a SIGABRT
// handler writes the same report first, saying what called abort: std::terminate on the main thread (with the
// exception's message), a pure virtual call, or abort itself (std::terminate on another thread, a runtime check).
// With the C++ runtime linked into the plugin (/MT), these handlers go into two runtimes: the plugin's own, and the
// shared one (ucrtbase.dll) the game and /MD plugins abort through.
// The game puts in its own filter as it starts (1.5.97 +5AE010; 1.7.104 +652AB0, which calls SetUnhandledExceptionFilter
// before the main loop), after SKSE has loaded the plugins: OnDataReady finds it in front of ours and puts ours back,
// with the game's after it.
namespace CrashWatch
{
	// At plugin load, after the log is open and the ini read (bCrashReport): puts the filter in front of the one there
	// and removes old report files (the newest CrashReport::KEEP_FILES stay). Logs what it did.
	void Install();

	// Once the game's data is loaded, so every plugin is in: notes which crash logger's DLL is loaded (for the report), and
	// if a plugin loaded after ours took the filter, puts ours back in front of it, so that one gets the exception after
	// the report. Logged.
	void OnDataReady();

	// What the session is, for the report: from Session::Frame. Any thread.
	void SetSession(CrashReport::Session a_session, std::uint32_t a_players);

	// The dev channel's `crashtest` (DevCommands.cpp): crashes the game on purpose, so the rig can test the report.
	// Never reached by players (the dev channel is off for them).
	enum class Kind
	{
		kRead,   // an access violation reading a null pointer's field
		kWrite,  // ... writing one
		kCpp,    // a C++ exception nothing catches
		kStack,  // a stack overflow
		kAbort,      // abort() (a fast fail: only our SIGABRT handler sees it)
		kTerminate,  // std::terminate while a C++ exception is handled (its message goes into the report)
	};
	// On this thread, never returns.
	[[noreturn]] void CrashNow(Kind a_kind);
	// On a thread made for it (a plain Windows thread: no handler of the runtime's or ours above the crash).
	void CrashOnNewThread(Kind a_kind);
}
