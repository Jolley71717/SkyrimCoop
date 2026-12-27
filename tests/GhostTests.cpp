#include "Test.h"

#include "game/GhostRules.h"

#include <vector>

// Friends in our opening (src/game/GhostRules.h; docs/DESIGN.md, "Friends in the opening"): when a figure may be drawn, and
// where in the cart it sits. The actor itself is looked at in a game: tools/fastlane/startnew.lane.

namespace
{
	using GhostRules::Body;
	using GhostRules::Solid;
	using GhostRules::Vec;

	constexpr float ENDS = 278.0f;  // the opening's cart, along its length
	int             first = 0, second = 0;  // two 3Ds
}

TEST("ghost: no figure is drawn on the frame its 3D is new, however often it is made anew")
{
	Solid watch;
	CHECK(!watch.MayDraw({}));  // not loaded
	CHECK(!watch.MayDraw({ .root = &first }));
	CHECK(watch.MayDraw({ .root = &first }));
	CHECK(!watch.MayDraw({ .root = &second }));
	CHECK(watch.MayDraw({ .root = &second }));
	CHECK(!watch.MayDraw({}));                  // its 3D went
	CHECK(!watch.MayDraw({ .root = &second }));  // and is back, at the same address
	CHECK(watch.MayDraw({ .root = &second }));
	CHECK(watch.Builds() == 3);
	CHECK(watch.SolidFrames() == 0);
}

TEST("ghost: a figure with a controller or an open body is not drawn, and each frame it was seen so counts")
{
	Solid watch;
	CHECK(!watch.MayDraw({ .root = &first }));
	CHECK(watch.MayDraw({ .root = &first }));
	CHECK(!watch.MayDraw({ .root = &first, .controller = true }));  // it was drawn as it got one
	CHECK(watch.SolidFrames() == 1);
	CHECK(!watch.MayDraw({ .root = &first, .controller = true }));  // hidden by now
	CHECK(watch.SolidFrames() == 1);
	CHECK(watch.MayDraw({ .root = &first }));
	CHECK(!watch.MayDraw({ .root = &first, .open = 1 }));
	CHECK(watch.SolidFrames() == 2);
	// New 3D is drawn by the game until it is hidden: solid from the start, it counts.
	CHECK(!watch.MayDraw({ .root = &second, .open = 14 }));
	CHECK(watch.SolidFrames() == 3);
	// One left undrawn for another reason was not seen solid.
	Solid unseated;
	CHECK(!unseated.MayDraw({ .root = &first }));
	CHECK(unseated.MayDraw({ .root = &first }));
	unseated.Undrawn();
	CHECK(!unseated.MayDraw({ .root = &first, .controller = true }));
	CHECK(unseated.SolidFrames() == 0);
}

TEST("ghost: a figure sits behind us or across from us before ahead of us, never within a seat of anyone")
{
	const Vec        own{ 30.0f, 0.0f, 60.0f };
	std::vector<Vec> taken{ { 32.0f, 45.0f, 60.0f }, { -30.0f, 0.0f, 60.0f }, { -28.0f, 45.0f, 60.0f }, { 0.0f, 160.0f, 80.0f } };  // the last drives
	const auto       one = GhostRules::FreeSeat(own, taken, -ENDS, ENDS);
	REQUIRE(one);
	CHECK((one->hips == Vec{ 30.0f, -45.0f, 60.0f }));
	CHECK((one->offset == Vec{ 0.0f, -45.0f, 0.0f }));
	CHECK(one->turn == 0.0f);
	taken.push_back(one->hips);
	const auto two = GhostRules::FreeSeat(own, taken, -ENDS, ENDS);
	REQUIRE(two);
	CHECK((two->hips == Vec{ -30.0f, -45.0f, 60.0f }));
	CHECK(two->turn > 3.14f);
	// Turned and moved, its hips are where they should be.
	const auto at = GhostRules::Turned(own, two->turn);
	CHECK(GhostRules::Flat({ at.x + two->offset.x, at.y + two->offset.y, 0.0f }, two->hips) < 0.01f);
	taken.push_back(two->hips);
	for (int more = 0; more < 20; ++more) {
		const auto next = GhostRules::FreeSeat(own, taken, -ENDS, ENDS);
		if (!next) {
			break;
		}
		CHECK(GhostRules::Flat(next->hips, own) >= GhostRules::SEAT - 0.1f);
		for (const auto& other : taken) {
			CHECK(GhostRules::Flat(next->hips, other) >= GhostRules::SEAT - 0.1f);
		}
		CHECK(next->hips.y >= -ENDS + GhostRules::EDGE && next->hips.y <= ENDS - GhostRules::EDGE);
		taken.push_back(next->hips);
	}
	CHECK(!GhostRules::FreeSeat(own, taken, -ENDS, ENDS));  // full: nobody is squeezed in
}

TEST("ghost: a cart with no room past those who sit in it has no seat")
{
	const Vec              own{ 30.0f, 0.0f, 60.0f };
	const std::vector<Vec> taken{ { 30.0f, 45.0f, 60.0f } };
	CHECK(!GhostRules::FreeSeat(own, taken, -80.0f, 125.0f));
	CHECK(GhostRules::FreeSeat(own, taken, -85.0f, 125.0f).has_value());
}

TEST("ghost: on the cart to Helgen the first friend sits across from us, the next behind us, and the place ahead goes last")
{
	// As read in the game: our place, the two and the one beside us, and the driver.
	const Vec        own{ -36.0f, -107.0f, 139.0f };
	std::vector<Vec> taken{ { -33.0f, -200.0f, 139.0f }, { 39.0f, -162.0f, 139.0f }, { 39.0f, -63.0f, 139.0f }, { 5.0f, -20.0f, 140.0f } };
	const auto       across = GhostRules::FreeSeat(own, taken, -260.0f, 60.0f);
	REQUIRE(across);
	CHECK((across->hips == Vec{ 36.0f, -112.0f, 139.0f }));
	CHECK(across->turn > 3.14f);
	taken.push_back(across->hips);
	bool ahead = false;
	int  before = 0;
	for (auto next = GhostRules::FreeSeat(own, taken, -260.0f, 60.0f); next; next = GhostRules::FreeSeat(own, taken, -260.0f, 60.0f)) {
		const bool isAhead = next->hips.y > own.y + GhostRules::AHEAD;
		CHECK((isAhead || !ahead));  // once one is ahead, no other place was left
		ahead = ahead || isAhead;
		before += isAhead ? 0 : 1;
		taken.push_back(next->hips);
	}
	CHECK(before >= 1);
	CHECK(ahead);
}

TEST("ghost: one who stands has their hips over their root, one who sits in a cart has not")
{
	CHECK(!GhostRules::Sits({ 0.5f, -3.0f, 68.0f }));
	CHECK(GhostRules::Sits({ 30.0f, 0.0f, 60.0f }));
}

TEST("ghost: where a friend is in their opening, by its stage")
{
	using Part = Protocol::OpeningPart;
	using GhostRules::PlaceAt;
	CHECK(PlaceAt(true, 41) == Part::kRiding);
	CHECK(PlaceAt(true, 75) == Part::kRiding);
	for (const auto stage : std::initializer_list<std::uint16_t>{ 0, 41, 74, 80, 100, 199, 900, 1000 }) {
		CHECK(PlaceAt(false, stage) == Part::kOnFoot);
	}
	CHECK(PlaceAt(false, 75) == Part::kMaking);
	CHECK(PlaceAt(false, 200) == Part::kKeep);
	CHECK(PlaceAt(false, 499) == Part::kKeep);
	CHECK(PlaceAt(false, 500) == Part::kCave);
	CHECK(PlaceAt(false, 899) == Part::kCave);
}

TEST("ghost: each place a friend comes to is told once, and never one they were past")
{
	using Part = Protocol::OpeningPart;
	using GhostRules::News;
	std::uint8_t farthest = Part::kOnFoot;
	CHECK(News(Part::kRiding, farthest).empty());
	CHECK(News(Part::kOnFoot, farthest).empty());
	CHECK(News(Part::kMaking, farthest) == "apart.making");
	CHECK(News(Part::kMaking, farthest).empty());
	CHECK(News(Part::kOnFoot, farthest).empty());  // the block, the dragon
	CHECK(News(Part::kKeep, farthest) == "apart.keep");
	CHECK(News(Part::kCave, farthest) == "apart.cave");
	CHECK(News(Part::kKeep, farthest).empty());  // a save from before it
	CHECK(News(Part::kCave, farthest).empty());
	CHECK(News(9, farthest).empty());  // a later version's
	CHECK(farthest == Part::kCave);
	// first heard of when they are in the cave already
	std::uint8_t later = Part::kOnFoot;
	CHECK(News(Part::kCave, later) == "apart.cave");
}
