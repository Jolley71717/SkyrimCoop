#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace RE
{
	class Actor;
}

// NPCs unseen by a value a script sets, the game's side (docs/DESIGN.md; the rules are MarkRules.h). Main thread.
namespace Marks
{
	// Of an NPC this game runs: the value an ability of theirs hides them by, to be said with their state; none for nearly everyone.
	[[nodiscard]] std::optional<std::uint8_t> Of(RE::Actor* a_actor);
	// A copy is given its runner's; if its runner says none (any longer) it is let go of.
	void Follow(RE::Actor* a_actor, std::optional<std::uint8_t> a_runners);
	// Whether a copy has its runner's.
	[[nodiscard]] bool Follows(std::uint32_t a_id);
	// No copy any longer: the script here finds what it set itself.
	void LetGo(RE::Actor* a_actor);
	void LetAllGo();

	// Developer channel `marks <form id>`: mark= (which of the ten values hides them; none), value=, unseen= (by any magic, now), follows= (a copy, by
	// its runner's), puts= (how often a value was put on anyone).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
