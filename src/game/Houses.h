#pragma once

#include "Protocol.h"

#include <cstdint>
#include <optional>
#include <string>

// Our game's side of who may use a house's chests (docs/DESIGN.md "A house's chests"): what the server says our player may
// (kHouseRights), and whom our player lets in at their own (kHouses). The rules themselves: common/HouseBook.h.
namespace Houses
{
	// The house a reference is in or at (its yard too), by its location's form ID: one the game's data mark as a player's house
	// (0: none). Any thread that may read the reference.
	[[nodiscard]] std::uint32_t Of(const RE::TESObjectREFR* a_ref);

	// Each frame, in a session or not: which houses our player owns is read now and then.
	void Look();

	// Whether our player owns a_house in the world loaded now, as last read (Look). Any thread.
	[[nodiscard]] bool Ours(std::uint32_t a_house);

	void Heard(const Protocol::HouseRights& a_rights);

	// Whether our player lets a friend at the chests of their own houses.
	[[nodiscard]] bool LetsIn(std::uint32_t a_player);
	// Whether the server has heard on this connection that a_house is ours.
	[[nodiscard]] bool Said(std::uint32_t a_house);

	// Whether the houses our player owns in the world loaded now are read, and the server has heard of them on this connection.
	[[nodiscard]] bool Told();

	// Whether a quest of any game in the session needs a_chest: a container in a house, open to everybody meanwhile. Any thread.
	[[nodiscard]] bool Held(std::uint32_t a_chest);

	// Whether our player may not use the chests of a_house, and whose it is. Any thread.
	[[nodiscard]] std::optional<std::string> ClosedBy(std::uint32_t a_house);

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
