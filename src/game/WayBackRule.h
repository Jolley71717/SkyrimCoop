#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

// The way back out of a place a session let our player into from its wrong end (docs/DESIGN.md, "Quests", "The way back").
// Free of the game: which invisible wall is taken away. The game's side is src/game/WayBack.cpp.
//
// A quest may keep the end of its way out shut with an invisible wall it takes away itself at a late stage: nobody comes in
// there in a game played alone, as the way is locked. In a session a friend's play has unlocked it for everyone. Who goes
// in by it is put down past the wall, their quest goes on from a stage after the one that takes the wall away, and the door
// they came by is behind it for good (the pit of "A Dying Wish"). Taking that one wall away opens only the way to a place our
// player has been in already: they came by the door, or have been on its other side. The quest's own player, who comes from
// the other end, has not, and keeps the wall until the quest takes it away.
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

	// How far along the way from a_arrival (where the door puts who comes through) back to a_door a wall across it stops a
	// body, 0 to 1; none when no such wall stands across it. One the arrival itself is in is none (a whole room's box).
	[[nodiscard]] inline std::optional<float> Meets(const Point& a_arrival, const Point& a_door, const Box& a_wall)
	{
		if (!(a_wall.half.x > 0.0f && a_wall.half.y > 0.0f && a_wall.half.z > 0.0f)) {
			return std::nullopt;
		}
		auto from = detail::Inside(a_wall, a_arrival);
		auto to = detail::Inside(a_wall, a_door);
		from.z += CHEST;
		to.z += CHEST;
		if (std::abs(from.x) <= a_wall.half.x && std::abs(from.y) <= a_wall.half.y && std::abs(from.z) <= a_wall.half.z) {
			return std::nullopt;
		}
		float first = 0.0f;
		float last = 1.0f;
		const bool across = detail::Clip(from.x, to.x, a_wall.half.x + BODY_HALF_WIDTH, first, last) && detail::Clip(from.y, to.y, a_wall.half.y + BODY_HALF_WIDTH, first, last) &&
		       detail::Clip(from.z, to.z, a_wall.half.z, first, last);
		return across ? std::optional{ first } : std::nullopt;
	}

	// Whether our player stands on that way, on this side of the wall: at the arrival, against the wall, or anywhere between
	// (one who found no way out has most likely walked up to it, and saved there). a_meets is Meets' answer.
	[[nodiscard]] inline bool Before(const Point& a_player, const Point& a_arrival, const Point& a_door, float a_meets)
	{
		if (Arrived(a_player, a_arrival)) {
			return true;
		}
		const float dx = a_door.x - a_arrival.x;
		const float dy = a_door.y - a_arrival.y;
		const float length = std::hypot(dx, dy);
		if (length < 1.0f) {
			return false;
		}
		const float px = a_player.x - a_arrival.x;
		const float py = a_player.y - a_arrival.y;
		const float along = (px * dx + py * dy) / length;
		const float aside = std::abs(px * dy - py * dx) / length;
		const float ground = a_arrival.z + (a_door.z - a_arrival.z) * std::clamp(along / length, 0.0f, 1.0f);
		return along >= 0.0f && along <= a_meets * length + BODY_HALF_WIDTH && aside <= AT_ARRIVAL && std::abs(a_player.z - ground) <= AT_ARRIVAL_UP;
	}

	// Whether the time a cell carries says that it was left. The engine writes the time there as it lets go of the cell; a reset
	// writes RESET_TIME instead, on any cell, visited or not (+A3ED90, +35E110), which is no proof of a visit.
	inline constexpr std::uint32_t RESET_TIME = 0xFFFFFFFF;

	[[nodiscard]] constexpr bool WasLeft(std::uint32_t a_time) { return a_time != 0 && a_time != RESET_TIME; }

	// The layer the game's data calls L_NAVCUT (Skyrim.esm 0E7518): such a box cuts the paths of others and stops no body.
	inline constexpr std::uint32_t NAVCUT_LAYER = 49;

	// What is read of an invisible wall that stands across the way back, and of the door behind it.
	struct Wall
	{
		bool doorShown = false;     // the door and its other side are enabled: not one of a wing that is not built
		bool beenThere = false;     // our player came by the door, or has been in the place on its other side
		bool stopsBodies = false;   // not on NAVCUT_LAYER
		bool standing = false;      // enabled now
		bool putUp = false;         // switched on since the data was made: something put it up, to keep someone in
		bool hasParent = false;     // it follows another reference's state: not ours to change apart from it
		bool hasChildren = false;   // others follow it: more than the wall would change
		bool questNames = false;    // a quest's own script or alias names it, so it is part of a story and no fixed edge of the place
	};

	enum class Verdict : std::uint8_t
	{
		kOpen,       // taken away
		kAway,       // it is gone already
		kPutUp,      // it was put up in play: it is meant to keep our player in
		kFollows,    // it follows another reference
		kNoDoor,     // the door, or its other side, is switched off: no way back is there
		kNotBeen,    // our player has not been behind it: the quest's own to open
		kNoStop,     // it stops nobody
		kFollowed,   // others follow it
		kNoQuest,    // no quest names it: part of the place, for a game played alone as well
	};

	[[nodiscard]] constexpr Verdict Judge(const Wall& a_wall)
	{
		if (!a_wall.standing) {
			return Verdict::kAway;
		}
		if (!a_wall.doorShown) {
			return Verdict::kNoDoor;
		}
		if (!a_wall.stopsBodies) {
			return Verdict::kNoStop;
		}
		if (a_wall.putUp) {
			return Verdict::kPutUp;
		}
		if (a_wall.hasParent) {
			return Verdict::kFollows;
		}
		if (a_wall.hasChildren) {
			return Verdict::kFollowed;
		}
		if (!a_wall.beenThere) {
			return Verdict::kNotBeen;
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
		case Verdict::kNoDoor:
			return "left standing: its door is switched off";
		case Verdict::kNotBeen:
			return "left standing: our player has not been behind it";
		case Verdict::kNoStop:
			return "left standing: it stops nobody";
		case Verdict::kFollowed:
			return "left standing: others follow it";
		default:
			return "left standing: no quest names it";
		}
	}
}
