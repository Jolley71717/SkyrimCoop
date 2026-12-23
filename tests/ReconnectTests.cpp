#include "Test.h"

#include "net/ReconnectRules.h"

// When a game goes back into the session it lost by itself, and everything that ends that (src/net/ReconnectRules.h).

namespace
{
	using namespace std::chrono_literals;
	using namespace ReconnectRules;

	const Clock::time_point START{ std::chrono::hours(1) };

	// In a session, in the world, and the connection is lost.
	Keeper Lost(std::uint64_t a_session = 7, bool a_inWorld = true)
	{
		Keeper keeper;
		keeper.Join();
		CHECK(keeper.Welcomed(a_session, START - 1h));
		CHECK(!keeper.Trying());
		CHECK(keeper.Ended(End::kLost, a_inWorld, START));
		return keeper;
	}

	// Whether anything is tried from a_from on, for longer than the tries last.
	bool TriesAgain(Keeper& a_keeper, Clock::time_point a_from)
	{
		for (auto at = a_from; at < a_from + WITHIN + 10s; at += 1s) {
			if (a_keeper.Step(at, true, false, false) == Do::kTry) {
				return true;
			}
		}
		return false;
	}
}

TEST("reconnect: a lost connection is tried again after a moment, and again after each try that fails")
{
	auto keeper = Lost();
	CHECK(keeper.Trying());
	CHECK(keeper.Step(START + 1s, true, false, false) == Do::kNothing);
	CHECK(keeper.Step(START + DELAY, true, false, false) == Do::kTry);
	CHECK(keeper.Step(START + DELAY + 1s, true, true, false) == Do::kNothing);  // one try at a time
	CHECK(keeper.Step(START + 30s, true, true, false) == Do::kNothing);
	CHECK(keeper.Ended(End::kLost, true, START + 35s));
	CHECK(keeper.Step(START + 36s, true, false, false) == Do::kNothing);
	CHECK(keeper.Step(START + 35s + DELAY, true, false, false) == Do::kTry);
}

TEST("reconnect: back in the session it lost, it is as before; the next loss is a new one")
{
	auto keeper = Lost(7);
	CHECK(keeper.Welcomed(7, START + 9s));
	CHECK(!keeper.Trying());
	CHECK(!TriesAgain(keeper, START + 10s));
	const auto later = START + 60min;
	CHECK(keeper.Ended(End::kLost, true, later));
	CHECK(keeper.Step(later + DELAY, true, false, false) == Do::kTry);  // its own few minutes
}

TEST("reconnect: a join no answer came to is tried again, and lets into whatever session is there")
{
	Keeper keeper;
	keeper.Join();
	CHECK(keeper.Ended(End::kLost, true, START));
	CHECK(TriesAgain(keeper, START));
	CHECK(keeper.Welcomed(99, START - 1h));
}

TEST("reconnect: it gives up after a few minutes, says so once, and tries no more")
{
	auto keeper = Lost();
	int  gaveUp = 0;
	int  tries = 0;
	for (auto at = START; at < START + WITHIN + 5min; at += 1s) {
		switch (keeper.Step(at, true, false, false)) {
		case Do::kTry:
			++tries;
			CHECK(at < START + WITHIN);
			CHECK(keeper.Ended(End::kLost, true, at));  // no answer
			break;
		case Do::kGiveUp:
			++gaveUp;
			CHECK(at == START + WITHIN);
			break;
		default:
			break;
		}
	}
	CHECK(tries > 50);
	CHECK(gaveUp == 1);
	CHECK(!keeper.Trying());
}

TEST("reconnect: never after a refusal: as the player joins, in a session, or in answer to a try")
{
	Keeper joining;
	joining.Join();
	CHECK(!joining.Ended(End::kTurnedAway, true, START));
	CHECK(!TriesAgain(joining, START));

	Keeper inside;
	CHECK(inside.Welcomed(7, START - 1h));
	CHECK(!inside.Ended(End::kTurnedAway, true, START));
	CHECK(!TriesAgain(inside, START));

	auto trying = Lost();
	CHECK(trying.Step(START + DELAY, true, false, false) == Do::kTry);
	CHECK(!trying.Ended(End::kTurnedAway, true, START + 6s));
	CHECK(!trying.Trying());
	CHECK(!TriesAgain(trying, START + 6s));
}

TEST("reconnect: never after the host closed the session")
{
	Keeper inside;
	CHECK(inside.Welcomed(7, START - 1h));
	CHECK(!inside.Ended(End::kHostClosed, true, START));
	CHECK(!TriesAgain(inside, START));

	auto trying = Lost();
	CHECK(!trying.Ended(End::kHostClosed, true, START + 6s));
	CHECK(!TriesAgain(trying, START + 6s));
}

TEST("reconnect: never after this game hosted itself, even with a session joined before")
{
	Keeper keeper;
	keeper.Join();
	CHECK(keeper.Welcomed(7, START - 1h));
	CHECK(!keeper.Ended(End::kHosted, true, START));
	CHECK(!TriesAgain(keeper, START));
}

TEST("reconnect: never after the player left or called it off")
{
	auto keeper = Lost();
	keeper.Stop();
	CHECK(!keeper.Trying());
	CHECK(!TriesAgain(keeper, START));
}

TEST("reconnect: another join ends the tries for the one before, and forgets which session that was")
{
	auto keeper = Lost(7);
	keeper.Join();
	CHECK(!keeper.Trying());
	CHECK(!TriesAgain(keeper, START));
	CHECK(keeper.Welcomed(8, START - 1h));
}

TEST("reconnect: a session that is not the one lost is left again, and not tried again")
{
	auto keeper = Lost(7);
	CHECK(!keeper.Welcomed(8, START - 1h));
	CHECK(!keeper.Trying());
	CHECK(!TriesAgain(keeper, START));
}

TEST("reconnect: another save, a new game or the main menu ends it; the first load of one who had no world does not")
{
	auto keeper = Lost();
	CHECK(keeper.WorldGone());
	CHECK(!keeper.Trying());
	CHECK(!keeper.WorldGone());  // said once
	CHECK(!TriesAgain(keeper, START));

	// Asked in from the main menu, no answer: loading the save to play with is on the way in. The next load is another one.
	auto waiting = Lost(7, false);
	CHECK(waiting.Step(START + 1s, false, false, false) == Do::kNothing);
	CHECK(!waiting.WorldGone());
	CHECK(waiting.Trying());
	CHECK(waiting.Step(START + DELAY, true, false, false) == Do::kTry);
	CHECK(waiting.WorldGone());
	CHECK(!waiting.Trying());

	// In the session, no loads end anything: the session goes on through them.
	Keeper inside;
	CHECK(inside.Welcomed(7, START - 1h));
	CHECK(!inside.WorldGone());
	CHECK(inside.Ended(End::kLost, true, START));
}

TEST("reconnect: with Steam's own connection down it waits for that, says so once, and tries a moment after it is back")
{
	auto keeper = Lost();
	CHECK(keeper.Step(START + 1s, true, false, true) == Do::kSaySteam);
	for (auto at = START + 2s; at < START + 34s; at += 1s) {
		CHECK(keeper.Step(at, true, false, true) == Do::kNothing);
	}
	CHECK(keeper.Step(START + 34s, true, false, false) == Do::kSaySteamBack);
	CHECK(keeper.Step(START + 35s, true, false, false) == Do::kNothing);
	CHECK(keeper.Step(START + 34s + DELAY, true, false, false) == Do::kTry);

	// Never back: given up like any other.
	auto down = Lost();
	CHECK(down.Step(START + 1s, true, false, true) == Do::kSaySteam);
	CHECK(down.Step(START + WITHIN, true, false, true) == Do::kGiveUp);
	CHECK(!down.Trying());
}

TEST("reconnect: a goodbye is the host stopping to one who was let in or waits for its answer; before that it is tried again")
{
	CHECK(HowEnded(false, false, true, true, false) == End::kHostClosed);
	CHECK(HowEnded(false, false, true, false, false) == End::kLost);  // too slow to say hello, in a long load
	CHECK(HowEnded(false, false, false, true, false) == End::kLost);
	CHECK(HowEnded(false, true, true, true, false) == End::kTurnedAway);
	CHECK(HowEnded(false, true, true, false, false) == End::kTurnedAway);
	CHECK(HowEnded(true, false, true, true, false) == End::kHosted);
	// While the host was asked: it stopped hosting, so no more tries; a line that broke is tried again.
	CHECK(HowEnded(false, false, true, false, true) == End::kHostClosed);
	CHECK(HowEnded(false, false, false, false, true) == End::kLost);
	CHECK(HowEnded(false, true, true, false, true) == End::kTurnedAway);

	auto keeper = Lost();
	CHECK(keeper.Step(START + DELAY, true, false, false) == Do::kTry);
	CHECK(keeper.Ended(HowEnded(false, false, true, false, false), true, START + 16s));
	CHECK(TriesAgain(keeper, START + 16s));
}

TEST("reconnect: let in and out again within seconds, three times in a row, it stops; a longer stay counts from nothing")
{
	auto at = START;
	auto keeper = Lost();
	for (int i = 1; i < MOST_QUICK; ++i) {
		CHECK(keeper.Welcomed(7, at + 5s));
		CHECK(keeper.Ended(End::kLost, true, at + 11s));
		at += 11s;
	}
	auto stayed = keeper;
	CHECK(keeper.Welcomed(7, at + 5s));
	CHECK(!keeper.Ended(End::kLost, true, at + 11s));
	CHECK(!keeper.Trying());
	CHECK(!TriesAgain(keeper, at + 11s));

	CHECK(stayed.Welcomed(7, at + 5s));
	CHECK(stayed.Ended(End::kLost, true, at + 5s + QUICK));
	CHECK(stayed.Welcomed(7, at + 60s));
	CHECK(stayed.Ended(End::kLost, true, at + 61s));

	// One short stay counts once: the tries after it, quick as they fail, are not more of them.
	auto once = Lost();
	CHECK(once.Welcomed(7, START + 5s));
	for (int i = 0; i < 2 * MOST_QUICK; ++i) {
		CHECK(once.Ended(End::kLost, true, START + 6s + i * 1s));
	}

	// Tries no answer comes to are not that: each failed before anyone was let in.
	auto tries = Lost();
	for (int i = 0; i < 2 * MOST_QUICK; ++i) {
		CHECK(tries.Ended(End::kLost, true, START + i * 1s));
	}
}
