#pragma once

#include "Protocol.h"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

// What our game knows of the houses' rules, with no game in it (Houses.cpp holds one).
namespace Houses
{
	class Known
	{
	public:
		// The server knows whom we chose from our last connection of this session: our own set is empty after a restart of
		// the game only, and then theirs is taken over, once.
		void Heard(const Protocol::HouseRights& a_rights)
		{
			rights = a_rights;
			if (!touched && chosen.empty()) {
				chosen.insert(a_rights.chosen.begin(), a_rights.chosen.end());
			}
			heard = true;
		}

		// a_space: a house, or a container somebody claims (ClaimRules::Space).
		[[nodiscard]] std::optional<std::string> ClosedBy(std::uint32_t a_space) const
		{
			if (a_space == 0) {
				return std::nullopt;
			}
			if (const auto one = Claimed(a_space); one && one->closed) {
				return one->owner;
			}
			const auto it = std::ranges::find(rights.closed, a_space, &Protocol::HouseRights::Closed::house);
			return it == rights.closed.end() ? std::nullopt : std::optional{ it->owner };
		}

		// A container another player claims.
		[[nodiscard]] const Protocol::HouseRights::Claimed* Claimed(std::uint32_t a_chest) const
		{
			const auto it = std::ranges::find(rights.claimed, a_chest, &Protocol::HouseRights::Claimed::chest);
			return it == rights.claimed.end() || (it->owner.empty() && !it->closed) ? nullptr : &*it;
		}

		// Whether a quest of any game needs a_chest: open to everybody, whoever's the house is.
		[[nodiscard]] bool Held(std::uint32_t a_chest) const { return std::ranges::find(rights.held, a_chest) != rights.held.end(); }

		// Whether our player lets a_player at their own chests, as the server last had it. a_own: at one with a rule of its own.
		[[nodiscard]] bool LetsIn(std::uint32_t a_player, std::optional<Protocol::HouseRule> a_own = std::nullopt) const
		{
			const auto ours = a_own.value_or(rights.rule);
			const auto rule = ours == Protocol::HouseRule::kSession ? rights.session : ours;
			return rule == Protocol::HouseRule::kEveryone || (rule == Protocol::HouseRule::kChosen && std::ranges::find(rights.chosen, a_player) != rights.chosen.end());
		}

		// The server has heard that a_house is ours.
		[[nodiscard]] bool Said(std::uint32_t a_house) const { return said && std::ranges::find(said->houses, a_house) != said->houses.end(); }

		// The server's last word from us is that a_houses are all of ours, and a_claims: what it sends of the moves at them is judged by that.
		[[nodiscard]] bool Told(std::vector<std::uint32_t> a_houses, const std::vector<Protocol::ChestClaim>& a_claims = {}) const
		{
			std::ranges::sort(a_houses);
			return said && said->houses == a_houses && said->claims == a_claims;
		}

		// The server has said its first word: our player is in its session.
		[[nodiscard]] bool Hears() const { return heard; }

		void Choose(std::uint32_t a_player, bool a_in)
		{
			touched = true;
			if (!a_in) {
				chosen.erase(a_player);
			} else if (chosen.size() < Protocol::MAX_HOUSE_CHOSEN) {
				chosen.insert(a_player);
			}
		}
		[[nodiscard]] bool Chosen(std::uint32_t a_player) const { return chosen.contains(a_player); }

		// Nothing before the server's first word: it brings back whom we chose.
		[[nodiscard]] std::optional<Protocol::HouseClaim> News(Protocol::HouseRule a_rule, std::vector<std::uint32_t> a_houses, std::vector<std::uint32_t> a_held = {},
			std::vector<Protocol::ChestClaim> a_claims = {})
		{
			if (!heard) {
				return std::nullopt;
			}
			std::ranges::sort(a_houses);
			std::ranges::sort(a_held);
			Protocol::HouseClaim now{ std::move(a_houses), a_rule, { chosen.begin(), chosen.end() }, std::move(a_held), std::move(a_claims) };
			if (now == said) {
				return std::nullopt;
			}
			said = now;
			return now;
		}

		void Joined()
		{
			said.reset();
			heard = false;
		}

		[[nodiscard]] const Protocol::HouseRights& Rights() const { return rights; }

	private:
		Protocol::HouseRights               rights;
		std::set<std::uint32_t>             chosen;
		std::optional<Protocol::HouseClaim> said;
		bool                                touched = false;
		bool                                heard = false;
	};
}
