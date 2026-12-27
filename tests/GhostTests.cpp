#include "Test.h"

#include "ApartRules.h"
#include "game/GhostRules.h"

#include <limits>
#include <vector>

// Friends in our opening (src/game/GhostRules.h; docs/DESIGN.md, "Friends in the opening"): when a figure may be drawn, and
// where in the cart it sits. The actor itself is looked at in a game: tools/fastlane/startnew.lane.

namespace
{
	using GhostRules::Body;
	using GhostRules::Solid;
	using GhostRules::Vec;
	using namespace std::chrono_literals;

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
	for (const auto stage : std::initializer_list<std::uint16_t>{ 0, 41, 74, 80, 100, 199 }) {
		CHECK(PlaceAt(false, stage) == Part::kOnFoot);
	}
	CHECK(PlaceAt(false, 75) == Part::kMaking);
	CHECK(PlaceAt(false, 899) == Part::kCave);
	CHECK(PlaceAt(false, 900) == Part::kOutside);
	CHECK(PlaceAt(false, 1000) == Part::kOutside);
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

TEST("ghost: a figure walks from the keep to the opening's end, and only there is its friend's place said as often as in the world")
{
	using Part = Protocol::OpeningPart;
	for (const auto place : { Part::kOnFoot, Part::kRiding, Part::kMaking }) {
		CHECK(!GhostRules::WalksAt(place));
		CHECK(GhostRules::StatesEvery(place) == GhostRules::SAY_EVERY);
	}
	for (const auto place : { Part::kKeep, Part::kCave, Part::kOutside }) {
		CHECK(GhostRules::WalksAt(place));
		CHECK(GhostRules::StatesEvery(place) == 50ms);
	}
	CHECK(!GhostRules::WalksAt(9));  // one a later version knows
}

TEST("ghost: a friend on foot is shown in the same part and space alone, near and on about our floor")
{
	using Part = Protocol::OpeningPart;
	using GhostRules::WalksHere;
	const Vec us{ 100.0f, 200.0f, 300.0f };
	const auto at = [&](float a_x, float a_z) { return Vec{ us.x + a_x, us.y, us.z + a_z }; };
	CHECK(WalksHere(Part::kKeep, Part::kKeep, true, us, at(500, 0), false));
	CHECK(WalksHere(Part::kCave, Part::kCave, true, us, at(500, -300), false));
	CHECK(!WalksHere(Part::kKeep, Part::kCave, true, us, at(500, 0), true));  // gone through the door
	CHECK(!WalksHere(Part::kKeep, Part::kKeep, false, us, at(500, 0), true));
	CHECK(!WalksHere(Part::kRiding, Part::kRiding, true, us, at(50, 0), true));  // that one sits
	// it does not come and go at the edge
	CHECK(!WalksHere(Part::kKeep, Part::kKeep, true, us, at(4200, 0), false));
	CHECK(WalksHere(Part::kKeep, Part::kKeep, true, us, at(4200, 0), true));
	CHECK(!WalksHere(Part::kKeep, Part::kKeep, true, us, at(4500, 0), true));
	CHECK(!WalksHere(Part::kKeep, Part::kKeep, true, us, at(0, 650), false));
	CHECK(WalksHere(Part::kKeep, Part::kKeep, true, us, at(0, 650), true));
	const float nowhere = std::numeric_limits<float>::quiet_NaN();
	CHECK(!WalksHere(Part::kKeep, Part::kKeep, true, us, at(nowhere, 0), true));
	CHECK(!WalksHere(Part::kKeep, Part::kKeep, true, us, at(0, nowhere), true));
}

TEST("ghost: a figure is seen through as it comes very near, and goes when its friend is not heard")
{
	CHECK(GhostRules::NearAlpha(0.0f) == 0.0f);
	CHECK(GhostRules::NearAlpha(GhostRules::NEAR_GONE) == 0.0f);
	CHECK(GhostRules::NearAlpha(80.0f) > 0.3f && GhostRules::NearAlpha(80.0f) < 0.7f);
	CHECK(GhostRules::NearAlpha(GhostRules::NEAR_FULL) == 1.0f);
	CHECK(GhostRules::NearAlpha(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
	const Vec here{ 0.0f, 0.0f, 0.0f };
	CHECK(GhostRules::NearestOf(here, { 300.0f, 0.0f, 10.0f }, { 60.0f, 0.0f, 120.0f }) == 60.0f);   // our eyes behind our player
	CHECK(GhostRules::NearestOf(here, { 20.0f, 0.0f, 10.0f }, { 300.0f, 0.0f, 120.0f }) == 20.0f);  // it walks through our player
	CHECK(GhostRules::NearAlpha(GhostRules::NearestOf(here, { 0.0f, 0.0f, 300.0f }, { 0.0f, 0.0f, 420.0f })) == 1.0f);  // the floor above

	CHECK(GhostRules::QuietAlpha(0ms) == 1.0f);
	CHECK(GhostRules::QuietAlpha(GhostRules::QUIET_FOR) == 1.0f);  // a stall of the network
	CHECK(GhostRules::QuietAlpha(2500ms) > 0.4f && GhostRules::QuietAlpha(2500ms) < 0.6f);
	CHECK(GhostRules::QuietAlpha(3000ms) == 0.0f);
	CHECK(GhostRules::QUIET_FOR + GhostRules::FADES_IN < GhostRules::SILENT_AFTER);  // gone to the eye before it is taken away
}

TEST("ghost: a figure is made with its friend's face, or without one that does not come")
{
	CHECK(!GhostRules::MayPlace(false, true, 10s));
	CHECK(GhostRules::MayPlace(true, true, 0s));
	CHECK(!GhostRules::MayPlace(true, false, 2s));
	CHECK(GhostRules::MayPlace(true, false, 3s));
}

TEST("ghost: a figure shows a swing, a guard and a weapon drawn, and nothing that makes a thing of its own or was done to its friend")
{
	using GhostRules::Plays;
	for (const auto event : { "attackStart", "attackStartLeftHand", "attackPowerStartForward", "attackStop", "blockStart", "blockStop", "bashStart", "WeapEquip", "Unequip" }) {
		CHECK(Plays(event, false));
		CHECK(!Plays(event, true));
	}
	for (const auto event : { "bowAttackStart", "BowRelease", "BeginCastRight", "MRh_SpellFire_Event", "MLh_SpellReady_Event", "BeginCastVoice", "shoutStart", "staggerStart",
			 "pa_KillMoveA", "KillMoveStart", "Ragdoll", "IdleFurnitureStart", "SoundPlay", "" }) {
		CHECK(!Plays(event, false));
	}
}

TEST("ghost: what is said on a change is said again for a friend first heard, and as two come to the same place")
{
	using Part = Protocol::OpeningPart;
	GhostRules::Again again;
	const auto        start = GhostRules::Clock::time_point{} + 1h;
	CHECK(!again.Due(start));
	again.Moved();  // nobody there to say it to
	CHECK(!again.Due(start));
	again.Heard(2, Part::kRiding, Part::kKeep);  // one is in the keep already as the other's opening begins
	CHECK(again.Due(start));
	CHECK(!again.Due(start + 10s));
	again.Heard(2, Part::kRiding, Part::kKeep);
	again.Heard(2, Part::kMaking, Part::kKeep);
	CHECK(!again.Due(start + 20s));
	again.Heard(2, Part::kKeep, Part::kKeep);
	CHECK(again.Due(start + 21s));
	again.Moved();
	again.Heard(3, Part::kRiding, Part::kCave);
	CHECK(!again.Due(start + 22s));  // kept for a little later, not lost
	CHECK(again.Due(start + 24s));
	CHECK(!again.Due(start + 40s));
	again.Left(2);
	again.Heard(2, Part::kRiding, Part::kCave);  // back with none of it
	CHECK(again.Due(start + 50s));
}

TEST("ghost: as our opening ends a figure stands until its friend is drawn, and never longer than one that is not heard")
{
	CHECK(GhostRules::StaysAfter(false, 0ms));
	CHECK(!GhostRules::StaysAfter(true, 0ms));  // the frame they are drawn in
	CHECK(GhostRules::StaysAfter(false, 2900ms));
	CHECK(!GhostRules::StaysAfter(false, 3000ms));
	CHECK(GhostRules::QuietAlpha(3000ms) == 0.0f);
}

TEST("ghost: a figure on foot stands from the end of our opening through the wait for the server's answer, until its friend is drawn")
{
	ApartRules::Door door;
	REQUIRE(!door.Welcomed(true));
	REQUIRE(door.Step(false) == ApartRules::Door::Do::kAsk);  // our opening ends in this frame
	const auto ask = door.Word();
	for (auto since = 0ms; since < 300ms; since += 16ms) {
		CHECK(door.Step(false) == ApartRules::Door::Do::kNothing);
		CHECK(door.Shut());  // no answer yet: still the opening's own frames
		CHECK(GhostRules::StaysPastEnd(true, true, false, since));
	}
	REQUIRE(door.Answered(ask));
	CHECK(!door.Shut());
	CHECK(GhostRules::StaysPastEnd(true, true, false, 316ms));
	CHECK(!GhostRules::StaysPastEnd(true, true, true, 332ms));  // the friend is drawn
	// Never one on the cart, nor any with our player out of the world, nor one long not heard.
	CHECK(!GhostRules::StaysPastEnd(false, true, false, 0ms));
	CHECK(!GhostRules::StaysPastEnd(true, false, false, 0ms));
	CHECK(!GhostRules::StaysPastEnd(true, true, false, 3000ms));
}
