#include "Test.h"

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

	std::string Name(std::uint32_t a_player) { return a_player == 2 ? "Bo" : "Cy"; }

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
		const auto notice = NoticeOf(a_was, a_now, a_us, a_agrees, a_key);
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
	CHECK(NoticeOf(std::nullopt, passed, US, false, true)->hours == 8);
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
	CHECK(Said(*NoticeOf(std::nullopt, Asked(), US, false, true), Name, "F6").find("Bo asks to sleep or wait (hours: 8). Press F6") == 0);
}

TEST("rest rules: the menu says whose ask it is, who is waited for and why")
{
	auto state = Asked();
	state.players.push_back({ 3, Word::kYes, Block::kFight });
	const auto lines = Lines(state, US, Name, 42);
	CHECK(lines == "Bo asks to sleep or wait. Hours: 8. Seconds left: 42.\nWaiting for: you, Cy (in a fight)");
	CHECK(Lines(state, 2, Name, -3).find("You ask to sleep or wait. Hours: 8. Seconds left: 0.") == 0);
	CHECK(Lines(Asked(State::kResting), US, Name, 0) == Text::Get("rest.running"));
	CHECK(Lines(Asked(State::kOpen), US, Name, 0).find("Everyone agreed. Bo can") == 0);
	for (const auto block : { Block::kFight, Block::kTalk, Block::kMenu, Block::kLoading, Block::kDown }) {
		CHECK(Text::Get(WhyKey(block)) != WhyKey(block));
	}
	CHECK(WhyKey(Block::kUnknown).empty());
	state.players = { { US, Word::kYes, Block::kFree }, { 3, Word::kYes, Block::kUnknown } };  // agreed, its game gone quiet
	CHECK(Lines(state, US, Name, 42).ends_with("\nWaiting for: Cy"));
}

TEST("rest rules: the clock's owner moves by what is left of the hours, whatever it rested or ran itself")
{
	Passing passing;
	CHECK(passing.Left(8.0f, 10.0) == 8.0);  // heard of no beginning: all of them
	passing.Began(10.0);
	passing.Began(10.2);  // the first counts
	CHECK(Near(passing.Left(8.0f, 10.0 + 3.0 / 24.0), 5.0, 1e-6));
	CHECK(passing.Left(8.0f, 10.0 + 9.0 / 24.0) == 0.0);
	CHECK(passing.Left(8.0f, 9.0) == 8.0);
	passing.Loaded(50.0);  // another save: its clock has none of them
	CHECK(passing.Left(8.0f, 50.0) == 8.0);
	passing.Reset();
	passing.Loaded(3.0);
	CHECK(passing.Left(8.0f, 4.0) == 8.0);
}

TEST("rest rules: after our own rest the owner's clock is waited for, and not for ever")
{
	Hold hold;
	CHECK(!hold.Holds(Asked(State::kResting), -8.0, T0));  // we did not rest
	hold.Rested();
	CHECK(hold.Holds(Asked(State::kResting), -8.0, T0));
	auto passed = Asked(State::kPassed);
	passed.passed = 8.0f;
	CHECK(hold.Holds(passed, -8.0, T0 + 1s));
	CHECK(!hold.Holds(passed, -0.1, T0 + 2s));  // it came to ours
	CHECK(!hold.Holds(passed, -8.0, T0 + 3s));  // over for good

	hold.Rested();
	CHECK(hold.Holds(passed, -8.0, T0));
	CHECK(!hold.Holds(passed, -8.0, T0 + CATCH_UP));
	hold.Rested();
	CHECK(!hold.Holds(Ended(State::kUnused), -8.0, T0));
	hold.Rested();
	CHECK(!hold.Holds(passed, std::nullopt, T0));  // we keep the clock ourselves
	hold.Rested();
	CHECK(!hold.Holds(passed, 5.0, T0));  // others rested longer: followed at once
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
	CHECK(Near(*friendOf.Ahead(Owner(hour, static_cast<float>(days)), theirDays - 8.0 / 24.0), 8.0, 0.05));
	CHECK(!friendOf.Ahead(Protocol::ClockState{ .playerId = 3 }, theirDays));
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
	world.others = { "Bo" };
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
				return model.Press(Key::kSelect, world);
			}
			(void)model.Press(Key::kDown, world);
		}
		return std::nullopt;
	};
	model.Open();
	CHECK(ids() == "leave settings close ");  // nobody to ask
	world.rest.can = true;
	CHECK(ids() == "leave settings close rest ");
	CHECK(!press("rest"));
	CHECK(model.At() == MenuModel::Page::kRest);
	auto view = model.Show(world);
	CHECK(view.rows.size() == 25u);
	CHECK(view.rows[view.focus].id == "hours:8");
	CHECK(view.rows[23].label == "Hours: 24");
	CHECK((press("hours:24") == Command{ .kind = Kind::kRestAsk, .value = "24" }));
	CHECK(model.At() == MenuModel::Page::kMain);

	// A friend's ask comes while the player is on the row that asks: that row is the refusal now, never a yes.
	(void)model.Press(Key::kEnd, world);
	world.rest = { .answerable = true, .lines = "Bo asks" };
	view = model.Show(world);
	CHECK(view.rows[view.focus].id == "rest_no");
	CHECK(view.body == "Bo asks");
	CHECK(ids() == "leave settings close rest_no rest_yes rest_too ");
	CHECK(press("rest_yes")->kind == Kind::kRestYes);
	CHECK(press("rest_too")->kind == Kind::kRestToo);
	CHECK(press("rest_no")->kind == Kind::kRestNo);
	world.rest.word = Protocol::RestWord::kYesRest;
	CHECK(model.Show(world).rows.back().value == Text::Get("value.chosen"));
	world.rest.ours = true;
	CHECK(ids() == "leave settings close rest_no ");
	CHECK(model.Show(world).rows.back().label == Text::Get("rest.stop"));

	model.OpenRest();
	CHECK(model.At() == MenuModel::Page::kRest);
	model.SessionChanged();
	CHECK(model.At() == MenuModel::Page::kMain);
}
