#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace RE
{
	class Actor;
}

// Dragon attacks that happen for the whole group, the game's side (docs/DESIGN.md, "Dragon attacks"; the rules are
// src/game/DragonRules.h). The dragon itself, its flight, its crash, its death and its soul are NpcSync's and each game's own
// scripts'. Here is what stands around it:
// - Said: a quest our game's Story Manager started that made itself a dragon, as it begins and ends
//   (kDragonAttacks). The server tells our game to end one that began where a friend's is on (kDragonStandDown).
// - The wait for the next one, put off in every game as it is in one (kDragonWait).
// - A dragon our game runs that fights: the others let theirs go of what a quest held it by (kDragonsUp).
// Main thread.
namespace Dragons
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// a_host: ours is the host's game, whose wait is the group's as it begins.
	void Started(std::uint32_t a_ourId, bool a_host);
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::DragonAttacks& a_msg);
	void Heard(const Protocol::DragonStandDown& a_msg);
	void Heard(const Protocol::DragonWait& a_msg);
	void Heard(const Protocol::DragonsUp& a_msg);
	// A player joined: the host's game says the wait again, for them. One who left: their attacks are no longer the session's.
	void Joined();
	void Left(std::uint32_t a_playerId);
	void Clear();
	// A load or a new game takes the world.
	void ForgetWorld(bool a_newGame = false);

	// Developer channel `dragons`: days=<until the next may come here>, own=<what our scripts would make it now>, ours and theirs (attacks that go on), and the counts.
	// For a lane's set-up: `dragons next <days>` (the wait begun anew, as the scripts do), `dragons hold <form id>` (a ghost
	// and restrained, as a mound's script holds one), `dragons fly <form id> 0|1` (whether it may fly) and `dragons pretend <quest id> <form id>` (that dragon as one
	// a quest of our game's Story Manager just sent).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
