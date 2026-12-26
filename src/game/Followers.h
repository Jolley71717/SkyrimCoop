#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Followers with friends in the session (docs/DESIGN.md, "Followers"; rules in src/game/FollowerRules.h, the server's book
// in common/FollowerBook.h): our player's are said to the server, which answers whose each is. One of ours that a friend has
// waits here till they let go, and our player can't hire a friend's. A placed copy shows a friend's; ours stays where our game
// has them, out of sight while that copy is near.
//
// Main thread only.
namespace Followers
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Install();
	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, before NpcSync's (its claims ask IsFriends).
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::FollowerOwners& a_msg);
	// The session ended: ours that waited follow again, and what was shut or turned down is as before.
	void Clear();
	// The world goes for a save (main.cpp, LeaveWorld): undone in it first. ForgetWorld follows.
	void BeforeLoad();
	// A load or a new game: nothing done to the old world is undone in the new one.
	void ForgetWorld();
	// Nothing of the session is in a save: undone before it, done again after (what is out of sight stays so: no save knows).
	void BeforeSave();
	// A fast travel's own save returned (its hook): ours wait again before it looks who goes along.
	void AfterTravelSave();

	// By the reference's id: a player's follower in the session; a friend's, and so not to go with our player.
	[[nodiscard]] bool IsFollower(std::uint32_t a_id);
	[[nodiscard]] bool IsFriends(std::uint32_t a_id);
	// A friend's that a placed copy shows and ours never does; and those whose copy is near our player now (from NpcSync, once
	// a tick, outside its lock): ours are out of sight meanwhile (OutOfSight.h).
	[[nodiscard]] bool Apart(std::uint32_t a_id);
	void               KeepUnseen(const std::set<std::uint32_t>& a_near);
	[[nodiscard]] bool IsUnseen(std::uint32_t a_id);
	// Nothing holds a_actor where they are: our player on them, a talk, a seat, a pair, a fall. Else they are not to go out of sight.
	[[nodiscard]] bool Free(RE::Actor* a_actor);

	// Developer channel `followers`: ours, those of them that wait, whose each is in the session, which a copy
	// shows, which of ours are out of sight, and the hire count.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
