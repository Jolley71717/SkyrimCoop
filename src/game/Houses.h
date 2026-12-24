#pragma once

#include "Protocol.h"

#include <cstdint>
#include <optional>
#include <string>

// Our game's side of who may use a house's chests (docs/DESIGN.md "A house's chests"): what the server says our player may
// (kHouseRights), and whom our player lets in at their own (kHouses). The rules themselves: common/HouseBook.h.
namespace Houses
{
	void Heard(const Protocol::HouseRights& a_rights);

	// Whether our player may not use the chests of a_house, and whose it is.
	[[nodiscard]] std::optional<std::string> ClosedBy(std::uint32_t a_house);

	// The friends our player lets in, by their number in the session; until it ends.
	void               Choose(std::uint32_t a_player, bool a_in);
	[[nodiscard]] bool Chosen(std::uint32_t a_player);

	// Each frame in the session: what to tell the server, when it is news to it.
	[[nodiscard]] std::optional<Protocol::HouseClaim> News(Protocol::HouseRule a_rule);

	// A new connection: the server hears it all again.
	void Joined();
	// The session is over.
	void Clear();

	[[nodiscard]] std::string Describe();
}
