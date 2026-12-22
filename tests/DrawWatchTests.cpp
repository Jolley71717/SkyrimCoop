#include "Test.h"

#include "game/DrawWatchRules.h"
#include "game/StandInRules.h"

#include <chrono>
#include <optional>
#include <string>

// A stand-in's and a copy's draw or sheathe cut off before its animation ended it (src/game/DrawWatchRules.h), with the
// rules around it that ask for one (StandInRules::DrawFix, FinishWish), against a small model of what the engine does.

using namespace std::chrono_literals;

namespace
{
	using StandInRules::Weapon;
	using Clock = std::chrono::steady_clock;

	// The engine's weapon state of an actor (Actor::DrawWeaponMagicHands, +675930): what each ask does, and what the end of
	// the animation does. An animation cut off ends nothing.
	struct Engine
	{
		Weapon                           state = Weapon::kSheathed;
		std::optional<Clock::time_point> ends;            // when the animation's own event comes; none: cut off, or none on
		bool                             refuses = false;  // its graph takes no draw and no sheathe now
		static constexpr auto            TAKES = 800ms;

		void Told(bool a_draw, Clock::time_point a_now)
		{
			if (a_draw) {
				if (state == Weapon::kDrawing || state == Weapon::kDrawn) {
					return;
				}
				if (state == Weapon::kWantToSheathe) {
					state = Weapon::kDrawn;
					return;
				}
			} else {
				if (state == Weapon::kSheathing || state == Weapon::kSheathed) {
					return;
				}
				if (state == Weapon::kWantToDraw) {
					state = Weapon::kSheathed;
					return;
				}
			}
			state = refuses ? (a_draw ? Weapon::kWantToDraw : Weapon::kWantToSheathe) : (a_draw ? Weapon::kDrawing : Weapon::kSheathing);
			ends = refuses ? std::nullopt : std::optional{ a_now + TAKES };
		}
		void CutOff() { ends.reset(); }  // a stagger, a knock-down, a seat: the draw's animation is left, its event never comes
		void Ended(bool a_taken)         // DrawWatch's: drawn, or sheathed when the graph would not take ActionForceEquip
		{
			state = a_taken ? Weapon::kDrawn : Weapon::kSheathed;
			ends.reset();
		}
		void Update(Clock::time_point a_now)
		{
			if (ends && a_now >= *ends) {
				state = state == Weapon::kDrawing ? Weapon::kDrawn : Weapon::kSheathed;
				ends.reset();
			}
		}
	};

	// A stand-in with every rule that asks for its draw, one update each 16 ms, as RemotePlayers runs them.
	struct StandIn
	{
		Engine                engine;
		StandInRules::DrawFix fix;
		DrawWatchRules::Watch watch;
		Clock::time_point     now = Clock::time_point{} + 1h;
		bool                  forceTaken = true;
		bool                  free = true;

		void Run(bool a_friendDrawn, Clock::duration a_for)
		{
			for (const auto until = now + a_for; now < until; now += 16ms) {
				engine.Update(now);
				if (fix.Due(a_friendDrawn, engine.state, true, now) != StandInRules::DrawFix::Ask::kNone) {
					engine.Told(a_friendDrawn, now);
				}
				if (watch.Due(engine.state, true, free, now)) {
					engine.Ended(forceTaken);
				}
				if (const auto wish = StandInRules::FinishWish(engine.state, a_friendDrawn)) {
					engine.Told(*wish, now);
				}
			}
		}
	};
}

TEST("draw: one cut off half-way (a stagger, a knock-down, a seat) is ended, and the friend's weapon is out")
{
	for (const auto when : { 0ms, 100ms, 700ms }) {
		for (const bool taken : { true, false }) {
			StandIn s;
			s.forceTaken = taken;
			s.Run(true, 16ms + when);
			REQUIRE(s.engine.state == Weapon::kDrawing);
			s.engine.CutOff();
			s.Run(true, 2900ms - when);
			CHECK(s.engine.state == Weapon::kDrawing);  // not before the time the game gives its own player
			s.Run(true, 10s);
			CHECK(s.engine.state == Weapon::kDrawn);
			CHECK(s.watch.stuck == 1);
		}
	}
}

TEST("draw: a sheathe cut off half-way is ended too, and the weapon goes away")
{
	for (const bool taken : { true, false }) {
		StandIn s;
		s.forceTaken = taken;
		s.Run(true, 2s);
		REQUIRE(s.engine.state == Weapon::kDrawn);
		s.Run(false, 100ms);
		REQUIRE(s.engine.state == Weapon::kSheathing);
		s.engine.CutOff();
		s.Run(false, 12s);
		CHECK(s.engine.state == Weapon::kSheathed);
	}
}

TEST("draw: one the graph turns away is asked again until it takes it, with nothing ended for it")
{
	StandIn s;
	s.engine.refuses = true;
	s.Run(true, 5s);
	CHECK(s.engine.state == Weapon::kWantToDraw);
	s.engine.refuses = false;
	s.Run(true, 2s);
	CHECK(s.engine.state == Weapon::kDrawn);
	CHECK(s.watch.stuck == 0);
}

TEST("draw: a friend who draws and puts away again and again has none of theirs ended for them")
{
	StandIn s;
	for (int i = 0; i < 40; ++i) {
		s.Run(i % 2 == 0, 300ms);  // each cut short by the next
	}
	s.Run(true, 3s);
	CHECK(s.engine.state == Weapon::kDrawn);
	CHECK(s.watch.stuck == 0);
}

TEST("draw watch: the time runs from the weapon state's last change, not while its 3D, graph or equip is not there")
{
	using W = DrawWatchRules::Watch;
	const auto t = Clock::time_point{} + 1h;
	const auto run = [](W& a_watch, Clock::time_point a_from, Clock::duration a_for, bool a_there, bool a_free) {
		int due = 0;
		for (auto now = a_from; now < a_from + a_for; now += 100ms) {
			due += a_watch.Due(Weapon::kDrawing, a_there, a_free, now) ? 1 : 0;
		}
		return due;
	};
	W loading;  // an equip still loading for 5 s holds the draw: the limit starts after it
	CHECK(run(loading, t, 5s, false, true) == 0);
	CHECK(run(loading, t + 5s, 2900ms, true, true) == 0);
	CHECK(run(loading, t + 7900ms, 1s, true, true) == 1);

	W seated;  // on the floor or in a chair: at once when it is up again
	CHECK(run(seated, t, 5s, true, false) == 0);
	CHECK(seated.Due(Weapon::kDrawing, true, true, t + 5s));

	W paused;  // a game that stood still for a minute: its animation stood still with it
	CHECK(run(paused, t, 1s, true, true) == 0);
	CHECK(!paused.Due(Weapon::kDrawing, true, true, t + 1min));
	CHECK(run(paused, t + 1min + 100ms, 2800ms, true, true) == 0);
	CHECK(run(paused, t + 1min + 2900ms, 1s, true, true) == 1);
}

TEST("draw watch: only a draw or a sheathe under way is ended: not one there, put away, or only wanted")
{
	for (const auto state : { Weapon::kSheathed, Weapon::kWantToDraw, Weapon::kDrawing, Weapon::kDrawn, Weapon::kWantToSheathe, Weapon::kSheathing }) {
		DrawWatchRules::Watch watch;
		bool                  due = false;
		for (auto now = Clock::time_point{} + 1h; now < Clock::time_point{} + 1h + 10s; now += 100ms) {
			due = watch.Due(state, true, true, now) || due;
		}
		CHECK(due == (state == Weapon::kDrawing || state == Weapon::kSheathing));
	}
}
