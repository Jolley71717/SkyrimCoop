#include "Test.h"

#include "game/Gait.h"
#include "game/NpcRules.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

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

	using Results = std::vector<std::pair<std::string_view, bool>>;

	// Every event of a step taken, but those named.
	Results Answer(const Gait::Step& a_step, std::initializer_list<std::string_view> a_refused = {})
	{
		Results results;
		for (const auto event : a_step.events) {
			results.emplace_back(event, std::ranges::find(a_refused, event) == a_refused.end());
		}
		return results;
	}

	using Events = std::vector<std::string_view>;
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

	// From one to the other: the sprint's stop goes before the sneak (the game refuses it to one that sneaks), its start after.
	step = Gait::Next({ .moving = true, .sprinting = true }, Moving(100.0f, Protocol::kSneaking), false);
	CHECK((step.events == std::vector<std::string_view>{ "SprintStop", "SneakStart" }));
	step = Gait::Next(step.shown, Moving(500.0f, Protocol::kSprinting), false);
	CHECK((step.events == std::vector<std::string_view>{ "SneakStop", "SprintStart" }));

	// A jump on the move is the directional one, a jump standing still the standing one; landing ends both.
	const auto air = [](std::initializer_list<float> a_rises) {
		Gait::Air out;
		for (const float rise : a_rises) {
			out.See(true, rise);
		}
		return out;
	};
	step = Gait::Next(step.shown, Moving(300.0f), false);  // the sprint over before the jump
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

TEST("gait: a graph not told yet is asked for what its owner does now, never for a jump that is over")
{
	// a copy as the hook tells it each frame: its graph, its owner's state, whether the engine has it sneaking
	struct Copy
	{
		Gait::Shown shown;
		Gait::Told  told;
		Gait::Air   air;
		std::vector<std::string_view> Tell(const void* a_graph, const Protocol::PlayerState& a_state, bool a_sneaks, float a_rise = 0.0f)
		{
			if (told.New(a_graph)) {
				shown = Gait::Anew(a_sneaks, a_state);
				air = {};
			}
			air.See((a_state.flags & Protocol::kJumping) != 0, a_rise);
			const auto step = Gait::Next(shown, a_state, false, air);
			shown = step.shown;
			return step.events;
		}
	};
	using Events = std::vector<std::string_view>;
	const int  graphs[3]{};
	const auto sneaking = Moving(100.0f, Protocol::kSneaking);
	const auto sprinting = Moving(450.0f, Protocol::kSprinting);

	Copy copy;
	CHECK((copy.Tell(&graphs[0], sneaking, false) == Events{ "SneakStart" }));
	CHECK(copy.Tell(&graphs[0], sneaking, true).empty());                      // told once
	CHECK((copy.Tell(&graphs[1], sneaking, true) == Events{ "SneakStart" }));    // loaded again, still sneaking
	CHECK(copy.Tell(&graphs[1], sneaking, true).empty());
	CHECK(copy.Tell(&graphs[2], sprinting, true) == (Events{ "SneakStop", "SprintStart" }));  // by its state now
	CHECK(copy.Tell(&graphs[2], sprinting, false).empty());
	copy.told.Forget();  // let go of and taken on again: the same graph, sent back to its default state
	CHECK((copy.Tell(&graphs[2], sprinting, false) == Events{ "SprintStart" }));
	CHECK(copy.Tell(nullptr, sprinting, false).empty());  // no graph: nothing to tell

	// It went up on one graph and is down on the next: neither the jump nor its landing.
	Copy jumper;
	CHECK((jumper.Tell(&graphs[0], Moving(0.0f, Protocol::kJumping), false, 300.0f) == Events{ "JumpStandingStart" }));
	CHECK(jumper.Tell(&graphs[1], Moving(0.0f), false).empty());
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
	CHECK(Gait::Settle(rest.shown, Results{ { "SprintStop", false } }) == Gait::Shown{});
	CHECK(Gait::Settle(rest.shown, Results{ { "JumpLand", false }, { "SneakStop", false }, { "SprintStop", false } }) == Gait::Shown{});
	const auto go = Gait::Next(Gait::Shown{}, Moving(450.0f, Protocol::kSprinting), false);
	const auto walked = Gait::Settle(go.shown, Results{ { "SprintStart", false } });
	CHECK(walked.moving);
	CHECK(!walked.sprinting);
	const auto again = Gait::Next(walked, Moving(450.0f, Protocol::kSprinting), false);
	REQUIRE(again.events.size() == 1);
	CHECK(again.events[0] == "SprintStart");
	CHECK(Gait::Settle(go.shown, Answer(go)) == go.shown);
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
	CHECK(!watch.Check(true, false, t0 + 2500ms));  // its friend stopped: counted anew
	CHECK(!watch.Check(true, true, t0 + 3300ms));   // and again as they walk on
	CHECK(watch.Check(true, true, t0 + 4300ms));
}

TEST("gait: a graph held while its friend stands is freed after two seconds, so it is free before the next walk")
{
	Gait::StuckWatch watch;
	using namespace std::chrono_literals;
	const auto       t0 = Gait::StuckWatch::Clock::time_point{};
	CHECK(!watch.Check(true, false, t0));
	CHECK(!watch.Check(true, false, t0 + 1900ms));
	CHECK(watch.Check(true, false, t0 + 2000ms));
	CHECK(!watch.Check(true, false, t0 + 2010ms));
	CHECK(watch.Check(true, false, t0 + 4010ms));   // still held: tried again
	CHECK(!watch.Check(false, false, t0 + 5000ms));
	CHECK(!watch.Check(true, false, t0 + 5100ms));
	CHECK(!watch.Check(false, false, t0 + 6000ms));  // it ended by itself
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

TEST("gait: a stand-in's sneak, sprint and jump are the engine's actions, and its fall and landing are the engine's to show")
{
	CHECK(Gait::TellerOf("JumpDirectionalStart") == Gait::Teller::kJump);
	CHECK(Gait::TellerOf("JumpStandingStart") == Gait::Teller::kJump);
	for (const auto event : { "JumpFall", "JumpFallDirectional", "JumpLand", "JumpLandDirectional", "JumpLandEnd" }) {
		CHECK(Gait::TellerOf(event) == Gait::Teller::kEngine);
	}
	CHECK(Gait::TellerOf("SneakStart") == Gait::Teller::kSneak);
	CHECK(Gait::TellerOf("SneakStop") == Gait::Teller::kSneak);
	CHECK(Gait::TellerOf("SprintStart") == Gait::Teller::kSprint);
	CHECK(Gait::TellerOf("SprintStop") == Gait::Teller::kSprint);
	CHECK(Gait::TellerOf("IdleForceDefaultState") == Gait::Teller::kGraph);
}

// ---- what else has hold of a stand-in ----

TEST("gait: the engine's step carries a stand-in on its feet and in the air: not seated, not in water")
{
	CHECK(Gait::EngineWalks({}));
	CHECK(!Gait::EngineWalks({ .seated = true }));
	CHECK(!Gait::EngineWalks({ .swimming = true }));
	CHECK(Gait::EngineWalks({ .inAir = true }));
	CHECK(Gait::EngineWalks({ .acting = true }));  // a swing on the move is carried along its path too
}

TEST("gait: an attack's, a chair's, a swim's or a jump's animation is never cut off, nor its gait told again")
{
	CHECK(Gait::MayCorrect({}));
	CHECK(!Gait::MayCorrect({ .seated = true }));
	CHECK(!Gait::MayCorrect({ .swimming = true }));
	CHECK(!Gait::MayCorrect({ .inAir = true }));
	CHECK(!Gait::MayCorrect({ .acting = true }));
	CHECK(Gait::ACTED > Gait::STUCK);  // else a power attack could be taken for a pose that stuck
	CHECK(Gait::ACTED > Gait::STUCK_STANDING);
}

// ---- in water, and what a graph turned away ----

TEST("gait: a friend who swims out into the water is shown swimming, with no swim event (the engine's swim start is the action's)")
{
	auto walking = Gait::Next({}, Moving(150.0f), false);
	walking.shown = Gait::Settle(walking.shown, Answer(walking));
	const auto in = Gait::Next(walking.shown, Moving(120.0f, Protocol::kSwimming), false);
	CHECK(in.events.empty());
	CHECK(in.speed == 120.0f);
	CHECK(in.shown.swimming);
	CHECK(in.shown.moving);
	CHECK(Gait::Next(in.shown, Moving(120.0f, Protocol::kSwimming), false).events.empty());
	const auto out = Gait::Next(in.shown, Moving(150.0f), false);
	CHECK(out.events.empty());
	CHECK(!out.shown.swimming);
}

TEST("gait: a sprint is said again in the new mode; a jump never shows in the water")
{
	auto step = Gait::Next({}, Moving(450.0f, Protocol::kSprinting), false);
	step = Gait::Next(step.shown, Moving(450.0f, Protocol::kSprinting | Protocol::kSwimming), false);
	CHECK((step.events == Events{ "SprintStart" }));

	// A sneak is no walk mode: it is not said again.
	step = Gait::Next({}, Moving(100.0f, Protocol::kSneaking), false);
	step = Gait::Next(step.shown, Moving(100.0f, Protocol::kSneaking | Protocol::kSwimming), false);
	CHECK(step.events.empty());

	// A state that says both in the air and swimming (a dive's first frame) shows the swim, never a jump.
	Gait::Air jumping;
	jumping.See(true, 300.0f);
	const auto splash = Gait::Next({}, Moving(300.0f, Protocol::kJumping | Protocol::kSwimming), false, jumping);
	CHECK(!splash.shown.inAir);
	CHECK(!Has(splash, "JumpDirectionalStart"));
	CHECK(!Has(splash, "JumpStandingStart"));
}

TEST("gait: a friend whose states stopped coming in the water stays in it, its legs stopped")
{
	const auto step = Gait::Next({}, Moving(150.0f, Protocol::kSwimming), false);
	const auto held = Gait::Next(step.shown, Moving(150.0f, Protocol::kSwimming), true);
	CHECK(held.events.empty());
	CHECK(held.speed == 0.0f);  // which is what has the engine stop its legs
	CHECK(held.shown.swimming);
}

TEST("gait: an event the graph turns away is sent again alone, not with the frame's others")
{
	// A sneak and a jump started together; the jump turned away.
	Gait::Air jumping;
	jumping.See(true, 300.0f);
	const auto step = Gait::Next({}, Moving(100.0f, Protocol::kSneaking | Protocol::kJumping), false, jumping);
	const auto settled = Gait::Settle(step.shown, Answer(step, { "JumpDirectionalStart" }));
	CHECK(settled.sneaking);
	CHECK(settled.moving);
	CHECK(!settled.inAir);
	const auto again = Gait::Next(settled, Moving(100.0f, Protocol::kSneaking | Protocol::kJumping), false, jumping);
	CHECK((again.events == Events{ "JumpDirectionalStart" }));

	// Each start rolls back its own part; a stop turned away had nothing to stop.
	auto shown = Gait::Settle({ .moving = true, .sprinting = true }, Results{ { "SprintStart", false } });
	CHECK(!shown.sprinting);
	CHECK(shown.moving);
	shown = Gait::Settle({ .sneaking = true }, Results{ { "SneakStart", false } });
	CHECK(!shown.sneaking);
	shown = Gait::Settle({ .inAir = true }, Results{ { "JumpStandingStart", false } });
	CHECK(!shown.inAir);
	// All taken: as the step said.
	CHECK(Gait::Settle(step.shown, Answer(step)) == step.shown);
}

TEST("gait: a copy's graph that turns a walk event away is not asked again (a creature may have no sneak at all)")
{
	const auto step = Gait::Next({}, Moving(100.0f, Protocol::kSneaking), false);
	const auto settled = Gait::Settle(step.shown, Answer(step, { "SneakStart" }), false);
	CHECK(settled == step.shown);
	CHECK(Gait::Next(settled, Moving(100.0f, Protocol::kSneaking), false).events.empty());
}

TEST("gait: the actor state's movement bits follow what is shown; never the swimming bit (SetSwimming's alone)")
{
	const auto bits = [](const Protocol::PlayerState& a_state, bool = true) {
		return Gait::Bits(Gait::Next({}, a_state, false), a_state);
	};
	CHECK((bits(Moving(150.0f)) == Gait::MoveBits{ .walking = true, .forward = true }));
	CHECK((bits(Moving(350.0f)) == Gait::MoveBits{ .running = true, .forward = true }));
	CHECK((bits(Moving(500.0f, Protocol::kSprinting)) == Gait::MoveBits{ .sprinting = true, .forward = true }));
	CHECK((bits(Moving(0.0f, Protocol::kSneaking)) == Gait::MoveBits{}));  // sneaking is SetSneaking's alone
	CHECK(bits(Moving(0.0f)) == Gait::MoveBits{});
	// In water the walk's bits as on land: the swimming bit is the engine's (Water::SwimPlaced).
	CHECK((bits(Moving(100.0f, Protocol::kSwimming), false) == Gait::MoveBits{ .walking = true, .forward = true }));
}

TEST("gait: a swimmer under water is pitched as it swims, held to 75 degrees; at the surface or on land it is level")
{
	const auto radians = [](float a_degrees) { return a_degrees * std::numbers::pi_v<float> / 180.0f; };
	auto       state = Moving(100.0f, Protocol::kSwimming | Protocol::kUnderwater);
	state.pitch = -40;  // looking down: diving
	REQUIRE(Gait::DivePitch(state).has_value());
	CHECK(std::fabs(*Gait::DivePitch(state) - radians(40.0f)) < 1e-5f);  // down is positive in the game's x
	state.pitch = 30;
	CHECK(std::fabs(*Gait::DivePitch(state) - -radians(30.0f)) < 1e-5f);
	state.pitch = -90;
	CHECK(std::fabs(*Gait::DivePitch(state) - radians(Gait::MAX_DIVE_DEGREES)) < 1e-5f);
	state.pitch = 90;
	CHECK(std::fabs(*Gait::DivePitch(state) - -radians(Gait::MAX_DIVE_DEGREES)) < 1e-5f);

	state.flags = Protocol::kSwimming;  // at the surface
	CHECK(!Gait::DivePitch(state));
	state.flags = Protocol::kUnderwater;  // the flag with no swim (never sent so): level
	CHECK(!Gait::DivePitch(state));
	state.flags = Protocol::kNone;
	CHECK(!Gait::DivePitch(state));
}

TEST("gait: a copy is pitched as it flies or dives and level in every other state, so none keeps an old pitch")
{
	const auto radians = [](float a_degrees) { return a_degrees * std::numbers::pi_v<float> / 180.0f; };
	auto       state = Moving(300.0f, Protocol::kFlying);
	state.pitch = 20;  // a dragon climbing
	CHECK(std::fabs(Gait::CopyPitch(state) - -radians(20.0f)) < 1e-5f);
	state.flags = Protocol::kSwimming | Protocol::kUnderwater;
	state.pitch = -40;  // diving
	CHECK(std::fabs(Gait::CopyPitch(state) - radians(40.0f)) < 1e-5f);

	// Every way out of those is level, whatever pitch the state still carries: the dragon landed, the swimmer came up,
	// or the swimmer's runner moved it from under water straight onto the shore (no sample at the surface between).
	state.pitch = -40;
	for (const auto flags : { std::uint8_t{ Protocol::kNone }, std::uint8_t{ Protocol::kSwimming }, std::uint8_t{ Protocol::kUnderwater },
			 std::uint8_t{ Protocol::kSneaking }, std::uint8_t{ Protocol::kJumping } }) {
		state.flags = flags;
		CHECK(Gait::CopyPitch(state) == 0.0f);
	}
	state.flags = Protocol::kFlying | Protocol::kSwimming | Protocol::kUnderwater;  // a flyer's own pitch comes first
	state.pitch = 10;
	CHECK(std::fabs(Gait::CopyPitch(state) - -radians(10.0f)) < 1e-5f);
}

TEST("gait: a swimmer the engine's update moved off its height is counted; on land, or within 8 units, it is not")
{
	const auto swimming = Moving(100.0f, Protocol::kSwimming);
	CHECK(Gait::Refloat(swimming, -200.0f, -150.0f));  // floated up 50
	CHECK(Gait::Refloat(swimming, -200.0f, -230.0f));
	CHECK(!Gait::Refloat(swimming, -200.0f, -195.0f));
	CHECK(!Gait::Refloat(swimming, -200.0f, -200.0f));
	CHECK(Gait::Refloat(swimming, -200.0f, std::numeric_limits<float>::quiet_NaN()));
	CHECK(!Gait::Refloat(Moving(100.0f), -200.0f, -100.0f));  // on land the engine's own update stands
}

TEST("gait: no event Gait sends is one a copy also plays from its runner's actions (it would come twice)")
{
	for (const auto event : { std::string_view{ "moveStart" }, std::string_view{ "moveStop" }, Gait::SNEAK_START, Gait::SNEAK_STOP, Gait::SPRINT_START, Gait::SPRINT_STOP, Gait::JUMP_MOVING,
			 Gait::JUMP_STANDING, Gait::JUMP_FALL, Gait::JUMP_FALL_MOVING, Gait::JUMP_LAND, Gait::JUMP_LAND_MOVING, Gait::JUMP_LAND_END }) {
		CHECK(!NpcRules::Replayed(event));
	}
}

TEST("gait: the engine's idle-driven event is kept from a stand-in, its walk's events are not")
{
	CHECK(Gait::KeptFrom("StartIdleAnimationDriven"));
	CHECK(Gait::KeptFrom("startidleanimationdriven"));  // the game's strings are one whatever their case
	CHECK(!Gait::KeptFrom("StartAnimationDriven"));
	CHECK(!Gait::KeptFrom("moveStart"));
	CHECK(!Gait::KeptFrom(""));
}

TEST("gait: a stand-in does nothing of an NPC's own, but sits and plays the idles it is given by name")
{
	using Gait::Act;
	for (const auto act : { Act::kPose, Act::kWarning, Act::kTalking, Act::kListening, Act::kPathStart, Act::kPathEnd }) {
		CHECK(Gait::ActKept(act, false, false));
	}
	CHECK(!Gait::ActKept(Act::kPose, true, false));  // a kill move
	CHECK(!Gait::ActKept(Act::kPose, false, true));  // the chair's own idles
	for (const auto act : { Act::kWarning, Act::kTalking, Act::kListening, Act::kPathStart, Act::kPathEnd }) {
		CHECK(Gait::ActKept(act, true, true));
	}
}

TEST("gait: a friend's look is given to its stand-in's graph as the game gives its own player's, up positive")
{
	const auto radians = [](float a_degrees) { return a_degrees * std::numbers::pi_v<float> / 180.0f; };
	auto       state = Moving(0.0f);
	state.pitch = Protocol::PackPitch(30.0f);  // looking up, as LocalPlayer sends it (minus the angle x)
	CHECK(std::fabs(Gait::LookPitch(state) - radians(30.0f)) < 1e-5f);
	// The graph's Pitch the engine makes of it (the channel's own scale): the friend's degrees again.
	CHECK(std::fabs(Gait::LookPitch(state) * Gait::GRAPH_DEGREES - 30.0f) < 1e-3f);
	state.pitch = Protocol::PackPitch(-75.0f);  // down
	CHECK(std::fabs(Gait::LookPitch(state) * Gait::GRAPH_DEGREES - -75.0f) < 1e-3f);
	// Drawn or not, in water or not: the player's own graph has it in every state.
	state.flags = Protocol::kSwimming | Protocol::kUnderwater;
	CHECK(std::fabs(Gait::LookPitch(state) - radians(-75.0f)) < 1e-5f);
	state.pitch = 0;
	CHECK(Gait::LookPitch(state) == 0.0f);
}
