#include "Test.h"

#include "Protocol.h"
#include "TrapBook.h"
#include "game/PuzzleRules.h"
#include "game/TrapRules.h"

using namespace std::chrono_literals;
using Protocol::Trap;
using Protocol::TrapKind;
using PuzzleRules::RingVerdict;

namespace
{
	const auto T0 = PuzzleRules::Clock::time_point{} + 1h;

	constexpr std::uint32_t RING = 0x0004E2BA;
	constexpr std::uint32_t DOOR = 0x0004E2B9;

	Trap Word(std::uint32_t a_ref, TrapKind a_kind, std::uint8_t a_phase)
	{
		return { .ref = a_ref, .base = 0x1234, .kind = a_kind, .phase = a_phase };
	}
}

TEST("claw doors: a ring and a keyhole are told by their scripts, by what extends them, and a mod's renamed copy by its shape")
{
	CHECK(TrapRules::Classify({ "hallofstorieskeyholescript", "ObjectReference" }) == TrapKind::kPuzzleDoor);
	CHECK(TrapRules::Classify({ "SnowVeilKeyholeScript" }) == TrapKind::kPuzzleDoor);
	CHECK(TrapRules::Classify({ "MyRing", "HallofStoriesDiskScript", "ObjectReference" }) == TrapKind::kPuzzleRing);
	CHECK(TrapRules::Classify({ "ObjectReference" }) == TrapKind::kNone);

	using PuzzleRules::KindOfShape;
	CHECK(KindOfShape({ .functions = { "opendoor", "checkSuccess" }, .properties = { "PuzzleSolved", "doorBase", "myKey" } }) == TrapKind::kPuzzleDoor);
	CHECK(KindOfShape({ .functions = { "RotateRingToState" }, .properties = { "initialState", "solveState" } }) == TrapKind::kPuzzleRing);
	// A door's script that only happens to have an openDoor, or a pillar with a solve state, is neither.
	CHECK(KindOfShape({ .functions = { "openDoor" }, .properties = { "doorBase" } }) == TrapKind::kNone);
	CHECK(KindOfShape({ .functions = { "RotatePillar" }, .properties = { "initialState", "solveState" } }) == TrapKind::kNone);
	CHECK(KindOfShape({}) == TrapKind::kNone);
}

TEST("claw doors: a ring's state is its position; the keyhole is shut, judging, or open")
{
	CHECK(PuzzleRules::PositionOf("position01") == 1);
	CHECK(PuzzleRules::PositionOf("Position03") == 3);
	CHECK(PuzzleRules::PositionOf("busy") == 0);
	CHECK(PuzzleRules::PositionOf("") == 0);
	using TrapRules::Look;
	CHECK(TrapRules::LookOf(TrapKind::kPuzzleDoor, "mainState") == Look::kArmed);
	CHECK(TrapRules::LookOf(TrapKind::kPuzzleDoor, "") == Look::kArmed);
	CHECK(TrapRules::LookOf(TrapKind::kPuzzleDoor, "busy") == Look::kBusy);
	CHECK(TrapRules::LookOf(TrapKind::kPuzzleDoor, "done") == Look::kFired);
	CHECK(TrapRules::LookOf(TrapKind::kPuzzleRing, "position01") == Look::kUnknown);
}

TEST("claw doors: the words fit, supersede and are kept: a ring's last position, a door opened once")
{
	for (std::uint8_t position = 1; position <= 3; ++position) {
		CHECK(Protocol::TrapWordFits(TrapKind::kPuzzleRing, position));
	}
	CHECK(!Protocol::TrapWordFits(TrapKind::kPuzzleRing, 0));
	CHECK(!Protocol::TrapWordFits(TrapKind::kPuzzleRing, 4));
	CHECK(Protocol::TrapWordFits(TrapKind::kPuzzleDoor, Trap::kFired));
	CHECK(!Protocol::TrapWordFits(TrapKind::kPuzzleDoor, Trap::kDisarmed));
	CHECK(!Protocol::TrapWordFits(TrapKind::kPuzzleDoor, Trap::kArmed));

	TrapBook book;
	Trap     out;
	CHECK(book.Report(Word(RING, TrapKind::kPuzzleRing, 2), 1, out) == TrapBook::Take::kNews);
	CHECK(book.Report(Word(RING, TrapKind::kPuzzleRing, 2), 2, out) == TrapBook::Take::kSame);
	CHECK(book.Report(Word(RING, TrapKind::kPuzzleRing, 3), 2, out) == TrapBook::Take::kNews);
	CHECK(book.Report(Word(RING, TrapKind::kPuzzleRing, 1), 1, out) == TrapBook::Take::kNews);
	CHECK(book.Report(Word(DOOR, TrapKind::kPuzzleDoor, Trap::kFired), 1, out) == TrapBook::Take::kNews);
	CHECK(book.Report(Word(DOOR, TrapKind::kPuzzleDoor, Trap::kFired), 2, out) == TrapBook::Take::kSame);
	CHECK(book.Report(Word(0x500, TrapKind::kTripwire, Trap::kFired), 1, out) == TrapBook::Take::kNews);
	// A joiner hears all of it; the player who did it hears the puzzle's again (a load), never their own trap.
	CHECK(book.For(3).size() == 3);
	const auto own = book.For(1);
	REQUIRE(own.size() == 2);
	CHECK(own[0].ref == RING);
	CHECK(own[0].phase == 1);
	CHECK(own[1].ref == DOOR);
}

TEST("claw doors: a ring our player turned is told by where it came to, each turn; one turned for a friend, or by the save, is not")
{
	PuzzleRules::RingWatch rings;
	CHECK(!rings.Read(RING, 0, T0));  // its cell not loaded yet
	CHECK(!rings.Read(RING, 1, T0));
	CHECK(!rings.Read(RING, 2, T0 + 1s));  // no use of ours: a script's
	rings.Used(RING, T0 + 2s);
	CHECK(!rings.Read(RING, 0, T0 + 2s));  // turning
	rings.Used(RING, T0 + 3s);  // again before the first turn was read
	CHECK(rings.Read(RING, 3, T0 + 3s) == 3);
	CHECK(!rings.Read(RING, 0, T0 + 4s));
	CHECK(rings.Read(RING, 1, T0 + 5s) == 1);
	CHECK(!rings.Read(RING, 1, T0 + 6s));
	rings.Made(RING);  // a friend's word turns it now
	CHECK(!rings.Read(RING, 2, T0 + 7s));
	rings.Used(RING, T0 + 8s);
	CHECK(!rings.Read(RING, 3, T0 + 8s + PuzzleRules::USE_CREDIT));
	rings.Forget(RING);
	CHECK(rings.Size() == 0);
}

TEST("claw doors: a friend's ring is turned until it stands there; not while it turns, its door judges, or the door is open")
{
	const PuzzleRules::RingFacts at1{ .loaded = true, .settled = true, .sameRing = true, .position = 1 };
	using PuzzleRules::JudgeRing;
	CHECK(JudgeRing(3, at1) == RingVerdict::kTurn);
	CHECK(JudgeRing(1, at1) == RingVerdict::kDone);
	CHECK(JudgeRing(0, at1) == RingVerdict::kSkip);
	CHECK(JudgeRing(4, at1) == RingVerdict::kSkip);
	auto f = at1;
	f.loaded = false;
	CHECK(JudgeRing(3, f) == RingVerdict::kWait);
	f = at1;
	f.settled = false;
	CHECK(JudgeRing(3, f) == RingVerdict::kWait);
	f = at1;
	f.position = 0;
	CHECK(JudgeRing(3, f) == RingVerdict::kWait);
	f = at1;
	f.justTurned = true;
	CHECK(JudgeRing(3, f) == RingVerdict::kWait);
	f = at1;
	f.doorBusy = true;
	CHECK(JudgeRing(3, f) == RingVerdict::kWait);
	f = at1;
	f.doorOpen = true;
	CHECK(JudgeRing(3, f) == RingVerdict::kDone);
	f = at1;
	f.sameRing = false;
	CHECK(JudgeRing(3, f) == RingVerdict::kSkip);
	f = at1;
	f.turns = PuzzleRules::MAX_TURNS;
	CHECK(JudgeRing(3, f) == RingVerdict::kGiveUp);
}

TEST("claw doors: a door opens by its own judging once the puzzle reads solved, or by its opening when it has no judging")
{
	using PuzzleRules::HowToOpen;
	using PuzzleRules::Opening;
	CHECK(HowToOpen({ .hasCheck = true, .solved = 0, .wanted = 3 }) == Opening::kSolveFirst);
	CHECK(HowToOpen({ .hasCheck = true, .solved = 3, .wanted = 3 }) == Opening::kCheckSuccess);
	CHECK(HowToOpen({ .hasCheck = true, .alwaysSucceeds = true, .solved = 0, .wanted = 3 }) == Opening::kCheckSuccess);
	CHECK(HowToOpen({ .hasCheck = true }) == Opening::kOpenDoor);  // nothing to judge by: a mod's own
	CHECK(HowToOpen({ .solved = 0, .wanted = 3 }) == Opening::kOpenDoor);
}

TEST("claw doors: one opened by our player is told wherever a friend's stand-in stands; one opened for a friend is not; one of the save never")
{
	using TrapRules::Look;
	TrapRules::Watch watch;
	const auto       k = TrapKind::kPuzzleDoor;
	CHECK(!watch.Read(DOOR, k, Look::kArmed, 200.0f, T0, 40.0f));
	CHECK(!watch.Read(DOOR, k, Look::kArmed, 200.0f, T0 + 3s, 40.0f));
	CHECK(!watch.Read(DOOR, k, Look::kBusy, 200.0f, T0 + 4s, 40.0f));
	CHECK(watch.Read(DOOR, k, Look::kFired, 200.0f, T0 + 7s, 40.0f) == Trap::kFired);
	CHECK(!watch.Read(2, k, Look::kFired, 200.0f, T0));
	CHECK(!watch.Read(2, k, Look::kFired, 200.0f, T0 + 9s));
	CHECK(!watch.Read(3, k, Look::kArmed, 200.0f, T0));
	CHECK(!watch.Read(3, k, Look::kArmed, 200.0f, T0 + 3s));
	watch.Applied(3, T0 + 3s, false);
	CHECK(!watch.Read(3, k, Look::kFired, 200.0f, T0 + 4s));

	const TrapRules::Facts facts{ .loaded = true, .settled = true, .base = 0x1234, .kind = k, .look = Look::kArmed, .fresh = true, .playerDistance = 300.0f };
	const auto verdict = TrapRules::Judge(Word(DOOR, k, Trap::kFired), facts);
	REQUIRE(TrapRules::StepsFor(k, verdict).size() == 1);
	CHECK(TrapRules::StepsFor(k, verdict)[0].op == TrapRules::Step::kOpenPuzzle);
	auto late = facts;
	late.catchUp = true;
	CHECK(TrapRules::StepsFor(k, TrapRules::Judge(Word(DOOR, k, Trap::kFired), late)).size() == 1);
}
