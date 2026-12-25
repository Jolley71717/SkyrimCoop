#pragma once

#include "PoolGuard.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

// The memory guard for what the pool of small blocks does not hold: the game's heaps (MemoryHeap, its functions at +1A22590),
// where every block over 512 bytes lies, a whole Character (0x2B8 bytes) among them. A free is judged by the heap's own
// headers, under the heap's own lock, before the heap has it: a second free and a wrong address are reported and go no
// further. A record beside it says who made the block and who freed it. Nothing is kept back or compared here, so a write
// after the free is not found. For test runs only (docs/DESIGN.md, "The memory guard").
//
// The heap, as read in 1.7.104 (allocate +CEC380, free +CE8530, merge +CECD00): blocks back to back, each behind a header of
// 32 bytes with its size (top bits: 1 << 62 free, 1 << 61 not all of it there) and the header before it.
namespace HeapRules
{
	using PoolRules::Finding;
	using PoolRules::State;

	inline constexpr std::uintptr_t HEADER = 0x20;
	inline constexpr std::uint64_t  FREE = 1ull << 62;
	inline constexpr std::uint64_t  SIZE = 0x1FFFFFFFFFFFFFFF;

	// A heap's own fields (+CEC380): its lock at +8.
	inline constexpr std::size_t LOCK = 0x08;
	inline constexpr std::size_t USED = 0x68;
	inline constexpr std::size_t BASE = 0x80;
	inline constexpr std::size_t FIRST = 0x90;
	inline constexpr std::size_t LAST = 0x98;

	struct Heap
	{
		std::uintptr_t base = 0;
		std::uintptr_t used = 0;   // bytes from the base
		std::uintptr_t first = 0;  // the first header and the last
		std::uintptr_t last = 0;
	};

	enum class Block : std::uint8_t
	{
		kNone,  // no block begins there
		kLive,
		kFree,
	};

	[[nodiscard]] inline std::uint64_t Word(std::uintptr_t a_at)
	{
		std::uint64_t word = 0;
		std::memcpy(&word, reinterpret_cast<const void*>(a_at), sizeof(word));
		return word;
	}

	// The room of the block behind a header, as the heap counts it.
	[[nodiscard]] inline std::uint64_t SizeAt(std::uintptr_t a_header) { return ((Word(a_header) & SIZE) + 15) & ~15ull; }

	// What begins at a_block. The headers on both sides must agree with it, as the heap's merging needs them to.
	[[nodiscard]] inline Block At(const Heap& a_heap, std::uintptr_t a_block)
	{
		const auto end = a_heap.base + a_heap.used;
		if (a_block % 16 != 0 || a_block < a_heap.base + HEADER || a_block > end) {
			return Block::kNone;
		}
		const auto header = a_block - HEADER;
		const auto size = SizeAt(header);
		if (size > end - a_block) {
			return Block::kNone;
		}
		const auto before = Word(header + 8);
		if (before == 0 ? header != a_heap.first : before < a_heap.base || before >= header || before % 16 != 0 || before + HEADER + SizeAt(before) != header) {
			return Block::kNone;
		}
		const auto after = a_block + size;
		if (header != a_heap.last && (after + HEADER > end || Word(after + 8) != header)) {
			return Block::kNone;
		}
		return (Word(header) & FREE) != 0 ? Block::kFree : Block::kLive;
	}

	// The block a_address lies in, by going through the heap: only for a finding's words. 0: none.
	[[nodiscard]] inline std::uintptr_t Around(const Heap& a_heap, std::uintptr_t a_address)
	{
		const auto end = a_heap.base + a_heap.used;
		for (auto header = a_heap.first; header >= a_heap.base && header + HEADER <= end && header <= a_address;) {
			const auto next = header + HEADER + SizeAt(header);
			if (a_address < next) {
				return header + HEADER;
			}
			if (header == a_heap.last) {
				break;
			}
			header = next;
		}
		return 0;
	}

	// A free of what a_block says begins there; a_state: what the record says of the address. What the heap says goes
	// first: a block it holds as in use may be freed, whatever was seen of it.
	[[nodiscard]] constexpr Finding JudgeFree(Block a_block, State a_state)
	{
		if (a_block == Block::kLive) {
			return Finding::kNone;
		}
		return a_block == Block::kFree || a_state == State::kFreed ? Finding::kFreedTwice : Finding::kWrongAddress;
	}
}

namespace HeapGuard
{
	using PoolRules::Finding;
	using PoolRules::State;

	using AllocFn = void* (*)(void* a_heap, std::size_t a_size, std::uint32_t a_align);
	using FreeFn = void (*)(void* a_heap, void* a_block, std::uint64_t a_3);

	struct Counts
	{
		std::uint64_t made = 0;
		std::uint64_t freed = 0;
		std::uint64_t found = 0;
		std::uint64_t noRoom = 0;  // blocks whose record was not kept
	};

	class Guard
	{
	public:
		// False: Windows gave no memory for it. a_depot has been made.
		bool Start(PoolGuard::Sink a_sink, StackDepot::Depot& a_depot, std::uint32_t (*a_clock)())
		{
			sink = a_sink;
			depot = &a_depot;
			clock = a_clock;
			records = static_cast<Record*>(VirtualAlloc(nullptr, sizeof(Record) * WAYS * SETS, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
			return records != nullptr;
		}

		// The heap's functions. a_from: _AddressOfReturnAddress() of the function put in their place.
		void* Alloc(void* a_heap, std::size_t a_size, std::uint32_t a_align, AllocFn a_original, const void* a_from)
		{
			const auto block = a_original(a_heap, a_size, a_align);
			if (block && records) {
				const auto stack = StackHere(a_from);
				Change(reinterpret_cast<std::uintptr_t>(block), [&](Record& a_record) {
					a_record = { .block = reinterpret_cast<std::uintptr_t>(block), .size = a_size, .state = State::kLive, .madeStack = stack, .madeThread = GetCurrentThreadId(), .madeAt = clock() };
				});
				made.fetch_add(1, std::memory_order_relaxed);
			}
			return block;
		}

		void Free(void* a_heap, void* a_block, std::uint64_t a_3, FreeFn a_original, const void* a_from)
		{
			if (!a_block || !records) {
				a_original(a_heap, a_block, a_3);
				return;
			}
			const auto        address = reinterpret_cast<std::uintptr_t>(a_block);
			const auto        stack = StackHere(a_from);
			PoolGuard::Report report{ .thread = GetCurrentThreadId(), .at = clock() };
			// The heap's own lock, which its free takes too (the same thread may twice): nothing moves between look and free.
			const auto lock = reinterpret_cast<CRITICAL_SECTION*>(static_cast<std::uint8_t*>(a_heap) + HeapRules::LOCK);
			EnterCriticalSection(lock);
			const auto heap = Fields(a_heap);
			const auto known = Get(address);
			report.what = HeapRules::JudgeFree(Look(heap, address), known ? known->state : State::kUnknown);
			if (report.what == Finding::kNone) {
				Change(address, [&](Record& a_record) {
					if (a_record.block != address) {
						a_record = { .block = address };  // from before the guard
					}
					a_record.state = State::kFreed;
					a_record.freedStack = stack;
					a_record.freedThread = report.thread;
					a_record.freedAt = report.at;
				});
				freed.fetch_add(1, std::memory_order_relaxed);
				a_original(a_heap, a_block, a_3);
			} else {
				const auto block = report.what == Finding::kWrongAddress ? Around(heap, address) : address;
				report.seen = About(block ? block : address).value_or(PoolGuard::Seen{ .block = block ? block : address });
				report.seen.offset = static_cast<std::uint32_t>(address - report.seen.block);
			}
			LeaveCriticalSection(lock);
			if (report.what != Finding::kNone) {
				found.fetch_add(1);
				report.here = depot->Get(stack);
				if (sink) {
					sink(report);
				}
			}
		}

		// What is known of the block that begins at an address.
		[[nodiscard]] std::optional<PoolGuard::Seen> About(std::uintptr_t a_block) const
		{
			const auto record = Get(a_block);
			if (!record) {
				return std::nullopt;
			}
			return PoolGuard::Seen{ .block = a_block,
				.state = record->state,
				.size = static_cast<std::uint32_t>(record->size),
				.madeThread = record->madeThread,
				.madeAt = record->madeAt,
				.freedThread = record->freedThread,
				.freedAt = record->freedAt,
				.made = depot->Get(record->madeStack),
				.freed = depot->Get(record->freedStack) };
		}

		[[nodiscard]] Counts Count() const { return { made.load(), freed.load(), found.load(), noRoom.load() }; }

	private:
		struct Record
		{
			std::uintptr_t block = 0;
			std::uint64_t  size = 0;  // asked for
			State          state = State::kUnknown;
			std::uint32_t  madeStack = 0;
			std::uint32_t  madeThread = 0;
			std::uint32_t  madeAt = 0;
			std::uint32_t  freedStack = 0;
			std::uint32_t  freedThread = 0;
			std::uint32_t  freedAt = 0;
		};
		static constexpr std::size_t WAYS = 8;        // records that may stand for an address
		static constexpr std::size_t SETS = 1 << 17;  // a million in all, 48 MB
		static constexpr std::size_t LOCKS = 256;

		static std::size_t SetOf(std::uintptr_t a_block) { return static_cast<std::size_t>((a_block >> 4) * 0x9E3779B97F4A7C15 >> 47); }

		[[nodiscard]] std::uint32_t StackHere(const void* a_from) const
		{
			StackDepot::Stack stack;
			StackDepot::Walk(stack, a_from);
			return depot->Put(stack);
		}

		static HeapRules::Heap Fields(const void* a_heap)
		{
			const auto at = reinterpret_cast<std::uintptr_t>(a_heap);
			return { HeapRules::Word(at + HeapRules::BASE), HeapRules::Word(at + HeapRules::USED), HeapRules::Word(at + HeapRules::FIRST), HeapRules::Word(at + HeapRules::LAST) };
		}

		// Around a wrong address there may be no memory at all: that is an answer too.
		static HeapRules::Block Look(const HeapRules::Heap& a_heap, std::uintptr_t a_block)
		{
			__try {
				return HeapRules::At(a_heap, a_block);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return HeapRules::Block::kNone;
			}
		}
		static std::uintptr_t Around(const HeapRules::Heap& a_heap, std::uintptr_t a_address)
		{
			__try {
				return HeapRules::Around(a_heap, a_address);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return 0;
			}
		}

		[[nodiscard]] std::optional<Record> Get(std::uintptr_t a_block) const
		{
			if (!records || a_block == 0) {
				return std::nullopt;
			}
			std::optional<Record> out;
			const auto            set = SetOf(a_block);
			AcquireSRWLockShared(&locks[set % LOCKS]);
			for (auto record = records + set * WAYS; record != records + (set + 1) * WAYS && !out; ++record) {
				if (record->block == a_block) {
					out = *record;
				}
			}
			ReleaseSRWLockShared(&locks[set % LOCKS]);
			return out;
		}

		// The address's own record, else an empty one, else the one longest freed. All eight in use: none is kept.
		template <class Fn>
		void Change(std::uintptr_t a_block, Fn&& a_do)
		{
			const auto set = SetOf(a_block);
			AcquireSRWLockExclusive(&locks[set % LOCKS]);
			Record* best = nullptr;
			for (auto record = records + set * WAYS; record != records + (set + 1) * WAYS; ++record) {
				if (record->block == a_block) {
					best = record;
					break;
				}
				const auto empty = record->block == 0;
				if ((empty || record->state == State::kFreed) && (!best || (best->block != 0 && (empty || record->freedAt < best->freedAt)))) {
					best = record;
				}
			}
			if (best) {
				a_do(*best);
			}
			ReleaseSRWLockExclusive(&locks[set % LOCKS]);
			if (!best) {
				noRoom.fetch_add(1, std::memory_order_relaxed);
			}
		}

		PoolGuard::Sink                    sink = nullptr;
		StackDepot::Depot*                 depot = nullptr;
		std::uint32_t (*clock)() = nullptr;
		Record*                            records = nullptr;
		mutable std::array<SRWLOCK, LOCKS> locks{};
		std::atomic<std::uint64_t>         made{ 0 };
		std::atomic<std::uint64_t>         freed{ 0 };
		std::atomic<std::uint64_t>         found{ 0 };
		std::atomic<std::uint64_t>         noRoom{ 0 };
	};
}
