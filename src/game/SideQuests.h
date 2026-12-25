#pragma once

#include <cstdint>
#include <utility>
#include <vector>

// What a stage of a quest does to other quests, by its own script: read, never run (docs/DESIGN.md, "One side for the group").
// The rules of it are in SideScripts.h.
namespace SideQuests
{
	// The stages the stage's script sets in other quests: each quest's form id and the stage. a_items: how many log entries the
	// stage has, each of which can have a script. From the tick only: a script not read before is read from its file.
	[[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint16_t>> SetsOf(const RE::TESQuest& a_quest, std::uint16_t a_stage, std::uint8_t a_items);
}
