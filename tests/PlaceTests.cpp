#include "Test.h"

#include "NpcBook.h"
#include "game/PlaceRules.h"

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
	word.Said(Outside(100.0f), T0, 10.0f);
	CHECK(word.Judge(Seen(Outside(100.0f)), T0, 10.0f) == Do::kNothing);  // in one space: its states move it
	word.Said(Inside(HOUSE), T0 + 1s, 10.0f);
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
	word.Said(Inside(HOUSE), T0, 10.0f);
	REQUIRE(word.Judge(Seen(Outside(0.0f)), T0, 10.0f) == Do::kFollow);
	word.Followed(T0);
	word.Said(Inside(HOUSE), T0 + 1s, 10.0f);
	CHECK(word.Judge(Seen(Outside(0.0f)), T0 + 1s, 10.0f) == Do::kNothing);
	word.Said(Inside(HOUSE), T0 + 2s, 10.0f);
	CHECK(word.Judge(Seen(Outside(0.0f)), T0 + FOLLOW_EVERY, 10.0f) == Do::kFollow);
}

TEST("npc place: a runner not heard of for a while moves nobody")
{
	Word word;
	word.Said(Inside(HOUSE), T0, 10.0f);
	CHECK(word.Judge(Seen(Outside(0.0f)), T0 + 6s, 10.0f) == Do::kNothing);
	CHECK(word.Judge(Seen(Outside(0.0f)), T0 + 4s, 10.0f) == Do::kFollow);
}

TEST("npc place: one the host's quest sent elsewhere is asked for by the host, not fetched back")
{
	auto facts = Seen(Inside(HOUSE));
	facts.host = true;
	facts.sent = true;
	Word word;
	word.Said(Outside(0.0f), T0, 10.0f);
	CHECK(word.Judge(facts, T0, 10.0f) == Do::kAsk);  // the two never had it in one place
	auto joiner = facts;
	joiner.host = false;
	CHECK(word.Judge(joiner, T0, 10.0f) == Do::kFollow);
	auto idle = facts;
	idle.sent = false;  // at home by its day alone
	CHECK(word.Judge(idle, T0, 10.0f) == Do::kFollow);

	// Both had it outside, then the host's went in: asked for. Both had it inside, then its runner's went out: followed.
	Word went;
	went.Said(Outside(0.0f), T0, 10.0f);
	REQUIRE(went.Judge(Seen(Outside(0.0f)), T0, 10.0f) == Do::kNothing);
	CHECK(went.Judge(facts, T0, 10.0f) == Do::kAsk);
	Word left;
	left.Said(Inside(HOUSE), T0, 10.0f);
	REQUIRE(left.Judge(Seen(Inside(HOUSE)), T0, 10.0f) == Do::kNothing);
	left.Said(Outside(0.0f), T0 + 1s, 10.0f);
	CHECK(left.Judge(facts, T0 + 1s, 10.0f) == Do::kFollow);
}

TEST("npc place: the next runner takes it up where the last one had it, once")
{
	Word word;
	word.Said(Inside(HOUSE), T0, 10.0f);
	CHECK(word.Judge(Unrun(Outside(0.0f), true), T0 + 1min, 10.3f) == Do::kFollow);  // seen here, elsewhere than its last runner had it
	word.Followed(T0 + 1min);
	CHECK(word.Judge(Unrun(Inside(HOUSE), false), T0 + 1min, 10.3f) == Do::kNothing);
	CHECK(!word.Open());
	CHECK(word.Judge(Unrun(Outside(0.0f), true), T0 + 2min, 10.6f) == Do::kNothing);  // out again by its own day: nobody runs it, so that counts
}

TEST("npc place: ours at home is fetched to a last place our player is at, not to a far one")
{
	Word word;
	word.Said(Inside(HOUSE), T0, 10.0f);
	CHECK(word.Judge(Unrun(Inside(INN), false), T0, 10.0f) == Do::kNothing);
	CHECK(word.Judge(Unrun(Inside(INN), false, FETCH_WITHIN + 1.0f), T0, 10.0f) == Do::kNothing);
	CHECK(word.Judge(Unrun(Inside(INN), false, 400.0f), T0, 10.0f) == Do::kFollow);
	auto dead = Unrun(Inside(INN), false, 400.0f);
	dead.free = false;
	CHECK(word.Judge(dead, T0, 10.0f) == Do::kNothing);
	auto sent = Unrun(Inside(INN), false, 400.0f);
	sent.host = sent.sent = true;
	CHECK(word.Judge(sent, T0, 10.0f) == Do::kNothing);  // the host's quest has it there
}

TEST("npc place: a few steps off is the same place, across the village is not")
{
	Word steps;
	steps.Said(Outside(0.0f), T0, 10.0f);
	CHECK(steps.Judge(Unrun(Outside(NEAR_ENOUGH), true), T0, 10.0f) == Do::kNothing);
	CHECK(!steps.Open());
	Word across;
	across.Said(Outside(0.0f), T0, 10.0f);
	CHECK(across.Judge(Unrun(Outside(NEAR_ENOUGH + 1.0f), true), T0, 10.0f) == Do::kFollow);
}

TEST("npc place: an hour of the game later its day has gone on, and the last place says nothing")
{
	Word word;
	word.Said(Inside(HOUSE), T0, 10.0f);
	CHECK(word.Judge(Unrun(Outside(0.0f), true), T0, 10.0f + WORD_HOURS) == Do::kFollow);
	CHECK(word.Judge(Unrun(Outside(0.0f), true), T0, 10.1f + WORD_HOURS) == Do::kNothing);
	CHECK(!word.Open());
	Word back;  // a save from before was loaded: the clock went back
	back.Said(Inside(HOUSE), T0, 10.0f);
	CHECK(back.Judge(Unrun(Outside(0.0f), true), T0, 5.0f) == Do::kNothing);
}

TEST("npc place: one we run, one not in memory and a place this game lacks move nobody")
{
	Word word;
	word.Said(Inside(HOUSE), T0, 10.0f);
	auto none = Seen(Outside(0.0f));
	none.ours.reset();
	CHECK(word.Judge(none, T0, 10.0f) == Do::kNothing);
	auto ours = Seen(Outside(0.0f));
	ours.owner = Owner::kUs;
	CHECK(word.Judge(ours, T0, 10.0f) == Do::kNothing);
	CHECK(!word.Open());
	Word lacks;
	lacks.Said({}, T0, 10.0f);
	CHECK(!lacks.Open());
	CHECK(lacks.Judge(Seen(Outside(0.0f)), T0, 10.0f) == Do::kNothing);
}
