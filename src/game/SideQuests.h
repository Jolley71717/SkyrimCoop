#pragma once

#include "game/SideScripts.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// What a stage of a quest does to other quests, by its own script: read, never run (docs/DESIGN.md, "One side for the group").
// The rules of it are in SideScripts.h.
namespace SideQuests
{
	// A script the game runs for a log entry of a quest's stage.
	struct Fragment
	{
		std::uint32_t quest = 0;
		std::uint16_t stage = 0;
		std::string   script;
		std::string   function;
	};

	// The scripts of a stage: a_items, how many log entries it has. From the tick only.
	[[nodiscard]] std::vector<Fragment> FragmentsOf(std::uint32_t a_quest, std::uint16_t a_stage, std::uint8_t a_items);

	// What was read of them.
	struct Result
	{
		struct One
		{
			Fragment                       fragment;
			std::vector<SideScripts::Sets> sets;
		};
		std::vector<One> found;        // those that set a stage of another quest at all
		std::size_t      scripts = 0;  // how many files were read
		double           ms = 0;       // ... and how long that took the thread
	};

	// Reads the scripts of a_fragments on the thread that reads ahead; Take has the result once all are read. Once in a game.
	void                  Read(std::vector<Fragment> a_fragments);
	std::optional<Result> Take();

	// The quest an automatic property of a_quest's script holds: 0 when it is empty or is no quest. From the tick only.
	[[nodiscard]] std::uint32_t QuestIn(const RE::TESQuest& a_quest, const std::string& a_script, const std::string& a_property);
}
