#pragma once

#include "Numbers.h"

#include <cmath>
#include <cstdint>
#include <string_view>

// What the engine tells an actor's movement to turn to, and which of it may go on. The hook is src/game/ActorEngine.cpp.
//
// A combat AI's aim makes such a point each frame, for a copy's too: its process' part of the AI runs. For a bow it is
// where the target will be once the arrow is there (+80C980, ID 44396; SE +75D7B0, ID 43174): distance over speed, the
// target's place after that time by its speed, up to ten times over. For a target much faster than the arrow each round
// is longer than the last, and nothing looks whether the sum still is a number. The movement then takes the way from the
// actor to that point (+12442D0, ID 93152; SE +112C840, ID 90623) and its heading (+EDBDC0, ID 70172; SE +C51F70), which
// adds whole turns until it lies in one circle: for NaN, for ever. The game stood still for good, the main thread waiting
// for that job.
//
// Not every target comes by the setter: a path's own turn at its end (PathFollowerStateTurnToAngle, +1246930) holds one of
// its own, by the path and not by an aim, and is not looked at here.
namespace TurnTarget
{
	// The engine's own, as its setter copies it (+11CAC80, ID 90608; SE +10B8E20, ID 88203).
	struct Target
	{
		std::int32_t mode;     // 0 none, 1 a heading, 2 a point with the pitch to it, 3 a point, the heading alone
		float        x, y, z;  // modes 2 and 3
		float        heading;  // mode 1
		float        slack;    // how far off it may stay
	};
	static_assert(sizeof(Target) == 0x18);

	// No place in the game lies further from the middle of its world. An aim that ran away is a number for ten rounds or so
	// (5e15 and 1e20 were seen beside the endless ones), and no place to turn to or shoot at either.
	inline constexpr float WORLD_EDGE = 1.0e6f;

	[[nodiscard]] inline bool InWorld(float a_x, float a_y, float a_z, std::string_view a_field)
	{
		if (Numbers::All(a_x, a_y, a_z) && std::abs(a_x) <= WORLD_EDGE && std::abs(a_y) <= WORLD_EDGE && std::abs(a_z) <= WORLD_EDGE) {
			return true;
		}
		Numbers::Refuse(a_field);
		return false;
	}

	// Only what its mode reads: the rest of it may be anything.
	[[nodiscard]] inline bool Holds(const Target& a_target)
	{
		switch (a_target.mode) {
		case 1:
			if (Numbers::AllAngles(a_target.heading)) {
				return true;
			}
			Numbers::Refuse("the heading an actor is to turn to");
			return false;
		case 2:
		case 3:
			return InWorld(a_target.x, a_target.y, a_target.z, "the point an actor is to turn to");
		default:
			return true;
		}
	}
}
