#include "Test.h"

#include "SourceTree.h"
#include "game/ShutInRules.h"

#include <initializer_list>

using namespace ShutInRules;

namespace
{
	const Clock::time_point T0 = Clock::time_point{} + 1h;

	constexpr At In(float a_x, float a_y, float a_z = 0.0f) { return { .cell = HALL, .x = a_x, .y = a_y, .z = a_z }; }
	constexpr At Out(float a_x, float a_y, float a_z) { return { .world = TAMRIEL, .x = a_x, .y = a_y, .z = a_z }; }
	constexpr Facts SHUT{ .shut = true, .doorLocked = true, .gateLocked = true, .partySide = true };
}

TEST("shut in: the party's side of the locked doors is the hall, the bar, the passage and the front court")
{
	for (const auto& at : { In(-287, 500), In(-596, 18), In(-300, -300), In(900, -100), In(-500, -660), In(-1000, 20), In(-1660, -90), In(-1500, -600), Out(-79908, 114476, -2273), Out(-79289, 111760, -2545) }) {
		CHECK(PartySide(at));
	}
	// the kitchen with its chest, the guards' rooms, upstairs, the yard behind, the road outside, the hills beside the court
	for (const auto& at : { In(-911, -152), In(-1200, -260), In(-900, -600), In(-363, -844), In(1000, -1440), In(-1400, -1100, 288), In(-1400, -600, 288), Out(-80776, 114700, -2280), Out(-81244, 116429, -2124),
			 Out(-79214, 111400, -2571), Out(-78300, 113000, -2500) }) {
		CHECK(!PartySide(at));
	}
	CHECK(!PartySide({ .cell = 0x0007DCFC, .x = -287, .y = 500 }));  // another room at the same spot
	CHECK(!PartySide({ .cell = HALL + 1, .world = TAMRIEL, .x = -80000, .y = 113000, .z = -2500 }));
}

TEST("shut in: a friend past the doors is in one of the embassy's other rooms")
{
	CHECK(Beyond(In(-911, -152), LOCATION));
	CHECK(Beyond({ .cell = 0x0007DCFC }, LOCATION));
	CHECK(!Beyond(In(-287, 500), LOCATION));          // still at the party
	CHECK(!Beyond({ .cell = BARRACKS }, LOCATION));   // that leads back to the court
	CHECK(!Beyond({ .cell = 0x000133C6 }, 0x00013163));  // at the inn
	CHECK(!Beyond(Out(-81244, 116429, -2124), LOCATION));
}

TEST("shut in: only with both ways locked, between the two stages")
{
	CHECK(ShutIn(SHUT));
	for (const auto change : std::initializer_list<void (*)(Facts&)>{ [](Facts& a_f) { a_f.shut = false; }, [](Facts& a_f) { a_f.over = true; }, /* in the court: the gate can be picked */ [](Facts& a_f) { a_f.doorLocked = false; },
			 [](Facts& a_f) { a_f.gateLocked = false; }, [](Facts& a_f) { a_f.partySide = false; } }) {
		auto facts = SHUT;
		change(facts);
		CHECK(!ShutIn(facts));
	}
	// once the group has left, the hall's front door is locked again
	const Facts hall{ .shut = true, .over = true, .doorLocked = true, .frontLocked = true, .partySide = true, .inHall = true };
	CHECK(ShutIn(hall));
	auto facts = hall;
	facts.frontLocked = false;
	CHECK(!ShutIn(facts));
	facts = hall;
	facts.inHall = false;
	CHECK(!ShutIn(facts));
	facts = hall;
	facts.over = false;  // before that the gate is what matters
	CHECK(!ShutIn(facts));
}

TEST("shut in: brought after ten seconds, asked again while they can't be, three times at most")
{
	Watch watch;
	CHECK(!watch.Look(true, true, T0));
	CHECK(!watch.Look(true, true, T0 + SETTLES - 1s));
	CHECK(watch.Look(true, true, T0 + SETTLES));  // a fight: not moved
	CHECK(!watch.Look(true, true, T0 + SETTLES + 1s));
	CHECK(watch.Look(true, true, T0 + SETTLES + AGAIN));
	auto now = T0 + SETTLES + AGAIN;
	for (int k = 0; k < MOST; ++k) {
		watch.Moved(now);
		CHECK(!watch.Look(true, true, now + 1s));  // the move is under way
		now += SETTLES;
		CHECK(watch.Look(true, true, now) == (k + 1 < MOST));
	}
	CHECK(!watch.Look(true, true, now + 1h));
	CHECK(!watch.Look(false, true, now + 2h));  // out: another time is another time
	CHECK(!watch.Look(true, true, now + 3h));
	CHECK(watch.Look(true, true, now + 3h + SETTLES));
}

TEST("shut in: not before a friend is past the doors, and at once when one is")
{
	Watch watch;
	for (int s = 0; s < 60; ++s) {
		CHECK(!watch.Look(true, false, T0 + std::chrono::seconds(s)));
	}
	CHECK(watch.Look(true, true, T0 + 60s));
}

TEST("shut in: moved by the rule that brings a friend, which no talk, menu or fight passes, and forgotten with the session")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/ShutIn.cpp"));
	CHECK(code.contains("Bring::Move(to->id"));
	CHECK(!code.contains("MoveOurs("));
	CHECK(!code.contains("MoveTo("));
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	CHECK(session.contains("ShutIn::Frame();"));
	CHECK(session.contains("ShutIn::Clear();"));
}
