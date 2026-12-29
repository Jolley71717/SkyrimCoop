#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

// How the physics' working buffer is made larger when a step does not fit in it (src/game/SolverRoom.h). No game here:
// tests/SolverRoomTests.cpp.
namespace SolverRoomRules
{
	inline constexpr int         NO_ROOM = 1;                  // the step's answer: nothing done, the largest heap needs more than the buffer has
	inline constexpr std::size_t WHOLE = 0x100000;             // the game makes the buffer in whole megabytes
	inline constexpr std::size_t MOST = std::size_t{ 1 } << 29;  // 512 MB; the engine counts the room in an int

	// The buffer as the engine keeps it.
	struct Buffer
	{
		std::uintptr_t start = 0;
		std::uintptr_t end = 0;
		std::uintptr_t next = 0;    // where the next loan comes from
		int            loans = 0;   // parts of it in use
		int            gaps = 0;    // parts given back out of turn
	};

	// Whether it reads as the buffer this was written for: another build may keep it elsewhere.
	[[nodiscard]] constexpr bool Sound(const Buffer& a_buffer)
	{
		return a_buffer.start != 0 && a_buffer.end > a_buffer.start && (a_buffer.end - a_buffer.start) % WHOLE == 0 && a_buffer.end - a_buffer.start <= MOST &&
		       a_buffer.next >= a_buffer.start && a_buffer.next <= a_buffer.end && a_buffer.loans >= 0 && a_buffer.gaps >= 0;
	}

	// Whether the game's ini (iSimType) has the physics step by its multithreaded way, which src/game/SolverRoom does not stand on.
	[[nodiscard]] constexpr bool OtherStep(int a_simType) { return a_simType == 4; }

	// Nobody has any of it: only then can another take its place.
	[[nodiscard]] constexpr bool Unused(const Buffer& a_buffer) { return a_buffer.loans == 0 && a_buffer.gaps == 0 && a_buffer.next == a_buffer.start; }

	// How large the next one is, after a step that answered a_answer: twice this one, MOST at the most. 0: it stays.
	[[nodiscard]] constexpr std::size_t Next(int a_answer, const Buffer& a_buffer)
	{
		if (a_answer != NO_ROOM || !Sound(a_buffer) || !Unused(a_buffer)) {
			return 0;
		}
		const auto size = a_buffer.end - a_buffer.start;
		return size < MOST ? std::min(size * 2, MOST) : 0;
	}
}
