#pragma once

#include "Protocol.h"

#include <cmath>
#include <cstdint>
#include <optional>

// An NPC who is unseen by an ability of theirs that asks one of the values free for scripts (Variable01 to Variable10): Mercer Frey, as he
// draws back in his last fight (docs/DESIGN.md, "Unseen by a value a script sets"). Free of the game: src/game/Marks.cpp is its side,
// tests/MarkTests.cpp.
namespace MarkRules
{
	inline constexpr std::int32_t INVISIBILITY = 11;  // an effect's kind
	inline constexpr std::int32_t GET_ACTOR_VALUE = 14;  // a condition's function
	inline constexpr std::int32_t FIRST_VARIABLE = 68, LAST_VARIABLE = 77;

	// A condition of an effect of an ability's.
	struct Asked
	{
		std::int32_t effect = 0;    // the effect's kind
		std::int32_t function = 0;  // what the condition asks
		std::int32_t value = 0;     // ... of which value
		bool         ofItself = true;
	};
	[[nodiscard]] constexpr bool IsMark(const Asked& a_asked)
	{
		return a_asked.effect == INVISIBILITY && a_asked.function == GET_ACTOR_VALUE && a_asked.ofItself && a_asked.value >= FIRST_VARIABLE && a_asked.value <= LAST_VARIABLE;
	}

	// The value as it is said; none for one that can't be: it stays each game's own.
	[[nodiscard]] inline std::optional<std::uint8_t> Said(float a_value)
	{
		if (!std::isfinite(a_value) || a_value < 0.0f || a_value > static_cast<float>(Protocol::MOST_MARK) || a_value != std::floor(a_value)) {
			return std::nullopt;
		}
		return static_cast<std::uint8_t>(a_value);
	}

	// A copy's: its runner's value is put on it as often as a script here sets another, and that other is kept. The script goes by what it
	// set itself (Mercer's waits for his way back to be over before it sends him off again), so it finds its own again when the NPC is ours.
	class Kept
	{
	public:
		// The value the copy has now; what to put on it, or none.
		[[nodiscard]] std::optional<float> Follow(float a_now, std::uint8_t a_runners)
		{
			const auto theirs = static_cast<float>(a_runners);
			if (!put || a_now != *put) {
				own = a_now;
			}
			put = theirs;
			return a_now == theirs ? std::nullopt : std::optional{ theirs };
		}
		// Let go of: the script's own, or none.
		[[nodiscard]] std::optional<float> Back(float a_now) const
		{
			return !put || a_now != *put || own == a_now ? std::nullopt : std::optional{ own };
		}

	private:
		std::optional<float> put;
		float                own = 0.0f;
	};
}
