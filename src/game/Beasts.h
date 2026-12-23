#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Beast forms (docs/DESIGN.md, "Beast forms"; rules: src/game/BeastRules.h). A friend's own body is their stand-in's
// (RemotePlayers, by their looks). Here:
// - whether a player, or an NPC, hovers as a vampire lord does (kHover): said by its game, and set right on its stand-in or copy;
// - an NPC whose race a script changed (kNpcRace: Aela, Harkon), said by the game that runs it: the others change theirs by
//   the engine's own switch, the one the script's SetRace makes, unless a script of their own may change it. That switch writes the NPC's record, which a save keeps, so one made on a friend's word is
//   taken back for every save, at a load, and as the session ends: a player's own NPC never stays a beast for a friend's.
// Our player is only read: nothing here touches their race, gear or spells.
//
// Main thread.
namespace Beasts
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, after NpcSync's and RemotePlayers'.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::Hover& a_msg);
	void Heard(const Protocol::NpcRace& a_msg);
	void Left(std::uint32_t a_player);
	void Clear();
	// SKSE's kSaveGame: the records we changed are their own for the save; the next frame changes them again.
	void BeforeSave();
	// A load or a new game, before it.
	void ForgetWorld();

	// Developer channel `beasts`: whether we hover, each friend's word and stand-in, each NPC whose form was changed.
	[[nodiscard]] std::string Describe();
}
