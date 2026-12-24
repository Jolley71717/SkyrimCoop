#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <vector>

// Whose follower each NPC is: the server's book (docs/DESIGN.md, "Followers"; F4Multiplayer's CompanionBook). Two games can
// hire the same NPC, each in its own story. The session has one of each, so the first game to say it has the follower keeps
// them; the next to say so waits in line and has them once the first lets go. Each game says all of its player's followers,
// loaded near them or not, at each change and again now and then, so one it leaves out was dismissed, died, or is no
// follower in the save it loaded. A player whose game says goodbye lets go of theirs at once. One who is gone without it keeps
// them for HOLD: a game that lost its connection finds them still its own (the server gives a player who comes back the same id).
// No game and no network here: tests/FollowerTests.cpp.
namespace FollowerBook
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr auto HOLD = 2min;

	class Book
	{
	public:
		// a_player's game says its followers, all of them. Whether an owner changed.
		bool Say(std::uint32_t a_player, const std::vector<std::uint32_t>& a_ids)
		{
			const auto before = All();
			gone.erase(a_player);
			for (auto it = lines.begin(); it != lines.end();) {
				if (std::ranges::find(a_ids, it->first) == a_ids.end()) {
					std::erase(it->second, a_player);
				}
				it = it->second.empty() ? lines.erase(it) : std::next(it);
			}
			for (const auto id : a_ids) {
				if (id == 0 || FormIds::IsRuntime(id)) {
					continue;  // one made as a game ran is no other game's: the next game's thing of that id is another
				}
				if (!lines.contains(id) && lines.size() >= Protocol::MAX_FOLLOWER_OWNERS) {
					continue;
				}
				auto& line = lines[id];
				if (std::ranges::find(line, a_player) == line.end()) {
					line.push_back(a_player);
				}
			}
			return All() != before;
		}

		// A player is gone. a_goodbye: by their own word, so theirs are let go of now. Whether an owner changed.
		bool Left(std::uint32_t a_player, Clock::time_point a_now, bool a_goodbye)
		{
			if (a_goodbye) {
				return Say(a_player, {});
			}
			gone[a_player] = a_now;
			return false;
		}

		// Lets go of what a player who left held for long enough. Whether an owner changed.
		bool Lapse(Clock::time_point a_now)
		{
			bool changed = false;
			while (true) {
				const auto it = std::ranges::find_if(gone, [&](const auto& a_one) { return a_now - a_one.second >= HOLD; });
				if (it == gone.end()) {
					return changed;
				}
				const auto player = it->first;
				changed = Say(player, {}) || changed;  // (forgets that they left, too)
			}
		}

		// 0: nobody's.
		[[nodiscard]] std::uint32_t Owner(std::uint32_t a_id) const
		{
			const auto it = lines.find(a_id);
			return it == lines.end() ? 0 : it->second.front();
		}

		[[nodiscard]] std::vector<Protocol::FollowerOwner> All() const
		{
			std::vector<Protocol::FollowerOwner> out;
			for (const auto& [id, line] : lines) {
				out.push_back({ id, line.front() });
			}
			return out;
		}

	private:
		std::map<std::uint32_t, std::deque<std::uint32_t>> lines;  // each NPC's players, the owner first; never empty
		std::map<std::uint32_t, Clock::time_point>         gone;
	};
}
