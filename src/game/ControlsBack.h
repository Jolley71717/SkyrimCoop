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
	// For the developer channel.
	std::string Describe();
}
