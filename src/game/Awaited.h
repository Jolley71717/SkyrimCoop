#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// Someone a quest has waiting for our player, put there when a friend's game did what brings them (docs/DESIGN.md, "Who a quest
// has waiting"; the rules are src/game/AwaitedRule.h). In a session or not: a save made without them has them missing still.
//
// Main thread.
namespace Awaited
{
	// Each tick.
	void Frame();
	// A quest's stage new to the session, and who did it (0: the session's past): Harkon's blood taken (AwaitedRule::Bitten).
	void Heard(std::string_view a_quest, std::uint16_t a_stage, std::uint32_t a_playerId, bool a_ours);
	// The session ended.
	void Clear();
	// A load, a new game.
	void ForgetWorld();
	// For the developer channel.
	std::string Describe();
}
