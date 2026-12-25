#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Our player's own horses in the session (docs/DESIGN.md, "Your own horse"; rules in src/game/HorseRules.h, the server's book in
// common/HorseBook.h): which are ours is read from the game's data and said to the server, which says whose each is.
// NpcSync names each of ours with our player as its owner, so the others show it by a copy whatever that reference is in their
// worlds; and our world's own of a friend's horse is out of sight while the copy of theirs is near.
//
// Main thread only.
namespace Horses
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::HorseOwners& a_msg);

	// Whether the session knows a_actor as our player's own (HorseRules::Named), read now; and whether it did as last read.
	[[nodiscard]] bool Name(RE::Actor* a_actor);
	[[nodiscard]] bool Named(std::uint32_t a_id);
	// From NpcSync, once a tick, outside its lock: the horses of the load order whose copy, a friend's own, is near our player.
	void               KeepUnseen(const std::set<std::uint32_t>& a_near);
	[[nodiscard]] bool IsUnseen(std::uint32_t a_id);
	void Clear();
	// A load or a new game takes the world.
	void ForgetWorld();

	// Developer channel `horses`: ours and by which mark, the last ridden one (inuse: when it is the world's), and whose each is in the session.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
