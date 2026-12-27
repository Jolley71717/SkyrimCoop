#pragma once

#include <cstdint>
#include <string>

namespace SKSE
{
	class SerializationInterface;
}

// Our player's controls given back when the quest that took them never will (docs/DESIGN.md, "Quests", "Controls a quest never
// gives back"; the rules are src/game/ControlsRule.h). In a session or not: a save made without controls keeps them so.
//
// Main thread; a save and a load of the co-save come on whichever thread the game does them.
namespace ControlsBack
{
	// Each tick.
	void Frame();
	// All of them now, as a stage left out here would have.
	void GiveAll();
	// A load, a new game: what was seen is of the world before.
	void ForgetWorld();
	// Which quest took the controls that are off as the game is saved: after a load of that save the wait for it goes on.
	inline constexpr std::uint32_t COSAVE_CONTROLS = 0x42434B53;  // "SKCB"
	inline constexpr std::uint32_t COSAVE_CONTROLS_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// Whether this world is or was in a session, and whether the controls that are off are another mod's business (ControlsRule::Net).
	inline constexpr std::uint32_t COSAVE_SHARED = 0x544E4B53;  // "SKNT"
	inline constexpr std::uint32_t COSAVE_SHARED_VERSION = 1;
	// The save read now is of a world that was in a session, as another record of it says: a version before COSAVE_SHARED made it.
	void WasShared();
	void ReadShared(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// Game.DisablePlayerControls is called for movement or activating (Keeps). a_plugin: the one a script on the way to it stands on, when that is not the game's
	// own; empty: none is. The script engine's threads.
	void Taken(std::string a_plugin);
	// For the developer channel.
	std::string Describe();
}
