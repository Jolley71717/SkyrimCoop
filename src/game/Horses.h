#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Our player's own horses in the session (docs/DESIGN.md, "Your own horse"; rules in src/game/HorseRules.h, the server's book in
// common/HorseBook.h): which are ours is read from the game's data and said to the server, which says whose each is. Nothing
// is done with it in the world yet.
//
// Main thread only.
namespace Horses
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::HorseOwners& a_msg);
	void Clear();
	// A load or a new game takes the world.
	void ForgetWorld();

	// Developer channel `horses`: ours and by which mark, the last ridden one (inuse: when it is the world's), and whose each is in the session.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
