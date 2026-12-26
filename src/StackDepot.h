#pragma once

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Call stacks for the memory guard (PoolGuard.h), which wants one at every block made and freed: walked fast, and each
// different one kept once, as a number.
namespace StackDepot
{
	inline constexpr std::uint32_t FRAMES = 12;  // the memory manager's own are the first two or three

	struct Stack
	{
		std::uint32_t                          count = 0;
		std::array<std::uintptr_t, FRAMES> at{};  // return addresses, nearest first
	};

	namespace detail
	{
		// How far a function's return address is above its stack pointer, at the return address a_at of a call it made. The
		// same each time for all but the functions that move their stack pointer as they run (alloca): HARD.
		inline constexpr std::uint16_t HARD = 0xFFFF;

		// By Windows' own table of the function (the x64 unwind codes), its prologue done, as it is wherever a call was made.
		[[nodiscard]] inline std::uint16_t Measure(std::uintptr_t a_at)
		{
			DWORD64 base = 0;
			auto    entry = RtlLookupFunctionEntry(a_at, &base, nullptr);
			if (!entry) {
				return 0;  // no table: it keeps nothing on the stack
			}
			std::uint32_t words = 0;
			for (int chained = 0; chained < 32; ++chained) {
				const auto info = reinterpret_cast<const std::uint8_t*>(base + entry->UnwindData);
				const auto flags = info[0] >> 3;
				const auto count = info[2];
				const auto codes = reinterpret_cast<const std::uint16_t*>(info + 4);
				for (std::uint32_t i = 0; i < count;) {
					const auto op = (codes[i] >> 8) & 0xF;
					const auto extra = codes[i] >> 12;
					switch (op) {
					case 0:  // a register pushed
						words += 1;
						i += 1;
						break;
					case 1:  // a large allocation, its size in the next one or two
						if (extra == 0) {
							words += codes[i + 1];
							i += 2;
						} else {
							words += (codes[i + 1] | static_cast<std::uint32_t>(codes[i + 2]) << 16) / 8;
							i += 3;
						}
						break;
					case 2:  // a small one
						words += extra + 1u;
						i += 1;
						break;
					case 4:  // a register saved: nothing moves
					case 8:
						i += 2;
						break;
					case 5:
					case 9:
						i += 3;
						break;
					case 6:  // where an epilogue is
						i += 1;
						break;
					default:  // a frame register (3), an interrupt's frame (10), or what is not known here
						return HARD;
					}
				}
				if ((flags & 4) == 0) {
					return words < HARD ? static_cast<std::uint16_t>(words) : HARD;
				}
				entry = reinterpret_cast<PRUNTIME_FUNCTION>(const_cast<std::uint16_t*>(codes + ((count + 1u) & ~1u)));
			}
			return HARD;
		}

		inline constexpr std::size_t                                KNOWN = 1 << 16;
		inline constinit std::array<std::atomic<std::uint64_t>, KNOWN> known{};  // a return address above its measure

		[[nodiscard]] inline std::uint16_t MeasureOf(std::uintptr_t a_at)
		{
			auto&      place = known[(a_at ^ (a_at >> 16)) & (KNOWN - 1)];
			const auto held = place.load(std::memory_order_relaxed);
			if (held >> 16 == a_at) {
				return static_cast<std::uint16_t>(held);
			}
			const auto measure = Measure(a_at);
			place.store(static_cast<std::uint64_t>(a_at) << 16 | measure, std::memory_order_relaxed);
			return measure;
		}
	}

	// The callers of a function that is running, from where its return address lies (_AddressOfReturnAddress in it), that
	// address first. False: one of them moves its stack pointer, so Windows walked it, which takes many times as long.
	inline bool Walk(Stack& a_stack, const void* a_returnAddress)
	{
		auto       place = reinterpret_cast<std::uintptr_t>(a_returnAddress);
		const auto end = __readgsqword(8);  // the stack's base, its highest address
		const auto first = *static_cast<const std::uintptr_t*>(a_returnAddress);
		a_stack.count = 0;
		while (place + 8 <= end) {
			const auto at = *reinterpret_cast<const std::uintptr_t*>(place);
			if (at < 0x10000) {
				break;
			}
			a_stack.at[a_stack.count++] = at;
			if (a_stack.count == FRAMES) {
				break;
			}
			const auto words = detail::MeasureOf(at);
			if (words == detail::HARD) {
				std::array<void*, FRAMES + 16> all{};
				const auto                     count = RtlCaptureStackBackTrace(0, static_cast<DWORD>(all.size()), all.data(), nullptr);
				const auto from = std::find(all.begin(), all.begin() + count, reinterpret_cast<void*>(first)) - all.begin();
				if (from < count) {
					a_stack.count = (std::min)(FRAMES, static_cast<std::uint32_t>(count - from));
					for (std::uint32_t i = 0; i < a_stack.count; ++i) {
						a_stack.at[i] = reinterpret_cast<std::uintptr_t>(all[from + i]);
					}
				}
				return false;
			}
			place += 8 + words * 8ull;
		}
		return true;
	}

	// Every different stack once. Never emptied; full, or with no memory, a stack is 0: not kept.
	class Depot
	{
	public:
		static constexpr std::uint32_t MOST = 1 << 19;
		static constexpr std::uint32_t TABLE = 1 << 20;
		static constexpr std::size_t   BYTES = MOST * sizeof(Stack) + TABLE * sizeof(std::uint32_t);

		// Windows gives the memory as it is first used.
		bool Make()
		{
			const auto memory = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
			if (!memory) {
				return false;
			}
			stacks = reinterpret_cast<Stack*>(memory);
			table = reinterpret_cast<std::atomic<std::uint32_t>*>(memory + MOST * sizeof(Stack));
			return true;
		}

		[[nodiscard]] std::uint32_t Put(const Stack& a_stack)
		{
			if (!stacks || a_stack.count == 0) {
				return 0;
			}
			std::uint64_t hash = a_stack.count;
			for (std::uint32_t i = 0; i < a_stack.count; ++i) {
				hash = (hash ^ a_stack.at[i]) * 0x9E3779B97F4A7C15;
				hash ^= hash >> 29;
			}
			std::uint32_t mine = 0;
			for (std::uint32_t step = 0; step < 64; ++step) {
				auto& place = table[(hash + step) & (TABLE - 1)];
				auto  there = place.load(std::memory_order_acquire);
				if (there == 0) {
					if (mine == 0) {
						mine = next.fetch_add(1, std::memory_order_relaxed);
						if (mine >= MOST) {
							next.store(MOST, std::memory_order_relaxed);
							return 0;
						}
						stacks[mine] = a_stack;
					}
					if (place.compare_exchange_strong(there, mine, std::memory_order_release, std::memory_order_acquire)) {
						return mine;
					}
				}
				if (Same(stacks[there], a_stack)) {
					return there;
				}
			}
			return mine;
		}

		[[nodiscard]] Stack Get(std::uint32_t a_number) const { return stacks && a_number != 0 && a_number < MOST ? stacks[a_number] : Stack{}; }
		[[nodiscard]] std::uint32_t Kept() const { return (std::min)(next.load(std::memory_order_relaxed), MOST) - 1; }

	private:
		static bool Same(const Stack& a_one, const Stack& a_other)
		{
			return a_one.count == a_other.count && std::memcmp(a_one.at.data(), a_other.at.data(), a_one.count * sizeof(std::uintptr_t)) == 0;
		}

		Stack*                      stacks = nullptr;
		std::atomic<std::uint32_t>* table = nullptr;
		std::atomic<std::uint32_t>  next{ 1 };
	};
}
