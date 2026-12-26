#pragma once

#include "PexRead.h"
#include "SideBook.h"
#include "game/QuestRules.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Two quests of a mod that shut each other (docs/DESIGN.md, "One side for the group"): a stage of the one, by its own script,
// sets the other to a stage that ends it, and a stage of the other does the same to the one. That is how the game itself makes
// two sides (the oaths of the civil war, the two quests of Thirsk), so it is read of any mod's quests with no list of names.
// The scripts are read, never run. No game here: tests/SideTests.cpp.
namespace SideScripts
{
	// A stage a function sets in the quest one of its script's properties holds.
	struct Sets
	{
		std::string  property;
		std::uint16_t stage = 0;
		bool operator==(const Sets&) const = default;
	};

	// The stages a_function sets in other quests, whatever it asks before: a lock behind a condition is one all the same. A
	// function it calls is not followed.
	[[nodiscard]] inline std::vector<Sets> SetsOf(const PexRead::Script& a_script, std::string_view a_function)
	{
		using namespace PexRead;
		std::vector<Sets> out;
		const auto        function = std::ranges::find_if(a_script.functions, [&](const Function& a_f) { return Same(a_f.name, a_function); });
		if (function == a_script.functions.end()) {
			return out;
		}
		// what each of the function's own variables holds: the property it was read from
		std::map<std::string, std::string> from;
		// "::Name_var" is where an automatic property keeps its value, and how its own script reads it
		const auto property = [&](const std::string& a_name) -> std::string {
			const auto name = Lowered(a_name);
			if (name.starts_with("::") && name.ends_with("_var") && name.size() > 6) {
				return name.substr(2, name.size() - 6);
			}
			const auto it = from.find(name);
			return it == from.end() ? std::string{} : it->second;
		};
		for (const auto& i : function->code) {
			if ((i.op == kAssign || i.op == kCast) && i.args.size() >= 2) {
				from[Lowered(i.args[0])] = property(i.args[1]);
			} else if (i.op == kPropGet && i.args.size() >= 3) {
				from[Lowered(i.args[2])] = Same(i.args[1], "self") ? Lowered(i.args[0]) : std::string{};
			} else if (i.op == kCallMethod && i.args.size() >= 3) {
				if (const auto on = property(i.args[1]); !on.empty() && i.numbers.size() >= 4 && (Same(i.args[0], "SetStage") || Same(i.args[0], "SetCurrentStageID"))) {
					if (const auto stage = i.numbers[3]; stage >= 0 && stage <= 0xFFFF) {
						Sets one{ on, static_cast<std::uint16_t>(stage) };
						if (std::ranges::find(out, one) == out.end()) {
							out.push_back(std::move(one));
						}
					}
				}
				from.erase(Lowered(i.args[2]));  // its result
			}
		}
		return out;
	}

	// A stage of a quest that sets another quest to a stage that ends it.
	struct Shuts
	{
		std::uint32_t quest = 0;
		std::uint16_t stage = 0;
		std::uint32_t other = 0;
	};

	// Whether a quest with these flags of its record can stand for a side: one the game runs once, or that starts with the game. One
	// it may start again (neither) chooses nothing for good.
	[[nodiscard]] constexpr bool ForGood(std::uint16_t a_flags) { return !QuestRules::RunsAgain(a_flags); }

	// The stories in them: each two quests that shut each other, numbered from a_first on, as marks. The one with the lower id
	// is side A.
	[[nodiscard]] inline std::vector<Protocol::SideMark> Stories(std::span<const Shuts> a_shuts, std::uint8_t a_first)
	{
		using Protocol::SideMark;
		std::vector<SideMark>                             out;
		std::vector<std::pair<std::uint32_t, std::uint32_t>> done;
		std::size_t                                       story = a_first;
		for (const auto& one : a_shuts) {
			const auto pair = std::minmax(one.quest, one.other);
			if (one.quest == one.other || std::ranges::find(done, std::pair<std::uint32_t, std::uint32_t>{ pair }) != done.end() ||
				std::ranges::none_of(a_shuts, [&](const Shuts& a_s) { return a_s.quest == one.other && a_s.other == one.quest; })) {
				continue;
			}
			if (story >= Protocol::MAX_SIDE_STORIES) {
				break;
			}
			done.emplace_back(pair.first, pair.second);
			const auto number = static_cast<std::uint8_t>(story++);
			out.push_back({ number, SideMark::kPart, 0, pair.first });
			out.push_back({ number, SideMark::kPart, 0, pair.second });
			for (const auto& s : a_shuts) {
				if (s.quest == pair.first && s.other == pair.second) {
					out.push_back({ number, SideMark::kCommitA, s.stage, s.quest });
				} else if (s.quest == pair.second && s.other == pair.first) {
					out.push_back({ number, SideMark::kCommitB, s.stage, s.quest });
				}
			}
		}
		return out;
	}
}
