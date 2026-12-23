#pragma once

#include <chrono>
#include <cstdint>
#include <string_view>
#include <utility>

// Changed targets (docs/DESIGN.md, "Changed targets"): the rules, free of the game. The game's side is src/game/Changes.cpp;
// tests/ChangeTests.cpp.
namespace ChangeRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// How long after an effect took hold a disable of its target is that effect's script's doing (it runs a few frames later,
	// more when the script machine is busy).
	inline constexpr auto TOUCH_LASTS = 5s;
	// How long our player's effect waits for its target to be ours.
	inline constexpr auto TAKE_WAIT = 3s;

	// A script's property that names a creature: its effect makes its target into one. A race is no sign: many scripts have one
	// only to leave that race out.
	[[nodiscard]] constexpr bool NamesCreature(std::string_view a_type)
	{
		constexpr std::string_view NAMES[] = { "actorbase", "leveledactor" };
		const auto                 same = [](std::string_view a_one, std::string_view a_lower) {
			if (a_one.size() != a_lower.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a_one.size(); ++i) {
				const char c = a_one[i] >= 'A' && a_one[i] <= 'Z' ? static_cast<char>(a_one[i] + 32) : a_one[i];
				if (c != a_lower[i]) {
					return false;
				}
			}
			return true;
		};
		for (const auto name : NAMES) {
			if (same(a_type, name)) {
				return true;
			}
		}
		return false;
	}

	// Whether an NPC of ours that another game has changed is kept unseen here. It stays in our world all the while: never
	// disabled, so nothing of this is in a save, and a cell let go of takes no more with it than any other. a_disabled: our own
	// game has it out of the world. a_ridden: our player sits on it, and would sit on nothing.
	[[nodiscard]] constexpr bool Unseen(bool a_word, bool a_loaded, bool a_disabled, bool a_ridden)
	{
		return a_word && a_loaded && !a_disabled && !a_ridden;
	}

	// Whether an NPC of ours is one changed by a script here: an effect that makes its target into something was on it just now
	// (a_touched), it is out of the world and not dead, and a creature's script remembers it, to bring it back.
	[[nodiscard]] constexpr bool Changed(bool a_touched, bool a_disabled, bool a_dead, bool a_remembered)
	{
		return a_touched && a_disabled && !a_dead && a_remembered;
	}
}
