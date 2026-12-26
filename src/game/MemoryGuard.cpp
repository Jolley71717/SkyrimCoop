#include "game/MemoryGuard.h"

#include "ActionLog.h"
#include "CrashDump.h"
#include "GuardBlame.h"
#include "HeapGuard.h"
#include "Log.h"
#include "PoolGuard.h"
#include "RefWatch.h"
#include "game/EntryHook.h"
#include "game/GameThread.h"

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
		constinit StackDepot::Depot depot;  // the callers that the heaps' and the references' records name
		constinit HeapGuard::Guard  heaps;
		auto&                       refs = *new RefWatch::Watch;  // never ended: the game's threads outlive the plugin's end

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
		std::array<HeapGuard::AllocFn, 3> originalHeap{};      // three ways into one function (+CEC380): slots 4, 6 and 8
		HeapGuard::FreeFn                 originalHeapFree = nullptr;  // +CE8530
		using MadeFn = void* (*)(void*);
		using EndedFn = void (*)(void*);
		using DeletedFn = void* (*)(void*, std::uint64_t);
		using ListedFn = std::uint64_t (*)(std::uintptr_t, std::uintptr_t*);
		MadeFn    originalMade = nullptr;     // the start of every reference (+2DD7D0)
		EndedFn   originalEnded = nullptr;    // the end of every kind made of it (+2DD6E0)
		DeletedFn originalDeleted = nullptr;  // the end of a plain one (+2F90E0)
		ListedFn  originalListed = nullptr;   // into a cell's list (+2DC2D0)
		SizeFn originalSize = nullptr;  // +CEA3F0

		std::array<wchar_t, 1024>  reportPath{};  // of this launch's findings; empty: the log alone
		std::atomic<std::uint32_t> said{ 0 };
		std::atomic<std::uint32_t> saidAfter{ 0 };  // of what came of a finding
		constexpr std::uint32_t    SAID_WHOLE = 20;  // written out of each of the two; the rest are named
		constexpr std::uint32_t    SAID_AT_ALL = 200;  // and those after these only counted
		std::atomic<std::uint32_t> mainThread{ 0 };
		CrashReport::Text<8192>    crashText;
		std::atomic<bool>          dumpAsked{ false };
		std::atomic<bool>          closing{ false };   // the game's quit has begun
		GuardBlame::Book&          others = *new GuardBlame::Book;  // other plugins' own; never ended, as refs
		std::atomic<std::uint64_t> released{ 0 };       // ... of these, those told by the shape of the write (GuardBlame::Verdict)
		std::atomic<bool>          planting{ false };  // a planted fault asks for no dump: it would push out a real one

		void* Grow(void* a_pool, std::size_t a_size, std::uint32_t a_align) { return guard.Alloc(a_pool, a_size, a_align, originalGrow, _AddressOfReturnAddress()); }
		void* Plain(void* a_pool, std::size_t a_size, std::uint32_t a_align) { return guard.Alloc(a_pool, a_size, a_align, originalPlain, _AddressOfReturnAddress()); }
		void  Free(void* a_pool, void** a_block) { guard.Free(a_pool, a_block, originalFree, _AddressOfReturnAddress()); }
		bool  MineEntry(void* a_pool, const void* a_block) { return guard.InPages(a_block) || originalMine(a_pool, a_block); }
		std::uint16_t Size(void* a_pool, const void* a_block)
		{
			return guard.InPages(a_block) ? static_cast<std::uint16_t>(guard.PageSize()) : originalSize(a_pool, a_block);
		}

		// The main thread's time in the heaps' and the references' part, one call in SAMPLE of it. The heaps' own work is in it, so
		// it is more than the guard costs, never less. The pool's part times itself (PoolGuard.h).
		std::atomic<std::uint64_t> widerTicks{ 0 };
		struct Cost
		{
			static constexpr std::uint32_t SAMPLE = 16;

			Cost()
			{
				static std::uint32_t calls = 0;  // the main thread's alone
				if (::GetCurrentThreadId() == mainThread && ++calls % SAMPLE == 0) {
					from = Clock();
				}
			}
			~Cost()
			{
				if (from != 0) {
					widerTicks.fetch_add(static_cast<std::uint64_t>(Clock() - from) * SAMPLE, std::memory_order_relaxed);
				}
			}
			Cost(const Cost&) = delete;
			Cost& operator=(const Cost&) = delete;

			static LONGLONG Clock()
			{
				LARGE_INTEGER now{};
				::QueryPerformanceCounter(&now);
				return now.QuadPart;
			}

			LONGLONG from = 0;
		};
		double WiderSeconds()
		{
			LARGE_INTEGER frequency{};
			::QueryPerformanceFrequency(&frequency);
			return static_cast<double>(widerTicks.load()) / static_cast<double>(frequency.QuadPart);
		}

		template <std::size_t WAY>
		void* HeapAlloc(void* a_heap, std::size_t a_size, std::uint32_t a_align)
		{
			const Cost cost;
			return heaps.Alloc(a_heap, a_size, a_align, originalHeap[WAY], _AddressOfReturnAddress());
		}
		void HeapFree(void* a_heap, void* a_block, std::uint64_t a_3)
		{
			const Cost cost;
			heaps.Free(a_heap, a_block, a_3, originalHeapFree, _AddressOfReturnAddress());
		}

		// --- whole references ---

		template <class T>
		T Read(std::uintptr_t a_at)
		{
			return *reinterpret_cast<const volatile T*>(a_at);
		}

		constexpr std::uintptr_t CELL_TABLE = 0x18240C8;  // a cell's functions: what an address must begin with to be one
		constexpr std::uintptr_t CELL_LIST = 0x90;        // in a cell (+2D6F80); its capacity, end mark and pairs at +4, +10 and +20

		// Does a cell's list hold the address? With no lock, as the cell's is the game's to take; read again if it moved meanwhile.
		bool CellHolds(std::uintptr_t a_cell, std::uintptr_t a_reference)
		{
			const auto image = REL::Module::get().base();
			__try {
				for (int tries = 0; tries < 3; ++tries) {
					if (Read<std::uintptr_t>(a_cell) != image + CELL_TABLE) {
						return false;  // the cell is gone
					}
					const auto            list = a_cell + CELL_LIST;
					const RefRules::List view{ Read<std::uint32_t>(list + 0x04), Read<std::uintptr_t>(list + 0x10), Read<const std::uintptr_t*>(list + 0x20) };
					std::uint32_t         hash = 0;
					reinterpret_cast<void (*)(std::uint32_t*, std::uintptr_t)>(image + 0xCE25F0)(&hash, a_reference);
					const bool held = RefRules::Holds(view, a_reference, hash);
					if (Read<const std::uintptr_t*>(list + 0x20) == view.pairs && Read<std::uint32_t>(list + 0x04) == view.capacity) {
						return held;
					}
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {
			}
			return false;
		}

		// The table of handles (+21A4280): 16 bytes each, 1 << 26 of the first four: in use; at +8 what it leads to.
		bool HandleLeads(std::uint32_t a_index, std::uintptr_t a_reference)
		{
			const auto entry = REL::Module::get().base() + 0x21A4280 + std::uintptr_t{ a_index } * 16;
			return (Read<std::uint32_t>(entry) >> 26 & 1) != 0 && Read<std::uintptr_t>(entry + 8) == a_reference + 0x20;
		}

		// Whether one of the four lists of actors the game runs (*(+219E570), at +30, +48, +60 and +78) has the handle.
		bool Active(std::uint32_t a_index)
		{
			__try {
				const auto lists = Read<std::uintptr_t>(REL::Module::get().base() + 0x219E570);
				for (std::uintptr_t at = 0x30; lists != 0 && at <= 0x78; at += 0x18) {
					const auto handles = Read<const std::uint32_t*>(lists + at);
					const auto count = Read<std::uint32_t>(lists + at + 0x10);
					for (std::uint32_t i = 0; handles && i < count && i < 0x10000; ++i) {
						if ((handles[i] & 0xFFFFF) == a_index) {
							return true;
						}
					}
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {
			}
			return false;
		}

		void* Made(void* a_reference)
		{
			{
				const Cost cost;
				refs.Made(reinterpret_cast<std::uintptr_t>(a_reference), _AddressOfReturnAddress());
			}
			return originalMade(a_reference);
		}

		// a_end: the game's own end of it.
		template <class End>
		void Ended(void* a_reference, const void* a_from, End&& a_end)
		{
			const auto at = reinterpret_cast<std::uintptr_t>(a_reference);
			const auto bits = Read<std::uint32_t>(at + 0x28);  // the count in ten of them, whether it has a handle, which one
			{
				const Cost cost;
				if (!refs.Ends(at, Read<std::uint32_t>(at + 0x14), Read<std::uint8_t>(at + 0x1A), bits & 0x3FF, a_from)) {
					return;
				}
			}
			a_end();
			if ((bits >> 10 & 1) != 0 && HandleLeads(bits >> 11 & 0xFFFFF, at)) {
				if (Active(bits >> 11 & 0xFFFFF)) {
					logs::error("Memory guard: the handle {:X} of the next finding is in the active actors' list", bits >> 11 & 0xFFFFF);
				}
				refs.HandleLeft(at, a_from);
			}
		}
		void  EndedAny(void* a_reference) { Ended(a_reference, _AddressOfReturnAddress(), [&] { originalEnded(a_reference); }); }
		void* EndedPlain(void* a_reference, std::uint64_t a_flags)
		{
			Ended(a_reference, _AddressOfReturnAddress(), [&] { originalDeleted(a_reference, a_flags); });
			return a_reference;
		}

		std::uint64_t Listed(std::uintptr_t a_list, std::uintptr_t* a_reference)
		{
			const auto at = *a_reference;
			bool       held = false;
			if (at) {
				const Cost cost;
				held = CellHolds(a_list - CELL_LIST, at);
			}
			const auto result = originalListed(a_list, a_reference);
			if (at) {
				const Cost cost;
				refs.Listed(a_list - CELL_LIST, at, Read<std::uint32_t>(at + 0x14), Read<std::uint8_t>(at + 0x1A), held);
			}
			return result;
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

		template <std::size_t N>
		void AppendActionsOn(CrashReport::Text<N>& a_text, const RefWatch::Life& a_life)
		{
			RefWatch::AppendActionsOn(a_text, a_life, Now(), ActionLog::often, ActionLog::actions);
		}

		void DumpTold(CrashDump::Done a_done, std::string_view a_name, DWORD a_error, const CrashDump::Tries& a_tries)
		{
			if (a_done == CrashDump::Done::kWhole || a_done == CrashDump::Done::kSmall) {
				logs::info("Memory guard: the dump of the first finding is written: SkyrimCoop-dumps, {}{}", a_name,
					a_done != CrashDump::Done::kSmall ? "" : a_tries.Memory() ? " (the stacks alone: the memory could not be written)" : " (the stacks alone: too little room on the disk)");
			} else {
				logs::warn("Memory guard: no dump of the first finding: error {:#x}", a_error);
			}
			if (!a_tries.FirstWorked()) {
				CrashReport::Text<1600> tries;
				CrashDump::AppendTries(tries, a_tries);
				logs::info("Memory guard: that dump was tried so: {}", tries.View());
			}
			Log::Flush();
		}

		// The game as it is at the first real finding of a launch, which then goes on.
		void AskForDump()
		{
			if (!planting && !dumpAsked.exchange(true)) {
				if (dump.Ask(0xE0534347, &DumpTold)) {
					logs::info("Memory guard: a dump of the game as it is at this finding is being written");
				} else {
					logs::warn("Memory guard: no dump could be asked for at this finding");
				}
			}
		}

		// A report line by line into the log: the lanes look for a red line by its start (tools/fastlane/soak-rules.ps1). And whole
		// into this launch's file, with the last actions.
		void WriteOut(spdlog::level::level_enum a_level, std::string_view a_first, std::string_view a_inFile, std::string_view a_text)
		{
			auto start = a_first;
			for (auto rest = a_text; !rest.empty();) {
				const auto end = rest.find('\n');
				spdlog::log(a_level, "{}{}", start, rest.substr(0, end));
				start = "Memory guard: ";
				rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
			}
			if (reportPath[0] != L'\0') {
				const auto write = [](std::string_view a_piece) { Append(reportPath.data(), a_piece); };
				write(a_inFile);
				write(a_text);
				write("\n");
				WriteActions(ActionLog::actions, "The mod's last actions, newest last:\n", 400, write);
				WriteActions(ActionLog::often, "Of what it does many times a second:\n", 100, write);
				write("\n");
			}
		}

		// Every finding is an error, planted ones too: a planted one is there to see the run turn red. a_append writes it.
		template <class Fn>
		void Say(std::uint32_t a_thread, std::uint32_t a_at, std::string_view a_name, std::uintptr_t a_where, bool a_follows, Fn&& a_append)
		{
			const auto             number = (a_follows ? saidAfter : said).fetch_add(1) + 1;
			const std::string_view kind = a_follows ? "Memory guard: what came of a finding, " : "Memory guard: finding ";
			if (number > SAID_WHOLE) {
				if (number <= SAID_AT_ALL) {
					logs::error("{}{}: {} (at {:#x}); only the first {} are written out", kind, number, a_name, a_where, SAID_WHOLE);
				}
				if (number == SAID_AT_ALL) {
					logs::error("Memory guard: {} are named here; more are only counted, and the command memguard says how many", SAID_AT_ALL);
				}
				return;
			}
			CrashReport::Text<8192> text;
			a_append(text);
			WriteOut(spdlog::level::err, std::format("{}{}, on thread {}: ", kind, number, a_thread),
				std::format("{}{}, {} ms after the guard went in, on thread {}: ", a_follows ? "What came of a finding, " : "Finding ", number, a_at, a_thread), text.View());
			AskForDump();
			Log::Flush();
		}

		// Another plugin's own: said, and no error. No dump is asked for: it would be the launch's only one.
		void SayOther(const PoolGuard::Report& a_report, const GuardBlame::Verdict& a_verdict)
		{
			const auto module = a_verdict.module;
			const auto number = others.Add(module);
			const auto shaped = released += a_verdict.released ? 1 : 0;
			if (number <= GuardBlame::Book::WHOLE) {
				CrashReport::Text<8192> text;
				PoolGuard::AppendReport(text, a_report);
				const auto what = std::format("another plugin's own, {}, {}: {}, who wrote is not known: ", module, number,
					a_verdict.released ? "its own count, released once more after the free" : "found as the game closed");
				WriteOut(spdlog::level::warn, "Memory guard: " + what, std::format("{} ms after the guard went in, {}", a_report.at, what), text.View());
			} else if (GuardBlame::Book::Counted(number)) {
				logs::warn("Memory guard: another plugin's own, {}: {} by now, of which the first {} are written out; of all plugins {} are a count released once too often", module, number, GuardBlame::Book::WHOLE, shaped);
			}
			Log::Flush();
		}

		// The modules of a stack's callers, their names kept here.
		struct Callers
		{
			explicit Callers(const StackDepot::Stack& a_stack) :
				stack(a_stack), count(a_stack.count)
			{
				for (std::uint32_t i = 0; i < count; ++i) {
					modules[i] = PoolGuard::NameOf(a_stack.at[i], names[i]).module;
				}
			}
			Callers(const Callers&) = delete;
			Callers& operator=(const Callers&) = delete;

			[[nodiscard]] std::span<const std::string_view> All() const { return { modules.data(), count }; }
			// Whether the nearest one outside the game is a file of SKSE's plugins folder.
			[[nodiscard]] bool OfPlugins(std::string_view a_game) const
			{
				const auto               at = GuardBlame::NearestAt(All(), a_game);
				MEMORY_BASIC_INFORMATION info{};
				wchar_t                  path[1024];
				if (!at || ::VirtualQuery(reinterpret_cast<void*>(stack.at[*at]), &info, sizeof(info)) != sizeof(info)) {
					return false;
				}
				const auto length = ::GetMappedFileNameW(::GetCurrentProcess(), info.AllocationBase, path, static_cast<DWORD>(std::size(path)));
				return length != 0 && length < std::size(path) - 1 && GuardBlame::OfPlugins({ path, length });
			}

			const StackDepot::Stack&                               stack;
			std::uint32_t                                          count;
			std::array<std::array<char, 64>, StackDepot::FRAMES> names{};
			std::array<std::string_view, StackDepot::FRAMES>     modules{};
		};

		bool IsOther(const PoolGuard::Report& a_report)
		{
			if (a_report.what != PoolRules::Finding::kWrittenAfterFree || !(closing || a_report.released)) {
				return false;  // as GuardBlame says, and no names are looked up
			}
			const Callers        made{ a_report.seen.made };
			const Callers        freed{ a_report.seen.freed };
			std::array<char, 64> game{};
			std::array<char, 64> ours{};
			const auto           gameName = PoolGuard::NameOf(REL::Module::get().base() + 0x1000, game).module;
			const auto           verdict = GuardBlame::Other({ .what = a_report.what,
																.closing = closing,
																.released = a_report.released,
																.plugins = made.OfPlugins(gameName) && freed.OfPlugins(gameName),
																.reference = refs.AboutNow(a_report.seen.block).has_value(),
																.madeThread = a_report.seen.madeThread,
																.freedThread = a_report.seen.freedThread,
																.made = made.All(),
																.freed = freed.All() },
				gameName, PoolGuard::NameOf(reinterpret_cast<std::uintptr_t>(&SayOther), ours).module);
			if (verdict) {
				SayOther(a_report, *verdict);
			}
			return verdict.has_value();
		}

		// A block's: of the pool and of the heaps. If a reference lies there, or did last, it is named.
		void OnFound(const PoolGuard::Report& a_report)
		{
			if (IsOther(a_report)) {
				return;
			}
			Say(a_report.thread, a_report.at, PoolRules::Name(a_report.what), a_report.seen.block, false, [&](auto& a_text) {
				PoolGuard::AppendReport(a_text, a_report);
				if (const auto life = refs.AboutNow(a_report.seen.block)) {
					a_text.Append(life->ended ? "\nLast there: " : "\nThere: ");
					RefWatch::AppendLife(a_text, a_report.seen.block, *life, a_report.at, depot);
					AppendActionsOn(a_text, *life);
				}
			});
		}

		struct CellFacts
		{
			std::uint32_t form = 0;
			std::uint32_t world = 0;  // 0: an interior
			bool          persistent = false;
			bool          own = false;
		};
		CellFacts FactsOf(std::uintptr_t a_cell, std::uintptr_t a_reference)
		{
			CellFacts facts;
			__try {
				const auto cell = reinterpret_cast<const RE::TESObjectCELL*>(a_cell);
				facts.form = cell->GetFormID();
				facts.own = Read<std::uintptr_t>(a_reference + 0x60) == a_cell;
				if (const auto world = cell->IsExteriorCell() ? cell->GetRuntimeData().worldSpace : nullptr) {
					facts.world = world->GetFormID();
					facts.persistent = world->persistentCell == cell;
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {
			}
			return facts;
		}

		void OnReference(const RefWatch::Report& a_report)
		{
			Say(a_report.thread, a_report.at, RefRules::Name(a_report.what), a_report.reference, a_report.follows, [&](auto& a_text) {
				RefWatch::AppendReport(a_text, a_report, depot, [&](std::uintptr_t a_cell) {
					const auto facts = FactsOf(a_cell, a_report.reference);
					a_text.Append(facts.persistent ? "the persistent cell " : "cell ");
					a_text.AppendHex(facts.form);
					if (facts.world != 0) {
						a_text.Append(" of world ");
						a_text.AppendHex(facts.world);
					}
					a_text.Append(facts.own ? ", the one it says it is in" : ", not the one it says it is in");
				});
				AppendActionsOn(a_text, a_report.life);
			});
		}

		template <std::size_t N>
		bool Starts(std::uintptr_t a_at, const std::array<std::uint8_t, N>& a_code)
		{
			return std::memcmp(reinterpret_cast<const void*>(a_at), a_code.data(), N) == 0;
		}

		constexpr std::uintptr_t                                        HEAP_TABLE = 0x1A22590;
		constexpr std::array<std::pair<std::size_t, std::uintptr_t>, 4> HEAP_SLOTS{ { { 4, 0xCED210 }, { 6, 0xCED230 }, { 8, 0xCE8510 }, { 9, 0xCE8530 } } };
		constexpr std::array<std::uint8_t, 12>                           HEAP_ALLOC{ 0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57 };
		constexpr std::array<std::uint8_t, 5>                           HEAP_FREE{ 0x48, 0x85, 0xD2, 0x0F, 0x85 };
		constexpr std::array<std::uint8_t, 5>                           REF_MADE{ 0x48, 0x89, 0x4C, 0x24, 0x08 };
		constexpr std::array<std::uint8_t, 6>                           REF_ENDED{ 0x40, 0x57, 0x48, 0x83, 0xEC, 0x30 };
		constexpr std::array<std::uint8_t, 5>                           REF_LISTED{ 0x48, 0x89, 0x5C, 0x24, 0x10 };

		// The functions' tables and code as they were read; a_table is +1A22910. Empty: they are.
		// The memory manager asks this whose a block is, not by the table (+CDDB50, +CDE4A0, +CDE6A0): cmp rdx, [rcx+1238h].
		constexpr std::array<std::uint8_t, 7> MINE{ 0x48, 0x3B, 0x91, 0x38, 0x12, 0x00, 0x00 };

		std::string Differs(std::uintptr_t a_table, Mode a_mode)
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
			if (a_mode == Mode::kPage && !Starts(image + 0xCEA520, MINE)) {
				return "the pool's look whether a block is its own does not start as it should (changed by another plugin?)";
			}
			for (const auto& [index, offset] : HEAP_SLOTS) {
				if (reinterpret_cast<const std::uintptr_t*>(image + HEAP_TABLE)[index] != image + offset) {
					return std::format("function {} of the heaps is not the game's own (another plugin has it?)", index);
				}
			}
			if (!Starts(image + 0xCEC380, HEAP_ALLOC) || !Starts(image + 0xCE8530, HEAP_FREE)) {
				return "the heaps' functions do not start as they should (changed by another plugin?)";
			}
			if (!Starts(image + 0x2DD7D0, REF_MADE) || !Starts(image + 0x2DD6E0, REF_ENDED) || !Starts(image + 0x2F90E0, REF_ENDED) || !Starts(image + 0x2DC2D0, REF_LISTED)) {
				return "a reference's making, its end or a cell's list does not start as it should (changed by another plugin?)";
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
			if (auto why = Differs(table, a_mode); !why.empty()) {
				return why;
			}
			if (!guard.Start(a_mode, a_pageSize, &OnFound, mainThread)) {
				return "Windows gave no memory for it";
			}
			if (!depot.Make() || !heaps.Start(&OnFound, depot, &Now)) {
				return "Windows gave no memory for the heaps' records";
			}
			refs.Start(&OnReference, &CellHolds, depot, &Now);
			const auto image = REL::Module::get().base();
			// The ends before the making: one made through the watch always meets its end there.
			// First, so that nothing else is in if this fails: alone it only passes on what it is asked.
			if (a_mode == Mode::kPage && !EntryHook::Hook<MineFn>(image + 0xCEA520, MINE, &MineEntry, originalMine, "Memory guard", "pool's look whether a block is its own", "the memory guard stays out")) {
				return "the pool's look whether a block is its own could not be hooked";
			}
			constexpr std::string_view WHO = "Memory guard", LOST = "references are not watched";
			if (!EntryHook::Hook<EndedFn>(image + 0x2DD6E0, REF_ENDED, &EndedAny, originalEnded, WHO, "end of a reference", LOST) ||
				!EntryHook::Hook<DeletedFn>(image + 0x2F90E0, REF_ENDED, &EndedPlain, originalDeleted, WHO, "end of a plain reference", LOST) ||
				!EntryHook::Hook<ListedFn>(image + 0x2DC2D0, REF_LISTED, &Listed, originalListed, WHO, "insert into a cell's list", LOST) ||
				!EntryHook::Hook<MadeFn>(image + 0x2DD7D0, REF_MADE, &Made, originalMade, WHO, "making of a reference", LOST)) {
				return "a reference's functions could not be hooked";
			}
			const auto heap = image + HEAP_TABLE;
			originalHeapFree = reinterpret_cast<HeapGuard::FreeFn>(image + 0xCE8530);
			originalHeap = { reinterpret_cast<HeapGuard::AllocFn>(image + 0xCED210), reinterpret_cast<HeapGuard::AllocFn>(image + 0xCED230),
				reinterpret_cast<HeapGuard::AllocFn>(image + 0xCE8510) };
			Swap(heap, 9, reinterpret_cast<std::uintptr_t>(&HeapFree));
			Swap(heap, 8, reinterpret_cast<std::uintptr_t>(&HeapAlloc<2>));
			Swap(heap, 6, reinterpret_cast<std::uintptr_t>(&HeapAlloc<1>));
			Swap(heap, 4, reinterpret_cast<std::uintptr_t>(&HeapAlloc<0>));
			const auto slot = [&](std::size_t a_index) { return reinterpret_cast<const std::uintptr_t*>(table)[a_index]; };
			originalGrow = reinterpret_cast<PoolGuard::AllocFn>(slot(4));
			originalFree = reinterpret_cast<PoolGuard::FreeFn>(slot(5));
			originalPlain = reinterpret_cast<PoolGuard::AllocFn>(slot(6));
			if (a_mode == Mode::kPage) {
				originalSize = reinterpret_cast<SizeFn>(slot(1));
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

		// What is another plugin's own when a plugin does it to its own (GuardBlame), done by us: an error.
		__declspec(noinline) void PlantRelease()
		{
			constexpr std::size_t SIZE = 64;
			const auto            block = static_cast<std::uint8_t*>(RE::malloc(SIZE));
			const auto            count = reinterpret_cast<volatile LONG*>(block + PoolRules::COUNT_AT);
			*count = 0x10;  // flags, and no reference
			RE::free(block);
			::InterlockedExchangeAdd(count, -static_cast<LONG>(PoolRules::REFERENCE));  // the planted fault, as with PlantWrite
			for (std::uint32_t i = 0; i <= PoolGuard::HOLD / SIZE; ++i) {
				RE::free(RE::malloc(SIZE));
			}
			planted = planted + 1;
		}

		__declspec(noinline) void PlantHeap()
		{
			const auto block = RE::malloc(0x2B8);  // a Character's size
			RE::free(block);
			RE::free(block);  // the planted fault
			planted = planted + 1;
		}

		// A reference of the game's own making, a plain one, in memory of ours; its end is the game's too. It never is in the world.
		struct MadeUp
		{
			alignas(16) std::array<std::uint8_t, 0xA0> memory{};

			void* At() { return memory.data(); }
			// Its start gives it a handle, whose table holds a count of it (+17E640). That is given up as the game does before one
			// ends (+1C7BB0), with a count of ours on it meanwhile, as the last one's going would free the memory. So nothing is
			// wrong with it but what a plant does, and no entry of the game's table leads to it afterwards.
			void Make()
			{
				const auto image = REL::Module::get().base();
				const auto at = reinterpret_cast<std::uintptr_t>(At());
				reinterpret_cast<MadeFn>(image + 0x2DD7D0)(At());
				::InterlockedIncrement(reinterpret_cast<volatile LONG*>(at + 0x28));
				if (const auto bits = Read<std::uint32_t>(at + 0x28); (bits >> 10 & 1) != 0) {
					const auto index = bits >> 11 & 0xFFFFF;
					auto       handle = (Read<std::uint32_t>(image + 0x21A4280 + std::uintptr_t{ index } * 16) & 0x3F00000) | index;
					reinterpret_cast<void (*)(std::uint32_t*)>(image + 0x1C7BB0)(&handle);
				}
			}
			void  End() { reinterpret_cast<DeletedFn>(REL::Module::get().base() + 0x2F90E0)(At(), 0); }  // 0: the memory stays
		};

		__declspec(noinline) void PlantEnded()
		{
			static MadeUp made;
			made.Make();
			made.End();
			made.End();  // the planted fault
			planted = planted + 1;
		}

		// One finding, freed while a made-up cell's list holds it, and what comes of it: the next one made at its address.
		__declspec(noinline) void PlantListed()
		{
			static MadeUp                                made;
			alignas(16) static std::array<std::uint8_t, 0x148> cell{};
			const auto                                   home = reinterpret_cast<std::uintptr_t>(cell.data());
			const auto                                   mark = home + 0x140;
			const auto                                   table = REL::Module::get().base() + CELL_TABLE;
			std::memcpy(cell.data(), &table, sizeof(table));
			std::memcpy(cell.data() + CELL_LIST + 0x10, &mark, sizeof(mark));
			made.Make();
			auto at = reinterpret_cast<std::uintptr_t>(made.At());
			reinterpret_cast<ListedFn>(REL::Module::get().base() + 0x2DC2D0)(home + CELL_LIST, &at);
			made.End();   // the planted fault
			made.Make();  // and what comes of it
			void* pairs = nullptr;
			std::memcpy(&pairs, cell.data() + CELL_LIST + 0x20, sizeof(pairs));
			cell.fill(0);
			RE::free(pairs);
			made.End();
			planted = planted + 1;
		}
	}

	namespace
	{
		std::uint64_t Found()
		{
			const auto theirs = others.All();  // first: each of them is among the findings already, one that comes between is not subtracted
			return guard.Count().found + heaps.Count().found + refs.Count().found - theirs;
		}
		// The main thread's seconds in the guard and its frames, at the last `memguard mark`.
		double        markSeconds = 0;
		std::uint64_t markFrames = 0;
		double        MainSeconds() { return guard.Count().mainSeconds + WiderSeconds(); }
		bool          SeenAll() { return guard.Count().made != 0 && heaps.Count().made != 0 && refs.Count().made != 0; }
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
			logs::info("Memory guard: in, mode {}{}: every block of the game's small-block pool and of its heaps, and every reference, is watched; what it finds is an error here", PoolRules::Name(a_wanted),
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
		const auto big = heaps.Count();
		const auto ref = refs.Count();
		if (!SeenAll()) {
			logs::warn("Memory guard: in, but it has not seen all it watches at work ({} blocks of the pool, {} of the heaps, {} references): another plugin's allocator? A test run that wanted it is not to be judged",
				count.made, big.made, ref.made);
			return;
		}
		logs::info("Memory guard: {} blocks made and {} freed so far, {} of them from before it, in {:.1f} s of its own work; {} different callers. {} blocks of the heaps made and {} freed, {} references made and {} freed", count.made,
			count.freed, count.unknown, count.seconds, count.stacks, big.made, big.freed, ref.made, ref.ended);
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
				// A reference by its own address, or by the part a handle and a count point to (+20).
				for (const std::uintptr_t into : { 0, 0x20 }) {
					if (const auto life = refs.AboutNow(value - into)) {
						crashText.Append(name);
						crashText.Append(life->ended ? " is where this one was: " : " is ");
						RefWatch::AppendLife(crashText, value - into, *life, now, depot);
						AppendActionsOn(crashText, *life);
						crashText.Append("\n");
						break;
					}
				}
				a_write(crashText.View());
			}
		}
		WriteActions(ActionLog::actions, "The mod's last actions, newest last:\n", 400, a_write);
		WriteActions(ActionLog::often, "Of what it does many times a second:\n", 100, a_write);

		CrashReport::Text<96> name;
		DWORD                 error = 0;
		CrashDump::Tries      tries;
		const auto            done = dump.Write(a_info, name, error, tries);
		crashText.Clear();
		switch (done) {
		case CrashDump::Done::kWhole:
			crashText.Append("The dump with the memory in it: SkyrimCoop-dumps, ");
			crashText.Append(name.View());
			break;
		case CrashDump::Done::kSmall:
			crashText.Append(tries.Memory() ? "No dump with the memory in it could be written" : "The disk has too little room for a dump with the memory in it");
			crashText.Append("; one of the stacks alone: SkyrimCoop-dumps, ");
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
		if ((tries.count != 0 || tries.capture != 0) && !tries.FirstWorked()) {
			crashText.Clear();
			crashText.Append("That dump was tried so: ");
			CrashDump::AppendTries(crashText, tries);
			crashText.Append("\n");
			a_write(crashText.View());
		}
	}

	void AtQuit()
	{
		closing = true;
		if (in) {
			logs::info("Memory guard: up to the quit {} finding(s) and {} that are other plugins' own ({}), {} of these a count released once too often", Found(), others.All(), others.Names(), released.load());
		}
	}

	std::string Command(std::string_view a_args)
	{
		if (a_args.empty()) {
			const auto count = guard.Count();
			const auto big = heaps.Count();
			const auto ref = refs.Count();
			const auto frames = GameThread::Ticks() - markFrames;
			return std::format("wanted={} in={} seen={} found={} followed={} written={} writtenmost={} others={} othersof={} othersreleased={} made={} freed={} unknown={} stacks={} slowstacks={} pages={} nopage={} own_s={:.3f} main_s={:.3f} up_ms={} actions={} heapmade={} heapfreed={} heapnoroom={} refsmade={} refsfreed={} refslisted={} frames={} frame_us={:.1f}{}",
				PoolRules::Name(wanted), in ? 1 : 0, SeenAll() ? 1 : 0, Found(), ref.followed, (std::min)(said.load(), SAID_WHOLE), SAID_WHOLE, others.All(), others.Names(), released.load(), count.made, count.freed, count.unknown, count.stacks, count.slowStacks, count.pages, count.noPage,
				count.seconds, count.mainSeconds, in ? Now() : 0, ActionLog::actions.Count(), big.made, big.freed, big.noRoom, ref.made, ref.ended, ref.listed,
				frames, frames != 0 ? (MainSeconds() - markSeconds) * 1e6 / static_cast<double>(frames) : 0.0,
				whyNot.empty() ? "" : " why=" + whyNot);
		}
		if (!in) {
			return "error: the memory guard is not in";
		}
		if (a_args == "dump") {
			return dump.Ask(0xE0534347, &DumpTold) ? "ok: asked for; the log says when it is written" : "error: not ready, or one is being written";
		}
		if (a_args == "mark") {
			markSeconds = MainSeconds();
			markFrames = GameThread::Ticks();
			return "ok: frames and frame_us count from here";
		}
		const auto before = Found();
		planting = true;
		if (a_args == "plant twice") {
			PlantTwice();
		} else if (a_args == "plant wrong") {
			PlantWrong();
		} else if (a_args == "plant write") {
			PlantWrite();
		} else if (a_args == "plant release") {
			PlantRelease();
		} else if (a_args == "plant heap") {
			PlantHeap();
		} else if (a_args == "plant ended") {
			PlantEnded();
		} else if (a_args == "plant listed") {
			PlantListed();
		} else {
			planting = false;
			return "error: memguard [plant twice | plant wrong | plant write | plant release | plant heap | plant ended | plant listed | mark | dump]";
		}
		planting = false;
		return std::format("ok: planted, found={}", Found() - before);
	}
}
