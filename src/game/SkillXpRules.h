#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// The parts of SkillXp that need no game (tests/CatchUpXpTests.cpp): the game's code as it is to be before its use of a
// skill is hooked, and what a skill gained between two readings (the developer channel's `xp gained`).
namespace SkillXpRules
{
	// PlayerCharacter::UseSkill (+7499E0, AE ID 40488; SE +6A2540, ID 39413) up to its call of the function that adds the XP:
	// points above 0 (0F 2F D0, 76) go on with the player's skills (at a_skills in the player: +9C0 on
	// 1.7.104, +9B8 from 1.6.629 on, +9B0 before and on SE) and the word that it is a use (1 at
	// [rsp+28]). Another function in its place (a new game version, an address table gone wrong) is not hooked.
	inline constexpr std::size_t CODE_SIZE = 38;
	[[nodiscard]] constexpr std::array<std::uint8_t, CODE_SIZE> UseSkillCode(std::size_t a_skills)
	{
		return { 0x48, 0x83, 0xEC, 0x48, 0x0F, 0x57, 0xC0, 0x0F, 0x2F, 0xD0, 0x76, 0x1E, 0x8B, 0x44, 0x24, 0x70, 0x48, 0x8B, 0x89,
			static_cast<std::uint8_t>(a_skills), static_cast<std::uint8_t>(a_skills >> 8), 0x00, 0x00, 0xC6, 0x44, 0x24, 0x30, 0x00, 0xC6, 0x44, 0x24, 0x28, 0x01, 0x89, 0x44, 0x24, 0x20, 0xE8 };
	}

	// The first byte of a_code that is not UseSkillCode's, or none when all are as they should be.
	[[nodiscard]] constexpr std::optional<std::size_t> Differs(std::span<const std::uint8_t> a_code, std::size_t a_skills)
	{
		const auto expected = UseSkillCode(a_skills);
		for (std::size_t i = 0; i < expected.size(); ++i) {
			if (i >= a_code.size() || a_code[i] != expected[i]) {
				return i;
			}
		}
		return std::nullopt;
	}

	// A skill as the game keeps it: its level, the XP towards the next one and what that takes.
	struct Reading
	{
		float level = 0;
		float xp = 0;
		float threshold = 0;
	};

	struct Gain
	{
		int   levels = 0;
		float xp = 0;
	};

	// What came between two readings; none when the skill went down (made legendary, a load) or up by more than a level, whose
	// own thresholds neither reading knows.
	[[nodiscard]] constexpr std::optional<Gain> Gained(const Reading& a_from, const Reading& a_to)
	{
		if (a_to.level == a_from.level) {
			return a_to.xp >= a_from.xp ? std::optional{ Gain{ 0, a_to.xp - a_from.xp } } : std::nullopt;
		}
		if (a_to.level == a_from.level + 1.0f) {
			return Gain{ 1, a_from.threshold - a_from.xp + a_to.xp };
		}
		return std::nullopt;
	}
}
