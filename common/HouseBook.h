#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

// Who may use the chests of a player's houses (docs/DESIGN.md, "A house's chests"): the server's book. Each game says which
// houses its player owns and whom they let in; the server judges every move at a house's chest by it and says each game its
// player's rights. A house is a form of the load order, in the session's numbering. Players are kept by identity, so an
// owner who left, and a friend who comes back, find it as it was. Kept free of the server's loop: tests/HouseTests.cpp.
namespace Houses
{
	enum class Rule : std::uint8_t
	{
		kSession = 0,   // as the host set it for the session
		kEveryone = 1,
		kChosen = 2,    // the friends the owner chose
		kOwner = 3,     // nobody but the owner
	};
	inline constexpr std::uint8_t RULES = 4;

	class Book
	{
	public:
		using Clock = std::chrono::steady_clock;
		using Identity = std::uint64_t;

		// A move made before the word that the chest is closed reached its maker still counts for this long.
		static constexpr auto        GRACE = std::chrono::seconds(10);
		static constexpr std::size_t MAX_HOUSES = 256;  // one player's
		static constexpr std::size_t MAX_CHOSEN = 64;
		static constexpr std::size_t MAX_OWNERS = 256;  // in a session's run

		struct Owner
		{
			std::string             name;
			std::set<std::uint32_t> houses;
			Rule                    rule = Rule::kSession;
			std::set<Identity>      chosen;
			bool                    operator==(const Owner&) const = default;
		};

		// The host's default: everyone or the owner alone (another rule: everyone).
		bool SetDefault(Rule a_rule, Clock::time_point a_now)
		{
			const auto rule = a_rule == Rule::kOwner ? Rule::kOwner : Rule::kEveryone;
			return Change(a_now, [&] { return std::exchange(session, rule) != rule; });
		}

		// a_who's game says its houses and their rule, all of it. Whether anything changed. A player with no identity (0) owns
		// none here. Past MAX_HOUSES the rest is left out.
		bool Say(Identity a_who, Owner a_owner, Clock::time_point a_now)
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
			if (it == owners.end() && owners.size() >= MAX_OWNERS) {
				return false;
			}
			if (it != owners.end() && it->second == a_owner) {
				return false;
			}
			return Change(a_now, [&] {
				owners[a_who] = std::move(a_owner);
				return true;
			});
		}

		[[nodiscard]] bool Owns(Identity a_who, std::uint32_t a_house) const
		{
			const auto it = owners.find(a_who);
			return a_who != 0 && it != owners.end() && it->second.houses.contains(a_house);
		}

		// Whether a_who may use that house's chests: a house nobody owns, their own (in their own save, whoever else owns it
		// too), or one an owner lets them in.
		[[nodiscard]] bool May(Identity a_who, std::uint32_t a_house) const { return MayBy(owners, session, a_who, a_house); }

		// ... or could until just now, so a move of theirs may have been made before they knew.
		[[nodiscard]] bool Takes(Identity a_who, std::uint32_t a_house, Clock::time_point a_now) const
		{
			return May(a_who, a_house) || std::ranges::any_of(before, [&](const Before& a_before) {
				return a_now - a_before.until < GRACE && MayBy(a_before.owners, a_before.session, a_who, a_house);
			});
		}

		// The owners in whose own copy of that house a move of a_who's is not made: each keeps their own chests, so two who own
		// the same house and don't let each other in never touch each other's things. Said as the move is made, and kept with
		// it: a rule changed later must not bring old moves into a chest they never were in.
		[[nodiscard]] std::vector<Identity> NotFor(Identity a_who, std::uint32_t a_house, Clock::time_point a_now) const
		{
			std::vector<Identity> out;
			for (const auto& [identity, owner] : owners) {
				if (identity == a_who || !owner.houses.contains(a_house) || Lets(owner, session, a_who)) {
					continue;
				}
				const bool until = std::ranges::any_of(before, [&](const Before& a_before) {
					const auto was = a_before.owners.find(identity);
					return a_now - a_before.until < GRACE && was != a_before.owners.end() && was->second.houses.contains(a_house) && Lets(was->second, a_before.session, a_who);
				});
				if (!until) {
					out.push_back(identity);
				}
			}
			return out;
		}

		// The houses closed to a_who, each with an owner's name.
		[[nodiscard]] std::vector<std::pair<std::uint32_t, std::string>> ClosedTo(Identity a_who) const
		{
			std::map<std::uint32_t, std::string> out;
			for (const auto& [identity, owner] : owners) {
				for (const auto house : owner.houses) {
					if (!out.contains(house) && !May(a_who, house)) {
						out.emplace(house, owner.name);
					}
				}
			}
			return { out.begin(), out.end() };
		}

		[[nodiscard]] const Owner* Of(Identity a_who) const
		{
			const auto it = owners.find(a_who);
			return it == owners.end() ? nullptr : &it->second;
		}
		[[nodiscard]] Rule Default() const { return session; }

		void Clear()
		{
			owners.clear();
			before.clear();
		}

	private:
		using Owners = std::map<Identity, Owner>;

		// How it was until a change, kept for GRACE.
		struct Before
		{
			Clock::time_point until;
			Owners            owners;
			Rule              session;
		};
		static constexpr std::size_t MAX_BEFORE = 16;

		[[nodiscard]] static bool Lets(const Owner& a_owner, Rule a_session, Identity a_who)
		{
			const auto rule = a_owner.rule == Rule::kSession ? a_session : a_owner.rule;
			return rule == Rule::kEveryone || (rule == Rule::kChosen && a_who != 0 && a_owner.chosen.contains(a_who));
		}

		[[nodiscard]] static bool MayBy(const Owners& a_owners, Rule a_session, Identity a_who, std::uint32_t a_house)
		{
			bool owned = false;
			for (const auto& [identity, owner] : a_owners) {
				if (!owner.houses.contains(a_house)) {
					continue;
				}
				owned = true;
				if (identity == a_who || Lets(owner, a_session, a_who)) {
					return true;
				}
			}
			return !owned;
		}

		template <class Make>
		bool Change(Clock::time_point a_now, Make a_make)
		{
			std::erase_if(before, [&](const Before& a_before) { return a_now - a_before.until >= GRACE; });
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

		Owners              owners;
		std::vector<Before> before;
		Rule                session = Rule::kEveryone;
	};
}
