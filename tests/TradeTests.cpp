// Giving a friend something by hand: when a press opens the window, when it is over, where its things go (src/game/TradeRules.h),
// and what a game does with a drop that has its player's name on it (DropRules::Gifts).

#include "Test.h"

#include "game/DropRules.h"
#include "game/TradeRules.h"

namespace
{
	using namespace std::chrono_literals;
	using Clock = std::chrono::steady_clock;
	using Step = TradeRules::Window::Step;

	Protocol::DroppedItem Gift(std::uint32_t a_id, std::uint32_t a_from, std::uint32_t a_to)
	{
		Protocol::DroppedItem drop;
		drop.dropId = a_id;
		drop.ownerId = a_from;
		drop.nonce = a_id;
		drop.base = 0x1397E;
		drop.receiverId = a_to;
		return drop;
	}
}

TEST("trade: a press opens the window only on a friend who stands there, and while our player has their hands free")
{
	const TradeRules::Person standing{ .stands = true };
	CHECK(TradeRules::Offers(true, false, standing, standing));
	CHECK(!TradeRules::Offers(false, false, standing, standing));
	CHECK(!TradeRules::Offers(true, true, standing, standing));  // one window at a time
	CHECK(!TradeRules::Offers(true, false, {}, standing));
	CHECK(!TradeRules::Offers(true, false, standing, {}));
	CHECK(!TradeRules::Offers(true, false, { .stands = true, .busy = true }, standing));
}

TEST("trade: what is in the window goes only to a friend who is still beside us")
{
	CHECK(TradeRules::Goes(true, true, true, true, 100.0f));
	CHECK(TradeRules::Goes(true, true, true, true, TradeRules::REACH));
	CHECK(!TradeRules::Goes(true, true, true, true, TradeRules::REACH + 1.0f));
	CHECK(!TradeRules::Goes(true, true, true, true, -1.0f));  // no distance known
	CHECK(!TradeRules::Goes(false, true, true, true, 100.0f));
	CHECK(!TradeRules::Goes(true, false, true, true, 100.0f));
	CHECK(!TradeRules::Goes(true, true, false, true, 100.0f));
	CHECK(!TradeRules::Goes(true, true, true, false, 100.0f));
}

TEST("trade: the window is over a moment after it shut, once, and one the game never opened does not wait for ever")
{
	TradeRules::Window window;
	const auto         t = Clock::time_point{} + 1h;
	CHECK(window.Look(false, t) == Step::kNone);
	window.Asked(t);
	CHECK(window.Look(false, t + 100ms) == Step::kWait);  // the game opens it some frames later
	CHECK(window.Look(true, t + 200ms) == Step::kWait);
	CHECK(window.Look(true, t + 10min) == Step::kWait);  // as long as our player likes
	CHECK(window.Look(false, t + 10min + 100ms) == Step::kWait);
	CHECK(window.Look(false, t + 10min + TradeRules::SETTLE) == Step::kSettle);
	window.Over();
	CHECK(!window.Out());
	CHECK(window.Look(false, t + 11min) == Step::kNone);
	window.Asked(t);
	CHECK(window.Look(false, t + TradeRules::OPENS_WITHIN - 1ms) == Step::kWait);
	CHECK(window.Look(false, t + TradeRules::OPENS_WITHIN) == Step::kSettle);
	window.Over();
	window.Asked(t);
	window.Hold(10s);  // a test's: for this window alone
	CHECK(window.Look(true, t + 1s) == Step::kWait);
	CHECK(window.Look(false, t + 10s) == Step::kWait);
	CHECK(window.Look(false, t + 11s) == Step::kSettle);
	window.Over();
	window.Asked(t);
	CHECK(window.Look(true, t + 1s) == Step::kWait);
	CHECK(window.Look(false, t + 1s + TradeRules::SETTLE) == Step::kSettle);
}

TEST("trade: a gift is asked for once in a world, by the one it is for")
{
	DropRules::Gifts gifts;
	gifts.Lies(Gift(1, 2, 3), 4);  // for another
	gifts.Lies(Gift(2, 2, 0), 4);  // for anyone
	gifts.Lies(Gift(3, 4, 4), 4);  // our own
	gifts.Lies(Gift(4, 2, 0), 0);  // not let in yet
	CHECK(!gifts.Any());
	gifts.Lies(Gift(5, 2, 4), 4);
	gifts.Lies(Gift(6, 2, 4), 4);
	CHECK((gifts.Waiting() == std::vector<std::uint32_t>{ 5, 6 }));
	gifts.Gone(6);  // another player was first
	gifts.Asked(5);
	CHECK(!gifts.Any());
	gifts.Lies(Gift(5, 2, 4), 4);  // we could not finish it, and it lies there again: for our player's own hand
	CHECK(!gifts.Any());
	gifts.Clear();  // a save from before it was loaded
	gifts.Lies(Gift(5, 2, 4), 4);
	CHECK(gifts.Any());
}

TEST("trade: a friend's gift is said once for all the things of one window")
{
	DropRules::Gifts gifts;
	const auto       t = Clock::time_point{} + 1h;
	CHECK(gifts.Says(2, t));
	CHECK(!gifts.Says(2, t + 1s));
	CHECK(gifts.Says(3, t + 1s));
	CHECK(gifts.Says(2, t + 1s + DropRules::Gifts::SAY_EVERY));
}

TEST("trade: two full windows at once are no more drops than the server takes")
{
	TradeRules::Budget budget;
	const auto         t = Clock::time_point{} + 1h;
	CHECK(budget.Left(t) == TradeRules::MOST);
	budget.Spent(TradeRules::MOST, t);
	CHECK(budget.Left(t) == 0);
	CHECK(budget.Left(t + 2s) == 6);
	budget.Spent(6, t + 2s);
	CHECK(budget.Left(t + 2s) == 0);
	CHECK(budget.Left(t + 1min) == TradeRules::MOST);
}
