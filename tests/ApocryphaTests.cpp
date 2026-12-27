#include "Test.h"

#include "game/ApocryphaRules.h"

// Miraak's end for more than one player (docs/DESIGN.md, "Miraak's end"): the rules. No game here.

using namespace ApocryphaRules;

TEST("Miraak: a count that missed a dragon is the dragons that are dead, once the death has settled")
{
	Count      count;
	const auto t = Clock::time_point{} + 1h;
	CHECK(!count.Look(1, 1, t));
	CHECK(!count.Look(0, 1, t));  // his own script counts it as it dies
	CHECK(!count.Look(0, 1, t + SETTLE - 1s));
	CHECK(count.Look(0, 1, t + SETTLE) == 1u);
	CHECK(!count.Look(1, 1, t + SETTLE + 1s));
}

TEST("Miraak: a dragon counted twice does not keep him alive")
{
	Count      count;
	const auto t = Clock::time_point{} + 1h;
	CHECK(!count.Look(4, 3, t));
	CHECK(count.Look(4, 3, t + SETTLE) == 3u);
}

TEST("Miraak: another death meanwhile begins the wait again")
{
	Count      count;
	const auto t = Clock::time_point{} + 1h;
	CHECK(!count.Look(0, 1, t));
	CHECK(!count.Look(0, 2, t + 9s));
	CHECK(!count.Look(0, 2, t + 11s));
	CHECK(count.Look(0, 2, t + 9s + SETTLE) == 2u);
}

TEST("Miraak: a session that ends as a dragon dies does not have it counted twice")
{
	Count      count;
	const auto t = Clock::time_point{} + 1h;
	CHECK(!count.Look(2, 3, t));  // dead, his script has not counted it yet, and the friend is gone
	CHECK(!count.Look(2, 3, t + 500ms));
	CHECK(!count.Look(3, 3, t + 1s));  // it did
	CHECK(!count.Look(3, 3, t + 1h));
}

TEST("Apocrypha: a player who came by no book is held as its reader, whoever read one is left alone")
{
	Reader     reader;
	const auto t = Clock::time_point{} + 1h;
	CHECK(reader.Look(false, false, false, t) == Hold::kNothing);
	CHECK(reader.Look(true, true, false, t) == Hold::kNothing);
	CHECK(reader.Look(true, false, false, t) == Hold::kHold);
	CHECK(reader.Look(true, false, false, t + 1s) == Hold::kNothing);  // asked, the script machine has not come to it
	CHECK(reader.Look(true, false, false, t + Reader::AGAIN) == Hold::kHold);
}

TEST("Miraak: nobody is the books' reader at his summit from the ride to him until his book rises")
{
	CHECK(ReaderLeftOut(true, true, false, false));
	CHECK(ReaderLeftOut(true, false, true, false));    // BREAK: a friend whose game never made the ride's stage: down in the fight, they would be taken home
	CHECK(!ReaderLeftOut(true, false, false, false));  // their own quest is not there yet: the way home stays
	CHECK(!ReaderLeftOut(false, true, true, false));   // another Black Book read meanwhile: they must get out of it
	CHECK(!ReaderLeftOut(true, true, true, true));

	// A friend brought before their own quest came to the fight: held, let go of as it does, held again once the book rises.
	Reader     reader;
	const auto t = Clock::time_point{} + 1h;
	CHECK(reader.Look(true, false, false, t) == Hold::kHold);
	CHECK(reader.Look(true, true, true, t + 10s) == Hold::kLetGo);
	CHECK(reader.Look(true, false, true, t + 20s) == Hold::kNothing);
	reader.Forget();  // a load in the fight
	CHECK(reader.Look(true, false, true, t + 30s) == Hold::kNothing);
	CHECK(reader.Look(true, false, false, t + 40s) == Hold::kHold);
}

TEST("Miraak: his book rises for a player whose game never heard of it")
{
	Shut       shut;
	auto       now = Clock::time_point{} + 1h;
	const auto play = [&](Clock::duration a_for, bool a_over, bool a_rises, bool a_paused) {
		bool rose = false;
		for (Clock::duration done{}; done < a_for; done += 500ms) {
			rose = shut.Look(true, a_over, a_rises, a_paused, now += 500ms) || rose;
		}
		return rose;
	};
	CHECK(!play(10min, false, false, false));  // he fights
	CHECK(!play(RISES_AFTER - 10s, true, false, false));
	CHECK(!play(10min, true, false, true));    // a pause is no play: his scene stands still too
	CHECK(play(15s, true, false, false));      // BREAK: the friend was lost as he died: shut in on the summit
	CHECK(!play(10min, true, true, false));    // it rose
	CHECK(!shut.Look(false, true, false, false, now + 10min));
}

TEST("Miraak: souls for who was in the fight and whose script did not lead his death, once")
{
	Souls souls;
	CHECK(souls.Look(true, false, true, Script::kFight) == Do::kNothing);
	CHECK(souls.Look(true, true, true, Script::kFight) == Do::kEnd);
	CHECK(souls.Look(true, true, true, Script::kDone) == Do::kPay);
	CHECK(souls.Look(true, true, true, Script::kDone) == Do::kNothing);
	CHECK(souls.Look(true, true, true, Script::kFight) == Do::kEnd);  // put back by a late call of its own
	CHECK(souls.Look(true, true, true, Script::kDone) == Do::kNothing);
	CHECK(SoulsDue(5.0f, 3) == 11u);
	CHECK(SoulsDue(0.0f, 3) == 6u);
}

TEST("Miraak: the script that leads his death pays, and nobody else does")
{
	Souls souls;
	(void)souls.Look(true, false, true, Script::kFight);
	CHECK(souls.Look(true, true, true, Script::kDying) == Do::kNothing);
	CHECK(souls.Look(true, true, true, Script::kDone) == Do::kNothing);
}

TEST("Miraak: a player who was not in the fight gets none")
{
	Souls souls;
	(void)souls.Look(true, false, false, Script::kFight);
	(void)souls.Look(false, false, true, Script::kFight);
	CHECK(souls.Look(true, true, true, Script::kFight) == Do::kNothing);
}

TEST("Miraak: a load pays by what the save has")
{
	Souls souls;
	(void)souls.Look(true, false, true, Script::kFight);
	(void)souls.Look(true, true, true, Script::kFight);
	CHECK(souls.Look(true, true, true, Script::kDone) == Do::kPay);
	souls.NewWorld();  // a save from after it
	CHECK(souls.Look(true, true, true, Script::kDone) == Do::kNothing);
	souls.NewWorld();  // one from before: he dies again by the session's word
	CHECK(souls.Look(true, false, false, Script::kFight) == Do::kNothing);
	CHECK(souls.Look(true, true, false, Script::kFight) == Do::kEnd);
	CHECK(souls.Look(true, true, false, Script::kDone) == Do::kPay);
	souls.Clear();
	CHECK(souls.Look(true, true, true, Script::kFight) == Do::kNothing);
}

TEST("Miraak: his script's states, in any case")
{
	CHECK(ScriptOf(true, "Done") == Script::kDone);
	CHECK(ScriptOf(true, "runningmiraakdeathstate") == Script::kDying);
	CHECK(ScriptOf(true, "Busy") == Script::kFight);
	CHECK(ScriptOf(true, "") == Script::kFight);
	CHECK(ScriptOf(false, "done") == Script::kNone);
}

TEST("Miraak: his body, the dragons and the quest stay till our own player has left")
{
	CHECK(WaitsTillLeft("DLC2MQ06", 600, true));
	CHECK(WaitsTillLeft("DLC2MQ06", 1000, true));  // stops it
	CHECK(!WaitsTillLeft("DLC2MQ06", 580, true));
	CHECK(!WaitsTillLeft("DLC2MQ06", 600, false));
	CHECK(!WaitsTillLeft("DLC2MQ05", 700, true));
}

TEST("Miraak: a ghost takes no blow of a friend's, a script kills it")
{
	CHECK(PassesThrough(true, false));
	CHECK(!PassesThrough(true, true));
	CHECK(!PassesThrough(false, false));
	CHECK(PlacesWayHome(false));
	CHECK(!PlacesWayHome(true));
}
