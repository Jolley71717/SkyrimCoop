#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// Who may use the chests of a player's houses (docs/DESIGN.md, "A house's chests"): the server's book. Each game says which
// houses its player owns and whom they let in; the server judges every move at a house's chest by it and says each game its
// player's rights. A house is a form of the load order, in the session's numbering. Players are kept by their player
// ID, which one who comes back gets again, so an owner who left, and a friend who returns, find it as it was. Kept free of the server's loop: tests/HouseTests.cpp.
namespace Houses
{
	using Rule = Protocol::HouseRule;

	class Book
	{
	public:
		using Clock = std::chrono::steady_clock;
		using Player = std::uint32_t;

		// A move made before the word that the chest is closed reached its maker still counts for this long.
		static constexpr auto        GRACE = std::chrono::seconds(10);
		static constexpr std::size_t MAX_HOUSES = Protocol::MAX_HOUSES;
		static constexpr std::size_t MAX_CHOSEN = Protocol::MAX_HOUSE_CHOSEN;
		static constexpr std::size_t MAX_OWNERS = 256;  // in a session's run, whoever owns none making way

		explicit Book(Clock::duration a_grace = GRACE) :
			grace(a_grace)
		{}

		struct Owner
		{
			std::string             name;
			std::set<std::uint32_t> houses;
			Rule                    rule = Rule::kSession;
			std::set<Player>      chosen;
			bool                    operator==(const Owner&) const = default;
		};

		// The host's default: everyone or the owner alone (another rule: everyone).
		bool SetDefault(Rule a_rule, Clock::time_point a_now)
		{
			const auto rule = a_rule == Rule::kOwner ? Rule::kOwner : Rule::kEveryone;
			return Change(a_now, [&] { return std::exchange(session, rule) != rule; });
		}

		// a_who's game says its houses and their rule, all of it. Whether anything changed. Past MAX_HOUSES the rest is left out.
		// One with no house and nobody chosen is not kept. Full of others' houses it takes no new owner (Refused).
		bool Say(Player a_who, Owner a_owner, Clock::time_point a_now)
		{
			if (a_who == 0) {
				return false;
			}
			while (a_owner.houses.size() > MAX_HOUSES) {
				a_owner.houses.erase(std::prev(a_owner.houses.end()));
			}
			while (a_owner.chosen.size() > MAX_CHOSEN) {
				a_owner.chosen.erase(std::prev(a_owner.chosen.end()));
			}
			a_owner.houses.erase(0);
			a_owner.chosen.erase(0);
			a_owner.chosen.erase(a_who);
			const auto it = owners.find(a_who);
			const bool nothing = a_owner.houses.empty() && a_owner.chosen.empty();
			if (it == owners.end() ? nothing : it->second == a_owner) {
				return false;
			}
			if (it == owners.end() && owners.size() >= MAX_OWNERS) {
				const auto idle = std::ranges::find_if(owners, [](const auto& a_one) { return a_one.second.houses.empty(); });
				if (idle == owners.end()) {
					++refused;
					return false;
				}
				owners.erase(idle);  // it owns nothing, so nobody's rights change
			}
			return Change(a_now, [&] {
				if (nothing) {
					return owners.erase(a_who) != 0;
				}
				owners[a_who] = std::move(a_owner);
				return true;
			});
		}

		[[nodiscard]] bool Owns(Player a_who, std::uint32_t a_house) const
		{
			const auto it = owners.find(a_who);
			return a_who != 0 && it != owners.end() && it->second.houses.contains(a_house);
		}

		// How many owners it had no room for.
		[[nodiscard]] std::size_t Refused() const { return refused; }

		// Whether a_owner lets a_who at their chests (their own say, whatever another owner's is).
		[[nodiscard]] bool LetsIn(Player a_owner, Player a_who) const
		{
			const auto it = owners.find(a_owner);
			return a_who == a_owner || it == owners.end() || Lets(it->second, session, a_who);
		}

		// Whether a_who may use that house's chests: a house nobody owns, their own (in their own save, whoever else owns it
		// too), or one an owner lets them in.
		[[nodiscard]] bool May(Player a_who, std::uint32_t a_house) const { return MayBy(owners, session, a_who, a_house); }

		// ... or could until just now, so a move of theirs may have been made before they knew.
		[[nodiscard]] bool Takes(Player a_who, std::uint32_t a_house, Clock::time_point a_now) const
		{
			return May(a_who, a_house) || std::ranges::any_of(before, [&](const Before& a_before) {
				return a_now - a_before.until < grace && MayBy(a_before.owners, a_before.session, a_who, a_house);
			});
		}

		// The owners in whose own copy of that house a move of a_who's is not made: each keeps their own chests, so two who own
		// the same house and don't let each other in never touch each other's things. Said as the move is made, and kept with
		// it: a rule changed later must not bring old moves into a chest they never were in. a_undo: it undoes a move of before
		// a load, which one who owns no such house made in every copy, so it goes to every copy.
		[[nodiscard]] std::vector<Player> NotFor(Player a_who, std::uint32_t a_house, Clock::time_point a_now, bool a_undo = false) const
		{
			if (a_undo && !Owns(a_who, a_house)) {
				return {};
			}
			std::vector<Player> out;
			for (const auto& [player, owner] : owners) {
				if (player == a_who || !owner.houses.contains(a_house) || Lets(owner, session, a_who)) {
					continue;
				}
				const bool until = std::ranges::any_of(before, [&](const Before& a_before) {
					const auto was = a_before.owners.find(player);
					return a_now - a_before.until < grace && was != a_before.owners.end() && was->second.houses.contains(a_house) && Lets(was->second, a_before.session, a_who);
				});
				if (!until) {
					out.push_back(player);
				}
			}
			return out;
		}

		// The houses closed to a_who, each with an owner's name.
		[[nodiscard]] std::vector<std::pair<std::uint32_t, std::string>> ClosedTo(Player a_who) const
		{
			std::map<std::uint32_t, std::string> out;
			for (const auto& [player, owner] : owners) {
				for (const auto house : owner.houses) {
					if (!out.contains(house) && !May(a_who, house)) {
						out.emplace(house, owner.name);
					}
				}
			}
			return { out.begin(), out.end() };
		}

		[[nodiscard]] const Owner* Of(Player a_who) const
		{
			const auto it = owners.find(a_who);
			return it == owners.end() ? nullptr : &it->second;
		}
		[[nodiscard]] Rule Default() const { return session; }

		void Clear()
		{
			owners.clear();
			before.clear();
			refused = 0;
		}

	private:
		using Owners = std::map<Player, Owner>;

		// How it was until a change, kept for GRACE.
		struct Before
		{
			Clock::time_point until;
			Owners            owners;
			Rule              session;
		};
		static constexpr std::size_t MAX_BEFORE = 16;

		[[nodiscard]] static bool Lets(const Owner& a_owner, Rule a_session, Player a_who)
		{
			const auto rule = a_owner.rule == Rule::kSession ? a_session : a_owner.rule;
			return rule == Rule::kEveryone || (rule == Rule::kChosen && a_who != 0 && a_owner.chosen.contains(a_who));
		}

		[[nodiscard]] static bool MayBy(const Owners& a_owners, Rule a_session, Player a_who, std::uint32_t a_house)
		{
			bool owned = false;
			for (const auto& [player, owner] : a_owners) {
				if (!owner.houses.contains(a_house)) {
					continue;
				}
				owned = true;
				if (player == a_who || Lets(owner, a_session, a_who)) {
					return true;
				}
			}
			return !owned;
		}

		template <class Make>
		bool Change(Clock::time_point a_now, Make a_make)
		{
			std::erase_if(before, [&](const Before& a_before) { return a_now - a_before.until >= grace; });
			Before was{ a_now, owners, session };
			if (!a_make()) {
				return false;
			}
			if (before.size() >= MAX_BEFORE) {
				before.erase(before.begin() + 1);  // the oldest stays: it is the one a late move most likely was made under
			}
			before.push_back(std::move(was));
			return true;
		}

		Clock::duration     grace;
		Owners              owners;
		std::vector<Before> before;
		Rule                session = Rule::kEveryone;
		std::size_t         refused = 0;
	};

	// Which house a chest is in, as the games of the players who own the house say it. Each player's word is kept by itself, for
	// as long as they are here and the house is theirs, and counts for their own copy alone: a move goes by the house it names,
	// and where that is another than an owner says (or none), it isn't made in the copy of that owner, unless they let its maker in.
	class Chests
	{
	public:
		using Player = Book::Player;
		static constexpr std::size_t MAX_CHESTS = 4096;  // of one player

		// a_who's game says a_chest is in a_house, which is theirs.
		void Say(Player a_who, std::uint32_t a_chest, std::uint32_t a_house)
		{
			if (a_who == 0 || a_chest == 0 || a_house == 0) {
				return;
			}
			auto& theirs = said[a_who];
			if (theirs.size() < MAX_CHESTS || theirs.contains(a_chest)) {
				theirs[a_chest] = a_house;
			}
		}

		// Whether a game said that a_chest is in a_house.
		[[nodiscard]] bool In(std::uint32_t a_chest, std::uint32_t a_house) const
		{
			return std::ranges::any_of(said, [&](const auto& a_one) {
				const auto it = a_one.second.find(a_chest);
				return it != a_one.second.end() && it->second == a_house;
			});
		}

		// The players who say that a_chest is in another house than a_named (0: none is named), each with theirs.
		[[nodiscard]] std::vector<std::pair<Player, std::uint32_t>> Others(std::uint32_t a_chest, std::uint32_t a_named) const
		{
			std::vector<std::pair<Player, std::uint32_t>> out;
			for (const auto& [player, theirs] : said) {
				if (const auto it = theirs.find(a_chest); it != theirs.end() && it->second != a_named) {
					out.emplace_back(player, it->second);
				}
			}
			return out;
		}

		// a_house is no longer a_who's.
		void Lost(Player a_who, std::uint32_t a_house)
		{
			if (const auto it = said.find(a_who); it != said.end()) {
				std::erase_if(it->second, [&](const auto& a_one) { return a_one.second == a_house; });
			}
		}
		void Left(Player a_who) { said.erase(a_who); }
		void Clear() { said.clear(); }

	private:
		std::map<Player, std::map<std::uint32_t, std::uint32_t>> said;
	};

	// The containers in houses that a quest needs, as each game in the session says it of its own quests: one game's word is enough,
	// since a click can take a thing out of a quest's hands in one game alone.
	class Held
	{
	public:
		using Player = Book::Player;

		// All of a_who's. Whether that changes what is held at all.
		bool Say(Player a_who, const std::vector<std::uint32_t>& a_chests)
		{
			const auto was = All();
			std::set<std::uint32_t> now{ a_chests.begin(), a_chests.end() };
			now.erase(0);
			if (now.empty()) {
				held.erase(a_who);
			} else {
				held[a_who] = std::move(now);
			}
			return All() != was;
		}
		bool Left(Player a_who) { return Say(a_who, {}); }

		[[nodiscard]] std::vector<std::uint32_t> All() const
		{
			std::set<std::uint32_t> out;
			for (const auto& [player, theirs] : held) {
				out.insert(theirs.begin(), theirs.end());
			}
			return { out.begin(), out.end() };
		}
		void Clear() { held.clear(); }

	private:
		std::map<Player, std::set<std::uint32_t>> held;
	};

	// What was done at a house's chests before its owner said it is theirs, by those the owner doesn't let in, move by move in
	// the log's order: what they put there reaches the owner's copy, or it would be nowhere, and so does their taking that out
	// again. What they took of the owner's does not, nor what gave that back.
	class BeforeOwner
	{
	public:
		using Player = Book::Player;
		[[nodiscard]] bool Withholds(const Protocol::LootEntry& a_move)
		{
			if (a_move.kind == Protocol::LootEntry::kEmptied) {
				return true;
			}
			auto&      one = sums[{ a_move.playerId, a_move.holderId, a_move.itemId, Protocol::MarkKey(a_move.marks) }];
			const auto less = [&](std::int64_t& a_sum) {
				const bool covered = a_sum >= a_move.count;
				a_sum -= covered ? a_move.count : 0;
				return covered;
			};
			if (a_move.Puts()) {
				if (a_move.undo && less(one.kept)) {
					return true;
				}
				one.put += a_move.count;
				return false;
			}
			if (less(one.put)) {
				return false;
			}
			one.kept += a_move.count;
			return true;
		}

	private:
		struct Sum
		{
			std::int64_t put = 0;   // theirs in the owner's copy
			std::int64_t kept = 0;  // taken, but not from the owner's copy
		};
		std::map<std::tuple<Player, std::uint32_t, std::uint32_t, std::uint64_t>, Sum> sums;  // by the player, the chest, the item and its marks
	};
}
