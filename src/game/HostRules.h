#pragma once

#include "Protocol.h"

#include <chrono>
#include <string>

// The host's rules for everyone in the session (docs/DESIGN.md, "Host rules"; protocol 49, kRules): whether players can hurt
// each other, always or in a duel they agreed to (Duels.h), how long one who is down waits for help, and the difficulty. The host's game says its own settings, the server
// sends them to every game, the host's too, and each game plays by what it heard. Outside a session: the defaults, which are
// how a session without them is (friendly fire off, 45 s, each player's own difficulty).
namespace HostRules
{
	void Heard(const Protocol::Rules& a_rules);
	// Once a tick in a session. The difficulty is the player's own field (PlayerCharacter +0xB08, SE +0xAF8), which the engine
	// reads at each loss of health (+6797C0 and +6892F0, through +421CC0; SE +3C1200) and writes itself from the player's setting
	// (iDifficulty:GamePlay, by +754640) after a load and in the settings menu: so it is set again when it differs. The
	// setting itself is never touched.
	void Frame();
	// The session is over: the defaults, and the player's own difficulty back.
	void Clear();

	// Any thread.
	[[nodiscard]] bool FriendlyFire();
	[[nodiscard]] bool Duels();
	[[nodiscard]] bool GroupUp();
	[[nodiscard]] bool MenusRunOn();  // false outside a session: the game's menus stop it as ever
	[[nodiscard]] std::chrono::seconds DownFor();

	// Developer channel `rules`.
	[[nodiscard]] std::string Describe();
}
