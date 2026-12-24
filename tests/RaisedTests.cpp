#include "Test.h"

#include "FormTranslate.h"
#include "NpcUps.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "../bot/Script.h"
#include "game/CopyHealth.h"
#include "game/RaisedRules.h"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

// Raised dead (docs/DESIGN.md, "Raised dead"): the word, whose a body is that two raise, what of it goes where while it is
// up, its fall, and when a game says that one of its own is up or fell.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using What = Protocol::UpWhat;
	using Why = Protocol::ClaimWhy;
	using Protocol::NpcUp;

	constexpr Protocol::NpcKey BANDIT{ 0x00012345, 0 };
	constexpr Protocol::NpcKey WOLF_OF_1{ 0xFF000801, 1 };

	void Join(Fixture& a_f, PeerId a_peer, bool a_reads = true)
	{
		REQUIRE(a_f.Join(a_peer, Fixture::MakeHello("Player " + std::to_string(a_peer))));
		if (a_reads) {
			a_f.fake->Deliver(a_peer, Protocol::Encode(NpcUp{}));
		}
	}

	void Quiet(Fixture& a_f, std::initializer_list<PeerId> a_peers)
	{
		REQUIRE(a_f.fake->Settle());
		for (const auto peer : a_peers) {
			(void)a_f.fake->Take(peer);
		}
	}

	void Say(Fixture& a_f, PeerId a_peer, What a_what, float a_share = 1.0f, Protocol::NpcKey a_key = BANDIT)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(NpcUp{ .key = a_key, .what = a_what, .share = a_share }));
	}

	void Claim(Fixture& a_f, PeerId a_peer, Why a_why, Protocol::NpcKey a_key = BANDIT)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { a_key, a_why } } }));
	}

	void Die(Fixture& a_f, PeerId a_peer)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { BANDIT, 0 } } }));
	}

	// All that came to one player since the last look.
	struct Got
	{
		std::vector<NpcUp>              ups;
		std::vector<Protocol::NpcOwner> owners;
		std::size_t                     states = 0;
		std::size_t                     hits = 0;
		std::size_t                     deaths = 0;
		std::size_t                     healths = 0;
	};

	Got Take(Fixture& a_f, PeerId a_peer)
	{
		REQUIRE(a_f.fake->Settle());
		Got got;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			switch (Protocol::PeekType(sent.data).value_or(MT::kHello)) {
			case MT::kNpcUp:
				{
					const auto msg = Protocol::DecodeNpcUp(sent.data);
					REQUIRE(msg);
					CHECK(sent.reliable);
					got.ups.push_back(*msg);
				}
				break;
			case MT::kNpcOwners:
				{
					const auto msg = Protocol::DecodeNpcOwners(sent.data);
					REQUIRE(msg);
					got.owners.insert(got.owners.end(), msg->owners.begin(), msg->owners.end());
				}
				break;
			case MT::kNpcStates:
				{
					const auto msg = Protocol::DecodeNpcStates(sent.data);
					REQUIRE(msg);
					got.states += msg->npcs.size();
				}
				break;
			case MT::kNpcHits:
				++got.hits;
				break;
			case MT::kNpcDeaths:
				++got.deaths;
				break;
			case MT::kNpcHealths:
				++got.healths;
				break;
			default:
				break;
			}
		}
		return got;
	}

	// Player 1 and 2 (3) in, the bandit run by 1 and dead.
	void DeadBandit(Fixture& a_f)
	{
		Join(a_f, 1);
		Join(a_f, 2);
		Claim(a_f, 1, Why::kHave);
		Die(a_f, 1);
		Quiet(a_f, { 1, 2 });
	}
}

static_assert(static_cast<int>(MT::kNpcUp) == 208);

TEST("raised dead: the word goes and comes, and a wrong one is not read")
{
	const NpcUp up{ 2, BANDIT, What::kUp, 0.25f, Protocol::UpEnd::kFell };
	CHECK(Protocol::DecodeNpcUp(Protocol::Encode(up)) == up);
	const NpcUp down{ 2, WOLF_OF_1, What::kDown, 1.0f, Protocol::UpEnd::kLeft };
	CHECK(Protocol::DecodeNpcUp(Protocol::Encode(down)) == down);
	CHECK(Protocol::DecodeNpcUp(Protocol::Encode(NpcUp{})) == NpcUp{});
	for (const float share : { 0.0f, -0.5f, 1.01f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
		CHECK(!Protocol::DecodeNpcUp(Protocol::Encode(NpcUp{ .key = BANDIT, .what = What::kUp, .share = share })));
	}
	CHECK(!Protocol::DecodeNpcUp(Protocol::Encode(NpcUp{ .what = What::kUp })));                    // of no NPC
	CHECK(!Protocol::DecodeNpcUp(Protocol::Encode(NpcUp{ .key = BANDIT, .what = What::kReads })));  // it is of none
	CHECK(!Protocol::DecodeNpcUp(Protocol::Encode(NpcUp{ .key = BANDIT, .what = static_cast<What>(5) })));
	CHECK(!Protocol::DecodeNpcUp(Protocol::Encode(NpcUp{ .key = BANDIT, .what = What::kDown, .end = static_cast<Protocol::UpEnd>(2) })));
	auto cut = Protocol::Encode(up);
	cut.pop_back();
	CHECK(!Protocol::DecodeNpcUp(cut));
	CHECK(FormTranslate::CarriesForms(MT::kNpcUp));
}

TEST("raised book: the first to raise a body has it till it falls; then anyone may, its last caster too")
{
	NpcUps::Book book;
	using Took = NpcUps::Took;
	const NpcUp up{ .key = BANDIT, .what = What::kUp, .share = 0.5f };
	CHECK(book.Up(1, up, 2, true) == Took::kUp);  // dead in the session: whoever ran it
	CHECK(book.Up(2, up, 1, true) == Took::kTaken);
	CHECK(book.Whose(BANDIT) == 1u);
	CHECK(!book.Down(2, BANDIT));  // the other's fall is not its fall
	CHECK(book.Up(1, up, 1, true) == Took::kHealth);
	CHECK(book.Down(1, BANDIT));
	CHECK(!book.Down(1, BANDIT));
	CHECK(book.Up(1, up, 1, true) == Took::kUp);
	CHECK(book.Down(1, BANDIT));
	CHECK(book.Up(2, up, 1, true) == Took::kUp);
	CHECK(book.Whose(BANDIT) == 2u);
	CHECK(book.Left(1).empty());
	CHECK(book.Left(2) == std::vector{ BANDIT });
	CHECK(book.Size() == 0u);
}

TEST("raised book: one that lives in another game is not taken for a zombie, nor another game's spawn, and the book has its most")
{
	NpcUps::Book book;
	using Took = NpcUps::Took;
	CHECK(book.Up(1, { .key = BANDIT, .what = What::kUp }, 2, false) == Took::kLives);
	CHECK(book.Up(1, { .key = BANDIT, .what = What::kUp }, 0, false) == Took::kUp);  // nobody has it alive
	CHECK(book.Up(2, { .key = WOLF_OF_1, .what = What::kUp }, 1, true) == Took::kRefused);
	CHECK(book.Up(1, { .key = WOLF_OF_1, .what = What::kUp }, 1, true) == Took::kUp);
	for (std::uint32_t i = 0; book.Size() < NpcUps::Book::MOST; ++i) {
		REQUIRE(book.Up(1, { .key = { 0x100000 + i, 0 }, .what = What::kUp }, 0, true) == Took::kUp);
	}
	CHECK(book.Up(1, { .key = { 0x200000, 0 }, .what = What::kUp }, 0, true) == Took::kRefused);
	book.Gone(WOLF_OF_1);
	CHECK(!book.Has(WOLF_OF_1));
}

TEST("raised dead: two raise the same body at the same moment: the first has it, the other hears whose it is, and its fall there ends nothing")
{
	Fixture f;
	DeadBandit(f);
	Say(f, 2, What::kUp, 0.75f);
	Say(f, 1, What::kUp);
	auto one = Take(f, 1);
	auto two = Take(f, 2);
	REQUIRE(one.ups.size() == 2);
	CHECK((one.ups[0] == NpcUp{ 2, BANDIT, What::kUp, 0.75f }));
	CHECK(one.ups[1].what == What::kTaken);
	CHECK(one.ups[1].player == 2u);
	CHECK(two.ups.empty());
	REQUIRE(one.owners.size() == 1);  // and it passed to its caster's game
	CHECK(one.owners[0].owner == 2u);
	Say(f, 1, What::kDown);
	CHECK(Take(f, 2).ups.empty());
	// It fell: now the other may.
	Say(f, 2, What::kDown);
	Say(f, 1, What::kUp);
	one = Take(f, 1);
	two = Take(f, 2);
	REQUIRE(one.ups.size() == 1);
	CHECK(one.ups[0].what == What::kDown);
	REQUIRE(two.ups.size() == 1);
	CHECK((two.ups[0] == NpcUp{ 1, BANDIT, What::kUp, 1.0f }));
	// And its last caster again.
	Say(f, 1, What::kDown);
	Say(f, 1, What::kUp);
	two = Take(f, 2);
	REQUIRE(two.ups.size() == 2);
	CHECK(two.ups[0].what == What::kDown);
	CHECK(two.ups[1].what == What::kUp);
}

TEST("raised dead: while it is up its caster's game keeps it, blows reach that game, and its second fall is no death")
{
	Fixture f;
	DeadBandit(f);
	Say(f, 2, What::kUp);
	Quiet(f, { 1, 2 });
	Claim(f, 1, Why::kFight);
	Claim(f, 2, Why::kRelease);  // through a door with it: still theirs
	auto one = Take(f, 1);
	REQUIRE(one.owners.size() == 1);
	CHECK(one.owners[0].owner == 2u);
	CHECK(Take(f, 2).owners.empty());

	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcHits{ .hits = { { BANDIT, 1, 0.25f } } }));
	CHECK(Take(f, 2).hits == 1u);
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcHealths{ .npcs = { { BANDIT, 0.5f } } }));
	Die(f, 2);
	one = Take(f, 1);
	CHECK(one.healths == 0u);  // never said alive
	CHECK(one.deaths == 0u);   // it died once

	Say(f, 2, What::kDown);
	one = Take(f, 1);
	REQUIRE(one.ups.size() == 1);
	CHECK(one.owners.empty());  // dead in the session: as any body's
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcHits{ .hits = { { BANDIT, 2, 0.25f } } }));
	CHECK(Take(f, 2).hits == 0u);
}

TEST("raised dead: a game that does not read of them gets no states of one, and the states of the others")
{
	Fixture f;
	DeadBandit(f);
	Join(f, 3, false);
	Claim(f, 2, Why::kHave, { 0x00054321, 0 });
	Say(f, 2, What::kUp);
	Quiet(f, { 1, 2, 3 });
	Protocol::NpcStates states;
	states.npcs.push_back({ .key = BANDIT, .base = 0x1 });
	f.fake->Deliver(2, Protocol::Encode(states));
	CHECK(Take(f, 1).states == 1u);
	CHECK(Take(f, 3).states == 0u);
	states.npcs.push_back({ .key = { 0x00054321, 0 }, .base = 0x1 });
	f.fake->Deliver(2, Protocol::Encode(states));
	CHECK(Take(f, 1).states == 2u);
	CHECK(Take(f, 3).states == 1u);
}

TEST("raised dead: one that comes later hears the server pass them on, and who is up")
{
	Fixture f;
	DeadBandit(f);
	Say(f, 2, What::kUp, 0.5f);
	Quiet(f, { 1, 2 });
	Join(f, 3);
	const auto three = Take(f, 3);
	REQUIRE(three.ups.size() == 2);
	CHECK(three.ups[0].what == What::kReads);
	CHECK((three.ups[1] == NpcUp{ 2, BANDIT, What::kUp, 0.5f }));
}

TEST("raised dead: its caster leaves and it falls for the others, before it is nobody's")
{
	Fixture f;
	DeadBandit(f);
	Say(f, 2, What::kUp);
	Quiet(f, { 1, 2 });
	f.fake->Drop(2);
	const auto one = Take(f, 1);
	REQUIRE(one.ups.size() == 1);
	CHECK(one.ups[0].what == What::kDown);
	CHECK(one.ups[0].end == Protocol::UpEnd::kLeft);
	Say(f, 1, What::kUp);
	CHECK(Take(f, 1).ups.empty());  // theirs to raise now: nobody has it
}

TEST("raised dead: one alive in another game stays the caster's alone; one only dead in the caster's world is anybody's again as it falls")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Claim(f, 1, Why::kHave);
	Quiet(f, { 1, 2 });
	Say(f, 2, What::kUp);
	auto two = Take(f, 2);
	REQUIRE(two.ups.size() == 1);
	CHECK(two.ups[0].what == What::kLives);
	auto one = Take(f, 1);
	CHECK(one.ups.empty());
	CHECK(one.owners.empty());

	Claim(f, 1, Why::kRelease);
	Quiet(f, { 1, 2 });
	Say(f, 2, What::kUp);
	Say(f, 2, What::kDown);
	one = Take(f, 1);
	CHECK(one.ups.size() == 2u);
	REQUIRE(one.owners.size() == 2);
	CHECK(one.owners[0].owner == 2u);
	CHECK(one.owners[1].owner == 0u);
}

TEST("raised rules: ours fell when it lies; not on its way through a door, and it did once its effect or its reference is gone")
{
	using namespace RaisedRules;
	const auto t = Clock::time_point{} + 1000s;
	Ours       one;
	CHECK(!one.Fell({ .there = true, .life = LIFE_RAISED, .has3D = true, .effect = true }, t));
	CHECK(one.Fell({ .there = true, .life = LIFE_DEAD, .has3D = true, .effect = true }, t + 1s));  // here all along: killed
	Ours door;
	CHECK(!door.Fell({ .there = true, .life = LIFE_RAISED, .has3D = false, .effect = true }, t));
	CHECK(!door.Fell({ .there = true, .life = LIFE_DEAD, .has3D = true, .effect = true }, t + 2s));  // lies as it loads
	CHECK(!door.Fell({ .there = true, .life = LIFE_RAISED, .has3D = true, .effect = true }, t + 4s));
	CHECK(door.Fell({ .there = true, .life = LIFE_DEAD, .has3D = true, .effect = true }, t + 4s + LIES_ON_THE_WAY));
	Ours ended;
	CHECK(!ended.Fell({ .there = true, .life = LIFE_RAISED, .has3D = false }, t));
	CHECK(ended.Fell({ .there = true, .life = LIFE_DEAD, .has3D = false, .effect = false }, t + 1s));
	Ours gone;
	CHECK(gone.Fell({}, t));
}

TEST("raised rules: a second fall is no death, our own living NPC never becomes one, and which body stays dead")
{
	using namespace RaisedRules;
	CHECK(SaysDeath(false, false));
	CHECK(!SaysDeath(true, false));
	CHECK(!SaysDeath(false, true));
	CHECK(StandsAsRaised(LIFE_ALIVE, true, false));
	CHECK(StandsAsRaised(LIFE_ALIVE, false, true));
	CHECK(!StandsAsRaised(LIFE_ALIVE, false, false));
	CHECK(!StandsAsRaised(LIFE_DEAD, true, true));
	CHECK(!StandsAsRaised(LIFE_RAISED, false, true));
	CHECK(LiesUnseen(false, true, GONE_AFTER));
	CHECK(!LiesUnseen(false, true, GONE_AFTER - 1ms));
	CHECK(!LiesUnseen(true, true, 60s));  // a placed copy goes with its states
	CHECK(!LiesUnseen(false, false, 60s));
	CHECK(StaysDead(true, false, false));
	CHECK(StaysDead(false, true, false));
	CHECK(StaysDead(false, false, true));
	CHECK(!StaysDead(false, false, false));
}

TEST("raised rules: its death is told once, nobody raises what our player looks into, and one that stays ours is nobody's copy")
{
	using namespace RaisedRules;
	CHECK(DeathTold(true, false));
	CHECK(!DeathTold(false, false));  // never told: its first word is still to come
	CHECK(DeathTold(false, true));    // a copy placed for it: it died in its own game's world
	CHECK(MayRise(false));
	CHECK(!MayRise(true));
	CHECK(OthersCopy(true, false, false));
	CHECK(OthersCopy(false, true, false));
	CHECK(!OthersCopy(false, false, false));
	CHECK(!OthersCopy(true, false, true));  // our own living NPC, or our own zombie: it can die here
	CHECK(!OthersCopy(true, true, true));
	// Our kill move on a friend's zombie: its caster's game kills it, not ours.
	CHECK(!CopyHealth::DiesHere(false, true, false, true));
	CHECK(!CopyHealth::DiesHere(false, true, true, true));
	CHECK(CopyHealth::DiesHere(false, true, false, false));
	CHECK(CopyHealth::DiesHere(true, false, false, true));
}

TEST("bot flags: --do takes a body raised, its health, and its fall")
{
	std::vector<BotScript::Action> a;
	using R = BotScript::FlagResult;
	using V = BotScript::Verb;
	CHECK(BotScript::FromFlag("--do", "2:raise:13486;3:raise:13486:0.5;4:fell:13486", a) == R::kAdded);
	REQUIRE(a.size() == 3);
	CHECK(a[0].verb == V::kRaise);
	CHECK(a[0].ref == 0x13486);
	CHECK(a[0].value == 1.0f);
	CHECK(a[1].value == 0.5f);
	CHECK(a[2].verb == V::kFell);
	CHECK(BotScript::FromFlag("--do", "1:raise", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:raise:13486:0", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:raise:13486:1.5", a) == R::kBad);
	CHECK(BotScript::FromFlag("--do", "1:fell:13486:1", a) == R::kBad);
}
