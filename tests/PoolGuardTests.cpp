#include "Test.h"

#include "ActionLog.h"
#include "PoolRules.h"

#include <array>
#include <string>
#include <vector>

using PoolRules::Finding;
using PoolRules::Mode;
using PoolRules::State;

// --- the rules ---

TEST("memory guard: an address is found in its page, and none among the headers or before the pool")
{
	constexpr std::uintptr_t BASE = 0x23900000000;
	const auto first = PoolRules::Locate(BASE, BASE);
	REQUIRE(first.has_value());
	CHECK(first->page == 0);
	CHECK(first->start == BASE);
	CHECK(first->header == BASE + 0x1FE000);
	const auto later = PoolRules::Locate(BASE, BASE + 0x200000 + 3 * 0x2000 + 0x1234);
	REQUIRE(later.has_value());
	CHECK(later->page == 256 + 3);  // the headers' own page counts, so no two pages share a number
	CHECK(later->start == BASE + 0x200000 + 3 * 0x2000);
	CHECK(later->header == BASE + 0x200000 + 0x1FE000 + 3 * 0x20);
	CHECK(later->inPage == 0x1234);
	CHECK(PoolRules::Locate(BASE, BASE + 0x1FDFFF).has_value());
	CHECK(!PoolRules::Locate(BASE, BASE + 0x1FE000));
	CHECK(!PoolRules::Locate(BASE, BASE - 1));
}

TEST("memory guard: a free is judged by the page's header first")
{
	const PoolRules::PageHeader page{ .blocks = 46, .size = 176, .mark = PoolRules::IN_USE };
	CHECK(PoolRules::JudgeAddress(page, 0) == Finding::kNone);
	CHECK(PoolRules::JudgeAddress(page, 45 * 176) == Finding::kNone);
	CHECK(PoolRules::JudgeAddress(page, 46 * 176) == Finding::kWrongAddress);  // the page's unused end
	CHECK(PoolRules::JudgeAddress(page, 176 + 8) == Finding::kWrongAddress);
	auto whole = page;
	whole.mark = PoolRules::EMPTY;
	CHECK(PoolRules::JudgeAddress(whole, 0) == Finding::kFreedTwice);
	auto junk = page;
	junk.size = 0;
	CHECK(PoolRules::JudgeAddress(junk, 0) == Finding::kWrongAddress);
}

TEST("memory guard: which free is a second one, and which block may be given out")
{
	CHECK(PoolRules::JudgeFree(State::kLive, 176, 176) == Finding::kNone);
	CHECK(PoolRules::JudgeFree(State::kUnknown, 0, 176) == Finding::kNone);  // from before the guard
	CHECK(PoolRules::JudgeFree(State::kHeld, 176, 176) == Finding::kFreedTwice);
	CHECK(PoolRules::JudgeFree(State::kFreed, 176, 176) == Finding::kFreedTwice);
	CHECK(PoolRules::JudgeFree(State::kFreeing, 176, 176) == Finding::kFreedTwice);
	CHECK(PoolRules::JudgeFree(State::kLive, 64, 176) == Finding::kFreedTwice);  // its page was given back whole since

	CHECK(PoolRules::JudgeGiven(State::kFreed, 176, 176) == Finding::kNone);
	CHECK(PoolRules::JudgeGiven(State::kUnknown, 0, 176) == Finding::kNone);
	CHECK(PoolRules::JudgeGiven(State::kLive, 176, 176) == Finding::kGivenWhileInUse);
	CHECK(PoolRules::JudgeGiven(State::kHeld, 176, 176) == Finding::kGivenWhileInUse);
	CHECK(PoolRules::JudgeGiven(State::kLive, 64, 176) == Finding::kNone);
}

TEST("memory guard: the next free block is one of the page's or none")
{
	CHECK(PoolRules::NextFits(0, 0x10000, 176, 46));
	CHECK(PoolRules::NextFits(0x10000 + 45 * 176, 0x10000, 176, 46));
	CHECK(!PoolRules::NextFits(0x10000 + 46 * 176, 0x10000, 176, 46));
	CHECK(!PoolRules::NextFits(0x10008, 0x10000, 176, 46));
	CHECK(!PoolRules::NextFits(0x23900000004, 0x10000, 176, 46));  // what the game followed in the soak that crashed
}

TEST("memory guard: a mark is told from an address, memory given anew is held against nobody")
{
	CHECK(PoolRules::IsMark(PoolRules::MARK));
	CHECK(PoolRules::IsMark(PoolRules::MARK + 0x28));
	CHECK(!PoolRules::IsMark(0));
	CHECK(!PoolRules::IsMark(0x23900000004));
	std::array<std::uint64_t, 22> block{};
	CHECK(PoolRules::Sum(block.data(), 176) == 0);
	block[0] = 5;  // the pool's own while the block is free
	CHECK(PoolRules::Sum(block.data(), 176) == 0);
	block[21] = 1;
	const auto one = PoolRules::Sum(block.data(), 176);
	CHECK(one != 0);
	block[21] = 0;
	block[20] = 1;
	CHECK(PoolRules::Sum(block.data(), 176) != one);
	auto other = block;
	CHECK(!PoolRules::Differs(block.data(), other.data(), 176));
	other[7] = 1;
	CHECK(PoolRules::Differs(block.data(), other.data(), 176) == 56u);
}

TEST("memory guard: the modes by their names")
{
	CHECK(PoolRules::ModeOf("copy") == Mode::kCopy);
	CHECK(PoolRules::ModeOf("page") == Mode::kPage);
	CHECK(PoolRules::ModeOf("off") == Mode::kOff);
	CHECK(!PoolRules::ModeOf("on"));
}

// --- the last actions ---

TEST("actions: the ring keeps the last ones, oldest first, and says where in the code they were")
{
	ActionLog::Ring<4> ring;
	for (std::uint32_t i = 1; i <= 6; ++i) {
		ring.Add({ .at = i * 10, .thread = 7, .form = i, .line = i, .what = "disable", .file = "src\\game\\DropSync.cpp" });
	}
	std::vector<std::uint32_t> forms;
	ring.Last(100, [&](const ActionLog::Entry& a_entry) { forms.push_back(a_entry.form); });
	CHECK((forms == std::vector<std::uint32_t>{ 3, 4, 5, 6 }));
	forms.clear();
	ring.Last(2, [&](const ActionLog::Entry& a_entry) { forms.push_back(a_entry.form); });
	CHECK((forms == std::vector<std::uint32_t>{ 5, 6 }));

	struct Said
	{
		std::string text;
		void        Append(std::string_view a_text) { text += a_text; }
		void        AppendDec(std::uint64_t a_value) { text += std::to_string(a_value); }
		void        AppendHex(std::uint64_t a_value) { text += std::format("0x{:X}", a_value); }
	} said;
	ring.Last(1, [&](const ActionLog::Entry& a_entry) { ActionLog::Append(said, a_entry, 100); });
	CHECK(said.text == "  40 ms before, thread 7: disable 0x6 (DropSync.cpp:6)\n");
}

TEST("actions: nothing is kept until a test run turns them on")
{
	const auto before = ActionLog::actions.Count();
	ActionLog::Did("disable", 0x14u);
	CHECK(ActionLog::actions.Count() == before);
	ActionLog::on = true;
	ActionLog::Did("disable", 0x14u);
	ActionLog::on = false;
	CHECK(ActionLog::actions.Count() == before + 1);
	std::string file;
	ActionLog::actions.Last(1, [&](const ActionLog::Entry& a_entry) { file = a_entry.file; });
	CHECK(file.ends_with("PoolGuardTests.cpp"));
}

#ifdef _WIN32

#	include "CrashDump.h"
#	include "PoolGuard.h"

#	include <chrono>
#	include <filesystem>
#	include <fstream>
#	include <memory>
#	include <mutex>
#	include <thread>

namespace
{
	// A pool laid out as the game's (PoolRules.h), as unchecked as it: a block freed twice is given out twice.
	class Pool
	{
	public:
		Pool()
		{
			base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, ROOM, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
			Put(PoolGuard::POOL_RESERVED, static_cast<std::uint32_t>(ROOM));
			Put(PoolGuard::POOL_BASE, reinterpret_cast<std::uint64_t>(base));
			Put(PoolGuard::POOL_END, reinterpret_cast<std::uint64_t>(base) + ROOM);
		}
		~Pool() { VirtualFree(base, 0, MEM_RELEASE); }
		Pool(const Pool&) = delete;
		Pool& operator=(const Pool&) = delete;

		static void* Alloc(void* a_pool, std::size_t a_size, std::uint32_t a_align)
		{
			auto&       self = *static_cast<Pool*>(a_pool);
			const auto  align = (std::max)(a_align, 8u);
			const auto  size = static_cast<std::uint16_t>((a_size + align - 1) & ~static_cast<std::size_t>(align - 1));
			const std::scoped_lock l{ self.lock };
			auto&       page = self.current[size / 8];
			if (!page || page->freeBlocks == 0) {
				page = nullptr;
				for (std::uint32_t i = 0; i < self.used && !page; ++i) {
					if (self.Header(i).size == size && self.Header(i).freeBlocks != 0) {
						page = &self.Header(i);
					}
				}
			}
			if (!page) {
				const auto number = self.used++;
				if (number % 256 == PoolRules::PAGES) {
					return Alloc(a_pool, a_size, a_align);
				}
				page = self.Cut(number, size);
			}
			const auto block = reinterpret_cast<void*>(page->firstFree);
			std::memcpy(&page->firstFree, block, 8);
			--page->freeBlocks;
			return block;
		}

		static void Free(void* a_pool, void** a_block)
		{
			auto&                  self = *static_cast<Pool*>(a_pool);
			const std::scoped_lock l{ self.lock };
			const auto             place = PoolRules::Locate(reinterpret_cast<std::uintptr_t>(self.base), reinterpret_cast<std::uintptr_t>(*a_block));
			auto&                  page = *reinterpret_cast<PoolRules::PageHeader*>(place->header);
			std::memcpy(*a_block, &page.firstFree, 8);
			page.firstFree = reinterpret_cast<std::uint64_t>(*a_block);
			++page.freeBlocks;
			*a_block = nullptr;
		}

		// The first page, all of it free, is cut anew for blocks of another size.
		bool Recut(std::uint16_t a_size)
		{
			if (Header(0).freeBlocks != Header(0).blocks) {
				return false;
			}
			current = {};
			current[a_size / 8] = Cut(0, a_size);
			return true;
		}

		static constexpr std::size_t ROOM = 64 * 1024 * 1024;

	private:
		PoolRules::PageHeader* Cut(std::uint32_t a_number, std::uint16_t a_size)
		{
			const auto start = base + a_number * PoolRules::PAGE;
			const auto page = &Header(a_number);
			*page = { .blocks = static_cast<std::uint16_t>(PoolRules::PAGE / a_size), .size = a_size, .mark = PoolRules::IN_USE };
			page->freeBlocks = page->blocks;
			for (std::uint32_t i = 0; i < page->blocks; ++i) {
				std::memcpy(start + i * a_size, &page->firstFree, 8);
				page->firstFree = reinterpret_cast<std::uint64_t>(start + i * a_size);
			}
			return page;
		}

		template <class T>
		void Put(std::size_t a_at, T a_value)
		{
			std::memcpy(fields.data() + a_at, &a_value, sizeof(a_value));
		}
		PoolRules::PageHeader& Header(std::uint32_t a_page)
		{
			return *reinterpret_cast<PoolRules::PageHeader*>(base + a_page / 256 * PoolRules::SEGMENT + PoolRules::HEADERS + a_page % 256 * PoolRules::HEADER);
		}

		alignas(8) std::array<std::uint8_t, 0x1268> fields{};  // first: the guard reads the pool's own by their place
		std::uint8_t*                              base = nullptr;
		std::uint32_t                              used = 0;
		std::array<PoolRules::PageHeader*, 65>     current{};
		std::recursive_mutex                       lock;
	};

	std::vector<PoolGuard::Report> found;
	std::mutex                     foundLock;

	void Keep(const PoolGuard::Report& a_report)
	{
		const std::scoped_lock l{ foundLock };
		found.push_back(a_report);
	}

	struct Game
	{
		explicit Game(Mode a_mode, std::uint32_t a_pageSize = 176)
		{
			found.clear();
			started = guard->Start(a_mode, a_pageSize, &Keep, GetCurrentThreadId());
		}

		__declspec(noinline) void* New(std::size_t a_size, std::uint32_t a_align = 8) { return guard->Alloc(pool.get(), a_size, a_align, &Pool::Alloc, _AddressOfReturnAddress()); }
		__declspec(noinline) void  Delete(void* a_block) { guard->Free(pool.get(), &a_block, &Pool::Free, _AddressOfReturnAddress()); }
		void                       Flush() { guard->Flush(pool.get(), &Pool::Free); }

		std::unique_ptr<Pool>             pool = std::make_unique<Pool>();
		std::unique_ptr<PoolGuard::Guard> guard = std::make_unique<PoolGuard::Guard>();  // never given back: a test's few MB
		bool                              started = false;
	};

	// The function an address is in, by its first byte.
	std::uintptr_t FunctionOf(std::uintptr_t a_address)
	{
		DWORD64    base = 0;
		const auto entry = RtlLookupFunctionEntry(a_address, &base, nullptr);
		return entry ? base + entry->BeginAddress : 0;
	}
	template <class Fn>
	std::uintptr_t CodeOf(Fn a_function)
	{
		auto at = reinterpret_cast<const std::uint8_t*>(a_function);
		while (at[0] == 0xE9) {  // the linker's jump to it
			std::int32_t way = 0;
			std::memcpy(&way, at + 1, 4);
			at += 5 + way;
		}
		return reinterpret_cast<std::uintptr_t>(at);
	}
	template <class Fn>
	bool By(const StackDepot::Stack& a_stack, Fn a_function)
	{
		return a_stack.count != 0 && FunctionOf(a_stack.at[0]) == CodeOf(a_function);
	}

	std::string Text(const PoolGuard::Report& a_report)
	{
		CrashReport::Text<4096> text;
		PoolGuard::AppendReport(text, a_report);
		return std::string{ text.View() };
	}

	// The source line a return address belongs to, by this program's symbols; 0 without them.
	std::uint32_t LineOf(std::uintptr_t a_address)
	{
		const auto library = LoadLibraryW(L"dbghelp.dll");
		const auto start = reinterpret_cast<decltype(&SymInitialize)>(GetProcAddress(library, "SymInitialize"));
		const auto line = reinterpret_cast<decltype(&SymGetLineFromAddr64)>(GetProcAddress(library, "SymGetLineFromAddr64"));
		wchar_t    own[MAX_PATH]{};
		GetModuleFileNameW(nullptr, own, MAX_PATH);
		const auto      folder = std::filesystem::path{ own }.parent_path().string();
		static const bool ready = start(GetCurrentProcess(), folder.c_str(), TRUE);
		IMAGEHLP_LINE64 place{ .SizeOfStruct = sizeof(IMAGEHLP_LINE64) };
		DWORD           into = 0;
		return ready && line(GetCurrentProcess(), a_address - 1, &into, &place) ? place.LineNumber : 0;
	}

	std::uint32_t firstLine = 0;
	std::uint32_t secondLine = 0;
	__declspec(noinline) void* Maker(Game& a_game) { return a_game.New(172); }
	__declspec(noinline) void  FirstFree(Game& a_game, void* a_block)
	{
		firstLine = __LINE__ + 1;
		a_game.Delete(a_block);
	}
	__declspec(noinline) void SecondFree(Game& a_game, void* a_block)
	{
		secondLine = __LINE__ + 1;
		a_game.Delete(a_block);
	}
	std::uint32_t             writeLine = 0;
	__declspec(noinline) void LateWrite(void* a_block)
	{
		writeLine = __LINE__ + 1;
		static_cast<volatile std::uint64_t*>(a_block)[4] = 0x5AFE;
	}
}

TEST("memory guard: a block freed twice is found at the second free, with who made it and who freed it, and goes no further")
{
	for (const auto mode : { Mode::kCopy, Mode::kMark, Mode::kPage }) {
		Game game{ mode };
		REQUIRE(game.started);
		const auto block = Maker(game);
		FirstFree(game, block);
		CHECK(found.empty());
		SecondFree(game, block);
		REQUIRE(found.size() == 1);
		const auto& report = found[0];
		CHECK(report.what == Finding::kFreedTwice);
		CHECK(report.seen.block == reinterpret_cast<std::uintptr_t>(block));
		CHECK(report.seen.size == 176);
		CHECK(report.seen.asked == 172);
		CHECK(By(report.seen.made, &Maker));
		CHECK(By(report.seen.freed, &FirstFree));
		CHECK(By(report.here, &SecondFree));
		if (const auto line = LineOf(report.here.at[0])) {  // with this program's symbols beside it, to the line
			CHECK(line == secondLine);
			CHECK(LineOf(report.seen.freed.at[0]) == firstLine);
		} else {
			Test::Print("  (no symbols: the functions were compared, not the lines)\n");
		}
		const auto text = Text(report);
		CHECK(text.contains("a block was freed twice: 176 bytes at 0x"));
		CHECK(text.contains("freed again (and not handed on) on thread "));
		CHECK(text.contains("SkyrimCoopTests.exe+0x"));
		// The pool still gives every block out once.
		game.Flush();
		std::vector<void*> given;
		for (int i = 0; i < 200; ++i) {
			given.push_back(game.New(176));
		}
		std::ranges::sort(given);
		CHECK(std::ranges::adjacent_find(given) == given.end());
		CHECK(found.size() == 1);
	}
}

TEST("memory guard: a write after the free is found when the block is looked at, with the bytes, the maker and who freed it")
{
	for (const auto mode : { Mode::kCopy, Mode::kMark }) {
		Game       game{ mode };
		const auto block = Maker(game);
		FirstFree(game, block);
		LateWrite(block);
		game.Flush();
		REQUIRE(found.size() == 1);
		CHECK(found[0].what == Finding::kWrittenAfterFree);
		CHECK(found[0].seen.offset == 32);
		CHECK(found[0].is == 0x5AFE);
		CHECK(mode != Mode::kMark || found[0].was == PoolRules::MARK);
		CHECK(By(found[0].seen.made, &Maker));
		CHECK(By(found[0].seen.freed, &FirstFree));
	}
}

TEST("memory guard: a count released once more after the free is told from any other write, for every block and not the first few")
{
	Game       game{ Mode::kCopy };
	const auto plant = [&](std::uint32_t a_count, LONG a_by, std::size_t a_at) {
		const auto block = static_cast<std::uint8_t*>(game.New(64));
		std::memset(block, 0, 64);
		std::memcpy(block + 16, &a_count, 4);
		game.Delete(block);
		InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(block + a_at), a_by);
		return block;
	};
	for (int i = 0; i < 30; ++i) {
		plant(0x10, -0x1000, 16);
	}
	game.Flush();
	REQUIRE(found.size() == 30);
	for (const auto& report : found) {
		CHECK(report.what == Finding::kWrittenAfterFree);
		CHECK(report.released);
		CHECK(report.seen.offset == 16);
	}
	for (const auto& [count, by, at] : { std::tuple{ 0x10u, -0x2000l, 16u }, { 0x1010u, -0x1000l, 16u }, { 0x10u, -0x1000l, 24u } }) {
		found.clear();
		plant(count, by, at);
		game.Flush();
		REQUIRE(found.size() == 1);
		CHECK(!found[0].released);
	}
	// Two writes, one of them that one.
	found.clear();
	plant(0x10, -0x1000, 16)[40] = 1;
	game.Flush();
	REQUIRE(found.size() == 1);
	CHECK(!found[0].released);
	// Given back to the pool before the write: what it held is not known.
	found.clear();
	const auto late = static_cast<std::uint8_t*>(game.New(64));
	std::memset(late, 1, 64);
	game.Delete(late);
	game.Flush();
	InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(late + 16), -0x1000);
	CHECK(game.New(64) == late);
	REQUIRE(found.size() == 1);
	CHECK(!found[0].released);
}

TEST("memory guard: a write after the guard gave the block back is found when it is given out again, and one over the list too")
{
	Game       game{ Mode::kCopy };
	const auto block = Maker(game);
	static_cast<std::uint64_t*>(block)[3] = 7;  // what a fresh block holds counts for nobody
	FirstFree(game, block);
	game.Flush();
	CHECK(found.empty());
	LateWrite(block);
	CHECK(game.New(176) == block);
	REQUIRE(found.size() == 1);
	CHECK(found[0].what == Finding::kWrittenAfterFree);

	found.clear();
	game.Delete(block);
	game.Flush();
	*static_cast<std::uint64_t*>(block) = 0x23900000004;
	CHECK(game.New(176) == block);
	REQUIRE(found.size() == 1);
	CHECK(found[0].what == Finding::kListBroken);
	CHECK(found[0].is == 0x23900000004);
	CHECK(By(found[0].seen.made, &Maker) == false);
	CHECK(found[0].seen.freed.count != 0);
}

TEST("memory guard: a page cut for one size, for another and for the first again is nobody's write")
{
	Game       game{ Mode::kCopy };
	const auto fill = [&](std::uint16_t a_size, int a_with) {
		std::vector<void*> blocks;
		for (std::uint32_t i = 0; i < PoolRules::PAGE / a_size; ++i) {
			blocks.push_back(game.New(a_size));
			std::memset(blocks.back(), a_with, a_size);
		}
		for (const auto block : blocks) {
			game.Delete(block);
		}
		game.Flush();
		return blocks;
	};
	const auto first = fill(176, 0x11);
	REQUIRE(game.pool->Recut(512));  // 16 blocks: the page's other records stay as they were
	fill(512, 0x22);
	REQUIRE(game.pool->Recut(176));
	const auto again = fill(176, 0x33);
	CHECK(std::ranges::is_permutation(first, again));
	CHECK(found.empty());

	// In the cut it was freed in, a write is found as ever.
	LateWrite(again[40]);
	fill(176, 0x44);
	REQUIRE(found.size() == 1);
	CHECK(found[0].what == Finding::kWrittenAfterFree);
	CHECK(found[0].seen.block == reinterpret_cast<std::uintptr_t>(again[40]));

	CHECK(PoolRules::CutAfter(0, 176) == (1u << 16 | 176));
	CHECK(PoolRules::CutAfter(1u << 16 | 176, 176) == (1u << 16 | 176));
	CHECK(PoolRules::CutAfter(255u << 16 | 176, 64) == (1u << 16 | 64));  // 0 is no cut: it says there is no sum
}

TEST("memory guard: a wrong address goes no further, a block from before the guard is nobody's fault")
{
	Game       game{ Mode::kCopy };
	const auto before = Pool::Alloc(game.pool.get(), 176, 8);
	const auto block = static_cast<std::uint8_t*>(Maker(game));
	SecondFree(game, block + 16);
	REQUIRE(found.size() == 1);
	CHECK(found[0].what == Finding::kWrongAddress);
	CHECK(found[0].seen.block == reinterpret_cast<std::uintptr_t>(block));
	CHECK(found[0].seen.offset == 16);
	CHECK(By(found[0].here, &SecondFree));
	game.Delete(block);
	game.Delete(before);
	CHECK(found.size() == 1);
	CHECK(game.guard->Count().unknown == 1);
	game.Delete(before);  // its second free is a fault all the same
	CHECK(found.size() == 2);
}

TEST("memory guard: a block the pool gives out twice is found as it is given")
{
	Game       game{ Mode::kCopy };
	const auto block = Maker(game);
	auto       again = block;
	Pool::Free(game.pool.get(), &again);  // put on the list behind the guard's back, as a fault in the pool itself would
	CHECK(game.New(176) == block);
	REQUIRE(found.size() == 1);
	CHECK(found[0].what == Finding::kGivenWhileInUse);
	CHECK(By(found[0].seen.made, &Maker));
}

namespace
{
	EXCEPTION_RECORD fault{};
	void*            faultAt = nullptr;

	int Caught(EXCEPTION_POINTERS* a_info)
	{
		fault = *a_info->ExceptionRecord;
		faultAt = fault.ExceptionAddress;
		return EXCEPTION_EXECUTE_HANDLER;
	}
	bool Faults(void (*a_do)(void*), void* a_block)
	{
		__try {
			a_do(a_block);
		} __except (Caught(GetExceptionInformation())) {
			return true;
		}
		return false;
	}
}

TEST("memory guard: with a page of its own the write after the free faults at its own instruction")
{
	Game       game{ Mode::kPage };
	const auto block = Maker(game);
	CHECK(game.guard->InPages(block));
	CHECK(reinterpret_cast<std::uintptr_t>(block) % 0x1000 == 0x1000 - 176);
	CHECK(!Faults(&LateWrite, block));
	CHECK(Faults([](void* a_block) { static_cast<volatile std::uint64_t*>(a_block)[22] = 1; }, block));  // past its end
	FirstFree(game, block);
	REQUIRE(Faults(&LateWrite, block));
	CHECK(fault.ExceptionCode == EXCEPTION_ACCESS_VIOLATION);
	CHECK(fault.ExceptionInformation[0] == 1);  // a write
	CHECK(fault.ExceptionInformation[1] == reinterpret_cast<std::uintptr_t>(block) + 32);
	const auto at = reinterpret_cast<std::uintptr_t>(faultAt);
	CHECK(at - CodeOf(&LateWrite) < 64);  // it calls nothing, so Windows has no table of it to ask
	const auto line = LineOf(at + 1);
	CHECK((line == 0 || line == writeLine));
	// And what a crash report says of the address.
	const auto about = game.guard->About(fault.ExceptionInformation[1]);
	REQUIRE(about.has_value());
	CHECK(about->state == State::kFreed);
	CHECK(about->offset == 32);
	CHECK(By(about->freed, &FirstFree));
	// Other sizes are the pool's, watched as in the plain mode.
	const auto other = game.New(64);
	CHECK(!game.guard->InPages(other));
	game.Delete(other);
	CHECK(found.empty());
}

TEST("memory guard: eight threads at once, every size: no finding where nothing is wrong")
{
	Game                     game{ Mode::kMark };
	std::vector<std::thread> threads;
	std::atomic<int>         spoiled{ 0 };
	for (std::uint32_t t = 0; t < 8; ++t) {
		threads.emplace_back([&, t] {
			std::mt19937                                 random{ t };
			std::vector<std::pair<std::uint64_t*, std::size_t>> mine;
			for (int i = 0; i < 60'000; ++i) {
				if (mine.size() < 300 && random() % 2 == 0) {
					const auto size = 1 + random() % 512;
					const auto block = static_cast<std::uint64_t*>(game.New(size));
					if (size >= 8) {
						*block = t;
					}
					mine.emplace_back(block, size);
				} else if (!mine.empty()) {
					const auto which = random() % mine.size();
					if (mine[which].second >= 8 && *mine[which].first != t) {
						++spoiled;
					}
					game.Delete(mine[which].first);
					mine[which] = mine.back();
					mine.pop_back();
				}
			}
			for (const auto& [block, size] : mine) {
				game.Delete(block);
			}
		});
	}
	for (auto& thread : threads) {
		thread.join();
	}
	game.Flush();
	CHECK(spoiled == 0);
	CHECK(found.empty());
	const auto count = game.guard->Count();
	CHECK(count.made == count.freed);
	CHECK(count.unknown == 0);
}

namespace
{
	std::array<void*, 64> windows{};
	StackDepot::Stack     walked;
	__declspec(noinline) std::uint32_t Both()
	{
		StackDepot::Walk(walked, _AddressOfReturnAddress());
		return RtlCaptureStackBackTrace(1, 64, windows.data(), nullptr);
	}
	__declspec(noinline) std::uint32_t Deep(int a_more)
	{
		volatile std::uint8_t room[700]{};
		room[a_more] = 1;
		return a_more == 0 ? Both() : Deep(a_more - 1) + room[0] * 0u;
	}
	__declspec(noinline) std::uint32_t Moving(std::size_t a_size)
	{
		const auto room = static_cast<volatile std::uint8_t*>(_alloca(a_size));
		room[0] = 0;
		return Both() + room[0];
	}
}

TEST("memory guard: its own look at the call stack is Windows' own")
{
	const auto same = [](std::uint32_t a_count) {
		REQUIRE(a_count != 0);
		REQUIRE(walked.count == (std::min)(a_count, StackDepot::FRAMES));
		for (std::uint32_t i = 0; i < walked.count; ++i) {
			CHECK(walked.at[i] == reinterpret_cast<std::uintptr_t>(windows[i]));
		}
	};
	for (std::size_t round = 0; round < 2; ++round) {
		same(Deep(30));
		same(Deep(3));
		same(Deep(0));  // to the thread's first function
		same(Moving(100 + round * 4096));  // its stack pointer moves as it runs: Windows walks it
		same(Moving(256));
	}
}

TEST("memory guard: what a block costs, for docs/DESIGN.md")
{
	const auto time = [](auto&& a_do) {
		const auto from = std::chrono::steady_clock::now();
		a_do();
		return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - from).count() / 200'000;
	};
	Game       plain{ Mode::kCopy };
	const auto without = time([&] {
		for (int i = 0; i < 200'000; ++i) {
			auto block = Pool::Alloc(plain.pool.get(), 176, 8);
			Pool::Free(plain.pool.get(), &block);
		}
	});
	std::string said = std::format("  made and freed, 176 bytes: {:.0f} ns without", without);
	for (const auto mode : { Mode::kCopy, Mode::kMark, Mode::kPage }) {
		Game game{ mode };
		said += std::format(", {:.0f} {}", time([&] {
			for (int i = 0; i < 200'000; ++i) {
				game.Delete(game.New(176));
			}
		}),
			PoolRules::Name(mode));
		CHECK(found.empty());
	}
	Test::Print("%s\n", said.c_str());
}

namespace
{
	// What a dump that Windows' writer had trouble with came to, for a machine nobody can sit at: each try, and which single
	// kind of data that writer fails on there.
	void SayEachKind(const std::filesystem::path& a_folder, EXCEPTION_POINTERS* a_info)
	{
		const auto library = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		const auto write = library ? reinterpret_cast<CrashDump::WriteFn>(reinterpret_cast<void*>(GetProcAddress(library, "MiniDumpWriteDump"))) : nullptr;
		if (!write) {
			Test::Print("  no dump writer\n");
			return;
		}
		const auto file = a_folder / "one-kind.tmp";
		const auto say = [&](const char* a_name, DWORD a_type, bool a_exception) {
			const auto out = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			MINIDUMP_EXCEPTION_INFORMATION exception{ .ThreadId = GetCurrentThreadId(), .ExceptionPointers = a_info, .ClientPointers = FALSE };
			bool                           raised = false;
			const auto                     error = CrashDump::CallWriter(write, GetCurrentProcess(), out, a_type, a_exception ? &exception : nullptr, nullptr, raised);
			CloseHandle(out);
			Test::Print("  the process, %s (%#lx)%s: %s %#lx\n", a_name, a_type, a_exception ? "" : ", no exception named", error == 0 ? "written" : raised ? "faulted" : "error", error);
		};
		say("nothing more", MiniDumpNormal, false);
		say("nothing more", MiniDumpNormal, true);
		say("private memory", MiniDumpWithPrivateReadWriteMemory, true);
		say("private memory, what can't be read left out", MiniDumpWithPrivateReadWriteMemory | MiniDumpIgnoreInaccessibleMemory, true);
		say("data segments", MiniDumpWithDataSegs, true);
		say("handles", MiniDumpWithHandleData, true);
		say("thread info", MiniDumpWithThreadInfo, true);
		say("unloaded modules", MiniDumpWithUnloadedModules, true);
		say("the memory's map", MiniDumpWithFullMemoryInfo, true);
		say("full memory", MiniDumpWithFullMemory, true);
		DeleteFileW(file.c_str());
	}

	void SayTrouble(const CrashDump::Tries& a_tries, bool a_fine, const std::filesystem::path& a_folder, EXCEPTION_POINTERS* a_info)
	{
		if (a_fine) {
			return;
		}
		CrashReport::Text<2000> text;
		CrashDump::AppendTries(text, a_tries);
		Test::Print("  tried: %s\n", text.View().data());
		SayEachKind(a_folder, a_info);
	}

	// The memory must be in a dump: one of the stacks alone is right only where the disk has no room for more.
	bool AsItShould(CrashDump::Done a_done, const CrashDump::Tries& a_tries)
	{
		return a_done == CrashDump::Done::kWhole || (a_done == CrashDump::Done::kSmall && !a_tries.Memory());
	}

	// Words the program's own file doesn't hold, made as the test runs: only its memory has them.
	std::string OnlyInMemory()
	{
		std::string word = "ztnedl=nbec=mfb";
		for (auto& c : word) {
			c = static_cast<char>(c ^ 1);
		}
		return word + std::string(64, '#') + word;
	}

	std::string Read(const std::filesystem::path& a_file)
	{
		std::ifstream in{ a_file, std::ios::binary };
		return { std::istreambuf_iterator<char>{ in }, {} };
	}

	// Windows' own writer, but for the kinds a test has it fail on.
	std::atomic<DWORD> failsOn{ 0 };       // a type with any of these
	std::atomic<bool>  failsNamed{ false };  // or with the crash named
	std::atomic<DWORD> extended{ 0 };        // the flags of a real crash's registers, and of those the writer was handed
	std::atomic<DWORD> handed{ 1 };
	std::atomic<bool>  readsOn{ false };     // or, faulting, where what follows the crash's registers can't be read
	std::atomic<DWORD> faultsStopped{ 0 };  // ... faults instead, with this thread stopped, as Windows' stops those of a process
	BOOL WINAPI Failing(HANDLE a_process, DWORD a_id, HANDLE a_file, MINIDUMP_TYPE a_type, PMINIDUMP_EXCEPTION_INFORMATION a_exception,
		PMINIDUMP_USER_STREAM_INFORMATION a_streams, PMINIDUMP_CALLBACK_INFORMATION a_callback)
	{
		if (readsOn && a_exception) {
			const auto from = reinterpret_cast<const volatile std::uint8_t*>(a_exception->ExceptionPointers->ContextRecord);
			for (std::size_t i = 0; i < 16 * 1024; i += 256) {
				static_cast<void>(from[i]);
			}
			handed = a_exception->ExceptionPointers->ContextRecord->ContextFlags;
		}
		if ((a_type & failsOn) != 0 || (failsNamed && a_exception)) {
			DWORD wrote = 0;
			WriteFile(a_file, "half", 4, &wrote, nullptr);
			if (faultsStopped != 0) {
				const auto thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, faultsStopped);
				SuspendThread(thread);
				CloseHandle(thread);
				RaiseException(0xC0000005, 0, 0, nullptr);
			}
			SetLastError(0xC0000005);
			return FALSE;
		}
		static const auto write = reinterpret_cast<CrashDump::WriteFn>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "MiniDumpWriteDump")));
		return write(a_process, a_id, a_file, a_type, a_exception, a_streams, a_callback);
	}
	constexpr DWORD ALL_MEMORY = MiniDumpWithPrivateReadWriteMemory | MiniDumpWithFullMemory;
	DWORD WINAPI NoSnapshot(HANDLE, PSS_CAPTURE_FLAGS, DWORD, HPSS*) { return ERROR_NOT_ENOUGH_MEMORY; }
}

TEST("crash dump: it holds the memory, three are kept, a half-written one goes")
{
	namespace fs = std::filesystem;
	const auto folder = Test::TempPath("skyrimcoop-dump-test", "");
	fs::remove_all(folder);
	fs::create_directories(folder);
	for (const auto name : { "SkyrimCoop-dump-2026-01-01_00-00-01.dmp", "SkyrimCoop-dump-2026-01-01_00-00-02.dmp", "SkyrimCoop-dump-2026-01-01_00-00-03.dmp",
			 "SkyrimCoop-dump-2026-01-01_00-00-04.dmp", "SkyrimCoop-dump-2026-01-01_00-00-05.dmp.tmp", "mine.dmp" }) {
		std::ofstream{ folder / name } << "old";
	}
	static CrashDump::Writer writer;
	REQUIRE(writer.Prepare(folder));
	auto             kept = std::make_unique<std::string>(OnlyInMemory());
	CONTEXT          context{};
	EXCEPTION_RECORD record{ .ExceptionCode = 0xC0000005, .ExceptionAddress = reinterpret_cast<void*>(&Caught) };
	RtlCaptureContext(&context);
	EXCEPTION_POINTERS    info{ &record, &context };
	CrashReport::Text<96> name;
	DWORD                 error = 0;
	CrashDump::Tries      tries;
	const auto            done = writer.Write(&info, name, error, tries);
	SayTrouble(tries, tries.FirstWorked(), folder, &info);
	CHECK(AsItShould(done, tries));
	if (error != 0) {
		Test::Fail(__FILE__, __LINE__, std::format("error {:#x}", error));
	}
	const auto file = folder / std::string{ name.View() };
	REQUIRE(fs::exists(file));
	const auto all = Read(file);
	CHECK(all.starts_with("MDMP"));
	CHECK((done != CrashDump::Done::kWhole || all.contains(*kept)));
	std::size_t dumps = 0;
	for (const auto& entry : fs::directory_iterator{ folder }) {
		dumps += entry.path().filename().string().starts_with("SkyrimCoop-dump-");
	}
	CHECK(dumps == 3);
	CHECK(!fs::exists(folder / "SkyrimCoop-dump-2026-01-01_00-00-01.dmp"));
	CHECK(fs::exists(folder / "mine.dmp"));

	// One asked for while the game goes on; a crash that comes meanwhile gets its own, after it.
	static std::atomic<int> told{ 0 };
	REQUIRE(writer.Ask(0xE0534347, [](CrashDump::Done a_done, std::string_view, DWORD, const CrashDump::Tries& a_tries) { told = AsItShould(a_done, a_tries) ? 1 : 2; }));
	const auto after = writer.Write(&info, name, error, tries);
	for (int i = 0; i < 500 && told == 0; ++i) {
		Sleep(10);
	}
	CHECK(told == 1);
	CHECK(AsItShould(after, tries));
	CHECK(fs::exists(folder / std::string{ name.View() }));

	// Whoever is told may wait for a lock the crashing thread holds: the crash does not wait for them.
	static const auto go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	static std::atomic<int> telling{ 0 };
	Sleep(20);  // the last one's telling is over
	REQUIRE(writer.Ask(0xE0534347, [](CrashDump::Done, std::string_view, DWORD, const CrashDump::Tries&) {
		telling = 1;
		WaitForSingleObject(go, 20'000);
		telling = 2;
	}));
	for (int i = 0; i < 3000 && telling == 0; ++i) {
		Sleep(10);
	}
	const auto meanwhile = writer.Write(&info, name, error, tries);
	CHECK(telling == 1);
	CHECK(AsItShould(meanwhile, tries));
	CHECK(!writer.Ask(0xE0534347, [](CrashDump::Done, std::string_view, DWORD, const CrashDump::Tries&) {}));  // one at a time
	SetEvent(go);
	for (int i = 0; i < 500 && telling == 1; ++i) {
		Sleep(10);
	}
	fs::remove_all(folder);
}

TEST("crash dump: with no snapshot a game that goes on gets none and is told; a crash gets one of the process itself")
{
	namespace fs = std::filesystem;
	const auto folder = Test::TempPath("skyrimcoop-dump-none", "");
	fs::remove_all(folder);
	static CrashDump::Writer writer;
	REQUIRE(writer.Prepare(folder, &NoSnapshot));
	static std::atomic<int>   told{ 0 };
	static std::atomic<DWORD> why{ 0 };
	REQUIRE(writer.Ask(0xE0534347, [](CrashDump::Done a_done, std::string_view, DWORD a_error, const CrashDump::Tries&) {
		why = a_error;
		told = a_done == CrashDump::Done::kNot ? 1 : 2;
	}));
	for (int i = 0; i < 3000 && told == 0; ++i) {
		Sleep(10);
	}
	CHECK(told == 1);
	CHECK(why == ERROR_NOT_ENOUGH_MEMORY);
	CHECK(fs::is_empty(folder));

	CONTEXT          context{};
	EXCEPTION_RECORD record{ .ExceptionCode = 0xC0000005, .ExceptionAddress = reinterpret_cast<void*>(&Caught) };
	RtlCaptureContext(&context);
	EXCEPTION_POINTERS    info{ &record, &context };
	CrashReport::Text<96> name;
	DWORD                 error = 0;
	CrashDump::Tries      tries;
	const auto            done = writer.Write(&info, name, error, tries);
	SayTrouble(tries, tries.count == 1 && error == 0, folder, &info);  // the process itself at once, as there is no snapshot
	CHECK(AsItShould(done, tries));
	CHECK(error == 0);
	CHECK(fs::exists(folder / std::string{ name.View() }));
	fs::remove_all(folder);
}

TEST("crash dump: where Windows' writer fails on one kind of data the memory is written without it, and it is said")
{
	namespace fs = std::filesystem;
	const auto folder = Test::TempPath("skyrimcoop-dump-fewer", "");
	fs::remove_all(folder);
	static CrashDump::Writer writer;
	static CrashDump::Writer unsnapped;  // where the process itself is written
	REQUIRE(writer.Prepare(folder, &PssCaptureSnapshot, &Failing));
	REQUIRE(unsnapped.Prepare(folder, &NoSnapshot, &Failing));
	const auto       kept = std::make_unique<std::string>(OnlyInMemory());
	CONTEXT          context{};
	EXCEPTION_RECORD record{ .ExceptionCode = 0xC0000005, .ExceptionAddress = reinterpret_cast<void*>(&Caught) };
	RtlCaptureContext(&context);
	EXCEPTION_POINTERS    info{ &record, &context };
	CrashReport::Text<96> name;
	DWORD                 error = 0;
	CrashDump::Tries      tries;
	if (fs::space(folder).available < CrashDump::LEAVE_FREE + (2ull << 30)) {
		Test::Print("  the disk has no room for a dump with the memory in it: not judged\n");
		Test::Checked();
		return;
	}
	const auto files = [&] { return std::distance(fs::directory_iterator{ folder }, fs::directory_iterator{}); };

	// The handles, on the snapshot, and on the process with the crashing thread stopped as the writer faults: it comes back.
	for (const bool faults : { false, true }) {
		failsOn = MiniDumpWithHandleData;
		faultsStopped = faults ? GetCurrentThreadId() : 0;
		const auto done = (faults ? unsnapped : writer).Write(&info, name, error, tries);
		CHECK(done == CrashDump::Done::kWhole);
		CHECK(error == 0);
		REQUIRE(tries.count >= 2);
		CHECK(tries.at[0].snapshot == !faults);
		CHECK(tries.at[0].raised == faults);
		CHECK(tries.at[0].error == 0xC0000005);
		CHECK(tries.at[tries.count - 1].error == 0);
		CHECK(tries.Memory());
		REQUIRE(fs::exists(folder / std::string{ name.View() }));
		CHECK(Read(folder / std::string{ name.View() }).contains(*kept));
		CHECK(files() == 1);  // nothing half written
		CrashReport::Text<2000> text;
		CrashDump::AppendTries(text, tries);
		CHECK(text.View().contains(faults ? "process, everything (0x21A25): faulted, 0xC0000005" : "snapshot, everything (0x21A25): error 0xC0000005"));
		CHECK(text.View().contains("no handles (0x"));
		CHECK(text.View().ends_with(" ms"));
		fs::remove(folder / std::string{ name.View() });
	}

	// The crash's registers, right before a page that can't be read: the writer gets them with room behind.
	faultsStopped = 0;
	failsOn = 0;
	{
		const auto pages = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 64 * 1024, MEM_RESERVE, PAGE_NOACCESS));
		REQUIRE(pages != nullptr);
		REQUIRE(VirtualAlloc(pages, 4096, MEM_COMMIT, PAGE_READWRITE) != nullptr);
		const auto last = reinterpret_cast<CONTEXT*>(pages + 4096 - sizeof(CONTEXT));
		*last = context;
		EXCEPTION_POINTERS atEnd{ &record, last };
		readsOn = true;
		for (const auto of : { &writer, &unsnapped }) {
			CHECK(of->Write(&atEnd, name, error, tries) == CrashDump::Done::kWhole);
			CHECK(!tries.at[0].raised);
			fs::remove(folder / std::string{ name.View() });
		}
		VirtualFree(pages, 0, MEM_RELEASE);

		// Windows' own of a real crash, on a thread whose stack ends right behind them; its extended part goes along.
		static CrashDump::Done  real = CrashDump::Done::kNot;
		static CrashDump::Tries realTries;
		static CrashReport::Text<96> realName;
		static const auto       of = &unsnapped;
		const auto              thread = CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
			const auto write = [](EXCEPTION_POINTERS* a_info) {
				DWORD why = 0;
				extended = a_info->ContextRecord->ContextFlags;
				real = of->Write(a_info, realName, why, realTries);
				return EXCEPTION_EXECUTE_HANDLER;
			};
			__try {
				*reinterpret_cast<volatile int*>(8) = 1;
			} __except (write(GetExceptionInformation())) {
			}
			return 0;
		}, nullptr, 0, nullptr);
		WaitForSingleObject(thread, 60'000);
		CloseHandle(thread);
		CHECK(real == CrashDump::Done::kWhole);
		CHECK(!realTries.at[0].raised);
		CHECK(extended == handed);  // the flags the writer got are the crash's
		fs::remove(folder / std::string{ realName.View() });
		readsOn = false;
	}

	// The crash itself: the dump has the memory and does not name it.
	failsNamed = true;
	for (const auto of : { &writer, &unsnapped }) {
		CHECK(of->Write(&info, name, error, tries) == CrashDump::Done::kWhole);
		CHECK(tries.count >= 2);
		CHECK(Read(folder / std::string{ name.View() }).contains(*kept));
		fs::remove(folder / std::string{ name.View() });
	}
	failsNamed = false;

	// All the memory: the stacks, from the snapshot, stay though the process itself was tried for more after them.
	failsOn = ALL_MEMORY;
	CHECK(writer.Write(&info, name, error, tries) == CrashDump::Done::kSmall);
	CHECK(error == 0);
	CHECK(tries.Memory());
	CHECK(!tries.at[tries.count - 1].snapshot);
	CHECK(Read(folder / std::string{ name.View() }).starts_with("MDMP"));
	CHECK(files() == 1);
	fs::remove(folder / std::string{ name.View() });

	// Every kind but the plainest, which has no flag at all.
	failsOn = 0xFFFFFFFF;
	CHECK(unsnapped.Write(&info, name, error, tries) == CrashDump::Done::kSmall);
	CHECK(tries.count == CrashDump::KINDS.size());
	fs::remove(folder / std::string{ name.View() });
	failsOn = 0;
	fs::remove_all(folder);
}

TEST("crash dump: no try begins that could outlast a crash's wait")
{
	CHECK(CrashDump::MayTry(0, true));
	CHECK(CrashDump::MayTry(CrashDump::MOST_WAIT / 3 - 1, true));
	CHECK(!CrashDump::MayTry(CrashDump::MOST_WAIT / 3, true));
	CHECK(CrashDump::MayTry(CrashDump::MOST_WAIT / 3, false));
	CHECK(!CrashDump::MayTry(CrashDump::MOST_WAIT / 3 * 2, false));
}

TEST("crash dump: room is left on the disk")
{
	CHECK(CrashDump::Fits(20ull << 30, 8ull << 30));
	CHECK(!CrashDump::Fits(17ull << 30, 8ull << 30));
	CHECK(!CrashDump::Fits(5ull << 30, 0));
}

#endif
