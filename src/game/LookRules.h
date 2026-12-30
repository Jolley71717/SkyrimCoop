#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

// What the watchers share that look every second or so whether a quest got stuck here, and mend it: when to look, and how long
// something has been so. The game is not in here (tests/LookTests.cpp); game/Looks.h asks it.
namespace LookRules
{
	using Clock = std::chrono::steady_clock;

	// A watcher's own time: it goes on only while our player plays. A menu that stops the game, a loading screen and the main
	// menu are none of it, as the scripts it waits for stand still too, and of a stall (a long frame, a window in the background)
	// only MOST_STEP. So what "has been so for a minute" was so for a minute of play.
	class Pace
	{
	public:
		static constexpr auto MOST_STEP = std::chrono::seconds{ 1 };

		constexpr explicit Pace(Clock::duration a_every) :
			every(a_every) {}

		// Once a frame, also while nothing is played. Whether to look now.
		[[nodiscard]] constexpr bool Due(Clock::time_point a_now, bool a_plays)
		{
			if (!a_plays) {
				last.reset();
				return false;
			}
			played += last ? std::clamp<Clock::duration>(a_now - *last, Clock::duration{ 0 }, MOST_STEP) : Clock::duration{ 0 };
			last = a_now;
			if (played < next) {
				return false;
			}
			next = played + every;
			return true;
		}

		// Now, by this time: for the rules that measure from one look to another. It never goes back, a load goes on with it, and it
		// begins long after a time_point that was never set.
		[[nodiscard]] constexpr Clock::time_point Played() const { return Clock::time_point{ std::chrono::hours{ 1 } } + played; }

		// The next look is at once: another world, or something to be looked at now.
		constexpr void Soon() { next = played; }

	private:
		Clock::duration                  every;
		Clock::duration                  played{};
		Clock::duration                  next{};
		std::optional<Clock::time_point> last;
	};

	// Something that must be so at a number of looks in a row before it counts.
	class InARow
	{
	public:
		// As of this look. Whether it has been so at a_times of them, this one the last.
		constexpr bool Look(bool a_so, std::uint32_t a_times)
		{
			count = a_so ? count + 1 : 0;
			return a_so && count >= a_times;
		}
		[[nodiscard]] constexpr std::uint32_t Count() const { return count; }
		constexpr void                        Clear() { count = 0; }

	private:
		std::uint32_t count = 0;
	};
}
