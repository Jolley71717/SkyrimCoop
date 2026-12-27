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

namespace
{
	// Before the group has left.
	bool ToFriend(Watch& a_watch, bool a_shutIn, bool a_friend, Clock::time_point a_now)
	{
		const auto way = a_watch.Look(a_shutIn, false, a_friend, a_now);
		CHECK(way != Way::kOutside);
		return way == Way::kFriend;
	}
}

TEST("shut in: brought after ten seconds, asked again while they can't be, three times at most")
{
	Watch watch;
	CHECK(!ToFriend(watch, true, true, T0));
	CHECK(!ToFriend(watch, true, true, T0 + SETTLES - 1s));
	CHECK(ToFriend(watch, true, true, T0 + SETTLES));  // a fight: not moved
	CHECK(!ToFriend(watch, true, true, T0 + SETTLES + 1s));
	CHECK(ToFriend(watch, true, true, T0 + SETTLES + AGAIN));
	auto now = T0 + SETTLES + AGAIN;
	for (int k = 0; k < MOST; ++k) {
		watch.Moved(Way::kFriend, now);
		CHECK(!ToFriend(watch, true, true, now + 1s));  // the move is under way
		now += SETTLES;
		CHECK(ToFriend(watch, true, true, now) == (k + 1 < MOST));
	}
	CHECK(!ToFriend(watch, true, true, now + 1h));
	CHECK(!ToFriend(watch, false, true, now + 2h));  // out: another time is another time
	CHECK(!ToFriend(watch, true, true, now + 3h));
	CHECK(ToFriend(watch, true, true, now + 3h + SETTLES));
}

TEST("shut in: before the group has left nobody is moved until a friend is past the doors, and at once when one is")
{
	Watch watch;
	for (int s = 0; s < 60; ++s) {
		CHECK(!ToFriend(watch, true, false, T0 + std::chrono::seconds(s)));
	}
	CHECK(ToFriend(watch, true, true, T0 + 60s));
}

TEST("shut in: once the group has left and with no friend to go to, set outside, once")
{
	Watch watch;
	CHECK(watch.Look(true, true, false, T0) == Way::kNone);
	CHECK(watch.Look(true, true, false, T0 + ALONE - 1s) == Way::kNone);  // a session may be on its way
	CHECK(watch.Look(true, true, false, T0 + ALONE) == Way::kOutside);    // a talk: not moved
	CHECK(watch.Look(true, true, false, T0 + ALONE + 1s) == Way::kNone);
	CHECK(watch.Look(true, true, false, T0 + ALONE + AGAIN) == Way::kOutside);
	watch.Moved(Way::kOutside, T0 + ALONE + AGAIN);
	for (int s = 0; s < 120; ++s) {
		CHECK(watch.Look(true, true, false, T0 + 60s + std::chrono::seconds(s)) == Way::kNone);
	}
	CHECK(watch.Look(true, true, true, T0 + 1h) == Way::kFriend);  // still to a friend who comes
}

TEST("shut in: a friend is gone to before the way outside, also after a loading screen of theirs")
{
	Watch watch;
	CHECK(watch.Look(true, true, false, T0) == Way::kNone);
	CHECK(watch.Look(true, true, true, T0 + 5s) == Way::kNone);
	CHECK(watch.Look(true, true, false, T0 + 6s) == Way::kNone);
	CHECK(watch.Look(true, true, false, T0 + ALONE + 4s) == Way::kNone);  // counted from when they were last there
	CHECK(watch.Look(true, true, true, T0 + ALONE + 4500ms) == Way::kFriend);
	// three moves to them that were no way out: then outside
	auto now = T0 + 1min;
	for (int k = 0; k < MOST; ++k) {
		CHECK(watch.Look(true, true, true, now) == Way::kFriend);
		watch.Moved(Way::kFriend, now);
		now += SETTLES;
	}
	CHECK(watch.Look(true, true, true, now) == Way::kNone);
	CHECK(watch.Look(true, true, true, now + ALONE) == Way::kOutside);
	// time in the hall before the group has left does not count
	Watch other;
	CHECK(other.Look(true, false, false, T0) == Way::kNone);
	CHECK(other.Look(true, false, false, T0 + 1h) == Way::kNone);
	CHECK(other.Look(true, true, false, T0 + 1h + 1s) == Way::kNone);
	CHECK(other.Look(true, true, false, T0 + 1h + ALONE) == Way::kOutside);
}

TEST("shut in: moved by the rule that brings a friend, which no talk, menu or fight passes, and forgotten with the session")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/ShutIn.cpp"));
	CHECK(code.contains("Bring::Move(to->id"));
	CHECK(code.contains("Bring::MoveToSpot(*spot)"));
	CHECK(!code.contains("MoveOurs("));
	CHECK(!code.contains("MoveTo("));
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	CHECK(!session.contains("ShutIn::Frame();"));  // also with no session
	CHECK(session.contains("ShutIn::Clear();"));
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	CHECK(main.contains("ShutIn::Frame();"));
	std::size_t forgets = 0, clears = 0;
	for (auto at = main.find("PutBy::ForgetWorld();"); at != std::string::npos; at = main.find("PutBy::ForgetWorld();", at + 1)) {
		++forgets;
	}
	for (auto at = main.find("ShutIn::Clear();"); at != std::string::npos; at = main.find("ShutIn::Clear();", at + 1)) {
		++clears;
	}
	CHECK(forgets == 3 && clears == forgets);  // a load, a new game, a revert
	const auto bring = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Bring.cpp"));
	const auto spot = bring.find("Answer MoveToSpot(");
	REQUIRE(spot != std::string::npos);
	CHECK(bring.find("BringRules::Refuse(", spot) < bring.find("MoveInto(player", spot));
}
