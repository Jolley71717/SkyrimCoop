#include "Test.h"

#include "FormIds.h"
#include "FormTranslate.h"
#include "NpcBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/CrimeRules.h"
#include "game/LootRules.h"
#include "game/NpcRules.h"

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
	guard.sees = false;
	CHECK(Judge(guard) == W::kNone);

	auto host = bystander;
	host.trespassing = true;
	CHECK(Judge(host) == W::kTrespass);
	host.distance = CrimeRules::LOOK_RANGE + 1.0f;
	CHECK(Judge(host) == W::kNone);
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
	CHECK(!HostileByNature(0, R::kEnemy));
	CHECK(HostileByNature(1, R::kEnemy));
	CHECK(!HostileByNature(1, R::kNeutral));
	CHECK(HostileByNature(2, R::kNeutral));
	CHECK(!HostileByNature(2, R::kFriend));
	CHECK(!HostileByNature(2, R::kAlly));
	CHECK(HostileByNature(3, R::kAlly));
	// Its factions together: ally, friend, enemy, neutral, whatever their order.
	CHECK(Combine(R::kNeutral, R::kEnemy) == R::kEnemy);
	CHECK(Combine(R::kEnemy, R::kFriend) == R::kFriend);
	CHECK(Combine(R::kFriend, R::kEnemy) == R::kFriend);
	CHECK(Combine(R::kAlly, R::kFriend) == R::kAlly);
	CHECK(Combine(R::kEnemy, R::kNeutral) == R::kEnemy);

	CHECK(OursAlone(true, HostileByNature(1, R::kNeutral)));
	CHECK(!OursAlone(true, HostileByNature(1, R::kEnemy)));  // a bandit our player struck first
	CHECK(!OursAlone(false, false));                         // hostile for another reason than a crime: as before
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
	// Not known before (moved outside the menu): a put by what lies there, at most as much as was put; a take is not told.
	CHECK(same(SharesOf(std::nullopt, Stolen{ { INN, 9 } }, 2, false), { { INN, 2 } }));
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

// ---- the bot ----

TEST("crime bot: it asks for a witness, runs it, tells its own news and puts stolen goods")
{
	using V = BotScript::Verb;
	const auto p = BotScript::Parse("0 claim 13486 crime\n1 run 13486 1347F\n2 crime bounty 267EA 40\n3 crime jailed 267EA\n4 put 1A332 1397E 3 35D44\n5 put 1A332 1397E 3\n");
	REQUIRE(p.error.empty());
	REQUIRE(p.actions.size() == 6u);
	CHECK(p.actions[0].flags == static_cast<std::uint8_t>(Why::kCrime));
	CHECK(p.actions[1].verb == V::kRun);
	CHECK(p.actions[1].item == 0x1347Fu);
	CHECK(p.actions[2].verb == V::kCrime);
	CHECK(p.actions[2].flags == News::kBounty);
	CHECK(p.actions[2].count == 40u);
	CHECK(p.actions[3].flags == News::kJailed);
	CHECK(p.actions[4].ammo == INN);
	CHECK(p.actions[5].ammo == 0u);
	CHECK(BotScript::Parse("0 run 13486\n").error.empty());  // its base not known
	CHECK(!BotScript::Parse("0 crime bounty 267EA\n").error.empty());
	CHECK(!BotScript::Parse("0 crime jailed 267EA 5\n").error.empty());
	CHECK(!BotScript::Parse("0 crime fled 267EA\n").error.empty());
}
