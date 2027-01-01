#pragma once

#include "Protocol.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Our game's side of who may use a house's chests, and any container a player claims (docs/DESIGN.md "A house's chests", "A chest of
// one's own"): what the server says our player may (kHouseRights), and whom our player lets in at their own (kHouses). The rules
// themselves: common/HouseBook.h.
namespace Houses
{
	// The house a reference is in or at (its yard too), by its location's form ID: one the game's data mark as a player's house
	// (0: none). Any thread that may read the reference.
	[[nodiscard]] std::uint32_t Of(const RE::TESObjectREFR* a_ref);

	// Whose rule is asked at a container: its own, if our player or anybody in the session claims it, else its house's, else none's (0).
	// The one answer for all who ask; Ours and ClosedBy take it. a_ref: the container a_chest, one the game's data place. Any thread.
	[[nodiscard]] std::uint32_t Space(std::uint32_t a_chest, const RE::TESObjectREFR* a_ref);

	// Each frame, in a session or not: which houses our player owns is read now and then.
	void Look();

	// Whether our player owns a_space, a house or a container they claim, in the world loaded now, as last read (Look). Any thread.
	[[nodiscard]] bool Ours(std::uint32_t a_space);

	// The claims our player made in this session that the server did not take: they are gone, and our player is to hear why.
	[[nodiscard]] std::vector<Protocol::HouseRights::Refused> Heard(const Protocol::HouseRights& a_rights);

	// Whether our player lets a friend at the chests of their own houses, a_chest by its own rule if it has one.
	[[nodiscard]] bool LetsIn(std::uint32_t a_player, std::uint32_t a_chest);
	// Whether the server has heard on this connection that a_house is ours.
	[[nodiscard]] bool Said(std::uint32_t a_house);

	// Whether the houses our player owns in the world loaded now are read, and the server has heard of them, and of what our player
	// claims, on this connection.
	[[nodiscard]] bool Told();

	// Whether a quest of any game in the session needs a_chest: a container in a house or claimed, open to everybody meanwhile. Any thread.
	[[nodiscard]] bool Held(std::uint32_t a_chest);

	// Whether our player may not use the chests of a_space, a house or a claimed container, and whose it is. Any thread.
	[[nodiscard]] std::optional<std::string> ClosedBy(std::uint32_t a_space);

	// ---- the containers our player claims (ClaimRules)

	// What a_chest is to our player's claims. Look reads soon whether a quest of our game needs it.
	struct Claim
	{
		std::optional<Protocol::HouseRule> rule;      // our player's claim; none: they don't claim it
		std::optional<std::string>         others;    // another player who does
		bool                               ourHouse = false;
		bool                               held = false;  // a quest needs it
		bool                               full = false;  // no room for one more claim
	};
	void                AskOf(std::uint32_t a_chest);
	[[nodiscard]] Claim ClaimOf(std::uint32_t a_chest, std::uint32_t a_house);
	// Our player says who may use a_chest, in a_house (0: in none). False: no room.
	bool SetClaim(std::uint32_t a_chest, std::uint32_t a_house, Protocol::HouseRule a_rule);
	// Whether one of them is for the friends chosen.
	[[nodiscard]] bool ClaimsForChosen();

	// The co-save: the containers our player claims, by their plugins' names.
	inline constexpr std::uint32_t COSAVE_CLAIMS = 0x4C434B53;  // "SKCL"
	inline constexpr std::uint32_t COSAVE_CLAIMS_VERSION = 1;  // ClaimRules::Book::VERSION
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// The friends our player lets in, by their number in the session; until it ends.
	void               Choose(std::uint32_t a_player, bool a_in);
	[[nodiscard]] bool Chosen(std::uint32_t a_player);

	// Each frame in the session: what to tell the server, when it is news to it.
	[[nodiscard]] std::optional<Protocol::HouseClaim> News(Protocol::HouseRule a_rule);

	// A new connection: the server hears it all again.
	void Joined();
	// The world is about to be another: who owns what in it is read anew.
	void ForgetWorld();
	// The session is over.
	void Clear();

	[[nodiscard]] std::string Describe();
}
