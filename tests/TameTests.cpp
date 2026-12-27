#include "Test.h"

#include "FormTranslate.h"
#include "NpcBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "../bot/Script.h"
#include "game/TameRules.h"

#include <chrono>
#include <optional>
#include <string>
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
		std::uint32_t owner = 0;
		bool          tamed = false;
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
					out = Heard{ one.owner, std::ranges::find(msg->tamed, a_key) != msg->tamed.end() };
				}
			}
		}
		return out;
	}
}

TEST("tame book: the first to tame a dragon has it, over a fight and a hand-over just made, and nobody takes it")
{
	NpcBook::Book book;
	CHECK(book.Claim(1, { DRAGON, Why::kFight }, T) == Outcome::kGranted);
	CHECK(!book.Tamed(DRAGON, T));
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 1ms) == Outcome::kGranted);
	CHECK(book.Owner(DRAGON) == 2u);
	CHECK(book.Tamed(DRAGON, T + 1ms));
	for (const auto why : { Why::kHave, Why::kFight, Why::kFollower, Why::kCrime, Why::kChange, Why::kTame }) {
		CHECK(book.Claim(1, { DRAGON, why }, T + 20s) == Outcome::kRefused);
	}
	CHECK(book.Owner(DRAGON) == 2u);
	CHECK(book.Claim(2, { DRAGON, Why::kFight }, T + 20s) == Outcome::kKept);
	CHECK(book.Tamed(DRAGON, T + 20s));
	CHECK(book.Claim(1, { DRAGON, Why::kLetGo }, T + 21s) == Outcome::kIgnored);  // not theirs to let go
	CHECK(book.Claim(2, { DRAGON, Why::kLetGo }, T + 21s) == Outcome::kMarked);
	CHECK(book.Claim(2, { DRAGON, Why::kLetGo }, T + 21s) == Outcome::kIgnored);
	CHECK(!book.Tamed(DRAGON, T + 21s));
	CHECK(book.Owner(DRAGON) == 2u);
	CHECK(book.Claim(1, { DRAGON, Why::kTame }, T + 22s) == Outcome::kGranted);
}

TEST("tame book: the game that runs it asks too, says it again while it is tame, and is believed for 35 seconds after")
{
	NpcBook::Book book;
	CHECK(book.Claim(2, { DRAGON, Why::kHave }, T) == Outcome::kGranted);
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 1s) == Outcome::kMarked);
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 30s) == Outcome::kKept);
	CHECK(book.Claim(1, { DRAGON, Why::kFight }, T + 60s) == Outcome::kRefused);
	CHECK(book.Tamed(DRAGON, T + 64s));
	CHECK(!book.Tamed(DRAGON, T + 65s));
	CHECK(book.Claim(1, { DRAGON, Why::kFight }, T + 65s) == Outcome::kGranted);
	CHECK(!book.Tamed(DRAGON, T + 65s));
	static_assert(TameRules::TAME_EVERY * 2 < NpcBook::TAME_LAPSE);
}

TEST("tame book: a player has one at a time; one let go of whole, or whose player leaves, is anyone's")
{
	NpcBook::Book book;
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T) == Outcome::kGranted);  // nobody ran it
	CHECK(book.Claim(2, { OTHER, Why::kTame }, T + 1s) == Outcome::kRefused);
	CHECK(book.Owner(OTHER) == 0u);
	CHECK(book.Claim(1, { OTHER, Why::kTame }, T + 1s) == Outcome::kGranted);  // each their own
	CHECK(book.Claim(2, { DRAGON, Why::kRelease }, T + 2s) == Outcome::kReleased);
	CHECK(!book.Tamed(DRAGON, T + 2s));
	CHECK(book.Claim(2, { DRAGON, Why::kTame }, T + 3s) == Outcome::kGranted);
	CHECK(book.Leave(2).size() == 1);
	CHECK(book.Claim(3, { DRAGON, Why::kHave }, T + 4s) == Outcome::kGranted);
	CHECK(!book.Tamed(DRAGON, T + 4s));
}

TEST("tame book: not in a paired animation, nor in a scene of its runner's, nor another game's spawn")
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
	CHECK(book.Claim(1, { SPAWN_OF_1, Why::kTame }, T + 60s) == Outcome::kMarked);
}

TEST("tame messages: numbers, round trip, what is refused, and another load order's")
{
	static_assert(static_cast<std::uint8_t>(Why::kTame) == 8 && static_cast<std::uint8_t>(Why::kLetGo) == 9);
	const Protocol::NpcOwners said{ .owners = { { DRAGON, 2 }, { OTHER, 0 } }, .tamed = { DRAGON } };
	const auto                bytes = Protocol::Encode(said);
	CHECK(Protocol::DecodeNpcOwners(bytes) == said);
	for (std::size_t size = 0; size < bytes.size(); ++size) {
		CHECK(!Protocol::DecodeNpcOwners(std::span{ bytes }.first(size)));
	}
	auto bad = said;
	bad.tamed = { OTHER };  // nobody runs it
	CHECK(!Protocol::DecodeNpcOwners(Protocol::Encode(bad)));
	bad.tamed = { SPAWN_OF_1 };  // not named
	CHECK(!Protocol::DecodeNpcOwners(Protocol::Encode(bad)));

	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "Dragonborn.esm" }, session{ "Skyrim.esm", "Dragonborn.esm", "A.esp" };
	const FormIds::Mapper          edge(host, session);
	const auto                     there = FormTranslate::Translate(edge, FormTranslate::Way::kToLocal, Protocol::Encode(Protocol::NpcOwners{ .owners = { { { 0x01012345, 0 }, 2 } }, .tamed = { { 0x01012345, 0 } } }));
	const auto                     read = Protocol::DecodeNpcOwners(there.packet);
	REQUIRE(read);
	CHECK((read->tamed == std::vector{ DRAGON }));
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
	const Heard theirs{ 2, true };
	CHECK(Last(f, 1) == theirs);
	CHECK(Last(f, 2) == theirs);
	CHECK(Last(f, 3) == theirs);
	Claim(f, 1, Why::kFight);
	CHECK(Last(f, 1) == theirs);
	CHECK(!Last(f, 3));  // the answer is the asker's
	Join(f, 4);
	CHECK(Last(f, 4) == theirs);
	Claim(f, 2, Why::kLetGo);
	CHECK((Last(f, 1) == Heard{ 2, false }));
	CHECK((Last(f, 2) == Heard{ 2, false }));
	Claim(f, 3, Why::kTame);
	CHECK((Last(f, 3) == Heard{ 3, true }));
	f.fake->Drop(3);
	CHECK((Last(f, 1) == Heard{ 0, false }));
}

TEST("tame server: one somebody rides is not tamed under them, and shouts past the budget take nothing")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Claim(f, 1, Why::kHave);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rides{ .rides = { { .player = 1, .mount = DRAGON, .on = true } } }));
	(void)Last(f, 2);
	Claim(f, 2, Why::kTame);
	CHECK((Last(f, 2) == Heard{ 1, false }));
	Claim(f, 1, Why::kTame);  // its own rider may
	CHECK((Last(f, 1) == Heard{ 1, true }));

	Fixture g;
	Join(g, 1);
	Join(g, 2);
	Claim(g, 1, Why::kHave);
	int taken = 0;
	for (int i = 0; i < 12; ++i) {
		(void)Last(g, 2);
		Claim(g, 2, Why::kTame);
		taken += Last(g, 2) == Heard{ 2, true } ? 1 : 0;
		Claim(g, 2, Why::kRelease);
		Claim(g, 1, Why::kHave);
	}
	CHECK(taken >= 6);
	CHECK(taken < 10);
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
	facts.real = true;
	CHECK(one.Look(facts, US, T0 + 1s) == Do::kNothing);
	CHECK(one.State() == At::kAsked);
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
	const TameRules::Facts granted{ .real = true, .ours = true, .tamedBy = US };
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

	using TameRules::Refuses;
	CHECK(Refuses(THEM, THEM, true, US));    // theirs
	CHECK(Refuses(THEM, THEM, false, US));   // in a scene, or in a kill move
	CHECK(Refuses(0, 0, false, US));         // we have another
	CHECK(Refuses(US, US, false, US));       // ... and run this one
	CHECK(!Refuses(US, US, true, US));       // ours already, tamed now
	CHECK(!Refuses(THEM, US, true, US));
	CHECK(!Refuses(3, THEM, false, US));     // it changed hands while our word is on its way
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

TEST("tame rules: a dragon our save brings tamed is asked for with no shout, and asked for again while another has it")
{
	TameRules::Taming one;
	CHECK(one.Look({ .named = true, .real = true }, US, T0) == Do::kAsk);
	CHECK(one.State() == At::kOurs);
	CHECK(one.Look({ .named = true, .real = true, .tamedBy = THEM }, US, T0 + 29s) == Do::kNothing);
	CHECK(one.Look({ .named = true, .real = true, .tamedBy = THEM }, US, T0 + 30s) == Do::kAsk);
	CHECK(one.Look({ .named = true, .dead = true, .ours = true, .tamedBy = US }, US, T0 + 31s) == Do::kLetGo);
	CHECK(one.Look({ .named = true, .dead = true }, US, T0 + 40s) == Do::kNothing);  // a body in the quest
	CHECK(TameRules::DoName(Do::kLetGo) == "letgo");
}

TEST("bot flags: --do takes a claim to tame a dragon, and to let it go")
{
	std::vector<BotScript::Action> a;
	CHECK(BotScript::FromFlag("--do", "1:claim:12345:tame;2:claim:12345:letgo", a) == BotScript::FlagResult::kAdded);
	REQUIRE(a.size() == 2);
	CHECK(a[0].flags == static_cast<std::uint8_t>(Why::kTame));
	CHECK(a[1].flags == static_cast<std::uint8_t>(Why::kLetGo));
}
