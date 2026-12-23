#pragma once

// What SkyrimCoopBot sees an NPC another game runs do (--watch HEX): whether it walks, stands while its states still come
// (its runner's world stopped: a menu that pauses the game), is heard of no more, or is suddenly elsewhere. One line at
// each change, for a lane to wait for.
//
// No game or network dependency: tests/BotTests.cpp.

#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace NpcWatch
{
	using Clock = std::chrono::steady_clock;

	inline constexpr auto  STANDS_AFTER = std::chrono::seconds{ 3 };
	inline constexpr float STANDS_WITHIN = 2.0f;  // units in STANDS_AFTER: less is standing
	inline constexpr float WALKS_FROM = 30.0f;    // units since it stood: more is walking
	inline constexpr auto  SILENT_AFTER = std::chrono::seconds{ 2 };
	// Between two states of one NPC, further than its fastest run takes it in the time between them and then some.
	inline constexpr float JUMP_FROM = 150.0f;
	inline constexpr float FASTEST = 1200.0f;

	struct At
	{
		float x = 0;
		float y = 0;
		float z = 0;
	};

	inline float Between(const At& a_a, const At& a_b) { return std::hypot(a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z); }

	// One NPC as the states heard of it show it.
	class Watch
	{
	public:
		// A state of it heard, from a_runner's game: what to say, in order.
		std::vector<std::string> Heard(std::uint32_t a_runner, const At& a_at, Clock::time_point a_now)
		{
			std::vector<std::string> says;
			++states;
			if (!last || runner != a_runner) {
				says.push_back(std::format("run by player {}", a_runner));
				if (last) {
					says.back() += std::format(", {:.0f} units from where player {} had it", Between(*last, a_at), runner);
				}
				runner = a_runner;
				Begin(a_at, a_now);
			} else if (const auto moved = Between(*last, a_at); moved > JUMP_FROM + FASTEST * std::chrono::duration<float>(a_now - lastAt).count()) {
				says.push_back(std::format("jumps {:.0f} units", moved));
				Begin(a_at, a_now);
			}
			last = a_at;
			lastAt = a_now;
			if (seen != Seen::kWalks && Between(origin, a_at) > WALKS_FROM) {
				says.push_back("walks");
				seen = Seen::kWalks;
			}
			if (Between(still, a_at) > STANDS_WITHIN) {
				still = a_at;
				stillSince = a_now;
				states = 0;
			} else if (seen != Seen::kStands && a_now - stillSince >= STANDS_AFTER) {
				says.push_back(std::format("stands, {} states in {:.1f} s", states, std::chrono::duration<float>(a_now - stillSince).count()));
				seen = Seen::kStands;
				origin = a_at;
			}
			return says;
		}

		// Nothing heard meanwhile: said once.
		std::optional<std::string> Tick(Clock::time_point a_now)
		{
			if (!last || seen == Seen::kSilent || a_now - lastAt < SILENT_AFTER) {
				return std::nullopt;
			}
			Begin(*last, a_now);
			seen = Seen::kSilent;
			return "is heard of no more";
		}

	private:
		enum class Seen : std::uint8_t
		{
			kNothing,
			kWalks,
			kStands,
			kSilent,
		};

		void Begin(const At& a_at, Clock::time_point a_now)
		{
			origin = still = a_at;
			stillSince = a_now;
			states = 0;
			seen = Seen::kNothing;
		}

		std::uint32_t     runner = 0;
		std::optional<At> last;
		Clock::time_point lastAt{};
		At                origin;  // where it last began to walk from
		At                still;   // where it was when it last moved
		Clock::time_point stillSince{};
		std::uint32_t     states = 0;  // heard since then
		Seen              seen = Seen::kNothing;
	};
}
