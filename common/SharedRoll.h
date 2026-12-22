#pragma once

#include "FormIds.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

// One roll per levelled NPC for the whole session, the same in every game, made before any game builds the NPC
// (docs/DESIGN.md, "Shared enemy rolls"). The game's own list code does the picking, in every game, over that game's own
// lists (so a list a mod adds or changes works as it does alone); what is made the same is what it is fed: the dice, and
// the level the lists are read at. The dice are seeded with the session, the reference (its plugin's name and its id
// there: the same in every game, whatever the load order) and which of its lives this is, so no game waits for another.
//
// The seeds, the dice and the level are the sister project's (F4Multiplayer's SharedRoll.h, the same maintainer and
// license). Its own reading of the lists (Pick) is not used here: Skyrim's list code is run instead.
//
// Pure, so it can be tested without the game: tests/SharedRollTests.cpp.
namespace SharedRoll
{
	// ---- Seeds ---------------------------------------------------------------------------------------------------

	[[nodiscard]] constexpr std::uint64_t Mix(std::uint64_t a_x)
	{
		a_x += 0x9E3779B97F4A7C15ull;
		a_x = (a_x ^ (a_x >> 30)) * 0xBF58476D1CE4E5B9ull;
		a_x = (a_x ^ (a_x >> 27)) * 0x94D049BB133111EBull;
		return a_x ^ (a_x >> 31);
	}

	[[nodiscard]] constexpr std::uint64_t Combine(std::uint64_t a_seed, std::uint64_t a_value)
	{
		return Mix(a_seed ^ Mix(a_value));
	}

	// A plugin's file name, any case, as a number.
	[[nodiscard]] constexpr std::uint64_t PluginHash(std::string_view a_plugin)
	{
		std::uint64_t hash = 0xCBF29CE484222325ull;
		for (const char c : a_plugin) {
			const auto lower = static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
			hash = (hash ^ lower) * 0x100000001B3ull;
		}
		return hash;
	}

	// A form's name in every game: its plugin (PluginHash) and its id within it (FormIds::LocalPart).
	[[nodiscard]] constexpr std::uint64_t StableKey(std::uint64_t a_pluginHash, std::uint32_t a_localId)
	{
		return Combine(a_pluginHash, a_localId);
	}

	// The seed of one roll. a_life: which of its lives in the session this is, so one a cell's reset brings back after
	// its death is another roll.
	[[nodiscard]] constexpr std::uint64_t SeedOf(std::uint64_t a_session, std::uint64_t a_key, std::uint32_t a_life)
	{
		return Combine(Combine(a_session, a_key), a_life);
	}

	// Our dice: the same seed rolls the same in every game and every build (no std:: distribution, whose results the
	// standard leaves to the library).
	class Rng
	{
	public:
		explicit constexpr Rng(std::uint64_t a_seed) :
			state(a_seed)
		{}

		constexpr std::uint64_t Next()
		{
			state += 0x9E3779B97F4A7C15ull;
			auto z = state;
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
			return z ^ (z >> 31);
		}

		// In [0, a_n); 0 for none.
		constexpr std::uint32_t Below(std::uint32_t a_n)
		{
			return a_n == 0 ? 0 : static_cast<std::uint32_t>(((Next() >> 32) * a_n) >> 32);
		}

		// What the engine's own dice give for a_n (1.7.104 +CE44E0): 0 for 0, any 32 bits for all ones (its callers take
		// a remainder of it), else one in [0, a_n).
		constexpr std::uint32_t AsEngine(std::uint32_t a_n)
		{
			return a_n == 0xFFFFFFFFu ? static_cast<std::uint32_t>(Next() >> 32) : Below(a_n);
		}

	private:
		std::uint64_t state;
	};

	// ---- Levels --------------------------------------------------------------------------------------------------

	inline constexpr std::uint16_t MIN_LEVEL = 1;
	inline constexpr std::uint16_t MAX_LEVEL = Protocol::MAX_ROLL_LEVEL;

	// An encounter zone's bounds, from its record.
	struct Zone
	{
		std::uint8_t min = 0;
		std::uint8_t max = 0;                // 0: none
		bool         matchBelowMin = false;  // a player below the minimum is matched

		bool operator==(const Zone&) const = default;
	};

	// A zone's level for a session's level, as the engine takes its player's (+28F9E0, and +28FA70 as it locks one): below
	// the minimum, the minimum unless the zone matches the player; from it on, the minimum plus the rest times the game's
	// fLevelScalingMult; at most the maximum. No zone: the session's level.
	[[nodiscard]] inline std::uint16_t ZoneLevel(std::uint16_t a_session, const std::optional<Zone>& a_zone, float a_scale)
	{
		int level = a_session;
		if (a_zone) {
			const int min = a_zone->min;
			if (level < min) {
				level = a_zone->matchBelowMin ? level : min;
			} else if (std::isfinite(a_scale) && a_scale >= 0.0f && a_scale <= 100.0f) {
				level = static_cast<int>(static_cast<float>(level - min) * a_scale + static_cast<float>(min));
			}
			if (a_zone->max > 0) {
				level = (std::min)(level, static_cast<int>(a_zone->max));
			}
		}
		return static_cast<std::uint16_t>(std::clamp(level, static_cast<int>(MIN_LEVEL), static_cast<int>(MAX_LEVEL)));
	}

	inline constexpr std::uint64_t LEVEL_STREAM = 0x4C4556454C000000ull;  // "LEVEL": the small variance's own dice

	// The level one reference's list is read at, from its zone's: the engine moves it by a count that goes round from
	// iCalcLevelAdjustDown below to iCalcLevelAdjustUp above (+300B90; each game's own count, so no two games agree);
	// here the seed says which step.
	[[nodiscard]] constexpr std::uint16_t ListLevel(std::uint16_t a_zoneLevel, std::int32_t a_down, std::int32_t a_up, std::uint64_t a_seed)
	{
		const auto down = std::clamp(a_down, 0, 100);
		const auto up = std::clamp(a_up, 0, 100);
		Rng        rng{ Combine(a_seed, LEVEL_STREAM) };
		const auto step = static_cast<std::int32_t>(rng.Below(static_cast<std::uint32_t>(down + up + 1))) - down;
		return static_cast<std::uint16_t>(std::clamp(static_cast<std::int32_t>(a_zoneLevel) + step, static_cast<std::int32_t>(MIN_LEVEL), static_cast<std::int32_t>(MAX_LEVEL)));
	}

	// The level of an NPC whose record says "the player's level times this" (PC Level Mult), at the session's: as the
	// engine's own (+1DD3B0): cut to a whole number, held within the record's calculated bounds (0: none).
	[[nodiscard]] inline std::uint16_t NpcLevel(std::uint16_t a_session, std::uint16_t a_mult1000, std::uint16_t a_min, std::uint16_t a_max)
	{
		auto level = static_cast<std::uint32_t>(static_cast<float>(a_session) * static_cast<float>(a_mult1000) * 0.001f);
		level = (std::min)(level, 0xFFFFu);
		if (a_min != 0 && level < a_min) {
			return a_min;
		}
		if (a_max != 0 && a_max < level) {
			level = a_max;
		}
		return static_cast<std::uint16_t>(level);
	}
}
