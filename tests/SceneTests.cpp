#include "Test.h"

#include "FormTranslate.h"
#include "Protocol.h"
#include "SceneBook.h"
#include "ServerFixture.h"
#include "game/NpcRules.h"
#include "game/PexRead.h"
#include "game/SceneRules.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <thread>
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

TEST("scenes: one another game leads is known, played here or not, until it is over, lost or ours")
{
	using What = Protocol::SceneWhat;
	SceneRules::Elsewhere elsewhere;
	const auto            led = [&] { return elsewhere.Scenes().contains(AUDIENCE); };
	elsewhere.Heard(AUDIENCE, What::kFollows);
	CHECK(led());
	elsewhere.Heard(OTHER, What::kOver);
	elsewhere.Heard(AUDIENCE, What::kFollows);  // its next phase
	CHECK(led());
	for (const auto end : { What::kOver, What::kLost, What::kLeads, What::kRefused }) {
		elsewhere.Heard(AUDIENCE, What::kWaits);  // on another way through the quest: led all the same
		CHECK(led());
		elsewhere.Heard(AUDIENCE, end);
		CHECK(!led());
	}
	for (std::uint32_t id = 1; id <= 100; ++id) {
		elsewhere.Heard(id, What::kFollows);
	}
	CHECK(elsewhere.Scenes().size() == SceneRules::Elsewhere::MOST);
	elsewhere.Clear();
	CHECK(elsewhere.Scenes().empty());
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

TEST("scenes: the lead passes to a game further on whose walks wait for a leader who gets no further")
{
	SceneBook::Book book;
	const auto say = [&](std::uint32_t a_player, Place a_at, SceneBook::Clock::duration a_when, const auto& a_together) {
		return book.Say(a_player, AUDIENCE, a_at, { GUEST }, ANYONE, a_together, T0 + a_when).answer;
	};
	// Ann's scene waits for a word of hers, and she left the PC; Bob said his own, and the walk after it is Ann's guest's.
	for (auto when = 0s; when < 30s; when += 2s) {
		CHECK(say(ANN, { 3, 2 }, when, TOGETHER) == Answer::kLeads);
		CHECK(say(BOB, { 1, 3 }, when, TOGETHER) == Answer::kFollows);
	}
	CHECK(say(ANN, { 3, 2 }, 30s, TOGETHER) == Answer::kLeads);
	CHECK(say(BOB, { 1, 3 }, 30s, TOGETHER) == Answer::kLeads);
	CHECK(book.HeldBy(GUEST, T0 + 30s) == BOB);
	CHECK(say(ANN, { 3, 2 }, 32s, TOGETHER) == Answer::kFollows);  // behind him: it does not come back to her
	CHECK(say(BOB, { 1, 3 }, 62s, TOGETHER) == Answer::kLeads);
	CHECK(say(ANN, { 3, 2 }, 63s, TOGETHER) == Answer::kFollows);
}

TEST("scenes: one further on who left, fell silent or is done with the scene keeps the lead from nobody else who is further on")
{
	constexpr std::uint32_t CEDRIC = 3;
	enum class Goes
	{
		kLeaves,
		kFallsSilent,
		kIsDone,
	};
	for (const auto goes : { Goes::kLeaves, Goes::kFallsSilent, Goes::kIsDone }) {
		SceneBook::Book book;
		const auto say = [&](std::uint32_t a_player, Place a_at, SceneBook::Clock::duration a_when) {
			return book.Say(a_player, AUDIENCE, a_at, { GUEST }, ANYONE, TOGETHER, T0 + a_when).answer;
		};
		for (auto when = 0s; when < 10s; when += 2s) {
			CHECK(say(ANN, { 1, 2 }, when) == Answer::kLeads);
			CHECK(say(BOB, { 1, 3 }, when) == Answer::kFollows);  // the first one further on
			CHECK(say(CEDRIC, { 1, 3 }, when) == Answer::kFollows);
		}
		if (goes == Goes::kLeaves) {
			CHECK(book.Leave(BOB).empty());
		} else if (goes == Goes::kIsDone) {
			CHECK(!book.End(BOB, AUDIENCE));
		}
		// His own half minute, from when he is the first: at once, or once the one before was not heard for LAPSE.
		const auto from = goes == Goes::kFallsSilent ? 14s : 10s;
		auto       led = Answer::kFollows;
		for (auto when = 10s; when < 60s && led == Answer::kFollows; when += 2s) {
			CHECK(say(ANN, { 1, 2 }, when) == Answer::kLeads);
			led = say(CEDRIC, { 1, 3 }, when);
			CHECK((led == Answer::kLeads) == (when >= from + SceneBook::AHEAD_WAITS));
		}
		CHECK(led == Answer::kLeads);
		CHECK(book.Leader(AUDIENCE) == CEDRIC);
	}
}

TEST("scenes: a leader who gets on keeps the lead, and one on another way is passed by nobody")
{
	SceneBook::Book book;
	const auto say = [&](std::uint32_t a_player, Place a_at, SceneBook::Clock::duration a_when, const auto& a_together) {
		return book.Say(a_player, AUDIENCE, a_at, { GUEST }, ANYONE, a_together, T0 + a_when).answer;
	};
	for (auto when = 0s; when < 90s; when += 2s) {
		CHECK(say(ANN, { 1, static_cast<std::uint32_t>(when / 20s) }, when, TOGETHER) == Answer::kLeads);
		CHECK(say(BOB, { 1, 9 }, when, TOGETHER) == Answer::kFollows);
	}
	for (auto when = 90s; when < 180s; when += 2s) {
		CHECK(say(ANN, { 1, 5 }, when, APART) == Answer::kLeads);
		CHECK(say(BOB, { 1, 9 }, when, APART) == Answer::kWaits);
	}
	// Bob got on himself, or is level with her: he waits for nobody.
	for (auto when = 180s; when < 270s; when += 2s) {
		CHECK(say(ANN, { 1, 5 }, when, TOGETHER) == Answer::kLeads);
		CHECK(say(BOB, { 1, when < 220s ? 10 + static_cast<std::uint32_t>(when / 20s) : 5 }, when, TOGETHER) == Answer::kFollows);
	}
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

TEST("scenes: one is of one quest, and its leader is given so many actors in all, however its cast changes")
{
	constexpr std::uint32_t QUEST_A = 0x00096000, QUEST_B = 0x00096001;
	SceneBook::Book         book;
	CHECK(book.Say(ANN, AUDIENCE, { 1, 0 }, { GUEST }, ANYONE, TOGETHER, T0, QUEST_A).answer == Answer::kLeads);
	const auto other = book.Say(BOB, AUDIENCE, { 1, 5 }, { JARL }, ANYONE, TOGETHER, T0 + 1s, QUEST_B);
	CHECK(other.answer == Answer::kWaits);
	CHECK(other.leader == ANN);
	CHECK(book.Say(ANN, AUDIENCE, { 1, 1 }, { JARL }, ANYONE, TOGETHER, T0 + 1s, QUEST_B).answer == Answer::kRefused);
	CHECK(book.HeldBy(JARL, T0 + 1s) == 0);
	CHECK(book.HeldBy(GUEST, T0 + 1s) == ANN);  // the row is as it was
	CHECK(book.Say(BOB, AUDIENCE, { 1, 0 }, { GUEST }, ANYONE, TOGETHER, T0 + SceneBook::LAPSE, QUEST_B).answer == Answer::kLeads);  // a silent leader's row binds nobody

	SceneBook::Book one;
	std::size_t     given = 0;
	for (std::uint32_t i = 0; i < 2 * SceneBook::MAX_CAST; ++i) {
		given += one.Say(ANN, OTHER, { 1, 0 }, { { 0x1000 + i, 0 } }, ANYONE, TOGETHER, T0).given.size();
	}
	CHECK(given == SceneBook::MAX_CAST);
	CHECK(one.Say(ANN, OTHER, { 1, 0 }, { { 0x1000, 0 } }, ANYONE, TOGETHER, T0).given.size() == 1);  // one of them comes back
}

TEST("scenes: one that ran to its end is over, and one cut off before it is lost, so a friend's goes on to its own")
{
	using SceneRules::End;
	using What = Protocol::SceneWhat;
	// What the mark was each time the engine's call came for the scene, till it plays no more.
	const auto word = [](std::initializer_list<int> a_closing, bool a_hooked = true) {
		auto end = End::kNotSeen;
		for (const auto mark : a_closing) {
			end = SceneRules::Ending(end, static_cast<std::uint8_t>(mark));
		}
		return SceneRules::WordAtEnd(a_hooked, end);
	};
	CHECK(word({ 0 }) == What::kOver);
	CHECK(word({ 0, 1, 1 }) == What::kOver);  // its quest runs: the call comes again to finish it
	CHECK(word({ 1 }) == What::kLost);        // stopped, and finished by the same call
	CHECK(word({ 1, 1 }) == What::kLost);
	CHECK(word({}) == What::kLost);           // its quest was stopped: the call never comes
	CHECK(word({ 7 }) == What::kOver);        // no mark at all in this version: nobody can tell
	CHECK(word({ 7, 1 }) == What::kOver);
	CHECK(word({}, false) == What::kOver);    // not hooked: nor here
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

TEST("scenes: another leader's word counts from the first, whatever round the last one was in")
{
	SceneRules::Play play;
	play.Answered(Answer::kFollows);
	play.Heard({ 4, 7 }, ANN);
	play.Answered(Answer::kFollows);  // Bob leads now, and no word came that Ann does not
	play.Heard({ 1, 3 }, BOB);
	CHECK(!SceneRules::Completes(Walk(3, 3), 3, play));  // Ann was past it, and it is Bob's to walk now
	play.Heard({ 1, 4 }, BOB);
	CHECK(SceneRules::Completes(Walk(3, 3), 3, play));
	CHECK(!SceneRules::Completes(Walk(8, 8), 8, play));
	play.Heard({ 1, 9 }, BOB);
	CHECK(SceneRules::Completes(Walk(8, 8), 8, play));
}

TEST("scenes: a lead of ours that lapsed is ours no more, till we are given it again")
{
	SceneRules::Play play;
	play.Answered(Answer::kLeads);
	play.Lost();  // a menu, or our player left the room
	CHECK(play.Who() == Lead::kNobody);
	CHECK(play.Asks());
	play.Answered(Answer::kLeads);
	CHECK(play.Who() == Lead::kOurs);
}

TEST("scenes: a player whose controls the scene took does not wait for one of the cast who was left behind")
{
	SceneRules::Play alone;
	alone.Answered(Answer::kLeads);
	SceneRules::Step step{ .package = true, .away = true, .firstPhase = 2, .lastPhase = 4, .stood = 90s, .locked = true };
	CHECK(SceneRules::Completes(step, 4, alone));
	CHECK(!SceneRules::Completes(step, 1, alone));
	CHECK(!SceneRules::Completes(step, 5, alone));
	step.stood = 89s;
	CHECK(!SceneRules::Completes(step, 4, alone));
	step.stood = 10min;
	step.locked = false;  // the engine walks it here, as it does alone
	CHECK(!SceneRules::Completes(step, 4, alone));
	step.locked = true;
	step.away = false;  // here, and ours: its own walk ends the step
	CHECK(!SceneRules::Completes(step, 4, alone));
}

TEST("scenes: one of the cast who went away is away, ours to run or nobody's, and holds no locked player for good")
{
	const auto ends = [](std::uint32_t a_runner, bool a_here) {
		SceneRules::Play play;
		play.Answered(Answer::kLeads);
		SceneRules::Step step{ .package = true, .lastPhase = 4, .stood = 90s, .locked = true };
		SceneRules::RunBy(step, a_runner, ANN, a_here);
		return SceneRules::Completes(step, 4, play);
	};
	CHECK(ends(ANN, false));  // kept as ours though it left
	CHECK(ends(0, false));
	CHECK(!ends(ANN, true));  // here and ours: its own walk ends the step
	CHECK(!ends(0, true));
	CHECK(ends(BOB, true));   // a friend's, wherever it is
	CHECK(ends(BOB, false));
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

TEST("scenes: a player whose controls the scene took is not held by a leader who gets no further")
{
	auto step = Walk(2, 11);
	step.locked = true;
	step.stood = 89s;
	const auto play = Following({ 1, 4 });
	CHECK(!SceneRules::Completes(step, 11, play));
	step.stood = 90s;
	CHECK(SceneRules::Completes(step, 11, play));
	step.locked = false;  // they can walk away: the leader has as long as they like
	CHECK(!SceneRules::Completes(step, 11, play));
}

TEST("scenes: a fragment that sets a stage is known by what it calls it on")
{
	PexRead::Script script{ .name = "SF_Scene", .parent = "Scene" };
	script.variables = { { "::pFX_var", "ObjectReference" }, { "::pQuest_var", "MyQuestScript" } };
	const auto calls = [&](const char* a_function, const char* a_on, const char* a_in = "Fragment_2", std::vector<PexRead::Named> a_locals = {}) {
		script.functions = { { .name = a_in, .locals = std::move(a_locals), .code = { { .op = PexRead::kCallMethod, .args = { a_function, a_on, "::nonevar" } } } } };
		return SceneRules::MovesOn(script);
	};
	CHECK(calls("SetStage", "::temp0", "Fragment_2", { { "::temp0", "Quest" } }));  // GetOwningQuest().SetStage(57)
	CHECK(calls("setstage", "::PQUEST_var"));
	CHECK(!calls("PlayAnimation", "::pFX_var"));
	CHECK(calls("SetStage", "::temp0"));           // of no known type: only a quest has it
	CHECK(!calls("Start", "::temp0"));             // many things start: of no known type, it is none of a quest's
	CHECK(!calls("SetStage", "::pQuest_var", "OnInit"));  // no fragment: nothing of the scene's own runs it
	CHECK(calls("Start", "self"));                 // the scene begins itself again
	CHECK(!SceneRules::MovesOn(PexRead::Script{}));
}

TEST("scenes: the leader keeps the cast however far they walk from our player")
{
	using NpcRules::Ask;
	NpcRules::Facts facts;
	facts.owner = NpcRules::Owner::kUs;
	facts.nearestFriend = 100.0f;  // and our player is in another space than they
	CHECK(NpcRules::Decide(facts, T0) == Ask::kRelease);
	facts.cast = true;
	CHECK(NpcRules::Decide(facts, T0) == Ask::kNone);
	facts.stopped = NpcRules::STOPPED_AFTER;  // our world stands still: the scene with it
	CHECK(NpcRules::Decide(facts, T0) == Ask::kRelease);
}

TEST("scenes: one of the cast we could not have holds our scene half a minute, a slow leader as long as they need")
{
	auto step = Walk(2, 2);
	SceneRules::Play ours;
	ours.Answered(Answer::kLeads);
	step.stood = 29s;
	CHECK(!SceneRules::Completes(step, 2, ours));
	step.stood = 30s;
	CHECK(SceneRules::Completes(step, 2, ours));
	SceneRules::Play waiting;
	waiting.Answered(Answer::kWaits);
	CHECK(SceneRules::Completes(step, 2, waiting));
	step.stood = 10min;
	CHECK(!SceneRules::Completes(step, 2, Following({ 1, 2 })));
}

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using What = Protocol::SceneWhat;
	using Protocol::Scene;

	constexpr std::uint32_t QUEST = 0x00057F99;

	Scene Plays(std::uint16_t a_phase, Keys a_cast, std::uint16_t a_round = 1)
	{
		return { .scene = AUDIENCE, .quest = QUEST, .round = a_round, .phase = a_phase, .cast = std::move(a_cast) };
	}

	struct Session
	{
		Fixture                                         f;
		std::map<PeerId, std::vector<Scene>>            scenes;
		std::map<PeerId, std::vector<Protocol::NpcOwner>> owners;

		void Join(PeerId a_peer) { REQUIRE(f.Join(a_peer, Fixture::MakeHello("Player " + std::to_string(a_peer)))); }
		template <class T>
		void Say(PeerId a_peer, const T& a_msg)
		{
			f.fake->Deliver(a_peer, Protocol::Encode(a_msg));
		}
		void Claim(PeerId a_peer, Protocol::NpcKey a_key, Why a_why) { Say(a_peer, Protocol::NpcClaims{ .claims = { { a_key, a_why } } }); }
		// What each heard since the last time.
		void Hear(std::initializer_list<PeerId> a_peers)
		{
			REQUIRE(f.fake->Settle());
			scenes.clear();
			owners.clear();
			for (const auto peer : a_peers) {
				for (auto& sent : f.fake->TakeSent(peer)) {
					if (Protocol::PeekType(sent.data) == MT::kScene) {
						const auto msg = Protocol::DecodeScene(sent.data);
						REQUIRE(msg);
						CHECK(sent.reliable);
						scenes[peer].push_back(*msg);
					} else if (Protocol::PeekType(sent.data) == MT::kNpcOwners) {
						const auto msg = Protocol::DecodeNpcOwners(sent.data);
						REQUIRE(msg);
						owners[peer].insert(owners[peer].end(), msg->owners.begin(), msg->owners.end());
					}
				}
			}
		}
		bool Owns(PeerId a_told, Protocol::NpcKey a_key, std::uint32_t a_player) const
		{
			const auto it = owners.find(a_told);
			return it != owners.end() && std::ranges::any_of(it->second, [&](const Protocol::NpcOwner& a_one) { return a_one.key == a_key && a_one.owner == a_player; });
		}
	};
}

TEST("scene messages: number, round trip, what is refused, and another load order's cast")
{
	static_assert(static_cast<std::uint8_t>(MT::kScene) == 226);
	static_assert(Protocol::VERSION >= 52);
	for (const Scene& msg : { Plays(3, { JARL, GUEST }), Scene{ .player = 2, .scene = AUDIENCE, .what = What::kLost } }) {
		CHECK(Protocol::DecodeScene(Protocol::Encode(msg)) == msg);
	}
	CHECK(!Protocol::DecodeScene(Protocol::Encode(Scene{ .quest = QUEST })));
	CHECK(!Protocol::DecodeScene(Protocol::Encode(Plays(0, { Protocol::NpcKey{} }))));
	CHECK(!Protocol::DecodeScene(Protocol::Encode(Scene{ .scene = AUDIENCE, .what = static_cast<What>(7) })));
	auto bytes = Protocol::Encode(Plays(0, {}));
	bytes.back() = Protocol::MAX_SCENE_CAST + 1;
	CHECK(!Protocol::DecodeScene(bytes));

	using Kind = FormTranslate::Result::Kind;
	const FormIds::Mapper edge(Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp" }, {}), Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "B.esp" }, {}));
	const auto in = [&](const Scene& a_msg) { return FormTranslate::Translate(edge, FormTranslate::Way::kToLocal, Protocol::Encode(a_msg)); };
	const auto mine = in(Scene{ .scene = 0x02000ABC, .quest = 0x02000ABD, .cast = { { 0x02000001, 0 }, { 0x01000001, 0 }, JARL } });
	REQUIRE(mine.kind == Kind::kChanged);
	CHECK((Protocol::DecodeScene(mine.packet) == Scene{ .scene = 0x01000ABC, .quest = 0x01000ABD, .cast = { { 0x01000001, 0 }, JARL } }));  // one A.esp placed is not here
	CHECK(in(Scene{ .scene = 0x01000ABC, .quest = QUEST }).kind == Kind::kDrop);
}

TEST("scene server: the leader is given the cast, whoever ran it, and keeps it from a fight, a follower's word and the nearest")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Claim(2, GUEST, Why::kHave);
	s.Hear({ 1, 2 });
	CHECK(s.Owns(1, GUEST, 2));

	s.Say(1, Plays(0, { JARL, GUEST }));
	s.Hear({ 1, 2 });
	REQUIRE(s.scenes[1].size() == 1);
	CHECK(s.scenes[1][0].what == What::kLeads);
	CHECK((s.scenes[1][0].cast == Keys{ JARL, GUEST }));
	CHECK(s.Owns(2, GUEST, 1));
	CHECK(s.Owns(2, JARL, 1));

	for (const auto why : { Why::kHave, Why::kFight, Why::kFollower, Why::kScene }) {
		s.Claim(2, GUEST, why);
		s.Hear({ 1, 2 });
		CHECK(s.Owns(2, GUEST, 1));  // refused, and told whose
		CHECK(!s.Owns(1, GUEST, 2));
	}
	// Run by nobody for a moment, so no rule of who had it last refuses: the scene alone holds it, and its leader has it back.
	s.Claim(1, GUEST, Why::kRelease);
	s.Hear({ 1, 2 });
	CHECK(s.Owns(2, GUEST, 0));
	s.Claim(2, GUEST, Why::kFight);
	s.Hear({ 1, 2 });
	CHECK(!s.Owns(1, GUEST, 2));
	CHECK(!s.Owns(2, GUEST, 2));
	s.Say(1, Plays(0, { JARL, GUEST }));
	s.Hear({ 1, 2 });
	CHECK(s.Owns(2, GUEST, 1));

	s.Say(1, Scene{ .scene = AUDIENCE, .what = What::kOver });
	s.Claim(1, GUEST, Why::kRelease);
	s.Hear({ 1, 2 });
	REQUIRE(s.scenes[2].size() == 1);
	CHECK(s.scenes[2][0].what == What::kOver);
	s.Claim(2, GUEST, Why::kFight);
	s.Hear({ 1, 2 });
	CHECK(s.Owns(1, GUEST, 2));
}

TEST("scene server: a second game follows, hears each phase, and leads once the leader left")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Say(1, Plays(0, { GUEST }));
	s.Say(2, Plays(0, { GUEST }));
	s.Hear({ 1, 2 });
	REQUIRE(s.scenes[2].size() == 2);  // the first's news, and its own answer
	CHECK(s.scenes[2][1].what == What::kFollows);
	CHECK(s.scenes[2][1].player == 1);
	CHECK(!s.Owns(1, GUEST, 2));

	s.Say(1, Plays(0, { GUEST }));  // said again: no news
	s.Hear({ 1, 2 });
	CHECK(s.scenes[2].empty());
	s.Say(1, Plays(4, { GUEST }));
	s.Hear({ 1, 2 });
	REQUIRE(s.scenes[2].size() == 1);
	CHECK(s.scenes[2][0].what == What::kFollows);
	CHECK(s.scenes[2][0].phase == 4);

	s.f.fake->Goodbye(1);
	s.Hear({ 2 });
	REQUIRE(s.scenes[2].size() == 1);
	CHECK(s.scenes[2][0].what == What::kLost);
	s.Say(2, Plays(1, { GUEST }));
	s.Hear({ 2 });
	REQUIRE(s.scenes[2].size() == 1);
	CHECK(s.scenes[2][0].what == What::kLeads);
	CHECK(s.Owns(2, GUEST, 2));
}

TEST("scene server: a leader's scene that was cut off is lost to the others, and one of them leads its own on")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Say(1, Plays(2, { GUEST }));
	s.Say(2, Plays(1, { GUEST }));
	s.Hear({ 1, 2 });
	s.Say(2, Scene{ .scene = AUDIENCE, .what = What::kLost });  // not the one who leads
	s.Hear({ 1, 2 });
	CHECK(s.scenes[1].empty());
	s.Say(1, Scene{ .scene = AUDIENCE, .what = What::kLost });
	s.Say(2, Plays(1, { GUEST }));
	s.Hear({ 1, 2 });
	REQUIRE(s.scenes[2].size() == 2);
	CHECK(s.scenes[2][0].what == What::kLost);
	CHECK(s.scenes[2][1].what == What::kLeads);
	CHECK(s.Owns(1, GUEST, 2));
}

TEST("scene server: a leader that says no more, as in a load, loses it by itself")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Say(1, Plays(2, { GUEST }));
	s.Hear({ 1, 2 });
	bool lost = false;
	for (int i = 0; i < 100 && !lost; ++i) {
		std::this_thread::sleep_for(100ms);
		s.Hear({ 1, 2 });
		lost = std::ranges::any_of(s.scenes[2], [](const Scene& a_msg) { return a_msg.what == What::kLost; });
	}
	CHECK(lost);
	s.Claim(2, GUEST, Why::kFight);
	s.Hear({ 1, 2 });
	CHECK(s.Owns(1, GUEST, 2));
}

TEST("scene server: a friend's follower and a dead one are not given")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Say(2, Protocol::Followers{ { JARL.id } });
	s.Claim(1, GUEST, Why::kHave);
	s.Say(1, Protocol::NpcDeaths{ .deaths = { { GUEST, 0, 0 } } });
	s.Hear({ 1, 2 });
	s.Say(1, Plays(0, { JARL, GUEST }));
	s.Hear({ 1, 2 });
	REQUIRE(s.scenes[1].size() == 1);
	CHECK(s.scenes[1][0].what == What::kLeads);
	CHECK(s.scenes[1][0].cast.empty());
}

TEST("scenes: a phase that waits to see a dead one seated goes on, and no other phase does")
{
	using SceneRules::NeverSits;
	using SceneRules::SEAT_WAITS;
	// DLC2MQ05's scene in the village, phase 9: Storn sits, that or further
	constexpr SceneRules::Seat storn{ .only = true, .ofCast = true, .atLeast = true, .state = 3.0f, .dead = true };
	CHECK(NeverSits(storn, SEAT_WAITS));
	CHECK(NeverSits(storn, 5min));
	CHECK(!NeverSits(storn, SEAT_WAITS - 1ms));
	const auto but = [&](auto a_change) {
		auto seat = storn;
		a_change(seat);
		return NeverSits(seat, 5min);
	};
	CHECK(!but([](auto& a) { a.dead = false; }));     // he is on his way to it
	CHECK(!but([](auto& a) { a.only = false; }));     // the phase asks for more
	CHECK(!but([](auto& a) { a.ofCast = false; }));   // our player's seat
	CHECK(!but([](auto& a) { a.atLeast = false; }));  // until he rides no more
	CHECK(!but([](auto& a) { a.state = 2.0f; }));     // Miraak's end has its own way out
	CHECK(!NeverSits(SceneRules::Seat{}, 5min));      // a phase with no such condition
}

TEST("scenes: a list out of the way comes back, however the calls that must not see it lie over each other")
{
	int   list = 0;
	int*  head = &list;
	SceneRules::OutOfTheWay<int> away;
	away.Take(head);
	CHECK(head == nullptr);
	CHECK(away.Kept() == &list);
	CHECK(away.Back(head));
	CHECK(head == &list);
	// a second thread comes in while the first is there, and leaves last
	away.Take(head);
	away.Take(head);
	CHECK(away.Kept() == &list);
	CHECK(!away.Back(head));
	CHECK(head == nullptr);  // the other is still in it
	CHECK(away.Back(head));
	CHECK(head == &list);
}
