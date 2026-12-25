#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

// Whether a vtable slot may be hooked (src/game/VtableHook.h), from what Windows says of the memory the slot points at.
// Another plugin may have hooked the slot first (a combat or animation plugin hooks the same graph notify and the same
// update): its hook is chained to, as it chains to the game's, so ours works in any load order. What is refused is a
// slot whose function is not code: junk, freed or guarded memory (a call there would crash), or our own hook already
// (a second install would call itself). No game here: tests/HookTargetTests.cpp.
namespace HookTarget
{
	// The values of MEMORY_BASIC_INFORMATION's State and Protect (winnt.h), so this needs no Windows header.
	inline constexpr std::uint32_t MEM_COMMITTED = 0x1000;
	inline constexpr std::uint32_t PAGE_NO_ACCESS = 0x01;
	inline constexpr std::uint32_t PAGE_GUARDED = 0x100;
	inline constexpr std::uint32_t PAGE_EXECUTABLE = 0x10 | 0x20 | 0x40 | 0x80;  // EXECUTE, _READ, _READWRITE, _WRITECOPY

	enum class Verdict
	{
		kGame,     // the game's own function: hooked, the game's called after
		kChained,  // code of another module (a plugin's hook): hooked, that hook called after
		kOurs,     // our hook is there already: left as it is
		kNotCode,  // not committed, executable memory: refused
	};

	[[nodiscard]] constexpr bool Executable(std::uint32_t a_state, std::uint32_t a_protect)
	{
		return a_state == MEM_COMMITTED && (a_protect & PAGE_EXECUTABLE) != 0 && (a_protect & (PAGE_GUARDED | PAGE_NO_ACCESS)) == 0;
	}

	// a_queried: Windows answered the query of a_current at all; a_inGame: its allocation is the game's image.
	[[nodiscard]] constexpr Verdict Judge(std::uintptr_t a_current, std::uintptr_t a_hook, bool a_queried, std::uint32_t a_state, std::uint32_t a_protect, bool a_inGame)
	{
		if (a_current != 0 && a_current == a_hook) {
			return Verdict::kOurs;
		}
		if (a_current == 0 || !a_queried || !Executable(a_state, a_protect)) {
			return Verdict::kNotCode;
		}
		return a_inGame ? Verdict::kGame : Verdict::kChained;
	}

	[[nodiscard]] constexpr bool Hooks(Verdict a_verdict)
	{
		return a_verdict == Verdict::kGame || a_verdict == Verdict::kChained;
	}

	// A call in the game's code made a call of ours (GameThread's frame hook): the 5 bytes at a_site, if they are a relative
	// call (E8 and its 32-bit offset from the next instruction), name its target; 0: no such call.
	[[nodiscard]] constexpr std::uintptr_t CallTarget(std::uintptr_t a_site, const std::uint8_t (&a_code)[5])
	{
		if (a_code[0] != 0xE8) {
			return 0;
		}
		const auto rel = static_cast<std::int32_t>(static_cast<std::uint32_t>(a_code[1]) | (static_cast<std::uint32_t>(a_code[2]) << 8) |
												   (static_cast<std::uint32_t>(a_code[3]) << 16) | (static_cast<std::uint32_t>(a_code[4]) << 24));
		return a_site + 5 + static_cast<std::intptr_t>(rel);
	}

	enum class CallVerdict
	{
		kGame,        // the game's call of the function it should call: hooked, that function called after
		kChained,     // a call of another module's code (a plugin's hook of the same call): hooked, that hook called after
		kNotTheCall,  // no call, a call of another of the game's functions, or of no code: refused
	};

	// a_target: what the site calls now (CallTarget); a_expected: the game's function it should call; a_inGame: a_target
	// is in the game's image.
	[[nodiscard]] constexpr CallVerdict JudgeCall(std::uintptr_t a_target, std::uintptr_t a_expected, bool a_queried, std::uint32_t a_state, std::uint32_t a_protect,
		bool a_inGame)
	{
		if (a_target == 0) {
			return CallVerdict::kNotTheCall;
		}
		if (a_inGame) {
			return a_target == a_expected ? CallVerdict::kGame : CallVerdict::kNotTheCall;
		}
		return a_queried && Executable(a_state, a_protect) ? CallVerdict::kChained : CallVerdict::kNotTheCall;
	}

	// The relative calls in a function's bytes a_wants says yes to, by their offsets (src/game/CallHook.h): a_wants(target).
	// Every byte that could begin a call is looked at, not only instructions' starts: a match of a whole 32-bit target by
	// chance is not a thing that happens, and the count is checked by whoever asks.
	template <class Wants>
	[[nodiscard]] std::vector<std::size_t> FindCalls(std::uintptr_t a_base, std::span<const std::uint8_t> a_code, Wants a_wants)
	{
		std::vector<std::size_t> found;
		for (std::size_t at = 0; at + 5 <= a_code.size(); ++at) {
			if (a_code[at] != 0xE8) {
				continue;
			}
			const std::uint8_t call[5]{ a_code[at], a_code[at + 1], a_code[at + 2], a_code[at + 3], a_code[at + 4] };
			if (a_wants(CallTarget(a_base + at, call))) {
				found.push_back(at);
				at += 4;
			}
		}
		return found;
	}

	// The calls of a_first whose next call, at most a_within bytes on, is of a_second: a place in a function known by what
	// it does, for a version of the game whose offsets nobody read. By their offsets.
	[[nodiscard]] inline std::vector<std::size_t> FindCallsBefore(std::uintptr_t a_base, std::span<const std::uint8_t> a_code, std::uintptr_t a_first, std::uintptr_t a_second,
		std::size_t a_within)
	{
		const auto               firsts = FindCalls(a_base, a_code, [&](std::uintptr_t a_target) { return a_target == a_first; });
		const auto               seconds = FindCalls(a_base, a_code, [&](std::uintptr_t a_target) { return a_target == a_second; });
		std::vector<std::size_t> found;
		for (const auto at : firsts) {
			if (std::ranges::any_of(seconds, [&](std::size_t a_then) { return a_then > at && a_then - at <= a_within; })) {
				found.push_back(at);
			}
		}
		return found;
	}

	// Which of a function's calls to hook: a_exact are the ones that call the game's function as they should, a_chained the
	// ones that call code outside the game (another plugin's hook of a call, by its look), a_wanted how many there must be.
	// The exact ones when they are all there; with the chained ones when those make up the number; else none: the function
	// is not the one that was read.
	[[nodiscard]] inline std::vector<std::size_t> ChooseCalls(std::vector<std::size_t> a_exact, const std::vector<std::size_t>& a_chained, std::size_t a_wanted)
	{
		if (a_exact.size() == a_wanted) {
			return a_exact;
		}
		if (a_exact.size() + a_chained.size() != a_wanted) {
			return {};
		}
		a_exact.insert(a_exact.end(), a_chained.begin(), a_chained.end());
		std::ranges::sort(a_exact);
		return a_exact;
	}

	// Where a function's first bytes jump to, when another plugin has made its entry a jump (E9 and an offset, or FF 25
	// and the place that holds the address, read by a_read(address)); 0: it does not begin with a jump.
	template <class Read>
	[[nodiscard]] std::uintptr_t JumpTarget(std::uintptr_t a_site, const std::uint8_t (&a_code)[6], Read a_read)
	{
		const std::uint8_t* offset = a_code[0] == 0xE9 ? a_code + 1 : a_code[0] == 0xFF && a_code[1] == 0x25 ? a_code + 2 : nullptr;
		if (!offset) {
			return 0;
		}
		const auto rel = static_cast<std::int32_t>(static_cast<std::uint32_t>(offset[0]) | (static_cast<std::uint32_t>(offset[1]) << 8) | (static_cast<std::uint32_t>(offset[2]) << 16) |
												   (static_cast<std::uint32_t>(offset[3]) << 24));
		return a_code[0] == 0xE9 ? a_site + 5 + static_cast<std::intptr_t>(rel) : a_read(a_site + 6 + static_cast<std::intptr_t>(rel));
	}

	// The file name at the end of a module's path, for the log: never the folders, which name the user's account.
	[[nodiscard]] constexpr std::string_view FileName(std::string_view a_path)
	{
		const auto slash = a_path.find_last_of("\\/");
		return slash == std::string_view::npos ? a_path : a_path.substr(slash + 1);
	}
}
