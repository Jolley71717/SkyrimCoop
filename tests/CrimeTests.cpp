#include "Test.h"

#include "FormIds.h"
#include "FormTranslate.h"
#include "NpcBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/CrimeRules.h"
#include "game/DamageRules.h"
#include "game/LootRules.h"
#include "game/NpcRules.h"
#include "game/PeaceRules.h"

#include "../bot/Script.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

// Crime and bounty in a session (docs/DESIGN.md, "Crime and bounty"): whom our player's crimes concern and which game runs
// them, who is angry with our player alone, what the others are told, and stolen goods staying stolen through a container.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using News = Protocol::CrimeNews;
	using LootEntry = Protocol::LootEntry;
	using Steady = std::chrono::steady_clock;

	constexpr std::uint32_t ORGNAR = 0x00013486;
	constexpr std::uint32_t WHITERUN = 0x000267EA;
	constexpr std::uint32_t REACH = 0x0002816C;
	constexpr std::uint32_t INN = 0x00035D44;
	const Protocol::NpcKey  WITNESS{ ORGNAR, 0 };
}

// ---- the messages ----

TEST("crime protocol: news reads back as written, both ways round, and nonsense is refused")
{
	static_assert(Protocol::VERSION >= 49);
	static_assert(static_cast<std::uint8_t>(MT::kCrimeNews) == 170);
	static_assert(static_cast<std::uint8_t>(MT::kRemoteCrimeNews) == 171);
	for (const auto& msg : { News{ 0, News::kBounty, WHITERUN, 40 }, News{ 2, News::kCleared, WHITERUN, 0 }, News{ 2, News::kJailed, 0, 0 } }) {
		CHECK(Protocol::DecodeCrimeNews(Protocol::Encode(msg)) == msg);
		const auto remote = Protocol::Encode(msg, MT::kRemoteCrimeNews);
		CHECK(Protocol::PeekType(remote) == MT::kRemoteCrimeNews);
		CHECK(Protocol::DecodeCrimeNews(remote) == msg);
	}
	CHECK(!Protocol::DecodeCrimeNews(Protocol::Encode(News{ 0, News::kBounty, WHITERUN, 0 })));   // a bounty of nothing
	CHECK(!Protocol::DecodeCrimeNews(Protocol::Encode(News{ 0, News::kCleared, WHITERUN, 5 })));  // cleared, and gold
	CHECK(!Protocol::DecodeCrimeNews(Protocol::Encode(News{ 0, News::KIND_COUNT, WHITERUN, 0 })));
	auto cut = Protocol::Encode(News{ 0, News::kBounty, WHITERUN, 40 });
	cut.pop_back();
	CHECK(!Protocol::DecodeCrimeNews(cut));
	auto more = Protocol::Encode(News{ 0, News::kBounty, WHITERUN, 40 });
	more.push_back(0);
	CHECK(!Protocol::DecodeCrimeNews(more));
}

TEST("crime protocol: a claim for a crime, and whom a move's items were stolen from, read back as written")
{
	const Protocol::NpcClaims claims{ .claims = { { WITNESS, Why::kCrime } } };
	CHECK(Protocol::DecodeNpcClaims(Protocol::Encode(claims)) == claims);

	const Protocol::LootBatch batch{ 0, { { .tag = 1, .holderId = 0x1A332, .itemId = 0x1397E, .count = 3, .stolenFrom = INN, .kind = LootEntry::kPut } } };
	const auto                back = Protocol::DecodeLootBatch(Protocol::Encode(batch));
	REQUIRE(back);
	CHECK(back->entries == batch.entries);
}

TEST("crime form translate: a hold and an owner are named as each game's own; one a game lacks leaves the news and the item")
{
	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "B.esp" };
	const std::vector<std::string> guest{ "Skyrim.esm", "B.esp" };
	const auto                     hostNames = Protocol::ComparedLoadOrder(host, {});
	const auto                     guestNames = Protocol::ComparedLoadOrder(guest, {});
	auto                           session = decltype(hostNames){};
	FormIds::Extend(session, hostNames);
	FormIds::Extend(session, guestNames);
	const FormIds::Mapper hostEdge(hostNames, session);
	const FormIds::Mapper guestEdge(guestNames, session);
	const auto            toGuest = [&](const std::vector<std::uint8_t>& a_packet) {
        auto       out = FormTranslate::Translate(hostEdge, FormTranslate::Way::kToSession, a_packet);
        const auto wire = out.kind == FormTranslate::Result::Kind::kChanged ? out.packet : a_packet;
        auto       in = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, wire);
        return in.kind == FormTranslate::Result::Kind::kChanged ? in.packet : wire;
	};
	CHECK(FormTranslate::CarriesForms(MT::kCrimeNews));
	CHECK(FormTranslate::CarriesForms(MT::kRemoteCrimeNews));

	auto news = Protocol::DecodeCrimeNews(toGuest(Protocol::Encode(News{ 1, News::kBounty, 0x02000ABC, 40 }, MT::kRemoteCrimeNews)));
	REQUIRE(news);
	CHECK((*news == News{ 1, News::kBounty, 0x01000ABC, 40 }));  // B.esp's hold, as the guest numbers it
	news = Protocol::DecodeCrimeNews(toGuest(Protocol::Encode(News{ 1, News::kBounty, 0x01000ABC, 40 }, MT::kRemoteCrimeNews)));
	REQUIRE(news);
	CHECK((*news == News{ 1, News::kBounty, 0, 40 }));  // A.esp's: the guest lacks it

	const auto loot = [&](std::uint32_t a_from) {
		const Protocol::LootBatch batch{ 0, { { .number = 1, .playerId = 1, .tag = 1, .holderId = 0x1A332, .itemId = 0x1397E, .count = 1, .stolenFrom = a_from, .kind = LootEntry::kPut } } };
		return Protocol::DecodeLootBatch(toGuest(Protocol::Encode(batch, MT::kRemoteLoot)));
	};
	auto moves = loot(0x02000ABC);
	REQUIRE(moves && moves->entries.size() == 1);
	CHECK(moves->entries[0].stolenFrom == 0x01000ABCu);
	// Never lost for its mark: the item of someone the guest lacks still comes.
	moves = loot(0x01000ABC);
	REQUIRE(moves && moves->entries.size() == 1);
	CHECK(moves->entries[0].stolenFrom == 0u);
	CHECK(moves->entries[0].itemId == 0x1397Eu);
}

// ---- the server ----

TEST("crime server: news goes to the others with the sender named, never back to the sender, and a flood is cut")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	const auto heard = [&](PeerId a_peer) {
		std::vector<News> out;
		for (auto& sent : f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kRemoteCrimeNews) {
				CHECK(sent.reliable);
				if (const auto msg = Protocol::DecodeCrimeNews(sent.data)) {
					out.push_back(*msg);
				}
			}
		}
		return out;
	};
	f.fake->Deliver(2, Protocol::Encode(News{ 99, News::kBounty, WHITERUN, 40 }));
	REQUIRE(f.fake->Settle());
	const auto got = heard(1);
	REQUIRE(got.size() == 1u);
	CHECK((got[0] == News{ 2, News::kBounty, WHITERUN, 40 }));  // not the player it said it was
	CHECK(heard(2).empty());

	for (int i = 0; i < 100; ++i) {
		f.fake->Deliver(2, Protocol::Encode(News{ 0, News::kJailed, WHITERUN, 0 }));
	}
	REQUIRE(f.fake->Settle());
	const auto flood = heard(1).size();
	CHECK(flood >= 1u);
	CHECK(flood <= 12u);
}

TEST("crime npc book: a witness goes to the doer's game at once, but not out of its runner's fight, following or own crime")
{
	const auto t = Steady::now();
	{
		// The friend's by nearness for a while: the doer's game gets it, though its player is no nearer.
		NpcBook::Book book;
		REQUIRE(book.Claim(1, { WITNESS, Why::kHave }, t) == NpcBook::Outcome::kGranted);
		CHECK(book.Claim(2, { WITNESS, Why::kHave }, t + 10s) == NpcBook::Outcome::kRefused);
		CHECK(book.Claim(2, { WITNESS, Why::kCrime }, t + 10s) == NpcBook::Outcome::kGranted);
		CHECK(book.Owner(WITNESS) == 2u);
		// After player 2 still (said every FIGHT_EVERY): a second wanted player waits, and gets it once that is over.
		CHECK(book.Claim(2, { WITNESS, Why::kCrime }, t + 20s) == NpcBook::Outcome::kKept);
		CHECK(book.Claim(1, { WITNESS, Why::kCrime }, t + 21s) == NpcBook::Outcome::kRefused);
		CHECK(book.Claim(1, { WITNESS, Why::kCrime }, t + 26s) == NpcBook::Outcome::kGranted);
		// Another player's fight takes it out of a crime.
		CHECK(book.Claim(1, { WITNESS, Why::kCrime }, t + 35s) == NpcBook::Outcome::kKept);
		CHECK(book.Claim(2, { WITNESS, Why::kFight }, t + 36s) == NpcBook::Outcome::kGranted);
	}
	{
		NpcBook::Book book;
		REQUIRE(book.Claim(1, { WITNESS, Why::kFight }, t) == NpcBook::Outcome::kGranted);
		CHECK(book.Claim(1, { WITNESS, Why::kFight }, t + 10s) == NpcBook::Outcome::kKept);
		CHECK(book.Claim(2, { WITNESS, Why::kCrime }, t + 12s) == NpcBook::Outcome::kRefused);
		CHECK(book.Claim(2, { WITNESS, Why::kCrime }, t + 16s) == NpcBook::Outcome::kGranted);  // the fight is over
	}
	{
		NpcBook::Book book;
		REQUIRE(book.Claim(1, { WITNESS, Why::kFollower }, t) == NpcBook::Outcome::kGranted);
		CHECK(book.Claim(2, { WITNESS, Why::kCrime }, t + 10s) == NpcBook::Outcome::kRefused);
	}
}

TEST("crime npc book: a guard in a scene of its runner's stays there while the scene lasts, but for another player's fight")
{
	const auto    t = Steady::now();
	NpcBook::Book book;
	REQUIRE(book.Claim(1, { WITNESS, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(1, { WITNESS, Why::kScene }, t + 10s) == NpcBook::Outcome::kKept);
	CHECK(book.Claim(2, { WITNESS, Why::kCrime }, t + 12s) == NpcBook::Outcome::kRefused);
	CHECK(book.Claim(2, { WITNESS, Why::kCrime }, t + 16s) == NpcBook::Outcome::kGranted);  // the scene is over
	CHECK(book.Claim(1, { WITNESS, Why::kScene }, t + 30s) == NpcBook::Outcome::kRefused);  // it takes nothing from anyone

	NpcBook::Book fought;
	REQUIRE(fought.Claim(1, { WITNESS, Why::kScene }, t) == NpcBook::Outcome::kGranted);  // nobody's before
	CHECK(fought.Claim(1, { WITNESS, Why::kScene }, t + 10s) == NpcBook::Outcome::kKept);
	CHECK(fought.Claim(2, { WITNESS, Why::kFight }, t + 11s) == NpcBook::Outcome::kGranted);
}

// ---- which game runs them ----

TEST("crime npc rules: one our player's crime concerns is asked for, kept however far, and weighs less than a fight or a follower")
{
	using namespace NpcRules;
	const auto t = Steady::now();
	Facts      theirs{ .owner = Owner::kOther, .ours = 500.0f, .nearestFriend = 100.0f };
	CHECK(Decide(theirs, t) == Ask::kNone);
	theirs.sought = true;
	CHECK(Decide(theirs, t) == Ask::kCrime);
	theirs.lastClaim = t;
	CHECK(Decide(theirs, t + 1s) == Ask::kNone);
	CHECK(Decide(theirs, t + FIGHT_EVERY) == Ask::kCrime);
	theirs.fighting = true;
	CHECK(Decide(theirs, t + FIGHT_EVERY) == Ask::kFight);

	Facts ours{ .owner = Owner::kUs, .ours = HANDOFF_FAR + 1.0f, .nearestFriend = 200.0f };
	CHECK(Decide(ours, t) == Ask::kRelease);
	ours.sought = true;
	CHECK(Decide(ours, t) == Ask::kCrime);
	ours.lastClaim = t;
	CHECK(Decide(ours, t + 1s) == Ask::kNone);  // said lately, and not let go of

	Facts nobodys{ .owner = Owner::kNobody, .ours = 500.0f, .nearestFriend = 100.0f, .sought = true };
	CHECK(Decide(nobodys, t) == Ask::kCrime);
	CHECK(WhyOf(Ask::kCrime) == Why::kCrime);
	// A guard of ours in a scene: said while a friend is near, and let go of as ever when a friend is much nearer.
	Facts staged{ .owner = Owner::kUs, .ours = 200.0f, .nearestFriend = 300.0f };
	CHECK(Decide(staged, t) == Ask::kNone);
	staged.staged = true;
	CHECK(Decide(staged, t) == Ask::kScene);
	CHECK(WhyOf(Ask::kScene) == Why::kScene);
	staged.lastClaim = t;
	CHECK(Decide(staged, t + 1s) == Ask::kNone);
	CHECK(Decide(staged, t + FIGHT_EVERY) == Ask::kScene);
	staged.nearestFriend.reset();
	CHECK(Decide(staged, t + FIGHT_EVERY) == Ask::kNone);  // nobody to call it away
	staged.nearestFriend = 200.0f;
	staged.ours = HANDOFF_FAR + 1.0f;
	CHECK(Decide(staged, t + CLAIM_EVERY) == Ask::kRelease);
	// Said often enough that a friend it is after too does not take it in between.
	static_assert(FIGHT_EVERY < NpcBook::TAKEOVER_COOLDOWN);
}

// ---- whom a crime concerns ----

TEST("crime rules: who saw it, who warns, whose place it is and the hold's guards who see a wanted player; nobody else")
{
	using CrimeRules::Facts;
	using CrimeRules::Judge;
	using W = CrimeRules::Why;
	const Facts bystander{ .alive = true, .distance = 300.0f, .sees = true };
	CHECK(Judge(bystander) == W::kNone);

	auto saw = bystander;
	saw.saw = true;
	CHECK(Judge(saw) == W::kSaw);
	saw.sees = false;  // our player hid since: it still has the crime to tell of
	CHECK(Judge(saw) == W::kSaw);
	saw.distance = CrimeRules::KEEP_RANGE + 1.0f;
	CHECK(Judge(saw) == W::kNone);
	saw.distance = 300.0f;
	saw.alive = false;
	CHECK(Judge(saw) == W::kNone);

	auto warns = bystander;
	warns.warns = true;
	CHECK(Judge(warns) == W::kWarns);

	auto guard = bystander;
	guard.guard = true;
	CHECK(Judge(guard) == W::kNone);  // no bounty: a friend's guard stays the friend's
	guard.wanted = true;
	CHECK(Judge(guard) == W::kGuard);
	guard.serving = true;
	CHECK(Judge(guard) == W::kNone);
	guard.serving = false;
	guard.staged = true;  // in a scene: left there, whatever it saw
	CHECK(Judge(guard) == W::kNone);
	guard.saw = true;
	CHECK(Judge(guard) == W::kNone);
	guard.saw = false;
	guard.staged = false;
	guard.sees = false;
	CHECK(Judge(guard) == W::kNone);
	auto staged = saw;  // no guard: a witness in a scene still tells of it
	staged.alive = true;
	staged.staged = true;
	CHECK(Judge(staged) == W::kSaw);

	auto host = bystander;
	host.trespassing = true;
	CHECK(Judge(host) == W::kTrespass);
	host.distance = CrimeRules::LOOK_RANGE + 1.0f;
	CHECK(Judge(host) == W::kNone);
}

TEST("crime rules: a guard stops a player for any bounty of a faction that is after them, else past the game's own minimum")
{
	using CrimeRules::Wanted;
	constexpr CrimeRules::ArrestAt AT{ .violent = 999, .nonViolent = 1000 };  // the game's own
	CHECK(Wanted({ .gold = 40, .nonViolent = 40, .enemy = true }, AT));
	CHECK(!Wanted({ .gold = 0, .enemy = true }, AT));  // paid
	CHECK(!Wanted({ .gold = 40, .nonViolent = 40 }, AT));
	CHECK(!Wanted({ .gold = 1000, .nonViolent = 1000 }, AT));
	CHECK(Wanted({ .gold = 1001, .nonViolent = 1001 }, AT));
	CHECK(!Wanted({ .gold = 999, .violent = 999 }, AT));
	CHECK(Wanted({ .gold = 1000, .violent = 1000 }, AT));
	CHECK(!Wanted({ .gold = 1500, .violent = 800, .nonViolent = 700 }, AT));  // each kind on its own
	CHECK(!Wanted({ .gold = 90000, .violent = 45000, .nonViolent = 45000 }, {}));  // a mod's 0: never on sight
}

TEST("crime rules: a concern is held five seconds after it was last read, longer than an ask and its answer take")
{
	CrimeRules::Concerns concerns;
	const auto           t = Steady::now();
	concerns.Note(ORGNAR, CrimeRules::Why::kSaw, t);
	concerns.Note(ORGNAR, CrimeRules::Why::kNone, t + 1s);  // between two packages: not forgotten
	CHECK(concerns.Of(ORGNAR, t + 5s) == CrimeRules::Why::kSaw);
	CHECK(concerns.Of(ORGNAR, t + 5s + 1ms) == CrimeRules::Why::kNone);
	CHECK(concerns.Of(WHITERUN, t) == CrimeRules::Why::kNone);
	concerns.Tidy(t + 6s);
	CHECK(concerns.All().empty());
	static_assert(CrimeRules::HOLD > NpcRules::FIGHT_EVERY);
	static_assert(CrimeRules::LOOK_EVERY < 1s);  // the engine's answer is worked out again past a second, and stale past two
}

TEST("crime rules: a shopkeeper our player stole from is angry with them alone; a bandit is every player's enemy")
{
	using CrimeRules::Combine;
	using CrimeRules::HostileByNature;
	using CrimeRules::OursAlone;
	using R = CrimeRules::Reaction;
	// By aggression: nobody, enemies, all but friends, everyone.
	CHECK(!HostileByNature({ 0, R::kEnemy }));
	CHECK(HostileByNature({ 1, R::kEnemy }));
	CHECK(!HostileByNature({ 1, R::kNeutral }));
	CHECK(HostileByNature({ 2, R::kNeutral }));
	CHECK(!HostileByNature({ 2, R::kFriend }));
	CHECK(!HostileByNature({ 2, R::kAlly }));
	CHECK(HostileByNature({ 3, R::kAlly }));
	// Its factions together: ally, friend, enemy, neutral, whatever their order.
	CHECK(Combine(R::kNeutral, R::kEnemy) == R::kEnemy);
	CHECK(Combine(R::kEnemy, R::kFriend) == R::kFriend);
	CHECK(Combine(R::kFriend, R::kEnemy) == R::kFriend);
	CHECK(Combine(R::kAlly, R::kFriend) == R::kAlly);
	CHECK(Combine(R::kEnemy, R::kNeutral) == R::kEnemy);

	CHECK(OursAlone(true, HostileByNature({ 1, R::kNeutral })));
	CHECK(!OursAlone(true, HostileByNature({ 1, R::kEnemy })));  // a bandit our player struck first
	CHECK(!OursAlone(false, false));                             // hostile for another reason than a crime: as before
}

TEST("crime rules: a wolf our player struck, a giant whose mammoth they shot and a thug sent after them are a friend's enemies too")
{
	using CrimeRules::HostileByNature;
	using CrimeRules::Nature;
	using CrimeRules::OursAlone;
	using CrimeRules::Wronged;
	using R = CrimeRules::Reaction;
	const auto foe = [](bool a_forOursAlone) { return PeaceRules::Foe(true, false, false, true, a_forOursAlone); };
	// Unaggressive (a wolf, a bear) or neutral (a giant, a mammoth), and attacking whoever comes too near.
	constexpr Nature WOLF{ .aggression = 0, .reaction = R::kNeutral, .keepsOff = true, .attacksNear = true };
	constexpr Nature GIANT{ .aggression = 1, .reaction = R::kNeutral, .keepsOff = true, .attacksNear = true };
	// Struck first, each has an assault of our player's on it, as a townsperson would.
	for (const auto& beast : { WOLF, GIANT }) {
		CHECK(HostileByNature(beast));
		CHECK(!OursAlone(Wronged({ .knows = true }), HostileByNature(beast)));
		CHECK(foe(OursAlone(Wronged({ .knows = true }), HostileByNature(beast))));
	}
	auto tame = WOLF;
	tame.reaction = R::kFriend;
	CHECK(!HostileByNature(tame));
	auto warns = WOLF;
	warns.attacksNear = false;  // warns and no more
	CHECK(!HostileByNature(warns));
	auto off = WOLF;
	off.keepsOff = false;  // the radii are there, the behavior is off
	CHECK(!HostileByNature(off));
	auto none = WOLF;
	none.aggression = -1;
	CHECK(!HostileByNature(none));

	// A thug a quest sends: neutral factions, no radius. In a fight before our player's first blow, so no crime is on it.
	constexpr Nature THUG{ .aggression = 1, .reaction = R::kNeutral };
	CHECK(!HostileByNature(THUG));
	CHECK(!Wronged({}));
	CHECK(foe(OursAlone(Wronged({}), HostileByNature(THUG))));
	// Any one sign of a crime is enough for a townsperson.
	CHECK(Wronged({ .reacting = true }));
	CHECK(Wronged({ .knows = true }));
	CHECK(Wronged({ .listed = true }));
	CHECK(Wronged({ .outlaw = true }));
	CHECK(!foe(OursAlone(Wronged({ .knows = true }), HostileByNature(THUG))));
}

TEST("crime rules: who knows of our player's crime is kept while they are hostile, and a while before they are")
{
	using namespace CrimeRules;
	const auto t0 = Grudges::Clock::now();
	Grudges    grudges;
	grudges.Note(0, t0);  // a crime with no victim (a trespass)
	CHECK(grudges.Size() == 0);
	grudges.Note(7, t0);
	CHECK(grudges.Has(7));
	CHECK(!grudges.Has(8));
	grudges.Calm(7, t0 + CALM_AFTER - 1s);  // the crime is new: not hostile yet
	CHECK(grudges.Has(7));
	grudges.Calm(7, t0 + CALM_AFTER);  // calm again: a later quarrel is another matter
	CHECK(!grudges.Has(7));
	grudges.Note(7, t0);
	CHECK(grudges.Has(7));  // hostile, however long: nobody calls it calm
	// Never more than so many: the oldest goes.
	for (std::uint32_t i = 0; i < MAX_GRUDGES; ++i) {
		grudges.Note(100 + i, t0 + 1s);
	}
	CHECK(grudges.Size() == MAX_GRUDGES);
	CHECK(!grudges.Has(7));
	CHECK(grudges.Has(100));
	grudges.Clear();
	CHECK(grudges.Size() == 0);
}

TEST("crime rules: a stray blow on a friend's companion is one the assault alarm is not told of; on anyone else's it is")
{
	using DamageRules::BetweenFriends;
	using DamageRules::Dealer;
	using DamageRules::On;
	CHECK(BetweenFriends(Dealer::kOurPlayer, On::kFriendAlly));
	CHECK(!BetweenFriends(Dealer::kOurPlayer, On::kCopy));  // a townsperson a friend's game runs: an assault
	CHECK(!BetweenFriends(Dealer::kOurPlayer, On::kRunHere));
}

TEST("crime rules: no blow with a friend's stand-in on either side raises the assault alarm, and any other but friends' does")
{
	using CrimeRules::RaisesAssault;
	CHECK(!RaisesAssault(false, true, false, false));  // a foe's in a duel, on our player
	CHECK(!RaisesAssault(true, false, false, false));
	CHECK(!RaisesAssault(true, true, false, false));
	CHECK(!RaisesAssault(false, false, true, false));  // on a friend's companion
	CHECK(RaisesAssault(false, false, false, false));
}

TEST("crime rules: a blow on a body another game's spell has up makes nobody a criminal, whoever raised it")
{
	using CrimeRules::RaisesAssault;
	CHECK(!RaisesAssault(false, false, false, true));  // a friend's NPC's, who is nobody's companion
	CHECK(!RaisesAssault(false, false, true, true));
}

// ---- what the others are told ----

TEST("crime news: a bounty that grows, one that is gone and the jail are told; where things stand on joining is not")
{
	CrimeRules::News news;
	const auto       t = Steady::now();
	CHECK(news.Beat({ { REACH, 100 } }, 0, t).empty());  // an old bounty: no news
	CHECK(news.Beat({ { REACH, 100 } }, 0, t + 1s).empty());

	auto told = news.Beat({ { REACH, 100 }, { WHITERUN, 40 } }, 0, t + 2s);
	REQUIRE(told.size() == 1u);
	CHECK((told[0] == News{ 0, News::kBounty, WHITERUN, 40 }));
	// Two more crimes at once after it: one notice, with the sum, once BOUNTY_EVERY is over.
	CHECK(news.Beat({ { REACH, 100 }, { WHITERUN, 80 } }, 0, t + 3s).empty());
	CHECK(news.Beat({ { REACH, 100 }, { WHITERUN, 1080 } }, 0, t + 4s).empty());
	told = news.Beat({ { REACH, 100 }, { WHITERUN, 1080 } }, 0, t + 2s + CrimeRules::BOUNTY_EVERY);
	REQUIRE(told.size() == 1u);
	CHECK((told[0] == News{ 0, News::kBounty, WHITERUN, 1080 }));
	// Less than it was (the last witness killed) is not told; more than that is.
	CHECK(news.Beat({ { REACH, 100 }, { WHITERUN, 40 } }, 0, t + 20s).empty());
	told = news.Beat({ { REACH, 100 }, { WHITERUN, 45 } }, 0, t + 21s);
	REQUIRE(told.size() == 1u);
	CHECK(told[0].gold == 45u);

	told = news.Beat({ { REACH, 100 } }, 0, t + 30s);
	REQUIRE(told.size() == 1u);
	CHECK((told[0] == News{ 0, News::kCleared, WHITERUN, 0 }));
	CHECK(news.Beat({ { REACH, 100 } }, 0, t + 31s).empty());

	// A load: that world's bounties, no news.
	news.Forget();
	CHECK(news.Beat({ { WHITERUN, 500 } }, 0, t + 40s).empty());
}

TEST("crime news: jail is told once, and the bounty it ends in the same moment is not told beside it")
{
	CrimeRules::News news;
	const auto       t = Steady::now();
	CHECK(news.Beat({ { WHITERUN, 40 } }, 0, t).empty());
	auto told = news.Beat({}, WHITERUN, t + 1s);
	REQUIRE(told.size() == 1u);
	CHECK((told[0] == News{ 0, News::kJailed, WHITERUN, 0 }));
	CHECK(news.Beat({}, WHITERUN, t + 2s).empty());
	CHECK(news.Beat({}, 0, t + 3s).empty());

	// The bounty kept until the time is served: told as gone then.
	news.Forget();
	CHECK(news.Beat({ { WHITERUN, 40 } }, 0, t + 10s).empty());
	told = news.Beat({ { WHITERUN, 40 } }, WHITERUN, t + 11s);
	REQUIRE(told.size() == 1u);
	CHECK(told[0].kind == News::kJailed);
	told = news.Beat({}, 0, t + 12s);
	REQUIRE(told.size() == 1u);
	CHECK(told[0].kind == News::kCleared);
}

// ---- stolen goods ----

TEST("crime loot: a move's items are told as stolen from whom the container's stacks say, never more than were moved")
{
	using LootRules::Share;
	using LootRules::SharesOf;
	using LootRules::Stolen;
	const auto same = [](const std::vector<Share>& a_got, const std::vector<Share>& a_want) { return a_got == a_want; };
	// Put: what it holds stolen more of after than before; the rest is nobody's.
	CHECK(same(SharesOf(Stolen{}, Stolen{ { INN, 3 } }, 3, false), { { INN, 3 } }));
	CHECK(same(SharesOf(Stolen{ { INN, 3 } }, Stolen{ { INN, 3 } }, 2, false), { { 0, 2 } }));  // clean ones beside stolen ones
	CHECK(same(SharesOf(Stolen{ { INN, 1 } }, Stolen{ { INN, 2 }, { ORGNAR, 1 } }, 4, false), { { ORGNAR, 1 }, { INN, 1 }, { 0, 2 } }));
	// Taken: less.
	CHECK(same(SharesOf(Stolen{ { INN, 3 } }, Stolen{ { INN, 1 } }, 3, true), { { INN, 2 }, { 0, 1 } }));
	CHECK(same(SharesOf(Stolen{ { INN, 3 } }, Stolen{ { INN, 3 } }, 1, true), { { 0, 1 } }));
	// Not known before (moved outside the menu): clean, never a mark that may be wrong.
	CHECK(same(SharesOf(std::nullopt, Stolen{ { INN, 9 } }, 2, false), { { 0, 2 } }));
	CHECK(same(SharesOf(std::nullopt, Stolen{ { INN, 9 } }, 2, true), { { 0, 2 } }));
	CHECK(SharesOf(Stolen{}, Stolen{}, 0, false).empty());
}

TEST("crime loot: moves one after another in one open container are each told from the one before")
{
	using LootRules::Share;
	constexpr std::uint32_t CHEST = 0x1A332;
	constexpr std::uint32_t DAGGER = 0x1397E;
	LootRules::StolenBook   book;
	book.Opened(CHEST, { { DAGGER, { { INN, 2 } } } });
	// One stolen dagger put in, a clean one, then two stolen ones taken out.
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 3 } }, 1, false) == std::vector<Share>{ { INN, 1 } }));
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 3 } }, 1, false) == std::vector<Share>{ { 0, 1 } }));
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 1 } }, 2, true) == std::vector<Share>{ { INN, 2 } }));
	// An item it held none of.
	CHECK((book.Moved(CHEST, 0xF, { { ORGNAR, 5 } }, 5, false) == std::vector<Share>{ { ORGNAR, 5 } }));
	// Another container, and none open.
	CHECK((book.Moved(CHEST + 1, DAGGER, { { INN, 1 } }, 1, true) == std::vector<Share>{ { 0, 1 } }));
	book.Clear();
	CHECK((book.Moved(CHEST, DAGGER, {}, 1, true) == std::vector<Share>{ { 0, 1 } }));
}

TEST("crime loot: once the menu shut its reading is gone, so clean goods put there after a friend's stolen ones stay clean")
{
	using LootRules::Share;
	constexpr std::uint32_t CHEST = 0x1A332;
	constexpr std::uint32_t DAGGER = 0x1397E;
	LootRules::StolenBook   book;
	book.Opened(CHEST, {});
	// It shut; a friend put in three stolen ones; a script then has our player put in a clean one.
	book.Clear();
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 3 } }, 1, false) == std::vector<Share>{ { 0, 1 } }));
	// The same in the moment between the menu's end and the tick that hears of it: the move was not the menu's.
	book.Opened(CHEST, {});
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 3 } }, 1, false, false) == std::vector<Share>{ { 0, 1 } }));
}

TEST("crime loot: a move of several stacks, all read after the last, tells each stolen one once")
{
	using LootRules::Share;
	constexpr std::uint32_t CHEST = 0x1A332;
	constexpr std::uint32_t DAGGER = 0x1397E;
	LootRules::StolenBook   book;
	book.Opened(CHEST, {});
	// One clean and three stolen, a move each, told in one tick: three in all, whichever move says so.
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 3 } }, 1, false) == std::vector<Share>{ { INN, 1 } }));
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 3 } }, 3, false) == std::vector<Share>{ { INN, 2 }, { 0, 1 } }));
	book.Settle();
	// Two of them marked by something else in between: known by the next tick, and no part of a clean put.
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 5 } }, 1, false) == std::vector<Share>{ { INN, 1 } }));
	book.Settle();
	CHECK((book.Moved(CHEST, DAGGER, { { INN, 5 } }, 1, false) == std::vector<Share>{ { 0, 1 } }));
}

TEST("crime loot: a marked take takes the stacks marked so, one after another, and never an instance or a quest's")
{
	using LootRules::NextStack;
	using LootRules::Pick;
	using LootRules::Stack;
	// Takes as LootSync does: a stack at a time, read anew, the rest left to the engine.
	const auto take = [](std::vector<Stack>& a_stacks, std::uint32_t a_count, std::uint32_t a_from) {
		while (const auto pick = NextStack(a_stacks, a_count, a_from)) {
			a_stacks[pick->stack].count -= pick->count;
			a_count -= pick->count;
			if (a_stacks[pick->stack].count == 0) {
				a_stacks.erase(a_stacks.begin() + static_cast<std::ptrdiff_t>(pick->stack));
			}
		}
		return a_count;
	};
	std::vector<Stack> stacks{ { 0, 4 }, { ORGNAR, 2 }, { INN, 1, true }, { INN, 2 }, { INN, 3 } };
	CHECK((NextStack(stacks, 4, INN) == Pick{ 3, 2 }));
	CHECK(take(stacks, 4, INN) == 0u);
	REQUIRE(stacks.size() == 4u);
	CHECK(stacks[0].count == 4u);  // the clean ones and another's are left
	CHECK(stacks[1].count == 2u);
	CHECK(stacks[2].count == 1u);  // the instance
	CHECK(stacks[3].count == 1u);
	CHECK(take(stacks, 3, INN) == 2u);  // one marked was left: the engine takes the other two
	CHECK(!NextStack(stacks, 1, 0));    // of clean goods: the engine's own way
	CHECK(!NextStack(stacks, 0, ORGNAR));
}

// ---- the bot ----

TEST("crime bot: it asks for a witness, runs it, tells its own news and puts stolen goods")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 claim 13486 crime\n1 keep 13486 1347F\n2 crime bounty 267EA 40\n3 crime jailed 267EA\n4 put 1A332 1397E 3 35D44\n5 put 1A332 1397E 3\n");
	REQUIRE(p.error.empty());
	REQUIRE(p.actions.size() == 6u);
	CHECK(p.actions[0].flags == static_cast<std::uint8_t>(Why::kCrime));
	CHECK(p.actions[1].verb == V::kKeep);
	CHECK(p.actions[1].item == 0x1347Fu);
	CHECK(p.actions[2].verb == V::kCrime);
	CHECK(p.actions[2].flags == News::kBounty);
	CHECK(p.actions[2].count == 40u);
	CHECK(p.actions[3].flags == News::kJailed);
	// As it sends them: each is news the server reads.
	for (const auto& one : BotScript::Parse("0 crime bounty 267EA 40\n1 crime jailed 267EA\n2 crime cleared 267EA\n").actions) {
		CHECK(Protocol::DecodeCrimeNews(Protocol::Encode(News{ .kind = one.flags, .hold = one.ref, .gold = one.count })).has_value());
	}
	CHECK(p.actions[4].ammo == INN);
	CHECK(p.actions[5].ammo == 0u);
	CHECK(!BotScript::Parse("0 keep 13486\n").error.empty());
	const auto more = BotScript::Parse("0 claim 13486 scene\n1 ally 13486\n");
	REQUIRE(more.error.empty());
	CHECK(more.actions[0].flags == static_cast<std::uint8_t>(Why::kScene));
	CHECK(more.actions[1].verb == V::kAlly);
	CHECK(more.actions[1].ref == ORGNAR);
	CHECK(!BotScript::Parse("0 crime bounty 267EA\n").error.empty());
	CHECK(!BotScript::Parse("0 crime jailed 267EA 5\n").error.empty());
	CHECK(!BotScript::Parse("0 crime fled 267EA\n").error.empty());
}
