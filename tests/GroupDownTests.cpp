#include "Test.h"

#include "FormTranslate.h"
#include "GroupBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/DownRules.h"
#include "game/SafeSpot.h"

#include <chrono>
#include <limits>
#include <optional>
#include <set>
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
	const Word word{ .kind = Word::kStart, .cell = 1, .world = 2, .lies = { 1, 2, 3 }, .spot = true, .shut = true, .at = { 4, 5, 6 }, .heading = 0.5f };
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
	book.Offer(2, OfferAt(100.0f, 9000.0f));      // walked in by another way, theirs is far outside
	const auto starts = Held(book, { Down(1), Down(2) });
	REQUIRE(starts.size() == 2u);
	CHECK(starts[0].word.at.x == 300.0f);
	CHECK(starts[1].word.at.x == 300.0f);
}

TEST("group down: one shut in is never put outside; with no spot inside they get up where they lie")
{
	GroupBook book;
	book.Offer(1, OfferAt(0.0f, std::nullopt, true));
	book.Offer(2, OfferAt(100.0f, 9000.0f));
	auto starts = Held(book, { Down(1), Down(2) });
	REQUIRE(starts.size() == 2u);
	CHECK(!starts[0].word.spot);
	CHECK(starts[1].word.at.x == 9000.0f);
	// Two rooms, each shut: each their own.
	book.Offer(1, OfferAt(0.0f, 200.0f, true));
	book.Offer(2, OfferAt(20000.0f, 21000.0f, true));
	starts = Held(book, { Down(1), Down(2) }, Clock::time_point{ 2000s });
	REQUIRE(starts.size() == 2u);
	CHECK(starts[0].word.at.x == 200.0f);
	CHECK(starts[1].word.at.x == 21000.0f);
}

// ---- the way back ----

namespace
{
	using SafeSpot::Met;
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

	void WalkTo(SafeSpot::Way& a_way, const World& a_world, int a_from, int a_to, bool a_calm = true)
	{
		for (int i = a_from; i <= a_to; ++i) {
			const Point      at{ static_cast<float>(i) * SafeSpot::STEP, 0.0f, 0.0f };
			SafeSpot::Sample sample{ .at = at, .calm = a_calm, .ground = a_world.Ground(at) };
			if (const auto last = a_way.Last(HERE)) {
				sample.way = a_world.Look(*last, at);
			}
			CHECK(a_way.Due(HERE, at, a_calm));
			a_way.Keep(HERE, sample);
		}
	}

	SafeSpot::Found Back(const SafeSpot::Way& a_way, const World& a_world, float a_lies, const SafeSpot::Place& a_place = HERE)
	{
		return a_way.Find(
			a_place, { a_lies, 0.0f, 0.0f }, [&](const Point& a_from, const Point& a_to) { return a_world.Look(a_from, a_to); }, [&](const Point& a_at) { return a_world.Ground(a_at); },
			[&](const Point& a_at) { return a_world.Safe(a_at); });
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
	CHECK(PlaceNumber(found) == 51);  // the furthest inside
	// They came in fighting.
	SafeSpot::Way fought;
	World         open;
	WalkTo(fought, open, 0, 50);
	WalkTo(fought, open, 51, 60, false);
	found = Back(fought, world, 60 * SafeSpot::STEP);
	CHECK(found.shut);
	CHECK(!found.spot);
}

TEST("safe spot: what stood there as they walked past it shuts nothing; another thing in its place does")
{
	World world;
	world.walls.push_back({ 50.5f * SafeSpot::STEP, 0x1 });  // a corner the step's line cuts
	SafeSpot::Way way;
	WalkTo(way, world, 0, 60);
	CHECK(!Back(way, world, 60 * SafeSpot::STEP).shut);
	world.walls = { { 50.5f * SafeSpot::STEP, 0x2 } };
	CHECK(Back(way, world, 60 * SafeSpot::STEP).shut);
	CHECK(!SafeSpot::Shuts({ Met::kThing, 1 }, {}));  // it opened
	CHECK(!SafeSpot::Shuts({}, { Met::kLater }));
	CHECK(SafeSpot::Shuts({ Met::kLater }, { Met::kThing, 1 }));  // not known to have been open
}

TEST("safe spot: ground that is gone, or a move that was no walk, is no way back")
{
	World         world;
	SafeSpot::Way way;
	WalkTo(way, world, 0, 60);
	world.holes.insert(45);
	const auto bridge = Back(way, world, 60 * SafeSpot::STEP);
	CHECK(bridge.shut);
	CHECK(PlaceNumber(bridge) == 46);
	// Carried off by a script: 40 steps on in one look.
	SafeSpot::Way moved;
	World         plain;
	WalkTo(moved, plain, 0, 10);
	WalkTo(moved, plain, 50, 60);
	const auto found = Back(moved, plain, 60 * SafeSpot::STEP);
	CHECK(found.shut);
	CHECK(PlaceNumber(found) == 50);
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
	CHECK(!way.Last({ .world = 0x3C }));
	way.Keep({ .world = 0x3C }, { .calm = true });
	CHECK(way.Size() == 1u);
	CHECK(!Back(way, world, 0.0f).spot);
	for (std::size_t i = 0; i < SafeSpot::MOST + 50; ++i) {
		way.Keep({ .world = 0x3C }, { .at = { static_cast<float>(i), 0.0f, 0.0f } });
	}
	CHECK(way.Size() == SafeSpot::MOST);
	way.Clear();
	CHECK(way.Size() == 0u);
}

TEST("safe spot: a place is kept each step, and at once where a fight is over")
{
	SafeSpot::Way way;
	CHECK(way.Due(HERE, {}, false));
	way.Keep(HERE, { .calm = false });
	CHECK(!way.Due(HERE, { 10.0f, 0.0f, 0.0f }, false));
	CHECK(way.Due(HERE, { 10.0f, 0.0f, 0.0f }, true));
	CHECK(way.Due(HERE, { SafeSpot::STEP, 0.0f, 0.0f }, false));
	way.Keep(HERE, { .calm = true });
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
	REQUIRE(self.StartAgain(true, t));
	CHECK(self.Now() == DownRules::Phase::kMoving);
	CHECK(self.Says() == DownRules::Said::kGettingUp);
	CHECK(!self.Help(t));
	CHECK(!self.StartAgain(true, t));
	auto facts = DownFacts();
	facts.landed = false;
	auto step = self.Frame(facts, t + 100ms);
	CHECK(!step.health);
	CHECK(!step.kill);
	step = self.Frame(facts, t + 40s);  // a loading screen between two frames is no time gone by
	CHECK(self.Now() == DownRules::Phase::kMoving);
	facts.landed = true;
	step = self.Frame(facts, t + 40100ms);
	CHECK(step.health);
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
	REQUIRE(self.StartAgain(true, t));
	auto facts = DownFacts();
	facts.landed = false;
	bool up = false;
	int  frames = 0;
	for (; frames < 200 && !up; ++frames) {
		t += 100ms;
		up = self.Frame(facts, t).health;
	}
	CHECK(frames == 100);
	CHECK(self.counts.moveLost == 1u);
	CHECK(self.Now() == DownRules::Phase::kGettingUp);
}

TEST("downed: with no spot they get up where they lie; never one who is up, helped already or down in a duel")
{
	const auto t = Clock::time_point{ 1000s };
	auto       self = Fallen(t);
	REQUIRE(self.StartAgain(false, t + 1s));
	CHECK(self.Now() == DownRules::Phase::kGettingUp);
	CHECK(self.TakeHelpPending());
	CHECK(self.counts.helped == 0u);
	DownRules::Self standing;
	CHECK(!standing.StartAgain(true, t));
	auto helped = Fallen(t);
	REQUIRE(helped.Help(t + 1s));
	CHECK(!helped.StartAgain(true, t + 1s));
	auto duel = Fallen(t, true);
	CHECK(!duel.StartAgain(true, t + 1s));
	CHECK(duel.WaitsForHelp());
}

TEST("downed: a save, a script's kill and another way up while being moved are taken as in any down")
{
	const auto t = Clock::time_point{ 1000s };
	auto       self = Fallen(t);
	REQUIRE(self.StartAgain(true, t));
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
