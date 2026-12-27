#pragma once

#include "CrashReport.h"
#include "HangDetector.h"

#include <Windows.h>
#include <DbgHelp.h>
#include <Psapi.h>
#include <processsnapshot.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// A crash's dump with the process's memory in it, for test runs only (docs/DESIGN.md, "The memory guard"). Written by the
// mod itself: no setting of Windows, nothing in the registry, nobody else's program. Gigabytes, with everything the game
// held: it stays in its folder on this PC, and no bug report takes it (ReportBundle.h never takes a .dmp).
//
// The crashing thread only wakes a thread made beforehand and waits. That one takes a snapshot of the process and writes
// the dump from it, so no thread of the game is stopped with a lock the writer needs. Without a snapshot (too little memory
// left) a crash's dump is written from the process itself, whose other threads Windows stops for it: one of them, or the
// crashing one, may hold a lock the writer needs (a fault inside the heap). A crashing thread stopped so can't end its wait
// either. The report is written before any of it.
// Windows' writer may fail for one kind of data and work without it (on Windows Server 2022 it gave up with 0xC0000005 where
// Windows 11 wrote the same dump), so it is tried again with fewer kinds, the memory kept as long as it can be: KINDS. What
// each try came to is kept (Tries). When a snapshot gives the stacks alone, that dump is finished first and the process
// itself tried for the memory after it.
// A dump asked for by a game that goes on (Ask) is written from a snapshot or not at all: that stop could be for good. Who
// asked is told on a thread of its own, as telling may wait for a lock (the log's) that a crashing thread holds.
namespace CrashDump
{
	inline constexpr std::string_view FILE_PREFIX = "SkyrimCoop-dump-";
	inline constexpr std::size_t      KEEP = 3;
	inline constexpr std::uint64_t    LEAVE_FREE = 10ull * 1024 * 1024 * 1024;  // of the disk
	inline constexpr DWORD            MOST_WAIT = 300'000;

	enum class Done : std::uint8_t
	{
		kNot,       // not prepared, or it failed (error says why)
		kWhole,     // the memory in it
		kSmall,     // stacks alone: too little room on the disk, or no kind with the memory could be written (Tries::Memory)
		kTimedOut,
	};

	// Whether a dump of a_bytes fits a disk with a_free left.
	[[nodiscard]] constexpr bool Fits(std::uint64_t a_free, std::uint64_t a_bytes) { return a_free >= LEAVE_FREE && a_free - LEAVE_FREE >= a_bytes; }

	// Which of a_names go so that a_keep dumps stay; those half written always do.
	[[nodiscard]] inline std::vector<std::string> ToRemove(std::vector<std::string> a_names, std::size_t a_keep)
	{
		return HangWatch::HangFilesToRemove(std::move(a_names), a_keep, FILE_PREFIX);
	}

	struct Kind
	{
		const char* name;
		bool        whole;  // the memory in it
		bool        crash;  // the crash named in it: its thread, record and registers, which the report has too
		DWORD       type;
	};
	inline constexpr DWORD MEMORY = MiniDumpWithPrivateReadWriteMemory | MiniDumpWithDataSegs | MiniDumpIgnoreInaccessibleMemory;
	inline constexpr DWORD EVERYTHING = MEMORY | MiniDumpWithHandleData | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithFullMemoryInfo;
	// In the order they are tried. The last with the memory takes it another way: all there is, not region by region.
	inline constexpr std::array KINDS{
		Kind{ "everything", true, true, EVERYTHING },
		Kind{ "everything, the crash not named", true, false, EVERYTHING },
		Kind{ "no handles", true, true, MEMORY | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithFullMemoryInfo },
		Kind{ "memory alone", true, false, MEMORY },
		Kind{ "full memory", true, false, MiniDumpWithFullMemory | MiniDumpIgnoreInaccessibleMemory },
		Kind{ "stacks", false, true, MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules },
		Kind{ "stacks alone", false, false, MiniDumpNormal },
	};

	// Whether another try may begin a_ms after the first: a crash waits MOST_WAIT for all of them, and one with the memory may
	// take as long as the one before it did.
	[[nodiscard]] constexpr bool MayTry(std::uint64_t a_ms, bool a_whole) { return a_ms < (a_whole ? MOST_WAIT / 3 : MOST_WAIT / 3 * 2); }

	struct Try
	{
		const Kind* kind = nullptr;
		bool        snapshot = false;  // else the process itself
		bool        raised = false;    // the writer faulted, rather than saying that it failed
		DWORD       error = 0;         // 0: written
		DWORD       ms = 0;
	};

	// What was tried for one dump, in order.
	struct Tries
	{
		std::array<Try, 2 * KINDS.size()> at{};
		std::size_t                       count = 0;
		DWORD                             capture = 0;  // why there was no snapshot

		// One with the memory was tried: a small dump is not for want of room.
		[[nodiscard]] bool Memory() const
		{
			return std::any_of(at.begin(), at.begin() + count, [](const Try& a_t) { return a_t.kind->whole; });
		}
		[[nodiscard]] bool FirstWorked() const { return capture == 0 && count == 1 && at[0].error == 0; }
	};

	template <std::size_t N>
	void AppendTries(CrashReport::Text<N>& a_text, const Tries& a_tries)
	{
		if (a_tries.capture != 0) {
			a_text.Append("no snapshot, error ");
			a_text.AppendHex(a_tries.capture);
			a_text.Append(a_tries.count != 0 ? "; " : "");
		}
		for (std::size_t i = 0; i < a_tries.count; ++i) {
			const auto& one = a_tries.at[i];
			a_text.Append(i != 0 ? "; " : "");
			a_text.Append(one.snapshot ? "snapshot, " : "process, ");
			a_text.Append(one.kind->name);
			a_text.Append(" (");
			a_text.AppendHex(one.kind->type);
			a_text.Append(one.error == 0 ? "): written" : one.raised ? "): faulted, " : "): error ");
			if (one.error != 0) {
				a_text.AppendHex(one.error);
			}
			a_text.Append(", ");
			a_text.AppendDec(one.ms);
			a_text.Append(" ms");
		}
	}

	using WriteFn = decltype(&MiniDumpWriteDump);

	// One call of the dump writer: Windows' error, 0 when it wrote. A fault in it is an error like any other.
	inline DWORD CallWriter(WriteFn a_write, HANDLE a_of, HANDLE a_out, DWORD a_type, MINIDUMP_EXCEPTION_INFORMATION* a_exception, MINIDUMP_CALLBACK_INFORMATION* a_callback, bool& a_raised)
	{
		a_raised = false;
		__try {
			SetLastError(0);
			if (a_write(a_of, GetCurrentProcessId(), a_out, static_cast<MINIDUMP_TYPE>(a_type), a_exception, nullptr, a_callback)) {
				return 0;
			}
			const auto error = GetLastError();
			return error != 0 ? error : ERROR_GEN_FAILURE;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			a_raised = true;
			return GetExceptionCode();
		}
	}

	class Writer
	{
	public:
		// At start-up: the folder (made here), Windows' dump writer and the thread. False: no dump will be written.
		// a_capture, a_write: Windows' own but in a test.
		bool Prepare(const std::filesystem::path& a_folder, decltype(&PssCaptureSnapshot) a_capture = &PssCaptureSnapshot, WriteFn a_write = nullptr)
		{
			capture = a_capture;
			std::error_code ec;
			std::filesystem::create_directories(a_folder, ec);
			const auto library = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
			write = a_write ? a_write : library ? reinterpret_cast<WriteFn>(reinterpret_cast<void*>(GetProcAddress(library, "MiniDumpWriteDump"))) : nullptr;
			const auto path = a_folder.wstring() + L"\\";
			if (!write || !std::filesystem::is_directory(a_folder, ec) || path.size() + 64 > folder.size()) {
				return false;
			}
			std::copy(path.begin(), path.end(), folder.begin());
			asked = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			answered = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			idle = CreateEventW(nullptr, FALSE, TRUE, nullptr);
			taken = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			toTell = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			allTold = CreateEventW(nullptr, FALSE, TRUE, nullptr);
			if (!asked || !answered || !idle || !taken || !toTell || !allTold) {
				return false;
			}
			for (const auto run : { &Tell, &Run }) {
				const auto thread = CreateThread(nullptr, 0, run, this, 0, &writer);  // of the two, Run's is kept
				if (!thread) {
					return false;
				}
				CloseHandle(thread);
			}
			Prune(KEEP);
			ready = true;
			return true;
		}

		[[nodiscard]] bool Ready() const { return ready; }

		// On the crashing thread: returns when the dump is written. a_name gets the file's name, a_error Windows' error (the last
		// try's, 0 when there is a dump), a_tries what each try came to.
		Done Write(EXCEPTION_POINTERS* a_info, CrashReport::Text<96>& a_name, DWORD& a_error, Tries& a_tries)
		{
			a_tries = {};
			if (!ready || GetCurrentThreadId() == writer) {
				return Done::kNot;
			}
			// One asked for by Ask may still be on its way to the disk.
			if (WaitForSingleObject(idle, MOST_WAIT) != WAIT_OBJECT_0) {
				return Done::kTimedOut;
			}
			told = nullptr;
			exception = { .ThreadId = GetCurrentThreadId(), .ExceptionPointers = a_info, .ClientPointers = FALSE };
			SetEvent(asked);
			if (WaitForSingleObject(answered, MOST_WAIT) != WAIT_OBJECT_0) {
				return Done::kTimedOut;
			}
			a_name = name;
			a_error = error;
			a_tries = tries;
			const auto how = done;
			SetEvent(idle);
			return how;
		}

		using Told = void (*)(Done a_done, std::string_view a_name, DWORD a_error, const Tries& a_tries);

		// A dump of the game as it is here, which then goes on: returns once the snapshot is taken, and a_told is called on a
		// thread of its own when the file is there or none came of it. False: none is written (not ready, or one is being written
		// or told of).
		bool Ask(DWORD a_code, Told a_told)
		{
			if (!ready || GetCurrentThreadId() == writer || WaitForSingleObject(idle, 0) != WAIT_OBJECT_0) {
				return false;
			}
			if (WaitForSingleObject(allTold, 0) != WAIT_OBJECT_0) {
				SetEvent(idle);
				return false;
			}
			RtlCaptureContext(&context);
			record = { .ExceptionCode = a_code, .ExceptionAddress = reinterpret_cast<void*>(context.Rip) };
			own = { .ExceptionRecord = &record, .ContextRecord = &context };
			told = a_told;
			exception = { .ThreadId = GetCurrentThreadId(), .ExceptionPointers = &own, .ClientPointers = FALSE };
			ResetEvent(taken);
			SetEvent(asked);
			WaitForSingleObject(taken, 30'000);
			return true;
		}

	private:
		static DWORD WINAPI Run(LPVOID a_this)
		{
			auto& self = *static_cast<Writer*>(a_this);
			for (;;) {
				if (WaitForSingleObject(self.asked, INFINITE) != WAIT_OBJECT_0) {
					return 0;
				}
				__try {
					self.WriteNow();
				} __except (EXCEPTION_EXECUTE_HANDLER) {
					self.done = Done::kNot;
					self.error = GetExceptionCode();
				}
				SetEvent(self.taken);  // also where no snapshot came of it
				if (self.told) {
					self.outcome = { self.told, self.done, self.error, self.name, self.tries };
					SetEvent(self.idle);  // a crash from here on gets its dump, whatever the telling waits for
					SetEvent(self.toTell);
				} else {
					SetEvent(self.answered);
				}
			}
		}

		static DWORD WINAPI Tell(LPVOID a_this)
		{
			auto& self = *static_cast<Writer*>(a_this);
			while (WaitForSingleObject(self.toTell, INFINITE) == WAIT_OBJECT_0) {
				self.outcome.tell(self.outcome.done, self.outcome.name.View(), self.outcome.error, self.outcome.tries);
				SetEvent(self.allTold);
			}
			return 0;
		}

		static BOOL CALLBACK OfSnapshot(PVOID, const PMINIDUMP_CALLBACK_INPUT a_input, PMINIDUMP_CALLBACK_OUTPUT a_output)
		{
			if (a_input && a_output && a_input->CallbackType == IsProcessSnapshotCallback) {
				a_output->Status = S_FALSE;  // the handle given is a snapshot's
			}
			return TRUE;
		}

		void WriteNow()
		{
			done = Done::kNot;
			error = 0;
			tries = {};
			begun = GetTickCount64();
			exception.ExceptionPointers = WithRoom(exception.ExceptionPointers);
			Prune(KEEP - 1);
			SYSTEMTIME time{};
			GetLocalTime(&time);
			name.Clear();
			name.Append(HangWatch::HangFileName(time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, ".dmp").substr(HangWatch::FILE_PREFIX.size()));
			CrashReport::Text<96> whole;
			whole.Append(FILE_PREFIX);
			whole.Append(name.View());
			name = whole;
			const std::wstring file = std::wstring{ folder.data() } + std::wstring{ whole.View().begin(), whole.View().end() };
			const std::wstring partial = file + L".tmp";  // as ToRemove knows them

			PROCESS_MEMORY_COUNTERS_EX memory{ .cb = sizeof(memory) };
			GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
			ULARGE_INTEGER free{};
			GetDiskFreeSpaceExW(folder.data(), &free, nullptr, nullptr);
			const bool fits = Fits(free.QuadPart, memory.PrivateUsage);

			HPSS       snapshot = nullptr;
			const auto flags = PSS_CAPTURE_VA_CLONE | PSS_CAPTURE_HANDLES | PSS_CAPTURE_HANDLE_BASIC_INFORMATION | PSS_CAPTURE_THREADS | PSS_CAPTURE_THREAD_CONTEXT |
			                   PSS_CREATE_USE_VM_ALLOCATIONS | PSS_CREATE_RELEASE_SECTION;  // BREAKAWAY_OPTIONAL without BREAKAWAY: error 87
			tries.capture = capture(GetCurrentProcess(), static_cast<PSS_CAPTURE_FLAGS>(flags), CONTEXT_ALL, &snapshot);
			error = tries.capture;
			if (tries.capture == ERROR_SUCCESS) {
				SetEvent(taken);
				TryKinds(static_cast<HANDLE>(snapshot), true, fits, true, partial.c_str(), file.c_str());
				PssFreeSnapshot(GetCurrentProcess(), snapshot);
			}
			if (told || done == Done::kWhole || (done == Done::kSmall && !fits)) {
				return;
			}
			TryKinds(GetCurrentProcess(), false, fits, done == Done::kNot, partial.c_str(), file.c_str());
		}

		// The crash with its registers copied to where there is room behind them. Where the processor's whole state takes 11567 bytes
		// (AMX), Windows Server 2022's writer gave up (0x800706F8) on plain registers that lay nearer than that to their stack's end,
		// and wrote the same dump with the crash not named: it seems to read the whole state's length whatever they hold.
		EXCEPTION_POINTERS* WithRoom(EXCEPTION_POINTERS* a_info)
		{
			__try {
				if (!a_info || !a_info->ContextRecord) {
					return a_info;
				}
				const auto from = reinterpret_cast<const std::byte*>(a_info->ContextRecord);
				const auto into = room.data() + reinterpret_cast<std::uintptr_t>(from) % 64;  // the extended state is aligned to so many
				std::size_t size = sizeof(CONTEXT);
				if ((a_info->ContextRecord->ContextFlags & CONTEXT_XSTATE & ~CONTEXT_AMD64) != 0) {
					// CONTEXT_EX, right behind: where all of it begins, from itself, and how long that is. It goes along as it is.
					std::int32_t  begins = 0;
					std::uint32_t length = 0;
					std::memcpy(&begins, from + sizeof(CONTEXT), sizeof(begins));
					std::memcpy(&length, from + sizeof(CONTEXT) + sizeof(begins), sizeof(length));
					if (begins != -static_cast<std::int32_t>(sizeof(CONTEXT)) || length < sizeof(CONTEXT) || length > room.size() / 2) {
						return a_info;
					}
					size = length;
				}
				std::memcpy(into, from, size);
				roomy = { a_info->ExceptionRecord, reinterpret_cast<CONTEXT*>(into) };
				return &roomy;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return a_info;
			}
		}

		// Each kind in turn until one is written. a_whole, a_small: whether those with the memory, and those without, are tried.
		void TryKinds(HANDLE a_of, bool a_snapshot, bool a_whole, bool a_small, const wchar_t* a_partial, const wchar_t* a_file)
		{
			MINIDUMP_CALLBACK_INFORMATION callback{ .CallbackRoutine = &OfSnapshot };
			bool                          raised = false;
			for (const auto& kind : KINDS) {
				const auto from = GetTickCount64();
				if (!(kind.whole ? a_whole : a_small) || !MayTry(from - begun, kind.whole)) {
					continue;
				}
				const auto out = CreateFileW(a_partial, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (out == INVALID_HANDLE_VALUE) {
					error = done == Done::kNot ? GetLastError() : 0;
					break;
				}
				auto& now = tries.at[tries.count];
				now = { .kind = &kind, .snapshot = a_snapshot };
				now.error = CallWriter(write, a_of, out, kind.type, kind.crash ? &exception : nullptr, a_snapshot ? &callback : nullptr, now.raised);
				now.ms = static_cast<DWORD>(GetTickCount64() - from);
				raised = raised || now.raised;
				++tries.count;
				CloseHandle(out);
				auto failed = now.error;
				if (failed == 0 && !MoveFileExW(a_partial, a_file, MOVEFILE_REPLACE_EXISTING)) {
					failed = GetLastError();
				}
				if (failed == 0) {
					error = 0;
					done = kind.whole ? Done::kWhole : Done::kSmall;
					break;
				}
				DeleteFileW(a_partial);
				error = done == Done::kNot ? failed : 0;  // a small one already there stays
			}
			if (raised && !a_snapshot) {
				Release();
			}
		}

		// A writer that faulted on the process itself left its threads stopped: the crashing one, which waits for us, goes on.
		void Release() const
		{
			if (const auto thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, exception.ThreadId)) {
				for (DWORD left = ResumeThread(thread); left > 1 && left != static_cast<DWORD>(-1); left = ResumeThread(thread)) {}
				CloseHandle(thread);
			}
		}

		void Prune(std::size_t a_keep) const
		{
			std::vector<std::string>    found;
			std::error_code             ec;
			const std::filesystem::path in{ folder.data() };
			for (std::filesystem::directory_iterator it{ in, ec }, end; !ec && it != end; it.increment(ec)) {
				const auto wide = it->path().filename().wstring();
				if (std::ranges::all_of(wide, [](wchar_t c) { return c >= 0x20 && c < 0x7F; })) {
					std::string narrow;
					for (const auto c : wide) {
						narrow.push_back(static_cast<char>(c));
					}
					found.push_back(std::move(narrow));
				}
			}
			for (const auto& old : ToRemove(std::move(found), a_keep)) {
				std::filesystem::remove(in / old, ec);
			}
		}

		std::array<wchar_t, 1024>        folder{};
		WriteFn                          write = nullptr;
		HANDLE                           asked = nullptr;
		HANDLE                           answered = nullptr;
		HANDLE                           idle = nullptr;   // set while no dump is asked for or being written
		HANDLE                           toTell = nullptr;   // outcome is there
		HANDLE                           allTold = nullptr;  // set while nobody is being told
		HANDLE                           taken = nullptr;  // the snapshot of one asked for
		Told                             told = nullptr;   // of one asked for; null: a crash waits for it
		alignas(64) std::array<std::byte, 64 * 1024> room{};  // of WithRoom
		EXCEPTION_POINTERS               roomy{};
		CONTEXT                          context{};
		EXCEPTION_RECORD                 record{};
		EXCEPTION_POINTERS               own{};
		DWORD                            writer = 0;
		bool                             ready = false;
		MINIDUMP_EXCEPTION_INFORMATION exception{};
		Done                             done = Done::kNot;
		DWORD                            error = 0;
		Tries                            tries;
		std::uint64_t                    begun = 0;
		CrashReport::Text<96>            name;
		decltype(&PssCaptureSnapshot)    capture = nullptr;
		struct Outcome
		{
			Told                  tell = nullptr;
			Done                  done = Done::kNot;
			DWORD                 error = 0;
			CrashReport::Text<96> name;
			Tries                 tries;
		} outcome;  // the last asked for, for Tell
	};
}
