#pragma once

#include "Protocol.h"
#include "game/PingGestures.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

// Where a friend is shown beside their stand-in: on the compass, the world map and the local map, and the name over their
// head with their health when hurt (docs/DESIGN.md, "Friends on the compass and the maps"). The game's side is
// src/game/FriendMarkers.cpp and src/game/Party.cpp; this is the part with no game in it, unit-tested
// (tests/MarkerTests.cpp).
namespace MarkerRules
{
	// ---- how each friend looks --------------------------------------------------------------------------------------

	// Each friend has a shape and a colour of their own, by player id, the same on the compass and the maps, and the
	// shape tells them apart where colours don't (a player who sees no colour). The sister project's four.
	enum class Shape : std::uint8_t
	{
		kCircle,
		kSquare,
		kDiamond,
		kTriangle,
	};

	struct Look
	{
		Shape         shape = Shape::kCircle;
		std::uint32_t colour = 0;  // 0xRRGGBB
	};

	inline constexpr std::uint32_t COLOURS[] = { 0x3AA0FF, 0xFF9A1F, 0xFF5FC8, 0xA56CFF };  // blue, orange, pink, purple

	// The first four ids have a shape and a colour each; each next four take the four shapes again with the colours
	// turned one further, so sixteen ids in a row (Protocol::MAX_PLAYERS) are sixteen different looks, each told from
	// the others by its shape or its colour, and two of the same colour always differ in shape.
	[[nodiscard]] inline Look LookOf(std::uint32_t a_playerId)
	{
		const auto slot = (a_playerId == 0 ? 0u : a_playerId - 1) % 16;
		const auto shape = slot % 4;
		return { static_cast<Shape>(shape), COLOURS[(shape + slot / 4) % 4] };
	}

	struct Point
	{
		float x = 0, y = 0;
		bool operator==(const Point&) const = default;
	};

	// Where something is drawn (Where, below).
	struct Spot
	{
		float x = 0, y = 0, z = 0;
		bool  inside = false;  // the way into where they are, not where they stand
		bool operator==(const Spot&) const = default;
	};

	// The outline of a shape a_size across, centred on 0,0, y down (Flash's): drawn with moveTo/lineTo, closed. A circle
	// is twelve sides (the drawing API's curves are not worth the calls at this size).
	[[nodiscard]] inline std::vector<Point> Outline(Shape a_shape, float a_size)
	{
		const float h = a_size / 2.0f;
		switch (a_shape) {
		case Shape::kSquare:
			return { { -h, -h }, { h, -h }, { h, h }, { -h, h } };
		case Shape::kDiamond:
			return { { 0, -h * 1.2f }, { h * 1.2f, 0 }, { 0, h * 1.2f }, { -h * 1.2f, 0 } };
		case Shape::kTriangle:
			return { { 0, -h * 1.2f }, { h * 1.1f, h }, { -h * 1.1f, h } };
		case Shape::kCircle:
		default:
			{
				std::vector<Point> out;
				for (int i = 0; i < 12; ++i) {
					const float a = static_cast<float>(i) * std::numbers::pi_v<float> / 6.0f;
					out.push_back({ h * std::sin(a), -h * std::cos(a) });
				}
				return out;
			}
		}
	}

	// What a player points out: an arrow down on the spot, a_size high, its tip at 0,0. None of the shapes below is a
	// friend's own; the flag has the friend's color.
	[[nodiscard]] inline std::vector<Point> Arrow(float a_size)
	{
		const float s = a_size;
		return { { 0, 0 }, { -0.5f * s, -0.55f * s }, { -0.18f * s, -0.55f * s }, { -0.18f * s, -s }, { 0.18f * s, -s }, { 0.18f * s, -0.55f * s }, { 0.5f * s, -0.55f * s } };
	}

	// How a ping looks by what it means: an outline of its own for each, told apart without its color too, and a color that is
	// no player's (COLOURS), whose own is on their name. An item is a look: the arrow, in gold, and its name says the rest.
	[[nodiscard]] inline std::vector<std::vector<Point>> PingOutlines(PingGestures::Reading a_reading, float a_size)
	{
		const float s = a_size;
		if (a_reading == PingGestures::Reading::kEnemy) {  // a cross, over the spot
			const float        h = 0.5f * s, t = 0.18f * s;
			std::vector<Point> out{ { -h, t - h }, { t - h, -h }, { 0, -t }, { h - t, -h }, { h, t - h }, { t, 0 }, { h, h - t }, { h - t, h }, { 0, t }, { t - h, h }, { -h, h - t }, { -t, 0 } };
			for (auto& p : out) {
				p.y -= h;
			}
			return { out };
		}
		if (a_reading == PingGestures::Reading::kGoing) {  // two chevrons, one over the other, down to the spot
			const auto chevron = [s](float a_top) {
				return std::vector<Point>{ { -0.5f * s, a_top }, { 0, a_top + 0.3f * s }, { 0.5f * s, a_top }, { 0.5f * s, a_top + 0.2f * s }, { 0, a_top + 0.5f * s }, { -0.5f * s, a_top + 0.2f * s } };
			};
			return { chevron(-s), chevron(-0.5f * s) };
		}
		return { Arrow(s) };
	}
	[[nodiscard]] constexpr std::uint32_t PingColour(PingGestures::Reading a_reading)
	{
		switch (a_reading) {
		case PingGestures::Reading::kEnemy:
			return 0xE8352B;  // red
		case PingGestures::Reading::kGoing:
			return 0x3ED67A;  // green
		case PingGestures::Reading::kLoot:
			return 0xFFD84A;  // gold
		default:
			return 0xF4EFE0;  // near white
		}
	}

	// ---- above or below ---------------------------------------------------------------------------------------------

	// A metre in the game's units: its physics' own scale, 0.0142875 metres a unit (the constant bhkWorld::GetWorldScale
	// reads: AE ID 188105, +17FDE5C; SE ID 231896, +154064C).
	inline constexpr float UNITS_PER_METRE = 1.0f / 0.0142875f;

	// How much higher than our feet (a_ourZ) a friend's are, in metres, by where they are drawn (Where): none when they are
	// drawn nowhere, or at the way into where they are, whose height is not theirs.
	[[nodiscard]] inline std::optional<float> Higher(const std::optional<Spot>& a_friend, float a_ourZ)
	{
		return a_friend && !a_friend->inside ? std::optional{ (a_friend->z - a_ourZ) / UNITS_PER_METRE } : std::nullopt;
	}

	// The arrow that says so: an open arrowhead a_size across, up or down, its middle at 0,0. None on our own level.
	[[nodiscard]] inline std::vector<Point> LevelArrow(PingGestures::Level a_level, float a_size)
	{
		if (a_level == PingGestures::Level::kSame) {
			return {};
		}
		const float        h = a_size / 2.0f, way = a_level == PingGestures::Level::kAbove ? 1.0f : -1.0f;
		std::vector<Point> out{ { -h, 0.1f * h }, { 0, -0.8f * h }, { h, 0.1f * h }, { h, 0.8f * h }, { 0, -0.1f * h }, { -h, 0.8f * h } };
		for (auto& p : out) {
			p.y *= way;
		}
		return out;
	}

	// The marker a friend put on their own map: a flag, a_size high, the foot of its pole at 0,0. The game's own custom
	// marker keeps its picture, so our player's is told from a friend's.
	[[nodiscard]] inline std::vector<Point> Flag(float a_size)
	{
		const float s = a_size;
		return { { 0, 0 }, { 0, -s }, { 0.75f * s, -0.72f * s }, { 0.12f * s, -0.45f * s }, { 0.12f * s, 0 } };
	}

	// ---- the compass --------------------------------------------------------------------------------------------------

	inline constexpr float PI = std::numbers::pi_v<float>;

	// A heading the game's way: 0 north (+y), clockwise, radians.
	[[nodiscard]] inline float Bearing(float a_dx, float a_dy)
	{
		return std::atan2(a_dx, a_dy);
	}

	// a_angle brought into (-pi, pi].
	[[nodiscard]] inline float Wrap(float a_angle)
	{
		if (!std::isfinite(a_angle)) {
			return 0.0f;
		}
		a_angle = std::fmod(a_angle, 2.0f * PI);
		if (a_angle <= -PI) {
			a_angle += 2.0f * PI;
		} else if (a_angle > PI) {
			a_angle -= 2.0f * PI;
		}
		return a_angle;
	}

	// How far round from where the camera looks (a_yaw, the game's heading) a friend at a_dx a_dy from our player is:
	// negative to the left. 0 when they stand on our spot.
	[[nodiscard]] inline float Relative(float a_dx, float a_dy, float a_yaw)
	{
		if (std::hypot(a_dx, a_dy) < 1.0f) {
			return 0.0f;
		}
		return Wrap(Bearing(a_dx, a_dy) - a_yaw);
	}

	// Where each layer of ours is in a menu's movie, above all of the menu's own. A depth holds one clip, and another made
	// there takes it out of the movie (the names did that to the compass's marks), so each has its own.
	enum LayerDepth : std::int32_t
	{
		kMarksDepth = 1040000,
		kChatDepth,
		kNamesDepth,
		kWheelDepth,
	};

	// The game's compass, as its HUD movie draws it (HUDMenu.UpdateCompassMarkers, read in 1.7.104's hudmenu.gfx). A mask
	// (CompassMask_mc) shows a part of a long strip of directions, which slides under it by a turn of the camera: the strip
	// is at one place for north and at another for a whole turn (CompassZeroX, CompassThreeSixtyX). A marker is as far from
	// the compass clip's own 0 as its bearing is from where the camera looks, and is seen up to half the mask's width
	// either side. The clip's bounds say nothing of this: they hold the whole strip, what the mask hides too.
	struct CompassFrame
	{
		float halfWidth = 145.45f;      // from its middle to an end, in the compass clip's units
		float half = 0.8346f;           // and the turn (radians) that is: some 48 degrees
		float y = 22.25f;               // the middle of the strip
		bool  read = false;             // from the movie; otherwise these, the game's own
	};
	inline constexpr float COMPASS_HALF = CompassFrame{}.half;
	// How far the game's own marker of a friend reaches up and down from the strip's middle, when it can't be read.
	inline constexpr float ENGINE_MARK_HALF = 20.0f;

	// The compass by the movie's own numbers. What a HUD mod's movie lacks or has senseless is the game's own.
	[[nodiscard]] inline CompassFrame CompassFrameOf(float a_maskWidth, float a_stripAtNorth, float a_stripAtWholeTurn, float a_stripY)
	{
		CompassFrame out;
		const float  turn = std::fabs(a_stripAtWholeTurn - a_stripAtNorth);
		const float  half = a_maskWidth * PI / turn;  // half the mask, of 2 PI for the whole strip
		if (std::isfinite(half) && a_maskWidth >= 20.0f && half >= 0.1f && half <= PI) {
			out.halfWidth = a_maskWidth / 2.0f;
			out.half = half;
			out.read = std::isfinite(a_stripY);
		}
		if (std::isfinite(a_stripY)) {
			out.y = a_stripY;
		}
		return out;
	}

	struct CompassSpot
	{
		float x = 0;          // from the compass's middle, in its own units
		bool  pinned = false;  // past an end: drawn at the end
	};

	// Where on a compass a_halfWidth either side of its middle a friend a_relative round from the camera is drawn.
	[[nodiscard]] inline CompassSpot CompassAt(float a_relative, float a_halfWidth, float a_half = COMPASS_HALF)
	{
		const float r = Wrap(a_relative);
		if (std::fabs(r) > a_half) {
			return { std::copysign(a_halfWidth, r), true };
		}
		return { r / a_half * a_halfWidth, false };
	}

	// Which of the game's own markers (their middles' x) is the one meant to be at a_x: the nearest, within a_within.
	[[nodiscard]] inline std::optional<std::size_t> NearestMark(const std::vector<float>& a_marks, float a_x, float a_within)
	{
		std::optional<std::size_t> out;
		for (std::size_t i = 0; i < a_marks.size(); ++i) {
			const float away = std::fabs(a_marks[i] - a_x);
			if (away <= (out ? std::fabs(a_marks[*out] - a_x) : a_within)) {
				out = i;
			}
		}
		return out;
	}

	// The middle's y of an arrow a_size across, right over or under a mark that reaches from a_top to a_bottom.
	[[nodiscard]] inline float LevelY(PingGestures::Level a_level, float a_top, float a_bottom, float a_size)
	{
		return a_level == PingGestures::Level::kAbove ? a_top - 1.0f - a_size / 2.0f : a_bottom + 1.0f + a_size / 2.0f;
	}

	// How opaque (percent) a marker is: a friend in front of us full, one pinned to an end or shown at the way into where
	// they are (inside) fainter.
	[[nodiscard]] inline int Alpha(bool a_pinned, bool a_inside)
	{
		return a_pinned ? 45 : a_inside ? 65 : 100;
	}

	// ---- where each friend is drawn --------------------------------------------------------------------------------

	enum class View : std::uint8_t
	{
		kCompass,
		kLocalMap,
		kWorldMap,
	};

	// Where we are (or, for the world map, which map is open): an interior cell, or the worldspace whose map it is
	// (a walled city's own worldspace is its parent's map: Whiterun's is Tamriel's, the same coordinates).
	struct Here
	{
		std::uint32_t cell = 0;      // inside: the interior; 0 outside
		std::uint32_t mapWorld = 0;  // outside (or the world map): the map's worldspace; 0 inside
	};

	// A friend as this game knows them: their newest state (its worldspace already the map's) and status (its map world
	// already the map's).
	struct Friend
	{
		std::optional<Protocol::PlayerState>  state;
		std::uint32_t                         stateMapWorld = 0;  // the map the state's worldspace is on; 0 inside or none
		std::optional<Protocol::PlayerStatus> status;
		std::uint32_t                         statusMapWorld = 0;  // the map the status's way in is on; 0 none
	};

	// Where a friend is drawn in a_view, or nowhere: travelling (a door or fast travel is taking them away; they are drawn
	// again where they arrive), nowhere this game has, or somewhere else. In the same interior as ours: where they stand
	// (the compass and the local map; the world map shows no interior). Outside on the same map: where they stand. Inside
	// somewhere while we are outside on that map (or look at it): the way in, fainter.
	[[nodiscard]] inline std::optional<Spot> Where(View a_view, const Here& a_here, const Friend& a_friend)
	{
		if (a_friend.status && (a_friend.status->flags & Protocol::kStatusTravelling) != 0) {
			return std::nullopt;
		}
		const auto& state = a_friend.state;
		const bool  insideHere = a_view != View::kWorldMap && a_here.cell != 0;
		if (insideHere) {
			if (state && state->cell == a_here.cell) {
				return Spot{ state->x, state->y, state->z, false };
			}
			return std::nullopt;  // inside, only who shares the interior (its own coordinates)
		}
		if (a_here.mapWorld == 0) {
			return std::nullopt;
		}
		if (state && state->cell == 0 && a_friend.stateMapWorld == a_here.mapWorld) {
			return Spot{ state->x, state->y, state->z, false };
		}
		const bool inside = state ? state->cell != 0 : (a_friend.status && (a_friend.status->flags & Protocol::kStatusInside) != 0);
		if (inside && a_friend.status && (a_friend.status->flags & Protocol::kStatusInside) != 0 && a_friend.statusMapWorld == a_here.mapWorld) {
			return Spot{ a_friend.status->mapX, a_friend.status->mapY, a_friend.status->mapZ, true };
		}
		return std::nullopt;
	}

	// Something marked: a ping or a waypoint. The interior it is in (its own coordinates), or the map its worldspace is on
	// (both 0: nowhere this game has).
	struct MarkPlace
	{
		std::uint32_t cell = 0;
		std::uint32_t mapWorld = 0;
		float         x = 0, y = 0, z = 0;
	};

	// Where a mark is drawn in a_view, or nowhere: in our own interior, or on the map we are on or look at. One in another
	// place is not drawn at all: its coordinates mean nothing here.
	[[nodiscard]] inline std::optional<Spot> Where(View a_view, const Here& a_here, const MarkPlace& a_mark)
	{
		const bool insideHere = a_view != View::kWorldMap && a_here.cell != 0;
		const bool here = insideHere ? a_mark.cell == a_here.cell : a_here.mapWorld != 0 && a_mark.cell == 0 && a_mark.mapWorld == a_here.mapWorld;
		return here ? std::optional<Spot>{ { a_mark.x, a_mark.y, a_mark.z, false } } : std::nullopt;
	}

	// The compass has room for one name: that of the mark nearest its middle, when our player looks that way (as the game
	// names a place there). a_relative: each mark's way round from the camera (Relative). None looked at: none.
	inline constexpr float COMPASS_NAMED = PI / 18.0f;  // 10 degrees
	[[nodiscard]] inline std::optional<std::size_t> NamedOnCompass(const std::vector<float>& a_relative)
	{
		std::optional<std::size_t> best;
		for (std::size_t i = 0; i < a_relative.size(); ++i) {
			const float off = std::fabs(a_relative[i]);
			if (off <= COMPASS_NAMED && (!best || off < std::fabs(a_relative[*best]))) {
				best = i;
			}
		}
		return best;
	}

	// ---- the name over their head ------------------------------------------------------------------------------------

	// The health shown beside a friend's name: none at full health, else to the nearest ten (a scratch doesn't change the
	// name), 10 to 90 while alive and hurt (never 0% alive, never 100% hurt), 0 only at 0.
	[[nodiscard]] inline std::optional<int> HealthShown(std::uint8_t a_health)
	{
		if (a_health >= 100) {
			return std::nullopt;
		}
		if (a_health == 0) {
			return 0;
		}
		return std::clamp((static_cast<int>(a_health) + 5) / 10 * 10, 10, 90);
	}

	// The name over a friend's head is shown when our crosshair is on their stand-in (as the game names what we look
	// at) and within LABEL_RANGE of the camera, or for LABEL_LINGER after it leaves them, so a glance is enough.
	inline constexpr float LABEL_RANGE = 3000.0f;
	inline constexpr auto  LABEL_LINGER = std::chrono::milliseconds{ 1500 };
	inline constexpr float LABEL_ABOVE = 25.0f;  // units over the stand-in's height

	// Whether the name is shown: a_distance from the camera within LABEL_RANGE, and looked at now or a_sinceLooked ago (none:
	// never) within LABEL_LINGER.
	[[nodiscard]] inline bool LabelShown(bool a_lookedAt, std::optional<std::chrono::steady_clock::duration> a_sinceLooked, float a_distance)
	{
		if (!(a_distance <= LABEL_RANGE)) {
			return false;
		}
		return a_lookedAt || (a_sinceLooked && *a_sinceLooked <= LABEL_LINGER);
	}

	// ---- drawing on a menu ------------------------------------------------------------------------------------------

	// A rectangle in a movie's own units (Flash's: y down).
	struct Rect
	{
		float left = 0, top = 0, right = 0, bottom = 0;
	};

	// a_mark, as high and as low as what an arrow a_across over or under its middle would touch: the marks beside it too.
	[[nodiscard]] inline Rect ClearOf(Rect a_mark, const std::vector<Rect>& a_marks, float a_across)
	{
		const float middle = (a_mark.left + a_mark.right) / 2.0f;
		for (const auto& other : a_marks) {
			if (other.left < middle + a_across / 2.0f && other.right > middle - a_across / 2.0f) {
				a_mark.top = (std::min)(a_mark.top, other.top);
				a_mark.bottom = (std::max)(a_mark.bottom, other.bottom);
			}
		}
		return a_mark;
	}

	[[nodiscard]] inline bool Inside(const Point& a_p, const Rect& a_rect)
	{
		return a_p.x >= a_rect.left && a_p.x <= a_rect.right && a_p.y >= a_rect.top && a_p.y <= a_rect.bottom;
	}

	// A point a camera projects to a_x a_y (0 to 1 across its view, y up: NiCamera::WorldPtToScreenPt3), in a movie's
	// units on a_rect, the part of the movie the view fills.
	[[nodiscard]] inline Point ToMovie(float a_x, float a_y, const Rect& a_rect)
	{
		return { a_rect.left + a_x * (a_rect.right - a_rect.left), a_rect.top + (1.0f - a_y) * (a_rect.bottom - a_rect.top) };
	}

	// Whether a projected point is in the view (in front of the camera and inside its edges, a_margin of the view
	// outside them allowed so a marker at the edge is not cut off).
	[[nodiscard]] inline bool InView(float a_x, float a_y, float a_margin = 0.0f)
	{
		return std::isfinite(a_x) && std::isfinite(a_y) && a_x >= -a_margin && a_x <= 1.0f + a_margin && a_y >= -a_margin && a_y <= 1.0f + a_margin;
	}

	// The heading (Bearing's) a camera looks along, from its forward axis in the world (an NiCamera looks along its own
	// x): straight up or down has none, 0.
	[[nodiscard]] inline float Yaw(float a_forwardX, float a_forwardY)
	{
		return std::hypot(a_forwardX, a_forwardY) < 1e-4f ? 0.0f : Bearing(a_forwardX, a_forwardY);
	}

	// ---- our status, sent ----------------------------------------------------------------------------------------------

	inline constexpr auto  STATUS_GAP = std::chrono::milliseconds{ 250 };  // no two sends closer (a burst of hits)
	inline constexpr int   HEALTH_STEP = 5;                                // a change of at least this many points is said
	inline constexpr float SPOT_MOVE = 512.0f;                             // a way in this far from the last said is said

	// Whether a_now is worth sending after a_sent (none: nothing sent yet this session): a change of travel, of being
	// inside, of place, map or level, the way in moved, or health by HEALTH_STEP or onto 0 or 100 (the name's ends), and no
	// sooner than STATUS_GAP after the last; travel is said at once, gap or not (a stand-in leaves its door as it goes).
	[[nodiscard]] inline bool Worth(const std::optional<Protocol::PlayerStatus>& a_sent, const Protocol::PlayerStatus& a_now, std::chrono::steady_clock::duration a_sinceSent)
	{
		if (!a_sent) {
			return true;
		}
		const auto& s = *a_sent;
		if (((s.flags ^ a_now.flags) & Protocol::kStatusTravelling) != 0) {
			return true;
		}
		if (a_sinceSent < STATUS_GAP) {
			return false;
		}
		const bool health = std::abs(static_cast<int>(s.health) - static_cast<int>(a_now.health)) >= HEALTH_STEP ||
		                    (s.health != a_now.health && (a_now.health == 0 || a_now.health == 100));
		const bool moved = std::hypot(s.mapX - a_now.mapX, s.mapY - a_now.mapY, s.mapZ - a_now.mapZ) >= SPOT_MOVE;
		return health || s.level != a_now.level || s.flags != a_now.flags || s.location != a_now.location || s.mapWorld != a_now.mapWorld || moved;
	}

	// Health in percent from the actor's value and its whole (the permanent value and what is added to it for now): 0 to
	// 100, rounded down but never 0 while there is any left (0 is dead).
	[[nodiscard]] inline std::uint8_t HealthPercent(float a_current, float a_whole)
	{
		if (!std::isfinite(a_current) || !std::isfinite(a_whole) || a_whole <= 0.0f) {
			return 100;
		}
		if (a_current <= 0.0f) {
			return 0;
		}
		const auto pct = static_cast<int>(std::floor(a_current / a_whole * 100.0f));
		return static_cast<std::uint8_t>(std::clamp(pct, 1, 100));
	}

	// The way in on the map, as our game keeps it: the last place our player stood outside, kept while they are inside
	// (they walked in near there) and dropped when the game loads (a save may be anywhere).
	class WayIn
	{
	public:
		void Outside(std::uint32_t a_world, float a_x, float a_y, float a_z)
		{
			if (a_world != 0 && Protocol::InWorld(a_x) && Protocol::InWorld(a_y) && Protocol::InWorld(a_z)) {
				last = Kept{ a_world, a_x, a_y, a_z };
			}
		}
		void Forget() { last.reset(); }

		// Inside: the status's map spot (none when nothing is kept; the game looks for a door out then, a_door).
		void Fill(Protocol::PlayerStatus& a_status, const std::optional<std::pair<std::uint32_t, Point>>& a_door = std::nullopt, float a_doorZ = 0.0f) const
		{
			a_status.flags |= Protocol::kStatusInside;
			if (last) {
				a_status.mapWorld = last->world;
				a_status.mapX = last->x;
				a_status.mapY = last->y;
				a_status.mapZ = last->z;
			} else if (a_door && a_door->first != 0) {
				a_status.mapWorld = a_door->first;
				a_status.mapX = a_door->second.x;
				a_status.mapY = a_door->second.y;
				a_status.mapZ = a_doorZ;
			}
		}
		[[nodiscard]] bool Known() const { return last.has_value(); }

	private:
		struct Kept
		{
			std::uint32_t world;
			float         x, y, z;
		};
		std::optional<Kept> last;
	};
}
