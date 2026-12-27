#pragma once

#include "Protocol.h"
#include "game/AllyRules.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Players' companions, for friendly fire (src/game/AllyRules.h, DamageRules::BetweenFriends; docs/DESIGN.md, "Combat"):
// each game says the NPCs it runs that follow its player (followers, a summon or a raised corpse of its player's or of a
// follower's, its horse), so a friend's blast and its fire spare them, and theirs spare our player and ours.
namespace Allies
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, after NpcSync's.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::Allies& a_msg);
	void Clear();
	// Companions are looked at in the next Frame rather than up to half a second later: an NPC was made, raised or changed
	// hands, a copy of one was placed, or a friend's stand-in was. Main thread.
	void LookSoon();

	// By the actor's id here, any thread, no lock: an NPC this game runs that follows our player; a copy of one that
	// follows a friend.
	[[nodiscard]] bool IsOurs(std::uint32_t a_actor);
	[[nodiscard]] bool IsFriends(std::uint32_t a_actor);
	// Whose companion that actor here is, a friend's: any thread, no lock. MayBe: false says at once that neither is one.
	[[nodiscard]] std::optional<AllyRules::Companion> FriendsOf(std::uint32_t a_actor);
	[[nodiscard]] bool                                MayBeFriends(std::uint32_t a_one, std::uint32_t a_other);
	[[nodiscard]] bool                                AnyFriends();
	// Whether a_dealer harming a_target is a friend harming a friend (DamageRules::BetweenFriends), any thread, no lock.
	[[nodiscard]] bool Between(const RE::Actor* a_dealer, const RE::Actor* a_target);

	// Developer channel `allies`: ours and friends' by id, and how often each was said and heard.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
