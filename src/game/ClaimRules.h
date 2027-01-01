#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The containers our player claims (docs/DESIGN.md "A chest of one's own"): which, by what rule, and how the save keeps them. Who may
// use one, and what becomes of what lies in it, are the houses' rules (common/HouseBook.h, HouseRules.h): a claimed container is a house
// of one chest. Kept free of the engine: tests/ClaimTests.cpp. Houses.cpp holds the book, HouseChests.cpp asks for the menu.
namespace ClaimRules
{
	using Rule = Protocol::HouseRule;

	// What a container is judged by.
	struct SpaceFacts
	{
		std::uint32_t chest = 0;     // 0: one that no rule is for (made as a game ran, no container)
		std::uint32_t house = 0;     // it is in; 0: in none
		bool          ours = false;     // our player claims it, in the save loaded
		bool          ourHouse = false;
		bool          claimed = false;  // somebody in the session does
	};
	// The one answer to whose rule is asked at a container: its own, as a house of one chest, else the house's, else none's (0). In our
	// player's own house somebody else's claim (of another session) never shuts our player out.
	[[nodiscard]] constexpr std::uint32_t Space(const SpaceFacts& a_facts)
	{
		if (a_facts.chest == 0) {
			return 0;
		}
		return a_facts.ours || (a_facts.claimed && !a_facts.ourHouse) ? a_facts.chest : a_facts.house;
	}

	struct Claim
	{
		std::uint32_t house = 0;  // the container is in, 0: in none
		Rule          rule = Rule::kOwner;
		bool          fresh = false;  // made in this session and not taken by the server yet

		bool operator==(const Claim&) const = default;
	};

	// A claim as the save names it: by plugins, for one whose plugin is not loaded now.
	struct Named
	{
		std::string   plugin;
		std::uint32_t chest = 0;
		std::string   housePlugin;
		std::uint32_t house = 0;
		Rule          rule = Rule::kOwner;

		bool operator==(const Named&) const = default;
	};

	class Book
	{
	public:
		static constexpr std::size_t   MOST = Protocol::MAX_CLAIMS;
		static constexpr std::size_t   MOST_GONE = 1024;  // of plugins not loaded, kept for the day they are
		static constexpr std::uint32_t VERSION = 1;
		static constexpr std::size_t   MAX_BYTES = sizeof(std::uint32_t) + (MOST + MOST_GONE) * (2 * (2 + Protocol::MAX_PLUGIN_NAME_LENGTH) + 9);

		// Our player says who may use a_chest. In their own house every rule stands for that one chest, and none (kSession) gives it back
		// to the house's. Anywhere else "everyone" is what it was before: no claim. False: there is no room for one more.
		bool Set(std::uint32_t a_chest, std::uint32_t a_house, bool a_ourHouse, Rule a_rule, bool a_inSession)
		{
			if (a_chest == 0) {
				return false;
			}
			if (a_rule == Rule::kSession || (a_rule == Rule::kEveryone && !a_ourHouse)) {
				claims.erase(a_chest);
				return true;
			}
			const auto it = claims.find(a_chest);
			if (it == claims.end() && claims.size() >= MOST) {
				return false;
			}
			claims[a_chest] = { a_house, a_rule, it != claims.end() ? it->second.fresh : a_inSession };
			return true;
		}

		// Whether a claim says anything: one for everyone does in a house of our player's alone (their save may be from before they had it).
		[[nodiscard]] static bool Stands(const Claim& a_claim, const std::set<std::uint32_t>& a_ours) { return a_claim.rule != Rule::kEveryone || a_ours.contains(a_claim.house); }

		[[nodiscard]] bool Has(std::uint32_t a_chest, const std::set<std::uint32_t>& a_ours) const
		{
			const auto it = claims.find(a_chest);
			return it != claims.end() && Stands(it->second, a_ours);
		}

		// None: no claim of ours.
		[[nodiscard]] std::optional<Rule> RuleOf(std::uint32_t a_chest) const
		{
			const auto it = claims.find(a_chest);
			return it == claims.end() ? std::nullopt : std::optional{ it->second.rule };
		}

		// What the session is told, in order.
		[[nodiscard]] std::vector<Protocol::ChestClaim> Said(const std::set<std::uint32_t>& a_ours) const
		{
			std::vector<Protocol::ChestClaim> out;
			for (const auto& [chest, claim] : claims) {
				if (Stands(claim, a_ours)) {
					out.push_back({ chest, claim.house, claim.rule, claim.fresh });
				}
			}
			return out;
		}

		// The server's word. What it took is no longer fresh, and a fresh one it refused is gone. One of an older save stays, refused
		// (the session is full) or not.
		void Heard(const Protocol::HouseRights& a_rights)
		{
			for (const auto& one : a_rights.claimed) {
				if (const auto it = claims.find(one.chest); one.ours && it != claims.end()) {
					it->second.fresh = false;
				}
			}
			for (const auto& one : a_rights.refused) {
				if (const auto it = claims.find(one.chest); it != claims.end() && it->second.fresh) {
					claims.erase(it);
				}
			}
		}

		// The session is over: what our player claimed is theirs from now on, as in any save.
		void Over()
		{
			for (auto& [chest, claim] : claims) {
				claim.fresh = false;
			}
		}

		[[nodiscard]] bool        Chosen() const { return std::ranges::any_of(claims, [](const auto& a_one) { return a_one.second.rule == Rule::kChosen; }); }
		[[nodiscard]] std::size_t Size() const { return claims.size(); }
		[[nodiscard]] std::size_t Gone() const { return gone.size(); }
		[[nodiscard]] const std::map<std::uint32_t, Claim>& All() const { return claims; }
		void Clear()
		{
			claims.clear();
			gone.clear();
		}

		// The co-save's record: a count, then for each its plugin and number, its house's, and the rule. a_name(form): plugin and number, an
		// empty name when it has none.
		template <class Name>
		[[nodiscard]] std::vector<std::uint8_t> Bytes(Name a_name) const
		{
			auto all = gone;
			for (const auto& [chest, claim] : claims) {
				const std::pair<std::string, std::uint32_t> its = a_name(chest);
				const std::pair<std::string, std::uint32_t> house = claim.house != 0 ? a_name(claim.house) : std::pair<std::string, std::uint32_t>{};
				if (!its.first.empty()) {
					all.push_back({ its.first, its.second, house.first, house.second, claim.rule });
				}
			}
			Protocol::Writer w;
			w.U32(static_cast<std::uint32_t>(all.size()));
			for (const auto& one : all) {
				w.LongStr(one.plugin, Protocol::MAX_PLUGIN_NAME_LENGTH);
				w.U32(one.chest);
				w.LongStr(one.housePlugin, Protocol::MAX_PLUGIN_NAME_LENGTH);
				w.U32(one.house);
				w.U8(static_cast<std::uint8_t>(one.rule));
			}
			return w.Data();
		}

		// Reads such a record. a_form(plugin, number): the form's ID in this load order, 0 when its plugin is not loaded. False: it is not
		// whole; the claims before the break stand.
		template <class Form>
		bool Load(std::uint32_t a_version, std::span<const std::uint8_t> a_bytes, Form a_form)
		{
			Clear();
			if (a_version != VERSION) {
				return false;
			}
			Protocol::Reader r{ a_bytes };
			const auto       count = r.U32();
			if (!r.Ok() || count > MOST + MOST_GONE) {
				return false;
			}
			for (std::uint32_t i = 0; i < count; ++i) {
				Named one;
				one.plugin = r.LongStr(Protocol::MAX_PLUGIN_NAME_LENGTH);
				one.chest = r.U32();
				one.housePlugin = r.LongStr(Protocol::MAX_PLUGIN_NAME_LENGTH);
				one.house = r.U32();
				const auto rule = r.U8();
				if (!r.Ok() || one.plugin.empty() || rule == 0 || rule >= Protocol::HOUSE_RULES) {
					return false;
				}
				one.rule = static_cast<Rule>(rule);
				const std::uint32_t chest = a_form(one.plugin, one.chest);
				if (chest != 0 && claims.size() < MOST) {
					claims[chest] = { one.housePlugin.empty() ? 0 : a_form(one.housePlugin, one.house), one.rule, false };
				} else if (gone.size() < MOST_GONE) {
					gone.push_back(std::move(one));
				}
			}
			return r.AtEnd();
		}

	private:
		std::map<std::uint32_t, Claim> claims;  // by the container
		std::vector<Named>             gone;
	};

	// Who may claim a container, as our game knows it. The server judges again what only it knows.
	struct Facts
	{
		bool there = false;    // our player opened one in this world, and it is in memory
		bool shared = false;   // the session shares what is in it: no merchant's, no jail's, none made as the game ran
		bool ours = false;     // claimed already, by us
		bool held = false;     // a quest needs it
		bool closed = false;   // to our player
		bool others = false;   // another player claims it, or, with ours, could shut our player out by their house
		bool full = false;     // no room for one more
	};
	enum class Can : std::uint8_t
	{
		kNone,  // nothing to show
		kYes,
		kBoth,  // to change it, but not to give it up: another decides there as well, and could shut our player out
		kQuest,
		kTheirs,  // another's, by a claim or by their house
		kFull,
	};
	[[nodiscard]] constexpr Can MayClaim(const Facts& a_facts)
	{
		if (!a_facts.there || !a_facts.shared) {
			return Can::kNone;
		}
		if (a_facts.ours) {
			return a_facts.others ? Can::kBoth : Can::kYes;  // to change it, or to give it up
		}
		if (a_facts.closed || a_facts.others) {
			return Can::kTheirs;
		}
		if (a_facts.held) {
			return Can::kQuest;
		}
		return a_facts.full ? Can::kFull : Can::kYes;
	}

	// The next rule the menu offers. In our player's own house "as the house" (kSession) is one of them, or there were no way back to it.
	// a_stays: it is not to be given up (Can::kBoth), which "everyone" would be.
	[[nodiscard]] constexpr Rule Next(Rule a_now, bool a_ourHouse, bool a_back, bool a_stays = false)
	{
		const int first = a_ourHouse ? 0 : a_stays ? 2 : 1;
		const int count = Protocol::HOUSE_RULES - first;
		const int now = (std::max)(static_cast<int>(a_now) - first, 0);
		return static_cast<Rule>((now + (a_back ? count - 1 : 1)) % count + first);
	}
}
