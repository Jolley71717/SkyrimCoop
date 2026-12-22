#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

// The session's enemy level (protocol 49; docs/DESIGN.md, "Shared enemy rolls"): the one level every game rolls levelled
// NPCs at, so a level 8 and a level 40 player who walk into a cave meet the same enemies. The host's sNpcLevel says whose
// it is: the mean of the players here now (the default), the highest anyone here has had, the host's, or none (each
// game its own player's, as before protocol 49).
//
// It counts only for rolls made after it changes: an NPC rolled already keeps its roll (RollBook.h), whoever joins, leaves
// or levels up after, and so does the level of a zone first met. The rules are the sister project's (its SessionLevel.h).
// Pure: tests/SharedRollTests.cpp.
namespace SessionLevel
{
	struct Player
	{
		std::uint16_t level = 0;  // 0: not heard yet
		bool          host = false;
	};

	[[nodiscard]] constexpr bool Same(std::string_view a_text, std::string_view a_lower)
	{
		return std::ranges::equal(a_text, a_lower, [](char a, char b) { return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b; });
	}

	// sNpcLevel / --npc-level: "average", "highest", "host" or "own", any case.
	[[nodiscard]] constexpr std::optional<Protocol::NpcLevelRule> Parse(std::string_view a_text)
	{
		if (Same(a_text, "average")) {
			return Protocol::NpcLevelRule::kAverage;
		}
		if (Same(a_text, "highest")) {
			return Protocol::NpcLevelRule::kHighest;
		}
		if (Same(a_text, "host")) {
			return Protocol::NpcLevelRule::kHost;
		}
		if (Same(a_text, "own")) {
			return Protocol::NpcLevelRule::kOwn;
		}
		return std::nullopt;
	}

	[[nodiscard]] constexpr std::string_view Name(Protocol::NpcLevelRule a_rule)
	{
		switch (a_rule) {
		case Protocol::NpcLevelRule::kAverage:
			return "average";
		case Protocol::NpcLevelRule::kHighest:
			return "highest";
		case Protocol::NpcLevelRule::kHost:
			return "host";
		case Protocol::NpcLevelRule::kOwn:
			return "own";
		}
		return "?";
	}

	// The level after a_players' words (the players here now), from a_current (0: none yet).
	// - Average: the mean of theirs, to the nearest (10 and 11 make 11); it follows them as they come, go and level up.
	//   With nobody heard from, it stays.
	// - Highest: the highest anyone has had in the session; it never goes down.
	// - Host: the host's; kept while they are away. A session with no host (a dedicated server's) has nobody's to take:
	//   the average then, so its games are not left to roll each their own.
	// - Own: 0, nobody's.
	[[nodiscard]] inline std::uint16_t Next(Protocol::NpcLevelRule a_rule, std::uint16_t a_current, std::span<const Player> a_players, bool a_anyHost = true)
	{
		if (a_rule == Protocol::NpcLevelRule::kHost && !a_anyHost) {
			a_rule = Protocol::NpcLevelRule::kAverage;
		}
		switch (a_rule) {
		case Protocol::NpcLevelRule::kOwn:
			return 0;
		case Protocol::NpcLevelRule::kAverage:
			{
				std::uint32_t sum = 0;
				std::uint32_t count = 0;
				for (const auto& player : a_players) {
					if (player.level != 0) {
						sum += (std::min)(player.level, Protocol::MAX_ROLL_LEVEL);
						++count;
					}
				}
				return count == 0 ? a_current : static_cast<std::uint16_t>((sum * 2 + count) / (count * 2));
			}
		case Protocol::NpcLevelRule::kHighest:
			for (const auto& player : a_players) {
				a_current = (std::max)(a_current, (std::min)(player.level, Protocol::MAX_ROLL_LEVEL));
			}
			return a_current;
		case Protocol::NpcLevelRule::kHost:
			for (const auto& player : a_players) {
				if (player.host && player.level != 0) {
					return (std::min)(player.level, Protocol::MAX_ROLL_LEVEL);
				}
			}
			return a_current;
		}
		return a_current;
	}
}
