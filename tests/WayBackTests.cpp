#include "Test.h"

#include "game/WayBackRule.h"

#include <numbers>

// Which invisible wall is taken away so that our player gets out by the door they came in by (src/game/WayBackRule.h).
// That the engine then lets them through is seen in a game only: tools/fastlane/pitout.lane.

namespace
{
	using WayBackRule::Before;
	using WayBackRule::Box;
	using WayBackRule::Judge;
	using WayBackRule::Point;
	using WayBackRule::Verdict;
	using WayBackRule::Wall;

	// The pit of "A Dying Wish", as the game's data has it: where the back room's door puts who comes in, the door back, and
	// the wall before it.
	constexpr Point PIT_ARRIVAL{ 1120.0f, 8160.0f, -272.0f };
	constexpr Point PIT_DOOR{ 1120.0f, 8361.0f, -272.0f };
	constexpr Box   PIT_WALL{ { 1136.0f, 8336.0f, -112.0f }, { 128.0f, 47.0f, 152.0f }, 0.0f };

	// The pit's wall for a player who came in by the way out.
	constexpr Wall THE_PITS{ .doorShown = true, .beenThere = true, .stopsBodies = true, .standing = true, .putUp = false, .hasParent = false, .hasChildren = false, .questNames = true };

	bool Between(const Point& a_arrival, const Point& a_door, const Box& a_wall) { return WayBackRule::Meets(a_arrival, a_door, a_wall).has_value(); }
}

TEST("way back: the pits wall stands across the way back")
{
	CHECK(Between(PIT_ARRIVAL, PIT_DOOR, PIT_WALL));
	CHECK(Judge(THE_PITS) == Verdict::kOpen);
}

TEST("way back: a wall that was put up in play stays")
{
	auto wall = THE_PITS;
	wall.putUp = true;
	CHECK(Judge(wall) == Verdict::kPutUp);
}

TEST("way back: a wall that follows another reference stays")
{
	// The Necromancer's house and the way to the Soul Cairn: a quest switches the marker their walls follow.
	auto wall = THE_PITS;
	wall.hasParent = true;
	CHECK(Judge(wall) == Verdict::kFollows);
}

TEST("way back: a wall no quest names stays")
{
	auto wall = THE_PITS;
	wall.questNames = false;
	CHECK(Judge(wall) == Verdict::kNoQuest);
	wall = THE_PITS;
	wall.standing = false;
	CHECK(Judge(wall) == Verdict::kAway);
}

TEST("way back: a wall beside or above the way is not across it")
{
	auto beside = PIT_WALL;
	beside.at.x = PIT_DOOR.x + beside.half.x + WayBackRule::BODY_HALF_WIDTH + 1.0f;
	CHECK(!Between(PIT_ARRIVAL, PIT_DOOR, beside));
	beside.at.x -= 2.0f;
	CHECK(Between(PIT_ARRIVAL, PIT_DOOR, beside));  // a body does not pass beside it
	auto above = PIT_WALL;
	above.at.z = PIT_ARRIVAL.z + WayBackRule::CHEST + above.half.z + 1.0f;
	CHECK(!Between(PIT_ARRIVAL, PIT_DOOR, above));
	auto behind = PIT_WALL;
	behind.at.y = PIT_DOOR.y + behind.half.y + 17.0f;
	CHECK(!Between(PIT_ARRIVAL, PIT_DOOR, behind));
}

TEST("way back: a box the arrival is in is no wall")
{
	const Box room{ { 1120.0f, 8200.0f, -200.0f }, { 2000.0f, 2000.0f, 2000.0f }, 0.0f };
	CHECK(!Between(PIT_ARRIVAL, PIT_DOOR, room));
	CHECK(!Between(PIT_ARRIVAL, PIT_DOOR, Box{ PIT_WALL.at, {}, 0.0f }));  // no box read
}

TEST("way back: a turned wall is measured as it stands")
{
	// A long thin wall beside the way, its long side along it: turned by a quarter it reaches across.
	Box wall{ { 1220.0f, 8260.0f, -112.0f }, { 10.0f, 128.0f, 152.0f }, 0.0f };
	CHECK(!Between(PIT_ARRIVAL, PIT_DOOR, wall));
	wall.turn = std::numbers::pi_v<float> / 2.0f;
	CHECK(Between(PIT_ARRIVAL, PIT_DOOR, wall));
	// Clockwise from above: an eighth of a turn swings its far (north) end east, away from a way west of it.
	const Box north{ { 1180.0f, 8180.0f, -112.0f }, { 10.0f, 150.0f, 152.0f }, std::numbers::pi_v<float> / 4.0f };
	CHECK(!Between({ 1120.0f, 8200.0f, -272.0f }, { 1120.0f, 8361.0f, -272.0f }, north));
	const Box south{ north.at, north.half, -north.turn };
	CHECK(Between({ 1120.0f, 8200.0f, -272.0f }, { 1120.0f, 8361.0f, -272.0f }, south));
}

TEST("way back: only who stands where the door puts them came by it")
{
	CHECK(WayBackRule::Arrived(PIT_ARRIVAL, PIT_ARRIVAL));
	CHECK(WayBackRule::Arrived({ 1180.0f, 8200.0f, -250.0f }, PIT_ARRIVAL));
	CHECK(!WayBackRule::Arrived({ 1120.0f, 8076.0f - 100.0f, -272.0f }, PIT_ARRIVAL));  // in the pit itself, past the gate
	CHECK(!WayBackRule::Arrived({ 1120.0f, 8160.0f, 200.0f }, PIT_ARRIVAL));
}

TEST("way back: the Necromancer's house and the Soul Cairn's door keep their walls, on their real data")
{
	// Each stands across its way back, in the way the pit's does; each follows a marker a quest switches on in play.
	const Point houseArrival{ -206.0f, 871.0f, 144.0f };
	const Point houseDoor{ -297.0f, 936.0f, 144.0f };
	const Box   houseWall{ { -272.0f, 910.0f, 302.0f }, { 128.0f, 40.0f, 152.0f }, 5.50f };
	CHECK(Between(houseArrival, houseDoor, houseWall));
	const Point cairnArrival{ 2777.0f, 1500.0f, 7301.0f };
	const Point cairnDoor{ 2752.0f, 1107.0f, 6872.0f };
	const Box   cairnWall{ { 2885.0f, 1356.0f, 7168.0f }, { 241.0f, 151.0f, 85.0f }, 2.86f };
	CHECK(Between(cairnArrival, cairnDoor, cairnWall));
	auto wall = THE_PITS;
	wall.hasParent = true;
	CHECK(Judge(wall) == Verdict::kFollows);
}

TEST("way back: a player who walked up to the wall, or saved there, is before it")
{
	const auto meets = WayBackRule::Meets(PIT_ARRIVAL, PIT_DOOR, PIT_WALL);
	CHECK(meets.has_value());
	const auto before = [&](float a_x, float a_y, float a_z = -272.0f) { return Before({ a_x, a_y, a_z }, PIT_ARRIVAL, PIT_DOOR, *meets); };
	CHECK(before(1120.0f, 8160.0f));   // where the door puts them
	CHECK(before(1120.0f, 8273.0f));   // against the wall: 113 units on
	CHECK(before(1190.0f, 8270.0f));   // and beside its middle
	CHECK(!before(1120.0f, 8330.0f));  // in the wall, past where a body gets
	CHECK(!before(1120.0f, 8000.0f));  // in the pit, past the gate
	CHECK(!before(1300.0f, 8250.0f));  // aside of the way
	CHECK(!before(1120.0f, 8273.0f, 0.0f));  // on the terraces above
}

TEST("way back: the quest's own player, who has not been behind the wall, keeps it")
{
	auto wall = THE_PITS;
	wall.beenThere = false;
	CHECK(Judge(wall) == Verdict::kNotBeen);
}

TEST("way back: a cell's reset is no visit")
{
	CHECK(WayBackRule::WasLeft(24));  // the first day, as a new game has it
	CHECK(!WayBackRule::WasLeft(0));
	CHECK(!WayBackRule::WasLeft(0xFFFFFFFF));
}

TEST("way back: the Hearthfire homes keep the boxes before wings not built yet, on their real data")
{
	// Falkreath's hall upstairs: the door to a wing that is not built (3C93, off, and its other side 3CB5 too), the box 3232
	// the house's quest lists by name, on the layer that cuts the paths of others, with another box following it.
	const Point arrival{ 321.0f, -131.0f, 256.0f };
	const Point door{ 384.0f, -128.0f, 256.0f };
	const Box   box{ { 689.0f, -9.6f, 314.0f }, { 728.9f, 291.0f, 101.9f }, 4.7264f };
	CHECK(Between(arrival, door, box));
	Wall home{ .doorShown = false, .beenThere = true, .stopsBodies = false, .standing = true, .putUp = false, .hasParent = false, .hasChildren = true, .questNames = true };
	CHECK(Judge(home) == Verdict::kNoDoor);
	// Each of the three keeps it alone.
	home.doorShown = true;
	CHECK(Judge(home) == Verdict::kNoStop);
	home.stopsBodies = true;
	CHECK(Judge(home) == Verdict::kFollowed);
	home.hasChildren = false;
	CHECK(Judge(home) == Verdict::kOpen);
}
