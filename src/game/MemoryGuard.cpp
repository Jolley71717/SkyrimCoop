#include "game/MemoryGuard.h"

#include "ActionLog.h"
#include "CrashDump.h"
#include "Log.h"
#include "PoolGuard.h"
#include "game/EntryHook.h"

#include <array>
#include <charconv>
#include <cstring>
#include <format>
#include <fstream>

namespace MemoryGuard
{
	namespace
	{
		using PoolRules::Mode;

		constinit PoolGuard::Guard guard;
		constinit CrashDump::Writer dump;

		std::atomic<bool>          in{ false };
		Mode                       wanted = Mode::kOff;
		bool                       testRun = false;
		std::string                whyNot;
		PoolGuard::AllocFn         originalGrow = nullptr;   // takes a new page when none has a free block (+CEA590)
		PoolGuard::AllocFn         originalPlain = nullptr;  // does not (+CEA5A0)
		PoolGuard::FreeFn          originalFree = nullptr;   // +CEA5B0
		using MineFn = bool (*)(void*, const void*);
		using SizeFn = std::uint16_t (*)(void*, const void*);
		MineFn originalMine = nullptr;  // +CEA520
		SizeFn originalSize = nullptr;  // +CEA3F0

		std::array<wchar_t, 1024>  reportPath{};  // of this launch's findings; empty: the log alone
		std::atomic<std::uint32_t> said{ 0 };
		constexpr std::uint32_t    SAID_WHOLE = 20;  // findings written out; the rest are counted and named
		std::atomic<std::uint32_t> mainThread{ 0 };
		CrashReport::Text<4096>    crashText;

		void* Grow(void* a_pool, std::size_t a_size, std::uint32_t a_align) { return guard.Alloc(a_pool, a_size, a_align, originalGrow, _AddressOfReturnAddress()); }
		void* Plain(void* a_pool, std::size_t a_size, std::uint32_t a_align) { return guard.Alloc(a_pool, a_size, a_align, originalPlain, _AddressOfReturnAddress()); }
		void  Free(void* a_pool, void** a_block) { guard.Free(a_pool, a_block, originalFree, _AddressOfReturnAddress()); }
		bool  MineEntry(void* a_pool, const void* a_block) { return guard.InPages(a_block) || originalMine(a_pool, a_block); }
		std::uint16_t Size(void* a_pool, const void* a_block)
		{
			return guard.InPages(a_block) ? static_cast<std::uint16_t>(guard.PageSize()) : originalSize(a_pool, a_block);
		}

		std::uint32_t Now() { return guard.Milliseconds(); }
		std::uint32_t Thread() { return ::GetCurrentThreadId(); }

		// To the end of the file at a_path, by system calls only.
		void Append(const wchar_t* a_path, std::string_view a_text)
		{
			const auto file = ::CreateFileW(a_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file != INVALID_HANDLE_VALUE) {
				DWORD written = 0;
				::WriteFile(file, a_text.data(), static_cast<DWORD>(a_text.size()), &written, nullptr);
				::CloseHandle(file);
			}
		}

		template <std::size_t N, class Write>
		void WriteActions(const ActionLog::Ring<N>& a_ring, std::string_view a_title, std::size_t a_most, Write&& a_write)
		{
			const auto now = Now();
			a_write(a_title);
			a_ring.Last(a_most, [&](const ActionLog::Entry& a_entry) {
				CrashReport::Text<256> line;
				ActionLog::Append(line, a_entry, now);
				a_write(line.View());
			});
		}

		// Every finding is an error, planted ones too: a planted one is there to see the run turn red.
		void OnFound(const PoolGuard::Report& a_report)
		{
			const auto number = said.fetch_add(1) + 1;
			if (number > SAID_WHOLE) {
				if (number <= SAID_WHOLE * 10) {
					logs::error("Memory guard: finding {}: {} ({} bytes at {:#x}); only the first {} are written out", number, PoolRules::Name(a_report.what), a_report.seen.size,
						a_report.seen.block, SAID_WHOLE);
				}
				return;
			}
			CrashReport::Text<4096> text;
			PoolGuard::AppendReport(text, a_report);
			// Line by line: the lanes look for a red line by its start (tools/fastlane/soak-rules.ps1).
			auto rest = text.View();
			bool first = true;
			while (!rest.empty()) {
				const auto end = rest.find('\n');
				const auto line = rest.substr(0, end);
				if (first) {
					logs::error("Memory guard: finding {}, on thread {}: {}", number, a_report.thread, line);
				} else {
					logs::error("Memory guard: {}", line);
				}
				first = false;
				rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
			}
			if (reportPath[0] != L'\0') {
				const auto write = [](std::string_view a_text) { Append(reportPath.data(), a_text); };
				write(std::format("Finding {}, {} ms after the guard went in, on thread {}: ", number, a_report.at, a_report.thread));
				write(text.View());
				write("\n");
				WriteActions(ActionLog::actions, "The mod's last actions, newest last:\n", 400, write);
				WriteActions(ActionLog::often, "Of what it does many times a second:\n", 100, write);
				write("\n");
			}
			Log::Flush();
		}

		template <std::size_t N>
		bool Starts(std::uintptr_t a_at, const std::array<std::uint8_t, N>& a_code)
		{
			return std::memcmp(reinterpret_cast<const void*>(a_at), a_code.data(), N) == 0;
		}

		// The function's table and code as they were read; a_table is +1A22910. Empty: they are.
		std::string Differs(std::uintptr_t a_table)
		{
			const auto image = REL::Module::get().base();
			const auto slot = [&](std::size_t a_index) { return reinterpret_cast<const std::uintptr_t*>(a_table)[a_index]; };
			constexpr std::array<std::pair<std::size_t, std::uintptr_t>, 5> SLOTS{ { { 1, 0xCEA3F0 }, { 3, 0xCEA710 }, { 4, 0xCEA590 }, { 5, 0xCEA5B0 }, { 6, 0xCEA5A0 } } };
			for (const auto& [index, offset] : SLOTS) {
				if (slot(index) != image + offset) {
					return std::format("function {} of the pool is not the game's own (another plugin has it?)", index);
				}
			}
			constexpr std::array<std::uint8_t, 16> ALLOC{ 0x48, 0x89, 0x6C, 0x24, 0x18, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x41, 0x8B, 0xC0, 0x48, 0x8B, 0xF1 };
			constexpr std::array<std::uint8_t, 16> FREE{ 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57 };
			constexpr std::array<std::uint8_t, 3>  GROW{ 0x41, 0xB1, 0x01 };
			constexpr std::array<std::uint8_t, 3>  PLAIN{ 0x45, 0x33, 0xC9 };
			if (!Starts(image + 0xCEA730, ALLOC) || !Starts(slot(5), FREE) || !Starts(slot(4), GROW) || !Starts(slot(6), PLAIN)) {
				return "the pool's functions do not start as they should (changed by another plugin?)";
			}
			return {};
		}

		void Swap(std::uintptr_t a_table, std::size_t a_index, std::uintptr_t a_ours) { REL::safe_write(a_table + a_index * sizeof(void*), a_ours); }

		// Empty: the guard is in.
		std::string PutIn(Mode a_mode, std::uint32_t a_pageSize, bool a_testedGame)
		{
			if (!a_testedGame) {
				return "it is for 1.7.104 only";
			}
			const auto table = REL::Module::get().base() + 0x1A22910;
			if (auto why = Differs(table); !why.empty()) {
				return why;
			}
			if (!guard.Start(a_mode, a_pageSize, &OnFound, mainThread)) {
				return "Windows gave no memory for it";
			}
			const auto slot = [&](std::size_t a_index) { return reinterpret_cast<const std::uintptr_t*>(table)[a_index]; };
			originalGrow = reinterpret_cast<PoolGuard::AllocFn>(slot(4));
			originalFree = reinterpret_cast<PoolGuard::FreeFn>(slot(5));
			originalPlain = reinterpret_cast<PoolGuard::AllocFn>(slot(6));
			if (a_mode == Mode::kPage) {
				originalSize = reinterpret_cast<SizeFn>(slot(1));
				// The memory manager asks this whose a block is, not by the table (+CDDB50, +CDE4A0, +CDE6A0): cmp rdx, [rcx+1238h].
				constexpr std::array<std::uint8_t, 7> MINE{ 0x48, 0x3B, 0x91, 0x38, 0x12, 0x00, 0x00 };
				if (!EntryHook::Hook<MineFn>(REL::Module::get().base() + 0xCEA520, MINE, &MineEntry, originalMine, "Memory guard", "pool's look whether a block is its own",
						"no block gets a page of its own")) {
					return "the pool's look whether a block is its own does not start as it should";
				}
				Swap(table, 1, reinterpret_cast<std::uintptr_t>(&Size));
				Swap(table, 3, reinterpret_cast<std::uintptr_t>(&MineEntry));
			}
			// The free first: a block made through the guard always meets it, one from before is simply not known.
			Swap(table, 5, reinterpret_cast<std::uintptr_t>(&Free));
			Swap(table, 6, reinterpret_cast<std::uintptr_t>(&Plain));
			Swap(table, 4, reinterpret_cast<std::uintptr_t>(&Grow));
			return {};
		}

		void PrepareFiles()
		{
			const auto& log = Log::Path();
			if (log.empty()) {
				logs::warn("Memory guard: no Documents folder, so no crash dump and no report file");
				return;
			}
			const auto folder = log.parent_path() / "SkyrimCoop-dumps";
			if (dump.Prepare(folder)) {
				logs::info("Crash dump: a crash writes the game's memory to SkyrimCoop-dumps, next to this log (gigabytes; the newest {} are kept, and none leaves this PC)", CrashDump::KEEP);
			} else {
				logs::warn("Crash dump: could not be made ready (error 0x{:x}); a crash leaves the report alone", ::GetLastError());
			}
			constexpr std::string_view PREFIX = "SkyrimCoop-guard-";
			SYSTEMTIME                 time{};
			::GetLocalTime(&time);
			const auto name = std::format("{}{:04}-{:02}-{:02}_{:02}-{:02}-{:02}.txt", PREFIX, time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
			const auto path = (folder / name).wstring();
			if (path.size() < reportPath.size()) {
				std::copy(path.begin(), path.end(), reportPath.begin());
			}
			std::vector<std::string> names;
			std::error_code          ec;
			for (std::filesystem::directory_iterator it{ folder, ec }, end; !ec && it != end; it.increment(ec)) {
				if (const auto wide = it->path().filename().wstring(); std::ranges::all_of(wide, [](wchar_t c) { return c < 0x7F; })) {
					names.push_back(it->path().filename().string());
				}
			}
			for (const auto& old : HangWatch::HangFilesToRemove(std::move(names), 10, PREFIX)) {
				std::filesystem::remove(folder / old, ec);
			}
		}

		// --- the planted faults (`memguard plant ...`), each in a function of its own that the report must name ---

		constexpr std::size_t PLANT_SIZE = 176;
		// Counted after a plant's last call: a call that ends a function is made a jump, and the function is on no stack then.
		volatile std::uint32_t planted = 0;

		__declspec(noinline) void PlantTwice()
		{
			const auto block = RE::malloc(PLANT_SIZE);
			RE::free(block);
			RE::free(block);  // the planted fault
			planted = planted + 1;
		}

		__declspec(noinline) void PlantWrong()
		{
			const auto block = static_cast<std::uint8_t*>(RE::malloc(PLANT_SIZE));
			RE::free(block + 16);  // the planted fault
			RE::free(block);
			planted = planted + 1;
		}

		__declspec(noinline) void PlantWrite()
		{
			const auto block = static_cast<volatile std::uint64_t*>(RE::malloc(PLANT_SIZE));
			RE::free(const_cast<std::uint64_t*>(block));
			block[4] = 0x5AFE;  // the planted fault; with a page of its own the game crashes here
			// Enough of the size freed after it for the block to be looked at now.
			for (std::uint32_t i = 0; i <= PoolGuard::HOLD / PLANT_SIZE; ++i) {
				RE::free(RE::malloc(PLANT_SIZE));
			}
			planted = planted + 1;
		}
	}

	void Install(bool a_testRun, Mode a_wanted, std::uint32_t a_pageSize, bool a_testedGame)
	{
		if (!a_testRun) {
			logs::info("Memory guard: off (it is for test runs)");
			return;
		}
		testRun = true;
		wanted = a_wanted;
		mainThread = ::GetCurrentThreadId();
		ActionLog::clock = &Now;
		ActionLog::thread = &Thread;
		PrepareFiles();
		if (a_wanted == Mode::kOff) {
			logs::info("Memory guard: off (sMemoryGuard)");
		} else if (whyNot = PutIn(a_wanted, a_pageSize, a_testedGame); whyNot.empty()) {
			in = true;
			logs::info("Memory guard: in, mode {}{}: every block of the game's small-block pool is watched, and what it finds is an error here", PoolRules::Name(a_wanted),
				a_wanted == Mode::kPage ? std::format(", {} bytes each on a page of their own", a_pageSize) : ""s);
		} else {
			logs::warn("Memory guard: wanted (mode {}) and NOT in: {}. A test run that wanted it is not to be judged", PoolRules::Name(a_wanted), whyNot);
		}
		ActionLog::on = true;
	}

	void OnDataReady()
	{
		if (!in) {
			return;
		}
		const auto count = guard.Count();
		if (count.made == 0) {
			logs::warn("Memory guard: in, but it has seen no block made: the game does not use its pool here (another plugin's allocator?). A test run that wanted it is not to be judged");
			return;
		}
		logs::info("Memory guard: {} blocks made and {} freed so far, {} of them from before it, in {:.1f} s of its own work; {} different callers", count.made, count.freed, count.unknown,
			count.seconds, count.stacks);
	}

	void AtCrash(_EXCEPTION_POINTERS* a_info, void (*a_write)(std::string_view))
	{
		if (!testRun || !a_info) {
			return;
		}
		const auto& record = *a_info->ExceptionRecord;
		const auto& c = *a_info->ContextRecord;
		const auto  now = Now();
		a_write(in ? "The memory guard was in, mode " : "The memory guard was not in; wanted: ");
		a_write(PoolRules::Name(wanted));
		a_write(".\n");
		if (in) {
			const std::pair<std::string_view, std::uint64_t> values[] = {
				{ "the address it was refused", record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2 ? record.ExceptionInformation[1] : 0 },
				{ "rax", c.Rax }, { "rbx", c.Rbx }, { "rcx", c.Rcx }, { "rdx", c.Rdx }, { "rsi", c.Rsi }, { "rdi", c.Rdi }, { "rbp", c.Rbp }, { "r8", c.R8 }, { "r9", c.R9 },
				{ "r10", c.R10 }, { "r11", c.R11 }, { "r12", c.R12 }, { "r13", c.R13 }, { "r14", c.R14 }, { "r15", c.R15 },
			};
			for (const auto& [name, value] : values) {
				crashText.Clear();
				if (PoolRules::IsMark(value)) {
					crashText.Append(name);
					crashText.Append(" is the guard's mark: read out of a block that had been freed\n");
				} else if (const auto seen = guard.About(value)) {
					crashText.Append(name);
					crashText.Append(" is ");
					crashText.AppendDec(seen->offset);
					crashText.Append(" bytes into a block of the pool: ");
					PoolGuard::AppendSeen(crashText, *seen, now);
					crashText.Append("\n");
				}
				a_write(crashText.View());
			}
		}
		WriteActions(ActionLog::actions, "The mod's last actions, newest last:\n", 400, a_write);
		WriteActions(ActionLog::often, "Of what it does many times a second:\n", 100, a_write);

		CrashReport::Text<96> name;
		DWORD                 error = 0;
		const auto            done = dump.Write(a_info, name, error);
		crashText.Clear();
		switch (done) {
		case CrashDump::Done::kWhole:
			crashText.Append("The dump with the memory in it: SkyrimCoop-dumps, ");
			crashText.Append(name.View());
			break;
		case CrashDump::Done::kSmall:
			crashText.Append("The disk has too little room for a dump with the memory in it; one of the stacks alone: SkyrimCoop-dumps, ");
			crashText.Append(name.View());
			break;
		case CrashDump::Done::kTimedOut:
			crashText.Append("No dump: it did not come to its end in time");
			break;
		default:
			crashText.Append("No dump: error ");
			crashText.AppendHex(error);
			break;
		}
		crashText.Append("\n");
		a_write(crashText.View());
	}

	std::string Command(std::string_view a_args)
	{
		if (a_args.empty()) {
			const auto count = guard.Count();
			return std::format("wanted={} in={} seen={} found={} made={} freed={} unknown={} stacks={} slowstacks={} pages={} nopage={} own_s={:.3f} main_s={:.3f} up_ms={} actions={}{}",
				PoolRules::Name(wanted), in ? 1 : 0, count.made != 0 ? 1 : 0, count.found, count.made, count.freed, count.unknown, count.stacks, count.slowStacks, count.pages, count.noPage,
				count.seconds, count.mainSeconds, in ? Now() : 0, ActionLog::actions.Count(), whyNot.empty() ? "" : " why=" + whyNot);
		}
		if (!in) {
			return "error: the memory guard is not in";
		}
		const auto before = guard.Count().found;
		if (a_args == "plant twice") {
			PlantTwice();
		} else if (a_args == "plant wrong") {
			PlantWrong();
		} else if (a_args == "plant write") {
			PlantWrite();
		} else {
			return "error: memguard [plant twice | plant wrong | plant write]";
		}
		return std::format("ok: planted, found={}", guard.Count().found - before);
	}
}
