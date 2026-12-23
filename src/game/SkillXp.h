#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Catch-up XP and shared combat skill XP in this game (common/CatchUpXp.h; docs/DESIGN.md, "Catch-up XP").
//
// The game sends every use of a skill, and nothing else, through one function of the player's (PlayerCharacter::UseSkill,
// the vtable's 0xF7): a blow, a block, a spell, a lock, a potion made, a price talked down, Papyrus' AdvanceSkill. What a
// trainer, a book or a quest gives goes another way (IncrementSkill). That slot is hooked, on any thread the game calls it
// from: the points of a use are raised by the host's catch-up factor, and those of a combat skill are noted. The next tick
// sends what was noted to the others when the host shares it; what the others earned is given to our player as use of the
// combat skill they used last, through the same function, so their own perks and stones count, and is never passed on again.
namespace SkillXp
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// At load. False (said in the log) when the game's code is not as it should be: skills are then the game's own.
	bool Install();

	// Welcomed into a session with the host's rules.
	void Started(std::uint32_t a_ourId, const Protocol::SessionRules& a_rules);
	// Once a tick in a session after the welcome, after Party's.
	void Frame(const SendFn& a_send);
	// What another player's combat skills earned.
	void Heard(const Protocol::SkillShare& a_msg);
	// A load or a new game: the skill used last and what waits to be given were another world's.
	void ForgetWorld();
	void Clear();

	// Developer channel `xp`: the host's rules, the levels, the factor, uses seen and shares sent and given; `xp mark <skill>`
	// (an actor value's number, 6 One-Handed to 23) and `xp gained [xp]`: what the game itself counts for that skill since,
	// and how many times xp that is.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
