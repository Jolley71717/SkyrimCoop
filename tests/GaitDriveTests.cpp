#include "Test.h"

#include "game/GaitDrive.h"

// The speed and direction each stand-in's graph is given in place of the engine's (src/game/GaitDrive.h).

namespace
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	const Clock::time_point T0{ 100s };
}

TEST("gait drive: a stand-in's values are read back for it, and only for it")
{
	GaitDrive::Table<int> table;
	table.Set(1, 0xFF000801, { 320.0f, 0.25f }, T0);
	const auto got = table.Get(1, 0xFF000801, T0 + 10ms);
	CHECK(got.has_value());
	const GaitDrive::Values want{ 320.0f, 0.25f };
	CHECK(got == want);
	// Another actor: nothing set for it, so the engine's own values stand.
	CHECK(!table.Get(2, 0xFF000802, T0).has_value());
}

TEST("gait drive: an address the game gave to another actor does not read the old stand-in's values")
{
	GaitDrive::Table<int> table;
	table.Set(1, 0xFF000801, { 320.0f, 0.0f }, T0);
	CHECK(!table.Get(1, 0xFF000900, T0).has_value());
}

TEST("gait drive: values its update stopped writing go back to the engine's after FRESH")
{
	GaitDrive::Table<int> table;
	table.Set(1, 0xFF000801, { 150.0f, 0.5f }, T0);
	CHECK(table.Get(1, 0xFF000801, T0 + GaitDrive::FRESH).has_value());
	CHECK(!table.Get(1, 0xFF000801, T0 + GaitDrive::FRESH + 1ms).has_value());
	// Written again: read again.
	table.Set(1, 0xFF000801, { 0.0f, 0.5f }, T0 + 2s);
	const GaitDrive::Values stopped{ 0.0f, 0.5f };
	CHECK(table.Get(1, 0xFF000801, T0 + 2s) == stopped);
}

TEST("gait drive: a stand-in taken away, or all of them, leave nothing behind")
{
	GaitDrive::Table<int> table;
	table.Set(1, 0xFF000801, { 150.0f, 0.0f }, T0);
	table.Set(2, 0xFF000802, { 300.0f, 0.0f }, T0);
	table.Erase(1);
	CHECK(!table.Get(1, 0xFF000801, T0).has_value());
	CHECK(table.Get(2, 0xFF000802, T0).has_value());
	CHECK(table.Size() == 1);
	table.Clear();
	CHECK(table.Size() == 0);
}

TEST("gait drive: a flyer's flight values are held for it, and counted while any is set")
{
	GaitDrive::Table<int> table;
	CHECK(!table.AnyFlight());
	table.Set(1, 0xFF000801, { 150.0f, 0.0f }, T0);
	CHECK(!table.AnyFlight());  // a walker: the flight channels skip the table
	const GaitDrive::Values flying{ .speed = 900.0f, .flight = true, .turnDelta = -0.5f, .pitchDelta = 0.25f, .targetSpeed = 1800.0f };
	table.Set(2, 0x000F77F8, flying, T0);
	CHECK(table.AnyFlight());
	CHECK(table.Get(2, 0x000F77F8, T0 + 10ms) == std::optional{ flying });
	CHECK(!table.Get(2, 0x000F77F8, T0 + GaitDrive::FRESH + 1ms).has_value());  // stale
	// Landed: set again without flight.
	table.Set(2, 0x000F77F8, { 300.0f, 0.0f }, T0 + 1s);
	CHECK(!table.AnyFlight());
	table.Set(2, 0x000F77F8, flying, T0 + 2s);
	table.Set(3, 0x000F77F9, flying, T0 + 2s);
	table.Erase(2);
	CHECK(table.AnyFlight());
	table.Erase(3);
	CHECK(!table.AnyFlight());
	table.Set(3, 0x000F77F9, flying, T0 + 3s);
	table.Clear();
	CHECK(!table.AnyFlight());
}

TEST("gait drive: a stand-in's look is held with its legs; a copy's stays the engine's")
{
	GaitDrive::Table<int> table;
	GaitDrive::Values standIn{ 150.0f, 0.0f };
	standIn.look = true;
	standIn.lookPitch = 0.5f;
	table.Set(1, 0xFF000801, standIn, T0);
	const auto got = table.Get(1, 0xFF000801, T0);
	REQUIRE(got.has_value());
	CHECK(got->look);
	CHECK(got->lookPitch == 0.5f);
	// A copy's values (NpcSync) never set look: its Pitch channel is the engine's.
	table.Set(2, 0xFF000802, { 150.0f, 0.0f }, T0);
	CHECK(!table.Get(2, 0xFF000802, T0)->look);
}

TEST("gait drive: a copy's weapon is kept out only while its runner moves it with it out")
{
	GaitDrive::Table<int> table;
	CHECK(!table.Drawn(1, 0xFF000801, T0));
	table.Set(1, 0xFF000801, { .speed = 100.0f, .drawn = true }, T0);
	CHECK(table.Drawn(1, 0xFF000801, T0));
	CHECK(!table.Drawn(1, 0xFF000802, T0));  // another actor at that address
	CHECK(!table.Drawn(1, 0xFF000801, T0 + GaitDrive::FRESH + 1ms));  // left to its own AI
	table.Set(1, 0xFF000801, { .speed = 100.0f }, T0 + 1ms);
	CHECK(!table.Drawn(1, 0xFF000801, T0 + 1ms));  // its runner put it away: so may this game
	table.Set(1, 0xFF000801, { .drawn = true }, T0 + 2ms);
	table.Erase(1);
	CHECK(!table.Drawn(1, 0xFF000801, T0 + 2ms));
}
