#include "Test.h"

#include "FormTranslate.h"
#include "NpcBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "TameBook.h"
#include "../bot/Script.h"
#include "game/EffectRules.h"
#include "game/NpcRules.h"
#include "game/TameRules.h"

#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Riding dragons (docs/DESIGN.md, "Riding dragons"): whose a dragon is that two players shout at, how long it stays theirs, and
// when the shout's effect begins (src/game/TameRules.h).

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using Outcome = NpcBook::Outcome;
	using TameRules::Do;
	using TameRules::At;

	constexpr Protocol::NpcKey DRAGON{ 0x02012345, 0 };
	constexpr Protocol::NpcKey OTHER{ 0x02012346, 0 };
	constexpr Protocol::NpcKey SPAWN_OF_1{ 0xFF000801, 1 };
	const auto                 T = NpcBook::Clock::time_point{} + 1000s;
	const auto                 T0 = TameRules::Clock::time_point{} + 1000s;
	constexpr std::uint32_t    US = 2, THEM = 1;

	void Join(Fixture& a_f, PeerId a_peer) { REQUIRE(a_f.Join(a_peer, Fixture::MakeHello("Player " + std::to_string(a_peer)))); }
	void Claim(Fixture& a_f, PeerId a_peer, Why a_why, Protocol::NpcKey a_key = DRAGON)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { a_key, a_why } } }));
	}
	struct Heard
	{
		std::uint32_t runner = 0;
		std::uint32_t tamer = 0;
		bool          noTame = false;  // the answer no to a shout
		bool          operator==(const Heard&) const = default;
	};
	// The last word a game had on who runs a_key.
	std::optional<Heard> Last(Fixture& a_f, PeerId a_peer, Protocol::NpcKey a_key = DRAGON)
	{
		REQUIRE(a_f.fake->Settle());
		std::optional<Heard> out;
		for (const auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) != MT::kNpcOwners) {
				continue;
			}
			const auto msg = Protocol::DecodeNpcOwners(sent.data);
			REQUIRE(msg);
			for (const auto& one : msg->owners) {
				if (one.key == a_key) {
					const auto by = std::ranges::find(msg->tamed, a_key, &Protocol::NpcOwner::key);
					out = Heard{ one.owner, by == msg->tamed.end() ? 0 : by->owner, msg->noTame };
				}
			}
		}
		return out;
	}
}

TEST("npc book: the first to tame a dragon runs it, over a fight and a hand-over just made, and keeps it while it is theirs")
{
	NpcBook::Book book;
	CHECK(book.Claim(1, { DRAGON, Why::kFight }, T) == Outcome::kGranted);
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 1ms) == Outcome::kGranted);
	CHECK(book.Owner(DRAGON) == 2u);
	for (const auto why : { Why::kHave, Why::kFight, Why::kFollower, Why::kCrime, Why::kChange, Why::kTame }) {
		CHECK(book.Claim(1, { DRAGON, why }, T + 20s, 2) == Outcome::kRefused);
	}
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 20s, 2) == Outcome::kKept);
	CHECK(book.Claim(2, { DRAGON, Why::kStillTame }, T + 21s, 2) == Outcome::kIgnored);
	CHECK(book.Claim(2, { DRAGON, Why::kLetGo }, T + 21s, 2) == Outcome::kIgnored);
	// Let go of, its cell gone there: a friend's game runs it as any other, and its tamer's takes it back.
	CHECK(book.Claim(2, { DRAGON, Why::kRelease }, T + 22s, 2) == Outcome::kReleased);
	CHECK(book.Claim(1, { DRAGON, Why::kHave }, T + 22s, 2) == Outcome::kGranted);
	CHECK(book.Claim(3, { DRAGON, Why::kFight }, T + 40s, 2) == Outcome::kGranted);
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 40s, 2) == Outcome::kGranted);
	CHECK(book.Owner(DRAGON) == 2u);
}

TEST("tame book: the first has it, a player has one at a time, and one let go of is anyone's")
{
	TameBook::Book book;
	const auto     rides = [](std::uint32_t, const Protocol::NpcKey&) { return false; };
	CHECK(book.May(2, DRAGON, T));
	CHECK(!book.May(0, DRAGON, T));
	book.Give(2, DRAGON, T);
	CHECK(book.Who(DRAGON, T) == 2u);
	CHECK(book.May(2, DRAGON, T));
	CHECK(!book.May(1, DRAGON, T));
	CHECK(!book.May(2, OTHER, T));
	CHECK(book.May(1, OTHER, T));
	CHECK(!book.LetGo(1, DRAGON, T));
	CHECK((book.All(T) == std::vector<Protocol::NpcOwner>{ { DRAGON, 2 } }));
	CHECK(book.LetGo(2, DRAGON, T + 1s));
	CHECK(!book.LetGo(2, DRAGON, T + 1s));
	CHECK(book.Who(DRAGON, T + 1s) == 0u);
	CHECK(book.May(2, OTHER, T + 1s));
	CHECK(book.May(2, DRAGON, T + 1s));  // let go of, not run out
	book.Give(1, DRAGON, T + 2s);
	CHECK(book.Tick(T + 2s, rides).empty());
	book.Erase(DRAGON);
	CHECK(book.Size() == 0);
}

namespace
{
	// Said again every 15 seconds from T to a_to; the time it ended by itself, from T.
	std::optional<std::chrono::seconds> SaidUntilItEnds(TameBook::Book& a_book, std::chrono::seconds a_from, std::chrono::seconds a_to, std::chrono::seconds a_ridesFrom = 0s, std::chrono::seconds a_ridesTo = 0s)
	{
		for (auto at = a_from; at < a_to; at += 1s) {
			if (at.count() % 15 == 0) {
				a_book.Said(2, DRAGON, T + at);
			}
			if (!a_book.Tick(T + at, [&](std::uint32_t a_player, const Protocol::NpcKey& a_key) { return a_player == 2 && a_key == DRAGON && at >= a_ridesFrom && at < a_ridesTo; }).empty()) {
				return at;
			}
		}
		return std::nullopt;
	}
}

TEST("tame book: it lasts ten minutes from its giving and from the last ride, however often it is said")
{
	TameBook::Book plain;
	plain.Give(2, DRAGON, T);
	CHECK(SaidUntilItEnds(plain, 0s, 3000s) == 600s);
	TameBook::Book ridden;
	ridden.Give(2, DRAGON, T);
	CHECK(SaidUntilItEnds(ridden, 0s, 3000s, 300s, 1000s) == 1599s);
	TameBook::Book silent;  // 90 seconds not said, a long loading screen
	silent.Give(2, DRAGON, T);
	CHECK(silent.Who(DRAGON, T + 89s) == 2u);
	CHECK(silent.Who(DRAGON, T + 90s) == 0u);
	CHECK(silent.May(1, DRAGON, T + 90s));
	CHECK(silent.All(T + 89s).size() == 1);
	CHECK(silent.All(T + 90s).empty());
	CHECK(!silent.LetGo(2, DRAGON, T + 90s));  // no more theirs to let go
	silent.Said(2, DRAGON, T + 91s);
	CHECK(silent.Who(DRAGON, T + 91s) == 0u);  // too late to say it: asked for anew
	static_assert(TameRules::TAME_EVERY * 5 < TameBook::LAPSE);
}

TEST("tame book: one that ran out is not given to the same player for ten minutes, unless they ride it")
{
	const auto none = [](std::uint32_t, const Protocol::NpcKey&) { return false; };
	const auto on = [](std::uint32_t a_player, const Protocol::NpcKey&) { return a_player == 2; };
	TameBook::Book book;
	book.Give(2, DRAGON, T);
	REQUIRE(SaidUntilItEnds(book, 0s, 601s) == 600s);
	CHECK(!book.May(2, DRAGON, T + 600s));
	CHECK(!book.May(2, DRAGON, T + 1199s));
	CHECK(book.May(1, DRAGON, T + 600s));  // a friend's
	CHECK(book.May(2, OTHER, T + 600s));   // and another for them
	auto rode = book;
	CHECK(rode.Tick(T + 700s, on).empty());
	CHECK(rode.May(2, DRAGON, T + 700s));
	CHECK(book.May(2, DRAGON, T + 1200s));
	book.Give(2, DRAGON, T + 1200s);
	CHECK(book.Who(DRAGON, T + 1200s) == 2u);
	CHECK(book.LetGo(2, DRAGON, T + 1201s));
	book.Give(2, DRAGON, T + 1202s);
	REQUIRE(book.Tick(T + 1300s, none).size() == 1);  // not said
	CHECK(book.Tick(T + 2402s, none).empty());
	CHECK(book.Size() == 0);  // and nothing is kept for good
}

TEST("tame book: whose player leaves is anyone's, and what is left of its time is what they have when they are back")
{
	TameBook::Book book;
	book.Give(2, DRAGON, T);
	book.Give(1, OTHER, T);
	CHECK((book.Leave(2) == std::vector{ DRAGON }));
	CHECK(book.Leave(2).empty());
	CHECK(book.Who(DRAGON, T + 1s) == 0u);
	CHECK(book.Who(OTHER, T + 1s) == 1u);
	CHECK(book.LetGo(1, OTHER, T + 1s));
	CHECK(book.May(1, DRAGON, T + 1s));
	REQUIRE(book.May(2, DRAGON, T + 300s));
	book.Give(2, DRAGON, T + 300s);
	CHECK(SaidUntilItEnds(book, 300s, 3000s) == 600s);
	TameBook::Book away;
	away.Give(2, DRAGON, T);
	(void)away.Leave(2);
	CHECK(away.May(2, DRAGON, T + 600s));  // it ran out while they were gone: a crash and an older save, and no fault of theirs
	away.Give(2, DRAGON, T + 700s);
	CHECK(SaidUntilItEnds(away, 700s, 3000s) == 1300s);
	CHECK(!away.May(2, DRAGON, T + 1301s));
}

TEST("tame book: back after leaving a player has it three minutes at least, and no longer for being given it again")
{
	TameBook::Book book;
	book.Give(2, DRAGON, T);
	(void)book.Leave(2);
	book.Give(2, DRAGON, T + 590s);
	book.Give(2, DRAGON, T + 650s);  // said again: nothing more
	CHECK(SaidUntilItEnds(book, 650s, 3000s) == 770s);
	CHECK(!book.May(2, DRAGON, T + 770s));  // theirs to its end
	CHECK(!book.May(2, DRAGON, T + 1369s));
	CHECK(book.May(2, DRAGON, T + 1370s));
	// Longer than they had left is not taken from them.
	TameBook::Book soon;
	soon.Give(2, DRAGON, T);
	(void)soon.Leave(2);
	soon.Give(2, DRAGON, T + 60s);
	CHECK(SaidUntilItEnds(soon, 60s, 3000s) == 600s);
	// Asked for before the server looked at its end: it ran out all the same.
	TameBook::Book unseen;
	unseen.Give(2, DRAGON, T);
	unseen.Said(2, DRAGON, T + 80s);
	unseen.Said(2, DRAGON, T + 160s);
	CHECK(unseen.May(2, DRAGON, T + 601s));  // silent since: not theirs to its end
	TameBook::Book said;
	said.Give(2, DRAGON, T);
	for (auto at = 0s; at < 600s; at += 15s) {
		said.Said(2, DRAGON, T + at);
	}
	CHECK(!said.May(2, DRAGON, T + 601s));
}

TEST("npc book: a dragon is not tamed in a paired animation, nor in a scene of its runner's, nor another game's spawn")
{
	NpcBook::Book book;
	REQUIRE(book.Claim(1, { DRAGON, Why::kHave }, T) == Outcome::kGranted);
	book.Paired(DRAGON, T + 1s);
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 2s) == Outcome::kRefused);
	CHECK(book.Claim(1, { DRAGON, Why::kScene }, T + 20s) == Outcome::kKept);
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 21s) == Outcome::kRefused);
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 26s) == Outcome::kGranted);
	REQUIRE(book.Claim(1, { SPAWN_OF_1, Why::kHave }, T) == Outcome::kGranted);
	CHECK(book.Claim(3, { SPAWN_OF_1, Why::kTame }, T + 60s) == Outcome::kRefused);
	CHECK(book.Claim(1, { SPAWN_OF_1, Why::kTame }, T + 60s) == Outcome::kKept);
}

TEST("tame messages: numbers, round trip, what is refused, and another load order's")
{
	static_assert(static_cast<std::uint8_t>(Why::kTame) == 8 && static_cast<std::uint8_t>(Why::kLetGo) == 9 && static_cast<std::uint8_t>(Why::kStillTame) == 10);
	const Protocol::NpcOwners said{ .owners = { { DRAGON, 2 }, { OTHER, 0 } }, .tamed = { { DRAGON, 3 }, { OTHER, 2 } } };
	const auto                bytes = Protocol::Encode(said);
	CHECK(Protocol::DecodeNpcOwners(bytes) == said);
	for (std::size_t size = 0; size < bytes.size(); ++size) {
		CHECK(!Protocol::DecodeNpcOwners(std::span{ bytes }.first(size)));
	}
	auto bad = said;
	bad.tamed = { { DRAGON, 0 } };  // nobody's
	CHECK(!Protocol::DecodeNpcOwners(Protocol::Encode(bad)));
	bad.tamed = { { SPAWN_OF_1, 2 } };  // not named
	CHECK(!Protocol::DecodeNpcOwners(Protocol::Encode(bad)));
	auto no = said;
	no.noTame = true;
	CHECK(Protocol::DecodeNpcOwners(Protocol::Encode(no)) == no);
	no.full = true;  // no answer is a whole list
	CHECK(!Protocol::DecodeNpcOwners(Protocol::Encode(no)));

	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "Dragonborn.esm" }, session{ "Skyrim.esm", "Dragonborn.esm", "A.esp" };
	const FormIds::Mapper          edge(host, session);
	const auto                     there = FormTranslate::Translate(edge, FormTranslate::Way::kToLocal, Protocol::Encode(Protocol::NpcOwners{ .owners = { { { 0x01012345, 0 }, 2 } }, .tamed = { { { 0x01012345, 0 }, 3 } } }));
	const auto                     read = Protocol::DecodeNpcOwners(there.packet);
	REQUIRE(read);
	CHECK((read->tamed == std::vector<Protocol::NpcOwner>{ { DRAGON, 3 } }));
}

TEST("tame server: two shout at one dragon: all hear whose it is, one who joins too, and the other hears that it is taken")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Join(f, 3);
	Claim(f, 1, Why::kFight);
	(void)Last(f, 1);
	(void)Last(f, 2);
	(void)Last(f, 3);
	Claim(f, 2, Why::kTame);
	Claim(f, 3, Why::kTame);
	const Heard theirs{ 2, 2 };
	CHECK(Last(f, 1) == theirs);
	CHECK(Last(f, 2) == theirs);
	CHECK((Last(f, 3) == Heard{ 2, 2, true }));
	Claim(f, 1, Why::kFight);
	CHECK(Last(f, 1) == theirs);  // no answer to a shout of theirs
	CHECK(!Last(f, 3));           // the answer is the asker's
	Claim(f, 1, Why::kChange);    // which waits for no while after a hand-over
	CHECK(Last(f, 1) == theirs);
	Join(f, 4);
	CHECK(Last(f, 4) == theirs);
	Claim(f, 2, Why::kLetGo);
	CHECK((Last(f, 1) == Heard{ 2, 0 }));
	CHECK((Last(f, 2) == Heard{ 2, 0 }));
	Claim(f, 3, Why::kTame);
	CHECK((Last(f, 3) == Heard{ 3, 3 }));
	f.fake->Drop(3);
	CHECK((Last(f, 1) == Heard{ 0, 0 }));
}

TEST("tame server: out of its tamer's loaded world a friend's game runs it, nobody else tames it, and its tamer's takes it back")
{
	Fixture f;
	for (PeerId peer = 1; peer <= 3; ++peer) {
		Join(f, peer);
	}
	Claim(f, 2, Why::kTame);
	Claim(f, 2, Why::kRelease);
	CHECK((Last(f, 1) == Heard{ 0, 2 }));
	Join(f, 4);
	CHECK((Last(f, 4) == Heard{ 0, 2 }));  // nobody runs it, and it is somebody's
	Claim(f, 1, Why::kHave);
	CHECK((Last(f, 2) == Heard{ 1, 2 }));
	Claim(f, 1, Why::kTame);
	CHECK((Last(f, 1) == Heard{ 1, 2, true }));
	Claim(f, 2, Why::kStillTame);
	CHECK(!Last(f, 2));
	Claim(f, 2, Why::kTame);
	CHECK((Last(f, 1) == Heard{ 2, 2 }));
	(void)Last(f, 2);
	Claim(f, 2, Why::kTame);
	CHECK(!Last(f, 2));  // said again: nothing new
	Claim(f, 2, Why::kRelease);
	Claim(f, 1, Why::kHave);
	(void)Last(f, 1);
	f.fake->Drop(2);
	CHECK((Last(f, 1) == Heard{ 1, 0 }));  // run on there, and nobody's
}

TEST("tame server: one somebody rides is neither tamed nor fought from under them")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Claim(f, 1, Why::kHave);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { { .player = 1, .mount = DRAGON, .on = true } } }));
	(void)Last(f, 2);
	Claim(f, 2, Why::kTame);
	CHECK((Last(f, 2) == Heard{ 1, 0, true }));
	std::this_thread::sleep_for(NpcBook::TAKEOVER_COOLDOWN + 100ms);  // a fight takes one no earlier
	Claim(f, 2, Why::kFight);
	CHECK((Last(f, 2) == Heard{ 1, 0 }));
	Claim(f, 1, Why::kTame);  // its own rider may
	CHECK((Last(f, 1) == Heard{ 1, 1 }));
	Claim(f, 1, Why::kLetGo);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { { .player = 1, .mount = DRAGON, .on = false } } }));
	Claim(f, 2, Why::kFight);
	CHECK((Last(f, 2) == Heard{ 2, 0 }));
}

TEST("tame server: a ride counts only in the game that runs the mount")
{
	Server::Options options;
	options.tameLasts = 600ms;
	Fixture f{ options };
	Join(f, 1);
	Join(f, 2);
	Join(f, 3);
	const auto ride = [&](PeerId a_peer, Protocol::NpcKey a_mount = DRAGON) { f.fake->Deliver(a_peer, Protocol::Encode(Protocol::Rides{ .rides = { { .player = a_peer, .mount = a_mount, .on = true } } })); };
	Claim(f, 1, Why::kHave);
	Claim(f, 3, Why::kHave, OTHER);
	ride(1);
	ride(2);
	(void)Last(f, 2);
	Claim(f, 2, Why::kTame);  // player 1 is on it
	CHECK((Last(f, 2) == Heard{ 1, 0, true }));
	ride(1, OTHER);  // on none that they run
	Claim(f, 2, Why::kTame, OTHER);
	CHECK((Last(f, 2, OTHER) == Heard{ 2, 2 }));
	// Let go of while its player is said to be on it: it lasts as one nobody is on.
	Claim(f, 2, Why::kLetGo, OTHER);
	ride(2);
	Claim(f, 2, Why::kTame);
	REQUIRE((Last(f, 1) == Heard{ 2, 2 }));
	Claim(f, 2, Why::kRelease);
	std::this_thread::sleep_for(900ms);
	CHECK((Last(f, 1) == Heard{ 0, 0 }));
}

TEST("tame server: a dead dragon is nobody's, and is not tamed")
{
	Fixture f;
	for (PeerId peer = 1; peer <= 3; ++peer) {
		Join(f, peer);
	}
	Claim(f, 2, Why::kTame);
	Claim(f, 2, Why::kRelease);
	Claim(f, 1, Why::kHave);
	REQUIRE((Last(f, 3) == Heard{ 1, 2 }));
	(void)Last(f, 1);
	(void)Last(f, 2);
	f.fake->Deliver(3, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { DRAGON, 3, 0 } } }));  // not theirs to say
	CHECK(!Last(f, 2));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { DRAGON, 1, 0 } } }));
	for (PeerId peer = 1; peer <= 3; ++peer) {
		CHECK((Last(f, peer) == Heard{ 1, 0 }));
	}
	Claim(f, 2, Why::kTame);
	CHECK((Last(f, 2) == Heard{ 1, 0, true }));
	Claim(f, 2, Why::kTame, OTHER);  // it is not the one they have any more
	CHECK((Last(f, 2, OTHER) == Heard{ 2, 2 }));
}

TEST("tame server: one of each word a message, and those past the budget do nothing")
{
	Fixture f;
	Join(f, 1);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { DRAGON, Why::kTame }, { DRAGON, Why::kLetGo }, { DRAGON, Why::kTame } } }));
	CHECK((Last(f, 1) == Heard{ 1, 0, true }));

	Fixture g;
	Join(g, 1);
	int given = 0;
	for (int i = 0; i < 12; ++i) {
		(void)Last(g, 1);
		Claim(g, 1, Why::kTame);
		given += Last(g, 1) == Heard{ 1, 1 } ? 1 : 0;
		Claim(g, 1, Why::kLetGo);
	}
	CHECK(given == 3);  // each costs one of six
}

TEST("tame server: a mark that runs out is told to all, and not given again to the same player")
{
	Server::Options options;
	options.tameLasts = 400ms;
	Fixture f{ options };
	Join(f, 1);
	Join(f, 2);
	Claim(f, 2, Why::kTame);
	CHECK((Last(f, 1) == Heard{ 2, 2 }));
	std::this_thread::sleep_for(600ms);
	CHECK((Last(f, 1) == Heard{ 2, 0 }));
	CHECK((Last(f, 2) == Heard{ 2, 0 }));
	Claim(f, 2, Why::kTame);
	CHECK((Last(f, 2) == Heard{ 2, 0, true }));
	Claim(f, 1, Why::kTame);
	CHECK((Last(f, 1) == Heard{ 1, 1 }));
	// ridden, it goes on
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { { .player = 1, .mount = DRAGON, .on = true } } }));
	std::this_thread::sleep_for(600ms);
	CHECK(!Last(f, 1));
}

TEST("tame rules: the effect begins once the session gave us the dragon and it is a real one here, and it is ours till the quest lets it go")
{
	TameRules::Taming one;
	TameRules::Facts  facts;
	CHECK(one.Look(facts, US, T0) == Do::kNothing);
	CHECK(one.Shouted(T0));
	CHECK(!one.Shouted(T0));
	CHECK(one.Look(facts, US, T0) == Do::kAsk);
	CHECK(one.Look(facts, US, T0 + 1s) == Do::kNothing);  // once
	facts.ours = true;                                     // ours, and not said to be tamed: another shout may win yet
	facts.here = facts.real = true;
	CHECK(one.Look(facts, US, T0 + 1s) == Do::kNothing);
	CHECK(one.State() == At::kAsked);
	CHECK(!one.Keeps());
	facts.tamedBy = US;
	facts.real = false;
	CHECK(one.Look(facts, US, T0 + 2s) == Do::kNothing);
	CHECK(one.Keeps());
	CHECK(one.Look(facts, US, T0 + 2100ms) == Do::kNothing);
	facts.real = true;
	CHECK(one.Look(facts, US, T0 + 2200ms) == Do::kBegin);
	CHECK(one.Look(facts, US, T0 + 2300ms) == Do::kNothing);  // once
	facts.named = true;
	CHECK(one.Look(facts, US, T0 + 3s) == Do::kNothing);
	CHECK(one.State() == At::kOurs);
	CHECK(one.Look(facts, US, T0 + 17s) == Do::kNothing);
	CHECK(one.Look(facts, US, T0 + 18s) == Do::kAsk);  // ours still
	CHECK(one.Look(facts, US, T0 + 19s) == Do::kNothing);
	facts.named = false;
	CHECK(one.Look(facts, US, T0 + 20s) == Do::kLetGo);
	CHECK(!one.Keeps());
	CHECK(one.Look(facts, US, T0 + 20500ms) == Do::kNothing);  // said, and on its way
	facts.tamedBy = 0;
	CHECK(one.Look(facts, US, T0 + 25s) == Do::kNothing);
}

TEST("tame rules: a shout that is refused, late or for nothing says so once, begins nothing, and leaves no mark behind")
{
	const auto shout = [](TameRules::Facts a_facts, bool a_refused, std::chrono::milliseconds a_after) {
		TameRules::Taming one;
		(void)one.Shouted(T0);
		(void)one.Look({}, US, T0);
		if (a_refused) {
			one.Refused();
		}
		const auto what = one.Look(a_facts, US, T0 + a_after);
		CHECK((what == Do::kNothing || one.State() == At::kNone));
		return what;
	};
	CHECK(shout({ .tamedBy = THEM }, true, 100ms) == Do::kTaken);
	CHECK(shout({}, true, 100ms) == Do::kNotNow);
	CHECK(shout({}, false, 2999ms) == Do::kNothing);
	CHECK(shout({}, false, 3s) == Do::kNotNow);
	CHECK(shout({ .dead = true }, false, 100ms) == Do::kNotNow);
	CHECK(shout({ .other = true }, false, 100ms) == Do::kNotNow);

	// the answer came after we gave up: the mark is let go
	TameRules::Taming late;
	(void)late.Shouted(T0);
	(void)late.Look({}, US, T0);
	CHECK(late.Look({}, US, T0 + 3s) == Do::kNotNow);
	const TameRules::Facts granted{ .here = true, .real = true, .ours = true, .tamedBy = US };
	CHECK(late.Look(granted, US, T0 + 4s) == Do::kLetGo);
	CHECK(late.Look(granted, US, T0 + 4500ms) == Do::kNothing);

	// never a real dragon here, or the script refused it
	TameRules::Taming never;
	(void)never.Shouted(T0);
	(void)never.Look({}, US, T0);
	CHECK(never.Look({ .ours = true, .tamedBy = US }, US, T0 + 1s) == Do::kNothing);
	CHECK(never.Look({ .ours = true, .tamedBy = US }, US, T0 + 4s) == Do::kNotNow);
	CHECK(never.Look({ .ours = true, .tamedBy = US }, US, T0 + 5s) == Do::kLetGo);
	TameRules::Taming script;
	(void)script.Shouted(T0);
	(void)script.Look({}, US, T0);
	(void)script.Look(granted, US, T0 + 1s);
	CHECK(script.Look(granted, US, T0 + 1s) == Do::kBegin);
	CHECK(script.Look(granted, US, T0 + 5s) == Do::kNothing);
	auto menu = granted;
	menu.stopped = true;
	CHECK(script.Look(menu, US, T0 + 65s) == Do::kNothing);  // a minute in a menu, scripts and all
	CHECK(script.Look(granted, US, T0 + 70900ms) == Do::kNothing);
	CHECK(script.State() == At::kBegun);
	CHECK(script.Look(granted, US, T0 + 71s) == Do::kNothing);
	CHECK(script.State() == At::kNone);
	CHECK(script.Look(granted, US, T0 + 72s) == Do::kLetGo);
	auto late2 = granted;
	late2.named = true;  // the quest took it after all
	late2.tamedBy = 0;
	CHECK(script.Look(late2, US, T0 + 73s) == Do::kAsk);
	CHECK(script.State() == At::kOurs);
}

TEST("tame rules: a mark from before we asked doesn't refuse, for it can have run out; the answer does")
{
	TameRules::Taming one;
	(void)one.Shouted(T0);
	CHECK(one.Look({ .tamedBy = THEM }, US, T0) == Do::kAsk);
	CHECK(one.Look({ .tamedBy = THEM }, US, T0 + 50ms) == Do::kNothing);
	CHECK(one.Look({ .real = true, .ours = true, .tamedBy = US }, US, T0 + 100ms) == Do::kNothing);
	CHECK(one.State() == At::kGranted);
}

TEST("tame rules: what the quest would refuse goes on with no question to the session")
{
	using TameRules::Asks;
	const TameRules::Before free{ .shared = true, .worksHere = true };
	CHECK(Asks(free));
	const auto but = [&](auto a_change) {
		auto one = free;
		a_change(one);
		return Asks(one);
	};
	CHECK(!but([](auto& a) { a.shared = false; }));
	CHECK(!but([](auto& a) { a.worksHere = false; }));
	CHECK(!but([](auto& a) { a.other = true; }));
	CHECK(!but([](auto& a) { a.released = true; }));
	CHECK(!but([](auto& a) { a.named = true; }));
	CHECK(but([](auto& a) { a.named = a.lettingGo = true; }));
	CHECK(TameRules::AtName(At::kOurs) == "ours");
}

TEST("tame rules: a dragon our save brings tamed is asked for with no shout, once it is here and nobody else has it")
{
	TameRules::Taming one;
	CHECK(one.Look({ .named = true }, US, T0) == Do::kNothing);
	CHECK(one.State() == At::kOurs);
	CHECK(one.Look({ .named = true, .here = true }, US, T0) == Do::kNothing);  // a friend's game runs it, and it isn't shown as there yet
	CHECK(one.Look({ .named = true, .here = true, .settled = true }, US, T0 + 1s) == Do::kAsk);
	CHECK(!one.Refused());  // it can be asked for again
	CHECK(!one.Keeps());    // the session's yet
	CHECK(one.Look({ .named = true, .here = true, .settled = true }, US, T0 + 30s) == Do::kNothing);
	CHECK(one.Look({ .named = true, .here = true, .settled = true }, US, T0 + 31s) == Do::kAsk);
	CHECK(one.Look({ .named = true, .here = true, .settled = true, .tamedBy = THEM }, US, T0 + 90s) == Do::kNothing);
	CHECK(one.Look({ .named = true, .here = true, .settled = true }, US, T0 + 91s) == Do::kAsk);
	CHECK(one.Look({ .named = true, .dead = true, .here = true, .ours = true, .tamedBy = US }, US, T0 + 92s) == Do::kLetGo);
	CHECK(one.Look({ .named = true, .dead = true }, US, T0 + 100s) == Do::kNothing);  // a body in the quest
	CHECK(TameRules::DoName(Do::kLetGo) == "letgo");
	CHECK(TameRules::DoName(Do::kStill) == "still");
}

TEST("tame rules: out of our loaded world it is ours still and may be run elsewhere, and is taken back as it loads")
{
	const TameRules::Facts here{ .named = true, .here = true, .real = true, .ours = true, .tamedBy = US };
	TameRules::Taming      one;
	CHECK(one.Look(here, US, T0) == Do::kAsk);
	CHECK(one.Keeps());
	auto gone = here;
	gone.here = gone.real = gone.ours = false;
	CHECK(one.Look(gone, US, T0 + 10s) == Do::kNothing);
	CHECK(!one.Keeps());
	CHECK(one.Look(gone, US, T0 + 15s) == Do::kStill);
	CHECK(one.Look(gone, US, T0 + 20s) == Do::kNothing);
	CHECK(one.State() == At::kOurs);
	auto ridden = gone;
	ridden.ridden = true;
	(void)one.Look(ridden, US, T0 + 21s);
	CHECK(one.Keeps());
	auto back = here;
	back.real = back.ours = false;  // a friend's, shown as a copy, at first where we left it
	CHECK(one.Look(back, US, T0 + 26s) == Do::kNothing);
	CHECK(one.Look(back, US, T0 + 30s) == Do::kStill);
	CHECK(one.Look(back, US, T0 + 35s) == Do::kNothing);
	back.settled = true;
	CHECK(one.Look(back, US, T0 + 35500ms) == Do::kAsk);
	CHECK(one.Look(back, US, T0 + 36s) == Do::kNothing);
	CHECK(one.Look(back, US, T0 + 41s) == Do::kAsk);
	CHECK(one.Look(here, US, T0 + 52s) == Do::kNothing);
	CHECK(one.Look(here, US, T0 + 61s) == Do::kAsk);
}

TEST("tame rules: a copy that never comes to show its runner's dragon is asked for all the same, ten seconds after it loaded")
{
	TameRules::Taming one;
	TameRules::Facts  copy{ .named = true, .here = true, .tamedBy = US };
	CHECK(one.Look(copy, US, T0) == Do::kStill);
	CHECK(one.Look(copy, US, T0 + 9900ms) == Do::kNothing);
	CHECK(one.Look(copy, US, T0 + 10s) == Do::kAsk);
	CHECK(one.Look(copy, US, T0 + 12s) == Do::kNothing);
	CHECK(one.Look(copy, US, T0 + 15s) == Do::kAsk);
	auto gone = copy;
	gone.here = false;
	CHECK(one.Look(gone, US, T0 + 16s) == Do::kNothing);
	CHECK(one.Look(copy, US, T0 + 30s) == Do::kStill);  // loaded anew: from the start
	CHECK(one.Look(copy, US, T0 + 39s) == Do::kNothing);
	CHECK(one.Look(copy, US, T0 + 40s) == Do::kAsk);

	// one the session has as nobody's
	TameRules::Taming brought;
	copy.tamedBy = 0;
	CHECK(brought.Look(copy, US, T0) == Do::kNothing);
	CHECK(brought.Look(copy, US, T0 + 9900ms) == Do::kNothing);
	CHECK(brought.Look(copy, US, T0 + 10s) == Do::kAsk);
	CHECK(brought.Look(copy, US, T0 + 20s) == Do::kNothing);
	CHECK(brought.Look(copy, US, T0 + 40s) == Do::kAsk);
	copy.tamedBy = THEM;
	CHECK(brought.Look(copy, US, T0 + 90s) == Do::kNothing);
}

TEST("tame rules: one our own game made stays with it while it is ours, loaded or not, or a friend's copy would be a second one")
{
	const TameRules::Facts here{ .named = true, .here = true, .real = true, .ours = true, .spawn = true, .tamedBy = US };
	TameRules::Taming      one;
	(void)one.Look(here, US, T0);
	CHECK(one.Keeps());
	auto gone = here;
	gone.here = gone.real = false;
	(void)one.Look(gone, US, T0 + 1s);
	CHECK(one.Keeps());
	CHECK(one.Look(gone, US, T0 + 15s) == Do::kStill);
	CHECK(one.Keeps());
	auto over = gone;
	over.tamedBy = 0;  // the session ended it: a spawn as any other
	(void)one.Look(over, US, T0 + 16s);
	CHECK(!one.Keeps());
}

TEST("tame rules: a copy shows its runner's dragon once it is where they have it, with the health they have")
{
	CHECK(TameRules::AsRunners(0.0f, 0.4f, 0.4f));
	CHECK(TameRules::AsRunners(299.0f, 0.41f, 0.4f));
	CHECK(TameRules::AsRunners(299.0f, 0.39f, 0.4f));
	CHECK(!TameRules::AsRunners(301.0f, 0.4f, 0.4f));
	CHECK(!TameRules::AsRunners(0.0f, 1.0f, 0.4f));
	CHECK(!TameRules::AsRunners(0.0f, 0.3f, 0.4f));
	CHECK(!TameRules::AsRunners(0.0f, 1.0f, std::nullopt));
	CHECK(!TameRules::AsRunners(std::nullopt, 0.4f, 0.4f));
}

TEST("tame rules: one the session ended is asked for once more, and after a no only once our player rides it")
{
	const TameRules::Facts ours{ .named = true, .here = true, .real = true, .ours = true, .tamedBy = US };
	auto                   ended = ours;
	ended.tamedBy = 0;
	TameRules::Taming one;
	(void)one.Look(ours, US, T0);
	CHECK(one.Look(ended, US, T0 + 1s) == Do::kAsk);
	CHECK(!one.Keeps());
	CHECK(one.Refused());
	CHECK(!one.Refused());  // said once
	CHECK(one.Look(ended, US, T0 + 100s) == Do::kNothing);
	CHECK(one.State() == At::kOurs);  // our quest has it still
	auto on = ended;
	on.ridden = true;
	CHECK(one.Look(on, US, T0 + 101s) == Do::kAsk);
	CHECK(one.Look(ours, US, T0 + 102s) == Do::kNothing);

	TameRules::Taming theirs;
	(void)theirs.Look(ours, US, T0);
	auto taken = ended;
	taken.tamedBy = THEM;
	CHECK(theirs.Look(taken, US, T0 + 1s) == Do::kNothing);
	CHECK(theirs.Look(ended, US, T0 + 2s) == Do::kAsk);
}

TEST("tame rules: an effect the game itself refuses leaves nothing behind")
{
	const TameRules::Facts granted{ .here = true, .real = true, .ours = true, .tamedBy = US };
	TameRules::Taming      one;
	(void)one.Shouted(T0);
	(void)one.Look({}, US, T0);
	(void)one.Look(granted, US, T0 + 1s);
	REQUIRE(one.Look(granted, US, T0 + 1s) == Do::kBegin);
	one.Failed();
	CHECK(one.State() == At::kNone);
	CHECK(one.Look(granted, US, T0 + 3s) == Do::kLetGo);
}

TEST("npc rules: one that is kept is not let go of, for a menu, for a friend nearer to it, nor for who rides it")
{
	NpcRules::Facts facts;
	facts.owner = NpcRules::Owner::kUs;
	facts.ours = 9000.0f;
	facts.nearestFriend = 100.0f;
	const auto both = [&](auto a_change) {
		auto one = facts;
		a_change(one);
		const auto free = NpcRules::Decide(one, T0);
		one.kept = true;
		CHECK(NpcRules::Decide(one, T0) == NpcRules::Ask::kNone);
		return free;
	};
	CHECK(both([](auto&) {}) == NpcRules::Ask::kRelease);
	CHECK(both([](auto& a) { a.ours = 100.0f; a.stopped = 60s; }) == NpcRules::Ask::kRelease);
	CHECK(both([](auto& a) { a.ours = 100.0f; a.riddenThere = true; }) == NpcRules::Ask::kRelease);
}

TEST("effect rules: a person is won over once ours to run, and never as a friend's copy")
{
	using EffectRules::Win;
	using EffectRules::WinOver;
	CHECK(WinOver(false, true, true, true) == Win::kHere);
	CHECK(WinOver(false, false, false, false) == Win::kHere);
	CHECK(WinOver(true, true, true, true) == Win::kTake);
	CHECK(WinOver(true, false, true, true) == Win::kNowhere);
	CHECK(WinOver(true, true, false, true) == Win::kNowhere);
	CHECK(WinOver(true, true, true, false) == Win::kNowhere);
}

TEST("win over server: a friend's follower comes over at once, not one in a scene, nor a spawn")
{
	NpcBook::Book book;
	CHECK(book.Claim(1, { DRAGON, Why::kFollower }, T) == Outcome::kGranted);
	CHECK(book.Claim(2, { DRAGON, Why::kChange }, T + 1ms) == Outcome::kGranted);
	CHECK(book.Claim(1, { OTHER, Why::kHave }, T) == Outcome::kGranted);
	CHECK(book.Claim(1, { OTHER, Why::kScene }, T + 1s) == Outcome::kKept);
	CHECK(book.Claim(2, { OTHER, Why::kChange }, T + 2s) == Outcome::kRefused);
	CHECK(book.Claim(1, { SPAWN_OF_1, Why::kHave }, T) == Outcome::kGranted);
	CHECK(book.Claim(2, { SPAWN_OF_1, Why::kChange }, T + 60s) == Outcome::kRefused);
}

TEST("bot flags: --do takes a claim to tame a dragon, and to let it go")
{
	std::vector<BotScript::Action> a;
	CHECK(BotScript::FromFlag("--do", "1:claim:12345:tame;2:claim:12345:letgo;3:claim:12345:still", a) == BotScript::FlagResult::kAdded);
	REQUIRE(a.size() == 3);
	CHECK(a[0].flags == static_cast<std::uint8_t>(Why::kTame));
	CHECK(a[2].flags == static_cast<std::uint8_t>(Why::kStillTame));
	CHECK(a[1].flags == static_cast<std::uint8_t>(Why::kLetGo));
}
