#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

// Whose each tamed dragon is, as the server keeps it (docs/DESIGN.md, "Riding dragons"). Apart from who runs it (common/NpcBook.h):
// a dragon whose cell its tamer left is run by a friend who has it loaded, and stays the tamer's.
// - The first to tame it has it, and a player has one at a time.
// - A mark holds LASTS from when it was given and from when its tamer was last on that dragon. Its tamer's game says it
//   again and again; that keeps it alive meanwhile and makes it no longer.
// - One that ran out while it was theirs is not given again to the same player for BAR, unless they ride it. One they let go of is.
// - A player who leaves has it no more. Back and asking again, they have what is left of the same time, but BACK at least: a crash
//   and an older save may have undone the taming in their world. If that time ended while they were away, it begins anew.
// No game and no network here: tests/TameTests.cpp.
namespace TameBook
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr auto        LASTS = 10min;
	inline constexpr auto        BAR = 10min;
	inline constexpr auto        BACK = 3min;
	inline constexpr auto        LAPSE = 90s;  // not said again for so long (every 15 s, but not on a loading screen), it ends
	inline constexpr std::size_t MAX_RECORDS = 1024;

	class Book
	{
	public:
		explicit Book(Clock::duration a_lasts = LASTS) : lasts(a_lasts) {}

		// Whose a_key is now; 0: nobody's.
		[[nodiscard]] std::uint32_t Who(const Protocol::NpcKey& a_key, Clock::time_point a_now) const
		{
			for (auto it = records.lower_bound({ a_key, 0 }); it != records.end() && it->first.first == a_key; ++it) {
				if (Live(it->second, a_now)) {
					return it->first.second;
				}
			}
			return 0;
		}

		// Whether a_player may have it: nobody else has it, they have no other, and theirs of it did not just run out.
		[[nodiscard]] bool May(std::uint32_t a_player, const Protocol::NpcKey& a_key, Clock::time_point a_now) const
		{
			if (const auto who = Who(a_key, a_now); a_player == 0 || (who != 0 && who != a_player)) {
				return false;
			}
			if (std::ranges::any_of(records, [&](const auto& a_e) { return a_e.first.second == a_player && a_e.first.first != a_key && Live(a_e.second, a_now); })) {
				return false;
			}
			const auto it = records.find({ a_key, a_player });
			return it == records.end() ? records.size() < MAX_RECORDS : a_now < it->second.until || !RanOut(it->second) || a_now >= it->second.until + BAR;
		}

		// It is a_player's from now (May was asked), or theirs still.
		void Give(std::uint32_t a_player, const Protocol::NpcKey& a_key, Clock::time_point a_now)
		{
			auto& record = records.try_emplace({ a_key, a_player }, Record{ .until = a_now + lasts }).first->second;
			if (a_now >= record.until) {
				record.until = a_now + lasts;
			} else if (record.left) {
				record.until = (std::max)(record.until, a_now + (std::min)(lasts, Clock::duration{ BACK }));
			}
			record.said = a_now;
			record.held = true;
			record.left = record.ranOut = false;
		}

		// Its tamer's game says that it is theirs still.
		void Said(std::uint32_t a_player, const Protocol::NpcKey& a_key, Clock::time_point a_now)
		{
			if (const auto it = records.find({ a_key, a_player }); it != records.end() && Live(it->second, a_now)) {
				it->second.said = a_now;
			}
		}

		// False: it was not theirs.
		bool LetGo(std::uint32_t a_player, const Protocol::NpcKey& a_key, Clock::time_point a_now)
		{
			const auto it = records.find({ a_key, a_player });
			if (it == records.end() || !Live(it->second, a_now)) {
				return false;
			}
			records.erase(it);
			return true;
		}

		// A player left: those that were theirs, and are nobody's now.
		std::vector<Protocol::NpcKey> Leave(std::uint32_t a_player)
		{
			std::vector<Protocol::NpcKey> out;
			for (auto& [who, record] : records) {
				if (who.second == a_player && std::exchange(record.held, false)) {
					record.left = true;
					out.push_back(who.first);
				}
			}
			return out;
		}

		// A player left: what their game made is nobody's, but for a_keep (run on by the game that tamed it). One its tamer had let
		// unload would keep them from any other until the mark lapses.
		void LeaveSpawns(std::uint32_t a_player, const std::set<Protocol::NpcKey>& a_keep)
		{
			std::erase_if(records, [&](const auto& a_e) { return a_e.first.first.spawner == a_player && !a_keep.contains(a_e.first.first); });
		}

		// Its life ended, or its game made it no more.
		void Erase(const Protocol::NpcKey& a_key)
		{
			std::erase_if(records, [&](const auto& a_e) { return a_e.first.first == a_key; });
		}

		// It is another key's from now (common/MadeBook.h, Rename): all that is known of whose it is and was goes along.
		void Rename(const Protocol::NpcKey& a_from, const Protocol::NpcKey& a_to)
		{
			for (auto it = records.lower_bound({ a_from, 0 }); it != records.end() && it->first.first == a_from; it = records.lower_bound({ a_from, 0 })) {
				auto node = records.extract(it);
				node.key().first = a_to;
				records.insert(std::move(node));
			}
		}

		// Often: the marks that ended by themselves since. a_rides(player, key): that player is on it now, in the game that runs it.
		template <class Rides>
		std::vector<Protocol::NpcKey> Tick(Clock::time_point a_now, Rides&& a_rides)
		{
			std::vector<Protocol::NpcKey> out;
			for (auto it = records.begin(); it != records.end();) {
				auto&      record = it->second;
				const bool on = a_rides(it->first.second, it->first.first);
				if (on && (record.held || a_now < record.until)) {
					record.until = a_now + lasts;
				}
				if (record.held && !Live(record, a_now)) {
					record.ranOut = RanOut(record);
					record.held = false;
					out.push_back(it->first.first);
				}
				if (!record.held && a_now >= record.until && (on || !record.ranOut || a_now >= record.until + BAR)) {
					it = records.erase(it);
				} else {
					++it;
				}
			}
			return out;
		}

		// All that are somebody's, by dragon.
		[[nodiscard]] std::vector<Protocol::NpcOwner> All(Clock::time_point a_now) const
		{
			std::vector<Protocol::NpcOwner> out;
			for (const auto& [who, record] : records) {
				if (Live(record, a_now)) {
					out.push_back({ who.first, who.second });
				}
			}
			return out;
		}

		[[nodiscard]] std::size_t Size() const { return records.size(); }

	private:
		struct Record
		{
			Clock::time_point until{};  // the mark's own end
			Clock::time_point said{};
			bool              held = false;    // it is theirs, but for the two times above
			bool              left = false;    // its player left while it was, and hasn't had it since
			bool              ranOut = false;  // it was theirs to its end
		};
		// Of one past its end: whether it was theirs till then, looked at since or not.
		[[nodiscard]] static bool RanOut(const Record& a_record) { return a_record.ranOut || (a_record.held && a_record.until - a_record.said < LAPSE); }
		[[nodiscard]] static bool Live(const Record& a_record, Clock::time_point a_now) { return a_record.held && a_now < a_record.until && a_now - a_record.said < LAPSE; }

		Clock::duration                                              lasts;
		std::map<std::pair<Protocol::NpcKey, std::uint32_t>, Record> records;
	};
}
