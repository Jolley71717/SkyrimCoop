#include "Test.h"

#include "game/EngineDrive.h"
#include "game/StateBuffer.h"

// An actor moved along its path by the engine's own step (src/game/EngineDrive.h).

namespace
{
	using namespace std::chrono_literals;
	using EngineDrive::Snap;
	using EngineDrive::Vec;

	const EngineDrive::Clock::time_point T0{ 100s };

	bool Near(float a, float b, float a_by = 0.01f) { return std::abs(a - b) <= a_by; }
}

TEST("engine drive: a step ahead in the world is ahead in the actor's frame, whichever way it faces")
{
	constexpr float quarter = std::numbers::pi_v<float> / 2.0f;
	const auto      ahead = EngineDrive::ToLocal({ 10.0f, 0.0f, 0.0f }, quarter);  // facing +x, going +x
	CHECK(Near(ahead.x, 0.0f) && Near(ahead.y, 10.0f));
	const auto right = EngineDrive::ToLocal({ 10.0f, 0.0f, 0.0f }, 0.0f);  // facing +y, going +x
	CHECK(Near(right.x, 10.0f) && Near(right.y, 0.0f));
	for (const float heading : { 0.3f, 2.0f, 4.5f, -1.0f }) {
		const auto back = EngineDrive::ToWorld(EngineDrive::ToLocal({ 3.0f, -7.0f, 2.0f }, heading), heading);
		CHECK(Near(back.x, 3.0f) && Near(back.y, -7.0f) && Near(back.z, 2.0f));
	}
}

TEST("engine drive: it turns the short way round")
{
	CHECK(Near(EngineDrive::TurnBy(6.2f, 0.1f), 0.1832f));
	CHECK(Near(EngineDrive::TurnBy(0.1f, 6.2f), -0.1832f));
	CHECK(EngineDrive::TurnBy(NAN, 1.0f) == 0.0f);
}

TEST("engine drive: on its path it moves at the path's speed, across the ground only")
{
	const auto step = EngineDrive::Plan({ 0, 0, 0 }, { 0, 0, 40.0f }, { 0, 300.0f, 90.0f }, 0.02f);
	CHECK(Near(step.y, 6.0f) && Near(step.x, 0.0f) && step.z == 0.0f);
	const auto none = EngineDrive::Plan({ 0, 0, 0 }, { 5, 5, 0 }, { 0, 300.0f, 0 }, 0.0f);
	CHECK(none.Length() == 0.0f);
	CHECK(EngineDrive::Plan({ NAN, 0, 0 }, {}, {}, 0.02f).Length() == 0.0f);
}

TEST("engine drive: a body off its path is caught up with, no faster than the cap and never backwards at a run")
{
	Vec at{ 100.0f, 0, 0 };
	for (int i = 0; i < 120; ++i) {
		const auto step = EngineDrive::Plan(at, {}, {}, 1.0f / 60.0f);
		CHECK(step.Length() <= EngineDrive::DEFAULT.catchUpMax / 60.0f + 0.001f);
		at = at + step;
	}
	CHECK(at.LengthXY() < 1.0f);
	const auto ahead = EngineDrive::Plan({ 0, 100.0f, 0 }, {}, { 0, 60.0f, 0 }, 0.02f);
	CHECK(ahead.y >= -0.001f);
}

TEST("engine drive: what can't be caught up with is put in place")
{
	const Vec here{};
	CHECK(EngineDrive::Check(here, { 10, 0, 0 }, true, true, false) == Snap::kNone);
	CHECK(EngineDrive::Check(here, { 10, 0, 0 }, false, true, false) == Snap::kSpace);
	CHECK(EngineDrive::Check(here, { 10, 0, 0 }, true, false, false) == Snap::kBody);
	CHECK(EngineDrive::Check(here, { 200, 0, 0 }, true, true, false) == Snap::kFar);
	CHECK(EngineDrive::Check(here, { NAN, 0, 0 }, true, true, false) == Snap::kFar);
	CHECK(EngineDrive::Check(here, { 0, 0, -200 }, true, true, false) == Snap::kFarUp);
	CHECK(EngineDrive::Check(here, {}, true, true, true) == Snap::kStall);
}

TEST("engine drive: in the air a body may be further behind its friend's height; one whose friend's states stopped up there comes down")
{
	using EngineDrive::Height;
	const Vec here{};
	CHECK(EngineDrive::Check(here, { 0, 0, -200 }, true, true, false, Height::kAir) == Snap::kNone);
	CHECK(EngineDrive::Check(here, { 0, 0, -500 }, true, true, false, Height::kAir) == Snap::kFarUp);
	CHECK(EngineDrive::Check(here, { 0, 0, 900 }, true, true, false, Height::kHeld) == Snap::kNone);
	CHECK(EngineDrive::Check(here, { 200, 0, 900 }, true, true, false, Height::kHeld) == Snap::kFar);
	CHECK(EngineDrive::Check(here, { 0, 0, 200 }, true, true, false, Height::kGround) == Snap::kFarUp);
}

TEST("engine drive: only the actor a target was set for is moved, and only while it is set")
{
	EngineDrive::Table<int> table;
	table.Set(1, 0xFF000801, { { 0, 6.0f, 0 }, { 0, 300.0f, 0 }, 0.0f }, T0);
	CHECK(table.Take(1, 0xFF000801, {}, 0.0f, 0.02f, T0 + 10ms).has_value());
	CHECK(!table.Take(1, 0xFF000802, {}, 0.0f, 0.02f, T0 + 10ms).has_value());
	CHECK(!table.Take(2, 0xFF000801, {}, 0.0f, 0.02f, T0 + 10ms).has_value());
	CHECK(!table.Take(1, 0xFF000801, {}, 0.0f, 0.02f, T0 + 300ms).has_value());
	CHECK(table.Has(1, 0xFF000801, T0 + 10ms));
	CHECK(!table.Has(1, 0xFF000802, T0 + 10ms));
	CHECK(!table.Has(1, 0xFF000801, T0 + 300ms));
	table.Erase(1);
	CHECK(!table.Take(1, 0xFF000801, {}, 0.0f, 0.02f, T0).has_value());
}

TEST("engine drive: an actor the engine's step does not run for is found stalled, and one it does is not")
{
	EngineDrive::Table<int> table;
	for (auto t = 0ms; t <= 400ms; t += 20ms) {
		table.Set(1, 1, {}, T0 + t);
		table.Set(2, 2, {}, T0 + t);
		(void)table.Take(2, 2, {}, 0.0f, 0.02f, T0 + t);
		if (t == 200ms) {
			CHECK(!table.Stalled(1, 1, T0 + t));
		}
	}
	CHECK(table.Stalled(1, 1, T0 + 400ms));
	CHECK(!table.Stalled(2, 2, T0 + 400ms));
	// Set again after a gap (a jump placed it meanwhile): it starts over.
	table.Set(1, 1, {}, T0 + 2s);
	CHECK(!table.Stalled(1, 1, T0 + 2s));
}

// A friend running and turning, sent 20 times a second, drawn at 60 frames, moved by the planned steps alone.
TEST("engine drive: a body given only planned steps stays on a running friend's path")
{
	StateBuffer::Buffer buffer;
	Vec                 at;
	bool                started = false;
	float               worst = 0.0f;
	std::uint32_t       sequence = 0;
	const auto          pathAt = [](float s) { return Vec{ 400.0f * std::sin(s), 400.0f * (1.0f - std::cos(s)), 0.0f }; };  // 400 u/s
	auto                nextSend = 0.0f;
	for (int frame = 0; frame < 600; ++frame) {
		const float s = static_cast<float>(frame) / 60.0f;
		const auto  now = T0 + std::chrono::duration_cast<EngineDrive::Clock::duration>(std::chrono::duration<float>(s));
		if (s >= nextSend) {
			const auto            p = pathAt(s);
			Protocol::PlayerState state;
			state.sequence = ++sequence;
			state.worldspace = 0x3C;
			state.x = p.x;
			state.y = p.y;
			state.speed = 400.0f;
			state.sentMs = 1000 + static_cast<std::uint32_t>(s * 1000.0f);
			(void)buffer.Push(state, now);
			nextSend += 0.05f;
		}
		buffer.Frame(now);
		const auto sample = buffer.Sample(now);
		CHECK(sample.has_value());
		const Vec to{ sample->state.x, sample->state.y, 0.0f };
		if (!started || s < 1.0f) {
			at = to;
			started = true;
			continue;
		}
		worst = (std::max)(worst, (to - at).LengthXY());
		const auto way = buffer.PathVelocity(now);
		const auto step = EngineDrive::ToLocal(EngineDrive::Plan(at, to, { way[0], way[1], way[2] }, 1.0f / 60.0f), s);
		at = at + EngineDrive::ToWorld(step, s);
	}
	CHECK(worst < 12.0f);
}

TEST("engine drive: a body that stands away from where its friend stands is aside, one that still walks there is not")
{
	CHECK(EngineDrive::IsAside({ 17405, -47568, -159 }, { 17386, -47523, -87 }, {}));  // seen on the rig: under a rock its friend stood on
	CHECK(!EngineDrive::IsAside({ 0, 0, 0 }, { 20, 10, 5 }, {}));
	CHECK(!EngineDrive::IsAside({ 0, 0, 0 }, { 100, 0, 0 }, { 300, 0, 0 }));
	CHECK(EngineDrive::IsAside({ 0, 0, 0 }, { 10, 0, 100 }, { 300, 0, 0 }));         // its friend walks a roof above it
	CHECK(!EngineDrive::IsAside({ 0, 0, 0 }, { 10, 0, 100 }, { 300, 0, 0 }, true));  // ... but is only jumping
	CHECK(!EngineDrive::IsAside({ 0, 0, 0 }, { 0, 0, 100 }, {}, true));              // ... or hangs where their states stopped
}

TEST("engine drive: the step is told how fast and which way its friend goes, from where it faces")
{
	EngineDrive::Table<int> table;
	const auto              asked = [&](const Vec& a_velocity, float a_heading) {
		table.Set(1, 0xFF000801, { {}, a_velocity, a_heading }, T0);
		return *table.Take(1, 0xFF000801, {}, a_heading, 0.02f, T0);
	};
	constexpr float QUARTER = std::numbers::pi_v<float> / 2.0f;
	const auto      ahead = asked({ 0, 150, -300 }, 0.0f);  // north, facing north, falling
	CHECK(std::abs(ahead.speed - 150.0f) < 0.01f);
	CHECK(std::abs(ahead.direction) < 0.001f);
	CHECK(std::abs(asked({ 150, 0, 0 }, 0.0f).direction - QUARTER) < 0.001f);   // east, facing north: to its right
	CHECK(std::abs(asked({ 150, 0, 0 }, QUARTER).direction) < 0.001f);          // east, facing east
	CHECK(std::abs(asked({ -150, 0, 0 }, 0.0f).direction + QUARTER) < 0.001f);  // west: to its left
	const auto still = asked({ 0, 0, -300 }, QUARTER);
	CHECK(still.speed == 0.0f);
	CHECK(still.direction == 0.0f);
}

TEST("engine drive: a body a kill move left off its place goes there in a short while, slow at both ends, never in one frame")
{
	using namespace std::chrono_literals;
	// 62 u and a quarter turn off: what a run between two games had, all of it in one frame.
	constexpr float       QUARTER = std::numbers::pi_v<float> / 2.0f;
	const Vec             place{ 100, 200, 10 };
	EngineDrive::HandBack back;
	back.Held();
	Vec   at{ 162, 200, 14 };
	float heading = 6.2f + QUARTER;  // past the full circle: the short way round
	float most = 0.0f;
	float mostTurn = 0.0f;
	int   frames = 0;
	for (int i = 0; i < 60; ++i) {
		const auto  shift = back.Next(at, heading, place, 6.2f, T0 + i * 16ms);
		const Vec   next = place + shift.off;
		const float turned = 6.2f + shift.turn;
		if (i == 0) {
			CHECK((next - at).Length() < 0.01f);  // the first frame leaves it where it is
			CHECK(std::abs(EngineDrive::TurnBy(turned, heading)) < 0.001f);
		}
		most = (std::max)(most, (next - at).Length());
		mostTurn = (std::max)(mostTurn, std::abs(EngineDrive::TurnBy(heading, turned)));
		frames += (next - place).Length() > 0.0f ? 1 : 0;
		at = next;
		heading = turned;
	}
	CHECK(most < 6.0f);
	CHECK(mostTurn < 0.2f);
	CHECK(frames >= 10 && frames <= 25);
	CHECK((at - place).Length() == 0.0f);
	CHECK(heading == 6.2f);
}

TEST("engine drive: a body a kill move left goes along with a friend who walks on, and is on their path at the end")
{
	using namespace std::chrono_literals;
	EngineDrive::HandBack back;
	back.Held();
	Vec at{ 0, 80, 0 };
	for (int i = 0; i < 60; ++i) {
		const Vec place{ 0, 2.5f * static_cast<float>(i), 0 };  // 156 u a second, past where the move left it
		const Vec next = place + back.Next(at, 0.0f, place, 0.0f, T0 + i * 16ms).off;
		CHECK((next - at).Length() < 8.0f);
		at = next;
	}
	CHECK(at.y == 2.5f * 59.0f);
}

TEST("engine drive: what no kill move left, and what one left too far off, is put in place at once")
{
	using namespace std::chrono_literals;
	const auto first = [](const Vec& a_found, bool a_held) {
		EngineDrive::HandBack back;
		if (a_held) {
			back.Held();
		}
		return back.Next(a_found, 1.0f, {}, 0.0f, T0);
	};
	CHECK(first({ 60, 0, 0 }, true).off.x == 60.0f);
	CHECK(first({ 60, 0, 0 }, false).off.x == 0.0f);
	CHECK(first({ 60, 0, 0 }, false).turn == 0.0f);
	CHECK(first({ 200, 0, 0 }, true).off.x == 0.0f);
	CHECK(first({ 60, 0, 100 }, true).off.x == 0.0f);  // another floor
	CHECK(first({ NAN, 0, 0 }, true).off.x == 0.0f);
	CHECK(first({ 200, 0, 0 }, true).turn == 0.0f);
	// Taken by another move before it was there: from where that one leaves it.
	EngineDrive::HandBack back;
	back.Held();
	(void)back.Next({ 60, 0, 0 }, 0.0f, {}, 0.0f, T0);
	back.Held();
	CHECK(back.Next({ 0, 50, 0 }, 0.0f, {}, 0.0f, T0 + 100ms).off.y == 50.0f);
}

TEST("engine drive: how far off a kill move left a body is told once, too far off as well, and nothing when no move had it")
{
	EngineDrive::HandBack back;
	(void)back.Next({ 60, 0, 0 }, 0.0f, {}, 0.0f, T0);
	CHECK(!back.Took());
	back.Held();
	(void)back.Next({ 60, 0, -12 }, 1.0f, {}, 0.0f, T0);
	const auto left = back.Took();
	REQUIRE(left);
	CHECK(left->across == 60.0f);
	CHECK(left->up == -12.0f);
	CHECK(std::abs(left->turn - 1.0f) < 0.001f);
	CHECK(left->seconds > 0.0f);
	CHECK(!back.Took());
	back.Held();
	(void)back.Next({ 200, 0, 0 }, 0.0f, {}, 0.0f, T0);
	const auto beyond = back.Took();
	REQUIRE(beyond);
	CHECK(beyond->across == 200.0f);
	CHECK(beyond->seconds == 0.0f);
}

TEST("engine drive: a body well under its place is said to be low once it has come there after its way back, not while it trails on a slope")
{
	using namespace std::chrono_literals;
	// Its way back is over a second after T0.
	const auto over = [](EngineDrive::HandBack& a_back) {
		a_back.Held();
		(void)a_back.Next({ 60, 0, 0 }, 0.0f, {}, 0.0f, T0);
		CHECK(!a_back.Low({ 0, 0, -35 }, {}, true, T0 + 100ms));  // still on its way
		(void)a_back.Next({ 33, 0, 0 }, 0.0f, {}, 0.0f, T0 + 1s);
	};
	EngineDrive::HandBack slope;
	over(slope);
	CHECK(!slope.Low({ 33, 0, -21 }, {}, true, T0 + 1s));  // its steps trail: that is the slope
	CHECK(!slope.Low({ 5, 0, -3 }, {}, true, T0 + 1200ms));
	CHECK(!slope.Low({ 5, 0, -35 }, {}, true, T0 + 1300ms));  // answered
	EngineDrive::HandBack sunk;
	over(sunk);
	CHECK(!sunk.Low({ 33, 0, -25 }, {}, true, T0 + 1s));
	CHECK(!sunk.Low({ 5, 0, -25 }, {}, false, T0 + 1100ms));  // its friend is in the air: asked again
	CHECK(sunk.Low({ 5, 0, -25 }, {}, true, T0 + 1200ms));
	CHECK(!sunk.Low({ 5, 0, -25 }, {}, true, T0 + 1216ms));
	EngineDrive::HandBack late;
	over(late);
	CHECK(!late.Low({ 5, 0, -25 }, {}, true, T0 + 4s));
	EngineDrive::HandBack again;
	over(again);
	again.Held();
	CHECK(!again.Low({ 5, 0, -25 }, {}, true, T0 + 1100ms));  // another pair has it
	EngineDrive::HandBack above;
	over(above);
	CHECK(!above.Low({ 5, 0, 35 }, {}, true, T0 + 1100ms));  // it falls by itself
}

TEST("engine drive: a body put on its path in the air falls for as long as it falls, below the sea's height too")
{
	// The engine's own rule: its in-air state (+10C7CC0) notes a start only when it is higher than the one it has, and the
	// height fallen (+1064A70) is none for a start of 0. A fall of over a second with no height to it is ended in the air.
	const auto fallen = [](EngineDrive::Fall a_fall, float a_from, float a_to) {
		for (float z = a_from; z >= a_to; z -= 10.0f) {
			a_fall.start = (std::max)(a_fall.start, z);
		}
		return a_fall.start == 0.0f ? 0.0f : (std::max)(a_fall.start - a_to, 0.0f);
	};
	CHECK(fallen({}, -3700.0f, -4700.0f) == 0.0f);  // what SetPosition leaves (+6770A0): seen in the game, it hung in the air
	CHECK(fallen(EngineDrive::FallFrom({ 0, 0, -3700 }), -3700.0f, -4700.0f) == 1000.0f);
	CHECK(fallen(EngineDrive::FallFrom({ 0, 0, 5000 }), 5000.0f, 4000.0f) == 1000.0f);
	CHECK(EngineDrive::FallFrom({ 0, 0, -3700 }).time == 0.0f);
}
