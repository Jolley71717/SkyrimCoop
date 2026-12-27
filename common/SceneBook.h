#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

// Which game leads a scene of the game's own that its quest waits for, as the server keeps it (docs/DESIGN.md, "Scenes that move
// a quest"). Such a scene plays in every game near it, each by itself, but each of its actors is run by one game alone. So the
// first game to say it plays it leads: it is given the scene's cast to run and keeps them until the scene is over. The others
// play on beside it and hear how far it is (src/game/SceneRules.h).
// - one row a scene: a second game is told who leads, never made a second leader;
// - the row ends as its leader says the scene is over, leaves, or was not heard for LAPSE (a load, a game that hangs). Its cast
//   then stays with whoever runs each, under the usual rules (common/NpcBook.h), so no actor is left with nobody;
// - the lead passes to a game that is further on and gets no further (AHEAD_WAITS): its walks wait for a leader whose own
//   scene waits for that player, who may have left the PC. The one before follows, and its walks are done as the new one's;
// - an actor in two scenes at once is in the cast of the one said first;
// - a scene is of one quest, and its leader is given MAX_CAST actors in all, however its cast changes;
// - a player on another way through that quest than the leader's is not led by them: they wait, and lead their own after.
// No game and no network here: tests/SceneTests.cpp.
namespace SceneBook
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// A game says a scene it plays this often, and a leader not heard for LAPSE (two of them missed) leads no more.
	inline constexpr auto        SAY_EVERY = 2s;
	inline constexpr auto        LAPSE = 6s;
	// A game further on than the leader that has stood in one phase this long, while the leader stood in theirs, leads instead.
	inline constexpr auto        AHEAD_WAITS = 30s;
	inline constexpr std::size_t MAX_CAST = Protocol::MAX_SCENE_CAST;
	inline constexpr std::size_t MAX_ROWS_EACH = 8;  // the scenes one player's game leads at once

	// How far a leader is: the round counts the times the scene began in its game this session, so a scene that begins again
	// is not taken for one that went back a phase.
	struct Place
	{
		std::uint32_t round = 0;
		std::uint32_t phase = 0;
		auto          operator<=>(const Place&) const = default;
	};

	enum class Answer
	{
		kLeads,    // it is theirs, with the cast in Said::given
		kFollows,  // another game leads it
		kWaits,    // another game leads it, on another way through the quest
		kRefused,  // more scenes than one game leads
	};

	struct Said
	{
		Answer                        answer = Answer::kRefused;
		std::uint32_t                 leader = 0;
		std::vector<Protocol::NpcKey> given;  // the cast this leader holds
	};

	class Book
	{
	public:
		// a_player's game plays a_scene. a_free: whether that game may have this actor (not a friend's follower, not another
		// player's own spawn); asked each time, so one refused now is given once it is free. a_together: whether a_player and
		// the leader go through the scene's quest as one.
		Said Say(std::uint32_t a_player, std::uint32_t a_scene, Place a_at, const std::vector<Protocol::NpcKey>& a_cast,
			const std::function<bool(const Protocol::NpcKey&)>& a_free, const std::function<bool(std::uint32_t)>& a_together, Clock::time_point a_now,
			std::uint32_t a_quest = 0)
		{
			auto it = rows.find(a_scene);
			if (it != rows.end() && it->second.quest != a_quest && a_now - it->second.heard < LAPSE) {
				return { it->second.leader == a_player ? Answer::kRefused : Answer::kWaits, it->second.leader == a_player ? 0 : it->second.leader, {} };
			}
			if (it != rows.end() && it->second.leader != a_player) {
				if (a_now - it->second.heard < LAPSE && !(a_together(it->second.leader) && StuckAhead(it->second, a_player, a_at, a_now))) {
					return { a_together(it->second.leader) ? Answer::kFollows : Answer::kWaits, it->second.leader, {} };
				}
				rows.erase(it);
				it = rows.end();
			}
			if (it == rows.end()) {
				if (std::ranges::count_if(rows, [&](const auto& a_row) { return a_row.second.leader == a_player; }) >= static_cast<std::ptrdiff_t>(MAX_ROWS_EACH)) {
					return {};
				}
				it = rows.emplace(a_scene, Row{ .leader = a_player, .quest = a_quest }).first;
			}
			auto& row = it->second;
			if (row.at != a_at) {
				row.ahead = {};  // they are getting on: whoever is further on waits anew
			}
			row.at = a_at;
			row.heard = a_now;
			row.cast.clear();
			for (const auto& key : a_cast) {
				if (row.cast.size() >= MAX_CAST) {
					break;
				}
				const bool known = std::ranges::find(row.named, key) != row.named.end();
				if (std::ranges::find(row.cast, key) == row.cast.end() && (known || row.named.size() < MAX_CAST) && !HeldElsewhere(a_scene, key, a_now) && a_free(key)) {
					row.cast.push_back(key);
					if (!known) {
						row.named.push_back(key);
					}
				}
			}
			return { Answer::kLeads, a_player, row.cast };
		}

		// The scene is over in a_player's game. True: it led, and the others are told so.
		bool End(std::uint32_t a_player, std::uint32_t a_scene)
		{
			const auto it = rows.find(a_scene);
			if (it == rows.end() || it->second.leader != a_player) {
				if (it != rows.end() && it->second.ahead.player == a_player) {
					it->second.ahead = {};
				}
				return false;
			}
			rows.erase(it);
			return true;
		}

		// A player left: the scenes that have no leader now, for the others to hear.
		std::vector<std::uint32_t> Leave(std::uint32_t a_player)
		{
			for (auto& [scene, row] : rows) {
				if (row.ahead.player == a_player) {
					row.ahead = {};
				}
			}
			return Drop([&](const Row& a_row) { return a_row.leader == a_player; });
		}

		// The scenes whose leader fell silent, the same way.
		std::vector<std::uint32_t> Lapsed(Clock::time_point a_now)
		{
			return Drop([&](const Row& a_row) { return a_now - a_row.heard >= LAPSE; });
		}

		// Who leads the scene this actor is held for; 0: none does. No fight, crime, effect or hire takes it from them.
		[[nodiscard]] std::uint32_t HeldBy(const Protocol::NpcKey& a_key, Clock::time_point a_now) const
		{
			for (const auto& [scene, row] : rows) {
				if (a_now - row.heard < LAPSE && std::ranges::find(row.cast, a_key) != row.cast.end()) {
					return row.leader;
				}
			}
			return 0;
		}

		[[nodiscard]] std::uint32_t Leader(std::uint32_t a_scene) const
		{
			const auto it = rows.find(a_scene);
			return it == rows.end() ? 0 : it->second.leader;
		}
		// How far its leader is (none: nobody leads it).
		[[nodiscard]] Place At(std::uint32_t a_scene) const
		{
			const auto it = rows.find(a_scene);
			return it == rows.end() ? Place{} : it->second.at;
		}
		[[nodiscard]] std::size_t Size() const { return rows.size(); }
		void                      Clear() { rows.clear(); }

	private:
		struct Ahead
		{
			std::uint32_t     player = 0;  // 0: nobody
			Place             at;
			Clock::time_point since{};
			Clock::time_point heard{};
		};
		struct Row
		{
			std::uint32_t                 leader = 0;
			std::uint32_t                 quest = 0;
			Place                         at;
			Clock::time_point             heard{};
			std::vector<Protocol::NpcKey> cast;
			std::vector<Protocol::NpcKey> named;  // all it was ever given: its cast changes a little, and has an end
			Ahead                         ahead;  // the first to be further on than the leader, and since when they stand there
		};

		// The rounds are each game's own count: the phases alone compare.
		[[nodiscard]] static bool StuckAhead(Row& a_row, std::uint32_t a_player, Place a_at, Clock::time_point a_now)
		{
			auto& ahead = a_row.ahead;
			if (a_at.phase <= a_row.at.phase) {
				if (ahead.player == a_player) {
					ahead = {};
				}
				return false;
			}
			// One who is not heard any more waits for nothing: the next one further on is in their place, and waits as long.
			if (ahead.player == 0 || a_now - ahead.heard >= LAPSE || (ahead.player == a_player && ahead.at != a_at)) {
				ahead = { a_player, a_at, a_now, a_now };
			}
			if (ahead.player == a_player) {
				ahead.heard = a_now;
			}
			return ahead.player == a_player && a_now - ahead.since >= AHEAD_WAITS;
		}

		[[nodiscard]] bool HeldElsewhere(std::uint32_t a_scene, const Protocol::NpcKey& a_key, Clock::time_point a_now) const
		{
			return std::ranges::any_of(rows, [&](const auto& a_row) {
				return a_row.first != a_scene && a_now - a_row.second.heard < LAPSE && std::ranges::find(a_row.second.cast, a_key) != a_row.second.cast.end();
			});
		}

		template <class Which>
		std::vector<std::uint32_t> Drop(Which a_which)
		{
			std::vector<std::uint32_t> out;
			for (auto it = rows.begin(); it != rows.end();) {
				if (a_which(it->second)) {
					out.push_back(it->first);
					it = rows.erase(it);
				} else {
					++it;
				}
			}
			return out;
		}

		std::map<std::uint32_t, Row> rows;
	};
}
