#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

// What each quest a mod adds looks like in this session (docs/DESIGN.md, "Quests", "The same quest in every game"): a
// number over its stages, objectives and aliases, first said by the first game that has it. A later game whose own is
// another has another version of the mod, and does not share the quest. Free of the game and of the transports:
// tests/QuestPlanTests.cpp.
class PrintBook
{
public:
	explicit PrintBook(std::size_t a_max = Protocol::MAX_QUEST_PRINTS) :
		max(a_max)
	{}

	struct Took
	{
		std::vector<Protocol::QuestPrint> news;   // first said now: for the others
		std::vector<Protocol::QuestPrint> apart;  // the session has another, its number, or had no room for it (NO_PRINT): for the one who said it
		std::size_t                       over = 0;  // quests there was no room for
	};

	Took Report(const std::vector<Protocol::QuestPrint>& a_prints)
	{
		Took out;
		for (const auto& one : a_prints) {
			if (one.questId == 0 || FormIds::IsRuntime(one.questId)) {
				continue;
			}
			const auto it = known.find(one.questId);
			if (it != known.end()) {
				if (it->second != one.print) {
					out.apart.push_back({ one.questId, it->second });
				}
			} else if (known.size() >= max) {
				++out.over;
				out.apart.push_back({ one.questId, Protocol::NO_PRINT });  // nobody can say whether theirs is the same
			} else {
				known.emplace(one.questId, one.print);
				out.news.push_back(one);
			}
		}
		return out;
	}

	[[nodiscard]] std::vector<Protocol::QuestPrint> All() const
	{
		std::vector<Protocol::QuestPrint> out;
		out.reserve(known.size());
		for (const auto& [quest, print] : known) {
			out.push_back({ quest, print });
		}
		return out;
	}

	[[nodiscard]] std::size_t Size() const { return known.size(); }
	void                      Clear() { known.clear(); }

private:
	std::size_t                            max;
	std::map<std::uint32_t, std::uint64_t> known;
};
