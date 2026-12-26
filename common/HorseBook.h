#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

// Whose horse is whose, and who has borrowed one: the server's book (docs/DESIGN.md, "Your own horse"). Each game says all
// of its player's horses, at each change and again now and then. A horse is named with its owner, so two players who both own
// Shadowmere, one reference of the game's in each world, have two horses in the session and neither waits for the other.
// A friend who presses one asks for it, and has it while they ride: one rider at a time, never while its owner rides it. The
// loan is the borrower's to end (they got off), or ends as they leave. It outlasts its owner: whoever sits on a horse as its
// owner leaves rides on, and an owner who comes back meanwhile in the same world finds it lent, not there twice.
// No game and no network here: tests/HorseTests.cpp.
namespace HorseBook
{
	using Clock = std::chrono::steady_clock;
	inline constexpr std::size_t MAX_OWNED = Protocol::MAX_HORSES;
	// Longer than a borrower's game waits for them to be in the saddle (src/game/HorseRules.h, GET_ON_WAIT).
	inline constexpr std::chrono::milliseconds IDLE_WAIT{ 20000 };
	// One called back isn't lent to the same friend again for this long: they stand beside it, and may press at once.
	inline constexpr std::chrono::milliseconds CALLED_WAIT{ 30000 };

	struct Horse
	{
		std::uint32_t owner = 0;
		std::uint32_t id = 0;  // as its owner's game says it: a load-order reference in the session's numbering, or a run-time one of that game
		auto operator<=>(const Horse&) const = default;
	};

	using Answer = Protocol::HorseWord;

	class Book
	{
	public:
		// a_player's game says its player's horses, all of them. Whether anything changed for the others. The loan of one it no
		// longer has ends; a_anew (its world was loaded since it said the last): of every one, as the same ID may be another horse.
		// a_keeps: none of theirs is lent from now.
		bool Say(std::uint32_t a_player, const std::vector<std::uint32_t>& a_ids, bool a_anew = false, bool a_keeps = false)
		{
			std::vector<std::uint32_t> ids;
			for (const auto id : a_ids) {
				if (id != 0 && ids.size() < MAX_OWNED && std::ranges::find(ids, id) == ids.end()) {
					ids.push_back(id);
				}
			}
			std::ranges::sort(ids);
			if (a_player == 0) {
				return false;
			}
			if (a_keeps) {
				keep.insert(a_player);
			} else {
				keep.erase(a_player);
			}
			const bool ended = std::erase_if(loans, [&](const auto& a_loan) {
				const bool over = a_loan.first.owner == a_player && (a_anew || !std::ranges::binary_search(ids, a_loan.first.id));
				if (over) {
					cut.push_back({ a_loan.first, a_loan.second.by });
				}
				return over;
			}) != 0;
			if (Of(a_player) == ids) {
				return ended;
			}
			if (ids.empty()) {
				owned.erase(a_player);
			} else {
				owned[a_player] = std::move(ids);
			}
			return true;
		}

		// a_player wants to ride a_horse. a_ownerOn: its owner rides it now (the server's book of rides). Asked again by the one
		// who has it: theirs still. One rider has one horse, so what they had before goes back.
		Answer Ask(std::uint32_t a_player, const Horse& a_horse, bool a_ownerOn, Clock::time_point a_now = {})
		{
			const auto it = owned.find(a_horse.owner);
			if (a_player == 0 || it == owned.end() || std::ranges::find(it->second, a_horse.id) == it->second.end()) {
				return Answer::kUnknown;
			}
			if (a_horse.owner == a_player) {
				return Answer::kOwn;
			}
			if (keep.contains(a_horse.owner)) {
				return Answer::kUnknown;
			}
			const auto by = By(a_horse);
			if (by == a_player) {
				return Answer::kLent;
			}
			if (by != 0) {
				return Answer::kTaken;
			}
			if (a_ownerOn) {
				return Answer::kRidden;
			}
			std::erase_if(called, [&](const auto& a_one) { return a_now >= a_one.second; });
			if (called.contains({ a_horse, a_player })) {
				return Answer::kUnknown;
			}
			(void)Back(a_player);
			loans[a_horse] = Loan{ .by = a_player };
			return Answer::kLent;
		}

		// a_player got off: what they had is its owner's again. The horse, when they had one.
		std::optional<Horse> Back(std::uint32_t a_player)
		{
			const auto it = std::ranges::find_if(loans, [&](const auto& a_one) { return a_one.second.by == a_player; });
			if (it == loans.end()) {
				return std::nullopt;
			}
			const auto horse = it->first;
			loans.erase(it);
			return horse;
		}

		// A player left, whatever the way: their horses leave with them, and what they had borrowed goes back at once. Their
		// horse under a friend stays that friend's until they get off (Entries leaves it out, By knows it).
		bool Left(std::uint32_t a_player)
		{
			const bool had = owned.erase(a_player) != 0;
			keep.erase(a_player);
			std::erase_if(called, [&](const auto& a_one) { return a_one.first.first.owner == a_player || a_one.first.second == a_player; });
			return Back(a_player).has_value() || had;
		}

		// Its owner calls it back: as Recall, and its rider doesn't get it again before a_until.
		bool CallBack(const Horse& a_horse, Clock::time_point a_until)
		{
			const auto by = By(a_horse);
			if (!Recall(a_horse)) {
				return false;
			}
			called[{ a_horse, by }] = a_until;
			return true;
		}

		// Its owner has it again, whoever rides it: they called it back, or were on it before the asking came. Whether it was lent.
		bool Recall(const Horse& a_horse)
		{
			const auto it = loans.find(a_horse);
			if (it == loans.end()) {
				return false;
			}
			cut.push_back({ it->first, it->second.by });
			loans.erase(it);
			return true;
		}

		// Once a while. a_rides(player): whether the book of rides has them on a mount of theirs, as a borrowed one is. One nobody has
		// been on for a_wait goes back, whatever became of the word that they got off. Whether any did.
		template <class Rides>
		bool Tick(Clock::time_point a_now, Clock::duration a_wait, Rides&& a_rides)
		{
			return std::erase_if(loans, [&](auto& a_loan) {
				auto& loan = a_loan.second;
				if (a_rides(loan.by)) {
					loan.idle.reset();
					return false;
				}
				loan.idle = loan.idle.value_or(a_now);
				if (a_now - *loan.idle < a_wait) {
					return false;
				}
				cut.push_back({ a_loan.first, loan.by });
				return true;
			}) != 0;
		}
		[[nodiscard]] bool AnyLent() const { return !loans.empty(); }

		// The loans ended since this was last asked, for their borrowers to be told: they sit on a horse that is no more.
		struct Ended
		{
			Horse         horse;
			std::uint32_t by = 0;
			bool          operator==(const Ended&) const = default;
		};
		[[nodiscard]] std::vector<Ended> TakeEnded() { return std::exchange(cut, {}); }

		// Who has borrowed it; 0: nobody.
		[[nodiscard]] std::uint32_t By(const Horse& a_horse) const
		{
			const auto it = loans.find(a_horse);
			return it == loans.end() ? 0 : it->second.by;
		}

		// Everybody's horses, for the others and for a joiner.
		[[nodiscard]] std::vector<Protocol::HorseOwner> Entries() const
		{
			std::vector<Protocol::HorseOwner> out;
			for (const auto& [owner, ids] : owned) {
				for (const auto id : ids) {
					if (out.size() < Protocol::MAX_HORSE_OWNERS) {
						out.push_back({ owner, id, By({ owner, id }) });
					}
				}
			}
			return out;
		}

	private:
		[[nodiscard]] std::vector<std::uint32_t> Of(std::uint32_t a_player) const
		{
			const auto it = owned.find(a_player);
			return it == owned.end() ? std::vector<std::uint32_t>{} : it->second;
		}

		std::map<std::uint32_t, std::vector<std::uint32_t>> owned;  // sorted; never empty
		struct Loan
		{
			std::uint32_t                    by = 0;
			std::optional<Clock::time_point> idle;  // since when nobody is on it
		};
		std::set<std::uint32_t> keep;  // players whose horses are not lent
		std::map<Horse, Loan>   loans;
		std::vector<Ended>      cut;
		std::map<std::pair<Horse, std::uint32_t>, Clock::time_point> called;  // called back from whom, and until when they wait
	};
}
