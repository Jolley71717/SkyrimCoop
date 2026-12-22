#pragma once

#include <chrono>
#include <cstddef>
#include <optional>

// A stand-in's guard follows its friend's (RemotePlayers.cpp, TendGuard).
//
// blockStart and blockStop play on a stand-in as its friend's graph took them. One its graph turns away (a stagger, a draw
// under way) is tried again for StandInRules::ACTION_RETRY and then dropped, and one can be missed altogether (no stand-in
// placed yet). So what the guard is comes with each state too: the graph's own IsBlocking, which is what the engine goes
// by for its player and for every other actor alike (Actor::IsBlocking, Skyrim SE 1.7.104 +6AEF60, ID 37952; SE 1.5.97 ID
// 36927; its controls read it to lower the player's guard as they are taken away, +7AE9F0). The two are compared on every
// update; while they stay apart the stand-in is told again.
namespace GuardRules
{
	using Clock = std::chrono::steady_clock;

	// The friend's own event is played at the same moment as the state that shows it, but comes by another channel: it goes
	// first, and this is asked only when it did nothing.
	inline constexpr auto        SETTLE = std::chrono::milliseconds{ 400 };
	inline constexpr auto        AGAIN = std::chrono::milliseconds{ 250 };
	inline constexpr std::size_t AGAIN_SOON = 20;  // times that often; from then on every AGAIN_LATE
	inline constexpr auto        AGAIN_LATE = std::chrono::seconds{ 5 };

	class Watch
	{
	public:
		// Each update: what to tell the stand-in now (true: raise its guard, false: lower it), or nothing.
		// a_ready: its weapon is out, as its friend's is. A guard is lowered whatever its hands do.
		[[nodiscard]] std::optional<bool> Due(bool a_friendBlocks, bool a_blocks, bool a_ready, Clock::time_point a_now)
		{
			if (a_friendBlocks == a_blocks || (a_friendBlocks && !a_ready)) {
				since.reset();
				return std::nullopt;
			}
			if (!since || wanted != a_friendBlocks) {
				since = a_now;
				wanted = a_friendBlocks;
				tries = 0;
			}
			if (tries == 0 ? a_now - *since < SETTLE : a_now - askedAt < (tries < AGAIN_SOON ? Clock::duration{ AGAIN } : Clock::duration{ AGAIN_LATE })) {
				return std::nullopt;
			}
			askedAt = a_now;
			++tries;
			return a_friendBlocks;
		}

	private:
		std::optional<Clock::time_point> since;  // apart since, the same way all along
		bool                             wanted = false;
		std::size_t                      tries = 0;
		Clock::time_point                askedAt{};
	};
}
