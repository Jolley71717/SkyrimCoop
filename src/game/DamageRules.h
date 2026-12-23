#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// Who deals a piece of damage here, to whom, and what is counted of it (docs/DESIGN.md, "Combat"). The game's side is
// src/game/Damage.cpp; no game here: tests/DamageTests.cpp.
//
// Every game runs the whole fight it shows: our player's blows land on copies of NPCs other games run, copies of those
// NPCs strike here, a friend's stand-in replays its friend's spells. Each blow, spell and tick must count once. One rule
// does it, whatever dealt the damage (a weapon, an arrow, a spell, its burn, its explosion, the hazard it leaves, a
// cloak, a poison), since the engine names the same dealer for all of them, the actor it began with:
// - what our player does is counted here, on whatever it lands: on an NPC this game runs it stands, on a copy it is sent
//   to the game that runs its NPC;
// - what lands on our player or on an NPC this game runs counts here, whoever dealt it, a copy of another game's NPC
//   included (that copy is this game's only fighter for its NPC);
// - what anyone else does to a copy is dealt in its runner's game, by the dealer's copy there: given back here;
// - a stand-in deals nothing and takes nothing: its friend's game does both;
// - players and their companions do not harm one another, unless the host turns friendly fire on (HostRules.h): then a
//   friend's stand-in's deeds count on our player, here, in the one game that has our player's armor and health. Companions
//   are spared either way.
namespace DamageRules
{
	enum class Dealer : std::uint8_t
	{
		kNobody,      // no actor behind it: a trap, a trap's poison, a fall, a fire that is part of the world
		kOurPlayer,
		kOurAlly,     // our player's follower or summon (an NPC this game runs)
		kRunHere,     // any other NPC this game runs
		kCopy,        // a copy of an NPC another game runs
		kFriendAlly,  // of those, a friend's follower or summon
		kStandIn,     // a friend's stand-in
		kCount,
	};

	enum class On : std::uint8_t
	{
		kOurPlayer,
		kOurAlly,
		kRunHere,
		kCopy,
		kFriendAlly,
		kStandIn,
		kCount,
	};

	enum class By : std::uint8_t
	{
		kBlow,     // a weapon's, an arrow's, an explosion's own force
		kEffect,   // an effect that takes it once (a firebolt, an absorb on a blow)
		kLasting,  // an effect that goes on (a burn, a poison, a cloak's, a stream's, a hazard's)
		kCount,
	};

	enum class Counted : std::uint8_t
	{
		kStands,  // counts here: this game runs what it lands on
		kSent,    // our player's on a copy: sent to the game that runs its NPC, counted there
		kBack,    // counts nowhere here: given back (dealt in another game, or by a friend on a friend)
	};

	// Friends do each other no harm: our player and their companions on a friend's companions, a friend's companions on
	// ours or on our player (a stand-in's deeds and wounds count nowhere here in any case).
	[[nodiscard]] constexpr bool BetweenFriends(Dealer a_dealer, On a_on)
	{
		const bool ours = a_dealer == Dealer::kOurPlayer || a_dealer == Dealer::kOurAlly;
		const bool onOurs = a_on == On::kOurPlayer || a_on == On::kOurAlly;
		return (ours && a_on == On::kFriendAlly) || (a_dealer == Dealer::kFriendAlly && onOurs);
	}

	[[nodiscard]] constexpr Counted Judge(Dealer a_dealer, On a_on, bool a_friendlyFire = false)
	{
		if (a_friendlyFire && a_dealer == Dealer::kStandIn && a_on == On::kOurPlayer) {
			return Counted::kStands;
		}
		if (a_dealer == Dealer::kStandIn || a_on == On::kStandIn || BetweenFriends(a_dealer, a_on)) {
			return Counted::kBack;
		}
		if (a_on == On::kCopy || a_on == On::kFriendAlly) {
			return a_dealer == Dealer::kOurPlayer ? Counted::kSent : Counted::kBack;
		}
		return Counted::kStands;
	}

	// What an effect takes for good. One that takes health for a time and gives it back as it ends (the Recover flag: a
	// Ravage poison, Marked for Death) is no damage to add up: on a copy it is its runner's NPC's whole (EffectRules).
	[[nodiscard]] constexpr bool Adds(Counted a_counted, bool a_recovers)
	{
		return a_counted == Counted::kSent && !a_recovers;
	}

	[[nodiscard]] constexpr std::string_view Name(Dealer a_dealer)
	{
		constexpr std::array<std::string_view, static_cast<std::size_t>(Dealer::kCount)> NAMES{ "nobody", "us", "ourAlly", "runHere", "copy", "friendAlly", "standIn" };
		return a_dealer < Dealer::kCount ? NAMES[static_cast<std::size_t>(a_dealer)] : "?";
	}

	[[nodiscard]] constexpr std::string_view Name(On a_on)
	{
		constexpr std::array<std::string_view, static_cast<std::size_t>(On::kCount)> NAMES{ "us", "ourAlly", "runHere", "copy", "friendAlly", "standIn" };
		return a_on < On::kCount ? NAMES[static_cast<std::size_t>(a_on)] : "?";
	}

	[[nodiscard]] constexpr std::string_view Name(By a_by)
	{
		constexpr std::array<std::string_view, static_cast<std::size_t>(By::kCount)> NAMES{ "blow", "effect", "lasting" };
		return a_by < By::kCount ? NAMES[static_cast<std::size_t>(a_by)] : "?";
	}

	[[nodiscard]] constexpr std::string_view Name(Counted a_counted)
	{
		switch (a_counted) {
		case Counted::kStands:
			return "stands";
		case Counted::kSent:
			return "sent";
		case Counted::kBack:
			return "back";
		}
		return "?";
	}
}
