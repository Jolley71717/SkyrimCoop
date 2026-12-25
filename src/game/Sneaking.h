#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Sneaking as two, the game's side (docs/DESIGN.md, "Sneaking as two"; the rules are src/game/SneakRules.h).
// - Our player's sneaking as the game's detection reads it goes to the others when it changes (kSneakSelf), and a friend's
//   is given to that detection for their stand-in here.
// - The NPCs we run say how far they have noticed a friend who sneaks, to that friend's game (kSneakSeen); there it decides
//   the friend's sneak attack on the copy, and opens the sneak eye. Nothing else: thefts, trespass and pickpocketing are
//   judged by the copy as before.
//
// Main thread, but the hooks: the detection job (one of the game's job threads), and whatever thread reckons a hit.
namespace Sneaking
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// Once, at kDataLoaded. Each part that cannot be hooked says why, and the rest goes on.
	void Install();
	void Started(std::uint32_t a_ourId);
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::SneakSelf& a_msg);
	void Heard(const Protocol::SneakSeen& a_msg);
	// The session ended. A load needs none: the stand-ins and copies are read anew each frame, and what the friends said of
	// themselves still holds (they say it only when it changes).
	void Clear();

	// Developer channel `sneak`: ours, each friend's, what was said and heard, and how often the engine was given either.
	// `sneak look <local id>`: that NPC's detection of our player as the engine has it, its runner's word, and its
	// detection of each stand-in.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
