#pragma once

#include "Protocol.h"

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
	// Leaving the session.
	void Clear();
	// Dev channel `bring [status]`: `bring` asks as the key does; `bring status` says the counters:
	// asks sent, answers heard (came, and refused by reason), asks heard and what we answered.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
