#pragma once

#include <SKSE/SKSE.h>

#include <cstdint>
#include <string>

// What our player put by in a holder that a quest had emptied already, moved on to where they can get at it (docs/DESIGN.md,
// "What was put by for the embassy"; the rules are src/game/PutByRules.h). In a session or not: a save keeps it there.
//
// Main thread.
namespace PutBy
{
	// Each tick.
	void Frame();
	// A load, a new game.
	void ForgetWorld();
	// The co-save: that the chest at Delphine's is our player's own again (PutByRules::Owed), one byte. A revert (a new game, a save
	// without it) forgets it; a load that failed does not.
	inline constexpr std::uint32_t COSAVE_PUT_BY = 0x42504B53;  // "SKPB"
	inline constexpr std::uint32_t COSAVE_PUT_BY_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();
	// For the developer channel.
	std::string Describe();
}
