#include "Test.h"

#include "game/CopyBack.h"
#include "game/Retire.h"

#include <ranges>

// A copy of a friend's spawn that the game put by with its cell, and makes again with it (src/game/CopyBack.h).

using CopyBack::HowItWent;
using CopyBack::Then;
using CopyBack::Went;
using CopyBack::WhatThen;

namespace
{
	// Our player is back, and so is the copy; the friend's spawn lives still.
	constexpr CopyBack::Back ALIVE{ .othersRun = true, .living = true };

	CopyBack::Back But(void (*a_change)(CopyBack::Back&))
	{
		auto back = ALIVE;
		a_change(back);
		return back;
	}
}

TEST("copy back: a copy whose id names nothing went with its cell while the game keeps that id for it, and is over when it does not")
{
	CHECK(HowItWent({ .held = true }) == Went::kWithCell);  // the horse on the plain, our player gone to Whiterun
	CHECK(HowItWent({}) == Went::kEnded);
	CHECK(HowItWent({ .form = true, .deleted = true, .held = true }) == Went::kEnded);  // a dead summon dissolved
	CHECK(HowItWent({ .form = true, .held = true }) == Went::kWithCell);                // still there, its handle taken
}

TEST("copy back: it shows its friend's spawn again while that one lives, and is sent out in every other case")
{
	CHECK(WhatThen(ALIVE) == Then::kTakeUp);
	CHECK(WhatThen(But([](auto& a_b) { a_b.othersRun = false; })) == Then::kSendOut);   // its friend left, or it is ours to run
	CHECK(WhatThen(But([](auto& a_b) { a_b.over = true; })) == Then::kSendOut);         // deleted there, or its key another NPC's
	CHECK(WhatThen(But([](auto& a_b) { a_b.shown = true; })) == Then::kSendOut);        // never two for one
	CHECK(WhatThen(But([](auto& a_b) { a_b.loadOrder = true; })) == Then::kSendOut);    // its scripts may be on it now
	CHECK(WhatThen(But([](auto& a_b) { a_b.runnerDead = true; })) == Then::kSendOut);   // died while our player was away
	CHECK(WhatThen(But([](auto& a_b) { a_b.bodyOwed = true; })) == Then::kSendOut);     // its body is placed again instead
	CHECK(WhatThen(But([](auto& a_b) { a_b.living = false; })) == Then::kSendOut);      // the copy itself died here
	CHECK(WhatThen({}) == Then::kSendOut);
}

TEST("copy back: an id put by is nobody else's until it is back, or the game let go of it")
{
	Retire::Lost lost;
	lost.Add(0xFF001035, 0x00068D6E);
	CHECK(lost.Has(0xFF001035));
	CHECK(!lost.Has(0xFF0008FA));  // our own horse
	Retire::Lost::Facts now{ .form = true, .idInUse = true, .ours = true };
	const auto          look = [&](const Retire::Lost::Body&) { return Retire::Lost::Judge(now); };
	CHECK(lost.Returned(look).empty());
	CHECK(lost.Has(0xFF001035));  // made again and in no cell yet: not looked at as ours
	now.here = true;
	now.cellLoading = true;  // the game goes through that cell's list still
	CHECK(lost.Returned(look).empty());
	CHECK(lost.Has(0xFF001035));
	now.cellLoading = false;
	CHECK(lost.Returned(look).size() == 1);
	CHECK(!lost.Has(0xFF001035));
	lost.Add(0xFF001035, 0x00068D6E);
	now = { .form = true, .idInUse = true, .here = true };  // of another base: another thing's id now
	CHECK(lost.Returned(look).empty());
	CHECK(!lost.Has(0xFF001035));
}

TEST("copy back: no new copy is placed while the old one's cell is being loaded, and not for long")
{
	using namespace std::chrono_literals;
	CHECK(!CopyBack::Awaited(std::nullopt));  // it is not made again, or nobody's
	CHECK(CopyBack::Awaited(0ms));
	CHECK(CopyBack::Awaited(CopyBack::COMES_WITHIN - 1ms));
	CHECK(!CopyBack::Awaited(CopyBack::COMES_WITHIN));  // its cell stays in memory, unattached
}

TEST("copy back: a load that remembers more than there is room for forgets the oldest, not the newest")
{
	Retire::Lost put{ 1000 };
	for (std::uint32_t id = 1; id <= 1000; ++id) {
		put.Add(id, 7);
	}
	std::vector<Retire::Lost::Body> saved;
	REQUIRE(Retire::NameWithLost(saved, put.All()) == 0);
	Retire::Lost lost;
	for (const auto& one : std::views::reverse(saved)) {  // as RemotePlayers::AfterLoad does
		lost.Add(one.id, one.base);
	}
	CHECK(lost.All().size() == Retire::Lost::MOST);
	CHECK(lost.Has(1000));
	CHECK(!lost.Has(1));
}
