#pragma once

#include <cstdint>

// Whether a quest runs, in one place. Never CommonLib's TESQuest::IsRunning(): it says "not stopping and nothing being
// promoted", so it is true of every quest that never started and of every one that was stopped (tools/lint-engine-direct.sh
// refuses it, rule quest-running). The engine's own answer, behind the console's GetQuestRunning (+3321D0), begins with the
// quest's enabled flag, which its start sets (+3D34A0) and its stop clears. One still starting has it already and counts here.
namespace QuestFlags
{
	inline constexpr std::uint16_t ENABLED = 1 << 0;  // RE::QuestFlag::kEnabled

	[[nodiscard]] constexpr bool ByFlags(std::uint16_t a_flags) { return (a_flags & ENABLED) != 0; }

	// a_quest: a RE::TESQuest (a template so that the tests, which have no game, can ask it too)
	template <class Quest>
	[[nodiscard]] bool Runs(const Quest& a_quest)
	{
		return ByFlags(static_cast<std::uint16_t>(a_quest.data.flags.underlying()));
	}
}
