#pragma once

#include "DevLine.h"
#include "Protocol.h"
#include "game/PingGestures.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// Pings and shared waypoints (docs/DESIGN.md, "Pings and shared waypoints") with no game in them: what the crosshair is
// on, when the key counts (what its taps mean is PingGestures.h), how long a ping is up and whose is shown, how a mark goes with what was pinged, and when our
// own waypoint is said. The game's side is src/game/Pings.cpp, the drawing src/game/FriendMarkers.cpp;
// tests/PingTests.cpp. The choice of the target is F4Multiplayer's (src/game/PingRules.h).
namespace PingRules
{
	using namespace std::chrono_literals;
	using Clock = std::chrono::steady_clock;

	// How long a ping is up. A player's next ping replaces their last one.
	inline constexpr auto LIFETIME = 10s;
	// The least time between two of our pings: what the server passes on for good (Protocol::PING_PER_SECOND), so one our
	// player sees is one the others get.
	inline constexpr auto MIN_GAP = 1s;
	static_assert(std::chrono::duration<double>(MIN_GAP).count() * Protocol::PING_PER_SECOND >= 1.0, "the server must pass on every ping a game sends");
	// How far the crosshair reaches (about 470 feet): past it there is no ping, rather than one in a wrong place.
	inline constexpr float REACH = 10000.0f;
	// The ray starts past our own body, which a camera behind it looks through.
	inline constexpr float OWN_BODY = 32.0f;
	// The crosshair counts as on somebody within this angle of their middle, however small or far they are.
	inline constexpr float MIN_ANGLE_DEGREES = 2.0f;
	// Somebody this far past the surface the ray met is behind it (it often meets them a little short of their middle).
	inline constexpr float BEHIND_SLACK = 60.0f;
	// A mark goes with what was pinged while that is no further than this from where the mark is: a reference that stands
	// somewhere else in this game (or is moved away) leaves the mark where it was pinged.
	inline constexpr float FOLLOW_STEP = 1024.0f;

	// ---- the key ----------------------------------------------------------------------------------------------------

	struct Moment
	{
		bool inWorld = false;
		bool paused = false;     // a menu that stops the game (the map, the inventory, the console)
		bool textField = false;  // something is being typed
		bool ownMenu = false;    // the mod's own menu, which waits for keys and takes text without stopping the game
		bool modal = false;      // a question box
		bool loading = false;
		bool gameplay = false;   // the keys are the player's: no conversation, crafting station or lock has them
	};

	// Whether the ping key means a ping: in the world, the game's keys the player's (as the text chat's key).
	[[nodiscard]] constexpr bool KeyCounts(const Moment& a_now)
	{
		return a_now.inWorld && !a_now.paused && !a_now.textField && !a_now.ownMenu && !a_now.modal && !a_now.loading && a_now.gameplay;
	}

	// Our own pings, by the shared rules: one per MIN_GAP, a touch sooner makes none.
	inline constexpr PingGestures::Rules OWN{ LIFETIME, MIN_GAP };

	// What the game's event of the ping key says. It sends one as the key goes down, one each frame while it is down, with
	// how long it has been (the frames' times added up), and one as it goes up, with the same number as the frame before.
	struct Stroke
	{
		enum class What : std::uint8_t
		{
			kDown,
			kStill,
			kUp,
			kLost,  // the window is not in front: the key belongs to another program, and its release may never come
		};
		What              what = What::kDown;
		Clock::time_point at{};
		Clock::duration   held{};
		bool operator==(const Stroke&) const = default;
	};

	// A key let go before the next frame has 0 s in its last event, as in its first: only the value tells them apart.
	[[nodiscard]] inline Stroke StrokeOf(bool a_pressed, float a_held, bool a_inFront, Clock::time_point a_at)
	{
		using What = Stroke::What;
		const auto held = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(std::isfinite(a_held) ? std::clamp(a_held, 0.0f, 3600.0f) : 0.0f));
		return { !a_inFront ? What::kLost : !a_pressed ? What::kUp : a_held > 0.0f ? What::kStill : What::kDown, a_at, held };
	}

	[[nodiscard]] inline std::optional<PingGestures::Touch> Feel(PingGestures::Key& a_key, const Stroke& a_stroke)
	{
		switch (a_stroke.what) {
		case Stroke::What::kDown:
			return a_key.Down(a_stroke.at);
		case Stroke::What::kStill:
			return a_key.Held(a_stroke.at);
		case Stroke::What::kUp:
			return a_key.Up(a_stroke.at, a_stroke.held);
		default:
			a_key.Cancel();
			return std::nullopt;
		}
	}

	// What a stroke is to the wheel (PingWheel.h). The hold that was "going here" opens it, with that chosen, and letting go
	// says what is chosen: so a hold says what it always did. a_touch: what the stroke came to by itself (Feel).
	enum class WheelStep : std::uint8_t
	{
		kNothing,
		kTouch,    // no matter of the wheel's: the touch counts as it is
		kOpen,
		kSay,      // let go: what is chosen
		kCallOff,  // nothing is said
	};
	// a_may: the wheel can be up now. Where it cannot, or the key was let go before a frame could say that it was held, a
	// hold is "going here" at once.
	[[nodiscard]] constexpr WheelStep StepOf(bool a_open, bool a_may, const Stroke& a_stroke, const std::optional<PingGestures::Touch>& a_touch)
	{
		using What = Stroke::What;
		if (a_open) {  // down again without a release: that was never seen
			return a_stroke.what == What::kUp ? WheelStep::kSay : a_stroke.what == What::kStill ? WheelStep::kNothing : WheelStep::kCallOff;
		}
		if (!a_touch) {
			return WheelStep::kNothing;
		}
		return a_may && a_stroke.what == What::kStill && a_touch->meaning == PingGestures::Meaning::kGoing ? WheelStep::kOpen : WheelStep::kTouch;
	}

	// Held, the key says so each frame: with no word of it for this long, the wheel closes and nothing is said.
	inline constexpr auto KEY_SILENT = 500ms;
	[[nodiscard]] constexpr bool KeyIsSilent(Clock::time_point a_heard, Clock::time_point a_now) { return a_now - a_heard >= KEY_SILENT; }

	// The word (Protocol::PingWord) that says a meaning; none for a plain ping, which needs no word.
	[[nodiscard]] constexpr std::optional<std::uint8_t> WordOf(PingGestures::Meaning a_meaning)
	{
		return a_meaning == PingGestures::Meaning::kLook ? std::nullopt : std::optional{ static_cast<std::uint8_t>(a_meaning) };
	}

	// ---- what the crosshair is on -----------------------------------------------------------------------------------

	struct Vec
	{
		float x = 0, y = 0, z = 0;
		bool operator==(const Vec&) const = default;
	};

	[[nodiscard]] inline bool IsFinite(const Vec& a_v)
	{
		return std::isfinite(a_v.x) && std::isfinite(a_v.y) && std::isfinite(a_v.z);
	}

	// From the camera, along a unit direction.
	struct Ray
	{
		Vec from;
		Vec direction;
	};

	[[nodiscard]] inline Vec Along(const Ray& a_ray, float a_distance)
	{
		return { a_ray.from.x + a_ray.direction.x * a_distance, a_ray.from.y + a_ray.direction.y * a_distance, a_ray.from.z + a_ray.direction.z * a_distance };
	}

	// How far along the ray a point's nearest spot on it is (below 0: behind the camera).
	[[nodiscard]] inline float DistanceAlong(const Ray& a_ray, const Vec& a_point)
	{
		return (a_point.x - a_ray.from.x) * a_ray.direction.x + (a_point.y - a_ray.from.y) * a_ray.direction.y + (a_point.z - a_ray.from.z) * a_ray.direction.z;
	}

	// Where along the ray the look for a surface begins: past our own body, in either camera.
	[[nodiscard]] inline float StartAlong(const Ray& a_ray, const Vec& a_ourBody)
	{
		const float along = DistanceAlong(a_ray, a_ourBody);
		return (std::isfinite(along) ? (std::max)(along, 0.0f) : 0.0f) + OWN_BODY;
	}

	// Where along the ray the water's surface is met, from a_from to a_to, from above it or from under it: no ray of the
	// engine's stops there, and a ping at a lake is on the lake, not on its bed. a_heightAt: the water's height at a point,
	// if it has any there. Each cell and each placed water has its own, so it is asked every WATER_STEP on the way, and a
	// crossing counts only where the water has that height.
	inline constexpr float WATER_STEP = 512.0f;
	template <class F>
	[[nodiscard]] std::optional<float> WaterAlong(const Ray& a_ray, float a_from, float a_to, F a_heightAt)
	{
		std::optional<float> nearest;
		const auto look = [&](float a_at) {
			const std::optional<float> height = a_heightAt(Along(a_ray, a_at));
			const float                met = height ? (*height - a_ray.from.z) / a_ray.direction.z : -1.0f;
			if (!std::isfinite(met) || met < a_from || met > a_to || (nearest && *nearest <= met)) {
				return;
			}
			const std::optional<float> there = a_heightAt(Along(a_ray, met));
			if (there && std::fabs(*there - *height) < 1.0f) {
				nearest = met;
			}
		};
		for (float at = a_from; at < a_to; at += WATER_STEP) {
			look(at);
		}
		look(a_to);
		return nearest;
	}

	// The nearer of the surface and the water; none with neither.
	[[nodiscard]] inline std::optional<float> Nearer(std::optional<float> a_surface, std::optional<float> a_water)
	{
		return a_surface && a_water ? std::optional{ (std::min)(*a_surface, *a_water) } : a_surface ? a_surface : a_water;
	}

	// Somebody the crosshair may be on: their middle and their size.
	struct Candidate
	{
		Vec   middle;
		float radius = 45.0f;
	};

	// Which candidate the crosshair is on (its index), if any. a_from: where along the ray looking begins (StartAlong);
	// a_surface: how far along it the world was met, if it was. One counts when it is past a_from, within REACH, not behind
	// that surface, and the ray passes within its radius of its middle, or within MIN_ANGLE_DEGREES of it for one that small
	// or far. Of those, the one the ray passes nearest the middle of (for its size) wins; at a tie the nearer.
	[[nodiscard]] inline std::optional<std::size_t> ChooseTarget(const Ray& a_ray, float a_from, std::optional<float> a_surface, std::span<const Candidate> a_candidates)
	{
		const float                minTan = std::tan(MIN_ANGLE_DEGREES * 3.14159265f / 180.0f);
		std::optional<std::size_t> best;
		float                      bestScore = 0.0f;
		float                      bestAlong = 0.0f;
		for (std::size_t i = 0; i < a_candidates.size(); ++i) {
			const auto& c = a_candidates[i];
			if (!IsFinite(c.middle) || !std::isfinite(c.radius) || c.radius <= 0.0f) {
				continue;
			}
			const float along = DistanceAlong(a_ray, c.middle);
			if (along < a_from || along > REACH || (a_surface && along - c.radius > *a_surface + BEHIND_SLACK)) {
				continue;
			}
			const auto  on = Along(a_ray, along);
			const float miss = std::hypot(c.middle.x - on.x, c.middle.y - on.y, c.middle.z - on.z);
			const float allowed = (std::max)(c.radius, along * minTan);
			if (miss > allowed) {
				continue;
			}
			const float score = miss / allowed;
			if (!best || score < bestScore - 0.01f || (std::fabs(score - bestScore) <= 0.01f && along < bestAlong)) {
				best = i;
				bestScore = score;
				bestAlong = along;
			}
		}
		return best;
	}

	// Whether the crosshair is on a mark at a_mark, by the same measure as for somebody (a_radius: the size of what it is on).
	[[nodiscard]] inline bool IsOn(const Ray& a_ray, const Vec& a_mark, float a_radius)
	{
		const Candidate mark{ a_mark, a_radius };
		return ChooseTarget(a_ray, OWN_BODY, std::nullopt, { &mark, 1 }).has_value();
	}

	// A ping as another game may read it: a reference made as the game runs (FF......) and the player's own (14) name
	// something else in every game, so a ping at one is a ping at the spot it is at.
	[[nodiscard]] inline Protocol::Ping ForOthers(Protocol::Ping a_ping)
	{
		constexpr std::uint32_t PLAYER_REFERENCE = 0x14;
		if (a_ping.kind == Protocol::PingKind::kThing && ((a_ping.target >> 24) == 0xFF || a_ping.target == PLAYER_REFERENCE)) {
			a_ping.kind = Protocol::PingKind::kSpot;
			a_ping.target = 0;
		}
		return a_ping;
	}

	// ---- the pings up -----------------------------------------------------------------------------------------------

	// Moves a ping's mark to where what it names is now (a_cell inside, a_worldspace outside), when that is the same thing
	// going on from where the mark is: the same space, at most FOLLOW_STEP away. Otherwise the mark stays.
	inline bool Follow(Protocol::Ping& a_mark, std::uint32_t a_cell, std::uint32_t a_worldspace, const Vec& a_at)
	{
		const bool sameSpace = a_mark.cell == a_cell && a_mark.worldspace == a_worldspace;
		if (!sameSpace || !IsFinite(a_at) || !(std::hypot(a_at.x - a_mark.x, a_at.y - a_mark.y, a_at.z - a_mark.z) <= FOLLOW_STEP)) {
			return false;
		}
		a_mark.x = a_at.x;
		a_mark.y = a_at.y;
		a_mark.z = a_at.z;
		return true;
	}

	// The pings up, one a player, each gone after LIFETIME.
	class Board
	{
	public:
		struct Mark
		{
			Protocol::Ping    ping;
			Clock::time_point until{};
			PingGestures::Meaning meaning = PingGestures::Meaning::kLook;
			std::vector<std::uint32_t> coming;  // who is on their way to it, in the order they said so
		};

		void Add(const Protocol::Ping& a_ping, Clock::time_point a_now, PingGestures::Meaning a_meaning = PingGestures::Meaning::kLook)
		{
			marks[a_ping.playerId] = { a_ping, a_now + LIFETIME, a_meaning };
		}
		// What a player says of their last ping (Protocol::PingWord). One that is up no more has nothing to be said of.
		// With about it is an answer to that player's ping: one for each player and ping, it does not keep the ping up longer.
		// Whether it was news.
		bool Hear(const Protocol::PingWord& a_word, Clock::time_point a_now)
		{
			if (a_word.about != 0) {
				const auto to = marks.find(a_word.about);
				if (to == marks.end() || to->second.until <= a_now || a_word.playerId == a_word.about || Answered(a_word.playerId, a_word.about)) {
					return false;
				}
				to->second.coming.push_back(a_word.playerId);
				return true;
			}
			const auto it = marks.find(a_word.playerId);
			if (it == marks.end() || it->second.until <= a_now) {
				return false;
			}
			if (a_word.word == Protocol::PingWord::kGone) {
				marks.erase(it);
			} else {
				it->second.meaning = PingGestures::MeaningOf(a_word.word);
			}
			return true;
		}
		void Expire(Clock::time_point a_now)
		{
			std::erase_if(marks, [&](const auto& a_entry) { return a_entry.second.until <= a_now; });
		}
		// Whether a player is on their way to another's ping.
		[[nodiscard]] bool Answered(std::uint32_t a_playerId, std::uint32_t a_pinger) const
		{
			const auto it = marks.find(a_pinger);
			return it != marks.end() && std::ranges::find(it->second.coming, a_playerId) != it->second.coming.end();
		}
		// Whether a tap on that mark answers it: a friend's, with no answer of ours yet. On one we answered a tap is a ping.
		[[nodiscard]] bool MayAnswer(std::uint32_t a_us, std::uint32_t a_pinger) const { return a_pinger != a_us && marks.contains(a_pinger) && !Answered(a_us, a_pinger); }
		// The friend's ping the wheel answers when the crosshair is on none: the newest that is up and has no answer of ours.
		[[nodiscard]] std::optional<std::uint32_t> ToAnswer(std::uint32_t a_us, Clock::time_point a_now) const
		{
			std::optional<std::uint32_t> newest;
			for (const auto& [player, mark] : marks) {
				if (MayAnswer(a_us, player) && a_now < mark.until && (!newest || mark.until > marks.at(*newest).until)) {
					newest = player;
				}
			}
			return newest;
		}
		// A player left: their ping goes with them, and so does what they answered.
		void Forget(std::uint32_t a_playerId)
		{
			marks.erase(a_playerId);
			for (auto& [player, mark] : marks) {
				std::erase(mark.coming, a_playerId);
			}
		}
		void                                         Clear() { marks.clear(); }
		[[nodiscard]] std::map<std::uint32_t, Mark>& Marks() { return marks; }

	private:
		std::map<std::uint32_t, Mark> marks;
	};

	// Whether a ping of a_owner is shown to us (a_us): our own always, a friend's when our player wants to see them.
	[[nodiscard]] constexpr bool ShowsPing(std::uint32_t a_owner, std::uint32_t a_us, bool a_wanted)
	{
		return a_owner == a_us || a_wanted;
	}

	// ---- waypoints --------------------------------------------------------------------------------------------------

	// The friends' waypoints, the newest of each. Ours is never in it: the game has that one itself.
	class Waypoints
	{
	public:
		void Hear(const Protocol::Waypoint& a_point, std::uint32_t a_us)
		{
			if (a_point.playerId == a_us) {
				return;
			}
			if (a_point.worldspace == 0) {
				points.erase(a_point.playerId);
			} else {
				points[a_point.playerId] = a_point;
			}
		}
		void                                                             Forget(std::uint32_t a_playerId) { points.erase(a_playerId); }
		void                                                             Clear() { points.clear(); }
		[[nodiscard]] const std::map<std::uint32_t, Protocol::Waypoint>& All() const { return points; }

	private:
		std::map<std::uint32_t, Protocol::Waypoint> points;
	};

	// Whether what the player's own marker handle names is the marker the game made for it: placed from the static
	// XMarkerHeading (00000034), with no map marker data. So a handle read wrong in some game version is no waypoint.
	[[nodiscard]] constexpr bool IsOurMarker(std::uint32_t a_base)
	{
		return a_base == 0x34;
	}

	// ---- the developer command (`pings`) ----------------------------------------------------------------------------

	enum class Ask : std::uint8_t
	{
		kReport,
		kPress,   // the key: `taps`, or a hold with none
		kMark,    // our own marker placed, or moved, to `at`
		kUnmark,  // and taken off
	};
	struct Command
	{
		Ask  ask = Ask::kReport;
		Vec  at;
		int  taps = 0;
		bool operator==(const Command&) const = default;
	};

	// What the command's arguments ask for; none for anything else, a number that is no place in a world included.
	[[nodiscard]] inline std::optional<Command> ParseCommand(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty()) {
			return Command{};
		}
		if (words[0] == "press" && (words.size() == 1 || (words.size() == 2 && (words[1] == "twice" || words[1] == "hold")))) {
			return Command{ .ask = Ask::kPress, .taps = words.size() == 1 ? 1 : words[1] == "twice" ? 2 : 0 };
		}
		if (words.size() == 1 && words[0] == "unmark") {
			return Command{ .ask = Ask::kUnmark };
		}
		if (words.size() != 4 || words[0] != "mark") {
			return std::nullopt;
		}
		Command    out{ .ask = Ask::kMark };
		const auto number = [](std::string_view a_text, float& a_out) {
			const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), a_out);
			return error == std::errc{} && end == a_text.data() + a_text.size() && Protocol::InWorld(a_out);
		};
		if (!number(words[1], out.at.x) || !number(words[2], out.at.y) || !number(words[3], out.at.z)) {
			return std::nullopt;
		}
		return out;
	}

	// What the game's own functions for the marker need, as it is now.
	struct MarkMoment
	{
		bool inWorld = false;
		bool loading = false;
		bool cell = false;     // the player has a parent cell
		bool mapOpen = false;  // the map menu has the marker in its own hands
		bool place = false;    // the worldspace to put it in is there
		bool path = false;     // the player's path to it (playerMarkerPath), which taking it off goes through
	};

	// Why the marker can't be placed (kMark) or taken off (kUnmark) now; empty: it can.
	[[nodiscard]] constexpr std::string_view WhyNotMark(Ask a_ask, const MarkMoment& a_now)
	{
		if (!a_now.inWorld) {
			return "no game loaded";
		}
		if (a_now.loading) {
			return "a loading screen is up";
		}
		if (!a_now.cell) {
			return "the player is in no cell";
		}
		if (a_now.mapOpen) {
			return "the map is open";
		}
		if (a_ask == Ask::kMark && !a_now.place) {
			return "no worldspace to put it in";
		}
		if (a_ask == Ask::kUnmark && !a_now.path) {
			return "the player has no marker path";
		}
		return {};
	}

	// The worldspace a marker of ours is put in: the one the player is in, else (indoors) Tamriel; never an interior.
	[[nodiscard]] constexpr std::uint32_t MarkWorld(std::uint32_t a_world)
	{
		return a_world != 0 ? a_world : 0x3C;
	}

	// Our own waypoint, said when it is news to the session.
	class Ours
	{
	public:
		static constexpr auto  POLL_EVERY = 500ms;  // how often it is read
		static constexpr float MOVED = 1.0f;        // a marker this far from the last said has been put somewhere else

		// A new session: it has no waypoint of ours.
		void Started()
		{
			said = {};
			next = {};
		}
		// Whether it is time to read it.
		[[nodiscard]] bool Due(Clock::time_point a_now)
		{
			if (a_now < next) {
				return false;
			}
			next = a_now + POLL_EVERY;
			return true;
		}
		// What to send for our marker as it is now (worldspace 0: none): nothing when the session has it so. One that can't
		// be said (no place a game can hold) is none, and so is any while our player keeps theirs to themselves (a_shared
		// off, bShareWaypoint): switched off it is taken away for the others, switched on it is said again.
		[[nodiscard]] std::optional<Protocol::Waypoint> News(Protocol::Waypoint a_now, bool a_shared)
		{
			if (!a_shared || a_now.worldspace == 0 || !Protocol::WaypointHolds(a_now)) {
				a_now = {};
			}
			const bool same = a_now.worldspace == said.worldspace && std::hypot(a_now.x - said.x, a_now.y - said.y, a_now.z - said.z) < MOVED;
			if (same) {
				return std::nullopt;
			}
			said = a_now;
			return a_now;
		}
		[[nodiscard]] const Protocol::Waypoint& Said() const { return said; }

	private:
		Protocol::Waypoint said;
		Clock::time_point  next{};
	};
}
