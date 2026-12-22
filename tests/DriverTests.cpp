#include "Test.h"

#include "DevLine.h"

// describe's driver (DevLine::DriverOf): who moved an actor last frame, the engine's movement step or a placement of ours,
// from the ticks since each (ActorEngine::DrivenOf); the fast lane's `expect engine <ref> driver ...` reads it.

TEST("describe driver: a placement in the frame is the driver, even with a step; a step alone is the engine's")
{
	using DevLine::Driver;
	CHECK((DevLine::DriverOf(1, 1) == Driver{ "placed", true, true }));
	CHECK((DevLine::DriverOf(0, 1) == Driver{ "placed", true, true }));
	CHECK((DevLine::DriverOf(1, 40) == Driver{ "engine", false, true }));
	CHECK((DevLine::DriverOf(1, std::nullopt) == Driver{ "engine", false, true }));
	CHECK((DevLine::DriverOf(std::nullopt, 1) == Driver{ "placed", true, false }));
	// neither in the last frame: it stood, or nothing updates it (the player, whose step is not hooked)
	CHECK((DevLine::DriverOf(2, 2) == Driver{ "none", false, false }));
	CHECK((DevLine::DriverOf(std::nullopt, std::nullopt) == Driver{ "none", false, false }));
	CHECK(DevLine::Age(std::nullopt) == "none");
	CHECK(DevLine::Age(3) == "3");
}
