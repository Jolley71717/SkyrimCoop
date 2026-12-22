#pragma once

#include "StageRule.h"

#include <array>

// Written by tools/questscan.ps1 -Write from the game's own files; do not edit by hand, run it again (-Handed lists every
// candidate). Each row is a thing an object's own script gives the player who uses it, out of an alias of its quest, and
// that a later quest cannot go on without: using the thing sets that quest's stage (StageRule.h, HandedThing).
namespace QuestRules
{
	inline constexpr std::array<HandedThing, 2> HANDED_THINGS{ {
		{ "DA04", 100, 1, "MQ206", 20 },  // DA04ElderScroll: DA04ElderScrollActivatorScript (ElderScroll)
		{ "DLC1VQ05", 200, 11, "DLC1VQ06", 70 },  // DLC1ElderScrollBlood: DLC1VQ05ESBloodActivatorScript (DLC1VQ05ElderScrollThreeAlias)
	} };
}
