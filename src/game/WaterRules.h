#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

// Players and NPCs in water (docs/DESIGN.md, "Players": "In water"): when a swimmer counts as under water, where the
// rig finds water deep enough to swim in, and what our own player's graph was told as it went into or out of the water
// (the names the rig reads to learn which events the game's own swimming sends). The game's side is src/game/Water.cpp,
// Gait.h (what a stand-in or copy is shown doing) and RemotePlayers/NpcSync. No game here: tests/WaterTests.cpp.
namespace WaterRules
{
	using Clock = std::chrono::steady_clock;

	// ---- under water ----

	// The share of an actor's height under water (Actor::GetSubmergedLevel, 0 to 1) from which its head is under, when
	// the engine's own flag for it (Actor::BOOL_FLAGS::kUnderwater) does not say so.
	inline constexpr float SUBMERGED_UNDER = 0.9f;

	// A swimmer is under water when the engine says so, or when this much of it is.
	[[nodiscard]] inline bool Under(bool a_swimming, bool a_engineUnderwater, float a_submerged)
	{
		return a_swimming && (a_engineUnderwater || (std::isfinite(a_submerged) && a_submerged >= SUBMERGED_UNDER));
	}

	// ---- the body as drawn (the rig's reading of a dive) ----

	// How far a body's line from its pelvis to its head rises, in degrees: about 90 standing, near 0 lying level (a
	// swimmer at the surface), below 0 with its head lower than its hips (diving). Read from the actor's 3D, so it says
	// what the engine drew, not what the plugin asked for. None when the two points are one or not numbers.
	[[nodiscard]] inline std::optional<float> BodyRise(float a_pelvisX, float a_pelvisY, float a_pelvisZ, float a_headX, float a_headY, float a_headZ)
	{
		const float dx = a_headX - a_pelvisX;
		const float dy = a_headY - a_pelvisY;
		const float dz = a_headZ - a_pelvisZ;
		const float level = std::hypot(dx, dy);
		if (!std::isfinite(level) || !std::isfinite(dz) || (level < 1e-3f && std::abs(dz) < 1e-3f)) {
			return std::nullopt;
		}
		return std::atan2(dz, level) * 180.0f / 3.14159265358979f;
	}

	// ---- the engine's swim, for an actor whose own update does not run (a stand-in, an NPC copy) ----

	// Actor::Update (vtable slot 0xAD; SE +5D6FB0, ID 36357; AE +67A7E0, ID 37348) is where the engine finds the water
	// and swims an actor, and a stand-in or a copy never runs it (UpdateNoAI). Its water step, read in both (AE
	// +67AE40..+67B720; the branch for an actor that does not walk on water):
	//   submerged = GetSubmergedLevel (SE +5E1510, ID 36452; AE +685C30, ID 37448: (water height - z) / height, at most 1)
	//   at least SWIM_IN: not swimming, SetSwimming(true) (SE +6083F0, ID 36921; AE +6AE890, ID 37946) and the character
	//     controller's wanted state (+0x21C) 5, its fall start (+0x240) 0; swimming and on the ground (state 0): 5 again.
	//   less: neither swimming nor in the swim state, nothing; on support (controller flag 0x100) or in the air (state 2),
	//     SetSwimming(false), and when that held and it is not in the air, the wanted state 0; else below SWIM_DRY, 2.
	// SetSwimming sets or clears the actor state's swimming bit (actorState1 bit 0x400) and, only when it changed,
	// performs the swim start or stop action (a TESActionData processed as Actor::PerformAction does: its idles pick
	// the graph's own SwimStart). So the bit must be the engine's alone: written by hand, the call finds no change and
	// no action runs (F4Multiplayer's same bug, its DESIGN "Swimming").
	// SE's thresholds read from SkyrimSE.exe 1.5.97 (+15FF0E0 0.70, +152FB58 0.01), the same constants AE reads.
	inline constexpr float SWIM_IN = 0.70f;
	inline constexpr float SWIM_DRY = 0.01f;
	inline constexpr std::int32_t STATE_ON_GROUND = 0;
	inline constexpr std::int32_t STATE_IN_AIR = 2;
	inline constexpr std::int32_t STATE_SWIM = 5;
	inline constexpr std::uint32_t FLAG_SUPPORT = 0x100;  // bhkCharacterController flags (+0x218): on something to stand on

	// Near SWIM_IN its owner's word decides, not the water here. Its owner's game has judged the same line with the same
	// numbers, and a copy's depth is not quite its owner's, so judged again here it said the other at the water's edge, and
	// back (seen in a game: up to 7 starts and stops at one crossing). The two margins, in units so that a short body and a
	// tall one have the same, each on either side of the line:
	//   SWIM_NEAR    how far a walking copy's height is off its owner's while it keeps up: its path's velocity is read
	//                over 50 ms (StateBuffer::PATH_SPAN), so as its owner starts, stops or turns at a run (370 u/s) it is
	//                half of that off, 9.3, and on a 45 degree bank as much in height
	//   SWIM_RIPPLE  how far one frame may take it from there and the next one back: 7.6 the most recorded. What it last
	//                was holds that much further, so a frame alone changes nothing
	// Past both, the water decides as it does for the engine (a copy off its owner's path, an owner whose size differs).
	// Not in them: its owner's word is up to a state (50 ms) ahead of where it is drawn. That only makes a change late, by
	// the time its body takes to get there, and never makes it twice.
	inline constexpr float SWIM_NEAR = 10.0f;
	inline constexpr float SWIM_RIPPLE = 10.0f;
	inline constexpr float SWIM_HEIGHT = 128.0f;     // a body whose height can't be read
	inline constexpr float SWIM_MARGIN_MAX = 0.25f;  // both, as a share of a small body: all of it under is always a swim

	enum class SwimAsk : std::uint8_t
	{
		kNothing,
		kStart,  // SetSwimming(true)
		kStop,   // SetSwimming(false)
	};

	struct SwimStep
	{
		SwimAsk      ask = SwimAsk::kNothing;
		std::int32_t want = -1;           // the controller's wanted state to set (-1: left as it is); for kStop, only when the call held
		bool         fallReset = false;   // the controller's fall start set to 0
	};

	// One update's swim for an actor placed where its owner has it, as Actor::Update's water step would decide it:
	// a_submerged its GetSubmergedLevel here (not a number: none, nothing done); a_swimming its actor state's swimming
	// bit (the engine's, as SetSwimming last left it); a_current its controller's state; a_support its controller's
	// support flag; a_ownerSwims its owner's word, which moves the line to its far side (SWIM_NEAR); a_height its body's,
	// units. One more way out than the engine's: its owner no longer swims (a placed actor's controller may never find
	// support or the air on its own), still only under its line.
	[[nodiscard]] inline SwimStep SwimFor(float a_submerged, bool a_swimming, std::int32_t a_current, bool a_support, bool a_ownerSwims, float a_height)
	{
		if (!std::isfinite(a_submerged)) {
			return {};
		}
		const float height = std::isfinite(a_height) && a_height > 1.0f ? a_height : SWIM_HEIGHT;
		const float share = (std::min)(1.0f / height, SWIM_MARGIN_MAX / (SWIM_NEAR + SWIM_RIPPLE));
		const float line = SWIM_IN + (a_ownerSwims ? -SWIM_NEAR : SWIM_NEAR) * share;
		// The ripple's side: a swimmer its owner calls one is let sink no further than it, a walker rise no further.
		const float start = a_ownerSwims ? line : line + SWIM_RIPPLE * share;
		const float stop = a_ownerSwims ? line - SWIM_RIPPLE * share : line;
		if (a_submerged >= (a_swimming ? stop : start)) {
			if (!a_swimming) {
				return { SwimAsk::kStart, STATE_SWIM, true };
			}
			return a_current == STATE_ON_GROUND ? SwimStep{ SwimAsk::kNothing, STATE_SWIM, true } : SwimStep{};
		}
		if (!a_swimming && a_current != STATE_SWIM) {
			return {};
		}
		if (a_support || a_current == STATE_IN_AIR || !a_ownerSwims) {
			return { SwimAsk::kStop, a_current != STATE_IN_AIR ? STATE_ON_GROUND : -1, false };
		}
		if (a_submerged < SWIM_DRY) {
			return { SwimAsk::kNothing, STATE_IN_AIR, false };
		}
		return {};
	}

	// What a placed actor's graph has been told of its swim. SetSwimming (+6AE890) changes the bit first and performs the
	// swim action only on a change, so an action that is not performed is never asked again by it: the bit says one thing
	// and the graph shows another for good. The graph's own side is kept here, and while the two part the action is due
	// again. The action reads the bit as it is then (its idles' condition is IsSwimming), so what is asked late is
	// always today's: an actor out of the water again is never sent into a swim.
	inline constexpr auto        SWIM_AGAIN = std::chrono::milliseconds{ 250 };
	inline constexpr std::size_t SWIM_AGAIN_SOON = 20;  // times that often; from then on every SWIM_AGAIN_LATE
	inline constexpr auto        SWIM_AGAIN_LATE = std::chrono::seconds{ 5 };

	// What came of asking the swim action. An action is a tree of idles in the game's data: the engine takes the first
	// whose conditions hold, children before their siblings, and sends its event (+3B78D0; SE +358150, ID 24067). The
	// cow's tree has its stop, which has no condition, before its start: a cow's graph is only ever told to stop
	// swimming, in the base game too (seen refused in both of a two-PC run's games). Many creatures (a chicken, a goat,
	// a giant) have no tree. In every other tree the start asks IsSwimming and comes first, so whichever is picked,
	// swimming was asked about on the way to it. Picked without that, it is picked for a swimmer and a walker alike:
	// that creature is given no swim by its data, and nothing is owed.
	enum class SwimAnswer : std::uint8_t
	{
		kTaken,
		kRefused,  // the graph turned it away, or none of its idles held just then: owed again
		kNoSwim,   // the game's data has no swim start for it, so no stop either
	};

	// a_listed: the data has idles under the action for its behaviour file; a_picked: one was found; a_asksSwim: it, one
	// above it, or one tried before it asks IsSwimming.
	[[nodiscard]] inline SwimAnswer SwimAnswerFor(bool a_taken, bool a_listed, bool a_picked, bool a_asksSwim)
	{
		if (a_taken) {
			return SwimAnswer::kTaken;
		}
		return !a_listed || (a_picked && !a_asksSwim) ? SwimAnswer::kNoSwim : SwimAnswer::kRefused;
	}

	class SwimTold
	{
	public:
		// Each update, before anything is asked. A graph that is new to an actor we moved already (its 3D loaded again) has
		// heard of no swim; one we meet for the first time shows what its engine's bit says (an NPC that swam on its own).
		void See(std::uint32_t a_actor, const void* a_graph, bool a_swimming)
		{
			if (a_actor != actor) {
				*this = {};
				actor = a_actor;
				shown = a_swimming;
			} else if (a_graph != graph) {
				shown = false;
				tries = 0;
			}
			graph = a_graph;
		}

		[[nodiscard]] bool Due(bool a_swimming, Clock::time_point a_now) const
		{
			return shown != a_swimming && (tries == 0 || a_now - askedAt >= (tries < SWIM_AGAIN_SOON ? Clock::duration{ SWIM_AGAIN } : Clock::duration{ SWIM_AGAIN_LATE }));
		}

		// The action was asked with the bit at a_swimming.
		void Asked(bool a_swimming, SwimAnswer a_answer, Clock::time_point a_now)
		{
			askedAt = a_now;
			shown = a_answer != SwimAnswer::kRefused ? a_swimming : shown;
			tries = shown == a_swimming ? 0 : tries + 1;
		}

		[[nodiscard]] bool Shown() const { return shown; }

	private:
		std::uint32_t     actor = 0;
		const void*       graph = nullptr;
		bool              shown = false;
		std::size_t       tries = 0;  // refused in a row
		Clock::time_point askedAt{};
	};

	// ---- water to swim in (the rig's `swim find`) ----

	// Water this many units deeper than the land under it is deep enough to swim in (an actor is about 128 tall and
	// swims once most of it is under).
	inline constexpr float SWIM_DEPTH = 160.0f;
	// The grid the land is read on, and the farthest a search looks.
	inline constexpr float GRID = 128.0f;
	inline constexpr float MAX_RADIUS = 8192.0f;
	// A spot is deep enough all round, not only where it is: the water is SWIM_DEPTH deep at eight points this far from
	// it too. A walker that stops a little short of it, on the shore's side, still stops in water it swims in (a gentle
	// shore's edge of deep water is only wading water a step nearer).
	inline constexpr float SPOT_AROUND = 192.0f;

	struct Spot
	{
		float       x = 0.0f, y = 0.0f;
		float       depth = 0.0f;     // water above the land there
		float       distance = 0.0f;  // from where the search began
		std::size_t looked = 0;       // points read
	};

	// The depth of water at a point (its height less the land's), none where it can't be read (no land loaded there,
	// or no water).
	using DepthAt = std::function<std::optional<float>(float a_x, float a_y)>;

	// The nearest point within a_radius of (a_x, a_y), on a grid of GRID, where the water is at least SWIM_DEPTH deep,
	// there and at the eight points SPOT_AROUND round it; none when there is no such point. The answer carries how many
	// grid points were tried, found or not (the points round one are not counted).
	[[nodiscard]] inline std::optional<Spot> FindSpot(float a_x, float a_y, float a_radius, const DepthAt& a_depthAt, std::size_t* a_looked = nullptr)
	{
		const float radius = std::clamp(std::isfinite(a_radius) ? a_radius : 0.0f, 0.0f, MAX_RADIUS);
		const int   steps = static_cast<int>(radius / GRID);
		std::optional<Spot> best;
		std::size_t         looked = 0;
		for (int i = -steps; i <= steps; ++i) {
			for (int j = -steps; j <= steps; ++j) {
				const float dx = static_cast<float>(i) * GRID;
				const float dy = static_cast<float>(j) * GRID;
				const float distance = std::hypot(dx, dy);
				if (distance > radius || (best && distance >= best->distance)) {
					continue;
				}
				++looked;
				const auto deep = [&](float a_px, float a_py) {
					const auto depth = a_depthAt(a_px, a_py);
					return depth && std::isfinite(*depth) && *depth >= SWIM_DEPTH ? depth : std::nullopt;
				};
				const float x = a_x + dx;
				const float y = a_y + dy;
				const auto  depth = deep(x, y);
				if (!depth) {
					continue;
				}
				constexpr float SIDE = SPOT_AROUND;
				constexpr float SLANT = SPOT_AROUND * 0.70710678f;
				constexpr float AROUND_X[] = { SIDE, -SIDE, 0.0f, 0.0f, SLANT, SLANT, -SLANT, -SLANT };
				constexpr float AROUND_Y[] = { 0.0f, 0.0f, SIDE, -SIDE, SLANT, -SLANT, SLANT, -SLANT };
				bool all = true;
				for (std::size_t k = 0; k < std::size(AROUND_X) && all; ++k) {
					all = deep(x + AROUND_X[k], y + AROUND_Y[k]).has_value();
				}
				if (all) {
					best = Spot{ .x = x, .y = y, .depth = *depth, .distance = distance };
				}
			}
		}
		if (a_looked) {
			*a_looked = looked;
		}
		if (best) {
			best->looked = looked;
		}
		return best;
	}

	// ---- what our player's graph was told around the water (the rig's probe) ----

	// The last events our player's graph took, each with when (PlayerActions' hook, whether in a session or not).
	class Recent
	{
	public:
		static constexpr std::size_t MAX = 64;

		void Push(std::string a_event, Clock::time_point a_at)
		{
			events.push_back({ std::move(a_event), a_at });
			while (events.size() > MAX) {
				events.pop_front();
			}
		}

		// The names taken within a_window of a_at, each once, in the order first heard.
		[[nodiscard]] std::vector<std::string> Near(Clock::time_point a_at, Clock::duration a_window) const
		{
			std::vector<std::string> out;
			for (const auto& entry : events) {
				const auto apart = entry.at > a_at ? entry.at - a_at : a_at - entry.at;
				if (apart <= a_window && std::ranges::find(out, entry.event) == out.end()) {
					out.push_back(entry.event);
				}
			}
			return out;
		}

		[[nodiscard]] std::size_t Size() const { return events.size(); }

	private:
		struct Entry
		{
			std::string       event;
			Clock::time_point at;
		};
		std::deque<Entry> events;
	};

	// How long either side of a change into or out of the water the events heard are said (dev `swim`).
	inline constexpr auto AROUND = std::chrono::milliseconds(1500);

	// Our player's swimming and being under water, read each tick: how often each changed, and when it last went each
	// way. The first read after Forget (or ever) is where it is, not a change.
	class Watch
	{
	public:
		// Returns true when either changed.
		bool Feed(bool a_swimming, bool a_under, Clock::time_point a_now)
		{
			bool changed = false;
			if (known && a_swimming != swimming) {
				++(a_swimming ? entered : left);
				(a_swimming ? enteredAt : leftAt) = a_now;
				changed = true;
			}
			if (known && a_under != under) {
				++(a_under ? dived : surfaced);
				(a_under ? divedAt : surfacedAt) = a_now;
				changed = true;
			}
			swimming = a_swimming;
			under = a_under;
			known = true;
			return changed;
		}

		// Out of the world (a load, the main menu): what comes next is not a change.
		void Forget() { known = false; }

		bool                             known = false;
		bool                             swimming = false;
		bool                             under = false;
		std::uint64_t                    entered = 0, left = 0, dived = 0, surfaced = 0;
		std::optional<Clock::time_point> enteredAt, leftAt, divedAt, surfacedAt;
	};
}
