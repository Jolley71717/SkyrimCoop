#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>

// The last safe spot (docs/DESIGN.md, "The whole group down"), the parts with no game in them: the way our player walked,
// and which place on it they start again from when the whole group is down. The game's side is src/game/SafeSpots.cpp.
//
// The way is kept as places STEP apart, in one interior or one worldspace: another one begins it anew. At each the game
// says whether our player stood there calmly, and what a ray along the step they had just taken met, and whether there was
// ground. When they are down the way is walked back, and the same rays are cast again. What did not stand in the way when
// they walked it and does now (a gate, bars, an invisible wall, a door that is locked now), or ground that is gone (a
// bridge drawn up), shut behind them: nothing beyond it is ever taken, so nobody is put outside a room they were shut in.
// A ledge they jumped off is no such thing: from above it they can go the same way again. A move that was no walk (a
// script's, a door's within the cell) is one: nothing says the way is there again.
namespace SafeSpot
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr float       STEP = 96.0f;          // between two places kept
	inline constexpr float       JUMP = 600.0f;         // further than this between two places kept was no walk (a look every LOOK_EVERY)
	inline constexpr auto        LOOK_EVERY = 100ms;
	inline constexpr std::size_t MOST = 400;            // places kept: some 38000 units of way
	inline constexpr float       AWAY = 3000.0f;        // from where they fell: the newest place this far is taken
	inline constexpr float       HOSTILE_NEAR = 1500.0f;  // somebody hostile within this: not a safe spot
	inline constexpr float       TRAP_NEAR = 250.0f;
	inline constexpr auto        AGAIN = 120s;          // a new start this soon after the last one is one more in a row
	inline constexpr int         IN_A_ROW = 3;          // ... and after this many there is none: the game's own death

	struct Point
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
		bool operator==(const Point&) const = default;
	};

	[[nodiscard]] inline float Between(const Point& a_a, const Point& a_b)
	{
		return std::hypot(a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z);
	}

	// Where the way is: an interior cell, or a worldspace.
	struct Place
	{
		std::uint32_t cell = 0;
		std::uint32_t world = 0;
		bool operator==(const Place&) const = default;
	};

	// What a ray along a step met.
	struct Met
	{
		enum What : std::uint8_t
		{
			kNothing,
			kThing,  // ref: the reference it belongs to, 0 for the land or what belongs to none
			kLater,  // the engine turned the ray away: ask again
			kFar,    // no ground is loaded there: the way back is not known any further
		};
		What          what = kNothing;
		std::uint32_t ref = 0;
		bool operator==(const Met&) const = default;
	};

	struct Sample
	{
		Point at;
		float heading = 0.0f;
		bool  calm = false;
		bool  jumped = false;  // no walk led here from the one before
		Met   way;             // along the step from the one before, as it was taken
		bool  ground = true;   // there was something to stand on
	};

	struct Found
	{
		std::optional<Sample> spot;
		bool                  shut = false;   // something shut behind them: the spot is on this side of it
		std::uint32_t         by = 0;         // the reference that did (0: the land, none, or a move that was no walk)
		bool                  later = false;  // the engine turned a ray away: nothing is known yet
	};

	// Whether what a ray meets now stands where the way was open.
	[[nodiscard]] constexpr bool Shuts(const Met& a_then, const Met& a_now)
	{
		if (a_now.what != Met::kThing) {
			return false;
		}
		// A step round a corner meets the corner, then and now. One whose ray was turned away then is not known to have
		// been open: what stands there now counts.
		return a_then.what != Met::kThing || a_then.ref != a_now.ref;
	}

	class Way
	{
	public:
		// Whether a place is due to be kept: a_calm at a spot kept as not calm, or a step from the last one.
		[[nodiscard]] bool Due(const Place& a_place, const Point& a_at, bool a_calm) const
		{
			if (a_place != place || samples.empty()) {
				return true;
			}
			const auto& last = samples.back();
			return Between(last.at, a_at) >= STEP || (a_calm && !last.calm);
		}

		// The last place kept there (none: the way begins anew with the next).
		[[nodiscard]] std::optional<Point> Last(const Place& a_place) const
		{
			return a_place == place && !samples.empty() ? std::optional{ samples.back().at } : std::nullopt;
		}

		void Keep(const Place& a_place, Sample a_sample)
		{
			if (a_place != place) {
				samples.clear();
				place = a_place;
			}
			a_sample.jumped = !samples.empty() && Between(samples.back().at, a_sample.at) > JUMP;
			samples.push_back(a_sample);
			if (samples.size() > MOST) {
				samples.pop_front();
			}
		}

		// The spot to start again from, for one who lies at a_lies. a_look(from, to): what a ray along that step meets now.
		// a_ground(at): whether there is something to stand on. a_safe(at): nobody hostile near, no trap, a loaded cell.
		// The newest calm place AWAY from where they lie; none so far: the furthest of them. None at all: they get up
		// where they lie.
		template <class Look, class Ground, class Safe>
		[[nodiscard]] Found Find(const Place& a_place, const Point& a_lies, Look&& a_look, Ground&& a_ground, Safe&& a_safe) const
		{
			Found found;
			if (a_place != place) {
				return found;
			}
			float best = 0.0f;
			for (std::size_t i = samples.size(); i-- > 0;) {
				const auto& sample = samples[i];
				if (i + 1 < samples.size()) {
					const auto& next = samples[i + 1];
					if (next.jumped) {
						found.shut = true;
						return found;
					}
					const Met now = a_look(sample.at, next.at);
					if (now.what == Met::kLater) {
						return { .later = true };
					}
					if (now.what == Met::kFar) {
						return found;
					}
					if (Shuts(next.way, now)) {
						found.shut = true;
						found.by = now.ref;
						return found;
					}
				}
				const bool ground = !sample.ground || a_ground(sample.at);
				if (!ground) {
					found.shut = true;
					return found;
				}
				if (!sample.calm || !sample.ground || !a_safe(sample.at)) {
					continue;
				}
				const float away = Between(sample.at, a_lies);
				if (!found.spot || away > best) {
					found.spot = sample;
					best = away;
				}
				if (away >= AWAY) {
					return found;
				}
			}
			return found;
		}

		void Clear()
		{
			samples.clear();
			place = {};
		}

		[[nodiscard]] std::size_t Size() const { return samples.size(); }

	private:
		Place              place;
		std::deque<Sample> samples;
	};

	// New starts in a row: a spot that is none (they fall again at once) must not go round for ever.
	class Starts
	{
	public:
		[[nodiscard]] bool Left(Clock::time_point a_now) const { return !last || a_now - *last > AGAIN || row < IN_A_ROW; }
		void Began(Clock::time_point a_now)
		{
			row = last && a_now - *last <= AGAIN ? row + 1 : 1;
			last = a_now;
		}
		void Clear()
		{
			row = 0;
			last.reset();
		}
		[[nodiscard]] int Row() const { return row; }

	private:
		int                              row = 0;
		std::optional<Clock::time_point> last;
	};
}
