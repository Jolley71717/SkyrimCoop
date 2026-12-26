#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

// The memory guard's rules (PoolGuard.h does the work, game/MemoryGuard.h puts it into the game): how the game's pool of
// small blocks is laid out, what is known of each block, and what a free or a new block that does not fit it is called.
// Nothing here touches the game or Windows, so it is unit tested.
//
// The pool, as read in 1.7.104 (BSSmallBlockAllocator, its functions at +1A22910; allocate +CEA730, ID 68432; free +CEA5B0,
// ID 68430): segments of 2 MB from its base, each 255 pages of 8 KB with a header of 32 bytes per page behind them. A page
// holds blocks of one size (8 to 512 bytes), back to back from its start; a free block's first 8 bytes point to the next
// free one (+CE9510). Neither function checks anything: a block freed twice is on the list twice, and is given out twice.
namespace PoolRules
{
	inline constexpr std::uintptr_t SEGMENT = 0x200000;
	inline constexpr std::uintptr_t PAGE = 0x2000;
	inline constexpr std::uintptr_t HEADERS = 0x1FE000;  // of a segment: where its pages' headers begin
	inline constexpr std::uintptr_t HEADER = 0x20;
	inline constexpr std::uint32_t  PAGES = 255;         // of a segment that hold blocks
	inline constexpr std::uint32_t  LARGEST = 0x200;
	inline constexpr std::uint32_t  SLOTS = PAGE / 8;    // the most blocks a page can hold
	inline constexpr std::uint16_t  IN_USE = 0xDEAF;     // a header's mark: cut into blocks (+CE9610)
	inline constexpr std::uint16_t  EMPTY = 0xFEED;      // given back, whole (+CEAFB0)

	// A page's header.
	struct PageHeader
	{
		std::uint64_t previous;
		std::uint64_t next;
		std::uint64_t firstFree;
		std::uint16_t blocks;
		std::uint16_t freeBlocks;
		std::uint16_t size;
		std::uint16_t mark;
	};
	static_assert(sizeof(PageHeader) == HEADER);

	// Where an address falls in a pool that begins at a_base.
	struct Place
	{
		std::uintptr_t header = 0;  // the page's
		std::uintptr_t start = 0;   // the page
		std::uint32_t  page = 0;    // its number, over all segments, the headers' own page counted
		std::uint32_t  inPage = 0;  // the address, from the page's start
	};

	// None for an address before the base or among the headers.
	[[nodiscard]] constexpr std::optional<Place> Locate(std::uintptr_t a_base, std::uintptr_t a_address)
	{
		if (a_address < a_base) {
			return std::nullopt;
		}
		const auto from = a_address - a_base;
		const auto segment = from & ~(SEGMENT - 1);
		const auto index = (from - segment) / PAGE;
		if (index >= PAGES) {
			return std::nullopt;
		}
		return Place{ .header = a_base + segment + HEADERS + index * HEADER,
			.start = a_base + segment + index * PAGE,
			.page = static_cast<std::uint32_t>(from / PAGE),
			.inPage = static_cast<std::uint32_t>(from % PAGE) };
	}

	enum class State : std::uint8_t
	{
		kUnknown,  // never seen: made before the guard was in
		kLive,
		kFreeing,  // its free is being written down
		kHeld,     // freed, and kept back by the guard
		kFreed,    // freed, and given back to the pool
	};

	// A page that is empty may be cut anew, for blocks of another size, and later for the first size again: what a block's sum was
	// taken of is long written over then, by nobody's fault. A page's cuts are counted as its size is seen to change: the size in
	// the low 16 bits, the count above, 1 to 255 and round again.
	[[nodiscard]] constexpr std::uint32_t CutAfter(std::uint32_t a_seen, std::uint16_t a_size)
	{
		return (a_seen & 0xFFFF) == a_size ? a_seen : (((a_seen >> 16) % 255 + 1) << 16) | a_size;
	}

	// What is known of one block. Stacks are numbers in the depot (StackDepot.h), times milliseconds since the guard went in.
	struct Record
	{
		std::atomic<State> state{ State::kUnknown };
		std::uint8_t       checked = 0;  // sum holds what the block held as it went back to the pool, in this cut of its page (CutAfter); 0: it does not
		std::uint16_t      size = 0;     // of the block, by its page
		std::uint16_t      asked = 0;    // what its maker asked for
		std::uint16_t      inSlot = 0;   // PoolGuard's block pages: where in its page it begins
		std::uint32_t      madeStack = 0;
		std::uint32_t      madeThread = 0;
		std::uint32_t      madeAt = 0;
		std::uint32_t      freedStack = 0;
		std::uint32_t      freedThread = 0;
		std::uint32_t      freedAt = 0;
		std::uint64_t      sum = 0;
	};
	static_assert(sizeof(Record) == 40);

	enum class Finding : std::uint8_t
	{
		kNone,
		kFreedTwice,
		kWrongAddress,       // freed by an address that is no block's
		kWrittenAfterFree,   // its bytes changed after its free
		kListBroken,         // the pool's next free block is no block: a freed one's first 8 bytes were written over
		kGivenWhileInUse,    // the pool gave out a block that was never freed, or that is held back
	};

	[[nodiscard]] constexpr std::string_view Name(Finding a_finding)
	{
		switch (a_finding) {
		case Finding::kFreedTwice:
			return "a block was freed twice";
		case Finding::kWrongAddress:
			return "something was freed by a wrong address";
		case Finding::kWrittenAfterFree:
			return "a block was written to after it was freed";
		case Finding::kListBroken:
			return "the pool's list of free blocks was written over";
		case Finding::kGivenWhileInUse:
			return "the pool gave out a block that is in use";
		default:
			return "nothing";
		}
	}

	// A free of the address at a_place. a_header is the page's as it is now.
	[[nodiscard]] constexpr Finding JudgeAddress(const PageHeader& a_header, std::uint32_t a_inPage)
	{
		if (a_header.mark == EMPTY) {
			return Finding::kFreedTwice;  // every block of the page was free already
		}
		if (a_header.mark != IN_USE || a_header.size == 0 || a_header.size > LARGEST || a_inPage % a_header.size != 0 || a_inPage / a_header.size >= a_header.blocks) {
			return Finding::kWrongAddress;
		}
		return Finding::kNone;
	}

	// The free of a block whose record says a_state with blocks of a_recorded bytes, while its page is cut into a_size now.
	// A record of another size is from before the page was cut anew, for which every block of it was free.
	[[nodiscard]] constexpr Finding JudgeFree(State a_state, std::uint16_t a_recorded, std::uint16_t a_size)
	{
		if (a_state == State::kUnknown) {
			return Finding::kNone;
		}
		if (a_recorded != a_size) {
			return Finding::kFreedTwice;
		}
		return a_state == State::kLive ? Finding::kNone : Finding::kFreedTwice;
	}

	// A block the pool gives out.
	[[nodiscard]] constexpr Finding JudgeGiven(State a_state, std::uint16_t a_recorded, std::uint16_t a_size)
	{
		if (a_recorded != a_size) {
			return Finding::kNone;  // unknown, or the page was cut anew
		}
		return a_state == State::kUnknown || a_state == State::kFreed ? Finding::kNone : Finding::kGivenWhileInUse;
	}

	// What the pool will give out next from a page that begins at a_start: nothing, or one of its blocks.
	[[nodiscard]] constexpr bool NextFits(std::uint64_t a_next, std::uintptr_t a_start, std::uint16_t a_size, std::uint16_t a_blocks)
	{
		return a_next == 0 || (a_next >= a_start && a_size != 0 && (a_next - a_start) % a_size == 0 && (a_next - a_start) / a_size < a_blocks);
	}

	// Written over a freed block in the mode that looks for a fault. No address on this processor (its top bits are not all
	// alike), so whoever follows a pointer read out of the block faults there and then, with this in a register.
	inline constexpr std::uint64_t MARK = 0xFEEDF4EEDEADB10C;

	[[nodiscard]] constexpr bool IsMark(std::uint64_t a_value)
	{
		return a_value - MARK < 0x1000;  // the mark itself, or a field of what it was taken to point at
	}

	// The first 8 bytes of a_now that differ from a_was, as an offset; none: all alike. a_size is a multiple of 8.
	[[nodiscard]] inline std::optional<std::uint32_t> Differs(const void* a_now, const void* a_was, std::uint32_t a_size)
	{
		for (std::uint32_t at = 0; at + 8 <= a_size; at += 8) {
			if (std::memcmp(static_cast<const std::uint8_t*>(a_now) + at, static_cast<const std::uint8_t*>(a_was) + at, 8) != 0) {
				return at;
			}
		}
		return std::nullopt;
	}

	// What a counted thing of the game's own holds at 16: its count of references, in steps of REFERENCE, with flags below them.
	inline constexpr std::uint32_t COUNT_AT = 16;
	inline constexpr std::uint32_t REFERENCE = 0x1000;

	// Whether all that differs between the two is such a count, let go of once more when it held no reference already.
	[[nodiscard]] inline bool ReleasedOnceMore(const void* a_now, const void* a_was, std::uint32_t a_size)
	{
		if (a_size < COUNT_AT + sizeof(std::uint32_t)) {
			return false;
		}
		const auto    now = static_cast<const std::uint8_t*>(a_now);
		const auto    was = static_cast<const std::uint8_t*>(a_was);
		std::uint32_t is = 0;
		std::uint32_t before = 0;
		std::memcpy(&is, now + COUNT_AT, sizeof(is));
		std::memcpy(&before, was + COUNT_AT, sizeof(before));
		constexpr auto AFTER = COUNT_AT + sizeof(std::uint32_t);
		return before < REFERENCE && is == before - REFERENCE && std::memcmp(now, was, COUNT_AT) == 0 && std::memcmp(now + AFTER, was + AFTER, a_size - AFTER) == 0;
	}

	[[nodiscard]] inline std::uint64_t Word(const void* a_block, std::uint32_t a_at)
	{
		std::uint64_t word = 0;
		std::memcpy(&word, static_cast<const std::uint8_t*>(a_block) + a_at, sizeof(word));
		return word;
	}

	// A block's bytes but its first 8 (the pool's own while it is free) as a number. 0: all of them are 0, as memory the
	// game gave back to Windows and took again is, so 0 is never held against anyone.
	[[nodiscard]] inline std::uint64_t Sum(const void* a_block, std::uint32_t a_size)
	{
		std::uint64_t sum = 0;
		std::uint64_t any = 0;
		for (std::uint32_t at = 8; at + 8 <= a_size; at += 8) {
			const auto word = Word(a_block, at);
			any |= word;
			sum = (sum ^ word) * 0x9E3779B97F4A7C15;
			sum ^= sum >> 32;
		}
		return any == 0 ? 0 : sum == 0 ? 1 : sum;
	}

	enum class Mode : std::uint8_t
	{
		kOff,
		kCopy,  // freed blocks are left as the pool leaves them and compared with a copy: the game reads what it would
		kMark,  // freed blocks are written over with MARK
		kPage,  // kCopy, and blocks of one size each on a page of their own, taken away at its free
	};

	[[nodiscard]] constexpr std::string_view Name(Mode a_mode)
	{
		switch (a_mode) {
		case Mode::kCopy:
			return "copy";
		case Mode::kMark:
			return "mark";
		case Mode::kPage:
			return "page";
		default:
			return "off";
		}
	}

	[[nodiscard]] constexpr std::optional<Mode> ModeOf(std::string_view a_name)
	{
		for (const auto mode : { Mode::kOff, Mode::kCopy, Mode::kMark, Mode::kPage }) {
			if (Name(mode) == a_name) {
				return mode;
			}
		}
		return std::nullopt;
	}
}
