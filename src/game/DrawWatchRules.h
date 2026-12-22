#pragma once

#include "game/StandInRules.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

// A draw or a sheathe that was begun and never ends (DrawWatch.h).
//
// Actor::DrawWeaponMagicHands (Skyrim SE 1.7.104 +675930, ID 37279; SE 1.5.97 +5D27A0, ID 36289) sets the weapon state to
// drawing (or sheathing) as soon as the graph took the action. Only the animation's own event moves it on to drawn (or
// sheathed), and the function returns at once for an actor already drawing (or sheathing). So a draw whose animation is
// cut off (a stagger, a knock-down, a seat) leaves an actor drawing, and nothing asks again. The game knows: it gives its
// player 3 seconds (fPlayerCharacterDrawSheatheTimeout; PlayerCharacter::Update, +745200, ID 40447; SE +69E580, ID 39375) and then
// ends the draw itself. No other actor has that limit, so a stand-in and a copy get it here.
namespace DrawWatchRules
{
	using Clock = std::chrono::steady_clock;
	using StandInRules::Weapon;

	inline constexpr auto LIMIT = std::chrono::milliseconds{ 3000 };  // the player's own
	inline constexpr auto GAP = std::chrono::milliseconds{ 500 };     // not updated for longer: its animation stood still too

	// Begun, and only its animation ends it.
	[[nodiscard]] constexpr bool UnderWay(Weapon a_state)
	{
		return a_state == Weapon::kDrawing || a_state == Weapon::kSheathing;
	}

	class Watch
	{
	public:
		// Each update: true once the draw or the sheathe under way has had LIMIT since the weapon state last changed.
		// a_there: its 3D and its graph are there and no equip is loading (the time starts over while not).
		// a_free: the engine would equip it as it is (not knocked down, seated, bleeding out or dead): waited for, the
		// time running on.
		[[nodiscard]] bool Due(Weapon a_state, bool a_there, bool a_free, Clock::time_point a_now)
		{
			const bool stood = a_now - seen > GAP;  // a paused game, or another actor under its id
			seen = a_now;
			if (state != a_state || !a_there || stood) {
				state = a_state;
				since = a_now;
				return false;
			}
			if (!UnderWay(a_state) || !a_free || a_now - since < LIMIT) {
				return false;
			}
			since = a_now;  // should it not take: once more after as long
			++stuck;
			return true;
		}

		[[nodiscard]] Clock::time_point Seen() const { return seen; }

		std::uint64_t stuck = 0;

	private:
		std::optional<Weapon> state;
		Clock::time_point     since{};
		Clock::time_point     seen{};
	};
}
