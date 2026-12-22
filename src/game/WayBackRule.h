#pragma once

#include <cmath>
#include <cstdint>
#include <utility>

// The way back out of a place a session let our player into from its wrong end (docs/DESIGN.md, "Quests", "The way back").
// Free of the game: which invisible wall is taken away. The game's side is src/game/WayBack.cpp.
//
// A quest may keep the end of its way out shut with an invisible wall it takes away itself at a late stage: nobody comes in
// there in a game played alone, as the way is locked. In a session a friend's play has unlocked it for everyone. Who goes
// in by it is put down past the wall, their quest goes on from a stage after the one that takes the wall away, and the door
// they came by is behind it for good (the pit of "A Dying Wish"). Taking that one wall away opens nothing new: behind it is
// only the door our player has just come out of.
namespace WayBackRule
{
	struct Point
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
	};

	// A box as the game's data has it: its middle, half its size each way, its turn about the upright axis (radians, clockwise
	// from above, as the game turns a reference).
	struct Box
	{
		Point at;
		Point half;
		float turn = 0.0f;
	};

	inline constexpr float AT_ARRIVAL = 96.0f;        // units across the ground from where the door puts who comes through
	inline constexpr float AT_ARRIVAL_UP = 128.0f;    // and up or down
	inline constexpr float BODY_HALF_WIDTH = 16.0f;   // a wall a body can't pass beside is met by its side
	inline constexpr float CHEST = 60.0f;             // the way is looked at this high over the ground

	// Whether our player stands where a door puts whoever comes through it.
	[[nodiscard]] inline bool Arrived(const Point& a_player, const Point& a_arrival)
	{
		return std::hypot(a_player.x - a_arrival.x, a_player.y - a_arrival.y) <= AT_ARRIVAL && std::abs(a_player.z - a_arrival.z) <= AT_ARRIVAL_UP;
	}

	namespace detail
	{
		// The part [a_from, a_to] of a way that lies within a_half of 0 along one axis; false when none does.
		inline bool Clip(float a_start, float a_end, float a_half, float& a_from, float& a_to)
		{
			const float along = a_end - a_start;
			if (std::abs(along) < 0.001f) {
				return std::abs(a_start) <= a_half;
			}
			float in = (-a_half - a_start) / along;
			float out = (a_half - a_start) / along;
			if (in > out) {
				std::swap(in, out);
			}
			a_from = std::fmax(a_from, in);
			a_to = std::fmin(a_to, out);
			return a_from <= a_to;
		}

		inline Point Inside(const Box& a_box, const Point& a_point)
		{
			const float dx = a_point.x - a_box.at.x;
			const float dy = a_point.y - a_box.at.y;
			const float c = std::cos(a_box.turn);
			const float s = std::sin(a_box.turn);
			return { dx * c - dy * s, dx * s + dy * c, a_point.z - a_box.at.z };
		}
	}

	// Whether a wall stands across the way from a_arrival (where the door puts who comes through) back to a_door. One the
	// arrival itself is in is no wall across it (a weather's box, a whole room's).
	[[nodiscard]] inline bool Between(const Point& a_arrival, const Point& a_door, const Box& a_wall)
	{
		if (!(a_wall.half.x > 0.0f && a_wall.half.y > 0.0f && a_wall.half.z > 0.0f)) {
			return false;
		}
		auto from = detail::Inside(a_wall, a_arrival);
		auto to = detail::Inside(a_wall, a_door);
		from.z += CHEST;
		to.z += CHEST;
		if (std::abs(from.x) <= a_wall.half.x && std::abs(from.y) <= a_wall.half.y && std::abs(from.z) <= a_wall.half.z) {
			return false;
		}
		float first = 0.0f;
		float last = 1.0f;
		return detail::Clip(from.x, to.x, a_wall.half.x + BODY_HALF_WIDTH, first, last) && detail::Clip(from.y, to.y, a_wall.half.y + BODY_HALF_WIDTH, first, last) &&
		       detail::Clip(from.z, to.z, a_wall.half.z, first, last);
	}

	// What is read of an invisible wall that stands across the way back.
	struct Wall
	{
		bool standing = false;      // enabled now
		bool putUp = false;         // switched on since the data was made: something put it up, to keep someone in
		bool hasParent = false;     // it follows another reference's state: not ours to change apart from it
		bool questNames = false;    // a quest's own script or alias names it: the quest is what takes it away
	};

	enum class Verdict : std::uint8_t
	{
		kOpen,       // taken away
		kAway,       // it is gone already
		kPutUp,      // it was put up in play: it is meant to keep our player in
		kFollows,    // it follows another reference
		kNoQuest,    // no quest names it: part of the place, for a game played alone as well
	};

	[[nodiscard]] constexpr Verdict Judge(const Wall& a_wall)
	{
		if (!a_wall.standing) {
			return Verdict::kAway;
		}
		if (a_wall.putUp) {
			return Verdict::kPutUp;
		}
		if (a_wall.hasParent) {
			return Verdict::kFollows;
		}
		return a_wall.questNames ? Verdict::kOpen : Verdict::kNoQuest;
	}

	[[nodiscard]] constexpr const char* Name(Verdict a_verdict)
	{
		switch (a_verdict) {
		case Verdict::kOpen:
			return "taken away";
		case Verdict::kAway:
			return "gone already";
		case Verdict::kPutUp:
			return "left standing: it was put up in play";
		case Verdict::kFollows:
			return "left standing: it follows another reference";
		default:
			return "left standing: no quest names it";
		}
	}
}
