#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <vector>

// The co-op rules files of the plugins this game has (docs/COOP-RULES.md), read from Data/CoopRules and from this mod's
// own folder, their quests found (ModRules::Resolve). For the host's game: its set is the session's.
namespace ModRulesFiles
{
	// Main thread, after the game's data is loaded. a_stages: a quest's stages, ascending.
	[[nodiscard]] std::vector<Protocol::QuestRule> Read(const std::function<std::vector<std::uint16_t>(RE::TESQuest*)>& a_stages);
}
