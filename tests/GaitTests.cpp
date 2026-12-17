#include "Test.h"

#include "game/Gait.h"

#include <algorithm>

// What a stand-in's graph is told so its legs do what its friend's do (src/game/Gait.h).

namespace
{
	Protocol::PlayerState Moving(float a_speed, std::uint8_t a_flags = Protocol::kNone)
	{
		Protocol::PlayerState state;
		state.speed = a_speed;
		state.flags = a_flags;
		return state;
	}

	bool Has(const Gait::Step& a_step, std::string_view a_event)
	{
		return std::ranges::find(a_step.events, a_event) != a_step.events.end();
	}
}

TEST("gait: a friend who starts walking gives the stand-in a speed, and one who stops none")
{
	const auto start = Gait::Next({}, Moving(150.0f), false);
	CHECK(start.events.empty());  // the engine starts and stops the walk by the speed
	CHECK(start.shown.moving);
	CHECK(start.speed == 150.0f);

	// Walking on: nothing new to say, the speed set.
	const auto on = Gait::Next(start.shown, Moving(160.0f), false);
	CHECK(on.events.empty());
	CHECK(on.speed == 160.0f);

	const auto stop = Gait::Next(on.shown, Moving(0.0f), false);
	CHECK(stop.events.empty());
	CHECK(stop.speed == 0.0f);
}

TEST("gait: sprinting, sneaking and a jump each start and end with their own event")
{
	auto step = Gait::Next({}, Moving(450.0f, Protocol::kSprinting), false);
	CHECK(Has(step, "SprintStart"));
	step = Gait::Next(step.shown, Moving(300.0f), false);
	CHECK(step.events == std::vector<std::string_view>{ "SprintStop" });

	step = Gait::Next(step.shown, Moving(300.0f, Protocol::kSneaking), false);
	CHECK(step.events == std::vector<std::string_view>{ "SneakStart" });
	step = Gait::Next(step.shown, Moving(300.0f), false);
	CHECK(step.events == std::vector<std::string_view>{ "SneakStop" });

	// A jump on the move is the directional one, a jump standing still the standing one; landing ends both.
	const auto air = [](std::initializer_list<float> a_rises) {
		Gait::Air out;
		for (const float rise : a_rises) {
			out.See(true, rise);
		}
		return out;
	};
	step = Gait::Next(step.shown, Moving(300.0f, Protocol::kJumping), false, air({ 300.0f }));
	CHECK(step.events == std::vector<std::string_view>{ "JumpDirectionalStart" });
	step = Gait::Next(step.shown, Moving(300.0f), false);
	CHECK(step.events == std::vector<std::string_view>{ "JumpLandEnd" });  // no speed down: no landing pose
	const auto standing = Gait::Next({}, Moving(0.0f, Protocol::kJumping), false, air({ 300.0f }));
	CHECK(standing.events == std::vector<std::string_view>{ "JumpStandingStart" });
	// the top of a jump is still the jump, and how hard it lands is its fastest way down, a walker's and a stander's
	CHECK(Gait::Next(standing.shown, Moving(0.0f, Protocol::kJumping), false, air({ 300.0f, 0.0f })).events.empty());
	CHECK(Gait::Next(standing.shown, Moving(0.0f), false, air({ 300.0f, -300.0f, -10.0f })).events == std::vector<std::string_view>{ "JumpLand" });
	CHECK(Gait::Next(standing.shown, Moving(300.0f), false, air({ 300.0f, -300.0f })).events == std::vector<std::string_view>{ "JumpLandDirectional" });
	// a slip off a rock or a step down is neither a jump nor a landing; a real fall is a fall
	const auto slip = Gait::Next({}, Moving(300.0f, Protocol::kJumping), false, air({ 100.0f, -250.0f }));
	CHECK(slip.events.empty());
	CHECK(!slip.shown.inAir);
	CHECK(Gait::Next(slip.shown, Moving(300.0f), false, air({ -250.0f })).events.empty());
	CHECK(Gait::Next({}, Moving(300.0f, Protocol::kJumping), false, air({ -400.0f })).events == std::vector<std::string_view>{ "JumpFallDirectional" });
	CHECK(Gait::Next({}, Moving(0.0f, Protocol::kJumping), false, air({ -400.0f })).events == std::vector<std::string_view>{ "JumpFall" });
	// a fall before the last landing is not counted to the next
	Gait::Air twice;
	twice.See(true, -600.0f);
	twice.See(false, 0.0f);
	twice.See(true, -50.0f);
	CHECK(twice.fall == 50.0f);
}

TEST("gait: a friend whose states stopped coming stands: legs, sprint and jump stop, a sneak stays")
{
	Gait::Air jumping;
	jumping.See(true, 300.0f);
	auto step = Gait::Next({}, Moving(450.0f, Protocol::kSprinting | Protocol::kSneaking), false);
	step = Gait::Next(step.shown, Moving(450.0f, Protocol::kSprinting | Protocol::kSneaking | Protocol::kJumping), false, jumping);
	const auto held = Gait::Next(step.shown, Moving(450.0f, Protocol::kSprinting | Protocol::kSneaking | Protocol::kJumping), true);
	CHECK(Has(held, "SprintStop"));
	CHECK(Has(held, "JumpLandEnd"));
	CHECK(!Has(held, "SneakStop"));
	CHECK(held.speed == 0.0f);
	CHECK(!held.shown.moving);
	CHECK(held.shown.sneaking);
}

TEST("gait: the direction is the fraction of a turn the state packed")
{
	auto state = Moving(200.0f);
	state.direction = 64;  // a quarter turn: strafing right
	CHECK(Gait::Next({}, state, false).direction == 0.25f);
}

TEST("gait: a stop the graph turns away is done, a start it turns away is sent again")
{
	const Gait::Shown sprinting{ .moving = true, .sprinting = true };
	const auto        rest = Gait::Next(sprinting, Moving(0.0f), false);
	CHECK(Gait::After(sprinting, rest.shown, { "SprintStop" }) == Gait::Shown{});
	CHECK(Gait::After(sprinting, rest.shown, { "JumpLand", "SprintStop" }) == Gait::Shown{});
	const auto go = Gait::Next(Gait::Shown{}, Moving(450.0f, Protocol::kSprinting), false);
	const auto walked = Gait::After(Gait::Shown{}, go.shown, { "SprintStart" });
	CHECK(walked.moving);
	CHECK(!walked.sprinting);
	const auto again = Gait::Next(walked, Moving(450.0f, Protocol::kSprinting), false);
	REQUIRE(again.events.size() == 1);
	CHECK(again.events[0] == "SprintStart");
	CHECK(Gait::After(Gait::Shown{}, go.shown, {}) == go.shown);
}

TEST("gait: a graph an animation holds a second into a walk is stuck, once each time")
{
	Gait::StuckWatch watch;
	using namespace std::chrono_literals;
	const auto       t0 = Gait::StuckWatch::Clock::time_point{};
	CHECK(!watch.Check(true, true, t0));
	CHECK(!watch.Check(true, true, t0 + 900ms));
	CHECK(watch.Check(true, true, t0 + 1000ms));
	CHECK(!watch.Check(true, true, t0 + 1010ms));
	CHECK(!watch.Check(false, true, t0 + 1500ms));  // free for a moment: counted from the start again
	CHECK(!watch.Check(true, true, t0 + 2100ms));
	CHECK(!watch.Check(true, false, t0 + 2500ms));  // a pose while it stands is no harm
	CHECK(!watch.Check(true, true, t0 + 3300ms));
}

TEST("gait: a sneak or sprint the graph does not show is told again, three times at most")
{
	using namespace std::chrono_literals;
	Gait::DriftWatch watch;
	const auto       t0 = Gait::DriftWatch::Clock::time_point{};
	CHECK(!watch.Check(true, false, t0));
	CHECK(!watch.Check(true, false, t0 + 600ms));  // still on its way into it
	CHECK(watch.Check(true, false, t0 + 700ms));
	CHECK(!watch.Check(true, false, t0 + 1300ms));
	CHECK(watch.Check(true, false, t0 + 1400ms));
	CHECK(watch.Check(true, false, t0 + 2100ms));
	CHECK(!watch.Check(true, false, t0 + 9000ms));  // it does not take it
	CHECK(!watch.Check(false, true, t0 + 9100ms));  // told the other thing: counted anew
	CHECK(watch.Check(false, true, t0 + 9800ms));
	CHECK(!watch.Check(false, false, t0 + 9900ms));
	CHECK(!watch.Check(false, true, t0 + 10000ms));
}

TEST("gait: the engine's idle-driven event is kept from a stand-in, its walk's events are not")
{
	CHECK(Gait::KeptFrom("StartIdleAnimationDriven"));
	CHECK(Gait::KeptFrom("startidleanimationdriven"));  // the game's strings are one whatever their case
	CHECK(!Gait::KeptFrom("StartAnimationDriven"));
	CHECK(!Gait::KeptFrom("moveStart"));
	CHECK(!Gait::KeptFrom(""));
}
