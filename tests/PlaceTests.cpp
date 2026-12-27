#include "Test.h"

#include "NpcBook.h"
#include "game/NpcRules.h"
#include "game/PlaceRules.h"

#include <random>

// One place for each NPC of the load order (src/game/PlaceRules.h; docs/DESIGN.md, "One place for each NPC").

using namespace std::chrono_literals;

namespace
{
	using namespace PlaceRules;

	constexpr std::uint32_t TAMRIEL = 0x3C;
	constexpr std::uint32_t HOUSE = 0x133C8;
	constexpr std::uint32_t INN = 0x133C6;

	const Clock::time_point T0 = Clock::time_point{} + 1h;

	Protocol::PlayerState Outside(float a_x) { return { .worldspace = TAMRIEL, .x = a_x }; }
	Protocol::PlayerState Inside(std::uint32_t a_cell, float a_x = 0.0f) { return { .cell = a_cell, .x = a_x }; }

	// Another game runs it, ours is seen here and nothing holds it.
	Facts Seen(const Protocol::PlayerState& a_ours) { return { .owner = Owner::kOther, .ours = a_ours, .drawn = true, .free = true }; }
	Facts Unrun(const Protocol::PlayerState& a_ours, bool a_drawn, std::optional<float> a_theirsFromUs = std::nullopt)
	{
		return { .owner = Owner::kNobody, .ours = a_ours, .drawn = a_drawn, .free = true, .theirsFromUs = a_theirsFromUs };
	}
}

TEST("npc place: one that goes through a door by itself stays its runner's, one its player left does not")
{
	const Space outside{ 0, TAMRIEL }, house{ HOUSE, 0 };
	CHECK(WentAway(outside, house));
	CHECK(WentAway(house, outside));
	CHECK(!WentAway(outside, outside));  // our player went, or it walked off over the land
	CHECK(!WentAway(outside, std::nullopt));  // in no cell: out of the world
	CHECK(!WentAway(std::nullopt, house));
	CHECK(!WentAway(outside, Space{}));
}

TEST("npc place: one away stays ours while nobody is near it, and is a friend's to run once they come to it")
{
	CHECK(StaysOurs({ .there = true, .alive = true }));
	CHECK(StaysOurs({ .there = true, .alive = true, .nearestFriend = FRIEND_HAS + 1.0f }));
	CHECK(!StaysOurs({ .there = true, .alive = true, .nearestFriend = 300.0f }));
	CHECK(!StaysOurs({ .there = true, .alive = false }));
	CHECK(!StaysOurs({ .there = false, .alive = true }));  // switched off, deleted or out of memory
}

TEST("npc place: kept by its runner, it is refused to the game that still has its own at the old place")
{
	// What the other game asks (it is loaded there, nobody fights it) as the book answers it while the runner keeps it.
	constexpr Protocol::NpcKey SMITH{ 0x13482, 0 };
	NpcBook::Book              book;
	REQUIRE(book.Claim(1, { SMITH, Protocol::ClaimWhy::kHave }, T0) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(2, { SMITH, Protocol::ClaimWhy::kHave }, T0 + 1min) == NpcBook::Outcome::kRefused);
	REQUIRE(book.Claim(1, { SMITH, Protocol::ClaimWhy::kRelease }, T0 + 2min) == NpcBook::Outcome::kReleased);
	CHECK(book.Claim(2, { SMITH, Protocol::ClaimWhy::kHave }, T0 + 2min) == NpcBook::Outcome::kGranted);
}

TEST("npc place: ours at the forge goes into the house its runner has it in")
{
	Word word;
	word.Said(Outside(100.0f), 2, T0, 10.0f);
	CHECK(word.Judge(Seen(Outside(100.0f)), T0, 10.0f) == Do::kNothing);  // in one space: its states move it
	word.Said(Inside(HOUSE), 2, T0 + 1s, 10.0f);
	auto facts = Seen(Outside(100.0f));
	facts.free = false;  // our player talks with it
	CHECK(word.Judge(facts, T0 + 1s, 10.0f) == Do::kNothing);
	facts.free = true;
	facts.drawn = false;  // seen by nobody here: it stays at home
	CHECK(word.Judge(facts, T0 + 1s, 10.0f) == Do::kNothing);
	facts.drawn = true;
	CHECK(word.Judge(facts, T0 + 1s, 10.0f) == Do::kFollow);
	word.Followed(T0 + 1s);
	CHECK(word.Judge(Seen(Inside(HOUSE)), T0 + 2s, 10.0f) == Do::kNothing);
}

TEST("npc place: ours that walks out again by its own day is put back, not every frame")
{
	Word word;
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	REQUIRE(word.Judge(Seen(Outside(0.0f)), T0, 10.0f) == Do::kFollow);
	word.Followed(T0);
	word.Said(Inside(HOUSE), 2, T0 + 1s, 10.0f);
	CHECK(word.Judge(Seen(Outside(0.0f)), T0 + 1s, 10.0f) == Do::kNothing);
	word.Said(Inside(HOUSE), 2, T0 + 2s, 10.0f);
	CHECK(word.Judge(Seen(Outside(0.0f)), T0 + FOLLOW_EVERY, 10.0f) == Do::kFollow);
}

TEST("npc place: ours put where its runner has it does not walk out by its own day, while that game runs it and nobody sees ours")
{
	Word word;
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(!word.Rests(Owner::kOther, false, 7, T0));  // never one we did not move
	word.Followed(T0);
	CHECK(word.Rests(Owner::kOther, false, 7, T0));
	CHECK(!word.Rests(Owner::kOther, true, 7, T0 + 1s));  // seen: its own update moves it as a copy
	CHECK(word.Rests(Owner::kOther, false, 7, T0 + 2s));

	CHECK(!word.Rests(Owner::kOther, false, 8, T0 + 3s));  // another quest here wants something of it
	word.Said(Inside(HOUSE), 2, T0 + 10s, 10.0f);
	CHECK(!word.Rests(Owner::kOther, false, 8, T0 + 12s));
	CHECK(word.Rests(Owner::kOther, false, 8, T0 + 3s + AWAKE_FOR));

	CHECK(!word.Rests(Owner::kOther, false, 8, T0 + 16s));  // its runner is not heard of
	word.Said(Inside(HOUSE), 2, T0 + 17s, 10.0f);
	CHECK(word.Rests(Owner::kOther, false, 8, T0 + 17s));
	CHECK(!word.Rests(Owner::kNobody, false, 8, T0 + 17s));
	CHECK(!word.Rests(Owner::kOther, false, 8, T0 + 17s));  // run again: not by our move any more
}

TEST("npc rest: only one that never leaves memory has its day stopped, and none that a script stopped")
{
	CHECK(MayStop({ .persistent = true, .byRecord = true, .goesOn = true }));
	CHECK(!MayStop({ .persistent = false, .byRecord = false, .goesOn = true }));  // written out as its cell goes
	CHECK(!MayStop({ .persistent = true, .byRecord = false, .goesOn = true }));   // a quest's, for a while
	CHECK(!MayStop({ .persistent = false, .byRecord = true, .goesOn = true }));
	CHECK(!MayStop({ .persistent = true, .byRecord = true, .goesOn = false }));
}

// The engine, as far as this goes: an NPC's flag is written into its record as its cell leaves memory, and read back as it comes;
// a save holds the records. Here any of them may leave memory while stopped, which MayStop is to prevent: whatever happens, one
// whose flag we took off is in our list, in this world and in every save of it, until the flag is back.
TEST("npc rest: whatever happens, one whose day we stopped is known until it goes on")
{
	constexpr std::uint32_t MANY = 6;
	struct Npc
	{
		bool there = true;
		bool on = true;
	};
	struct Save
	{
		std::vector<Npc>           npcs;
		std::vector<std::uint32_t> words;
	};
	std::vector<Npc> npcs(MANY);
	Stops            stops;
	const auto       same = [](std::uint32_t a_id) { return a_id; };
	const auto       known = [&](const std::vector<Npc>& a_npcs, const auto& a_is) {
		for (std::uint32_t id = 1; id <= MANY; ++id) {
			if (!a_npcs[id - 1].on && !a_is(id)) {
				return false;
			}
		}
		return true;
	};
	const auto give = [&](std::uint32_t a_id) { return npcs[a_id - 1].there && (npcs[a_id - 1].on = true); };
	const auto wakeAll = [&] {
		for (const auto id : std::set{ stops.Now() }) {
			stops.GoesOn(id, give(id));
		}
	};
	std::vector<Save> saves{ { npcs, WriteStops({}) } };
	std::mt19937      dice{ 7 };
	bool              held = true;
	for (int i = 0; i < 20000 && held; ++i) {
		const auto id = 1 + dice() % MANY;
		auto&      npc = npcs[id - 1];
		switch (dice() % 8) {
		case 0:
			npc.there = false;
			break;
		case 1:
			npc.there = true;
			break;
		case 2:
			if (npc.there && npc.on && !stops.Stopped(id)) {
				stops.Stop(id);
				npc.on = false;
			}
			break;
		case 3:
			if (stops.Stopped(id)) {
				stops.GoesOn(id, give(id));
			}
			break;
		case 4:
			wakeAll();  // the session's end, or a load that is refused
			break;
		case 5:
			stops.GiveBack(give);
			break;
		case 6:
			// Written with some still stopped: a way of saving that wakes nobody first.
			saves.push_back({ npcs, WriteStops(stops.ForSave({})) });
			break;
		default:
			{
				const auto& save = saves[dice() % saves.size()];
				wakeAll();
				stops.Forget();
				npcs = save.npcs;
				const auto read = ReadStops(STOPS_VERSION, save.words, same);
				REQUIRE(read);
				for (const auto one : *read) {
					stops.Owe(one);
				}
			}
		}
		held = known(npcs, [&](std::uint32_t a_id) { return stops.ByUs(a_id); });
	}
	CHECK(held);
	// The session is over and all are seen again: every day goes on, and nobody is owed anything.
	wakeAll();
	for (auto& npc : npcs) {
		npc.there = true;
	}
	stops.GiveBack(give);
	CHECK(known(npcs, [](std::uint32_t) { return false; }));
	CHECK(stops.ForSave({}).empty());
}

TEST("npc rest: a save names those awake only while it is written too, and its list is read back in this load order")
{
	Stops stops;
	stops.Stop(0x0100AAAA);
	stops.Stop(0x13482);
	stops.GoesOn(0x13482, false);  // not found
	const auto words = WriteStops(stops.ForSave({ 0x13483 }));
	const auto moved = [](std::uint32_t a_id) { return a_id == 0x0100AAAA ? 0u : a_id | 0x02000000u; };  // one plugin is gone
	const std::set<std::uint32_t> left{ 0x02013482, 0x02013483 };
	CHECK(ReadStops(STOPS_VERSION, words, moved) == left);
	CHECK(!ReadStops(STOPS_VERSION + 1, words, moved));
	CHECK(!ReadStops(STOPS_VERSION, std::span{ words }.first(2), moved));
	CHECK(!ReadStops(STOPS_VERSION, {}, moved));
}

TEST("npc place: a runner not heard of for a while moves nobody")
{
	Word word;
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(word.Judge(Seen(Outside(0.0f)), T0 + 6s, 10.0f) == Do::kNothing);
	CHECK(word.Judge(Seen(Outside(0.0f)), T0 + 4s, 10.0f) == Do::kFollow);
}

TEST("npc place: one a running quest holds here is moved in no game, and the host asks to run it")
{
	auto facts = Seen(Inside(HOUSE));
	facts.sent = true;
	Word word;
	word.Said(Outside(0.0f), 2, T0, 10.0f);
	CHECK(word.Judge(facts, T0, 10.0f) == Do::kNothing);  // a friend's own quest has it in front of them
	facts.host = true;
	CHECK(word.Judge(facts, T0, 10.0f) == Do::kAsk);

	// Nor once both had it in one place, and its runner's went out of it.
	Word left;
	left.Said(Inside(HOUSE), 2, T0, 10.0f);
	REQUIRE(left.Judge(facts, T0, 10.0f) == Do::kNothing);
	left.Said(Outside(0.0f), 2, T0 + 1s, 10.0f);
	CHECK(left.Judge(facts, T0 + 1s, 10.0f) == Do::kAsk);
	facts.host = false;
	CHECK(left.Judge(facts, T0 + 1s, 10.0f) == Do::kNothing);

	auto unrun = Unrun(Inside(HOUSE), true);
	unrun.sent = true;
	CHECK(left.Judge(unrun, T0 + 1s, 10.0f) == Do::kNothing);
	unrun.sent = false;
	CHECK(left.Judge(unrun, T0 + 1s, 10.0f) == Do::kFollow);
}

TEST("npc place: the host asks for nobody out of a scene another game leads")
{
	auto facts = Seen(Inside(HOUSE));  // still in the old room here; in the leader's game it went out by the door
	facts.host = true;
	facts.ledElsewhere = true;
	Word word;
	word.Said(Outside(0.0f), 2, T0, 10.0f);
	CHECK(word.Judge(facts, T0, 10.0f) == Do::kNothing);  // one the host never saw go
	facts.sent = true;
	CHECK(word.Judge(facts, T0, 10.0f) == Do::kNothing);  // the host's own scene holds it there
	facts.ledElsewhere = false;                           // it is over, or its leader left
	CHECK(word.Judge(facts, T0, 10.0f) == Do::kAsk);
}

TEST("npc place: the host follows only an NPC it saw go")
{
	const auto host = [](Facts a_facts) { a_facts.host = true; return a_facts; };
	Word       word;
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(word.Judge(host(Seen(Outside(0.0f))), T0, 10.0f) == Do::kAsk);  // its game takes the NPC over, where its own stands
	CHECK(word.Judge(host(Unrun(Outside(0.0f), true)), T0, 10.0f) == Do::kNothing);

	word.Said(Outside(0.0f), 2, T0, 10.0f);
	auto unseen = host(Seen(Outside(0.0f)));
	unseen.drawn = false;
	REQUIRE(word.Judge(unseen, T0, 10.0f) == Do::kNothing);
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(word.Judge(host(Seen(Outside(0.0f))), T0, 10.0f) == Do::kAsk);  // in one space, but not seen

	word.Said(Outside(0.0f), 2, T0, 10.0f);
	REQUIRE(word.Judge(host(Seen(Outside(0.0f))), T0, 10.0f) == Do::kNothing);
	word.Said(Inside(HOUSE), 3, T0, 10.0f);
	CHECK(word.Judge(host(Seen(Outside(0.0f))), T0, 10.0f) == Do::kAsk);  // another's game says so
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(word.Judge(host(Seen(Outside(0.0f))), T0, 10.0f) == Do::kFollow);
	CHECK(word.Judge(host(Unrun(Outside(0.0f), true)), T0, 10.0f) == Do::kFollow);
}

TEST("npc place: over a load only what a runner goes on saying holds")
{
	Word run, unrun;
	run.Said(Inside(HOUSE), 2, T0, 10.0f);
	unrun.Said(Inside(HOUSE), 2, T0, 10.0f);
	run.World(true);
	unrun.World(false);
	CHECK(run.Judge(Seen(Outside(0.0f)), T0, 10.0f) == Do::kFollow);
	CHECK(!unrun.Open());
	CHECK(unrun.Judge(Unrun(Outside(0.0f), true), T0, 10.0f) == Do::kNothing);
}


TEST("npc place: the next runner takes it up where the last one had it, once")
{
	Word word;
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(word.Judge(Unrun(Outside(0.0f), true), T0 + 1min, 10.3f) == Do::kFollow);  // seen here, elsewhere than its last runner had it
	word.Followed(T0 + 1min);
	CHECK(word.Judge(Unrun(Inside(HOUSE), false), T0 + 1min, 10.3f) == Do::kNothing);
	CHECK(!word.Open());
	CHECK(word.Judge(Unrun(Outside(0.0f), true), T0 + 2min, 10.6f) == Do::kNothing);  // out again by its own day: nobody runs it, so that counts
}

TEST("npc place: ours at home is fetched to a last place our player is at, not to a far one")
{
	Word word;
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(word.Judge(Unrun(Inside(INN), false), T0, 10.0f) == Do::kNothing);
	CHECK(word.Judge(Unrun(Inside(INN), false, FETCH_WITHIN + 1.0f), T0, 10.0f) == Do::kNothing);
	CHECK(word.Judge(Unrun(Inside(INN), false, 400.0f), T0, 10.0f) == Do::kFollow);
	auto dead = Unrun(Inside(INN), false, 400.0f);
	dead.free = false;
	CHECK(word.Judge(dead, T0, 10.0f) == Do::kNothing);
}

TEST("npc place: a few steps off is the same place, across the village is not")
{
	Word steps;
	steps.Said(Outside(0.0f), 2, T0, 10.0f);
	CHECK(steps.Judge(Unrun(Outside(NEAR_ENOUGH), true), T0, 10.0f) == Do::kNothing);
	CHECK(!steps.Open());
	Word across;
	across.Said(Outside(0.0f), 2, T0, 10.0f);
	CHECK(across.Judge(Unrun(Outside(NEAR_ENOUGH + 1.0f), true), T0, 10.0f) == Do::kFollow);
}

TEST("npc place: an hour of the game later its day has gone on, and the last place says nothing")
{
	Word word;
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(word.Judge(Unrun(Outside(0.0f), true), T0, 10.0f + WORD_HOURS) == Do::kFollow);
	CHECK(word.Judge(Unrun(Outside(0.0f), true), T0, 10.1f + WORD_HOURS) == Do::kNothing);
	CHECK(!word.Open());
	Word back;  // a save from before was loaded: the clock went back
	back.Said(Inside(HOUSE), 2, T0, 10.0f);
	CHECK(back.Judge(Unrun(Outside(0.0f), true), T0, 5.0f) == Do::kNothing);
}

TEST("npc place: one we run, one not in memory and a place this game lacks move nobody")
{
	Word word;
	word.Said(Inside(HOUSE), 2, T0, 10.0f);
	auto none = Seen(Outside(0.0f));
	none.ours.reset();
	CHECK(word.Judge(none, T0, 10.0f) == Do::kNothing);
	auto ours = Seen(Outside(0.0f));
	ours.owner = Owner::kUs;
	CHECK(word.Judge(ours, T0, 10.0f) == Do::kNothing);
	CHECK(!word.Open());
	Word lacks;
	lacks.Said({}, 2, T0, 10.0f);
	CHECK(!lacks.Open());
	CHECK(lacks.Judge(Seen(Outside(0.0f)), T0, 10.0f) == Do::kNothing);
}

TEST("npc place: a friend's own world keeps where the session first took its NPC from")
{
	Homes homes;
	homes.Moved(0x13482, Outside(5.0f), Inside(INN), true, false);
	homes.Moved(0x13482, Inside(INN), Inside(HOUSE), false, false);  // moved on, from where the session had it
	homes.Moved(0x13483, Outside(6.0f), Inside(INN), true, true);  // the host's world is the session's
	REQUIRE(homes.homes.size() == 1);
	CHECK((homes.homes.at(0x13482) == Home{ .at = Outside(5.0f), .last = Inside(HOUSE), .awake = true }));
	homes.Stands(0x13482, Inside(HOUSE, 300.0f));  // its runner's states walk ours about
	homes.Stands(0x13484, Inside(HOUSE));
	CHECK(homes.homes.at(0x13482).last == Inside(HOUSE, 300.0f));
	CHECK(homes.homes.size() == 1);
	for (std::uint32_t id = 1; homes.homes.size() < MOST_HOMES; ++id) {
		homes.Moved(id, Outside(1.0f), Inside(INN), true, false);
	}
	CHECK(!homes.Room(0xFFFFFF, false));  // not moved: it could not be put back
	CHECK(homes.Room(0x13482, false));
	CHECK(homes.Room(0xFFFFFF, true));
}

TEST("npc place: a moved NPC goes home once it can, and is forgotten only when it is home, dead, deleted or follows")
{
	const Home      home{ .at = Outside(0.0f), .last = Inside(HOUSE) };
	const HomeFacts out{ .now = Inside(HOUSE), .free = true };
	CHECK(Returns(home, out) == Return::kPut);
	const Home across{ .at = Outside(0.0f), .last = Outside(NEAR_ENOUGH) };  // fetched across the land
	CHECK(Returns(across, { .now = Outside(NEAR_ENOUGH), .free = true }) == Return::kForget);
	CHECK(Returns(across, { .now = Outside(NEAR_ENOUGH + 1.0f), .free = true }) == Return::kPut);

	// Its own world has moved it since: a prisoner the story freed is not put back into the cell.
	CHECK(Returns(home, { .now = Inside(INN), .free = true }) == Return::kForget);
	CHECK(Returns(home, { .now = Inside(HOUSE, NEAR_ENOUGH + 1.0f), .free = true }) == Return::kForget);
	CHECK(Returns(home, { .now = Inside(HOUSE, NEAR_ENOUGH), .free = true }) == Return::kPut);
	CHECK(Returns(home, { .now = Inside(INN) }) == Return::kForget);  // though something holds it

	auto scene = out;
	scene.directed = true;
	CHECK(Returns(home, scene) == Return::kWait);
	auto held = out;
	held.free = false;  // a talk, a fight, a mount, a kill move
	CHECK(Returns(home, held) == Return::kWait);
	CHECK(Returns(home, {}) == Return::kWait);  // out of memory with its cell

	auto dead = out;
	dead.gone = true;
	CHECK(Returns(home, dead) == Return::kForget);
	auto follows = out;
	follows.follows = true;
	CHECK(Returns(home, follows) == Return::kForget);
}

TEST("npc place: the homes come back from the co-save, one of a plugin that is gone left out, and a newer record is refused")
{
	auto                                                 at = Outside(-12.5f);
	const auto                                           in = Inside(HOUSE, 7.0f);
	at.heading = 1.5f;
	const std::map<std::uint32_t, Home>                  homes{ { 0x13482, { .at = at, .last = Inside(INN, 3.0f), .awake = false } }, { 0x01000800, { .at = at, .last = in } } };
	const auto                                           words = WriteHomes(homes);
	const auto                                           same = [](std::uint32_t a_id) { return a_id; };
	CHECK(ReadHomes(HOMES_VERSION, words, same) == homes);
	const auto without = ReadHomes(HOMES_VERSION, words, [](std::uint32_t a_id) { return (a_id >> 24) == 1 ? 0u : a_id; });
	REQUIRE(without);
	CHECK(without->size() == 1);
	CHECK(without->contains(0x13482));
	const auto noCell = ReadHomes(HOMES_VERSION, words, [](std::uint32_t a_id) { return a_id == HOUSE ? 0u : a_id; });
	REQUIRE(noCell);
	CHECK(!noCell->contains(0x01000800));  // its place is gone
	CHECK(!ReadHomes(HOMES_VERSION + 1, words, same));
	CHECK(!ReadHomes(HOMES_VERSION, std::span{ words }.first(words.size() - 1), same));
	CHECK(!ReadHomes(HOMES_VERSION, std::span<const std::uint32_t>{}, same));
}

TEST("npc place: a stage made here that moves ours ends its last runner's word, its own day does not")
{
	const std::optional stage{ T0 + 60s };
	const auto          left = [] {  // its runner let go of it in the house a minute ago; ours is at the forge
		Word word;
		word.Said(Inside(HOUSE), 2, T0, 10.0f);
		word.StoryMoved(Owner::kNobody, Outside(0.0f), std::nullopt, T0 + 59s);
		return word;
	};
	auto word = left();
	CHECK(!word.StoryMoved(Owner::kNobody, Outside(10.0f), stage, T0 + 61s));  // a few steps
	CHECK(word.StoryMoved(Owner::kNobody, Inside(INN), stage, T0 + 62s));
	CHECK(!word.Open());
	CHECK(word.Judge(Unrun(Inside(INN), true), T0 + 62s, 10.0f) == Do::kNothing);  // the story's place stands

	word = left();
	CHECK(!word.StoryMoved(Owner::kNobody, Inside(INN), std::nullopt, T0 + 61s));  // by its own day
	CHECK(word.Judge(Unrun(Inside(INN), true), T0 + 61s, 10.0f) == Do::kFollow);
	word = left();
	CHECK(!word.StoryMoved(Owner::kNobody, Inside(INN), stage, T0 + 60s + STAGE_MOVES + 1s));  // long after the stage
	word = left();
	CHECK(!word.StoryMoved(Owner::kOther, Inside(INN), stage, T0 + 61s));  // run elsewhere: its runner's word is new
	word = left();
	word.Followed(T0 + 60s);  // our own move is not the story's
	CHECK(!word.StoryMoved(Owner::kNobody, Inside(HOUSE), stage, T0 + 61s));
	CHECK(!word.StoryMoved(Owner::kNobody, std::nullopt, stage, T0 + 61s));  // out of memory for a while
	CHECK(word.Open());
}

TEST("npc place: the host's ask leaves a guard who is after its runner's player, or in a scene there, with its runner")
{
	constexpr Protocol::NpcKey GUARD{ 0x13490, 0 };
	const auto                 ask = Protocol::NpcClaim{ GUARD, NpcRules::WhyOf(NpcRules::Decide({ .owner = NpcRules::Owner::kOther, .ours = 100.0f, .sent = true }, T0 + 1min)) };
	for (const auto why : { Protocol::ClaimWhy::kCrime, Protocol::ClaimWhy::kScene, Protocol::ClaimWhy::kHave }) {
		NpcBook::Book book;
		REQUIRE(book.Claim(2, { GUARD, Protocol::ClaimWhy::kHave }, T0) == NpcBook::Outcome::kGranted);
		book.Claim(2, { GUARD, why }, T0 + 58s);
		CHECK(book.Claim(1, ask, T0 + 1min) == (why == Protocol::ClaimWhy::kHave ? NpcBook::Outcome::kGranted : NpcBook::Outcome::kRefused));
	}
}
