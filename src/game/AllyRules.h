#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

// Who follows whom, for friendly fire (docs/DESIGN.md, "Combat"): when a game says its player's companions, and how long
// a friend's are believed. The game's side is src/game/Allies.cpp; no game here: tests/DamageTests.cpp.
namespace AllyRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// All of them are said at each change, and again this often while there are any (a joiner hears them by it).
	inline constexpr auto SAY_EVERY = 5s;
	// A friend's not said again for this long are forgotten (their game left).
	inline constexpr auto BELIEVED = 20s;

	template <class Key>
	class Saying
	{
	public:
		[[nodiscard]] bool Due(const std::set<Key>& a_now, Clock::time_point a_at)
		{
			if (a_now == said && (a_now.empty() || (saidAt && a_at - *saidAt < SAY_EVERY))) {
				return false;
			}
			said = a_now;
			saidAt = a_at;
			return true;
		}

		void Clear()
		{
			said.clear();
			saidAt.reset();
		}

	private:
		std::set<Key>                    said;
		std::optional<Clock::time_point> saidAt;
	};

	template <class Key>
	class Friends
	{
	public:
		void Heard(std::uint32_t a_player, std::vector<Key> a_npcs, Clock::time_point a_at) { theirs[a_player] = { std::move(a_npcs), a_at }; }

		// Every friend's companion believed now, with its player.
		[[nodiscard]] std::vector<std::pair<std::uint32_t, Key>> Now(Clock::time_point a_at)
		{
			std::erase_if(theirs, [&](const auto& a_one) { return a_at - a_one.second.second >= BELIEVED; });
			std::vector<std::pair<std::uint32_t, Key>> out;
			for (const auto& [player, said] : theirs) {
				for (const auto& npc : said.first) {
					out.emplace_back(player, npc);
				}
			}
			return out;
		}

		void Clear() { theirs.clear(); }

	private:
		std::map<std::uint32_t, std::pair<std::vector<Key>, Clock::time_point>> theirs;
	};
}
