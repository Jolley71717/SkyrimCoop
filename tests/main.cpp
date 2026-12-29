#include "Test.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string_view>
#include <thread>

#ifdef _WIN32
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <Windows.h>
#endif

namespace
{
	// A run that ends early never ends silently: a crash, abort() or std::terminate prints "CRASHED in <test>" on
	// stderr and exits with this code; an exit() from inside a test prints "EXITED in <test>" (its own code stands).
	constexpr int kCrashExit = 99;
	constexpr int kTimeUpExit = 124;  // as `timeout` ends

	// The test running now, or null between tests and after the summary.
	std::atomic<const char*> g_running{ nullptr };

	// The tests still to run after that one: a crash ends the run, so they are not run at all, and the line says so.
	std::atomic<int> g_left{ 0 };

	const char* RunningName()
	{
		const char* name = g_running.load();
		return name ? name : "(no test: between tests)";
	}

	[[noreturn]] void Crashed(const char* a_what, int a_code = kCrashExit)
	{
		std::fprintf(stderr, "\nCRASHED in %s: %s\n%d tests after it were not run\n", RunningName(), a_what, g_left.load());
		std::fflush(stderr);
		std::_Exit(a_code);
	}

	void OnSignal(int a_signal)
	{
		switch (a_signal) {
		case SIGABRT:
			Crashed("SIGABRT (abort())");
		case SIGSEGV:
			Crashed("SIGSEGV (a bad memory access)");
		case SIGFPE:
			Crashed("SIGFPE (an arithmetic fault)");
		case SIGILL:
			Crashed("SIGILL (an illegal instruction)");
		case SIGTERM:
			Crashed("SIGTERM (told to stop: its time was up)");
		default:
			Crashed("a signal");
		}
	}

	void OnTerminate()
	{
		// An exception that left a thread, a noexcept function or a destructor, or a join-less std::thread.
		if (const auto current = std::current_exception()) {
			try {
				std::rethrow_exception(current);
			} catch (const std::exception& e) {
				char what[512];
				std::snprintf(what, sizeof what, "std::terminate: an uncaught exception: %s", e.what());
				Crashed(what);
			} catch (...) {
				Crashed("std::terminate: an uncaught exception of an unknown type");
			}
		}
		Crashed("std::terminate (no exception in flight)");
	}

	void OnExit()
	{
		// exit() (or a return from main) before the summary: name the test that called it.
		if (g_running.load()) {
			std::fprintf(stderr, "\nEXITED in %s: exit() was called before the summary\n", RunningName());
			std::fflush(stderr);
		}
	}

#ifdef _WIN32
	LONG WINAPI OnUnhandled(EXCEPTION_POINTERS* a_info)
	{
		char what[128];
		const auto* record = a_info ? a_info->ExceptionRecord : nullptr;
		std::snprintf(what, sizeof what, "exception 0x%08lX at %p", record ? record->ExceptionCode : 0ul,
			record ? record->ExceptionAddress : nullptr);
		Crashed(what);
	}

	void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, std::uintptr_t)
	{
		// The release CRT would fast-fail here, past every handler above.
		Crashed("the C runtime's invalid parameter handler (a bad argument to a CRT function)");
	}

	void OnPureCall()
	{
		Crashed("a pure virtual function call");
	}
#endif

	// One of several processes that share the tests out, each running every a_of-th of them (tools/coverage.sh starts one
	// per core): `--shard 2/4`. Processes and not threads: the tests share static state.
	struct Shard
	{
		int index = 1;
		int of = 1;
	};

	// "2/4", or false: a shard misread would leave tests out without a word.
	bool ParseShard(const char* a_text, Shard& a_shard)
	{
		const char* const end = a_text + std::strlen(a_text);
		const auto        index = std::from_chars(a_text, end, a_shard.index);
		if (index.ec != std::errc{} || index.ptr == end || *index.ptr != '/') {
			return false;
		}
		const auto of = std::from_chars(index.ptr + 1, end, a_shard.of);
		return of.ec == std::errc{} && of.ptr == end && a_shard.index >= 1 && a_shard.index <= a_shard.of;
	}

	// `--limit <seconds>`: a run that takes longer ends itself and names the test it is in. On Windows nothing from outside
	// can ask for that: `timeout` ends the process there without a word.
	bool StartLimit(const char* a_text)
	{
		const char* const end = a_text + std::strlen(a_text);
		int               seconds = 0;
		const auto        read = std::from_chars(a_text, end, seconds);
		if (read.ec != std::errc{} || read.ptr != end || seconds < 1) {
			return false;
		}
		std::thread([seconds] {
			std::this_thread::sleep_for(std::chrono::seconds(seconds));
			Crashed("its time was up", kTimeUpExit);
		}).detach();
		return true;
	}

	void InstallCrashHandlers()
	{
		// SIGABRT is process-wide everywhere. A test's own thread that ends in std::terminate reaches it too on
		// Windows, where set_terminate holds for the calling thread only and the default handler calls abort().
		std::signal(SIGABRT, OnSignal);
		std::set_terminate(OnTerminate);
		std::atexit(OnExit);
#ifndef _WIN32
		std::signal(SIGSEGV, OnSignal);
		std::signal(SIGFPE, OnSignal);
		std::signal(SIGILL, OnSignal);
#else
		// Faults go to the unhandled exception filter (it names the exception code and address); the CRT's
		// SIGSEGV/SIGFPE/SIGILL would hide them and hold for one thread only.
		// No abort() message box or Windows Error Reporting dialog: a run left waiting on one looks like a hang.
		_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		SetUnhandledExceptionFilter(OnUnhandled);
		_set_invalid_parameter_handler(OnInvalidParameter);
		_set_purecall_handler(OnPureCall);
#endif
	}
}

int main(int a_argc, char** a_argv)
{
#ifdef _WIN32
	// tests/ExitTests.cpp starts this program once more to load a DLL and end.
	if (a_argc == 3 && std::strncmp(a_argv[1], "--exit-probe", 12) == 0) {
		const auto dll = LoadLibraryA(a_argv[2]);
		return dll && (std::strcmp(a_argv[1], "--exit-probe-unload") != 0 || FreeLibrary(dll)) ? 0 : 3;
	}
#endif
	// Through a pipe or a redirect stdout is fully buffered, so a run that ended early lost the last few dozen test
	// lines and the last line shown was not the last test that finished: every test's line and every failure's is
	// flushed as it is printed, and so is a line a test prints itself with Test::Print (a bare printf in a test is not:
	// a crash loses it). Not unbuffered: the Microsoft runtime then writes a redirected stdout one character
	// at a time, and tools/package.ps1's redirect (Windows PowerShell's Start-Process) opens its file write-through,
	// so each character was a disk write of its own. On a hosted runner that made the run take over 25 minutes
	// instead of 7.
	static char buffer[1 << 16];
	std::setvbuf(stdout, buffer, _IOFBF, sizeof buffer);
	InstallCrashHandlers();

	const char* filter = nullptr;
	Shard       shard;
	bool        sharded = false;
	for (int i = 1; i < a_argc; ++i) {
		if (std::string_view{ a_argv[i] } == "--shard") {
			if (++i >= a_argc || !ParseShard(a_argv[i], shard)) {
				std::printf("--shard wants i/n, the i-th of n shares (1/4 to 4/4)%s%s\n", i < a_argc ? ", not " : "", i < a_argc ? a_argv[i] : "");
				return 2;
			}
			sharded = true;
		} else if (std::string_view{ a_argv[i] } == "--limit") {
			if (++i >= a_argc || !StartLimit(a_argv[i])) {
				std::printf("--limit wants a number of seconds\n");
				return 2;
			}
		} else if (!filter) {
			filter = a_argv[i];
		}
	}
	if (sharded) {
		// Past its time limit `timeout` ends it with this, and the log then names the test: the last line printed says
		// only which test of this share ended last.
		std::signal(SIGTERM, OnSignal);
	}
	int         matching = 0;  // the tests the filter leaves, in every share
	const auto  mine = [&](const Test::Case& a_test) {
		return (!filter || std::strstr(a_test.name, filter)) && matching++ % shard.of == shard.index - 1;
	};
	int         run = 0;
	int         failed = 0;
	int         known = 0;  // known bugs still failing
	for (const auto& test : Test::Cases()) {
		g_left += mine(test) ? 1 : 0;
	}
	matching = 0;
	for (const auto& test : Test::Cases()) {
		if (!mine(test)) {
			continue;
		}
		++run;
		--g_left;
		const int before = Test::Failures();
		const int knownBefore = Test::KnownFailures();
		const auto checksBefore = Test::Checks().load();
		Test::RunningKnownBug() = test.knownBug != nullptr;
		g_running = test.name;
		try {
			test.body();
		} catch (const Test::Abort&) {
		} catch (const std::exception& e) {
			Test::Fail(test.name, 0, std::string("exception: ") + e.what());
		} catch (...) {
			Test::Fail(test.name, 0, "an exception of a type that is not std::exception");
		}
		if (Test::Failures() == before && Test::Checks() == checksBefore) {
			Test::Fail(test.name, 0, "it checked nothing: no CHECK was reached");
		}
		g_running = nullptr;
		Test::RunningKnownBug() = false;
		const bool ok = Test::Failures() == before;
		if (test.knownBug && ok) {
			// The symptom still failing is what is expected; its passing means the bug is gone and the mark
			// should go too. A failure of anything else is a plain failure (below).
			if (Test::KnownFailures() == knownBefore) {
				++Test::Failures();
				++failed;
				std::printf("FIXED? %s: passes now; make it a plain TEST (known bug: %s)\n", test.name, test.knownBug);
			} else {
				std::printf("known  %s (bug: %s)\n", test.name, test.knownBug);
				++known;
			}
			std::fflush(stdout);
			continue;
		}
		failed += !ok;
		std::printf("%s %s\n", ok ? "ok    " : "FAILED", test.name);
		std::fflush(stdout);
	}
	std::printf("\n");
	if (sharded) {
		std::printf("shard %d/%d of %d: ", shard.index, shard.of, matching);
	}
	std::printf("%d tests, %d failed", run, failed);
	if (known > 0) {
		std::printf(", %d known bugs still failing", known);
	}
	std::printf("\n");
	if (run == 0) {
		std::printf("no test ran%s%s: nothing was checked\n", filter ? ", none has this in its name: " : "", filter ? filter : "");
	}
	std::fflush(stdout);
	return run == 0 ? 1 : failed;
}
