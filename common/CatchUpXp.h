#pragma once

#include "Protocol.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

// Catch-up XP (docs/DESIGN.md, "Catch-up XP"; the host's iCatchUpXp and iShareCombatXp, Protocol::SessionRules): a player
// below the players' average level gets more from using their skills until the levels meet, and with the host's leave the
// group shares the XP its combat skills earn. F4Multiplayer's rule (its common/CatchUpXp.h) on Skyrim's way of levelling:
// - behind by g levels, what a use of a skill earns is g * percent more, at most doubled (MAX_BONUS_PERCENT). Use alone:
//   what a trainer, a book or a quest gives is a level of the skill, the same for everyone.
// - ahead by g levels, the player's own is as the game gives it (never less), and their share of the others' combat skill
//   XP is g * percent smaller, down to nothing.
// The average is the mean of the levels of the players in the session now, the player's own among them, those not heard
// from (0) left out, rounded to the nearest. Alone, or with nobody heard from, nothing changes. A skill made legendary
// starts again but takes no level from its player, so the rule does not see it.
//
// No game here: tests/CatchUpXpTests.cpp. src/game/SkillXp.cpp applies it.
namespace CatchUpXp
{
	// The most extra a use of a skill can earn: as much again as the game gives.
	inline constexpr std::uint32_t MAX_BONUS_PERCENT = 100;

	struct Factors
	{
		float         ownGain = 1.0f;  // what the player's own use of a skill earns is multiplied by (1 to 2)
		float         share = 1.0f;    // what they get of the others' combat skill XP is multiplied by (0 to 1)
		std::uint16_t average = 0;     // the players' average level (0: none)
		std::int32_t  behind = 0;      // levels behind the average (negative: ahead)

		bool operator==(const Factors&) const = default;
	};

	// The level a friend's status brings to the average: none (0) while they are still in the game's opening. They are level 1
	// there whoever they are, and would pull down the average of those who play.
	[[nodiscard]] constexpr std::uint16_t LevelOf(const Protocol::PlayerStatus& a_status)
	{
		return (a_status.flags & Protocol::kStatusOpening) != 0 ? std::uint16_t{ 0 } : a_status.level;
	}

	// The mean of the levels that are not 0, rounded to the nearest (a half up); nothing with none. A level past
	// Protocol::MAX_LEVEL counts as that.
	[[nodiscard]] inline std::optional<std::uint16_t> Average(std::span<const std::uint16_t> a_levels)
	{
		std::uint64_t sum = 0;
		std::uint64_t count = 0;
		for (const auto level : a_levels) {
			if (level != 0) {
				sum += (std::min)(level, Protocol::MAX_LEVEL);
				++count;
			}
		}
		if (count == 0) {
			return std::nullopt;
		}
		return static_cast<std::uint16_t>((sum * 2 + count) / (count * 2));
	}

	// The factors for a player at a_ownLevel among a_levels (every player's, their own too), with the host's percent for each
	// level. Off (0), alone, or with no other level heard: 1 and 1.
	[[nodiscard]] inline Factors Of(std::uint8_t a_percentPerLevel, std::uint16_t a_ownLevel, std::span<const std::uint16_t> a_levels)
	{
		Factors    out;
		const auto average = Average(a_levels);
		if (!average || a_percentPerLevel == 0 || a_ownLevel == 0) {
			return out;
		}
		out.average = *average;
		out.behind = static_cast<std::int32_t>(*average) - static_cast<std::int32_t>((std::min)(a_ownLevel, Protocol::MAX_LEVEL));
		const std::uint32_t gap = static_cast<std::uint32_t>(out.behind < 0 ? -out.behind : out.behind);
		const std::uint32_t percent = (std::min)(gap * a_percentPerLevel, MAX_BONUS_PERCENT);
		if (out.behind > 0) {
			out.ownGain = 1.0f + static_cast<float>(percent) / 100.0f;
		} else if (out.behind < 0) {
			out.share = 1.0f - static_cast<float>(percent) / 100.0f;
		}
		return out;
	}

	// The percent the factors amount to, for the log: +80 for a gain of 1.8, -50 for a share of 0.5, 0.
	[[nodiscard]] inline std::int32_t Percent(const Factors& a_factors)
	{
		if (a_factors.ownGain > 1.0f) {
			return static_cast<std::int32_t>((a_factors.ownGain - 1.0f) * 100.0f + 0.5f);
		}
		return -static_cast<std::int32_t>((1.0f - a_factors.share) * 100.0f + 0.5f);
	}

	// ---- a use of a skill ----------------------------------------------------------------------------------------------

	// How a skill turns the points of a use into XP: mult * points + offset (its actor value's skill data).
	struct Use
	{
		float mult = 1.0f;
		float offset = 0.0f;
	};

	// The XP the game counts for a_points of use, before the player's perks and standing stones.
	[[nodiscard]] inline float Xp(float a_points, Use a_use)
	{
		return a_use.mult * a_points + a_use.offset;
	}

	// The points to hand the game in place of a_points, so that it counts a_gain times the XP. Not simply a_gain times the
	// points: Lockpicking adds a fixed amount to each use (45 a point and 10), which is to grow as well. A gain of 1 or
	// less, points the game takes no notice of (0 or less) and a skill whose points earn nothing are left as they are.
	[[nodiscard]] inline float Points(float a_points, float a_gain, Use a_use)
	{
		if (!(a_gain > 1.0f) || !(a_points > 0.0f) || !(a_use.mult > 0.0f) || !std::isfinite(a_points) || !std::isfinite(a_use.mult) || !std::isfinite(a_use.offset)) {
			return a_points;
		}
		const float gain = (std::min)(a_gain, 1.0f + static_cast<float>(MAX_BONUS_PERCENT) / 100.0f);
		return (std::max)(a_points, gain * a_points + (gain - 1.0f) * a_use.offset / a_use.mult);
	}

	// ---- combat skill XP shared with the group ---------------------------------------------------------------------------

	// The skills' actor values, as the game numbers them (RE::ActorValue).
	inline constexpr std::uint32_t ONE_HANDED = 6;
	inline constexpr std::uint32_t TWO_HANDED = 7;
	inline constexpr std::uint32_t ARCHERY = 8;
	inline constexpr std::uint32_t BLOCK = 9;
	inline constexpr std::uint32_t HEAVY_ARMOR = 11;
	inline constexpr std::uint32_t LIGHT_ARMOR = 12;
	inline constexpr std::uint32_t ALTERATION = 18;
	inline constexpr std::uint32_t CONJURATION = 19;
	inline constexpr std::uint32_t DESTRUCTION = 20;
	inline constexpr std::uint32_t ILLUSION = 21;
	inline constexpr std::uint32_t RESTORATION = 22;
	inline constexpr std::uint32_t FIRST_SKILL = 6;
	inline constexpr std::size_t   SKILLS = 18;

	// Skills whose use is fighting whenever it earns anything (a weapon hits, a blow is blocked or taken).
	[[nodiscard]] constexpr bool AlwaysCombat(std::uint32_t a_skill)
	{
		switch (a_skill) {
		case ONE_HANDED:
		case TWO_HANDED:
		case ARCHERY:
		case BLOCK:
		case HEAVY_ARMOR:
		case LIGHT_ARMOR:
		case DESTRUCTION:
			return true;
		default:
			return false;
		}
	}

	// Combat skills: those, and the magic schools that help in a fight and out of one.
	[[nodiscard]] constexpr bool CombatSkill(std::uint32_t a_skill)
	{
		return AlwaysCombat(a_skill) || a_skill == ALTERATION || a_skill == CONJURATION || a_skill == ILLUSION || a_skill == RESTORATION;
	}

	// Whether a use of a_skill is shared: a combat skill's, the four schools' only while the player is in combat.
	[[nodiscard]] constexpr bool Shared(std::uint32_t a_skill, bool a_inCombat)
	{
		return AlwaysCombat(a_skill) || (a_inCombat && CombatSkill(a_skill));
	}

	// The skill a player's share goes to: the combat skill they used last this session (a_last; 0: none yet), else the
	// highest of their combat skills (the first of equals). a_levels: the 18 skills' levels from FIRST_SKILL on.
	[[nodiscard]] inline std::uint32_t SkillForShare(std::uint32_t a_last, std::span<const float, SKILLS> a_levels)
	{
		if (CombatSkill(a_last)) {
			return a_last;
		}
		std::uint32_t best = ONE_HANDED;
		for (std::uint32_t i = 0; i < SKILLS; ++i) {
			if (CombatSkill(FIRST_SKILL + i) && a_levels[i] > a_levels[best - FIRST_SKILL]) {
				best = FIRST_SKILL + i;
			}
		}
		return best;
	}

	// The points of use to give a player for a_xp another player earned: the host's a_sharePercent of it, their a_share
	// (Factors::share) of that, in the points of the skill it goes to. 0: nothing.
	[[nodiscard]] inline float SharedPoints(float a_xp, std::uint8_t a_sharePercent, float a_share, Use a_use)
	{
		if (!std::isfinite(a_xp) || !(a_xp > 0.0f) || !(a_share > 0.0f) || !(a_use.mult > 0.0f)) {
			return 0.0f;
		}
		const float percent = static_cast<float>((std::min)(a_sharePercent, Protocol::MAX_SHARE_COMBAT_XP)) / 100.0f;
		const float xp = (std::min)(a_xp, Protocol::MAX_SHARED_XP) * percent * (std::min)(a_share, 1.0f);
		return (std::max)(0.0f, xp - a_use.offset) / a_use.mult;
	}
}
