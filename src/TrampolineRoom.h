#pragma once

#include <cstddef>

// The room for every hook put in the game's code, made once as the plugin loads (main.cpp; by part in docs/PROTOCOL-049.md,
// "The trampoline"). A hook that finds no room ends the game at its start, so some is always kept free: a branch with a
// hook of its own can then meet another one's. No game here: tests/TrampolineTests.cpp.
namespace TrampolineRoom
{
	inline constexpr std::size_t SIZE = 1280;
	inline constexpr std::size_t RESERVE = 128;

	[[nodiscard]] constexpr bool Enough(std::size_t a_left) { return a_left >= RESERVE; }
}
