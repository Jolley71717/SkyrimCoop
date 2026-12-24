#include "Test.h"

#include "RestBook.h"

#include "Text.h"
#include "game/ClockRules.h"
#include "game/MenuModel.h"
#include "game/RestRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <string>

// Sleep and wait together (docs/DESIGN.md), this game's side without the game: src/game/RestRules.h, the clock's part of it
// (src/game/ClockRules.h) and the menu's rows. The messages and the server: tests/RestTests.cpp.

using namespace std::chrono_literals;

namespace
{
	using namespace RestRules;

	constexpr std::uint32_t US = 1;
	const Clock::time_point T0 = Clock::time_point{} + 100s;

	// Player 2's ask for 8 hours; we have not answered.
	State Asked(std::uint8_t a_phase = State::kAsking)
	{
		return State{ .ask = 7, .asker = 2, .hours = 8, .phase = a_phase, .by = 1, .seconds = 60, .players = { { US, Word::kNone, Block::kFree }, { 2, Word::kYesRest, Block::kFree } } };
	}

	State Ended(std::uint8_t a_end, std::uint32_t a_by = 0)
	{
		auto state = Asked(State::kEnded);
		state.end = a_end;
		state.by = a_by;
		return state;
	}

	bool Near(double a_is, double a_wanted, double a_within) { return std::fabs(a_is - a_wanted) <= a_within; }

	std::string NameIt(std::uint32_t a_player) { return a_player == 2 ? "Bo" : "Cy"; }

	Protocol::ClockState Owner(float a_hour, float a_days)
	{
		return Protocol::ClockState{ .playerId = 2, .gameHour = a_hour, .daysPassed = a_days, .timeScale = 20.0f };
	}
}

TEST("rest rules: our Sleep/Wait menu stays only alone, or once everyone agreed to our own rest")
{
	CHECK(GateOf(0, std::nullopt, US, false) == Gate::kAlone);
	CHECK(GateOf(1, std::nullopt, US, false) == Gate::kShut);
	auto state = Asked();
	state.players[0].word = Word::kYesRest;
	CHECK(GateOf(1, state, US, false) == Gate::kShut);  // not everyone yet
	state.phase = State::kOpen;
	CHECK(GateOf(1, state, US, false) == Gate::kAgreed);
	CHECK(GateOf(1, state, US, true) == Gate::kShut);  // once each
	state.phase = State::kResting;
	CHECK(GateOf(1, state, US, false) == Gate::kAgreed);
	state.players[0].word = Word::kYes;  // agreed to the hours, not to rest
	CHECK(GateOf(1, state, US, false) == Gate::kShut);
	state.phase = State::kPassed;
	CHECK(GateOf(1, state, 2, false) == Gate::kShut);
}

TEST("rest rules: a menu that is up goes when its ask is over, and outlives only a word that crossed it")
{
	CHECK(MayStay(Asked(State::kResting), 7, 100s));
	CHECK(MayStay(Asked(State::kOpen), 7, 100s));
	CHECK(MayStay(Asked(State::kAsking), 7, 1s));
	CHECK(!MayStay(Asked(State::kAsking), 7, CROSSED));
	CHECK(!MayStay(Asked(State::kResting), 6, 1s));
	CHECK(!MayStay(Ended(State::kUnused), 7, 1s));
	CHECK(!MayStay(std::nullopt, 7, 1s));

	Shutter shutter;
	CHECK(shutter.Due(T0));
	CHECK(!shutter.Due(T0 + 100ms));
	CHECK(shutter.Due(T0 + SHUT_EVERY));
	CHECK(!shutter.Due(T0 + SHUT_FOR));  // it does not go: left alone
	shutter.Reset();
	CHECK(shutter.Due(T0 + SHUT_FOR));
}

TEST("rest rules: what keeps our player, and when it is said")
{
	CHECK(BlockOf({}) == Block::kFree);
	CHECK(BlockOf({ .menu = true }) == Block::kMenu);
	CHECK(BlockOf({ .talk = true, .menu = true }) == Block::kTalk);
	CHECK(BlockOf({ .fight = true, .talk = true }) == Block::kFight);
	CHECK(BlockOf({ .down = true, .fight = true }) == Block::kDown);
	CHECK(BlockOf({ .world = false, .down = true }) == Block::kLoading);

	SelfSayer self;
	CHECK(self.Due(7, Block::kFree, T0));  // each new ask is told at once, free or not
	CHECK(!self.Due(7, Block::kFree, T0 + SELF_AGAIN - 1ms));
	CHECK(self.Due(7, Block::kFree, T0 + SELF_AGAIN));  // said again: silence is not free
	CHECK(self.Due(7, Block::kFight, T0 + 10s));
	CHECK(!self.Due(7, Block::kFree, T0 + 10s + 100ms));  // a flicker waits
	CHECK(self.Due(7, Block::kFree, T0 + 10s + SELF_EVERY));
	CHECK(self.Due(8, Block::kFree, T0 + 10s + SELF_EVERY + 1ms));
}

TEST("rest rules: a notice waits until the player can see it")
{
	CHECK(Sees(Block::kFree));
	CHECK(Sees(Block::kFight));
	CHECK(!Sees(Block::kLoading));
	CHECK(!Sees(Block::kMenu));
	CHECK(!Sees(Block::kTalk));
}

TEST("rest rules: each turn of an ask is said once, in words that exist")
{
	const auto said = [](const std::optional<State>& a_was, const State& a_now, std::uint32_t a_us = US, bool a_agrees = false, bool a_key = true) {
		std::uint32_t openSaid = 0;
		const auto notice = NoticeOf(a_was, a_now, a_us, a_agrees, a_key, openSaid);
		if (notice) {
			CHECK(std::ranges::any_of(Text::English(), [&](const auto& a_entry) { return a_entry.key == notice->key; }));
		}
		return notice ? std::string{ notice->key } : std::string{};
	};
	CHECK(said(std::nullopt, Asked()) == "rest.asked");
	CHECK(said(std::nullopt, Asked(), US, false, false) == "rest.asked_menu");
	CHECK(said(std::nullopt, Asked(), US, true) == "rest.agreed_self");
	CHECK(said(std::nullopt, Asked(), 2) == "rest.sent");
	CHECK(said(Asked(), Asked()).empty());
	CHECK(said(Asked(), Asked(State::kOpen)) == "rest.open");
	CHECK(said(Asked(), Asked(State::kOpen), 2) == "rest.open_us");
	CHECK(said(Asked(State::kOpen), Asked()).empty());
	CHECK(said(Asked(State::kOpen), Asked(State::kResting)).empty());
	auto passed = Asked(State::kPassed);
	passed.passed = 7.9f;
	CHECK(said(Asked(State::kResting), passed) == "rest.passed");
	std::uint32_t openSaid = 0;
	CHECK(NoticeOf(std::nullopt, passed, US, false, true, openSaid)->hours == 8);
	CHECK(said(passed, passed).empty());  // the same hours, given to a new owner of the clock
	CHECK(said(Asked(), Ended(State::kRefused, 3)) == "rest.refused");
	CHECK(said(Asked(), Ended(State::kRefused, US)) == "rest.refused_us");
	CHECK(said(Asked(), Ended(State::kNoAnswer)) == "rest.no_answer");
	CHECK(said(Asked(), Ended(State::kGivenUp, 2)) == "rest.given_up");
	CHECK(said(Asked(), Ended(State::kGivenUp, 2), 2) == "rest.given_up_us");
	CHECK(said(Asked(), Ended(State::kLeft, 2)) == "rest.given_up");
	CHECK(said(Asked(), Ended(State::kUnused)) == "rest.unused");
	auto soon = Ended(State::kTooSoon);
	soon.ask = 0;
	soon.seconds = 30;
	CHECK(said(Asked(), soon) == "rest.too_soon");
	auto next = Asked();
	next.ask = 8;
	CHECK(said(Asked(), next) == "rest.asked");
	CHECK(Said(*NoticeOf(std::nullopt, Asked(), US, false, true, openSaid), NameIt, "F6").find("Bo asks to sleep or wait (hours: 8). Press F6") == 0);
}

TEST("rest rules: the menu says whose ask it is, who is waited for and why")
{
	auto state = Asked();
	state.players.push_back({ 3, Word::kYes, Block::kFight });
	const auto lines = Lines(state, US, NameIt, 42);
	CHECK(lines == "Bo asks to sleep or wait. Hours: 8. Seconds left: 42.\nWaiting for: you, Cy (in a fight)");
	CHECK(Lines(state, 2, NameIt, -3).find("You ask to sleep or wait. Hours: 8. Seconds left: 0.") == 0);
	CHECK(Lines(Asked(State::kResting), US, NameIt, 0) == Text::Get("rest.running"));
	CHECK(Lines(Asked(State::kOpen), US, NameIt, 0).find("Everyone agreed. Bo can") == 0);
	for (const auto block : { Block::kFight, Block::kTalk, Block::kMenu, Block::kLoading, Block::kDown }) {
		CHECK(Text::Get(WhyKey(block)) != WhyKey(block));
	}
	CHECK(WhyKey(Block::kUnknown).empty());
	state.players = { { US, Word::kYes, Block::kFree }, { 3, Word::kYes, Block::kUnknown } };  // agreed, its game gone quiet
	CHECK(Lines(state, US, NameIt, 42).ends_with("\nWaiting for: Cy"));
}

TEST("rest rules: that everyone agreed is said once an ask, however often its players are free, busy and free again")
{
	std::uint32_t        openSaid = 0;
	std::optional<State> was;
	int                  said = 0;
	for (int i = 0; i < 6; ++i) {
		auto now = Asked(i % 2 == 0 ? State::kAsking : State::kOpen);
		now.ask = i < 4 ? 7 : 8;
		const auto notice = NoticeOf(was, now, US, false, true, openSaid);
		said += notice && notice->key == "rest.open" ? 1 : 0;
		was = now;
	}
	CHECK(said == 2);  // ask 7 and ask 8
}

TEST("rest rules: the clock's owner moves by what is left of the hours, whatever it rested or ran itself")
{
	Passing passing;
	CHECK(passing.Left(7, 8.0f, 10.0) == 8.0);  // heard of no beginning: all of them
	passing.Began(7, 10.0);
	passing.Began(7, 10.2);  // the first counts
	CHECK(Near(passing.Left(7, 8.0f, 10.0 + 3.0 / 24.0), 5.0, 1e-6));
	CHECK(Near(passing.Since(7, 10.0 + 3.0 / 24.0), 3.0, 1e-6));
	CHECK(passing.Left(7, 8.0f, 10.0 + 9.0 / 24.0) == 0.0);
	CHECK(passing.Left(7, 8.0f, 9.0) == 8.0);
	CHECK(passing.Left(8, 8.0f, 10.5) == 8.0);  // another ask's hours are not this one's
	passing.Began(8, 10.5);
	CHECK(Near(passing.Since(8, 10.5 + 1.0 / 24.0), 1.0, 1e-6));
	passing.Loaded(50.0);  // another save: its clock has none of them
	CHECK(passing.Left(8, 8.0f, 50.0) == 8.0);
	passing.Reset();
	passing.Loaded(3.0);
	CHECK(passing.Left(8, 8.0f, 4.0) == 8.0);
}

TEST("rest rules: a menu nobody agreed to goes at once, and one that all did stays until its hours are up")
{
	OwnMenu none;
	none.Open(0, 0);
	CHECK(none.Over(std::nullopt, 0.0, T0));
	CHECK(none.Ended(0.0, 0.0) == OwnMenu::End{});  // shut before its hours: nothing happened, nothing is said

	OwnMenu own;
	own.Open(7, 8);
	CHECK(!own.Over(Asked(State::kOpen), 0.0, T0));
	CHECK(!own.Over(Asked(State::kOpen), 0.0, T0 + 60s));  // the hours are being chosen
	CHECK(own.Started());
	CHECK(!own.Started());  // said once
	CHECK(own.Runs());
	CHECK(!own.Over(Asked(State::kResting), 7.5, T0 + 61s));
	CHECK(own.Over(Asked(State::kResting), 8.0, T0 + 62s));
	CHECK((own.Ended(8.0, 8.0) == OwnMenu::End{ .ask = 7, .done = 8.0 }));
	CHECK(own.Ended(8.0, 8.0) == OwnMenu::End{});  // the stop event, then the menu gone: once
	CHECK(!own.Runs());

	OwnMenu cancelled;
	cancelled.Open(7, 8);
	CHECK(cancelled.Started());
	CHECK((cancelled.Ended(0.0, 0.4) == OwnMenu::End{ .ask = 7 }));  // none of our own, whatever passed since the first rest
}

TEST("rest rules: somebody busy as the hours are chosen shuts the menu, not at the first blink")
{
	OwnMenu own;
	own.Open(7, 8);
	CHECK(!own.Over(Asked(State::kOpen), 0.0, T0));
	CHECK(!own.Over(Asked(State::kAsking), 0.0, T0 + 20s));
	CHECK(!own.Over(Asked(State::kOpen), 0.0, T0 + 22s));  // free again
	CHECK(!own.Over(Asked(State::kAsking), 0.0, T0 + 24s));
	CHECK(own.Over(Asked(State::kAsking), 0.0, T0 + 24s + CROSSED));
	CHECK(!own.Started());  // the press crossed our word to go: nobody's agreed rest
	CHECK(own.Over(Asked(State::kOpen), 0.0, T0 + 28s));
	CHECK((own.Ended(0.5, 0.5) == OwnMenu::End{ .excess = 0.5 }));
}

TEST("rest rules: a rest that runs when its ask is over is shut; its hours count when the server had taken it for one")
{
	OwnMenu taken;
	taken.Open(7, 8);
	CHECK(taken.Started());
	CHECK(!taken.Over(Asked(State::kResting), 1.0, T0));
	CHECK(taken.Over(Ended(State::kUnused), 3.0, T0 + 1s));
	CHECK((taken.Ended(3.0, 3.0) == OwnMenu::End{ .ask = 7, .done = 3.0 }));

	OwnMenu late;  // the server did not take the begin: somebody was in a fight by then
	late.Open(7, 8);
	CHECK(late.Started());
	CHECK(!late.Over(Asked(State::kAsking), 0.5, T0));
	CHECK(late.Over(Asked(State::kAsking), 1.0, T0 + CROSSED));
	CHECK((late.Ended(1.0, 1.0) == OwnMenu::End{ .excess = 1.0 }));

	OwnMenu quick;  // over before the server's word came
	quick.Open(7, 1);
	CHECK(quick.Started());
	CHECK(!quick.Over(Asked(State::kOpen), 0.5, T0));
	CHECK((quick.Ended(1.0, 1.0) == OwnMenu::End{ .ask = 7, .done = 1.0 }));
}

TEST("rest rules: one who begins after the first rest ends when the agreed hours are up, not after their own full count")
{
	// The owner rested 3 of the 8 hours before our menu came up, and our clock followed them.
	Passing passing;
	passing.Began(7, 10.0);
	OwnMenu own;
	own.Open(7, 8);
	CHECK(own.Started());
	const double from = 10.0 + 3.0 / 24.0;
	double       slept = 0.0;
	while (slept < 24.0 && !own.Over(Asked(State::kResting), passing.Since(7, from + slept / 24.0), T0)) {
		slept += 0.25;
	}
	CHECK(slept == 5.0);
	const auto end = own.Ended(slept, passing.Since(7, from + slept / 24.0));
	CHECK(Near(end.done, 8.0, 1e-6));  // as the owner's clock counts them
	CHECK(Near(end.excess, 0.0, 1e-6));

	OwnMenu over;  // it could not be shut in time: what is over the agreed hours is its own
	over.Open(7, 8);
	CHECK(over.Started());
	const auto more = over.Ended(7.0, 10.0);
	CHECK(more.done == 8.0);
	CHECK(more.excess == 2.0);
}

TEST("rest rules: after our own rest the owner's clock is waited for, longer than the server gives it")
{
	CHECK(CATCH_UP > RestBook::PASS_WITHIN);
	auto passed = Asked(State::kPassed);
	passed.passed = 8.0f;
	passed.by = 2;
	const auto stopped = [] {
		Hold hold;
		hold.Rested(7, 8.0, T0);
		return hold;
	};
	const auto rested = [&] {  // and the game has run on for STOP_SETTLES
		auto hold = stopped();
		for (auto at = Clock::duration::zero(); at <= STOP_SETTLES; at += SETTLE_STEP) {
			hold.Tick(true, T0 + at);
		}
		return hold;
	};
	Hold hold;
	CHECK(!hold.Holds(Asked(State::kResting), US, 14.0, -8.0, T0));  // we did not rest
	hold = rested();
	CHECK(hold.Holds(Asked(State::kOpen), US, 14.0, -8.0, T0 + 10s));  // the server's word has yet to come
	CHECK(hold.Holds(Asked(State::kResting), US, 14.0, -8.0, T0 + 100s));
	CHECK(hold.Holds(passed, US, 14.0, -8.0, T0 + 101s));
	CHECK(hold.Holds(passed, US, 14.0, -8.0, T0 + 101s + RestBook::PASS_WITHIN));
	CHECK(!hold.Holds(passed, US, 14.0, -0.1, T0 + 102s));  // it came to ours
	CHECK(!hold.Holds(passed, US, 14.0, -8.0, T0 + 103s));  // over for good

	hold = rested();
	CHECK(hold.Holds(passed, US, 14.0, -8.0, T0 + 10s));
	CHECK(!hold.Holds(passed, US, 14.0, -8.0, T0 + 10s + CATCH_UP));  // back within the day
	hold = rested();
	CHECK(!hold.Holds(Ended(State::kUnused), US, 14.0, -8.0, T0 + 10s));  // nothing will come: back at once
	hold = rested();
	CHECK(!hold.Holds(passed, US, 14.0, 5.0, T0 + 10s));  // others rested longer: followed at once
	hold = rested();
	passed.by = US;
	CHECK(!hold.Holds(passed, US, 14.0, -8.0, T0 + 10s));  // the session's clock is ours

	// Nothing moves it just after the stop, whatever is heard: the game still reckons with it.
	hold = stopped();
	CHECK(hold.Settling(T0));
	CHECK(hold.Holds(Ended(State::kUnused), US, 14.0, 5.0, T0));
	CHECK(!rested().Holds(Ended(State::kUnused), US, 14.0, 5.0, T0 + STOP_SETTLES));
	CHECK(!Hold{}.Settling(T0));
}

TEST("rest rules: the time after a stop counts only while the game runs, and ends in any case")
{
	CHECK(SETTLES_MOST < RestBook::PASS_WITHIN);
	// Ticks of 50 ms from a_from to a_to seconds after the stop, the game running or not.
	const auto run = [](Hold& a_hold, int a_from, int a_to, bool a_runs) {
		for (int at = a_from * 1000 + 50; at <= a_to * 1000; at += 50) {
			a_hold.Tick(a_runs, T0 + std::chrono::milliseconds{ at });
		}
		return a_hold.Settling(T0 + std::chrono::seconds{ a_to });
	};
	Hold hold;
	hold.Rested(7, 8.0, T0);
	CHECK(run(hold, 0, 4, true));
	CHECK(!run(hold, 4, 5, true));

	hold = {};
	hold.Rested(7, 8.0, T0);
	CHECK(run(hold, 0, 1, true));
	CHECK(run(hold, 1, 21, false));  // the inventory, opened right after waking
	CHECK(hold.Holds(Ended(State::kUnused), US, 14.0, 5.0, T0 + 21s));
	CHECK(run(hold, 21, 24, true));
	CHECK(!run(hold, 24, 25, true));
	CHECK(!hold.Holds(Ended(State::kUnused), US, 14.0, 5.0, T0 + 25s));

	hold = {};
	hold.Rested(7, 8.0, T0);  // a frame that hung for 20 seconds, as on a loading screen
	hold.Tick(true, T0 + 20s);
	CHECK(hold.Settling(T0 + 20s));

	hold = {};
	hold.Rested(7, 8.0, T0);  // a menu left open
	const int most = static_cast<int>(SETTLES_MOST / 1s);
	CHECK(run(hold, 0, most - 1, false));
	CHECK(!run(hold, most - 1, most, false));

	hold = {};
	hold.Rested(7, 8.0, T0);
	CHECK(!run(hold, 0, 6, true));
	hold.Rested(7, 8.0, T0 + 6s);  // another stop: counted anew
	CHECK(hold.Settling(T0 + 7s));
}

TEST("rest rules: a friend who slept past midnight is not thrown a day ahead by a host who sits in a menu")
{
	// 22:00 to 6:00 on our own day 40; the host's clock stands at 22:00 of its day 3 for a long time, goes quiet, then moves.
	for (const bool agreed : { true, false }) {
		ClockRules::Follower friendOf;
		float                hour = 22.0f;
		double               days = 40.0 + 22.0 / 24.0;
		auto                 host = Owner(22.0f, 3.0f + 22.0f / 24.0f);
		CHECK(!friendOf.Follow(host, hour, days));
		hour = 6.0f;
		days += 8.0 / 24.0;
		auto passed = Asked(State::kPassed);
		passed.passed = 8.0f;
		passed.by = 2;
		Hold hold;
		hold.Rested(agreed ? 7 : 0, 8.0, T0);
		double     moved = 0.0;
		const auto tick = [&](int a_second, bool a_heard = true) {
			hold.Tick(true, T0 + std::chrono::seconds{ a_second });
			const auto ahead = a_heard ? std::optional{ friendOf.Ahead(host, hour, days, hold.Hours()) } : std::nullopt;
			if (!hold.Holds(passed, US, hour, ahead, T0 + std::chrono::seconds{ a_second }) && a_heard) {
				if (const auto set = friendOf.Follow(host, hour, days)) {
					moved += set->days * 24.0 + friendOf.Left();
				}
			}
		};
		for (int second = 0; second < 600; ++second) {
			tick(second, second < 100 || second > 160);
		}
		CHECK(moved == 0.0);
		host = Owner(6.0f, 4.25f);
		tick(601);
		CHECK(moved == 0.0);  // eight hours in all
		CHECK(friendOf.lineUps == 1u);
	}
}

TEST("clock: how far an owner not heard before is behind is told from its hour and the hours we rested")
{
	ClockRules::Follower follower;
	(void)follower.Follow(Owner(10.0f, 3.0f), 10.0f, 40.0);
	auto next = Owner(22.0f, 90.0f);
	CHECK(Near(follower.Ahead(Owner(10.0f, 3.0f), 18.0f, 40.0 + 8.0 / 24.0, 8.0), -8.0, 1e-4));
	next.playerId = 3;
	CHECK(Near(follower.Ahead(next, 6.0f, 40.0, 8.0), -8.0, 1e-4));
	CHECK(Near(follower.Ahead(next, 13.0f, 40.0, 15.0), -15.0, 1e-4));
	CHECK(Near(follower.Ahead(next, 13.0f, 40.0, 8.0), 9.0, 1e-4));  // no rest of ours can be why: it is ahead
}

TEST("rest rules: what our player tried is opened again once, when all agreed, they are free and still there")
{
	const Place bedside{ 0x3C, 100.0f, 200.0f, 50.0f };
	const Place away{ 0x3C, 100.0f, 200.0f + TRIED_NEAR + 1.0f, 50.0f };
	auto        asking = Asked();
	asking.players[0].word = Word::kYesRest;
	auto open = asking;
	open.phase = State::kOpen;
	const auto tried = [&](Clock::time_point a_seen = T0) {
		Reopen reopen;
		reopen.Try(Tried::kBed, bedside, T0);
		CHECK(reopen.Due(std::nullopt, US, true, false, bedside, T0) == Tried::kNone);
		CHECK(reopen.Due(asking, US, true, false, bedside, a_seen) == Tried::kNone);
		return reopen;
	};
	auto reopen = tried();
	CHECK(reopen.Due(open, US, false, false, bedside, T0 + 200s) == Tried::kNone);  // not free yet
	CHECK(reopen.Due(open, US, true, false, bedside, T0 + 201s) == Tried::kBed);
	CHECK(reopen.Due(open, US, true, false, bedside, T0 + 202s) == Tried::kNone);
	reopen.Try(Tried::kWait, bedside, T0 + 203s);
	CHECK(reopen.Due(open, US, true, false, bedside, T0 + 203s) == Tried::kNone);  // once an ask

	reopen = tried();
	CHECK(reopen.Due(open, US, true, false, away, T0) == Tried::kNone);
	CHECK(reopen.Due(open, US, true, false, bedside, T0) == Tried::kNone);  // gone on, and come back: left alone
	reopen = tried();
	CHECK(reopen.Due(open, US, true, false, Place{ 0x3D, 100.0f, 200.0f, 50.0f }, T0) == Tried::kNone);
	reopen = tried();
	CHECK(reopen.Due(open, US, true, true, bedside, T0) == Tried::kNone);  // rested already
	reopen = tried(T0 + TRIED_FOR + 1s);
	CHECK(reopen.Due(open, US, true, false, bedside, T0 + TRIED_FOR + 2s) == Tried::kNone);  // tried long before the ask
	reopen = tried();
	CHECK(reopen.Due(Ended(State::kRefused), US, true, false, bedside, T0) == Tried::kNone);
	open.ask = 8;
	CHECK(reopen.Due(open, US, true, false, bedside, T0) == Tried::kNone);  // it went with its own ask
	reopen = tried();
	open.ask = 7;
	open.players[0].word = Word::kYes;
	CHECK(reopen.Due(open, US, true, false, bedside, T0) == Tried::kNone);  // agreed to the hours, not to rest
	CHECK(!Near(Place{}, Place{}));
}

TEST("clock: agreed hours move the owner's own clock once, through midnight, past a wait and a load")
{
	ClockRules::Follower follower;
	follower.Pass(8.0);
	auto set = follower.Advance(10.0f);
	REQUIRE(set);
	CHECK(Near(set->hour, 18.0f, 1e-4));
	CHECK(Near(set->days, 8.0 / 24.0, 1e-6));
	CHECK(follower.Agreed() == 0.0);
	CHECK(!follower.Advance(18.0f));

	follower.Pass(8.0);
	set = follower.Advance(20.0f);
	REQUIRE(set);
	CHECK(set->hour == ClockRules::BEFORE_MIDNIGHT);
	CHECK(Near(follower.Agreed(), 4.0, 1e-4));
	CHECK(!follower.Advance(ClockRules::BEFORE_MIDNIGHT));  // the game rolls the date itself
	follower.Drop();                                        // a wait of ours in between
	CHECK(Near(follower.Agreed(), 4.0, 1e-4));
	set = follower.Advance(0.0f);
	REQUIRE(set);
	CHECK(Near(set->hour, 4.0f, 1e-3));
	CHECK(follower.Agreed() == 0.0);

	follower.Pass(8.0);
	follower.Rebaseline();  // a load
	CHECK(Near(follower.Advance(1.0f)->hour, 9.0f, 1e-4));
	follower.Pass(8.0);
	follower.Pass(0.0);  // another game keeps the clock now
	CHECK(!follower.Advance(1.0f));
}

TEST("clock: a day's hours agreed to reach every follower once, with the date")
{
	// The owner at 10:00 on its day 3, a friend lined up on its own day 40: the owner passes 24 hours in its two moves, the
	// friend follows its reports.
	ClockRules::Follower owner;
	ClockRules::Follower friendOf;
	float                hour = 10.0f;
	double               days = 3.0 + 10.0 / 24.0;
	float                theirs = 10.0f;
	double               theirDays = 40.0 + 10.0 / 24.0;
	const auto           move = [](const std::optional<ClockRules::Set>& a_set, float& a_hour, double& a_days) {
		if (a_set) {
			a_hour = a_set->hour;
			a_days += a_set->days;
		}
		if (a_hour >= ClockRules::BEFORE_MIDNIGHT) {  // the game's own last moment of the day
			a_days += (24.0 - a_hour) / 24.0;
			a_hour = 0.0f;
		}
	};
	CHECK(!friendOf.Follow(Owner(hour, static_cast<float>(days)), theirs, theirDays));
	owner.Pass(24.0);
	for (int tick = 0; tick < 10; ++tick) {
		move(owner.Advance(hour), hour, days);
		move(friendOf.Advance(theirs), theirs, theirDays);
		move(friendOf.Follow(Owner(hour, static_cast<float>(days)), theirs, theirDays), theirs, theirDays);
	}
	CHECK(Near(hour, 10.0f, 1e-2));
	CHECK(Near(days, 4.0 + 10.0 / 24.0, 1e-3));
	CHECK(Near(theirs, 10.0f, 0.05));
	CHECK(Near(theirDays, 41.0 + 10.0 / 24.0, 1e-2));
	CHECK(friendOf.lineUps == 1u);
	CHECK(Near(friendOf.Ahead(Owner(hour, static_cast<float>(days)), theirs, theirDays - 8.0 / 24.0, 0.0), 8.0, 0.05));
}

TEST("clock: hours nobody agreed to go back within the day only, and an unasked move is told")
{
	const auto set = ClockRules::TakeBack(14.0f, 6.0);
	REQUIRE(set);
	CHECK(Near(set->hour, 8.0f, 1e-4));
	CHECK(Near(set->days, -0.25, 1e-6));
	CHECK(!ClockRules::TakeBack(3.0f, 6.0));  // never across midnight
	CHECK(!ClockRules::TakeBack(3.0f, 0.0));

	CHECK(ClockRules::TellMove(3.0, false, false));
	CHECK(!ClockRules::TellMove(0.5, false, false));
	CHECK(!ClockRules::TellMove(3.0, true, false));
	CHECK(!ClockRules::TellMove(3.0, false, true));
}

TEST("menu: asking for hours, answering an ask, and giving one's own up")
{
	using MenuModel::Command;
	using MenuModel::Key;
	using Kind = Command::Kind;
	MenuModel::World world;
	world.role = MenuModel::Role::kFriend;
	world.welcomed = world.inWorld = true;
	world.others = { { 2, "Bo" } };
	MenuModel::Model model;
	const auto       ids = [&] {
		std::string out;
		for (const auto& row : model.Show(world).rows) {
			out += row.id + " ";
		}
		return out;
	};
	const auto press = [&](std::string_view a_id) -> std::optional<Command> {
		for (int i = 0; i < 40; ++i) {
			const auto view = model.Show(world);
			if (view.rows[view.focus].id == a_id) {
				model.Unhurried();
				return model.Press(Key::kSelect, world);
			}
			(void)model.Press(Key::kDown, world);
		}
		return std::nullopt;
	};
	model.Open();
	CHECK(ids() == "bring leave players chat mods settings about close ");  // nobody to ask
	world.rest.can = true;
	CHECK(ids() == "bring leave players chat mods settings about close rest ");
	CHECK(!press("rest"));
	CHECK(model.At() == MenuModel::Page::kRest);
	auto view = model.Show(world);
	CHECK(view.rows.size() == 25u);
	CHECK(view.rows[view.focus].id == "hours:8");
	CHECK(view.rows[23].label == "Hours: 24");
	CHECK((press("hours:24") == Command{ .kind = Kind::kRestAsk, .value = "24" }));
	CHECK(model.At() == MenuModel::Page::kMain);

	// A friend's ask comes while the player is on the row that asks: that row is gone, and they are on none that answers.
	(void)model.Press(Key::kEnd, world);
	world.rest = { .answerable = true, .lines = "Bo asks" };
	view = model.Show(world);
	CHECK(view.rows[view.focus].id == "settings");
	CHECK(view.body == "Bo asks");
	CHECK(ids() == "bring leave players chat mods settings about close rest_no rest_yes rest_too ");
	CHECK(press("rest_yes")->kind == Kind::kRestYes);
	CHECK(press("rest_too")->kind == Kind::kRestToo);
	CHECK(press("rest_no")->kind == Kind::kRestNo);
	world.rest.word = Protocol::RestWord::kYesRest;
	CHECK(model.Show(world).rows.back().value == Text::Get("value.chosen"));
	world.rest.ours = true;
	CHECK(ids() == "bring leave players chat mods settings about close rest_no ");
	CHECK(model.Show(world).rows.back().label == Text::Get("rest.stop"));

	model.OpenRest();
	CHECK(model.At() == MenuModel::Page::kRest);
	(void)model.SessionChanged(world.now);
	CHECK(model.At() == MenuModel::Page::kMain);
}
