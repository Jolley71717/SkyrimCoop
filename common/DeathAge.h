#pragma once

#include "Protocol.h"

#include <cstdint>
#include <optional>

// How long an enemy has been dead in the session (docs/DESIGN.md, "Shared enemy rolls": "A young death stands"). Its next life
// ends its death only once it has been dead as long as the engine waits before a cell brings an actor back: iHoursToRespawnCell,
// or iHoursToRespawnCellCleared where the location it was placed in is cleared (+6A0E40, which asks +2C4080; SE +5FB330). No game
// here: tests/SharedRollTests.cpp.
namespace DeathAge
{
	// a_hours: game hours since its death. a_wait: the engine's, in the same (Protocol::WAIT_UNKNOWN: the death stands).
	[[nodiscard]] constexpr bool Outlived(double a_hours, std::uint32_t a_wait) { return a_wait != Protocol::WAIT_UNKNOWN && a_hours >= static_cast<double>(a_wait); }

	// The days passed in the session: the clock owner's own day count, which any wait or sleep of theirs moves. Another owner's
	// calendar may be years ahead, so it goes on from the day the last one left it at. Another player's calendar counts for nothing.
	class SessionDays
	{
	public:
		// a_player keeps the session's clock, and their calendar says a_day.
		void Heard(std::uint32_t a_player, double a_day)
		{
			if (owner != a_player) {
				ahead = now.value_or(a_day) - a_day;
				owner = a_player;
			}
			now = a_day + ahead;
		}

		// None before the first clock.
		[[nodiscard]] std::optional<double> Now() const { return now; }

		// The day as a_player says something: by their own calendar when they keep the clock and said its day with it (a clock's last
		// word may be from before a journey), else the last one heard.
		[[nodiscard]] std::optional<double> Of(std::uint32_t a_player, double a_day) const { return now && a_player == owner && a_day > 0 ? std::optional{ a_day + ahead } : now; }

		void Clear() { *this = {}; }

	private:
		std::uint32_t         owner = 0;
		double                ahead = 0;
		std::optional<double> now;
	};
}
