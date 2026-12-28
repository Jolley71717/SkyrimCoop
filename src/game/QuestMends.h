#pragma once

#include "game/QuestMendRules.h"

#include <string>

// Faults of the game's own quests that stop a quest or a player, mended (docs/DESIGN.md, "The game's own quest faults"; the rules are
// src/game/QuestMendRules.h). Main thread. In a session or not: the game played alone has them too.
namespace QuestMends
{
	// At kDataLoaded: what is mended in the game's data, for this run of the game (no save holds any of it).
	void Install();
	// Each tick, in a session or not.
	void Frame();
	// A load, a new game.
	void ForgetWorld();
	// Whether the game's own files have the last word on all of a_own, and its scripts read as the mend was made for. A yes or a no is
	// kept; with one of its references not loaded it is neither, and asked again. What is not so is said once in the log.
	[[nodiscard]] QuestMendRules::Answer Stands(const QuestMendRules::Own& a_own);
	// For the developer channel.
	std::string Describe();
}
