#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "game/QuestRunRules.h"

#include <chrono>
#include <vector>

// A quest a friend's game starts, asked of the host's (docs/DESIGN.md, "Quests", "Runs and aliases"): what the host's game
// makes of it, both games' books (src/game/QuestRunRules.h), the messages and the server's part. The start itself
// (src/game/QuestSync.cpp) is tested in a game only.

namespace
{
	using namespace std::chrono_literals;
	using namespace QuestRunRules;
	using MT = Protocol::MessageType;
	using A = Protocol::FriendRunAnswer;

	constexpr std::uint8_t  Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }
	constexpr std::uint32_t JOB = 0x05000803;
	constexpr std::uint32_t OTHER = 0x05000804;
	constexpr std::uint32_t REF = 0x000198B0;
	constexpr auto          T0 = Clock::time_point{} + 1000s;

	Here Job()
	{
		Here here;
		here.exists = true;
		here.radiant = true;
		return here;
	}

	Here Story()
	{
		Here here;
		here.exists = true;
		here.shared = true;
		return here;
	}

	const std::vector<AliasRecord> ALIASES{ { 0, false, FillType::kConditions, false }, { 1, true, FillType::kConditions, false } };
	const std::vector<Fill>        FILLS{ { 0, REF, Fill::kRef }, { 1, 0x00018A56, Fill::kLoc } };

	StartPlan PlanWith(const std::vector<Fill>& a_fills, bool a_locations = true, bool a_have = true)
	{
		return PlanStart(ALIASES, &a_fills, a_locations, [=](std::uint32_t, bool) { return a_have; });
	}

	Run Asked(std::uint32_t a_player, std::uint32_t a_quest, std::uint32_t a_number)
	{
		Run run;
		run.playerId = a_player;
		run.questId = a_quest;
		run.run = a_number;
		run.flags = Run::kFilled;
		run.fills = FILLS;
		return run;
	}
}

TEST("friend's quest: the host's game starts a job with the friend's targets, all of them, or not at all")
{
	CHECK(JudgeFriendRun(Job(), FILLS, PlanWith(FILLS)) == A::kTaken);
	CHECK(JudgeFriendRun(Job(), FILLS, PlanWith(FILLS, false)) == A::kCannotFill);        // no location can be given here
	CHECK(JudgeFriendRun(Job(), FILLS, PlanWith(FILLS, true, false)) == A::kCannotFill);  // the target is not loaded here
	const std::vector<Fill> lacking{ { 0, 0, Fill::kUnknown }, FILLS[1] };
	CHECK(JudgeFriendRun(Job(), lacking, PlanWith(lacking)) == A::kCannotFill);  // ... or of a plugin the host lacks
	// a story is the same story with one of the host's in its place
	CHECK(JudgeFriendRun(Story(), lacking, PlanWith(lacking)) == A::kTaken);
	CHECK(JudgeFriendRun(Story(), FILLS, PlanWith(FILLS, false)) == A::kTaken);
	// what only an event fills, and nothing was said for, can't start
	const std::vector<AliasRecord> byEvent{ { 0, false, FillType::kFromEvent, false } };
	const std::vector<Fill>        none;
	CHECK(JudgeFriendRun(Story(), none, PlanStart(byEvent, &none, true, [](std::uint32_t, bool) { return true; })) == A::kCannotFill);
}

TEST("friend's quest: not one the host's game lacks, runs already, or has finished; one that would move its player waits for no one")
{
	const auto plan = PlanWith(FILLS);
	CHECK(JudgeFriendRun(Here{}, FILLS, plan) == A::kNotShared);
	auto here = Job();
	here.radiant = false;
	CHECK(JudgeFriendRun(here, FILLS, plan) == A::kNotShared);
	here = Job();
	here.running = true;
	CHECK(JudgeFriendRun(here, FILLS, plan) == A::kRunsHere);
	here = Job();
	here.starting = true;
	CHECK(JudgeFriendRun(here, FILLS, plan) == A::kRunsHere);
	here = Job();
	here.ended = true;
	CHECK(JudgeFriendRun(here, FILLS, plan) == A::kTaken);  // a job is done again
	here = Story();
	here.ended = true;
	CHECK(JudgeFriendRun(here, FILLS, plan) == A::kEnded);
	here = Story();
	here.startUpMoves = true;
	CHECK(JudgeFriendRun(here, FILLS, plan) == A::kFar);
	here.hostNear = true;
	CHECK(JudgeFriendRun(here, FILLS, plan) == A::kTaken);
}

TEST("friend's quest: a start is asked once; what was done in it before is the session's only when the host took it")
{
	FriendAsks asks;
	const auto one = asks.Ask(JOB, T0);
	REQUIRE(one);
	CHECK(!asks.Ask(JOB, T0 + 5s));
	CHECK(!asks.Answered(A{ 2, JOB, *one + 1, A::kTaken }));  // an older ask's
	CHECK(asks.Answered(A{ 2, JOB, *one, A::kTaken }));
	CHECK(asks.TakeAdopted(JOB));
	CHECK(!asks.TakeAdopted(JOB));  // once

	const auto two = asks.Ask(JOB, T0 + 10s);
	REQUIRE(two);
	CHECK(*two != *one);
	CHECK(asks.Answered(A{ 2, JOB, *two, A::kRunsHere }));
	CHECK(!asks.TakeAdopted(JOB));  // the host's own run: what was done here is not of it
	CHECK(asks.Ask(JOB, T0 + 11s));  // turned down: asked again at its next start
	CHECK(!asks.TakeAdopted(JOB));  // a run that came with no answer is not ours
	CHECK(asks.Ask(OTHER, T0 + 12s));
	CHECK(asks.Ask(OTHER, T0 + 12s + ASK_WAIT));  // no answer came
	const auto last = asks.Ask(JOB, T0 + 60s);
	CHECK(asks.Stopped(JOB) == last);
	CHECK(!asks.Stopped(JOB));
}

TEST("friend's quest: the host's game takes friends' starts one at a time, not while its player is busy, and drops one that waited too long")
{
	FriendStarts starts;
	bool         late = false;
	starts.Hear(Asked(2, JOB, 1), T0);
	starts.Hear(Asked(3, OTHER, 1), T0 + 1s);
	CHECK(starts.Waits(JOB));
	CHECK(!starts.Next(true, T0 + 2s, late));
	auto next = starts.Next(false, T0 + 3s, late);
	REQUIRE(next);
	CHECK(next->questId == JOB);
	CHECK(!late);
	CHECK(!starts.Waits(JOB));
	starts.Made(*next);
	CHECK(starts.StarterOf(JOB) == 2);
	CHECK(starts.StarterOf(OTHER) == 0);
	next = starts.Next(true, T0 + 1s + ASK_KEPT, late);  // busy still: turned down
	REQUIRE(next);
	CHECK(next->questId == OTHER);
	CHECK(late);
	CHECK(!starts.Next(false, T0 + 30s, late));

	// the friend is done with it before it was the session's: stopped here only when it is their start that runs
	CHECK(!starts.Stopped(Asked(3, JOB, 1)));
	CHECK(!starts.Stopped(Asked(2, JOB, 2)));
	CHECK(starts.Stopped(Asked(2, JOB, 1)));
	CHECK(!starts.Stopped(Asked(2, JOB, 1)));
	starts.Hear(Asked(2, JOB, 3), T0 + 31s);
	CHECK(!starts.Stopped(Asked(2, JOB, 3)));  // not begun yet: forgotten
	CHECK(!starts.Waits(JOB));
	starts.Made(Asked(2, JOB, 4));
	starts.Over(JOB);
	CHECK(starts.StarterOf(JOB) == 0);
}

TEST("friend's quest: the messages come back as they went, their form IDs in the other game's order")
{
	static_assert(Type(MT::kFriendRun) == 132);
	static_assert(Type(MT::kFriendRunAnswer) == 133);
	const auto run = Asked(2, JOB, 7);
	CHECK(Protocol::DecodeQuestRun(Protocol::Encode(run, MT::kFriendRun)) == run);
	const A    answer{ 2, JOB, 7, A::kFar };
	auto       packet = Protocol::Encode(answer);
	CHECK(Protocol::DecodeFriendRunAnswer(packet) == answer);
	packet.push_back(0);
	CHECK(!Protocol::DecodeFriendRunAnswer(packet));
	CHECK(!Protocol::DecodeFriendRunAnswer(Protocol::Encode(A{ 2, JOB, 7, A::ANSWER_MAX + 1 })));
	CHECK(!Protocol::DecodeFriendRunAnswer(Protocol::Encode(A{ 2, JOB, 0, A::kTaken })));

	CHECK(FormTranslate::CarriesForms(MT::kFriendRun));
	CHECK(FormTranslate::CarriesForms(MT::kFriendRunAnswer));
	const std::vector<std::string> ours{ "Skyrim.esm", "Mod.esp", "Only.esp" };
	const std::vector<std::string> session{ "Skyrim.esm", "Else.esp", "Mod.esp" };
	const FormIds::Mapper          mapper{ ours, session };
	auto                           mine = run;
	mine.questId = 0x01000803;
	mine.fills = { { 0, 0x02000900, Fill::kRef }, { 1, 0x01000901, Fill::kLoc } };
	const auto out = FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(mine, MT::kFriendRun));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	const auto read = Protocol::DecodeQuestRun(out.packet);
	REQUIRE(read);
	CHECK(Protocol::PeekType(out.packet) == MT::kFriendRun);
	CHECK(read->questId == 0x02000803);
	REQUIRE(read->fills.size() == 2);
	CHECK(read->fills[0].kind == Fill::kUnknown);  // a form of a plugin the session lacks
	CHECK(read->fills[1].refId == 0x02000901);
	const auto back = FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(A{ 2, 0x01000803, 7, A::kTaken }));
	REQUIRE(back.kind == FormTranslate::Result::Kind::kChanged);
	CHECK(Protocol::DecodeFriendRunAnswer(back.packet)->questId == 0x02000803);
}

TEST("a server told the first game from this machine is the host names it, and it again when it comes back")
{
	Server::Options options;
	options.hostFirst = true;
	Fixture f{ options };
	f.fake->SetLocal(1);
	f.fake->SetLocal(2);
	f.fake->SetLocal(3);
	REQUIRE(f.Join(1, Fixture::MakeHello("ada", 77)));
	REQUIRE(f.Join(2, Fixture::MakeHello("ben", 78)));
	(void)f.fake->Take(1);
	f.fake->Deliver(2, Protocol::Encode(Asked(0, JOB, 7), MT::kFriendRun));
	CHECK(f.fake->WaitFor(1, Type(MT::kFriendRun)));
	f.fake->Deliver(1, Protocol::Encode(Asked(0, JOB, 8), MT::kFriendRun));  // the host asks nobody
	REQUIRE(f.fake->Settle());
	for (const auto& packet : f.fake->Take(2)) {
		CHECK(Protocol::PeekType(packet) != MT::kFriendRun);
	}
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("ada", 77)));
	(void)f.fake->Take(3);
	f.fake->Deliver(2, Protocol::Encode(Asked(0, JOB, 9), MT::kFriendRun));
	CHECK(f.fake->WaitFor(3, Type(MT::kFriendRun)));
}

TEST("friend's quest: over the server the ask goes to the host alone, under the friend's number, and the answer to that friend alone")
{
	Server::Options options;
	options.hostIdentity = 77;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(2, Fixture::MakeHello("ben", 78)));
	f.fake->Deliver(2, Protocol::Encode(Asked(0, JOB, 7), MT::kFriendRun));  // no host in: told so
	auto heard = f.fake->WaitFor(2, Type(MT::kFriendRunAnswer));
	REQUIRE(heard);
	CHECK(Protocol::DecodeFriendRunAnswer(*heard)->answer == A::kNotNow);

	REQUIRE(f.Join(1, Fixture::MakeHello("ada", 77)));
	REQUIRE(f.Join(3, Fixture::MakeHello("cat", 79)));
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	(void)f.fake->Take(3);
	f.fake->Deliver(2, Protocol::Encode(Asked(99, JOB, 8), MT::kFriendRun));  // whose it is, the server says
	heard = f.fake->WaitFor(1, Type(MT::kFriendRun));
	REQUIRE(heard);
	const auto run = Protocol::DecodeQuestRun(*heard);
	REQUIRE(run);
	CHECK(run->run == 8);
	CHECK(run->fills == FILLS);
	CHECK(run->playerId != 99);
	CHECK(run->playerId != 0);

	f.fake->Deliver(3, Protocol::Encode(A{ run->playerId, JOB, 8, A::kEnded }));  // not the host's to say
	f.fake->Deliver(1, Protocol::Encode(A{ run->playerId, JOB, 8, A::kTaken }));
	heard = f.fake->WaitFor(2, Type(MT::kFriendRunAnswer));
	REQUIRE(heard);
	CHECK(Protocol::DecodeFriendRunAnswer(*heard)->answer == A::kTaken);
	REQUIRE(f.fake->Settle());
	for (const auto& packet : f.fake->Take(3)) {
		CHECK(Protocol::PeekType(packet) != MT::kFriendRun);
		CHECK(Protocol::PeekType(packet) != MT::kFriendRunAnswer);
	}
}
