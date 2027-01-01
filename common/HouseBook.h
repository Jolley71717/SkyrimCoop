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
// A container a player claims ("A chest of one's own") is theirs as a house is, with a rule of its own that goes before the house's: the
// same book, so all that holds for a house's chest holds for it.
namespace Houses
{
	using Rule = Protocol::HouseRule;

	// Where a move is made: the house it is in (0: none) and the container (0: not asked about).
	struct Place
	{
		Place(std::uint32_t a_house = 0, std::uint32_t a_chest = 0) :
			house(a_house), chest(a_chest)
		{}
		std::uint32_t house;
		std::uint32_t chest;
	};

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
		static constexpr std::size_t MAX_CLAIMS = Protocol::MAX_CLAIMS;    // of one player
		static constexpr std::size_t MAX_CLAIMED = Protocol::MAX_CLAIMED;  // of all

		explicit Book(Clock::duration a_grace = GRACE) :
			grace(a_grace)
		{}

		struct Claim
		{
			std::uint32_t house = 0;  // the container is in
			Rule          rule = Rule::kOwner;
			bool          fresh = false;  // made in this session: until then the container was open to all, in the owner's world too
			bool          operator==(const Claim&) const = default;
		};
		struct Owner
		{
			std::string             name;
			std::set<std::uint32_t> houses;
			Rule                    rule = Rule::kSession;
			std::set<Player>      chosen;
			std::map<std::uint32_t, Claim> claims;  // by the container
			bool                    operator==(const Owner&) const = default;
			[[nodiscard]] bool      Nothing() const { return houses.empty() && claims.empty(); }
		};
		using Refusals = std::vector<Protocol::HouseRights::Refused>;

		// The host's default: everyone or the owner alone (another rule: everyone).
		bool SetDefault(Rule a_rule, Clock::time_point a_now)
		{
			const auto rule = a_rule == Rule::kOwner ? Rule::kOwner : Rule::kEveryone;
			return Change(a_now, [&] { return std::exchange(session, rule) != rule; });
		}

		// a_who's game says its houses and claims and their rules, all of it. Whether anything changed. Past MAX_HOUSES the rest is left out.
		// One with no house, no claim and nobody chosen is not kept. Full of others' houses it takes no new owner (Refused).
		// a_refused: the claims not taken. First come: a fresh one on what another claims or has in their house is refused. One from a
		// save stands beside the other's, as two do who own one house.
		bool Say(Player a_who, Owner a_owner, Clock::time_point a_now, Refusals* a_refused = nullptr)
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
			Judge(a_who, a_owner, it == owners.end() ? nullptr : &it->second, a_refused);
			const bool nothing = a_owner.Nothing() && a_owner.chosen.empty();
			if (it == owners.end() ? nothing : it->second == a_owner) {
				return false;
			}
			if (it == owners.end() && owners.size() >= MAX_OWNERS) {
				const auto idle = std::ranges::find_if(owners, [](const auto& a_one) { return a_one.second.Nothing(); });
				if (idle == owners.end()) {
					for (const auto& [chest, claim] : a_owner.claims) {
						Refuse(a_refused, chest, Protocol::HouseRights::Why::kFull);
					}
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

		[[nodiscard]] bool Owns(Player a_who, Place a_place) const
		{
			const auto it = owners.find(a_who);
			return a_who != 0 && it != owners.end() && RuleOf(it->second, In(owners, a_place));
		}

		// How many owners it had no room for.
		[[nodiscard]] std::size_t Refused() const { return refused; }

		// Whether a_owner lets a_who at their chests, or at the one of a_place by its own rule (their own say, whatever another owner's is).
		[[nodiscard]] bool LetsIn(Player a_owner, Player a_who, Place a_place = {}) const
		{
			const auto it = owners.find(a_owner);
			return a_who == a_owner || it == owners.end() || Lets(it->second, RuleOf(it->second, In(owners, a_place)).value_or(it->second.rule), session, a_who);
		}

		// Whether a_who may use that house's chests, or that container: what nobody owns or claims, their own (in their own save, whoever
		// else owns it too), or what an owner lets them in.
		[[nodiscard]] bool May(Player a_who, Place a_place) const { return MayBy(owners, session, a_who, a_place); }

		// ... or could until just now, so a move of theirs may have been made before they knew.
		[[nodiscard]] bool Takes(Player a_who, Place a_place, Clock::time_point a_now) const
		{
			return May(a_who, a_place) || std::ranges::any_of(before, [&](const Before& a_before) {
				return a_now - a_before.until < grace && MayBy(a_before.owners, a_before.session, a_who, a_place);
			});
		}

		// The owners in whose own copy of that house a move of a_who's is not made: each keeps their own chests, so two who own
		// the same house and don't let each other in never touch each other's things. Said as the move is made, and kept with
		// it: a rule changed later must not bring old moves into a chest they never were in. a_undo: it undoes a move of before
		// a load, which one who owns no such house made in every copy, so it goes to every copy.
		[[nodiscard]] std::vector<Player> NotFor(Player a_who, Place a_place, Clock::time_point a_now, bool a_undo = false) const
		{
			if (a_undo && !Owns(a_who, a_place)) {
				return {};
			}
			std::vector<Player> out;
			const auto          place = In(owners, a_place);
			for (const auto& [player, owner] : owners) {
				const auto rule = player != a_who ? RuleOf(owner, place) : std::nullopt;
				if (!rule || Lets(owner, *rule, session, a_who)) {
					continue;
				}
				// A claim made just now: until then the container was open, in its owner's copy too.
				const auto claim = owner.claims.find(place.chest);
				const bool fresh = claim != owner.claims.end() && claim->second.fresh;
				const bool until = std::ranges::any_of(before, [&](const Before& a_before) {
					if (a_now - a_before.until >= grace) {
						return false;
					}
					const auto was = a_before.owners.find(player);
					const auto ruled = was != a_before.owners.end() ? RuleOf(was->second, place) : std::nullopt;
					return ruled ? Lets(was->second, *ruled, a_before.session, a_who) : fresh;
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

		// The containers anybody claims, each as a_who's game is to know it.
		[[nodiscard]] std::vector<Protocol::HouseRights::Claimed> Claimed(Player a_who) const
		{
			std::map<std::uint32_t, Protocol::HouseRights::Claimed> out;
			for (const auto& [player, owner] : owners) {
				for (const auto& [chest, claim] : owner.claims) {
					auto& one = out[chest];
					one.chest = chest;
					if (player == a_who) {
						one.ours = true;
					} else if (one.owner.empty()) {
						one.owner = owner.name;
					}
				}
			}
			std::vector<Protocol::HouseRights::Claimed> list;
			for (auto& [chest, one] : out) {
				one.closed = !May(a_who, { 0, chest });
				list.push_back(std::move(one));
			}
			return list;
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

		// a_place with the house that whoever claims the container says it is in, when none is named.
		[[nodiscard]] static Place In(const Owners& a_owners, Place a_place)
		{
			for (auto it = a_owners.begin(); a_place.house == 0 && a_place.chest != 0 && it != a_owners.end(); ++it) {
				if (const auto claim = it->second.claims.find(a_place.chest); claim != it->second.claims.end()) {
					a_place.house = claim->second.house;
				}
			}
			return a_place;
		}

		// a_owner's rule there: their claim's own, else their house's. None: it is none of theirs.
		[[nodiscard]] static std::optional<Rule> RuleOf(const Owner& a_owner, const Place& a_place)
		{
			if (const auto claim = a_place.chest != 0 ? a_owner.claims.find(a_place.chest) : a_owner.claims.end(); claim != a_owner.claims.end()) {
				return claim->second.rule;
			}
			return a_owner.houses.contains(a_place.house) ? std::optional{ a_owner.rule } : std::nullopt;
		}

		static void Refuse(Refusals* a_refused, std::uint32_t a_chest, Protocol::HouseRights::Why a_why, std::string a_owner = {})
		{
			if (a_refused) {
				a_refused->push_back({ a_chest, a_why, std::move(a_owner) });
			}
		}

		// Of the claims a_who's game says, those that stand are left in a_owner. a_was: what stood of theirs until now.
		void Judge(Player a_who, Owner& a_owner, const Owner* a_was, Refusals* a_refused) const
		{
			using Why = Protocol::HouseRights::Why;
			std::size_t others = 0;
			for (const auto& [player, owner] : owners) {
				others += player != a_who ? owner.claims.size() : 0;
			}
			a_owner.claims.erase(0);
			std::size_t kept = 0;
			for (auto it = a_owner.claims.begin(); it != a_owner.claims.end();) {
				auto& [chest, claim] = *it;
				const Claim* stood = a_was && a_was->claims.contains(chest) ? &a_was->claims.at(chest) : nullptr;
				std::optional<std::pair<Why, std::string>> why;
				if (stood) {
					claim.fresh = stood->fresh;
				} else if (claim.fresh) {
					for (const auto& [player, owner] : owners) {
						if (player == a_who) {
							continue;
						}
						if (owner.claims.contains(chest)) {
							why.emplace(Why::kTaken, owner.name);
							break;
						}
						if (claim.house != 0 && owner.houses.contains(claim.house) && !a_owner.houses.contains(claim.house)) {
							why.emplace(Why::kHouse, owner.name);
						}
					}
				}
				if (!why && (kept >= MAX_CLAIMS || others + kept >= MAX_CLAIMED)) {
					why.emplace(Why::kFull, std::string{});
				}
				if (why) {
					Refuse(a_refused, chest, why->first, std::move(why->second));
					it = a_owner.claims.erase(it);
				} else {
					++kept;
					++it;
				}
			}
		}

		[[nodiscard]] static bool Lets(const Owner& a_owner, Rule a_rule, Rule a_session, Player a_who)
		{
			const auto rule = a_rule == Rule::kSession ? a_session : a_rule;
			return rule == Rule::kEveryone || (rule == Rule::kChosen && a_who != 0 && a_owner.chosen.contains(a_who));
		}

		[[nodiscard]] static bool MayBy(const Owners& a_owners, Rule a_session, Player a_who, Place a_place)
		{
			const auto place = In(a_owners, a_place);
			bool       owned = false;
			for (const auto& [player, owner] : a_owners) {
				const auto rule = RuleOf(owner, place);
				if (!rule) {
					continue;
				}
				owned = true;
				if (player == a_who || Lets(owner, *rule, a_session, a_who)) {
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
