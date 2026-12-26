#include "Test.h"

#include "game/Retire.h"

// How a stand-in leaves the world: disabled first, deleted only once that is done (src/game/Retire.h).

using namespace std::chrono_literals;

namespace
{
	Retire::Facts Standing(bool a_has3D, Retire::Duration a_sincePlaced)
	{
		return { .has3D = a_has3D, .sincePlaced = a_sincePlaced };
	}

	Retire::Facts Disabled(bool a_has3D, Retire::Duration a_since, std::uint64_t a_ticks)
	{
		return { .has3D = a_has3D, .sincePlaced = 1min, .sinceDisabled = a_since, .ticksSinceDisabled = a_ticks };
	}
}

TEST("retire: a stand-in in the world is disabled first, never deleted at once")
{
	CHECK(Retire::Next(Standing(true, 0ms)) == Retire::Step::kDisable);
	CHECK(Retire::Next(Standing(true, 10min)) == Retire::Step::kDisable);
}

TEST("retire: one whose 3D is still loading waits for it, but not for ever")
{
	CHECK(Retire::Next(Standing(false, 0ms)) == Retire::Step::kWait);
	CHECK(Retire::Next(Standing(false, 14s)) == Retire::Step::kWait);
	CHECK(Retire::Next(Standing(false, Retire::LOAD_WAIT)) == Retire::Step::kDisable);
}

TEST("retire: disabled in this tick, it is not deleted in this tick (the crash of the first two-player test)")
{
	// A save, a player leaving, a session ending: each disables and asks again at once. The answer must be no.
	CHECK(Retire::Next(Disabled(true, 0ms, 0)) == Retire::Step::kWait);
	CHECK(Retire::Next(Disabled(false, 0ms, 0)) == Retire::Step::kWait);
}

TEST("retire: deleted only a second and some ticks after it was disabled, its 3D gone")
{
	CHECK(Retire::Next(Disabled(false, Retire::DELETE_AFTER, Retire::DELETE_AFTER_TICKS)) == Retire::Step::kDelete);
	CHECK(Retire::Next(Disabled(false, 5s, 500)) == Retire::Step::kDelete);
	// Not before the second,
	CHECK(Retire::Next(Disabled(false, 999ms, 500)) == Retire::Step::kWait);
	// nor before the game ran the ticks (a long pause with the task pool not run: a menu, a save),
	CHECK(Retire::Next(Disabled(false, 1min, Retire::DELETE_AFTER_TICKS - 1)) == Retire::Step::kWait);
	// nor while its 3D is in: the disable has not been done.
	CHECK(Retire::Next(Disabled(true, 1min, 5000)) == Retire::Step::kWait);
}

TEST("retire: one disabled long since that keeps its 3D is told, and never deleted")
{
	CHECK(!Retire::Stuck(Disabled(true, 14s, 900)));
	CHECK(Retire::Stuck(Disabled(true, Retire::LOAD_WAIT, 900)));
	CHECK(Retire::Next(Disabled(true, 10min, 90000)) == Retire::Step::kWait);
	CHECK(!Retire::Stuck(Disabled(false, 10min, 90000)));
	CHECK(!Retire::Stuck(Standing(true, 10min)));
}

TEST("retire: a body the game took back with its cell is remembered, and sent out once when it is back")
{
	using Look = Retire::Lost::Look;
	Retire::Lost lost;
	lost.Add(0);
	lost.Add(0xFF000A9D);
	lost.Add(0xFF000A9D);
	lost.Add(0xFF000AB3);
	CHECK(lost.All().size() == 2);
	CHECK(lost.Returned([](const Retire::Lost::Body&) { return Look::kAway; }).empty());
	CHECK(lost.All().size() == 2);
	const auto back = lost.Returned([](const Retire::Lost::Body& a_body) { return a_body.id == 0xFF000A9D ? Look::kBack : Look::kAway; });
	CHECK(back == std::vector<std::uint32_t>{ 0xFF000A9D });
	CHECK(lost.All().size() == 1);
	CHECK(lost.All().front().id == 0xFF000AB3);
	// an id the game gave to another thing since is forgotten, never sent out
	CHECK(lost.Returned([](const Retire::Lost::Body&) { return Look::kNotOurs; }).empty());
	CHECK(lost.All().empty());
	for (std::uint32_t id = 1; id <= Retire::Lost::MOST; ++id) {
		CHECK(!lost.Add(id, 0x100 + id));
	}
	CHECK(!lost.Add(5));  // known already: nobody makes room for it
	const auto dropped = lost.Add(Retire::Lost::MOST + 1);
	REQUIRE(dropped.has_value());  // said by the caller: that one would pass for ours
	CHECK(dropped->id == 1);
	CHECK(dropped->base == 0x101);
	CHECK(lost.All().size() == Retire::Lost::MOST);
	CHECK(lost.All().front().id == 2);
}

TEST("retire: a copy of another game's NPC the game took back is waited for only while its id is kept for it")
{
	using Lost = Retire::Lost;
	using Look = Lost::Look;
	// put by with its cell, then back in the world
	CHECK((Lost::Judge({ .idInUse = true }) == Look::kAway));
	CHECK((Lost::Judge({ .form = true, .idInUse = true, .ours = true }) == Look::kAway));
	CHECK((Lost::Judge({ .form = true, .idInUse = true, .ours = true, .here = true }) == Look::kBack));
	// let go of altogether: the next NPC the game makes may have the id, and is the game's
	CHECK((Lost::Judge({}) == Look::kNotOurs));
	// another thing's id now, or one held or on its way out already
	CHECK((Lost::Judge({ .form = true, .idInUse = true, .here = true }) == Look::kNotOurs));
	CHECK((Lost::Judge({ .form = true, .idInUse = true, .ours = true, .held = true, .here = true }) == Look::kNotOurs));
}

TEST("retire: a lost body keeps the base it was placed from, and its id is forgotten once a new actor has it")
{
	Retire::Lost lost;
	lost.Add(0xFF000A9D, 0x00013BB9);
	lost.Add(0xFF000AB3);
	CHECK(lost.All().front().id == 0xFF000A9D);
	CHECK(lost.All().front().base == 0x00013BB9);
	lost.Forget(0xFF000A9D);
	lost.Forget(0xFF000001);
	CHECK(lost.All().size() == 1);
	CHECK(lost.All().front().id == 0xFF000AB3);
}

TEST("retire: a stand-in put by is waited for only while the game holds its id, as any other")
{
	Retire::Lost lost;
	lost.Add(0xFF000AB3);
	bool       held = true;
	const auto look = [&](const Retire::Lost::Body&) { return Retire::Lost::Judge({ .idInUse = held }); };
	CHECK(lost.Returned(look).empty());
	CHECK(lost.Has(0xFF000AB3));
	held = false;  // its record was dropped while its cell was detached: no cell makes it again
	CHECK(lost.Returned(look).empty());
	CHECK(!lost.Has(0xFF000AB3));
}

TEST("retire: one placed without scripts is remembered so, however it was put by first")
{
	Retire::Lost lost;
	lost.Add(0xFF000A9D, 0x00013BB9);
	lost.Add(0xFF000AB3, 0x00013BB9, true);
	CHECK(!lost.All()[0].bare);
	CHECK(lost.All()[1].bare);
	lost.Add(0xFF000A9D, 0x00013BB9, true);
	CHECK(lost.All()[0].bare);
	lost.Add(0xFF000AB3, 0x00013BB9);
	CHECK(lost.All()[1].bare);
}

TEST("retire: a save names all that stand, then those put by, never more than its record takes")
{
	struct Taken
	{
		std::uint32_t id = 0;
		std::uint32_t base = 0;
	};
	Retire::Lost lost;
	for (std::uint32_t id = 1; id <= Retire::Lost::MOST; ++id) {
		lost.Add(id, 7);
	}
	std::vector<Taken> few{ { 5, 7 }, { 5000, 8 } };
	CHECK(Retire::NameWithLost(few, lost.All()) == 0);
	CHECK(few.size() == Retire::Lost::MOST + 1);  // 5 is named once
	CHECK(few.front().id == 5);
	CHECK(few.back().base == 7);
	std::vector<Taken> many;
	for (std::uint32_t id = 0; id < 300; ++id) {
		many.push_back({ 5000 + id, 8 });
	}
	CHECK(Retire::NameWithLost(many, lost.All()) == 300 + Retire::Lost::MOST - Retire::SAVED_MOST);
	CHECK(many.size() == Retire::SAVED_MOST);
	CHECK(many[300].id == Retire::Lost::MOST);  // the newest first
	std::vector<Taken> past(Retire::SAVED_MOST + 3, Taken{ 9999, 8 });
	CHECK(Retire::NameWithLost(past, {}) == 3);
	CHECK(past.size() == Retire::SAVED_MOST);
}

TEST("retire: nothing is disabled or deleted while its cell is detached or a load is under way (the host's crash of full-8)")
{
	// Left behind by a coc: no 3D, placed long ago, its cell detached. Its disable's task would run after the load's
	// unload took the actor (+669920 kind 0x50 -> +2F2D70 -> +6B6F30 -> +7964D0 on an actor of id 0).
	auto left = Standing(false, 10min);
	left.cellAttached = false;
	CHECK(!Retire::MayTouch(left));
	CHECK(Retire::Next(left) == Retire::Step::kWait);
	auto withIts3D = Standing(true, 0ms);
	withIts3D.cellAttached = false;
	CHECK(Retire::Next(withIts3D) == Retire::Step::kWait);
	// A loading screen up: neither step, whatever else holds.
	auto loading = Standing(true, 10min);
	loading.inWorld = false;
	CHECK(Retire::Next(loading) == Retire::Step::kWait);
	auto settledButLoading = Disabled(false, 5s, 500);
	settledButLoading.inWorld = false;
	CHECK(Retire::Next(settledButLoading) == Retire::Step::kWait);
	auto settledDetached = Disabled(false, 5s, 500);
	settledDetached.cellAttached = false;
	CHECK(Retire::Next(settledDetached) == Retire::Step::kWait);
	// Its cell attached again, our player in the world: the steps go on as before.
	left.cellAttached = true;
	CHECK(Retire::MayTouch(left));
	CHECK(Retire::Next(left) == Retire::Step::kDisable);
	settledDetached.cellAttached = true;
	CHECK(Retire::Next(settledDetached) == Retire::Step::kDelete);
}

TEST("retire: a disable is queued while the disabled actor keeps its 3D; not before it is disabled, nor once its 3D is gone")
{
	using namespace std::chrono_literals;
	CHECK(!Retire::DisableQueued({ .has3D = true }));
	CHECK(Retire::DisableQueued({ .has3D = true, .sinceDisabled = 0s }));
	CHECK(Retire::DisableQueued({ .has3D = true, .sinceDisabled = 5s }));
	CHECK(!Retire::DisableQueued({ .has3D = false, .sinceDisabled = 0s }));
}

TEST("retire: a stand-in its friend's next one follows stands until that is to be seen, so the friend is never gone between them")
{
	auto old = Standing(true, 1min);
	old.stands = Retire::Stands({ .shown = true, .nextTicks = 0, .since = 0ms });
	CHECK(Retire::Next(old) == Retire::Step::kWait);
	old.stands = Retire::Stands({ .shown = true, .nextTicks = 0, .since = 300ms });  // the gap players saw
	CHECK(Retire::Next(old) == Retire::Step::kWait);
	old.stands = Retire::Stands({ .shown = true, .nextTicks = 1, .since = 300ms });  // its 3D is in, its body's parts not yet
	CHECK(Retire::Next(old) == Retire::Step::kWait);
	old.stands = Retire::Stands({ .shown = true, .nextTicks = Retire::NEXT_TICKS, .since = 300ms });
	CHECK(Retire::Next(old) == Retire::Step::kDisable);  // two of them for no longer than that
	// The friend goes through a door or leaves meanwhile, or the next one never gets its 3D.
	old.stands = Retire::Stands({ .shown = false, .nextTicks = 0, .since = 300ms });
	CHECK(Retire::Next(old) == Retire::Step::kDisable);
	old.stands = Retire::Stands({ .shown = true, .nextTicks = 0, .since = Retire::SWAP_WAIT });
	CHECK(Retire::Next(old) == Retire::Step::kDisable);
	// One disabled already goes on its way out whatever is said.
	auto gone = Disabled(false, 5s, 500);
	gone.stands = true;
	CHECK(Retire::Next(gone) == Retire::Step::kDelete);
}

TEST("retire: a friend's next stand-in is to be seen once its 3D is in, it was told its gear and the game no longer fades it in")
{
	CHECK(Retire::NextSeen({ .has3D = true, .dressed = true, .process = true }));
	CHECK(!Retire::NextSeen({ .has3D = true, .dressed = true, .process = true, .fadingIn = true }));  // see-through, with nobody else there
	CHECK(!Retire::NextSeen({ .has3D = true, .dressed = true, .process = false }));  // the fade is still to come: the process begins with it
	CHECK(!Retire::NextSeen({ .has3D = false, .dressed = true, .process = true }));
	CHECK(!Retire::NextSeen({ .has3D = true, .dressed = false, .process = true }));
}

TEST("retire: the log tells a hand-over from a wait that ran out")
{
	const Retire::Swap seen{ .shown = true, .nextTicks = Retire::NEXT_TICKS, .since = 300ms };
	CHECK(Retire::WhyGoes(seen, false) == "the next one is to be seen");
	CHECK(Retire::WhyGoes(seen, true) == "a save");
	CHECK(Retire::WhyGoes({ .shown = true, .nextTicks = 1, .since = Retire::SWAP_WAIT }, false) == "the wait ran out");
	CHECK(Retire::WhyGoes({ .shown = false, .nextTicks = 0, .since = 300ms }, false) == "the friend is not shown here now");
}

TEST("retire: one our container menu still shows is not deleted until the menu is shut")
{
	auto facts = Disabled(false, 1min, 5000);
	facts.inOurMenu = true;
	CHECK(Retire::Next(facts) == Retire::Step::kWait);
	facts.inOurMenu = false;
	CHECK(Retire::Next(facts) == Retire::Step::kDelete);
}
