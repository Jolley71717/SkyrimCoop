#include "Test.h"

#include "game/SpaceRules.h"

#include <chrono>
#include <limits>

// A friend's stand-in through doors, fast travel, loads and exterior cells (docs/DESIGN.md, "The other players"): when
// it is in the world, when it goes into the cell under it, and when one drawn nowhere is placed again
// (src/game/SpaceRules.h).

using namespace std::chrono_literals;

namespace
{
	using SpaceRules::Why;

	SpaceRules::Seen Near()
	{
		return { .hereInWorld = true, .haveState = true, .haveLooks = true, .sameSpace = true, .distance = 500.0f };
	}
}

TEST("doors: a friend near in the same interior or worldspace is shown; each reason not to is said, first one first")
{
	CHECK(SpaceRules::Judge(Near()) == Why::kShown);

	auto seen = Near();
	seen.hereInWorld = false;
	seen.haveState = false;
	CHECK(SpaceRules::Judge(seen) == Why::kNotInWorld);  // our loading screen before theirs
	seen = Near();
	seen.haveState = false;
	CHECK(SpaceRules::Judge(seen) == Why::kNoState);
	seen = Near();
	seen.haveLooks = false;
	CHECK(SpaceRules::Judge(seen) == Why::kNoLooks);
	seen = Near();
	seen.sameSpace = false;
	CHECK(SpaceRules::Judge(seen) == Why::kElsewhere);
	CHECK(SpaceRules::WhyName(Why::kElsewhere) == "elsewhere");
	CHECK(SpaceRules::WhyName(Why::kTravelling) == "travelling");
}

TEST("doors: a stand-in goes as soon as its friend's status says travelling, before their state from the other side")
{
	auto seen = Near();
	seen.placed = true;
	seen.travellingFor = 0ms;
	CHECK(SpaceRules::Judge(seen) == Why::kTravelling);
	seen.travellingFor = SpaceRules::TRAVEL_HIDES_FOR - 1ms;
	CHECK(SpaceRules::Judge(seen) == Why::kTravelling);
	// Not placed while it says so either: it arrives with their first state where they arrive.
	seen.placed = false;
	CHECK(SpaceRules::Judge(seen) == Why::kTravelling);

	// A status left saying travelling hides no one for good: the states decide after it.
	seen.travellingFor = SpaceRules::TRAVEL_HIDES_FOR;
	CHECK(SpaceRules::Judge(seen) == Why::kShown);
	seen.sameSpace = false;
	CHECK(SpaceRules::Judge(seen) == Why::kElsewhere);
}

TEST("doors: a stand-in is placed within the nearer range and kept to the farther, so it does not flicker at the edge")
{
	auto seen = Near();
	seen.distance = SpaceRules::SHOW_WITHIN - 1.0f;
	CHECK(SpaceRules::Judge(seen) == Why::kShown);
	seen.distance = SpaceRules::SHOW_WITHIN + 1.0f;
	CHECK(SpaceRules::Judge(seen) == Why::kFar);
	seen.placed = true;
	CHECK(SpaceRules::Judge(seen) == Why::kShown);
	seen.distance = SpaceRules::HIDE_BEYOND;
	CHECK(SpaceRules::Judge(seen) == Why::kFar);
	seen.distance = std::numeric_limits<float>::quiet_NaN();
	CHECK(SpaceRules::Judge(seen) == Why::kFar);
}

TEST("doors: a stand-in outside goes into the cell under it when that is another the game has loaded, never inside")
{
	CHECK(SpaceRules::Recell(false, 0x0000A001, 0x0000A002, true));
	CHECK(!SpaceRules::Recell(false, 0x0000A001, 0x0000A001, true));  // already there
	CHECK(!SpaceRules::Recell(false, 0x0000A001, 0x0000A002, false));  // not loaded: its 3D would go with it
	CHECK(!SpaceRules::Recell(false, 0x0000A001, 0, true));            // no cell under it
	CHECK(!SpaceRules::Recell(true, 0x0000A001, 0x0000A002, true));    // an interior is one cell
}

TEST("doors: a stand-in drawn nowhere for three seconds is placed again; any frame with its 3D starts the count over")
{
	SpaceRules::Drawn watch;
	const auto        t0 = SpaceRules::Clock::time_point{} + 100s;
	CHECK(!watch.Tick(true, t0));
	CHECK(!watch.Tick(false, t0 + 1s));
	CHECK(!watch.Tick(false, t0 + 1s + SpaceRules::NO_3D_FOR - 1ms));
	CHECK(watch.Tick(false, t0 + 1s + SpaceRules::NO_3D_FOR));
	CHECK(!watch.Tick(true, t0 + 10s));
	CHECK(!watch.Tick(false, t0 + 11s));
	watch.Reset();
	CHECK(!watch.Tick(false, t0 + 13s));
	CHECK(watch.Tick(false, t0 + 13s + SpaceRules::NO_3D_FOR));
}

TEST("doors: the cell check moves an actor itself, a rider's mount instead of the rider, and never one held in furniture or a pair")
{
	using SpaceRules::Mover;
	CHECK(SpaceRules::Whom(false, false, false, false) == Mover::kSelf);   // walking: a stand-in, a follower's copy
	CHECK(SpaceRules::Whom(true, true, false, false) == Mover::kMount);    // in the saddle: the horse carries it
	CHECK(SpaceRules::Whom(true, false, false, false) == Mover::kNone);    // in a saddle with no mount found: left as it is
	CHECK(SpaceRules::Whom(false, false, true, false) == Mover::kNone);    // sitting: the furniture holds it
	CHECK(SpaceRules::Whom(false, false, false, true) == Mover::kNone);    // a kill move holds it
	CHECK(SpaceRules::Whom(true, true, false, true) == Mover::kNone);      // a mounted kill move: the pair holds both
}

TEST("doors: a stand-in seated in our opening's cart stays in our cart whatever its friend's distance, until it is let off")
{
	using SpaceRules::Why;
	// The other game's cart runs about 14k units behind ours: far (or a door there) never takes a seated stand-in away.
	CHECK(SpaceRules::KeptSeated(Why::kFar, true) == Why::kShown);
	CHECK(SpaceRules::KeptSeated(Why::kElsewhere, true) == Why::kShown);
	CHECK(SpaceRules::KeptSeated(Why::kTravelling, true) == Why::kShown);
	// This game leaving the world, their state stopping or no looks still do; and once let off, distance counts again.
	CHECK(SpaceRules::KeptSeated(Why::kNotInWorld, true) == Why::kNotInWorld);
	CHECK(SpaceRules::KeptSeated(Why::kNoState, true) == Why::kNoState);
	CHECK(SpaceRules::KeptSeated(Why::kNoLooks, true) == Why::kNoLooks);
	CHECK(SpaceRules::KeptSeated(Why::kFar, false) == Why::kFar);
	CHECK(SpaceRules::KeptSeated(Why::kShown, false) == Why::kShown);
}

TEST("doors: a stand-in hidden for a run's ride is not drawn however near; otherwise as judged")
{
	using SpaceRules::Why;
	CHECK(SpaceRules::Riding(Why::kShown, true) == Why::kRiding);
	CHECK(SpaceRules::Riding(Why::kFar, true) == Why::kRiding);
	CHECK(SpaceRules::Riding(Why::kShown, false) == Why::kShown);
	CHECK(SpaceRules::Riding(Why::kElsewhere, false) == Why::kElsewhere);
	CHECK(SpaceRules::WhyName(Why::kRiding) == "hidden for the ride");
}
