#include "Test.h"

#include "SourceTree.h"
#include "game/AwaitedRule.h"
#include "game/QuestRules.h"

#include <algorithm>
#include <utility>

// Who a quest has waiting for our player though a friend's game brought them (src/game/AwaitedRule.h). That he is really in the
// trap and can be talked to is seen in a game only: tools/fastlane/trap.lane.

namespace
{
	using AwaitedRule::Do;
	using AwaitedRule::Missing;
	using AwaitedRule::ROWS;
	using AwaitedRule::Seen;
	using std::chrono::seconds;

	// A friend's world after the trap has sprung: only the stages came.
	constexpr Seen OFF{ .from = true, .there = true, .off = true, .away = 14000.0f };
}

TEST("awaited: Odahviing is missing for a friend whose world has the trap's stages alone, until the ride begins")
{
	const auto& row = ROWS[0];
	CHECK(Missing(row, OFF));
	auto close = OFF;
	close.away = 0.0f;
	CHECK(Missing(row, close));
	auto before = OFF;
	before.from = false;  // he is to be off till he is called
	CHECK(!Missing(row, before));
	auto past = OFF;
	past.past = true;  // flown away: off by the game's own doing
	CHECK(!Missing(row, past));
	auto dead = OFF;
	dead.there = false;
	CHECK(!Missing(row, dead));
	auto copy = OFF;
	copy.friends = true;  // a friend's is seen here, ours is off still
	CHECK(Missing(row, copy));
}

TEST("awaited: one switched on by the next quest far from the trap is brought to it, and one who is there or a friend's game moves is left")
{
	const auto& row = ROWS[0];
	Seen        on{ .from = true, .there = true, .away = 14000.0f };
	CHECK(Missing(row, on));
	on.friends = true;
	CHECK(!Missing(row, on));
	on.friends = false;
	on.away = 2100.0f;  // let out, waiting to fly
	CHECK(!Missing(row, on));
	on.away.reset();
	CHECK(Missing(row, on));
	on.past = true;
	CHECK(!Missing(row, on));
}

TEST("awaited: they are put there once and given time, seldom after a few times, and anew when they are missing again later")
{
	const auto&         row = ROWS[0];
	AwaitedRule::Watch  watch;
	const auto          start = AwaitedRule::Clock::time_point{} + seconds{ 100 };
	const Seen          there{ .from = true, .there = true, .away = 10.0f };
	CHECK(watch.Look(row, there, start) == Do::kNothing);
	CHECK(watch.Look(row, OFF, start - seconds{ 1 }) == Do::kNothing);  // a fragment may be about to switch them on
	CHECK(watch.Look(row, OFF, start) == Do::kPlace);
	CHECK(watch.Look(row, OFF, start + seconds{ 9 }) == Do::kNothing);
	CHECK(watch.Look(row, OFF, start + seconds{ 10 }) == Do::kPlace);
	CHECK(watch.Look(row, there, start + seconds{ 11 }) == Do::kNothing);  // there for a moment: the tries still count
	CHECK(watch.Look(row, OFF, start + seconds{ 12 }) == Do::kNothing);
	CHECK(watch.Look(row, OFF, start + seconds{ 20 }) == Do::kPlace);
	CHECK(watch.Look(row, OFF, start + seconds{ 79 }) == Do::kNothing);  // not for ever so often
	CHECK(watch.Look(row, OFF, start + seconds{ 80 }) == Do::kPlace);
	CHECK(watch.Look(row, there, start + seconds{ 90 }) == Do::kNothing);
	CHECK(watch.Look(row, OFF, start + seconds{ 91 }) == Do::kNothing);
	CHECK(watch.Look(row, OFF, start + seconds{ 92 }) == Do::kPlace);
	CHECK(watch.Tries() == 1);

	AwaitedRule::Watch brought;  // one look between a fragment's raise and its enable
	CHECK(brought.Look(row, OFF, start) == Do::kNothing);
	CHECK(brought.Look(row, there, start + seconds{ 1 }) == Do::kNothing);
	CHECK(brought.Look(row, OFF, start + seconds{ 2 }) == Do::kNothing);
}

TEST("awaited: whoever had Odahviing in the trap is gone before the stage that says so: our game sets it, not while their scene may still")
{
	const auto&        row = ROWS[0];
	const auto         start = AwaitedRule::Clock::time_point{} + seconds{ 100 };
	const Seen         sprung{ .there = true, .off = true, .away = 14000.0f, .brought = true };
	const auto         after = [&](Seen a_seen, int a_looks) {
		AwaitedRule::Watch watch;
		for (int i = 1; i <= a_looks; ++i) {
			if (const auto what = watch.Look(row, a_seen, start + seconds{ i }); what != Do::kNothing) {
				return std::pair{ what, i };
			}
		}
		return std::pair{ Do::kNothing, a_looks };
	};
	CHECK((after(sprung, 200) == std::pair{ Do::kSetStage, AwaitedRule::STAGE_LOOKS }));
	auto ours = sprung;
	ours.off = false;  // our player called him: the scene goes on here
	CHECK(after(ours, 200).first == Do::kNothing);
	auto called = sprung;
	called.brought = false;  // not in the trap yet: he can be called anew
	CHECK(after(called, 200).first == Do::kNothing);
	auto flown = sprung;
	flown.past = true;
	CHECK(after(flown, 200).first == Do::kNothing);

	AwaitedRule::Watch watch;  // their stage comes in time
	for (int i = 1; i < AwaitedRule::STAGE_LOOKS; ++i) {
		CHECK(watch.Look(row, sprung, start + seconds{ i }) == Do::kNothing);
	}
	auto done = sprung;
	done.from = true;
	CHECK(watch.Look(row, done, start + seconds{ 60 }) == Do::kNothing);
	CHECK(watch.Look(row, done, start + seconds{ 61 }) == Do::kPlace);
}

TEST("awaited: his scene, still before the step that ends in the stage though the stage is done, is ended after a while")
{
	const auto&        row = ROWS[0];
	const auto         start = AwaitedRule::Clock::time_point{} + seconds{ 100 };
	Seen               held{ .from = true, .there = true, .away = 10.0f, .brought = true, .behind = true };
	AwaitedRule::Watch watch;
	for (int i = 1; i < AwaitedRule::SCENE_LOOKS; ++i) {
		CHECK(watch.Look(row, held, start + seconds{ i }) == Do::kNothing);
	}
	CHECK(watch.Look(row, held, start + seconds{ 30 }) == Do::kEndScene);
	held.behind = false;  // the plain game's: it is past that step, and waits for our player to talk
	for (int i = 31; i < 200; ++i) {
		CHECK(watch.Look(row, held, start + seconds{ i }) == Do::kNothing);
	}
}

TEST("awaited: the stage each row waits for is made for a friend wherever they are, so the rule sees it")
{
	for (const auto& row : ROWS) {
		CHECK(!QuestRules::StageRuleOf(QuestRules::STAGE_RULES, row.quest, row.from));
		CHECK((row.ref >> 24) == 0);
		CHECK(row.range > 0.0f);
	}
}

TEST("awaited: the one Harkon bit is gone in the middle of his lesson: the friend he did not bite is let out of the hall, whoever has the lesson is left alone")
{
	const AwaitedRule::Lesson left{ .taken = true };
	const auto                after = [](AwaitedRule::Lesson a_seen) {
		AwaitedRule::LessonWatch watch;
		for (int i = 1; i <= 3000; ++i) {
			if (watch.Look(a_seen)) {
				return i;
			}
		}
		return 0;
	};
	CHECK(after(left) == AwaitedRule::LESSON_ALONE);
	auto with = left;
	with.friends = true;  // it goes on in a friend's game, or they are not the one he bit
	CHECK(after(with) == AwaitedRule::LESSON_LONG);
	auto ours = left;
	ours.ours = true;  // in a session or alone: its end is our player's own to come to
	CHECK(after(ours) == 0);
	auto over = left;
	over.over = true;
	CHECK(after(over) == 0);
	CHECK(after({}) == 0);

	AwaitedRule::LessonWatch watch;  // they come back in time: the wait begins anew
	for (int i = 1; i < AwaitedRule::LESSON_ALONE; ++i) {
		CHECK(!watch.Look(left));
	}
	CHECK(!watch.Look(with));
	for (int i = 1; i < AwaitedRule::LESSON_ALONE; ++i) {
		CHECK(!watch.Look(left));
	}
	CHECK(watch.Look(left));
}

TEST("awaited: the one Harkon bit is gone, or back without the lesson, though others are in the session")
{
	using Player = AwaitedRule::Bitten::Player;
	const Player        bitten{ 2, "Bitten", true }, other{ 3, "Other", false };
	AwaitedRule::Bitten who;
	CHECK(!who.Gone({ other }));  // taken before this game came: not known who
	who.Took(2, "Bitten");
	CHECK(!who.Gone({ bitten, other }));
	CHECK(!who.Gone({ { 2, "Bitten", std::nullopt }, other }));  // on a loading screen, or not seen yet
	CHECK(who.Gone({ { 2, "Bitten", false }, other }));          // they loaded a save from before the bite
	CHECK(who.Gone({ other }));                                  // a third player there is not them
	CHECK(who.Gone({}));
	CHECK(!who.Gone({ other, { 5, "Bitten", true } }));  // back in the lesson, as another number
	CHECK(!who.Gone({ other, { 5, "Renamed", true } }));
	CHECK(who.Gone({ other, { 6, "Bitten", false } }));
	who.WeTook();
	CHECK(who.Gone({ bitten, other }));
	who = {};
	CHECK(!who.Gone({ other }));

	AwaitedRule::Lesson left{ .taken = true, .friends = true, .gone = true };  // of three, one stays with ours
	AwaitedRule::LessonWatch watch;
	for (int i = 1; i < AwaitedRule::LESSON_ALONE; ++i) {
		CHECK(!watch.Look(left));
	}
	CHECK(watch.Look(left));

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Awaited.cpp"));
	CHECK(code.contains("out.gone = bitten.Gone(others);"));
	const auto forget = code.find("void ForgetWorld()");
	REQUIRE(forget != std::string::npos);
	CHECK(code.find("bitten", forget) == std::string::npos);  // a load is no end of the session
	const auto sync = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	const auto news = sync.find("if (!view.Heard(entry, ours)) {");
	REQUIRE(news != std::string::npos);
	CHECK(sync.find("Awaited::Heard(EditorId(quest), entry.index, a_batch.playerId, ours);", news) != std::string::npos);  // what the session has already is nobody's bite
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	CHECK(session.contains("Awaited::Clear();"));
}

TEST("awaited: Harkon's lesson is each player's own, and its end no stage that waits for a friend to be near")
{
	CHECK(QuestRules::OnlyItsPlayerBegins({ .type = 6, .editorId = std::string{ AwaitedRule::LESSON } }));
	CHECK(!QuestRules::StageRuleOf(QuestRules::STAGE_RULES, AwaitedRule::LESSON_STORY, AwaitedRule::LESSON_OVER));
}

TEST("awaited: Durnehviir, switched off after a friend's stage raised him, is put on his perch until he has spoken, and the row sets no stage")
{
	const auto row = std::ranges::find(ROWS, std::string_view{ "DLC1VQDragon" }, &AwaitedRule::Row::quest);
	REQUIRE(row != ROWS.end());
	CHECK(row->from == 10 && row->until == 30 && row->plugin == "Dawnguard.esm");
	const auto start = AwaitedRule::Clock::time_point{} + seconds{ 100 };
	AwaitedRule::Watch watch;
	CHECK(watch.Look(*row, Seen{ .from = true, .there = true, .off = true, .away = 0.0f }, start - seconds{ 1 }) == Do::kNothing);
	CHECK(watch.Look(*row, Seen{ .from = true, .there = true, .off = true, .away = 0.0f }, start) == Do::kPlace);
	CHECK(watch.Look(*row, Seen{ .from = true, .there = true, .away = 0.0f }, start + seconds{ 1 }) == Do::kNothing);
	AwaitedRule::Watch dead;
	CHECK(dead.Look(*row, Seen{ .from = true, .off = true }, start) == Do::kNothing);  // his script takes a dead one away
	// Before the fight, off as the game has him: the stage before `from` is none, and must not bring 10. Nor is there a scene to end.
	AwaitedRule::Watch before;
	AwaitedRule::Watch after;
	for (int i = 1; i < 200; ++i) {
		CHECK(before.Look(*row, Seen{ .there = true, .off = true, .brought = true }, start + seconds{ i }) == Do::kNothing);
		CHECK(after.Look(*row, Seen{ .from = true, .there = true, .away = 0.0f, .behind = true }, start + seconds{ i }) == Do::kNothing);
	}
	const auto root = SourceTree::Root();
	REQUIRE(root);
	CHECK(SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Awaited.cpp")).contains("LookupForm<T>(a_id, a_row.plugin)"));
}
