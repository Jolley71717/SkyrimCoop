#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

// The last safe spot (docs/DESIGN.md, "The whole group down"), the parts with no game in them: the way our player walked,
// and which place on it they start again from when the whole group is down. The game's side is src/game/SafeSpots.cpp.
//
// The way is kept as places STEP apart, in one interior or one worldspace: another one begins it anew. Between two of them our
// player is looked at each frame, too. As a place is kept, the rays along the step to it say how it was walked: straight (nothing in
// between), or else by the looks in between (round a corner, or through a gate that has shut since). When they are down the way is
// walked back, and the rays are cast again, along the looks where the straight line is not clear. What stands in it now (a gate, bars, an invisible wall, a door nobody can open), or ground that is gone (a
// bridge drawn up), shut behind them: nothing beyond it is ever taken, so nobody is put outside a room they were shut in.
// A ledge they jumped off is no such thing: from above it they can go the same way again. A move that was no walk (a
// script's, a door's within the cell) is one: nothing says the way is there again.
namespace SafeSpot
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr float       STEP = 96.0f;          // between two places kept
	inline constexpr float       JUMP = 600.0f;         // further than this between two places kept was no walk (a look every LOOK_EVERY)
	inline constexpr auto        LOOK_EVERY = 100ms;    // whether a place is due; the looks in between are taken each frame, or the line between two of them cuts a corner taken closely
	inline constexpr std::size_t MOST = 400;            // places kept: some 38000 units of way
	inline constexpr float       AWAY = 3000.0f;        // from where they fell: the newest place this far is taken
	inline constexpr float       LOOK_STEP = 8.0f;      // a look this near an earlier one of the same step is that one again
	inline constexpr std::size_t MOST_LOOKS = 48;       // in one step: after them a place is kept
	inline constexpr float       BY_SHUT = 64.0f;       // no spot this near the place behind which the way is shut: it may be in the gate
	inline constexpr float       HOSTILE_NEAR = 1500.0f;  // somebody hostile within this: not a safe spot
	inline constexpr float       TRAP_NEAR = 250.0f;
	inline constexpr auto        AGAIN = 120s;          // a new start this soon after the last one is one more in a row
	inline constexpr int         IN_A_ROW = 3;          // ... and after this many there is none: the game's own death

	// One look along a step is a row of rays this far beside its middle: a thin one goes between the bars of a gate. Of the
	// game's own ones the Nordic portcullis has bars of 9 and gaps of 14, the Imperial one poles of 3.8 with gaps of up to 18.1
	// (their collision meshes): some ray of this row meets both wherever it goes through.
	inline constexpr std::array RAYS_ASIDE{ -9.3f, -5.58f, -1.86f, 1.86f, 5.58f, 9.3f };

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
		Point              at;
		float              heading = 0.0f;
		bool               calm = false;
		bool               shut = false;   // no way back to the one before, for good: something stood in the step with no look to say how it was walked, or no walk led here
		std::uint32_t      by = 0;         // the reference that did
		std::vector<Point> round;          // the looks in between, where the straight line was not clear
		bool               ground = true;  // there was something to stand on
	};

	struct Found
	{
		std::optional<Sample> spot;
		bool                  shut = false;   // something shut behind them: the spot is on this side of it
		std::uint32_t         by = 0;         // the reference that did (0: the land, none, or a move that was no walk)
		bool                  later = false;  // the engine turned a ray away: nothing is known yet
	};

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
			return Between(last.at, a_at) >= STEP || looks.size() >= MOST_LOOKS || (a_calm && !last.calm);
		}

		// A look with no place kept: where our player is between two of them. One who goes back and forth has the loop left out.
		// True: the way is another now.
		bool Passed(const Place& a_place, const Point& a_at)
		{
			if (a_place != place || samples.empty()) {
				return false;
			}
			const auto same = std::ranges::find_if(looks, [&](const Point& a_look) { return Between(a_look, a_at) < LOOK_STEP; });
			if (same != looks.end()) {
				const bool loop = same + 1 != looks.end();
				looks.erase(same + 1, looks.end());
				return loop;
			}
			looks.push_back(a_at);
			return true;
		}

		// Keeps a place. a_look(from, to): what the rays along there meet as it is kept. What stands in the step to it now, if
		// anything does: with looks in between that is for the search to judge by what stands there then (a blade swings by, a gate opens again).
		template <class Look>
		std::optional<Met> Keep(const Place& a_place, Sample a_sample, Look&& a_look)
		{
			if (a_place != place) {
				samples.clear();
				place = a_place;
			}
			std::optional<Met> stands;
			if (!samples.empty()) {
				const Point last = samples.back().at;
				if (Between(last, a_sample.at) > JUMP) {
					a_sample.shut = true;
				} else if (const Met straight = a_look(last, a_sample.at); straight.what != Met::kNothing) {
					a_sample.round = looks;
					const Met pieces = looks.empty() ? straight : Along(last, a_sample, a_look);
					if (pieces.what == Met::kThing) {
						stands = pieces;
						a_sample.shut = looks.empty();
						a_sample.by = pieces.ref;
					}
				}
			}
			looks.clear();
			samples.push_back(std::move(a_sample));
			if (samples.size() > MOST) {
				samples.pop_front();
			}
			return stands;
		}

		// The spot to start again from, for one who lies at a_lies. a_look(from, to): what a ray along that step meets now.
		// a_ground(at): whether there is something to stand on. a_safe(at): nobody hostile near, no trap, a loaded cell.
		// The newest calm place AWAY from where they lie; none so far: the furthest of them. None at all: they get up
		// where they lie.
		template <class Look, class Ground, class Safe>
		[[nodiscard]] Found Find(const Place& a_place, const Point& a_lies, Look&& a_look, Ground&& a_ground, Safe&& a_safe) const
		{
			Found found;
			if (a_place != place || samples.empty()) {
				return found;
			}
			// From the last place kept to where they lie: what fell as they came in may lie in it.
			Met last = a_look(samples.back().at, a_lies);
			if (last.what == Met::kThing && !looks.empty()) {
				last = Along(samples.back().at, { .at = a_lies, .round = looks }, a_look);
			}
			if (last.what != Met::kNothing) {
				found.later = last.what == Met::kLater;
				found.shut = last.what == Met::kThing;
				found.by = last.ref;
				return found;
			}
			std::vector<const Sample*> good;  // calm and safe, on this side of whatever shut
			bool                       enough = false;
			const auto                 furthest = [&](const Point* a_shutBy) {
				const Sample* best = nullptr;
				for (const auto* one : good) {
					if ((!a_shutBy || Between(one->at, *a_shutBy) >= BY_SHUT) && (!best || Between(one->at, a_lies) > Between(best->at, a_lies))) {
						best = one;
					}
				}
				return best ? std::optional{ *best } : std::nullopt;
			};
			const auto shut = [&](const Sample& a_inner, std::uint32_t a_by) {
				found.shut = true;
				found.by = a_by;
				found.spot = furthest(&a_inner.at);
				return found;
			};
			for (std::size_t i = samples.size(); i-- > 0;) {
				const auto& sample = samples[i];
				if (i + 1 < samples.size()) {
					const auto& next = samples[i + 1];
					if (next.shut) {
						return shut(next, next.by);
					}
					const Met now = Along(sample.at, next, a_look);
					if (now.what == Met::kLater) {
						return { .later = true };
					}
					if (now.what == Met::kFar) {
						break;
					}
					if (now.what == Met::kThing) {
						return shut(next, now.ref);
					}
					if (sample.ground && !a_ground(sample.at)) {
						return shut(next, 0);
					}
				}
				if (enough) {
					break;  // the step before the spot is looked at too: it may lie in the gate that shut
				}
				if (sample.calm && sample.ground && (i + 1 < samples.size() || a_ground(sample.at)) && a_safe(sample.at)) {
					good.push_back(&sample);
					enough = Between(sample.at, a_lies) >= AWAY;
				}
			}
			found.spot = furthest(nullptr);
			return found;
		}

		void Clear()
		{
			samples.clear();
			looks.clear();
			place = {};
		}

		[[nodiscard]] std::size_t Size() const { return samples.size(); }

	private:
		// The first thing met on the step from a_from to a_to, by the way it was walked.
		template <class Look>
		static Met Along(const Point& a_from, const Sample& a_to, Look&& a_look)
		{
			Point from = a_from;
			for (const auto& at : a_to.round) {
				if (const Met met = a_look(from, at); met.what != Met::kNothing) {
					return met;
				}
				from = at;
			}
			return a_look(from, a_to.at);
		}

		Place              place;
		std::deque<Sample> samples;
		std::vector<Point> looks;  // since the last place kept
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
