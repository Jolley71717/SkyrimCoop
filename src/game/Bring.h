#pragma once

#include "Protocol.h"
#include "game/BringRules.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Bring my friends (docs/DESIGN.md, "Bring my friends"; the rule is in src/game/BringRules.h): the bring key (iBringKey
// in SkyrimCoop.ini, F8) or the menu's "Bring friends to me" asks every other player to come to ours; each friend's own
// game moves its player here as the console's moveto does, or refuses and says why, and the answer comes back to us.
// Main thread.
namespace Bring
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// Listens for the bring key (the game's input events). Once, when the game's data is loaded.
	void Install();
	// Asks next frame, as the key does (the menu's row, the dev channel).
	void Ask();
	// Each frame while in the session: sends our ask when one was made, and answers friends' asks heard.
	void Frame(const SendFn& a_send);
	// A friend's ask or answer (kBring).
	void Heard(const Protocol::Bring& a_msg);
	// The engine's move of our player into an interior or a worldspace, taken at their next update behind its loading screen
	// where one is needed (Bring.cpp, MoveInto). Downed takes a player to where the whole group starts again by it.
	void MoveOurs(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, RE::TESWorldSpace* a_world, const RE::NiPoint3& a_position, float a_heading);
	// Where a friend stands: an interior cell, or a worldspace, and the spot there.
	struct Spot
	{
		std::uint32_t cell = 0;
		std::uint32_t world = 0;
		float         x = 0.0f, y = 0.0f, z = 0.0f;
		float         heading = 0.0f;
	};
	// Our player to a friend: next to their stand-in when it is loaded here, else to the spot. Or why not, by Bring's rule
	// (BringRules::Refuse): kCame when moved, and a_how says how. Nothing is shown or sent (also GoTo.cpp's move).
	[[nodiscard]] BringRules::Answer Move(std::uint32_t a_friend, const Spot& a_spot, std::string& a_how);
	// Whether that friend is in a place our player can be brought to at all: one this game has, and not Sovngarde before its time.
	[[nodiscard]] bool Reachable(std::uint32_t a_friend, const Spot& a_spot);
	// Our player to a spot by the same rule, with no friend there, in a session or not.
	[[nodiscard]] BringRules::Answer MoveToSpot(const Spot& a_spot);
	// What would keep our player from going to a spot, as Move looks at them (also Crossings.cpp).
	[[nodiscard]] BringRules::State Ours(const Spot& a_spot);
	// Leaving the session.
	void Clear();
	// Dev channel `bring [status]`: `bring` asks as the key does; `bring status` says the counters:
	// asks sent, answers heard (came, and refused by reason), asks heard and what we answered.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
