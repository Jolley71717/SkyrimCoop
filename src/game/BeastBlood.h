#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// The Companions' beast blood, the game side (the rules, free of the game, are src/game/BeastBloodRules.h). A friend who drinks at
// the font turns in their own game alone: here the quest of that night is left out (Keeps), and what the story then says of our
// player and leaves undone about Aela is put right.
namespace BeastBlood
{
	// Once a tick, in a session: the main thread.
	void Tick();
	// A quest was not begun here, for it is its own player's (Keeps; any thread, under its lock).
	void Left(std::string_view a_quest);
	// DLC1VampireLordDisallow in this game's load order; 0 without Dawnguard, or before the first tick. Any thread.
	[[nodiscard]] std::uint32_t LordBarred();
	// Another world: a load, a new game.
	void Clear();
	// For `keeps`.
	[[nodiscard]] std::string Describe();
}
