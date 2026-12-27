#pragma once

#include "CrashReport.h"
#include "PoolRules.h"
#include "StackDepot.h"

#include <Windows.h>
#include <Psapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

// The memory guard: every block the game's pool of small blocks gives out and takes back is written down, and a free or a
// write that breaks the pool is named when it is seen, with who made the block and who freed it (docs/DESIGN.md, "The
// memory guard"). For test runs only. The pool and its functions are handed in, so the tests run it on a pool of their
// own. PoolRules.h has the rules.
//
// A freed block is kept back until HOLD bytes of its size have been freed after it, then compared and given to the pool.
// A second free is reported and goes no further: handing it on would break the pool's list. So a finding must always
// fail the run it is seen in; the caller's sink sees to that.
namespace PoolGuard
{
	using PoolRules::Finding;
	using PoolRules::Mode;
	using PoolRules::Record;
	using PoolRules::State;

	using AllocFn = void* (*)(void* a_pool, std::size_t a_size, std::uint32_t a_align);
	using FreeFn = void (*)(void* a_pool, void** a_block);

	inline constexpr std::uint32_t HOLD = 512 * 1024;  // bytes of each size kept back
	inline constexpr std::uint32_t SIZES = PoolRules::LARGEST / 8;

	// Where the pool's own fields are (+CE9970).
	inline constexpr std::size_t POOL_RESERVED = 0x1230;
	inline constexpr std::size_t POOL_BASE = 0x1238;
	inline constexpr std::size_t POOL_END = 0x1248;  // of what is committed

	// A block as it was when something was found, or as a crash report asks about it.
	struct Seen
	{
		std::uintptr_t      block = 0;
		std::uint32_t       offset = 0;  // the address asked about, from the block's start; a write's first changed bytes
		State               state = State::kUnknown;
		std::uint32_t       size = 0;
		std::uint32_t       asked = 0;
		std::uint32_t       madeThread = 0;
		std::uint32_t       madeAt = 0;
		std::uint32_t       freedThread = 0;
		std::uint32_t       freedAt = 0;
		StackDepot::Stack made;
		StackDepot::Stack freed;
	};

	struct Report
	{
		Finding             what = Finding::kNone;
		Seen                seen;
		std::uint32_t       thread = 0;  // that it was seen on, where it was and when
		std::uint32_t       at = 0;
		StackDepot::Stack here;
		std::uint64_t       was = 0;  // a write's
		std::uint64_t       is = 0;
		bool                compared = false;  // was is known
		bool                released = false;  // all that changed is a count, released once too often (PoolRules::ReleasedOnceMore)
	};
	using Sink = void (*)(const Report& a_report);

	struct Counts
	{
		std::uint64_t made = 0;
		std::uint64_t freed = 0;
		std::uint64_t unknown = 0;     // freed, and made before the guard was in
		std::uint64_t slowStacks = 0;  // that Windows had to walk
		std::uint64_t found = 0;
		std::uint64_t pages = 0;       // blocks that got a page of their own
		std::uint64_t noPage = 0;      // that should have
		std::uint32_t stacks = 0;
		double        seconds = 0;      // spent in the guard, on all threads and on the main one
		double        mainSeconds = 0;
	};

	class Guard
	{
	public:
		// a_pageSize: kPage's, a size of the pool's (a multiple of 8 up to 512). False: Windows gave no memory for it.
		bool Start(Mode a_mode, std::uint32_t a_pageSize, Sink a_sink, std::uint32_t a_mainThread)
		{
			sink = a_sink;
			mainThread = a_mainThread;
			startedAt = GetTickCount64();
			LARGE_INTEGER frequency{};
			QueryPerformanceFrequency(&frequency);
			ticksPerSecond = static_cast<double>(frequency.QuadPart);
			if (!depot.Make()) {
				return false;
			}
			holds = static_cast<Hold*>(VirtualAlloc(nullptr, sizeof(Hold) * (SIZES + 1), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
			if (!holds) {
				return false;
			}
			if (a_mode == Mode::kPage) {
				pageSize = a_pageSize;
				blockPages = reinterpret_cast<std::uintptr_t>(VirtualAlloc(nullptr, BLOCK_PAGES * STRIDE, MEM_RESERVE, PAGE_NOACCESS));
				pageRecords = static_cast<Record*>(VirtualAlloc(nullptr, BLOCK_PAGES * sizeof(Record), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
				if (!blockPages || !pageRecords) {
					return false;
				}
			}
			mode = a_mode;
			return true;
		}

		[[nodiscard]] Mode Now() const { return mode; }
		[[nodiscard]] std::uint32_t PageSize() const { return pageSize; }

		// The pool's two functions. a_from: _AddressOfReturnAddress() of the function put in their place.
		void* Alloc(void* a_pool, std::size_t a_size, std::uint32_t a_align, AllocFn a_original, const void* a_from)
		{
			if (inside || !Ready(a_pool)) {
				return a_original(a_pool, a_size, a_align);
			}
			if (pageSize != 0 && Rounded(a_size, a_align) == pageSize) {
				const Timed timed{ *this };
				if (const auto block = AllocPage(a_size, a_align, a_from)) {
					return block;
				}
			}
			const auto block = a_original(a_pool, a_size, a_align);
			if (block) {
				const Timed timed{ *this };
				Made(block, a_size, a_from);
			}
			return block;
		}

		void Free(void* a_pool, void** a_block, FreeFn a_original, const void* a_from)
		{
			if (inside || !*a_block || !Ready(a_pool)) {
				a_original(a_pool, a_block);
				return;
			}
			const auto block = *a_block;
			void*      give = nullptr;
			{
				const Timed timed{ *this };
				give = InPages(block) ? FreePage(block, a_from) : Freed(block, a_from);
			}
			if (give) {
				a_original(a_pool, &give);
			}
			*a_block = nullptr;  // as the pool's own free leaves it
		}

		// Whether a block has a page of its own, for the pool's "is this mine" (+CEA520) and "how large" (+CEA3F0).
		[[nodiscard]] bool InPages(const void* a_address) const
		{
			return blockPages != 0 && reinterpret_cast<std::uintptr_t>(a_address) - blockPages < BLOCK_PAGES * STRIDE;
		}

		// What is known of the block an address is in. No lock, and no memory but the guard's own and the pool's headers.
		[[nodiscard]] std::optional<Seen> About(std::uintptr_t a_address) const
		{
			if (InPages(reinterpret_cast<const void*>(a_address))) {
				const auto  slot = (a_address - blockPages) / STRIDE;
				const auto& record = pageRecords[slot];
				if (record.state == State::kUnknown) {
					return std::nullopt;
				}
				return Look(record, blockPages + slot * STRIDE + record.inSlot, a_address);
			}
			const auto place = Find(a_address);
			if (!place) {
				return std::nullopt;
			}
			const auto& header = HeaderAt(*place);
			if (header.size == 0 || header.size > PoolRules::LARGEST || header.size % 8 != 0) {
				return std::nullopt;
			}
			const auto  slot = place->inPage / header.size;
			const auto  block = place->start + slot * header.size;
			const auto* record = RecordAt(*place, slot, false);
			if (!record) {
				return Seen{ .block = block, .offset = static_cast<std::uint32_t>(a_address - block), .size = header.size };
			}
			auto seen = Look(*record, block, a_address);
			seen.size = header.size;
			return seen;
		}

		[[nodiscard]] Counts Count() const
		{
			Counts all;
			std::uint64_t ticks = 0;
			for (const auto& share : shares) {
				all.made += share.made.load(std::memory_order_relaxed);
				all.freed += share.freed.load(std::memory_order_relaxed);
				all.unknown += share.unknown.load(std::memory_order_relaxed);
				all.slowStacks += share.slow.load(std::memory_order_relaxed);
				ticks += share.ticks.load(std::memory_order_relaxed);
			}
			all.found = found.load();
			all.pages = pagesGiven.load();
			all.noPage = noPage.load();
			all.stacks = depot.Kept();
			all.seconds = static_cast<double>(ticks) * SAMPLE / ticksPerSecond;
			all.mainSeconds = static_cast<double>(mainTicks.load()) * SAMPLE / ticksPerSecond;
			return all;
		}

		[[nodiscard]] std::uint32_t Milliseconds() const { return static_cast<std::uint32_t>(GetTickCount64() - startedAt); }

		// Everything kept back, compared and given to the pool: for the tests, and for a planted write to be seen at once.
		void Flush(void* a_pool, FreeFn a_original)
		{
			for (std::uint32_t size = 8; holds && size <= PoolRules::LARGEST; size += 8) {
				for (;;) {
					void* give = nullptr;
					{
						const Timed timed{ *this };
						give = Push(size, nullptr);
					}
					if (!give) {
						break;
					}
					a_original(a_pool, &give);
				}
			}
		}

	private:
		static constexpr std::uint32_t  SAMPLE = 64;  // one call in so many is timed
		static constexpr std::uintptr_t OS_PAGE = 0x1000;
		static constexpr std::uintptr_t STRIDE = 2 * OS_PAGE;  // a block's page, and one that is never there
		static constexpr std::uintptr_t BLOCK_PAGES = 1 << 21;
		static constexpr std::uintptr_t RECORDS = PoolRules::SLOTS * sizeof(Record);  // of a page of the pool

		// The blocks of one size that are kept back, oldest first, and what each held as it was freed.
		struct Hold
		{
			SRWLOCK       lock;
			std::uint32_t first;
			std::uint32_t count;
			std::uint32_t room;
			void**        blocks;
			std::uint8_t* copies;
		};

		struct alignas(64) Share
		{
			std::atomic<std::uint64_t> made{ 0 };
			std::atomic<std::uint64_t> freed{ 0 };
			std::atomic<std::uint64_t> unknown{ 0 };
			std::atomic<std::uint64_t> slow{ 0 };
			std::atomic<std::uint64_t> ticks{ 0 };
			std::uint64_t              rest[3]{};  // threads next to each other share no cache line
		};

		// Marks this thread as in the guard (what the guard itself makes and frees is not looked at) and times one in SAMPLE.
		struct Timed
		{
			explicit Timed(Guard& a_guard) :
				guard(a_guard)
			{
				inside = true;
				if (++calls % SAMPLE == 0) {
					LARGE_INTEGER now{};
					QueryPerformanceCounter(&now);
					from = now.QuadPart;
				}
			}
			~Timed()
			{
				if (from != 0) {
					LARGE_INTEGER now{};
					QueryPerformanceCounter(&now);
					const auto took = static_cast<std::uint64_t>(now.QuadPart - from);
					guard.Mine().ticks.fetch_add(took, std::memory_order_relaxed);
					if (GetCurrentThreadId() == guard.mainThread) {
						guard.mainTicks.fetch_add(took, std::memory_order_relaxed);
					}
				}
				inside = false;
			}
			Timed(const Timed&) = delete;
			Timed& operator=(const Timed&) = delete;

			Guard&   guard;
			LONGLONG from = 0;
		};

		static std::size_t Rounded(std::size_t a_size, std::uint32_t a_align)
		{
			const std::size_t align = (std::max)(a_align, 8u);
			return (std::max)((a_size + align - 1) & ~(align - 1), std::size_t{ 8 });
		}

		template <class T>
		static T Field(const void* a_pool, std::size_t a_at)
		{
			return *reinterpret_cast<const volatile T*>(static_cast<const std::uint8_t*>(a_pool) + a_at);
		}

		Share& Mine() { return shares[(GetCurrentThreadId() >> 2) % shares.size()]; }

		// The room for the records, once, when the pool is first seen: it may be made after the guard went in.
		bool Ready(void* a_pool)
		{
			const auto known = pool.load(std::memory_order_acquire);
			if (known) {
				return known == a_pool;
			}
			if (mode == Mode::kOff || failed.load(std::memory_order_relaxed)) {
				return false;
			}
			AcquireSRWLockExclusive(&startLock);
			if (!pool.load(std::memory_order_relaxed)) {
				base = Field<std::uintptr_t>(a_pool, POOL_BASE);
				const auto segments = (static_cast<std::uintptr_t>(Field<std::uint32_t>(a_pool, POOL_RESERVED)) + PoolRules::SEGMENT - 1) / PoolRules::SEGMENT;
				pages = (std::max)(segments, std::uintptr_t{ 1 }) * (PoolRules::SEGMENT / PoolRules::PAGE);
				records = base ? static_cast<std::uint8_t*>(VirtualAlloc(nullptr, pages * RECORDS, MEM_RESERVE, PAGE_READWRITE)) : nullptr;
				ready = records ? static_cast<std::atomic<std::uint8_t>*>(VirtualAlloc(nullptr, pages, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) : nullptr;
				cuts = ready ? static_cast<std::atomic<std::uint32_t>*>(VirtualAlloc(nullptr, pages * sizeof(*cuts), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) : nullptr;
				if (cuts) {
					pool.store(a_pool, std::memory_order_release);
				} else {
					failed = true;
				}
			}
			ReleaseSRWLockExclusive(&startLock);
			return pool.load(std::memory_order_acquire) == a_pool;
		}

		[[nodiscard]] std::optional<PoolRules::Place> Find(std::uintptr_t a_address) const
		{
			const auto owner = pool.load(std::memory_order_acquire);
			if (!owner || a_address >= Field<std::uintptr_t>(owner, POOL_END)) {
				return std::nullopt;
			}
			const auto place = PoolRules::Locate(base, a_address);
			return place && place->page < pages ? place : std::nullopt;
		}

		static const PoolRules::PageHeader& HeaderAt(const PoolRules::Place& a_place) { return *reinterpret_cast<const PoolRules::PageHeader*>(a_place.header); }

		// Which cut of its page a block of a_size is in. The caller has such a block, so the page cannot be cut anew meanwhile.
		std::uint8_t CutOf(std::uint32_t a_page, std::uint16_t a_size)
		{
			auto seen = cuts[a_page].load(std::memory_order_relaxed);
			auto now = PoolRules::CutAfter(seen, a_size);
			while (now != seen && !cuts[a_page].compare_exchange_weak(seen, now, std::memory_order_relaxed)) {
				now = PoolRules::CutAfter(seen, a_size);
			}
			return static_cast<std::uint8_t>(now >> 16);
		}

		// The record of a page's block, its memory taken from Windows as the page is first seen. The smallest blocks need ten
		// of Windows' pages for a page's records, blocks of 176 bytes one: taken by eighths of the most.
		Record* RecordAt(const PoolRules::Place& a_place, std::uint32_t a_slot, bool a_make) const
		{
			const auto from = records + a_place.page * RECORDS;
			const auto part = a_slot / (PoolRules::SLOTS / 8);
			const auto bit = static_cast<std::uint8_t>(1u << part);
			if ((ready[a_place.page].load(std::memory_order_acquire) & bit) == 0) {
				if (!a_make || !VirtualAlloc(from + part * (RECORDS / 8), RECORDS / 8, MEM_COMMIT, PAGE_READWRITE)) {
					return nullptr;
				}
				ready[a_place.page].fetch_or(bit, std::memory_order_release);
			}
			return reinterpret_cast<Record*>(from) + a_slot;
		}

		[[nodiscard]] std::uint32_t StackHere(const void* a_from)
		{
			StackDepot::Stack stack;
			if (!StackDepot::Walk(stack, a_from)) {
				Mine().slow.fetch_add(1, std::memory_order_relaxed);
			}
			return depot.Put(stack);
		}

		[[nodiscard]] Seen Look(const Record& a_record, std::uintptr_t a_block, std::uintptr_t a_address) const
		{
			return { .block = a_block,
				.offset = static_cast<std::uint32_t>(a_address - a_block),
				.state = a_record.state,
				.size = a_record.size,
				.asked = a_record.asked,
				.madeThread = a_record.madeThread,
				.madeAt = a_record.madeAt,
				.freedThread = a_record.freedThread,
				.freedAt = a_record.freedAt,
				.made = depot.Get(a_record.madeStack),
				.freed = depot.Get(a_record.freedStack) };
		}

		// a_from null: seen where it did not happen (a block kept back is looked at as another is freed).
		void Say(Finding a_what, const Seen& a_seen, const void* a_from, std::uint64_t a_was = 0, std::uint64_t a_is = 0, bool a_compared = false, bool a_released = false)
		{
			found.fetch_add(1);
			Report report{ .what = a_what, .seen = a_seen, .thread = GetCurrentThreadId(), .at = Milliseconds(), .was = a_was, .is = a_is, .compared = a_compared, .released = a_released };
			if (a_from) {
				StackDepot::Walk(report.here, a_from);
			}
			if (sink) {
				sink(report);
			}
		}

		void WriteMade(Record& a_record, std::uint16_t a_size, std::size_t a_asked, const void* a_from)
		{
			a_record.size = a_size;
			a_record.asked = static_cast<std::uint16_t>(a_asked);
			a_record.checked = 0;
			a_record.madeStack = StackHere(a_from);
			a_record.madeThread = GetCurrentThreadId();
			a_record.madeAt = Milliseconds();
			a_record.freedStack = 0;
			a_record.freedThread = 0;
			a_record.freedAt = 0;
			a_record.state.store(State::kLive, std::memory_order_release);
		}

		// The pool gave out a_block.
		void Made(void* a_block, std::size_t a_asked, const void* a_from)
		{
			const auto address = reinterpret_cast<std::uintptr_t>(a_block);
			const auto place = Find(address);
			if (!place) {
				return;
			}
			const auto header = HeaderAt(*place);
			if (PoolRules::JudgeAddress(header, place->inPage) != Finding::kNone) {
				return Say(Finding::kListBroken, About(address).value_or(Seen{ .block = address }), a_from);
			}
			const auto cut = CutOf(place->page, header.size);
			const auto record = RecordAt(*place, place->inPage / header.size, true);
			if (!record) {
				return;
			}
			const auto state = record->state.load(std::memory_order_acquire);
			if (const auto what = PoolRules::JudgeGiven(state, record->size, header.size); what != Finding::kNone) {
				Say(what, Look(*record, address, address), a_from);
			} else if (state == State::kFreed && record->size == header.size && record->checked == cut) {
				const auto now = PoolRules::Sum(a_block, header.size);
				if (now != 0 && now != record->sum) {
					Say(Finding::kWrittenAfterFree, Look(*record, address, address + 8), nullptr, 0, PoolRules::Word(a_block, 8));
				}
			}
			// What the pool gives out next from this page is what this block's first 8 bytes said.
			if (const auto next = HeaderAt(*place).firstFree; !PoolRules::NextFits(next, place->start, header.size, header.blocks)) {
				Say(Finding::kListBroken, Look(*record, address, address), nullptr, 0, next);
			}
			WriteMade(*record, header.size, a_asked, a_from);
			Mine().made.fetch_add(1, std::memory_order_relaxed);
		}

		// a_block is freed: what goes back to the pool in its stead, if anything.
		void* Freed(void* a_block, const void* a_from)
		{
			const auto address = reinterpret_cast<std::uintptr_t>(a_block);
			const auto place = Find(address);
			if (!place) {
				Say(Finding::kWrongAddress, Seen{ .block = address }, a_from);
				return nullptr;
			}
			const auto header = HeaderAt(*place);
			if (const auto what = PoolRules::JudgeAddress(header, place->inPage); what != Finding::kNone) {
				Say(what, About(address).value_or(Seen{ .block = address }), a_from);
				return nullptr;
			}
			const auto record = RecordAt(*place, place->inPage / header.size, true);
			if (!record) {
				return a_block;  // no memory to write it down
			}
			if (!Take(*record, header.size, address, a_from)) {
				return nullptr;
			}
			record->size = header.size;
			WriteFreed(*record, a_from);
			if (mode == Mode::kMark) {
				for (std::uint32_t at = 0; at < header.size; at += 8) {
					std::memcpy(static_cast<std::uint8_t*>(a_block) + at, &PoolRules::MARK, 8);
				}
			} else {
				// As the pool's free would have it: whoever still reads the block finds what they would without the guard.
				const auto next = header.firstFree;
				std::memcpy(a_block, &next, sizeof(next));
			}
			record->state.store(State::kHeld, std::memory_order_release);
			return Push(header.size, a_block);
		}

		// This free is the block's one: of two at once only one gets it.
		bool Take(Record& a_record, std::uint16_t a_size, std::uintptr_t a_block, const void* a_from)
		{
			auto state = a_record.state.load(std::memory_order_acquire);
			for (;;) {
				if (const auto what = PoolRules::JudgeFree(state, a_record.size, a_size); what != Finding::kNone) {
					for (int wait = 0; wait < 1000 && a_record.state.load(std::memory_order_acquire) == State::kFreeing; ++wait) {
						YieldProcessor();  // the first free is still writing down who it is
					}
					Say(what, Look(a_record, a_block, a_block), a_from);
					return false;
				}
				if (a_record.state.compare_exchange_weak(state, State::kFreeing, std::memory_order_acq_rel)) {
					if (state == State::kUnknown) {
						Mine().unknown.fetch_add(1, std::memory_order_relaxed);
					}
					return true;
				}
			}
		}

		void WriteFreed(Record& a_record, const void* a_from)
		{
			a_record.freedStack = StackHere(a_from);
			a_record.freedThread = GetCurrentThreadId();
			a_record.freedAt = Milliseconds();
			Mine().freed.fetch_add(1, std::memory_order_relaxed);
		}

		// a_block kept back, and the oldest of its size taken out, looked at and returned when there are enough. Null: the
		// oldest is taken out all the same.
		void* Push(std::uint32_t a_size, void* a_block)
		{
			auto&                                       hold = holds[a_size / 8];
			std::array<std::uint8_t, PoolRules::LARGEST> was{};
			std::array<std::uint8_t, PoolRules::LARGEST> is{};
			void*                                       out = nullptr;
			std::optional<std::uint32_t>                changed;
			AcquireSRWLockExclusive(&hold.lock);
			if (!hold.blocks && a_block) {
				const auto room = HOLD / a_size;
				const auto bytes = room * sizeof(void*) + (mode == Mode::kMark ? 0 : room * a_size);
				if (const auto memory = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))) {
					hold.room = room;
					hold.copies = mode == Mode::kMark ? nullptr : memory + room * sizeof(void*);
					hold.blocks = reinterpret_cast<void**>(memory);
				}
			}
			if (hold.room == 0) {
				ReleaseSRWLockExclusive(&hold.lock);
				return a_block;
			}
			if (hold.count != 0 && (hold.count == hold.room || !a_block)) {
				out = hold.blocks[hold.first];
				for (std::uint32_t at = 0; !hold.copies && at < a_size; at += 8) {
					std::memcpy(was.data() + at, &PoolRules::MARK, 8);
				}
				const auto copy = hold.copies ? hold.copies + hold.first * static_cast<std::size_t>(a_size) : was.data();
				changed = PoolRules::Differs(out, copy, a_size);
				if (changed) {
					std::memcpy(is.data(), out, a_size);
					std::memmove(was.data(), copy, a_size);
				}
				hold.first = (hold.first + 1) % hold.room;
				--hold.count;
			}
			if (a_block) {
				const auto at = (hold.first + hold.count) % hold.room;
				hold.blocks[at] = a_block;
				if (hold.copies) {
					std::memcpy(hold.copies + at * static_cast<std::size_t>(a_size), a_block, a_size);
				}
				++hold.count;
			}
			ReleaseSRWLockExclusive(&hold.lock);
			if (!out) {
				return nullptr;
			}
			const auto address = reinterpret_cast<std::uintptr_t>(out);
			const auto place = Find(address);
			const auto record = place ? RecordAt(*place, place->inPage / a_size, false) : nullptr;
			if (!record) {
				return out;
			}
			if (changed) {
				Say(Finding::kWrittenAfterFree, Look(*record, address, address + *changed), nullptr, PoolRules::Word(was.data(), *changed), PoolRules::Word(is.data(), *changed), true,
					PoolRules::ReleasedOnceMore(is.data(), was.data(), a_size));
			}
			record->sum = PoolRules::Sum(out, a_size);
			record->checked = CutOf(place->page, static_cast<std::uint16_t>(a_size));
			record->state.store(State::kFreed, std::memory_order_release);
			return out;
		}

		// A block at the end of a page of its own: what writes past its end faults too. Its address is not used again until
		// every other page of BLOCK_PAGES has been.
		void* AllocPage(std::size_t a_asked, std::uint32_t a_align, const void* a_from)
		{
			for (int tries = 0; tries < 64; ++tries) {
				const auto slot = nextPage.fetch_add(1, std::memory_order_relaxed) % BLOCK_PAGES;
				auto&      record = pageRecords[slot];
				auto       state = record.state.load(std::memory_order_acquire);
				if ((state != State::kUnknown && state != State::kFreed) || !record.state.compare_exchange_strong(state, State::kFreeing, std::memory_order_acq_rel)) {
					continue;
				}
				const auto page = blockPages + slot * STRIDE;
				if (!VirtualAlloc(reinterpret_cast<void*>(page), OS_PAGE, MEM_COMMIT, PAGE_READWRITE)) {
					record.state.store(state, std::memory_order_release);
					break;
				}
				record.inSlot = static_cast<std::uint16_t>((OS_PAGE - pageSize) & ~(static_cast<std::uintptr_t>((std::max)(a_align, 8u)) - 1));
				WriteMade(record, static_cast<std::uint16_t>(pageSize), a_asked, a_from);
				Mine().made.fetch_add(1, std::memory_order_relaxed);
				pagesGiven.fetch_add(1, std::memory_order_relaxed);
				return reinterpret_cast<void*>(page + record.inSlot);
			}
			noPage.fetch_add(1, std::memory_order_relaxed);
			return nullptr;
		}

		void* FreePage(void* a_block, const void* a_from)
		{
			const auto address = reinterpret_cast<std::uintptr_t>(a_block);
			const auto slot = (address - blockPages) / STRIDE;
			auto&      record = pageRecords[slot];
			const auto page = blockPages + slot * STRIDE;
			if (record.state.load(std::memory_order_acquire) == State::kUnknown || address != page + record.inSlot) {
				Say(Finding::kWrongAddress, Look(record, page + record.inSlot, address), a_from);
			} else if (Take(record, static_cast<std::uint16_t>(pageSize), address, a_from)) {
				WriteFreed(record, a_from);
				VirtualFree(reinterpret_cast<void*>(page), OS_PAGE, MEM_DECOMMIT);  // whoever touches it now faults where they do
				record.state.store(State::kFreed, std::memory_order_release);
			}
			return nullptr;
		}

		static inline thread_local bool          inside = false;
		static inline thread_local std::uint32_t calls = 0;

		Mode                       mode = Mode::kOff;
		std::uint32_t              pageSize = 0;
		std::uint32_t              mainThread = 0;
		Sink                       sink = nullptr;
		std::uint64_t              startedAt = 0;
		double                     ticksPerSecond = 1;
		SRWLOCK                    startLock = SRWLOCK_INIT;
		std::atomic<void*>         pool{ nullptr };
		std::atomic<bool>          failed{ false };
		std::uintptr_t             base = 0;
		std::uintptr_t             pages = 0;
		std::uint8_t*              records = nullptr;
		std::atomic<std::uint8_t>* ready = nullptr;  // for each page, the eighths of its records that are there
		std::atomic<std::uint32_t>* cuts = nullptr;  // for each page, PoolRules::CutAfter's
		Hold*                      holds = nullptr;
		std::uintptr_t             blockPages = 0;
		Record*                    pageRecords = nullptr;
		std::atomic<std::uint64_t> nextPage{ 0 };
		std::atomic<std::uint64_t> pagesGiven{ 0 };
		std::atomic<std::uint64_t> noPage{ 0 };
		std::atomic<std::uint64_t> found{ 0 };
		std::atomic<std::uint64_t> mainTicks{ 0 };
		std::array<Share, 64>      shares{};
		StackDepot::Depot          depot;
	};

	// --- what a finding and a crash say ---

	// A code address as module+offset, by system calls only: neither the loader's lock nor the heap.
	inline CrashReport::Where NameOf(std::uintptr_t a_address, std::array<char, 64>& a_name)
	{
		CrashReport::Where       where{ .address = a_address };
		MEMORY_BASIC_INFORMATION info{};
		wchar_t                  path[512];
		if (a_address < 0x10000 || VirtualQuery(reinterpret_cast<void*>(a_address), &info, sizeof(info)) != sizeof(info) || info.Type != MEM_IMAGE) {
			return where;
		}
		const auto length = GetMappedFileNameW(GetCurrentProcess(), info.AllocationBase, path, static_cast<DWORD>(std::size(path)));
		if (length == 0 || length >= std::size(path) - 1) {
			return where;
		}
		where.module = { a_name.data(), CrashReport::ModuleNameInto({ path, length }, a_name) };
		where.offset = a_address - reinterpret_cast<std::uintptr_t>(info.AllocationBase);
		return where;
	}

	template <std::size_t N>
	void AppendStack(CrashReport::Text<N>& a_text, const StackDepot::Stack& a_stack)
	{
		if (a_stack.count == 0) {
			a_text.Append(" (its callers are not known)");
		}
		for (std::uint32_t i = 0; i < a_stack.count; ++i) {
			std::array<char, 64> name{};
			a_text.Append(i == 0 ? " " : " < ");
			CrashReport::AppendWhere(a_text, NameOf(a_stack.at[i], name));
		}
	}

	template <std::size_t N>
	void AppendWho(CrashReport::Text<N>& a_text, std::string_view a_what, std::uint32_t a_thread, std::uint32_t a_at, std::uint32_t a_now, const StackDepot::Stack& a_stack)
	{
		a_text.Append("\n  ");
		a_text.Append(a_what);
		a_text.Append(" on thread ");
		a_text.AppendDec(a_thread);
		a_text.Append(", ");
		a_text.AppendDec(a_now - a_at);
		a_text.Append(" ms before:");
		AppendStack(a_text, a_stack);
	}

	template <std::size_t N>
	void AppendSeen(CrashReport::Text<N>& a_text, const Seen& a_seen, std::uint32_t a_now)
	{
		a_text.AppendDec(a_seen.size);
		a_text.Append(" bytes at ");
		a_text.AppendHex(a_seen.block);
		if (a_seen.asked != 0) {
			a_text.Append(" (asked for ");
			a_text.AppendDec(a_seen.asked);
			a_text.Append(")");
		}
		switch (a_seen.state) {
		case State::kLive:
			a_text.Append(", in use");
			break;
		case State::kFreeing:
			a_text.Append(", being freed");
			break;
		case State::kHeld:
			a_text.Append(", freed and kept back");
			break;
		case State::kFreed:
			a_text.Append(", freed");
			break;
		default:
			a_text.Append(", never seen made or freed since the guard went in");
			break;
		}
		if (a_seen.madeThread != 0) {
			AppendWho(a_text, "made", a_seen.madeThread, a_seen.madeAt, a_now, a_seen.made);
		} else if (a_seen.state != State::kUnknown) {
			a_text.Append("\n  made before the guard went in");
		}
		if (a_seen.freedThread != 0) {
			AppendWho(a_text, "freed", a_seen.freedThread, a_seen.freedAt, a_now, a_seen.freed);
		}
	}

	template <std::size_t N>
	void AppendReport(CrashReport::Text<N>& a_text, const Report& a_report)
	{
		a_text.Append(PoolRules::Name(a_report.what));
		a_text.Append(": ");
		AppendSeen(a_text, a_report.seen, a_report.at);
		switch (a_report.what) {
		case Finding::kFreedTwice:
			AppendWho(a_text, "freed again (and not handed on)", a_report.thread, a_report.at, a_report.at, a_report.here);
			break;
		case Finding::kWrongAddress:
			a_text.Append("\n  the address given is ");
			a_text.AppendDec(a_report.seen.offset);
			a_text.Append(" bytes into it");
			AppendWho(a_text, "freed so (and not handed on)", a_report.thread, a_report.at, a_report.at, a_report.here);
			break;
		case Finding::kWrittenAfterFree:
			if (a_report.compared) {
				a_text.Append("\n  the 8 bytes at ");
				a_text.AppendDec(a_report.seen.offset);
				a_text.Append(" were ");
				a_text.AppendHex(a_report.was);
				a_text.Append(" and are ");
				a_text.AppendHex(a_report.is);
			} else {
				a_text.Append("\n  after the guard gave it back; its second 8 bytes are ");
				a_text.AppendHex(a_report.is);
			}
			a_text.Append(". Who wrote is not known (sMemoryGuard = page, with this size, stops them in the act)");
			break;
		case Finding::kListBroken:
			a_text.Append("\n  the next free block is said to be at ");
			a_text.AppendHex(a_report.is);
			a_text.Append(": the freed block's first 8 bytes were written over");
			break;
		case Finding::kGivenWhileInUse:
			AppendWho(a_text, "given out again", a_report.thread, a_report.at, a_report.at, a_report.here);
			break;
		default:
			break;
		}
	}
}
