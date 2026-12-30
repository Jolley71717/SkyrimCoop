#include "Test.h"

#include "SourceTree.h"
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

TEST("Apocrypha: a reader who left by a move to a friend is let go of after half a minute of play, whoever read a book is not")
{
	const auto t = Clock::time_point{} + 1h;
	{
		Reader reader;
		auto   now = t;
		CHECK(reader.Look(true, true, false, now) == Hold::kNothing);
		const auto away = [&](Clock::duration a_for, bool a_paused) {
			for (Clock::duration done{}; done < a_for; done += 500ms) {
				if (reader.Look(false, true, false, now += 500ms, a_paused) == Hold::kLetGo) {
					return true;
				}
			}
			return false;
		};
		CHECK(!away(Reader::AWAY - 1s, false));
		CHECK(!away(10min, true));  // a menu
		CHECK(away(2s, false));
		CHECK(!away(Reader::AWAY - 1s, false));  // not done yet: asked again, not at every look
		CHECK(away(2s, false));
		CHECK(reader.Look(false, false, false, now += 1s) == Hold::kNothing);
	}
	// A book read: held first, there a moment later.
	Reader reader;
	auto   now = t;
	for (int i = 0; i < 20; ++i) {
		CHECK(reader.Look(false, true, false, now += 500ms) == Hold::kNothing);
	}
	CHECK(reader.Look(true, true, false, now += 1s) == Hold::kNothing);
	for (int i = 0; i < 50; ++i) {
		CHECK(reader.Look(false, true, false, now += 500ms) == Hold::kNothing);  // counted anew
	}
	CHECK(reader.Look(false, true, false, now += 1h) == Hold::kNothing);  // a stall is none of it
	// Whom the quest does not hold there is nothing to let go of, however long they are elsewhere.
	Reader nobody;
	for (int i = 0; i < 200; ++i) {
		CHECK(nobody.Look(false, false, false, now += 500ms) == Hold::kNothing);
	}
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Apocrypha.cpp"));
	CHECK(code.contains("LookReader(player, a_session, paused, scripted);"));
	CHECK(code.contains("reader.Look(there, bound.alias->GetReference() != nullptr, leftOut, now, a_paused, a_scripted, rides)"));
	CHECK(code.contains("LookWayHome(player, paused, scripted);"));
	CHECK(code.contains("const bool flying = OnFlyingMount(a_player);"));
	CHECK(code.contains("ReaderLeftOut(AtSummit(a_player), ride->first, fight->first, ride->second, flying);"));
	CHECK(code.contains("ride->first, ride->second, flying);"));  // BREAK: 330, made in every friend's game, taken for a ride
	CHECK(code.contains("!a_player->IsInMidair() && !OnFlyingMount(a_player)"));  // BREAK: a way home high in the air
}

TEST("Apocrypha: whom the books' quest forgot over a save is held again alone, but for the ride to Miraak")
{
	const auto t = Clock::time_point{} + 1h;
	// BREAK: a session's end before they were held, or a load where that quest does not run: the last book takes nobody home.
	CHECK(!RidesAlone(false, true, false, false, false));
	Reader alone;
	CHECK(alone.Look(true, false, false, t, false, false, RidesAlone(false, true, false, false, false)) == Hold::kHold);
	// The game's own ride, played alone, holds nobody on purpose; a friend in another book meanwhile has to get out.
	CHECK(RidesAlone(false, true, true, false, true));
	CHECK(!RidesAlone(true, true, true, false, true));
	CHECK(!RidesAlone(false, false, true, false, true));  // a book's own dungeon, read before the ride went on
	CHECK(!RidesAlone(false, true, true, true, true));
	// BREAK: a friend began the ride, whose stage is made in every game: whoever is there on foot is shut in once alone.
	CHECK(!RidesAlone(false, true, true, false, false));
	Reader onFoot;
	CHECK(onFoot.Look(true, false, false, t, false, false, RidesAlone(false, true, true, false, false)) == Hold::kHold);
	Reader rider;
	CHECK(rider.Look(true, false, false, t, false, false, true) == Hold::kNothing);
	CHECK(rider.Look(true, false, false, t + 1s) == Hold::kHold);
}

TEST("Apocrypha: a book's script still at work is not cut short, nor its reader named again as it lets go")
{
	const auto t = Clock::time_point{} + 1h;
	auto       now = t;
	Reader     reader;
	for (int i = 0; i < 200; ++i) {
		CHECK(reader.Look(false, true, false, now += 500ms, false, true) == Hold::kNothing);  // BREAK: a way out that takes longer than AWAY
	}
	CHECK(reader.Look(true, false, false, now += 1s, false, true) == Hold::kNothing);
	CHECK(reader.Look(true, false, false, now += 500ms, false, false) == Hold::kHold);
	Reader summit;
	CHECK(summit.Look(true, true, true, t, false, true) == Hold::kLetGo);  // Miraak's fight waits for nothing
}

TEST("Apocrypha: a way home that leads into the cell of markers is put outside, and whoever stands in it is sent out")
{
	CHECK(PlacesWayHome(false, false));
	CHECK(!PlacesWayHome(true, false));
	CHECK(!PlacesWayHome(false, true));  // BREAK: a move to a friend from that cell would put the way home in it
	const auto t = Clock::time_point{} + 1h;
	WayHome    way;
	CHECK(way.Look({ .there = true }, t) == Mend::kNothing);
	CHECK(way.Look({ .there = true, .homeAmong = true }, t + 500ms) == Mend::kMarker);
	CHECK(way.Look({ .homeAmong = true }, t + 1s) == Mend::kNothing);  // who never read a book, elsewhere: the game's own state

	const auto stay = [](WayHome& a_way, Clock::time_point& a_now, Place a_at, Clock::duration a_for) {
		auto out = Mend::kNothing;
		for (Clock::duration done{}; done < a_for && out == Mend::kNothing; done += 500ms) {
			out = a_way.Look(a_at, a_now += 500ms);
		}
		return out;
	};
	WayHome stuck;
	auto    now = t;
	Place   in{ .amongMarkers = true, .homeAmong = true };
	CHECK(stay(stuck, now, in, 3s) == Mend::kNothing);
	in.scripted = true;
	CHECK(stay(stuck, now, in, 1min) == Mend::kNothing);  // a script has them there on purpose
	in.halted = true;
	CHECK(stay(stuck, now, in, 10min) == Mend::kNothing);  // a scene of theirs, or the game paused: no time at all
	in.halted = false;
	in.scripted = false;
	CHECK(stay(stuck, now, in, WayHome::STAYS - 1s) == Mend::kNothing);  // counted anew
	CHECK(stay(stuck, now, in, 2s) == Mend::kMarker);
	in.homeAmong = false;
	CHECK(stuck.Look(in, now += 500ms) == Mend::kPlayer);
	CHECK(stay(stuck, now, in, WayHome::STAYS - 1s) == Mend::kNothing);  // asked once: the move takes its time
	CHECK(stuck.Look({}, now += 500ms) == Mend::kNothing);
	// BREAK: controls that something holds for good keep them there for ever.
	WayHome held;
	Place   shut{ .amongMarkers = true, .scripted = true };
	CHECK(stay(held, now, shut, WayHome::AT_MOST - 1s) == Mend::kNothing);
	CHECK(stay(held, now, shut, 2s) == Mend::kPlayer);
	CHECK(stay(held, now, shut, WayHome::AT_MOST - 1s) == Mend::kNothing);  // counted anew
	WayHome elsewhere;
	CHECK(stay(elsewhere, now, {}, 10min) == Mend::kNothing);  // BREAK: a player anywhere else is taken away
	CHECK(stay(elsewhere, now, { .homeAmong = true }, 10min) == Mend::kNothing);
}

TEST("Miraak: nobody is the books' reader at his summit from the ride to him until his book rises")
{
	CHECK(ReaderLeftOut(true, true, false, false, true));
	CHECK(!ReaderLeftOut(true, true, false, false, false));  // BREAK: a friend on foot, who loses the rider before the fight: shut in, with no fight and no book
	CHECK(ReaderLeftOut(true, true, true, false, false));
	CHECK(ReaderLeftOut(true, false, true, false, false));    // BREAK: a friend whose game never made the ride's stage: down in the fight, they would be taken home
	CHECK(!ReaderLeftOut(true, false, false, false, false));  // their own quest is not there yet: the way home stays
	CHECK(!ReaderLeftOut(false, true, true, false, true));   // another Black Book read meanwhile: they must get out of it
	CHECK(!ReaderLeftOut(true, true, true, true, false));

	// A friend brought before their own quest came to the fight: held, let go of as it does, held again once the book rises.
	Reader     reader;
	const auto t = Clock::time_point{} + 1h;
	CHECK(reader.Look(true, false, false, t) == Hold::kHold);
	CHECK(reader.Look(true, true, true, t + 10s) == Hold::kLetGo);
	CHECK(reader.Look(true, false, true, t + 20s) == Hold::kNothing);
	Reader landed;  // the fight begins as they have just been held
	CHECK(landed.Look(true, false, false, t) == Hold::kHold);
	CHECK(landed.Look(true, false, false, t + 1s) == Hold::kNothing);  // the script machine answers later
	CHECK(landed.Look(true, true, true, t + 2s) == Hold::kLetGo);  // BREAK: down in its first seconds, taken home out of it
	CHECK(landed.Look(true, true, true, t + 3s) == Hold::kNothing);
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
			rose = shut.Look(true, a_over ? End::kOver : End::kNot, Shut::NO_SCENE, a_rises, a_paused, now += 500ms) || rose;
		}
		return rose;
	};
	CHECK(!play(10min, false, false, false));  // he fights
	CHECK(!play(RISES_AFTER - 10s, true, false, false));
	CHECK(!play(10min, true, false, true));    // a pause is no play: his scene stands still too
	CHECK(play(15s, true, false, false));      // BREAK: the friend was lost as he died: shut in on the summit
	CHECK(!play(10min, true, true, false));    // it rose
	CHECK(!shut.Look(false, End::kOver, Shut::NO_SCENE, false, false, now + 10min));
}

TEST("Miraak: beaten, and his death's scene hangs with the friend lost: his book rises all the same, later")
{
	Shut       shut;
	auto       now = Clock::time_point{} + 1h;
	const auto play = [&](Clock::duration a_for, End a_end, std::int32_t a_phase) {
		bool rose = false;
		for (Clock::duration done{}; done < a_for; done += 500ms) {
			rose = shut.Look(true, a_end, a_phase, false, false, now += 500ms) || rose;
		}
		return rose;
	};
	CHECK(!play(FALLS_AFTER - 10s, End::kFallen, 0));  // he is on his way to where he dies
	CHECK(!play(FALLS_AFTER - 10s, End::kFallen, 1));  // the scene goes on in our own game: the wait begins anew
	CHECK(!play(RISES_AFTER - 10s, End::kOver, 4));    // ... and as his death is called for
	CHECK(play(15s, End::kOver, 5));
	CHECK(!play(10min, End::kNot, 0));
	CHECK(!play(FALLS_AFTER - 10s, End::kFallen, 0));
	CHECK(play(15s, End::kFallen, Shut::NO_SCENE));    // BREAK: it ended without a word, or never came past its first step
}

TEST("Miraak: beaten, he stands and never sits down: his scene is given up after a minute, not while he is on his way")
{
	auto       now = Clock::time_point{} + 1h;
	Shut       shut;
	Spot       at{ 2646.0f, 16898.0f, 10566.0f };
	const auto play = [&](Clock::duration a_for, std::optional<Spot> a_stands, float a_speed = 0.0f, bool a_paused = false, std::int32_t a_phase = 0) {
		bool rose = false;
		for (Clock::duration done{}; done < a_for; done += 500ms) {
			if (a_stands) {
				at.x += a_speed / 2.0f;
				a_stands = at;
			}
			rose = shut.Look(true, End::kFallen, a_phase, false, a_paused, now += 500ms, a_stands) || rose;
		}
		return rose;
	};
	CHECK(!play(SITS_AFTER * 2, at, 100.0f));      // he walks there from far away
	CHECK(!play(SITS_AFTER - 10s, at));            // he stands
	CHECK(!play(10min, at, 0.0f, true));           // a pause is no play
	CHECK(play(15s, at));                          // BREAK: he never sits
	shut.Forget();
	CHECK(!play(SITS_AFTER - 10s, at));
	CHECK(!play(1s, std::nullopt));                // he sat down, or is somebody else's now
	CHECK(!play(SITS_AFTER - 10s, at));            // ... so the minute begins anew
	shut.Forget();
	CHECK(!play(FALLS_AFTER - 10s, std::nullopt)); // a copy, or not loaded: the longer time, as before
	CHECK(play(15s, std::nullopt));
	shut.Forget();
	CHECK(!shut.Look(false, End::kFallen, 0, false, false, now, at));
	for (int i = 0; i < 400; ++i) {
		CHECK(!shut.Look(true, End::kFallen, 0, true, false, now += 500ms, at));  // his book rose
	}
	// Who is one that should sit and does not.
	const Sitter he{ .ours = true, .loaded = true, .dead = false, .sit = 0, .phase = 0 };
	CHECK(Stands(he));
	const auto but = [&](auto a_change) {
		auto one = he;
		a_change(one);
		return Stands(one);
	};
	CHECK(but([](Sitter& s) { s.sit = 1; }));   // he only means to: the scene asks for more
	CHECK(!but([](Sitter& s) { s.sit = 2; }));  // he is getting in: the scene goes on
	CHECK(!but([](Sitter& s) { s.ours = false; }));
	CHECK(!but([](Sitter& s) { s.loaded = false; }));
	CHECK(!but([](Sitter& s) { s.dead = true; }));
	CHECK(!but([](Sitter& s) { s.phase = 1; }));
	CHECK(!but([](Sitter& s) { s.phase = Shut::NO_SCENE; }));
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
	CHECK(PlacesWayHome(false, false));
	CHECK(!PlacesWayHome(true, false));
}

TEST("Miraak: the book on his summit gives the controls back to who was never at its first visit, once it has risen")
{
	CHECK(TellsBook(true, true, false));
	CHECK(!TellsBook(true, true, true));    // told already
	CHECK(!TellsBook(true, false, false));  // the first visit: its own scene holds the reader
	CHECK(!TellsBook(false, true, false));
}
