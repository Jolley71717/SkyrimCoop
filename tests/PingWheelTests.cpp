#include "Test.h"

#include "SourceTree.h"
#include "game/LookHold.h"
#include "game/PingRules.h"
#include "game/PingWheel.h"

#include <chrono>
#include <limits>
#include <optional>

// The wheel a held ping key opens (src/game/PingWheel.h), and what the key's strokes are to it (PingRules::StepOf).

using namespace std::chrono_literals;

namespace
{
	using PingWheel::Choice;
	using PingWheel::Wheel;

	Wheel Opened(bool a_answer = true)
	{
		Wheel wheel;
		wheel.Open(a_answer);
		return wheel;
	}
}

TEST("ping wheel: it opens on going here, and a hand that rests or shakes a little leaves it there")
{
	Wheel wheel;
	CHECK(!wheel.IsOpen());
	wheel.Mouse(500, 0);  // not open: nothing is chosen
	CHECK(wheel.Chosen() == Choice::kGoing);
	wheel.Open(true);
	CHECK(wheel.IsOpen());
	CHECK(wheel.Chosen() == Choice::kGoing);
	wheel.Mouse(20, 5);
	wheel.Mouse(-30, 10);
	wheel.Stick(0.3f, -0.2f);
	CHECK(wheel.Chosen() == Choice::kGoing);
	CHECK(PingWheel::MeaningOf(wheel.Chosen()) == std::optional{ PingGestures::Meaning::kGoing });
	wheel.Close();
	CHECK(!wheel.IsOpen());
}

TEST("ping wheel: the mouse chooses by where it went, y down, and turning back counts at once however far it went")
{
	auto wheel = Opened();
	wheel.Mouse(60, 5);
	CHECK(wheel.Chosen() == Choice::kEnemy);
	wheel.Mouse(100000, 0);
	wheel.Mouse(-200, 0);
	CHECK(wheel.Chosen() == Choice::kAnswer);
	wheel.Mouse(80, 110);
	CHECK(wheel.Chosen() == Choice::kLook);
	wheel.Mouse(0, -230);
	CHECK(wheel.Chosen() == Choice::kGoing);
	for (int i = 0; i < 12; ++i) {  // little by little
		wheel.Mouse(20, 9);
	}
	CHECK(wheel.Chosen() == Choice::kEnemy);
	wheel.Mouse(-110, 0);  // to about the middle: the last choice stays
	CHECK(wheel.Chosen() == Choice::kEnemy);
}

TEST("ping wheel: a stick chooses by its direction, y up, and let go it leaves its choice")
{
	auto wheel = Opened();
	wheel.Stick(0.0f, -1.0f);
	CHECK(wheel.Chosen() == Choice::kLook);
	wheel.Stick(0.0f, 0.0f);
	CHECK(wheel.Chosen() == Choice::kLook);
	wheel.Stick(-0.9f, 0.1f);
	CHECK(wheel.Chosen() == Choice::kAnswer);
	wheel.Stick(0.7f, 0.2f);
	CHECK(wheel.Chosen() == Choice::kEnemy);
	wheel.Stick(0.1f, 0.6f);
	CHECK(wheel.Chosen() == Choice::kGoing);
}

TEST("ping wheel: on the line between two the choice does not flicker")
{
	auto wheel = Opened();
	wheel.Stick(0.72f, 0.70f);
	CHECK(wheel.Chosen() == Choice::kGoing);
	wheel.Stick(0.9f, 0.3f);
	CHECK(wheel.Chosen() == Choice::kEnemy);
	wheel.Stick(0.70f, 0.72f);
	CHECK(wheel.Chosen() == Choice::kEnemy);
}

TEST("ping wheel: on my way cannot be chosen with no friend's ping to answer, and makes no ping")
{
	auto wheel = Opened(false);
	CHECK(!wheel.CanAnswer());
	wheel.Stick(1.0f, 0.0f);
	wheel.Stick(-1.0f, 0.0f);
	CHECK(wheel.Chosen() == Choice::kEnemy);
	wheel.Open(true);  // opened again: nothing is left from before
	CHECK(wheel.CanAnswer());
	CHECK(wheel.Chosen() == Choice::kGoing);
	wheel.Mouse(-60, 0);
	CHECK(wheel.Chosen() == Choice::kAnswer);
	CHECK(!PingWheel::MeaningOf(Choice::kAnswer));
	CHECK(PingWheel::MeaningOf(Choice::kEnemy) == std::optional{ PingGestures::Meaning::kEnemy });
	CHECK(PingWheel::MeaningOf(Choice::kLook) == std::optional{ PingGestures::Meaning::kLook });
}

TEST("ping wheel: numbers that are none choose nothing and spoil no later move")
{
	auto wheel = Opened();
	for (const float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
		wheel.Mouse(bad, 0);
		wheel.Mouse(0, bad);
		wheel.Stick(bad, 0);
		wheel.Stick(0, bad);
	}
	CHECK(wheel.Chosen() == Choice::kGoing);
	wheel.Mouse(60, 0);
	CHECK(wheel.Chosen() == Choice::kEnemy);
}

TEST("ping key: a hold opens the wheel, letting go says what is chosen; taps are no matter of the wheel's")
{
	using PingRules::Stroke;
	using PingRules::WheelStep;
	using What = Stroke::What;
	const auto START = PingRules::Clock::time_point{} + 100s;
	PingGestures::Key key;
	bool              open = false, may = true;
	const auto        step = [&](What a_what, PingRules::Clock::duration a_at, PingRules::Clock::duration a_held = {}) {
		const Stroke stroke{ a_what, START + a_at, a_held };
		const auto   touch = PingRules::Feel(key, stroke);
		const auto   out = PingRules::StepOf(open, may, stroke, touch);
		open = out == WheelStep::kOpen || (open && out == WheelStep::kNothing);
		return out;
	};
	// A tap and a double tap.
	CHECK(step(What::kDown, 0ms) == WheelStep::kNothing);
	CHECK(step(What::kStill, 100ms, 100ms) == WheelStep::kNothing);
	CHECK(step(What::kUp, 150ms, 150ms) == WheelStep::kTouch);
	CHECK(step(What::kDown, 250ms) == WheelStep::kTouch);
	CHECK(step(What::kUp, 300ms, 50ms) == WheelStep::kNothing);
	// A hold.
	CHECK(step(What::kDown, 5s) == WheelStep::kNothing);
	CHECK(step(What::kStill, 5399ms, 399ms) == WheelStep::kNothing);
	CHECK(step(What::kStill, 5400ms, 400ms) == WheelStep::kOpen);
	CHECK(step(What::kStill, 6s, 1s) == WheelStep::kNothing);
	CHECK(step(What::kUp, 7s, 2s) == WheelStep::kSay);
	// A window that is not in front any more, and a release that was never seen.
	(void)step(What::kDown, 10s);
	CHECK(step(What::kStill, 10500ms, 500ms) == WheelStep::kOpen);
	CHECK(step(What::kLost, 11s) == WheelStep::kCallOff);
	CHECK(step(What::kUp, 12s, 2s) == WheelStep::kNothing);
	(void)step(What::kDown, 20s);
	CHECK(step(What::kStill, 20500ms, 500ms) == WheelStep::kOpen);
	CHECK(step(What::kDown, 22s) == WheelStep::kCallOff);
	CHECK(step(What::kUp, 22100ms, 100ms) == WheelStep::kTouch);  // and that one is a tap of its own
	// Let go before a frame could say that it was held, and where the wheel cannot be up: a ping at once, as ever.
	(void)step(What::kDown, 30s);
	CHECK(step(What::kUp, 30500ms, 500ms) == WheelStep::kTouch);
	may = false;
	(void)step(What::kDown, 40s);
	CHECK(step(What::kStill, 40500ms, 500ms) == WheelStep::kTouch);
	CHECK(step(What::kUp, 41s, 1s) == WheelStep::kNothing);
}

TEST("ping wheel: a key that is not heard of for half a second is let go of")
{
	const auto START = PingRules::Clock::time_point{} + 100s;
	CHECK(!PingRules::KeyIsSilent(START, START));
	CHECK(!PingRules::KeyIsSilent(START, START + 499ms));
	CHECK(PingRules::KeyIsSilent(START, START + 500ms));
}

TEST("look hold: it gives back what it took, once, and never turns on what it did not turn off")
{
	bool     enabled = true;
	LookHold hold;
	hold.GiveBack();  // took nothing
	CHECK(enabled);
	CHECK(!hold.Holds());
	hold.Take(&enabled);
	CHECK(!enabled);
	CHECK(hold.Holds());
	hold.Take(&enabled);  // again: still ours to give back
	hold.GiveBack();
	CHECK(enabled);
	CHECK(!hold.Holds());

	enabled = false;  // somebody else's
	hold.Take(&enabled);
	CHECK(!hold.Holds());
	hold.GiveBack();
	CHECK(!enabled);
	enabled = true;
	hold.Take(&enabled);
	hold.GiveBack();
	enabled = false;
	hold.GiveBack();  // and nothing is left of an earlier one
	CHECK(!enabled);
	hold.Take(nullptr);
	CHECK(!hold.Holds());
}

TEST("look hold: every way out of the wheel gives the look back, and nothing else touches the handler's flag")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto body = [](const std::string& a_code, const std::string& a_name) {
		const auto from = a_code.find(a_name);
		return from == std::string::npos ? std::string{} : a_code.substr(from, 900);
	};
	int named = 0;
	for (const auto& [name, code] : SourceTree::Code(*root, "src")) {
		for (auto at = code.find("inputEventHandlingEnabled"); at != std::string::npos; at = code.find("inputEventHandlingEnabled", at + 1)) {
			++named;
			CHECK(name == "src/game/Pings.cpp");
		}
		if (name == "src/game/Pings.cpp") {
			CHECK(body(code, "void CloseWheel()").contains("lookHeld.GiveBack();"));
			CHECK(body(code, "void CallOff()").contains("CloseWheel();"));
			CHECK(body(code, "void Clear()").contains("CloseWheel();"));
			// closed nowhere but there
			const auto closes = code.find("wheel.Close();");
			CHECK(closes != std::string::npos && code.find("wheel.Close();", closes + 1) == std::string::npos);
		}
		if (name == "src/game/GameThread.cpp") {  // a tick that fails before the pings' part is reached, each time
			const auto  tick = body(code, "void GuardedTick()");
			const auto  first = tick.find("Pings::CallOff();");
			CHECK(first != std::string::npos && tick.find("Pings::CallOff();", first + 1) != std::string::npos);
		}
		if (name == "src/main.cpp") {
			CHECK(body(code, "void LeaveWorld()").contains("Pings::CallOff();"));
		}
	}
	CHECK(named == 1);
}
