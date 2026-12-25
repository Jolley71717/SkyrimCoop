#include "Test.h"

#include "SceneBook.h"
#include "game/SceneRules.h"

#include <vector>

// Scenes that move a quest (docs/DESIGN.md): the server's book of who leads each, and what each game makes of it.

using namespace std::chrono_literals;

namespace
{
	using SceneBook::Answer;
	using SceneBook::Place;
	using SceneRules::Lead;
	using Keys = std::vector<Protocol::NpcKey>;

	constexpr std::uint32_t    ANN = 1, BOB = 2;
	constexpr std::uint32_t    AUDIENCE = 0x00096555, OTHER = 0x00096556;
	constexpr Protocol::NpcKey JARL{ 0x000198C1, 0 };
	constexpr Protocol::NpcKey GUEST{ 0x00029985, 0 };
	const SceneBook::Clock::time_point T0{ 1000s };

	constexpr auto ANYONE = [](const Protocol::NpcKey&) { return true; };
	constexpr auto TOGETHER = [](std::uint32_t) { return true; };
	constexpr auto APART = [](std::uint32_t) { return false; };

	SceneRules::Step Walk(std::uint32_t a_first, std::uint32_t a_last) { return { .package = true, .copy = true, .firstPhase = a_first, .lastPhase = a_last }; }

	SceneRules::Play Following(Place a_at)
	{
		SceneRules::Play play;
		play.Answered(Answer::kFollows);
		play.Heard(a_at);
		return play;
	}
}

TEST("scenes: the first game to play one leads it with its cast, and a second follows")
{
	SceneBook::Book book;
	const auto      ann = book.Say(ANN, AUDIENCE, { 1, 0 }, { JARL, GUEST }, ANYONE, TOGETHER, T0);
	CHECK(ann.answer == Answer::kLeads);
	CHECK((ann.given == Keys{ JARL, GUEST }));
	const auto bob = book.Say(BOB, AUDIENCE, { 1, 0 }, { JARL, GUEST }, ANYONE, TOGETHER, T0);
	CHECK(bob.answer == Answer::kFollows);
	CHECK(bob.leader == ANN);
	CHECK(bob.given.empty());
	CHECK(book.Size() == 1);
	CHECK(book.HeldBy(GUEST, T0) == ANN);
	CHECK(book.Say(ANN, AUDIENCE, { 1, 3 }, { JARL, GUEST }, ANYONE, TOGETHER, T0 + 2s).answer == Answer::kLeads);
}

TEST("scenes: a row ends with its scene, its leader or their silence, and its cast is free")
{
	SceneBook::Book book;
	const auto      begin = [&](SceneBook::Clock::time_point a_now) { return book.Say(ANN, AUDIENCE, { 1, 0 }, { GUEST }, ANYONE, TOGETHER, a_now).answer == Answer::kLeads; };
	CHECK(begin(T0));
	CHECK(!book.End(BOB, AUDIENCE));  // only its leader ends it
	CHECK(book.HeldBy(GUEST, T0) == ANN);
	CHECK(book.End(ANN, AUDIENCE));
	CHECK(book.HeldBy(GUEST, T0) == 0);
	CHECK(begin(T0));
	CHECK(book.Leave(BOB).empty());
	CHECK((book.Leave(ANN) == std::vector{ AUDIENCE }));
	CHECK(book.HeldBy(GUEST, T0) == 0);
	CHECK(begin(T0));
	CHECK(book.Lapsed(T0 + 5s).empty());
	CHECK(book.HeldBy(GUEST, T0 + 5s) == ANN);
	CHECK(book.HeldBy(GUEST, T0 + 6s) == 0);  // before anybody has swept
	CHECK((book.Lapsed(T0 + 6s) == std::vector{ AUDIENCE }));
	CHECK(book.Size() == 0);
}

TEST("scenes: whoever still plays one leads it once its leader fell silent")
{
	SceneBook::Book book;
	CHECK(book.Say(ANN, AUDIENCE, { 1, 2 }, { GUEST }, ANYONE, TOGETHER, T0).answer == Answer::kLeads);
	CHECK(book.Say(BOB, AUDIENCE, { 1, 1 }, { GUEST }, ANYONE, TOGETHER, T0 + 5s).answer == Answer::kFollows);
	const auto bob = book.Say(BOB, AUDIENCE, { 1, 1 }, { GUEST }, ANYONE, TOGETHER, T0 + 6s);
	CHECK(bob.answer == Answer::kLeads);
	CHECK((bob.given == Keys{ GUEST }));
	CHECK(book.Say(ANN, AUDIENCE, { 1, 2 }, { GUEST }, ANYONE, TOGETHER, T0 + 7s).answer == Answer::kFollows);  // back from its load
	CHECK(book.Size() == 1);
}

TEST("scenes: one refused of the cast is not held, and is given once it is free")
{
	SceneBook::Book book;
	const auto      follower = [](const Protocol::NpcKey& a_key) { return a_key != GUEST; };
	CHECK((book.Say(ANN, AUDIENCE, { 1, 0 }, { JARL, GUEST }, follower, TOGETHER, T0).given == Keys{ JARL }));
	CHECK(book.HeldBy(GUEST, T0) == 0);
	CHECK((book.Say(ANN, AUDIENCE, { 1, 0 }, { JARL, GUEST }, ANYONE, TOGETHER, T0 + 2s).given == Keys{ JARL, GUEST }));
	CHECK((book.Say(ANN, AUDIENCE, { 1, 1 }, { JARL }, ANYONE, TOGETHER, T0 + 4s).given == Keys{ JARL }));  // one who died is let go of
	CHECK(book.HeldBy(GUEST, T0 + 4s) == 0);
}

TEST("scenes: an actor in two is in the cast of the one said first")
{
	SceneBook::Book book;
	CHECK((book.Say(ANN, OTHER, { 1, 0 }, { GUEST }, ANYONE, TOGETHER, T0).given == Keys{ GUEST }));
	CHECK((book.Say(BOB, AUDIENCE, { 1, 0 }, { JARL, GUEST }, ANYONE, TOGETHER, T0).given == Keys{ JARL }));
	CHECK(book.HeldBy(GUEST, T0) == ANN);
	CHECK(book.End(ANN, OTHER));
	CHECK((book.Say(BOB, AUDIENCE, { 1, 0 }, { JARL, GUEST }, ANYONE, TOGETHER, T0 + 2s).given == Keys{ JARL, GUEST }));
}

TEST("scenes: a player on another way through the quest waits, and leads their own after")
{
	SceneBook::Book book;
	CHECK(book.Say(ANN, AUDIENCE, { 1, 0 }, { GUEST }, ANYONE, APART, T0).answer == Answer::kLeads);
	CHECK(book.Say(BOB, AUDIENCE, { 1, 0 }, { GUEST }, ANYONE, APART, T0).answer == Answer::kWaits);
	CHECK(book.End(ANN, AUDIENCE));
	CHECK(book.Say(BOB, AUDIENCE, { 1, 0 }, { GUEST }, ANYONE, APART, T0 + 2s).answer == Answer::kLeads);
}

TEST("scenes: one game's rows and casts have an end")
{
	SceneBook::Book book;
	for (std::uint32_t i = 0; i < SceneBook::MAX_ROWS_EACH; ++i) {
		CHECK(book.Say(ANN, 100 + i, { 1, 0 }, {}, ANYONE, TOGETHER, T0).answer == Answer::kLeads);
	}
	CHECK(book.Say(ANN, 99, { 1, 0 }, {}, ANYONE, TOGETHER, T0).answer == Answer::kRefused);
	CHECK(book.Say(ANN, 100, { 1, 1 }, {}, ANYONE, TOGETHER, T0).answer == Answer::kLeads);  // one it has goes on
	Keys many;
	for (std::uint32_t i = 0; i < 40; ++i) {
		many.push_back({ 0x1000 + i, 0 });
	}
	CHECK(book.Say(BOB, 99, { 1, 0 }, many, ANYONE, TOGETHER, T0).given.size() == SceneBook::MAX_CAST);
}

TEST("scenes: one matters by what its quest and its fragments are, not by its name")
{
	using SceneRules::Look;
	using SceneRules::Matters;
	CHECK(Matters(Look{ .questShared = true, .walks = true, .movesOn = true }));
	CHECK(Matters(Look{ .questShared = true, .walks = true, .waitedFor = true }));
	CHECK(!Matters(Look{ .questShared = true, .walks = true }));
	CHECK(!Matters(Look{ .questShared = true, .movesOn = true }));  // nothing in it can wait for a copy
	CHECK(!Matters(Look{ .walks = true, .movesOn = true }));        // a town's lesson that counts its own rounds
	CHECK(SceneRules::MovesOn("Quest", "SetStage"));
	CHECK(SceneRules::MovesOn("ms06questscript", "setcurrentstageid"));
	CHECK(SceneRules::MovesOn("scene", "start"));
	CHECK(SceneRules::MovesOn("Quest", "SetObjectiveCompleted"));
	CHECK(!SceneRules::MovesOn("Sound", "Start"));
	CHECK(!SceneRules::MovesOn("Scene", "Stop"));
	CHECK(!SceneRules::MovesOn("Quest", "GetStage"));
}

TEST("scenes: a game asks for the cast that is there, alive and nobody's own")
{
	using SceneRules::AsksFor;
	CHECK(AsksFor({ .here = true }));
	CHECK(!AsksFor({ .player = true, .here = true }));
	CHECK(!AsksFor({}));
	CHECK(!AsksFor({ .here = true, .dead = true }));
	CHECK(!AsksFor({ .here = true, .friendsSpawn = true }));
	CHECK(!AsksFor({ .here = true, .friendFollows = true }));
}

TEST("scenes: a copy's walk is done here once the leader is past it, not before")
{
	auto play = Following({ 1, 2 });
	CHECK(!SceneRules::Completes(Walk(2, 2), 2, play));  // both at it
	play.Heard({ 1, 3 });
	CHECK(SceneRules::Completes(Walk(2, 2), 2, play));
	CHECK(!SceneRules::Completes(Walk(2, 11), 2, play));  // a longer step holds its last phase only
	play.Heard({ 1, 2 });                                 // a word that came late takes nothing back
	CHECK(SceneRules::Completes(Walk(2, 2), 2, play));
	play.Heard({ 2, 0 });  // the leader's began again, so the round ours goes with is over
	CHECK(SceneRules::Completes(Walk(3, 11), 11, play));
}

TEST("scenes: only a copy's walk in its own phases is ever marked done")
{
	const auto play = Following({ 1, 9 });
	auto       step = Walk(2, 4);
	CHECK(SceneRules::Completes(step, 3, play));
	CHECK(!SceneRules::Completes(step, 1, play));
	CHECK(!SceneRules::Completes(step, 5, play));
	step.copy = false;
	CHECK(!SceneRules::Completes(step, 3, play));
	step = Walk(2, 4);
	step.package = false;
	CHECK(!SceneRules::Completes(step, 3, play));
	step = Walk(2, 4);
	step.done = true;
	CHECK(!SceneRules::Completes(step, 3, play));
}

TEST("scenes: the leader's end lets ours play out, and its loss has us ask")
{
	auto ended = Following({ 1, 11 });
	ended.Ended();
	CHECK(!ended.Asks());
	CHECK(SceneRules::Completes(Walk(3, 11), 11, ended));
	ended.Lost();  // they left after it: still over
	CHECK(!ended.Asks());
	CHECK(SceneRules::Completes(Walk(3, 11), 11, ended));

	auto lost = Following({ 1, 5 });
	lost.Lost();
	CHECK(lost.Asks());
	CHECK(lost.Who() == Lead::kNobody);
	CHECK(!SceneRules::Completes(Walk(2, 2), 2, lost));  // theirs to walk again, in our game
	lost.Answered(Answer::kLeads);
	CHECK(lost.Who() == Lead::kOurs);
	lost.Ended();  // an end said of a lead that is ours now is an old one
	CHECK(lost.Asks());
}

TEST("scenes: one of the cast we could not have holds our scene half a minute, a slow leader as long as they need")
{
	auto step = Walk(2, 2);
	SceneRules::Play ours;
	ours.Answered(Answer::kLeads);
	step.begunFor = 29s;
	CHECK(!SceneRules::Completes(step, 2, ours));
	step.begunFor = 30s;
	CHECK(SceneRules::Completes(step, 2, ours));
	SceneRules::Play waiting;
	waiting.Answered(Answer::kWaits);
	CHECK(SceneRules::Completes(step, 2, waiting));
	step.begunFor = 10min;
	CHECK(!SceneRules::Completes(step, 2, Following({ 1, 2 })));
}
