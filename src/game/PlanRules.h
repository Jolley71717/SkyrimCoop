#pragma once

#include "Protocol.h"

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Whether a quest a mod adds is the same in this game as in the session (docs/DESIGN.md, "Quests", "The same quest in
// every game"), free of the game: tests/QuestPlanTests.cpp. Another version of a mod may give a stage's number to another
// step, so a game whose quest is another keeps it to itself. The base game's quests are not compared: their stages are the
// same in every version, and a patch one player uses is no reason to part them.
namespace PlanRules
{
	// A quest as its record has it: what a stage's number means hangs on these. Its scripts and texts are not in it, so a
	// translation of a mod is the same mod.
	struct Shape
	{
		struct Stage
		{
			std::uint16_t index = 0;
			bool          startUp = false;
			bool          shutDown = false;
		};
		struct Alias
		{
			std::uint32_t id = 0;
			bool          place = false;  // a location's
		};
		std::string_view           editorId;
		std::uint8_t               type = 0;
		std::uint16_t              flags = 0;   // as the record's (QuestRules::RecordFlags): starts with the game, repeats stages, runs once
		std::vector<Stage>         stages;      // ascending
		std::vector<std::uint16_t> objectives;  // ascending
		std::vector<Alias>         aliases;     // ascending by id
	};

	inline constexpr std::uint16_t FLAGS_COUNTED = 0x0109;  // starts with the game, repeats its stages, runs once

	// FNV-1a over the shape, each list with its length: never 0.
	[[nodiscard]] constexpr std::uint64_t PrintOf(const Shape& a_shape)
	{
		std::uint64_t h = 14695981039346656037ull;
		const auto    byte = [&](std::uint8_t a_v) { h = (h ^ a_v) * 1099511628211ull; };
		const auto    word = [&](std::uint64_t a_v, int a_bytes) {
            for (int k = 0; k < a_bytes; ++k) {
                byte(static_cast<std::uint8_t>(a_v >> (8 * k)));
            }
		};
		for (const char c : a_shape.editorId) {
			byte(static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c));
		}
		byte(0);
		byte(a_shape.type);
		word(a_shape.flags & FLAGS_COUNTED, 2);
		word(a_shape.stages.size(), 4);
		for (const auto& s : a_shape.stages) {
			word(s.index, 2);
			byte(static_cast<std::uint8_t>((s.startUp ? 1 : 0) | (s.shutDown ? 2 : 0)));
		}
		word(a_shape.objectives.size(), 4);
		for (const auto o : a_shape.objectives) {
			word(o, 2);
		}
		word(a_shape.aliases.size(), 4);
		for (const auto& a : a_shape.aliases) {
			word(a.id, 4);
			byte(a.place ? 1 : 0);
		}
		return h != 0 ? h : 1;
	}

	// This game's quests against the session's.
	class Plan
	{
	public:
		void SetOurs(std::uint32_t a_quest, std::uint64_t a_print) { ours[a_quest] = a_print; }

		[[nodiscard]] std::vector<Protocol::QuestPrint> Ours() const
		{
			std::vector<Protocol::QuestPrint> out;
			out.reserve(ours.size());
			for (const auto& [quest, print] : ours) {
				out.push_back({ quest, print });
			}
			return out;
		}

		// The session's: the quests that are another here, each said once.
		[[nodiscard]] std::vector<std::uint32_t> Heard(const std::vector<Protocol::QuestPrint>& a_prints)
		{
			std::vector<std::uint32_t> out;
			for (const auto& one : a_prints) {
				const auto it = ours.find(one.questId);
				if (it != ours.end() && it->second != one.print && apart.insert(one.questId).second) {
					out.push_back(one.questId);
					if (one.print == Protocol::NO_PRINT) {
						noRoom.insert(one.questId);
					}
				}
			}
			return out;
		}

		[[nodiscard]] bool        Knows(std::uint32_t a_quest) const { return ours.contains(a_quest); }
		[[nodiscard]] bool        Apart(std::uint32_t a_quest) const { return apart.contains(a_quest); }
		[[nodiscard]] bool        NoRoom(std::uint32_t a_quest) const { return noRoom.contains(a_quest); }  // apart as the server could not compare it
		[[nodiscard]] std::size_t ApartCount() const { return apart.size(); }
		[[nodiscard]] std::size_t Size() const { return ours.size(); }
		void                      EndSession()
		{
			apart.clear();
			noRoom.clear();
		}

	private:
		std::unordered_map<std::uint32_t, std::uint64_t> ours;
		std::unordered_set<std::uint32_t>                apart;
		std::unordered_set<std::uint32_t>                noRoom;
	};
}
