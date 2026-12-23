#pragma once

#include <cstdint>
#include <string_view>

// Which friend hosts a room, from what their rich presence says (src/steam/Steam.cpp), free of Steam so it is unit tested
// (tests/HostPresenceTests.cpp).
//
// Every player in a session advertises the lobby it is in ("connect"), so Steam's "Join Game" works through any of them.
// So a lobby alone does not say its friend hosts: 2026-12-19 the friends list showed a friend who had joined a room as
// hosting one. A host says so in its own key (KEY = "1"); a friend is listed as hosting only with that key and a lobby.
// Steam's own word of the lobby a friend is in is the same: any member's, never a sign of hosting.
namespace HostPresence
{
	inline constexpr auto KEY = "skyrimcoop_host";
	inline constexpr auto HOSTING = "1";

	// The value our own KEY holds: "1" while we host, "" (cleared) otherwise.
	[[nodiscard]] constexpr std::string_view ValueFor(bool a_hosting) { return a_hosting ? std::string_view{ HOSTING } : std::string_view{}; }

	// A friend hosts a room we can join: their KEY says so, and they name a lobby.
	[[nodiscard]] constexpr bool Hosts(std::string_view a_hostKey, std::uint64_t a_lobby) { return a_lobby != 0 && a_hostKey == HOSTING; }
}
