#include "Test.h"

#include "FormTranslate.h"
#include "GroupBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/DownRules.h"
#include "game/SafeSpot.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

// The whole group down (docs/DESIGN.md, "The whole group down"): the message, the server's book, the way back to a safe spot,
// and our own down's part of it.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Word = Protocol::GroupDown;
	using Seen = GroupBook::Seen;
	using Clock = std::chrono::steady_clock;

	constexpr std::uint32_t CELL = 0x000A0359;

	Word OfferAt(float a_lies, std::optional<float> a_spot = std::nullopt, bool a_shut = false, std::uint32_t a_cell = CELL)
	{
		Word word{ .kind = Word::kOffer, .cell = a_cell, .lies = { a_lies, 0.0f, 0.0f }, .shut = a_shut };
		if (a_spot) {
			word.spot = true;
			word.at = { *a_spot, 0.0f, 0.0f };
			word.heading = 1.0f;
		}
		return word;
	}

	Seen Down(std::uint32_t a_player, std::chrono::seconds a_left = 40s) { return { .player = a_player, .inWorld = true, .waiting = true, .left = a_left }; }
	Seen Up(std::uint32_t a_player) { return { .player = a_player, .inWorld = true }; }
	Seen Away(std::uint32_t a_player) { return { .player = a_player, .inWorld = true, .away = true }; }
	Seen Dead(std::uint32_t a_player) { return { .player = a_player, .inWorld = true, .dead = true }; }

	// Whether the book starts anybody, held for HOLD.
	std::vector<GroupBook::Start> Held(GroupBook& a_book, const std::vector<Seen>& a_players, Clock::time_point a_from = Clock::time_point{ 1000s })
	{
		CHECK(a_book.Tick(a_players, a_from).empty());
		CHECK(a_book.Tick(a_players, a_from + GroupBook::HOLD - 1ms).empty());
		return a_book.Tick(a_players, a_from + GroupBook::HOLD);
	}
}

// ---- the message ----

TEST("group down protocol: a word comes back as it went, and one that does not hold is refused")
{
	const Word word{ .kind = Word::kStart, .cell = 1, .world = 2, .lies = { 1, 2, 3 }, .spot = true, .shut = true, .at = { 4, 5, 6 }, .heading = 0.5f, .down = 0x01020304 };
	const auto packet = Protocol::Encode(word);
	CHECK(Protocol::PeekType(packet) == MT::kGroupDown);
	CHECK(Protocol::DecodeGroupDown(packet) == word);
	auto cut = packet;
	cut.pop_back();
	CHECK(!Protocol::DecodeGroupDown(cut));
	auto longer = packet;
	longer.push_back(0);
	CHECK(!Protocol::DecodeGroupDown(longer));
	auto kind = packet;
	kind[1] = 2;
	CHECK(!Protocol::DecodeGroupDown(kind));
	auto flags = packet;
	flags[10] = 4;
	CHECK(!Protocol::DecodeGroupDown(flags));
	for (const float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1.0e12f }) {
		auto far = word;
		far.at.x = bad;
		CHECK(!Protocol::DecodeGroupDown(Protocol::Encode(far)));
		far = word;
		far.lies.z = bad;
		CHECK(!Protocol::DecodeGroupDown(Protocol::Encode(far)));
	}
	auto turned = word;
	turned.heading = std::numeric_limits<float>::quiet_NaN();
	CHECK(!Protocol::DecodeGroupDown(Protocol::Encode(turned)));
}

TEST("group down protocol: the host's rule goes with the others")
{
	CHECK(Protocol::Rules{}.groupUp);
	const Protocol::Rules off{ .groupUp = false };
	CHECK((Protocol::DecodeRules(Protocol::Encode(off)) == off));
	CHECK((Protocol::DecodeRules(Protocol::Encode(Protocol::Rules{})) == Protocol::Rules{}));
}

TEST("group down protocol: the place reaches another load order as its own, and one it lacks reads nowhere")
{
	const auto host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Mine.esp", "Shared.esp" }, {});
	const auto guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Shared.esp" }, {});
	std::vector<std::string> session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper guestEdge(guest, session);
	const auto            read = [&](std::uint32_t a_cell) {
		const auto out = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, Protocol::Encode(OfferAt(0.0f, 5.0f, false, a_cell)));
		REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
		const auto word = Protocol::DecodeGroupDown(out.packet);
		REQUIRE(word);
		return word->cell;
	};
	CHECK(read(0x02000900) == 0x01000900u);
	CHECK(read(0x01000900) == 0u);
}

// ---- who can still help ----

TEST("group down: with everybody down for three seconds each starts again, once; with one on their feet nobody does")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, 5000.0f));
	book.Offer(2, OfferAt(100.0f, 4000.0f));
	CHECK(Held(book, { Down(1), Up(2) }).empty());
	const auto t = Clock::time_point{ 2000s };
	const auto starts = Held(book, { Down(1), Down(2) }, t);
	REQUIRE(starts.size() == 2u);
	CHECK(starts[0].word.kind == Word::kStart);
	CHECK(starts[0].word.spot);
	CHECK(starts[0].word.at == starts[1].word.at);
	CHECK(book.Tick({ Down(1), Down(2) }, t + 60s).empty());  // told: their games' words are used up
}

TEST("group down: a friend up again within the three seconds starts the wait over")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, 500.0f));
	book.Offer(2, OfferAt(0.0f, 500.0f));
	const auto t = Clock::time_point{ 1000s };
	CHECK(book.Tick({ Down(1), Down(2) }, t).empty());
	CHECK(book.Tick({ Down(1), Up(2) }, t + 2900ms).empty());
	CHECK(book.Tick({ Down(1), Down(2) }, t + 3s).empty());
	CHECK(book.Tick({ Down(1), Down(2) }, t + 5900ms).empty());
	CHECK(book.Tick({ Down(1), Down(2) }, t + 6s).size() == 2u);
}

TEST("group down: one who plays alone, and one whose friend is not in the world yet, die as the game has it")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, 500.0f));
	CHECK(Held(book, { Down(1, 1s) }).empty());
	CHECK(Held(book, { Down(1, 1s), { .player = 2, .away = true } }, Clock::time_point{ 2000s }).empty());
}

TEST("group down: the dead can't help, and don't start again; one who loads may, till the last seconds")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, 500.0f));
	book.Offer(2, OfferAt(0.0f, 500.0f));
	const auto dead = Held(book, { Down(1), Down(2), Dead(3) });
	REQUIRE(dead.size() == 2u);
	CHECK(dead[0].player == 1u);
	CHECK(dead[1].player == 2u);

	const auto t = Clock::time_point{ 2000s };
	book.Offer(1, OfferAt(0.0f, 500.0f));
	CHECK(Held(book, { Down(1, 30s), Away(2) }, t).empty());
	CHECK(book.Tick({ Down(1, GroupBook::LAST + 1s), Away(2) }, t + 30s).empty());
	const auto last = book.Tick({ Down(1, GroupBook::LAST), Away(2) }, t + 31s);
	REQUIRE(last.size() == 1u);
	CHECK(last[0].player == 1u);
}

TEST("group down: one who is down with no word of theirs gets up by themselves, so each one's own wait goes on")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, 500.0f));
	CHECK(Held(book, { Down(1), Down(2) }).empty());
	book.Offer(2, OfferAt(0.0f, 500.0f));
	book.Up(1);  // helped, gone, or in another world
	CHECK(Held(book, { Down(1), Down(2) }, Clock::time_point{ 2000s }).empty());
	book.Offer(1, OfferAt(0.0f, 500.0f));
	book.Clear();
	CHECK(Held(book, { Down(1), Down(2) }, Clock::time_point{ 3000s }).empty());
}

// ---- where ----

TEST("group down: those in one place share the spot furthest from where anybody lies; nobody leaves the place they fell in")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, 1000.0f));
	book.Offer(2, OfferAt(900.0f, 2500.0f));
	book.Offer(3, OfferAt(0.0f, 700.0f, false, 0x111));
	const auto starts = Held(book, { Down(1), Down(2), Down(3) });
	REQUIRE(starts.size() == 3u);
	CHECK(starts[0].word.at.x == 2500.0f);
	CHECK(starts[1].word.at.x == 2500.0f);
	CHECK(starts[2].word.at.x == 700.0f);
	CHECK(starts[0].word.cell == CELL);
	CHECK(starts[2].word.cell == 0x111u);
}

TEST("group down: one with no spot of their own takes a friend's in the same place, and none where nobody has one")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f));
	book.Offer(2, OfferAt(50.0f, 1500.0f));
	auto starts = Held(book, { Down(1), Down(2) });
	REQUIRE(starts.size() == 2u);
	CHECK(starts[0].word.spot);
	CHECK(starts[0].word.at.x == 1500.0f);
	book.Offer(1, OfferAt(0.0f));
	book.Offer(2, OfferAt(50.0f));
	starts = Held(book, { Down(1), Down(2) }, Clock::time_point{ 2000s });
	REQUIRE(starts.size() == 2u);
	CHECK(!starts[0].word.spot);
	CHECK(!starts[1].word.spot);
	// A place the session has no name for is nobody else's.
	book.Offer(1, OfferAt(0.0f, std::nullopt, false, 0));
	book.Offer(2, OfferAt(50.0f, 1500.0f, false, 0));
	starts = Held(book, { Down(1), Down(2) }, Clock::time_point{ 3000s });
	REQUIRE(starts.size() == 2u);
	CHECK(!starts[0].word.spot);
	CHECK(starts[1].word.spot);
}

TEST("group down: a spot on the inner side of a gate that shut goes before one outside it, for both")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, 300.0f, true));   // shut in, a spot inside
	book.Offer(2, OfferAt(100.0f, 5000.0f));      // walked in by another way, theirs is far outside
	const auto starts = Held(book, { Down(1), Down(2) });
	REQUIRE(starts.size() == 2u);
	CHECK(starts[0].word.at.x == 300.0f);
	CHECK(starts[1].word.at.x == 300.0f);
}

TEST("group down: one shut in is never put outside; with no spot inside they get up where they lie")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, std::nullopt, true));
	book.Offer(2, OfferAt(100.0f, 5000.0f));
	auto starts = Held(book, { Down(1), Down(2) });
	REQUIRE(starts.size() == 2u);
	CHECK(!starts[0].word.spot);
	CHECK(starts[1].word.at.x == 5000.0f);
	// Two rooms, each shut: each their own.
	book.Offer(1, OfferAt(0.0f, 200.0f, true));
	book.Offer(2, OfferAt(20000.0f, 21000.0f, true));
	starts = Held(book, { Down(1), Down(2) }, Clock::time_point{ 2000s });
	REQUIRE(starts.size() == 2u);
	CHECK(starts[0].word.at.x == 200.0f);
	CHECK(starts[1].word.at.x == 21000.0f);
}

TEST("group down: two far apart in one worldspace each start by where they fell, never across the map")
{
	const auto outdoors = [](float a_x, std::optional<float> a_spot, bool a_shut) {
		auto word = OfferAt(a_x, a_spot, a_shut, 0);
		word.world = 0x3C;
		return word;
	};
	GroupBook  book;
	auto       t = Clock::time_point{ 1000s };
	const auto both = [&](const Word& a_first, const Word& a_second) {
		book.Offer(1, a_first);
		book.Offer(2, a_second);
		t += 1000s;
		const auto starts = Held(book, { Down(1), Down(2) }, t);
		REQUIRE(starts.size() == 2u);
		return std::pair{ starts[0].word, starts[1].word };
	};
	auto [first, second] = both(outdoors(0.0f, 1000.0f, false), outdoors(150000.0f, 153000.0f, false));
	CHECK(first.at.x == 1000.0f);
	CHECK(second.at.x == 153000.0f);
	std::tie(first, second) = both(outdoors(0.0f, 1000.0f, false), outdoors(150000.0f, 150500.0f, true));
	CHECK(first.at.x == 1000.0f);
	CHECK(second.at.x == 150500.0f);
	std::tie(first, second) = both(outdoors(0.0f, std::nullopt, false), outdoors(150000.0f, 153000.0f, true));
	CHECK(!first.spot);
	CHECK(second.at.x == 153000.0f);
	std::tie(first, second) = both(outdoors(0.0f, std::nullopt, false), outdoors(150000.0f, 153000.0f, false));
	CHECK(!first.spot);
	// In a large interior as well.
	std::tie(first, second) = both(OfferAt(0.0f), OfferAt(9000.0f, 12000.0f));
	CHECK(!first.spot);
	CHECK(second.at.x == 12000.0f);
}

TEST("group down: with little of one's wait left as the last of them falls, all start at once, none after the other's death")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, 500.0f));
	const auto t = Clock::time_point{ 1000s };
	CHECK(book.Tick({ Down(1, 3s), Up(2) }, t).empty());
	book.Offer(2, OfferAt(0.0f, 500.0f));
	CHECK(book.Tick({ Down(1, 2s), Down(2, 45s) }, t + 1s).size() == 2u);
}

// ---- the way back ----

namespace
{
	using SafeSpot::Met;
	using SafeSpot::BODY;
	using SafeSpot::Point;

	// A corridor along x: walls and holes as they stand now, and what is not safe.
	struct World
	{
		std::vector<std::pair<float, std::uint32_t>> walls;  // at x, which reference
		std::set<int>                                holes;  // places (x / STEP) with no ground
		float                                        unsafeFrom = 1.0e9f;
		float                                        unsafeTo = -1.0e9f;
		bool                                         busy = false;
		float                                        loadedFrom = -1.0e9f;

		Met Look(const Point& a_from, const Point& a_to) const
		{
			if (busy) {
				return { Met::kLater };
			}
			if ((std::min)(a_from.x, a_to.x) < loadedFrom) {
				return { Met::kFar };
			}
			for (const auto& [x, ref] : walls) {
				if ((a_from.x < x) != (a_to.x < x)) {
					return { Met::kThing, ref };
				}
			}
			return {};
		}
		bool Ground(const Point& a_at) const { return !holes.contains(static_cast<int>(a_at.x / SafeSpot::STEP + 0.5f)); }
		bool Safe(const Point& a_at) const { return a_at.x < unsafeFrom || a_at.x > unsafeTo; }
	};

	const SafeSpot::Place HERE{ .cell = CELL };

	auto Looks(const World& a_world)
	{
		return [&a_world](const Point& a_from, const Point& a_to, float) { return a_world.Look(a_from, a_to); };
	}

	void WalkTo(SafeSpot::Way& a_way, const World& a_world, int a_from, int a_to, bool a_calm = true)
	{
		for (int i = a_from; i <= a_to; ++i) {
			const Point      at{ static_cast<float>(i) * SafeSpot::STEP, 0.0f, 0.0f };
			SafeSpot::Sample sample{ .at = at, .calm = a_calm, .ground = a_world.Ground(at) };
			CHECK(a_way.Due(HERE, at, a_calm));
			a_way.Keep(HERE, sample, BODY, Looks(a_world));
		}
	}

	SafeSpot::Found Back(const SafeSpot::Way& a_way, const World& a_world, float a_lies, const SafeSpot::Place& a_place = HERE)
	{
		return a_way.Find(
			a_place, { a_lies, 0.0f, 0.0f }, BODY, Looks(a_world), [&](const Point& a_at) { return a_world.Ground(a_at); },
			[&](const SafeSpot::Sample& a_sample) { return a_world.Safe(a_sample.at); });
	}

	int PlaceNumber(const SafeSpot::Found& a_found) { return a_found.spot ? static_cast<int>(a_found.spot->at.x / SafeSpot::STEP + 0.5f) : -1; }
}

TEST("safe spot: the newest calm place far enough from where they fell, never one of the fight")
{
	World         world;
	SafeSpot::Way way;
	WalkTo(way, world, 0, 60);
	WalkTo(way, world, 61, 70, false);
	const float lies = 70 * SafeSpot::STEP;
	const auto  found = Back(way, world, lies);
	CHECK(!found.shut);
	CHECK(PlaceNumber(found) == 38);  // 32 steps of 96 are 3072
	// A short way: the furthest calm place there is.
	SafeSpot::Way brief;
	WalkTo(brief, world, 0, 5);
	WalkTo(brief, world, 6, 8, false);
	CHECK(PlaceNumber(Back(brief, world, 8 * SafeSpot::STEP)) == 0);
}

TEST("safe spot: somebody hostile there now, or a trap, and an older place is taken")
{
	World         world;
	SafeSpot::Way way;
	WalkTo(way, world, 0, 70);
	world.unsafeFrom = 20 * SafeSpot::STEP;
	world.unsafeTo = 38 * SafeSpot::STEP;
	CHECK(PlaceNumber(Back(way, world, 70 * SafeSpot::STEP)) == 19);
	world.unsafeFrom = -1.0f;
	world.unsafeTo = 1.0e6f;
	CHECK(!Back(way, world, 70 * SafeSpot::STEP).spot);  // nowhere: they get up where they lie
}

TEST("safe spot: a gate that shut behind them is never gone back through; with no calm place inside there is no spot")
{
	World         world;
	SafeSpot::Way way;
	WalkTo(way, world, 0, 60);
	world.walls.push_back({ 50.5f * SafeSpot::STEP, 0xABC });
	auto found = Back(way, world, 60 * SafeSpot::STEP);
	CHECK(found.shut);
	CHECK(found.by == 0xABCu);
	CHECK(PlaceNumber(found) == 52);  // the furthest inside but for the one right behind the gate, which may be in it
	// They came in fighting.
	SafeSpot::Way fought;
	World         open;
	WalkTo(fought, open, 0, 50);
	WalkTo(fought, open, 51, 60, false);
	found = Back(fought, world, 60 * SafeSpot::STEP);
	CHECK(found.shut);
	CHECK(!found.spot);
}

namespace
{
	// A room entered at y = 0 through an opening in the wall x = 0, and a gate in that opening. The wall itself runs along x = 0
	// from y = 40 on.
	struct Room
	{
		bool gate = false;
		bool wall = true;

		Met operator()(const Point& a_from, const Point& a_to, float) const
		{
			if ((a_from.x < 0.0f) == (a_to.x < 0.0f)) {
				return {};
			}
			const float y = a_from.y + (a_to.y - a_from.y) * (0.0f - a_from.x) / (a_to.x - a_from.x);
			if (y >= 40.0f) {
				return wall ? Met{ Met::kThing, 0x1 } : Met{};
			}
			return gate ? Met{ Met::kThing, 0x2 } : Met{};
		}
	};

	// As SafeSpots::Walk does: a look, and a place kept where one is due.
	template <class Sweep>
	void LookAt(SafeSpot::Way& a_way, const Sweep& a_look, const Point& a_at)
	{
		if (a_way.Due(HERE, a_at, true)) {
			a_way.Keep(HERE, { .at = a_at, .calm = true }, BODY, a_look);
		} else {
			a_way.Passed(HERE, a_at, BODY, a_look);
		}
	}

	template <class Sweep>
	SafeSpot::Found Back(const SafeSpot::Way& a_way, const Sweep& a_look, const Point& a_lies)
	{
		return a_way.Find(HERE, a_lies, BODY, a_look, [](const Point&) { return true; }, [](const SafeSpot::Sample&) { return true; });
	}
}

TEST("safe spot: a gate that falls right behind them, before the next place is kept, has shut all the same")
{
	Room          room;
	SafeSpot::Way way;
	for (float x = -960.0f; x <= -20.0f; x += 37.0f) {
		LookAt(way, room, { x, 0.0f, 0.0f });
	}
	room.gate = true;  // from the first look inside on
	for (float x = 17.0f; x <= 800.0f; x += 37.0f) {
		LookAt(way, room, { x, 0.0f, 0.0f });
	}
	const auto found = Back(way, room, { 800.0f, 0.0f, 0.0f });
	CHECK(found.shut);
	CHECK(found.by == 0x2u);
	REQUIRE(found.spot.has_value());
	CHECK(found.spot->at.x > 0.0f);
}

TEST("safe spot: a corner walked round shuts nothing, though the straight line of the step meets it; a gate in that opening does")
{
	Room                     room;
	SafeSpot::Way            way;
	const std::vector<Point> steps{ { -320, 100, 0 }, { -220, 100, 0 }, { -120, 100, 0 }, { -20, 100, 0 }, { -20, 60, 0 }, { -10, 20, 0 }, { 10, 20, 0 }, { 20, 60, 0 }, { 60, 100, 0 }, { 100, 140, 0 }, { 200, 140, 0 }, { 300, 140, 0 } };
	const auto               walk = [&](const std::vector<Point>& a_steps) {
		for (const auto& at : a_steps) {
			LookAt(way, room, at);
		}
	};
	walk(steps);
	auto found = Back(way, room, { 300.0f, 140.0f, 0.0f });
	CHECK(!found.shut);
	REQUIRE(found.spot.has_value());
	CHECK(found.spot->at.x == -320.0f);
	// The gate falls much later. The straight line met the wall then and meets it now.
	room.gate = true;
	found = Back(way, room, { 300.0f, 140.0f, 0.0f });
	CHECK(found.shut);
	CHECK((!found.spot || found.spot->at.x > 0.0f));
}

TEST("safe spot: one who falls at once behind the gate that fell, before a place is kept inside, is not put outside")
{
	Room          room;
	SafeSpot::Way way;
	for (float x = -960.0f; x <= -20.0f; x += 37.0f) {
		LookAt(way, room, { x, 0.0f, 0.0f });
	}
	CHECK(Back(way, room, { 15.0f, 0.0f, 0.0f }).spot.has_value());
	room.gate = true;
	const auto found = Back(way, room, { 15.0f, 0.0f, 0.0f });
	CHECK(found.shut);
	CHECK(!found.spot);
}

TEST("safe spot: with something in the step and no look in between to say how it was passed, it has shut")
{
	Room          room;
	SafeSpot::Way way;
	for (float x = -960.0f; x <= -96.0f; x += 96.0f) {
		LookAt(way, room, { x, 0.0f, 0.0f });
	}
	room.gate = true;  // while the game hung, as a place had just been kept
	for (float x = 160.0f; x <= 800.0f; x += 40.0f) {
		LookAt(way, room, { x, 0.0f, 0.0f });
	}
	const auto found = Back(way, room, { 800.0f, 0.0f, 0.0f });
	CHECK(found.shut);
	REQUIRE(found.spot.has_value());
	CHECK(found.spot->at.x > 0.0f);
	// It opens again: nothing says so of the step it shut in, and they stay inside.
	room.gate = false;
	CHECK(Back(way, room, { 800.0f, 0.0f, 0.0f }).shut);
}

TEST("safe spot: no spot right behind what shut, not even one far enough from where they fell")
{
	World         world;
	SafeSpot::Way way;
	WalkTo(way, world, 0, 40);
	world.walls.push_back({ 7.9f * SafeSpot::STEP, 0xABC });  // a hand's breadth from place 8, the newest 3000 units off
	const auto found = Back(way, world, 40 * SafeSpot::STEP);
	CHECK(found.shut);
	CHECK(PlaceNumber(found) == 9);
}

TEST("safe spot: one who walks about within a step has the loop left out, and a place kept after many looks")
{
	Room          room;
	SafeSpot::Way way;
	LookAt(way, room, {});
	for (int round = 0; round < 50; ++round) {
		for (float x = 0.0f; x <= 80.0f; x += 16.0f) {
			LookAt(way, room, { x, 0.0f, 0.0f });
		}
	}
	CHECK(way.Size() == 1u);
	for (std::size_t i = 0; i < SafeSpot::MOST_LOOKS + 6; ++i) {
		LookAt(way, room, { 10.0f * static_cast<float>(i % 8), 10.0f * static_cast<float>(i / 8), 0.0f });
	}
	CHECK(way.Size() == 2u);
}

namespace
{
	// From above: how near the line from a_from to a_to comes to a point.
	float Near(const Point& a_from, const Point& a_to, float a_x, float a_y)
	{
		const float dx = a_to.x - a_from.x, dy = a_to.y - a_from.y, square = dx * dx + dy * dy;
		const float on = square > 0.0f ? std::clamp(((a_x - a_from.x) * dx + (a_y - a_from.y) * dy) / square, 0.0f, 1.0f) : 0.0f;
		return std::hypot(a_from.x + dx * on - a_x, a_from.y + dy * on - a_y);
	}

	// A wall along x < 0, y = 0, whose end is the corner, met as the game's side does: by a ball swept along the line.
	Met Corner(const Point& a_from, const Point& a_to, float a_wide)
	{
		const auto beside = [&](const Point& a_at) { return a_at.x < 0.0f && std::abs(a_at.y) <= a_wide; };
		const bool through = (a_from.y < 0.0f) != (a_to.y < 0.0f) && a_from.x + (a_to.x - a_from.x) * (0.0f - a_from.y) / (a_to.y - a_from.y) < 0.0f;
		return through || beside(a_from) || beside(a_to) || Near(a_from, a_to, 0.0f, 0.0f) <= a_wide ? Met{ Met::kThing, 0x1 } : Met{};
	}

	// A gate of single poles along x = 0, one each a_every, as the game's own (PortGatePole01 to 06: 4 wide, 24 to 40 apart).
	struct Poles
	{
		float every = 0.0f;
		float wide = 4.0f;
		bool  up = false;

		Met operator()(const Point& a_from, const Point& a_to, float a_wide) const
		{
			for (int i = -8; up && i <= 8; ++i) {
				if (Near(a_from, a_to, 0.0f, every * static_cast<float>(i)) <= a_wide + wide / 2.0f) {
					return { .what = Met::kThing, .ref = 0x2, .moves = true };
				}
			}
			return {};
		}
	};

	// Our player along the wall, round its end at a_past and back along its other side, a_frame units a frame; the game's side
	// asks whether a place is due every a_due frames.
	SafeSpot::Found Round(float a_past, float a_frame, int a_due, float a_begin)
	{
		constexpr float PI = 3.14159265f;
		constexpr float ALONG = 500.0f;
		const float     arc = PI * a_past;
		SafeSpot::Way   way;
		Point           at;
		int             n = 0;
		for (float s = a_begin; s < 2 * ALONG + arc; s += a_frame, ++n) {
			if (s < ALONG) {
				at = { s - ALONG, a_past, 0.0f };
			} else if (s < ALONG + arc) {
				const float turn = (s - ALONG) / a_past;
				at = { a_past * std::sin(turn), a_past * std::cos(turn), 0.0f };
			} else {
				at = { ALONG + arc - s, -a_past, 0.0f };
			}
			if (n % a_due == 0 && way.Due(HERE, at, true)) {
				way.Keep(HERE, { .at = at, .calm = true }, BODY, Corner);
			} else {
				way.Passed(HERE, at, BODY, Corner);
			}
		}
		return way.Find(HERE, at, BODY, Corner, [](const Point&) { return true; }, [](const SafeSpot::Sample&) { return true; });
	}
}

TEST("safe spot: a corner taken closely at a run shuts nothing, wherever the frames fall")
{
	// 20 units from the corner, and 16, where a body of 18 rubs along it; 50 units each 100 ms: six frames.
	for (const float past : { 16.0f, 20.0f }) {
		for (float begin = 0.0f; begin < 100.0f; begin += 2.5f) {
			CHECK(!Round(past, 50.0f / 6.0f, 6, begin).shut);
			CHECK(!Round(past, 70.0f / 6.0f, 6, begin).shut);  // at a sprint
			CHECK(!Round(past, 50.0f / 3.0f, 3, begin).shut);  // at 30 frames a second
		}
	}
	// The model can say no: with a look each 100 ms alone some of these are cut.
	int cut = 0;
	for (float begin = 0.0f; begin < 100.0f; begin += 2.5f) {
		cut += Round(20.0f, 50.0f, 1, begin).shut ? 1 : 0;
	}
	CHECK(cut > 0);
}

TEST("safe spot: what only crosses the step as it is kept shuts nothing, and is said")
{
	Room          room;
	SafeSpot::Way way;
	const auto    walk = [&](float a_from, float a_to) {
		int said = 0;
		for (float x = a_from; x <= a_to; x += 12.0f) {
			const Point at{ x, 0.0f, 0.0f };
			if (way.Due(HERE, at, true)) {
				said += way.Keep(HERE, { .at = at, .calm = true }, BODY, room) == Met{ Met::kThing, 0x2 } ? 1 : 0;
			} else {
				way.Passed(HERE, at, BODY, room);
			}
		}
		return said;
	};
	CHECK(walk(-960.0f, -6.0f) == 0);
	room.gate = true;  // a blade, as the place beyond is kept
	CHECK(walk(6.0f, 150.0f) == 1);
	room.gate = false;
	CHECK(walk(162.0f, 800.0f) == 0);
	const auto found = Back(way, room, { 800.0f, 0.0f, 0.0f });
	CHECK(!found.shut);
	REQUIRE(found.spot.has_value());
	CHECK(found.spot->at.x < 0.0f);
}

TEST("safe spot: a move that was no walk is not swept, by the look on that frame, the place kept after it or the search")
{
	int        asked = 0;
	const auto sweep = [&](const Point&, const Point&, float) -> Met {
		++asked;
		return {};
	};
	SafeSpot::Way way;
	way.Keep(HERE, { .at = { 0.0f, 0.0f, 0.0f }, .calm = true }, BODY, sweep);
	CHECK(way.Passed(HERE, { 50.0f, 0.0f, 0.0f }, BODY, sweep));
	CHECK(asked == 1);
	const Point far{ 50.0f + SafeSpot::JUMP + 1.0f, 0.0f, 0.0f };
	const auto  before = Back(way, sweep, far);  // they lie there before a place is kept there
	CHECK(before.shut);
	CHECK(!before.spot.has_value());
	CHECK(asked == 1);
	CHECK(!way.Passed(HERE, far, BODY, sweep));
	CHECK(asked == 1);
	CHECK(way.Due(HERE, far, true));
	way.Keep(HERE, { .at = far, .calm = true }, BODY, sweep);
	CHECK(asked == 1);
	const auto found = Back(way, sweep, far);
	CHECK(found.shut);  // no way back over it
	CHECK(!found.spot.has_value());
}

TEST("safe spot: one thrown over a rail as they fell still has a way back, by the looks while they fly")
{
	// The rail stands across the straight line, its top at 90.
	const auto rail = [](const Point& a_from, const Point& a_to, float) -> Met {
		if ((a_from.x < 50.0f) == (a_to.x < 50.0f)) {
			return {};
		}
		return a_from.z + (a_to.z - a_from.z) * (50.0f - a_from.x) / (a_to.x - a_from.x) < 90.0f ? Met{ Met::kThing, 0x3 } : Met{};
	};
	const auto    yes = [](const auto&) { return true; };
	SafeSpot::Way way;
	for (float x = -960.0f; x <= 0.0f; x += 96.0f) {
		way.Keep(HERE, { .at = { x, 0.0f, 0.0f }, .calm = true }, BODY, rail);
	}
	const Point lies{ 90.0f, 0.0f, 0.0f };
	CHECK(way.Find(HERE, lies, BODY, rail, yes, yes).shut);  // with none
	for (const Point& at : { Point{ 20, 0, 60 }, Point{ 40, 0, 100 }, Point{ 60, 0, 100 }, Point{ 80, 0, 50 } }) {
		CHECK(way.Passed(HERE, at, BODY, rail));  // the search begins anew
	}
	CHECK(way.Passed(HERE, lies, BODY, rail));
	CHECK(!way.Passed(HERE, lies, BODY, rail));  // still: it goes on
	const auto found = way.Find(HERE, lies, BODY, rail, yes, yes);
	CHECK(!found.shut);
	CHECK(found.spot.has_value());
}

TEST("safe spot: a gate of poles our player can't pass is never gone back through, however far apart they stand and wherever they went")
{
	// Where our player went through, and how far they had come as it rose: long gone, or not yet at the next place.
	const auto outside = [](Poles a_poles, float a_rises) {
		int out = 0;
		for (float y = 0.0f; y < a_poles.every; y += 1.0f) {
			for (float begin = -700.0f; begin < -604.0f; begin += 12.0f) {
				SafeSpot::Way way;
				Point         at;
				a_poles.up = false;
				for (float x = begin; x < 600.0f; x += 7.0f) {
					at = { x, y, 0.0f };
					a_poles.up = x > a_rises;
					LookAt(way, a_poles, at);
				}
				const auto found = Back(way, a_poles, at);
				out += !found.shut || (found.spot && found.spot->at.x < 0.0f) ? 1 : 0;
			}
		}
		return out;
	};
	for (const float rises : { 24.0f, 60.0f, 590.0f }) {
		for (const float every : { 21.5f, 24.0f, 28.0f, 32.0f, 36.0f, 40.0f }) {
			CHECK(outside({ .every = every }, rises) == 0);
		}
		CHECK(outside({ .every = 21.9f * 1.55f, .wide = 3.8f * 1.55f }, rises) == 0);  // the Imperial portcullis, placed larger
		CHECK(outside({ .every = 23.0f * 2.45f, .wide = 9.0f * 2.45f }, rises) == 0);  // the Nordic one
	}
	// Our player can walk through this one as it stands: it shuts nothing for those who go through its middle.
	CHECK(outside({ .every = 60.0f }, 590.0f) > 0);
}

TEST("safe spot: a gate that stands already as the step through it is measured is no reason for a narrower ball")
{
	// It rose behind our player as they took the step, so each look of it was met by the gate, 32 to 40 apart.
	for (const float every : { 32.0f, 36.0f, 40.0f }) {
		for (float y = 0.0f; y < every; y += 1.0f) {
			SafeSpot::Way way;
			Poles         poles{ .every = every };
			Point         at;
			for (float x = -700.0f; x < 600.0f; x += 7.0f) {
				at = { x, y, 0.0f };
				poles.up = x > -10.0f;
				LookAt(way, poles, at);
			}
			CHECK(Back(way, poles, at).shut);
		}
	}
}

TEST("safe spot: a trigger box stops nobody, whatever it belongs to; a gate and an invisible wall do")
{
	using SafeSpot::Kind;
	using SafeSpot::Passes;
	constexpr std::uint32_t STATIC = 1, ANIM_STATIC = 2, TRIGGER = 12, TERRAIN = 13, ACTOR_ZONE = 22, GAS_TRAP = 24, INVISIBLE_WALL = 27, LIVING_AND_DEAD = 52, TRAP_TRIGGER = 54;
	for (const auto layer : { TRIGGER, ACTOR_ZONE, GAS_TRAP, LIVING_AND_DEAD, TRAP_TRIGGER }) {
		CHECK(Passes(layer, Kind::kActivator));  // a turned box: an activator, as a gate is
		CHECK(Passes(layer, Kind::kFixed));
	}
	CHECK(!Passes(ANIM_STATIC, Kind::kActivator));  // a gate, bars
	CHECK(!Passes(STATIC, Kind::kActivator));
	CHECK(!Passes(INVISIBLE_WALL, Kind::kFixed));
	CHECK(!Passes(TERRAIN, Kind::kFixed));
	CHECK(!Passes(STATIC, Kind::kShut));
	CHECK(Passes(STATIC, Kind::kOpen));
	CHECK(Passes(STATIC, Kind::kActor));
	CHECK(Passes(STATIC, Kind::kLoose));
	CHECK(!Passes(200, Kind::kActivator));  // no layer at all
	CHECK(Passes(60, Kind::kActivator, SafeSpot::TRIGGER_LAYERS | std::uint64_t{ 1 } << 60));  // one a mod's record marks
	CHECK(!Passes(60, Kind::kActivator));
}

TEST("safe spot: ground that is gone, or a move that was no walk, is no way back")
{
	World         world;
	SafeSpot::Way way;
	WalkTo(way, world, 0, 60);
	world.holes.insert(45);
	const auto bridge = Back(way, world, 60 * SafeSpot::STEP);
	CHECK(bridge.shut);
	CHECK(PlaceNumber(bridge) == 47);
	// Carried off by a script: 40 steps on in one look.
	SafeSpot::Way moved;
	World         plain;
	WalkTo(moved, plain, 0, 10);
	WalkTo(moved, plain, 50, 60);
	const auto found = Back(moved, plain, 60 * SafeSpot::STEP);
	CHECK(found.shut);
	CHECK(PlaceNumber(found) == 51);
}

TEST("safe spot: a ray the engine turned away leaves it open, and cells no longer loaded end the search, shutting nothing")
{
	World         world;
	SafeSpot::Way way;
	WalkTo(way, world, 0, 60);
	world.busy = true;
	const auto later = Back(way, world, 60 * SafeSpot::STEP);
	CHECK(later.later);
	CHECK(!later.spot);
	world.busy = false;
	world.loadedFrom = 40 * SafeSpot::STEP;
	const auto found = Back(way, world, 60 * SafeSpot::STEP);
	CHECK(!found.later);
	CHECK(!found.shut);
	CHECK(PlaceNumber(found) == 40);
}

TEST("safe spot: another place begins the way anew, and there is no spot in one they were never in")
{
	World         world;
	SafeSpot::Way way;
	WalkTo(way, world, 0, 60);
	CHECK(!Back(way, world, 0.0f, { .world = 0x3C }).spot);
	way.Keep({ .world = 0x3C }, { .calm = true }, BODY, Looks(world));
	CHECK(way.Size() == 1u);
	CHECK(!Back(way, world, 0.0f).spot);
	for (std::size_t i = 0; i < SafeSpot::MOST + 50; ++i) {
		way.Keep({ .world = 0x3C }, { .at = { static_cast<float>(i), 0.0f, 0.0f } }, BODY, Looks(world));
	}
	CHECK(way.Size() == SafeSpot::MOST);
	way.Clear();
	CHECK(way.Size() == 0u);
}

TEST("safe spot: a place is kept each step, and at once where a fight is over")
{
	const World   world;
	SafeSpot::Way way;
	CHECK(way.Due(HERE, {}, false));
	way.Keep(HERE, { .calm = false }, BODY, Looks(world));
	CHECK(!way.Due(HERE, { 10.0f, 0.0f, 0.0f }, false));
	CHECK(way.Due(HERE, { 10.0f, 0.0f, 0.0f }, true));
	CHECK(way.Due(HERE, { SafeSpot::STEP, 0.0f, 0.0f }, false));
	way.Keep(HERE, { .calm = true }, BODY, Looks(world));
	CHECK(!way.Due(HERE, { 10.0f, 0.0f, 0.0f }, true));
}

TEST("safe spot: three new starts soon after each other, then the game's own death; a while later it begins again")
{
	SafeSpot::Starts starts;
	auto             t = Clock::time_point{ 1000s };
	for (int i = 0; i < SafeSpot::IN_A_ROW; ++i) {
		CHECK(starts.Left(t));
		starts.Began(t);
		t += 30s;
	}
	CHECK(!starts.Left(t));
	CHECK(starts.Left(t + SafeSpot::AGAIN));
	starts.Began(t + SafeSpot::AGAIN);
	CHECK(starts.Row() == 1);
	starts.Clear();
	CHECK(starts.Row() == 0);
}

// ---- our own down ----

namespace
{
	DownRules::Facts DownFacts() { return { .friends = true, .ours = true, .down = true, .noRecovery = true }; }

	DownRules::Self Fallen(Clock::time_point a_at, bool a_duel = false)
	{
		DownRules::Self self;
		auto            facts = DownFacts();
		facts.duel = a_duel;
		(void)self.Frame(facts, a_at);
		return self;
	}
}

TEST("downed: a new start moves our player first and gets them up once they are there, with their health, and nobody helps meanwhile")
{
	auto t = Clock::time_point{ 1000s };
	auto self = Fallen(t);
	t += 5s;
	REQUIRE(self.StartAgain(1, true, t));
	CHECK(self.Now() == DownRules::Phase::kMoving);
	CHECK(self.Says() == DownRules::Said::kGettingUp);
	CHECK(!self.Help(t));
	CHECK(!self.StartAgain(1, true, t));
	auto facts = DownFacts();
	facts.landed = false;
	auto step = self.Frame(facts, t + 100ms);
	CHECK(!step.health);
	CHECK(!step.kill);
	step = self.Frame(facts, t + 40s);  // a loading screen between two frames is no time gone by
	CHECK(self.Now() == DownRules::Phase::kMoving);
	facts.landed = true;
	step = self.Frame(facts, t + 40100ms);
	CHECK(!step.health);  // there, but not yet for a moment
	step = self.Frame(facts, t + 40100ms + DownRules::LANDED_FOR);
	CHECK(step.health);
	CHECK(step.moved == std::optional<bool>{ true });
	CHECK(step.recovery);
	CHECK(!step.noRecovery);
	CHECK(self.Now() == DownRules::Phase::kGettingUp);
	facts.down = false;
	CHECK(self.Frame(facts, t + 41s).gotUp);
	CHECK(self.counts.together == 1u);
	CHECK(self.counts.moveLost == 0u);
	CHECK(self.counts.kills == 0u);
}

TEST("downed: a move that never comes leaves nobody lying: up after ten seconds of play")
{
	auto t = Clock::time_point{ 1000s };
	auto self = Fallen(t);
	REQUIRE(self.StartAgain(1, true, t));
	auto facts = DownFacts();
	facts.landed = false;
	facts.moveWaits = true;
	bool up = false;
	int  frames = 0;
	for (; frames < 200 && !up; ++frames) {
		t += 100ms;
		const auto step = self.Frame(facts, t);
		up = step.health;
		CHECK((!up || step.moved == std::optional<bool>{ false }));
	}
	CHECK(frames == 100);
	CHECK(self.counts.moveLost == 1u);
	CHECK(self.Now() == DownRules::Phase::kGettingUp);
}

TEST("downed: one taken back by their own ragdoll is not there yet: moved again, and up at the new start")
{
	auto t = Clock::time_point{ 1000s };
	auto self = Fallen(t);
	REQUIRE(self.StartAgain(1, true, t));
	auto facts = DownFacts();
	CHECK(!self.Frame(facts, t += 50ms).health);  // there for two frames
	CHECK(!self.Frame(facts, t += 50ms).health);
	facts.landed = false;                          // and back where they fell, with no move on its way
	int again = 0;
	for (int i = 0; i < 15; ++i) {
		const auto step = self.Frame(facts, t += 100ms);
		CHECK(!step.health);
		again += step.moveAgain ? 1 : 0;
	}
	CHECK(again == 1);
	CHECK(self.counts.movesAgain == 1u);
	facts.moveWaits = true;  // on its way: not asked for a third time, however long it takes
	for (int i = 0; i < 15; ++i) {
		CHECK(!self.Frame(facts, t += 100ms).moveAgain);
	}
	facts.moveWaits = false;
	facts.landed = true;
	bool up = false;
	for (int i = 0; i < 10 && !up; ++i) {
		const auto step = self.Frame(facts, t += 100ms);
		up = step.health;
		CHECK((!up || step.moved == std::optional<bool>{ true }));
	}
	CHECK(up);
	CHECK(self.counts.moveLost == 0u);
}

TEST("downed: a body whose knock was ended for the move is told to get up once, and that get-up is ended when it hangs")
{
	auto t = Clock::time_point{ 1000s };
	auto self = Fallen(t);
	REQUIRE(self.StartAgain(1, true, t));
	auto facts = DownFacts();
	facts.bodyLies = true;
	bool health = false;
	for (int i = 0; i < 10 && !health; ++i) {
		const auto step = self.Frame(facts, t += 100ms);
		CHECK(!step.bodyUp);  // not while down: the engine lets nobody down get up off the ground
		health = step.health;
	}
	REQUIRE(health);
	facts.down = false;
	const auto up = self.Frame(facts, t += 100ms);
	CHECK(up.gotUp);
	CHECK(up.bodyUp);
	facts.bodyLies = false;
	CHECK(!self.Frame(facts, t += 100ms).bodyUp);
	facts.knocked = facts.offGround = true;  // the graph began it, a few frames later, and never ends it
	bool ended = false;
	int  frames = 0;
	for (; frames < 100 && !ended; ++frames) {
		ended = self.Frame(facts, t += 100ms).endKnock;
	}
	CHECK(ended);
	CHECK(frames >= 58);

	// One with no knock ended is told nothing.
	auto other = Fallen(t);
	REQUIRE(other.StartAgain(1, false, t));
	auto standing = DownFacts();
	standing.down = false;
	CHECK(!other.Frame(standing, t + 100ms).bodyUp);
}

TEST("downed: with a knock on as they come up the engine gets the body up, and ours is never asked for after it")
{
	// Paralysed for longer than the move is waited for: the engine would not end the knock.
	auto t = Clock::time_point{ 1000s };
	auto self = Fallen(t);
	REQUIRE(self.StartAgain(1, true, t));
	auto facts = DownFacts();
	facts.bodyLies = facts.knocked = true;
	facts.landed = false;
	bool health = false;
	for (int i = 0; i < 200 && !health; ++i) {
		const auto step = self.Frame(facts, t += 100ms);
		CHECK(!step.bodyUp);
		health = step.health;
	}
	REQUIRE(health);
	facts.down = false;
	const auto up = self.Frame(facts, t += 100ms);
	CHECK(up.gotUp);
	CHECK(!up.bodyUp);
	for (int i = 0; i < 100; ++i) {
		facts.knocked = i < 50;  // over by the engine's own get-up
		CHECK(!self.Frame(facts, t += 100ms).bodyUp);
	}

	// Thrown a second time right before the up.
	auto again = Fallen(t);
	REQUIRE(again.StartAgain(1, true, t));
	facts = DownFacts();
	facts.bodyLies = true;
	health = false;
	for (int i = 0; i < 10 && !health; ++i) {
		health = again.Frame(facts, t += 100ms).health;
	}
	REQUIRE(health);
	facts.down = false;
	facts.knocked = true;
	const auto thrown = again.Frame(facts, t += 100ms);
	CHECK(thrown.gotUp);
	CHECK(!thrown.bodyUp);
	facts.knocked = false;
	CHECK(!again.Frame(facts, t += 100ms).bodyUp);
}

TEST("downed: one who is in another place by then is not moved again: up where they are, at once")
{
	auto t = Clock::time_point{ 1000s };
	auto self = Fallen(t);
	REQUIRE(self.StartAgain(1, true, t));
	auto facts = DownFacts();
	facts.landed = false;
	facts.elsewhere = true;
	const auto step = self.Frame(facts, t + 100ms);
	CHECK(step.health);
	CHECK(!step.moveAgain);
	CHECK(step.moved == std::optional<bool>{ false });
}

TEST("downed: a text of several sentences is said a line each, in every language's own full stop")
{
	using V = std::vector<std::string>;
	CHECK((DownRules::Sentences("You are down. A friend can help. You have 45 seconds.") == V{ "You are down.", "A friend can help.", "You have 45 seconds." }));
	CHECK((DownRules::Sentences("\xE5\x80\x92\xE3\x80\x82\xE4\xBD\xA0\xE3\x80\x82") == V{ "\xE5\x80\x92\xE3\x80\x82", "\xE4\xBD\xA0\xE3\x80\x82" }));
	CHECK((DownRules::Sentences("One line, 1.5 long") == V{ "One line, 1.5 long" }));
	CHECK(DownRules::Sentences("").empty());
}

TEST("downed: with no spot they get up where they lie; never one who is up, helped already or down in a duel")
{
	const auto t = Clock::time_point{ 1000s };
	auto       self = Fallen(t);
	REQUIRE(self.StartAgain(1, false, t + 1s));
	CHECK(self.Now() == DownRules::Phase::kGettingUp);
	CHECK(self.TakeHelpPending());
	CHECK(self.counts.helped == 0u);
	DownRules::Self standing;
	CHECK(!standing.StartAgain(1, true, t));
	auto helped = Fallen(t);
	REQUIRE(helped.Help(t + 1s));
	CHECK(!helped.StartAgain(1, true, t + 1s));
	auto duel = Fallen(t, true);
	CHECK(!duel.StartAgain(1, true, t + 1s));
	CHECK(duel.WaitsForHelp());
}

TEST("downed: a save, a script's kill and another way up while being moved are taken as in any down")
{
	const auto t = Clock::time_point{ 1000s };
	auto       self = Fallen(t);
	REQUIRE(self.StartAgain(1, true, t));
	auto facts = DownFacts();
	facts.landed = false;
	facts.ours = facts.noRecovery = false;  // a save took them off
	auto step = self.Frame(facts, t + 100ms);
	CHECK(step.essential == std::optional<bool>{ true });
	CHECK(step.noRecovery);
	auto dies = self;
	facts.dead = true;
	CHECK(dies.Frame(facts, t + 200ms).say);
	CHECK(dies.Now() == DownRules::Phase::kBledOut);
	facts.dead = facts.down = false;
	CHECK(self.Frame(facts, t + 200ms).gotUp);
	CHECK(self.Now() == DownRules::Phase::kUp);
}

// ---- the server ----

namespace
{
	std::optional<Word> Told(Fixture& a_f, PeerId a_peer, std::chrono::milliseconds a_for = 30s)
	{
		const auto packet = a_f.fake->WaitFor(a_peer, Fixture::Type(MT::kGroupDown), a_for);
		return packet ? Protocol::DecodeGroupDown(*packet) : std::nullopt;
	}

	void GoDown(Fixture& a_f, PeerId a_peer, const Word& a_word)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::Downed{ .state = 1, .secondsLeft = 45 }));
		a_f.fake->Deliver(a_peer, Protocol::Encode(a_word));
	}
}

TEST("group down server: with both down each hears where to start again, and it alone")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	GoDown(f, 1, OfferAt(0.0f, 2000.0f));
	GoDown(f, 2, OfferAt(100.0f));
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 } }) {
		const auto word = Told(f, peer);
		REQUIRE(word);
		CHECK(word->kind == Word::kStart);
		CHECK(word->spot);
		CHECK(word->at.x == 2000.0f);
	}
	CHECK(f.LoggedSoon("server: everybody is down: player 1 starts again at a safe spot"));
}

TEST("group down server: not with a friend on their feet, and not where the host has it off")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(2, Protocol::Encode(Protocol::PlayerStatus{ .health = 80 }));
	GoDown(f, 1, OfferAt(0.0f, 2000.0f));
	CHECK(!Told(f, 1, 4s));
	// Bo dies of it: nobody is left to help.
	f.fake->Deliver(2, Protocol::Encode(Protocol::PlayerStatus{ .health = 0 }));
	CHECK(Told(f, 1));
	CHECK(!Told(f, 2, 100ms));
}

TEST("group down server: a word that comes before the down it belongs to is kept, and an up drops it")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto down = Protocol::Encode(Protocol::Downed{ .state = 1, .secondsLeft = 45 });
	const auto up = Protocol::Encode(Protocol::Downed{ .state = 0 });
	// The channel keeps the order, but the server drops a down past its budget (said again), and the word is said once.
	for (int i = 0; i < 12; ++i) {
		f.fake->Deliver(1, down);
		f.fake->Deliver(1, up);
	}
	GoDown(f, 1, OfferAt(0.0f, 2000.0f));
	GoDown(f, 2, OfferAt(100.0f));
	CHECK(f.LoggedSoon("server: player 1 says its down faster than it is passed on: the rest are dropped (said once)"));
	std::this_thread::sleep_for(1500ms);
	f.fake->Deliver(1, down);
	const auto word = Told(f, 1);
	REQUIRE(word);
	CHECK(word->at.x == 2000.0f);
	REQUIRE(Told(f, 2));
	// One that an up came after is no word for the next down: that player counts as able to help.
	f.fake->Deliver(1, up);
	f.fake->Deliver(1, Protocol::Encode(OfferAt(0.0f, 2000.0f)));
	f.fake->Deliver(1, up);
	std::this_thread::sleep_for(1s);
	f.fake->Deliver(1, down);
	f.fake->Deliver(2, up);
	GoDown(f, 2, OfferAt(100.0f));
	CHECK(!Told(f, 2, 4s));
}

TEST("group down server: of many words at once the last counts")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	GoDown(f, 2, OfferAt(100.0f));
	GoDown(f, 1, OfferAt(0.0f, 1000.0f));
	for (int i = 1; i <= 20; ++i) {
		f.fake->Deliver(1, Protocol::Encode(OfferAt(0.0f, 1000.0f + static_cast<float>(i))));
	}
	const auto word = Told(f, 1);
	REQUIRE(word);
	CHECK(word->at.x == 1020.0f);
}

TEST("group down: a start says which down it is for, and one that comes late does not end the next")
{
	GroupBook book;
	auto      one = OfferAt(0.0f, 5000.0f);
	auto      two = OfferAt(100.0f, 4000.0f);
	one.down = 7;
	two.down = 3;
	book.Offer(1, one);
	book.Offer(2, two);
	const auto starts = Held(book, { Down(1), Down(2) });
	REQUIRE(starts.size() == 2);
	CHECK(starts[0].word.down == 7u);
	CHECK(starts[1].word.down == 3u);

	const auto t = Clock::time_point{ 1000s };
	auto       self = Fallen(t);
	CHECK(self.ThisDown() == 1u);
	auto facts = DownFacts();
	facts.down = false;
	(void)self.Frame(facts, t + 1s);  // up by another way, the start still under way to us
	REQUIRE(self.Now() == DownRules::Phase::kUp);
	facts.down = true;
	(void)self.Frame(facts, t + 2s);
	REQUIRE(self.WaitsForHelp());
	CHECK(!self.StartAgain(1, true, t + 2100ms));
	CHECK(self.WaitsForHelp());
	CHECK(self.StartAgain(2, true, t + 2200ms));
}
