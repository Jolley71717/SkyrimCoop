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
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// A crash's dump with the process's memory in it, for test runs only (docs/DESIGN.md, "The memory guard"). Written by the
// mod itself: no setting of Windows, nothing in the registry, nobody else's program. Gigabytes, with everything the game
// held: it stays in its folder on this PC, and no bug report takes it (ReportBundle.h never takes a .dmp).
//
// The crashing thread only wakes a thread made beforehand and waits. That one takes a snapshot of the process and writes
// the dump from it, so no thread of the game is stopped with a lock the writer needs; without a snapshot (too little
// memory left) it writes from the process itself. The crashing thread may itself hold such a lock (a fault inside the
// heap): then the wait ends after MOST_WAIT and the crash goes on without a dump. The report is written before any of it.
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
		kSmall,     // stacks alone: too little room on the disk
		kTimedOut,
	};

	// Whether a dump of a_bytes fits a disk with a_free left.
	[[nodiscard]] constexpr bool Fits(std::uint64_t a_free, std::uint64_t a_bytes) { return a_free >= LEAVE_FREE && a_free - LEAVE_FREE >= a_bytes; }

	// Which of a_names go so that a_keep dumps stay; those half written always do.
	[[nodiscard]] inline std::vector<std::string> ToRemove(std::vector<std::string> a_names, std::size_t a_keep)
	{
		return HangWatch::HangFilesToRemove(std::move(a_names), a_keep, FILE_PREFIX);
	}

	class Writer
	{
	public:
		// At start-up: the folder (made here), Windows' dump writer and the thread. False: no dump will be written.
		bool Prepare(const std::filesystem::path& a_folder)
		{
			std::error_code ec;
			std::filesystem::create_directories(a_folder, ec);
			const auto library = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
			write = library ? reinterpret_cast<decltype(&MiniDumpWriteDump)>(reinterpret_cast<void*>(GetProcAddress(library, "MiniDumpWriteDump"))) : nullptr;
			const auto path = a_folder.wstring() + L"\\";
			if (!write || !std::filesystem::is_directory(a_folder, ec) || path.size() + 64 > folder.size()) {
				return false;
			}
			std::copy(path.begin(), path.end(), folder.begin());
			asked = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			answered = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			idle = CreateEventW(nullptr, FALSE, TRUE, nullptr);
			taken = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			const auto thread = asked && answered && idle && taken ? CreateThread(nullptr, 0, &Run, this, 0, &writer) : nullptr;
			if (!thread) {
				return false;
			}
			CloseHandle(thread);
			Prune(KEEP);
			ready = true;
			return true;
		}

		[[nodiscard]] bool Ready() const { return ready; }

		// On the crashing thread: returns when the dump is written. a_name gets the file's name, a_error Windows' error.
		Done Write(EXCEPTION_POINTERS* a_info, CrashReport::Text<96>& a_name, DWORD& a_error)
		{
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
			const auto how = done;
			SetEvent(idle);
			return how;
		}

		using Told = void (*)(Done a_done, std::string_view a_name, DWORD a_error);

		// A dump of the game as it is here, which then goes on: returns once the snapshot is taken, and a_told is called on the
		// writer's own thread when the file is there. False: none is written (not ready, or one is being written).
		bool Ask(DWORD a_code, Told a_told)
		{
			if (!ready || GetCurrentThreadId() == writer || WaitForSingleObject(idle, 0) != WAIT_OBJECT_0) {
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
				if (const auto tell = self.told) {
					tell(self.done, self.name.View(), self.error);
					SetEvent(self.idle);
				} else {
					SetEvent(self.answered);
				}
			}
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
			const auto type = static_cast<MINIDUMP_TYPE>(fits ? MiniDumpWithPrivateReadWriteMemory | MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithThreadInfo |
			                                                        MiniDumpWithUnloadedModules | MiniDumpWithFullMemoryInfo | MiniDumpIgnoreInaccessibleMemory :
			                                                    MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);

			const auto out = CreateFileW(partial.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (out == INVALID_HANDLE_VALUE) {
				error = GetLastError();
				return;
			}
			HPSS       snapshot = nullptr;
			const auto flags = PSS_CAPTURE_VA_CLONE | PSS_CAPTURE_HANDLES | PSS_CAPTURE_HANDLE_BASIC_INFORMATION | PSS_CAPTURE_THREADS | PSS_CAPTURE_THREAD_CONTEXT |
			                   PSS_CREATE_BREAKAWAY_OPTIONAL | PSS_CREATE_USE_VM_ALLOCATIONS | PSS_CREATE_RELEASE_SECTION;
			const bool snapped = PssCaptureSnapshot(GetCurrentProcess(), static_cast<PSS_CAPTURE_FLAGS>(flags), CONTEXT_ALL, &snapshot) == ERROR_SUCCESS;
			if (snapped) {
				SetEvent(taken);
			}
			MINIDUMP_CALLBACK_INFORMATION callback{ .CallbackRoutine = &OfSnapshot };
			auto written = snapped && write(static_cast<HANDLE>(snapshot), GetCurrentProcessId(), out, type, &exception, nullptr, &callback);
			if (snapped) {
				PssFreeSnapshot(GetCurrentProcess(), snapshot);
			}
			if (!written) {
				SetFilePointer(out, 0, nullptr, FILE_BEGIN);
				SetEndOfFile(out);
				written = write(GetCurrentProcess(), GetCurrentProcessId(), out, type, &exception, nullptr, nullptr);
				error = written ? 0 : GetLastError();
			}
			CloseHandle(out);
			if (!written) {
				DeleteFileW(partial.c_str());
				return;
			}
			if (!MoveFileExW(partial.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
				error = GetLastError();
				return;
			}
			done = fits ? Done::kWhole : Done::kSmall;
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
		decltype(&MiniDumpWriteDump)     write = nullptr;
		HANDLE                           asked = nullptr;
		HANDLE                           answered = nullptr;
		HANDLE                           idle = nullptr;   // set while no dump is asked for or being written
		HANDLE                           taken = nullptr;  // the snapshot of one asked for
		Told                             told = nullptr;   // of one asked for; null: a crash waits for it
		CONTEXT                          context{};
		EXCEPTION_RECORD                 record{};
		EXCEPTION_POINTERS               own{};
		DWORD                            writer = 0;
		bool                             ready = false;
		MINIDUMP_EXCEPTION_INFORMATION exception{};
		Done                             done = Done::kNot;
		DWORD                            error = 0;
		CrashReport::Text<96>            name;
	};
}
