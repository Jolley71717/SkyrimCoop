#pragma once

#include <array>
#include <cstdint>

// Written by tools/questscan.ps1 -Write from the game's own files; do not edit by hand, run it again. The containers
// that keep a player's own things for a while: every one a script moves all the player carries into, or what they put by
// in a holder it opened for them (tools/questscan.cs, Stashes). Of Skyrim.esm, whose IDs are the same in every game. What
// the engine takes to a jail is read from the factions' crime data instead (LootSync).
namespace LootRules
{
	inline constexpr std::array<std::uint32_t, 4> STASHES{ {
		0x0002AC73,  // QF_DA15_0002AC68.Fragment_31: all the player carries
		0x00039CF1,  // QF_MQ201_00035D5F.Fragment_10: what they put by in 00039F1E
		0x000539EF,  // QF_MQ201_00035D5F.Fragment_106: all the player carries
		0x000D0754,  // QF_MGRitual04_000CD987.Fragment_8: all the player carries
	} };

	// A holder a stage opens for the player to put things by in, the stage that moves them on into a chest they come to, and, for
	// what is put in after that: the container the same quest puts all the player carries into, and the stage that sends them there
	// (src/game/PutByRules.h).
	struct Lent
	{
		const char*   quest;
		std::uint16_t opens, emptied, done;
		std::uint32_t holder, chest, home;
	};
	inline constexpr std::array<Lent, 1> LENT{ {
		{ "MQ201", 70, 90, 230, 0x00039F1E, 0x00039CF1, 0x000539EF },
	} };
}
