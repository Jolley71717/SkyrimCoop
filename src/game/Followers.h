#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Followers with friends in the session (docs/DESIGN.md, "Followers"; rules in src/game/FollowerRules.h, the server's book
// in common/FollowerBook.h): our player's are said to the server, which answers whose each is. One of ours that a friend has
// waits here till they let go; our player can't hire a friend's, nor open one's pockets or body.
//
// Main thread only.
namespace Followers
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, before NpcSync's (its claims ask IsFriends).
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::FollowerOwners& a_msg);
	// The session ended: ours that waited follow again, and what was shut or turned down is as before.
	void Clear();
	// A load or a new game: nothing done to the old world is undone in the new one.
	void ForgetWorld();
	// Nothing of the session is in a save: undone before it, done again after.
	void BeforeSave();

	// By the reference's id: a player's follower in the session; a friend's, and so not to go with our player.
	[[nodiscard]] bool IsFollower(std::uint32_t a_id);
	[[nodiscard]] bool IsFriends(std::uint32_t a_id);
	// A friend's that our own shows without being our player's too (or only waiting): it may be sent home (NpcSync).
	[[nodiscard]] bool ShowsFriends(std::uint32_t a_id);

	// Developer channel `followers`: ours, those of them that wait, whose each is in the session, the hire count held up, and
	// which are shut to our player.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
