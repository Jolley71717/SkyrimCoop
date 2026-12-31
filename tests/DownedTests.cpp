#include "Test.h"

#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/DownRules.h"

#include <chrono>
#include <optional>
#include <random>
#include <vector>

// A player brought down and helped up (docs/DESIGN.md, "Downed and helped up"): the messages, the server passing them
// on, and the rules of our own down, of helping a friend up and of a downed friend's stand-in.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using DownRules::Phase;
	using DownRules::Said;
	using Steady = std::chrono::steady_clock;

	// Our player in a session, standing, our flag on.
	DownRules::Facts Standing()
	{
		return DownRules::Facts{ .friends = true, .ours = true };
	}

	DownRules::Facts Down()
	{
		auto facts = Standing();
		facts.down = true;
		return facts;
	}

	template <class Msg>
	std::vector<Msg> SentTo(Fixture& a_f, PeerId a_peer, MT a_type, std::optional<Msg> (*a_decode)(std::span<const std::uint8_t>))
	{
		std::vector<Msg> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == a_type) {
				CHECK(sent.reliable);
				if (auto msg = a_decode(sent.data)) {
					out.push_back(*msg);
				}
			}
		}
		return out;
	}

	void AllIn(Fixture& a_f, PeerId a_count)
	{
		const char* names[] = { "Ada", "Bo", "Cy", "Di" };
		for (PeerId peer = 1; peer <= a_count; ++peer) {
			REQUIRE(a_f.Join(peer, Fixture::MakeHello(names[peer - 1])));
		}
		REQUIRE(a_f.fake->Settle());
		for (PeerId peer = 1; peer <= a_count; ++peer) {
			(void)a_f.fake->Take(peer);
		}
	}
}

TEST("downed: one who goes down in a duel gets up by themselves, with no save loaded over it")
{
	const auto       t0 = Steady::time_point{} + 1h;
	DownRules::Self  self;
	auto             facts = Down();
	facts.duel = true;
	facts.downFor = 45s;
	CHECK(self.Frame(facts, t0).wentDown);
	CHECK(self.InDuel());
	CHECK(self.SecondsLeft(t0) == 5);
	facts.duel = false;  // the server has said who won
	facts.noRecovery = true;
	CHECK(!self.Frame(facts, t0 + 4999ms).ownUp);
	const auto up = self.Frame(facts, t0 + 5s);
	CHECK(up.ownUp);
	CHECK(up.health);
	CHECK(up.recovery);
	CHECK(up.say);
	CHECK(!up.kill);
	CHECK(self.Now() == Phase::kGettingUp);
	CHECK(self.Says() == Said::kGettingUp);
	CHECK(!self.Help(t0 + 5s));  // on their way up
	CHECK(!self.Frame(facts, t0 + 6s).standUp);
	CHECK(self.Frame(facts, t0 + 6600ms).standUp);  // by hand when the engine does not, as a helped one
	facts.down = false;
	CHECK(self.Frame(facts, t0 + 7s).gotUp);
	CHECK(self.counts.ownUps == 1u);
	CHECK(self.counts.kills == 0u);
	// The next one, no duel: help is waited for.
	facts = Down();
	CHECK(self.Frame(facts, t0 + 60s).wentDown);
	CHECK(!self.InDuel());
	CHECK(!self.Frame(facts, t0 + 66s).ownUp);
	CHECK(self.SecondsLeft(t0 + 66s) == 39);
	CHECK(self.Frame(facts, t0 + 105s).kill);
}

TEST("downed: the winner can still help the one down in a duel, and a long frame never kills them")
{
	const auto      t0 = Steady::time_point{} + 1h;
	auto            facts = Down();
	facts.duel = true;
	DownRules::Self helped;
	(void)helped.Frame(facts, t0);
	CHECK(helped.Help(t0 + 2s));
	DownRules::Self late;
	(void)late.Frame(facts, t0);
	const auto step = late.Frame(facts, t0 + 120s);
	CHECK(step.ownUp);
	CHECK(!step.kill);
}

// ---- the messages ----

TEST("downed protocol: downs and helps read back as written, as messages 77 and 78 of protocol 27, and carry no forms")
{
	static_assert(Protocol::VERSION >= 27);
	static_assert(static_cast<std::uint8_t>(MT::kDowned) == 77);
	static_assert(static_cast<std::uint8_t>(MT::kHelpUp) == 78);
	static_assert(Protocol::DOWNED_STATES == DownRules::SAID_COUNT);
	for (const auto& down : { Protocol::Downed{ 2, 1, 45 }, Protocol::Downed{ 0, 2, 0 }, Protocol::Downed{ 3, 0, 0 }, Protocol::Downed{ 2, 1, 45, 0xFFFFFFF0u }, Protocol::Downed{ 2, 0, 0, 7 } }) {
		CHECK(Protocol::DecodeDowned(Protocol::Encode(down)) == down);
		CHECK(Protocol::PeekType(Protocol::Encode(down)) == MT::kDowned);
	}
	CHECK(Protocol::DecodeHelpUp(Protocol::Encode(Protocol::HelpUp{ 4 })) == Protocol::HelpUp{ 4 });
	CHECK(Protocol::PeekType(Protocol::Encode(Protocol::HelpUp{ 4 })) == MT::kHelpUp);
	CHECK(!FormTranslate::CarriesForms(MT::kDowned));
	CHECK(!FormTranslate::CarriesForms(MT::kHelpUp));
}

TEST("downed protocol: a state past the last, seconds left while not waiting, a help of nobody, or a byte too many are refused")
{
	CHECK(!Protocol::DecodeDowned(Protocol::Encode(Protocol::Downed{ 1, 3, 0 })));
	CHECK(!Protocol::DecodeDowned(Protocol::Encode(Protocol::Downed{ 1, 0, 5 })));
	CHECK(!Protocol::DecodeDowned(Protocol::Encode(Protocol::Downed{ 1, 2, 5 })));
	CHECK(!Protocol::DecodeHelpUp(Protocol::Encode(Protocol::HelpUp{ 0 })));
	auto down = Protocol::Encode(Protocol::Downed{ 1, 1, 10 });
	down.push_back(0);
	CHECK(!Protocol::DecodeDowned(down));
	auto help = Protocol::Encode(Protocol::HelpUp{ 1 });
	help.pop_back();
	CHECK(!Protocol::DecodeHelpUp(help));
}

TEST("downed protocol: a down says when it was so, on the clock its player's kill moves are said by")
{
	const auto t0 = std::chrono::steady_clock::time_point{} + std::chrono::milliseconds(5000);
	const auto move = Protocol::Pair{ .sentMs = Protocol::SentMs(t0) };
	const auto before = Protocol::Downed{ .state = 1, .secondsLeft = 45, .sentMs = Protocol::SentMs(t0 - std::chrono::milliseconds(1)) };
	const auto after = Protocol::Downed{ .state = 0, .sentMs = Protocol::SentMs(t0 + std::chrono::milliseconds(1)) };
	CHECK(!Protocol::SentAfter(before.sentMs, move.sentMs));
	CHECK(Protocol::SentAfter(after.sentMs, move.sentMs));
	CHECK(!Protocol::SentAfter(move.sentMs, move.sentMs));
	CHECK(Protocol::SentAfter(5, 0xFFFFFFF0u));  // the clock started over between them
	CHECK(!Protocol::SentAfter(0xFFFFFFF0u, 5));
	CHECK(!Protocol::SentAfter(0, 5));  // not known
	CHECK(!Protocol::SentAfter(5, 0));
}

// ---- the host's rule ----

TEST("downed rules: the wait for help is the host's, and one changed while a player is down counts at once")
{
	for (const auto wait : { 15s, 45s, 300s }) {
		DownRules::Self self;
		auto            facts = Down();
		facts.downFor = wait;
		const auto t = DownRules::Clock::time_point{ 1000s };
		(void)self.Frame(facts, t);
		REQUIRE(self.Now() == DownRules::Phase::kDown);
		CHECK(self.SecondsLeft(t) == static_cast<int>(wait.count()));
		(void)self.Frame(facts, t + wait - 1s);
		CHECK(self.Now() == DownRules::Phase::kDown);
		(void)self.Frame(facts, t + wait);
		CHECK(self.Now() == DownRules::Phase::kBledOut);
	}
	DownRules::Self self;
	auto            facts = Down();
	const auto      t = DownRules::Clock::time_point{ 1000s };
	(void)self.Frame(facts, t);
	facts.downFor = 120s;
	(void)self.Frame(facts, t + 60s);
	CHECK(self.Now() == DownRules::Phase::kDown);
	CHECK(self.SecondsLeft(t + 60s) == 60);
}

// ---- the server ----

TEST("downed server: a down goes to the others with the sender named, a waiting one is kept for a joiner, an up ends it")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(2, Protocol::Encode(Protocol::Downed{ .player = 99, .state = 1, .secondsLeft = 45, .sentMs = 1234 }));
	REQUIRE(f.fake->Settle());
	auto got = SentTo<Protocol::Downed>(f, 1, MT::kDowned, Protocol::DecodeDowned);
	REQUIRE(got.size() == 1u);
	CHECK((got[0] == Protocol::Downed{ 2, 1, 45, 1234 }));
	CHECK(SentTo<Protocol::Downed>(f, 2, MT::kDowned, Protocol::DecodeDowned).empty());  // not back to its sender
	CHECK(f.LoggedSoon("server: player 2 is down, waiting for help"));

	// A joiner hears Bo is down.
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	got = SentTo<Protocol::Downed>(f, 3, MT::kDowned, Protocol::DecodeDowned);
	REQUIRE(got.size() == 1u);
	CHECK(got[0].player == 2u);
	CHECK(got[0].sentMs == 1234u);  // as Bo's game said it, not when the joiner came

	// Bo is up: everyone hears, and the next joiner hears nothing.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Downed{ .state = 0 }));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 3 } }) {
		got = SentTo<Protocol::Downed>(f, peer, MT::kDowned, Protocol::DecodeDowned);
		REQUIRE(got.size() == 1u);
		CHECK((got[0] == Protocol::Downed{ 2, 0, 0 }));
	}
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	CHECK(SentTo<Protocol::Downed>(f, 4, MT::kDowned, Protocol::DecodeDowned).empty());
}

TEST("downed server: an up that ends no kept down is not passed on, so a client saying up in a loop reaches nobody")
{
	Fixture f;
	AllIn(f, 2);
	for (int i = 0; i < 50; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::Downed{ .state = 0 }));
	}
	REQUIRE(f.fake->Settle());
	CHECK(SentTo<Protocol::Downed>(f, 1, MT::kDowned, Protocol::DecodeDowned).empty());
	// A down, then ups: the first up ends it and goes; the rest end nothing.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Downed{ .state = 1, .secondsLeft = 45 }));
	for (int i = 0; i < 20; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::Downed{ .state = 0 }));
	}
	REQUIRE(f.fake->Settle());
	const auto got = SentTo<Protocol::Downed>(f, 1, MT::kDowned, Protocol::DecodeDowned);
	REQUIRE(got.size() == 2u);
	CHECK(got[0].state == 1u);
	CHECK(got[1].state == 0u);
}

TEST("downed server: a help goes to the downed player alone, the helper named; never one's own, nor to one not waiting")
{
	Fixture f;
	AllIn(f, 3);
	// Nobody is down: Ada's help for Bo goes nowhere.
	f.fake->Deliver(1, Protocol::Encode(Protocol::HelpUp{ 2 }));
	REQUIRE(f.fake->Settle());
	CHECK(SentTo<Protocol::HelpUp>(f, 2, MT::kHelpUp, Protocol::DecodeHelpUp).empty());
	CHECK(f.LoggedSoon("server: player 1's help for player 2 dropped (not waiting for help)"));

	f.fake->Deliver(2, Protocol::Encode(Protocol::Downed{ .state = 1, .secondsLeft = 40 }));
	REQUIRE(f.fake->Settle());
	for (PeerId peer = 1; peer <= 3; ++peer) {
		(void)f.fake->Take(peer);
	}
	// Bo helping himself, and a help for a player who is not there: nothing.
	f.fake->Deliver(2, Protocol::Encode(Protocol::HelpUp{ 2 }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HelpUp{ 7 }));
	REQUIRE(f.fake->Settle());
	CHECK(SentTo<Protocol::HelpUp>(f, 2, MT::kHelpUp, Protocol::DecodeHelpUp).empty());
	CHECK(f.LoggedSoon("server: player 2's help for player 2 dropped (itself)"));
	CHECK(f.LoggedSoon("server: player 1's help for player 7 dropped (no such player)"));

	// Ada helps Bo: Bo alone hears it, Ada named.
	f.fake->Deliver(1, Protocol::Encode(Protocol::HelpUp{ 2 }));
	REQUIRE(f.fake->Settle());
	const auto got = SentTo<Protocol::HelpUp>(f, 2, MT::kHelpUp, Protocol::DecodeHelpUp);
	REQUIRE(got.size() == 1u);
	CHECK(got[0].player == 1u);
	CHECK(SentTo<Protocol::HelpUp>(f, 3, MT::kHelpUp, Protocol::DecodeHelpUp).empty());

	// Bo getting up: Cy's late help goes nowhere.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Downed{ .state = 2 }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	f.fake->Deliver(3, Protocol::Encode(Protocol::HelpUp{ 2 }));
	REQUIRE(f.fake->Settle());
	CHECK(SentTo<Protocol::HelpUp>(f, 2, MT::kHelpUp, Protocol::DecodeHelpUp).empty());
}

// ---- our own down ----

TEST("downed rules: our flag is on while a friend is here and nothing else makes us essential, off alone or when dead")
{
	DownRules::Self self;
	const auto      t = Steady::now();
	auto            facts = DownRules::Facts{ .friends = true };
	CHECK(self.Frame(facts, t).essential == std::optional<bool>{ true });
	facts.ours = true;
	CHECK(!self.Frame(facts, t + 10ms).essential);
	facts.friends = false;  // alone again
	CHECK(self.Frame(facts, t + 20ms).essential == std::optional<bool>{ false });
	facts = DownRules::Facts{ .friends = true, .elsewise = true };  // a quest's essential: never ours too
	CHECK(!self.Frame(facts, t + 30ms).essential);
	facts = DownRules::Facts{ .friends = true, .ours = true, .elsewise = true };
	CHECK(self.Frame(facts, t + 40ms).essential == std::optional<bool>{ false });
	facts = DownRules::Facts{ .friends = true, .dead = true };
	CHECK(!self.Frame(facts, t + 50ms).essential);
	CHECK(self.Now() == Phase::kUp);
}

TEST("downed rules: brought down by ours, we wait; a help gets us up with the engine's own get-up, said each step")
{
	DownRules::Self self;
	const auto      t = Steady::now();
	(void)self.Frame(Standing(), t);
	auto step = self.Frame(Down(), t + 100ms);
	CHECK(step.wentDown);
	CHECK(step.noRecovery);
	CHECK(step.say);
	CHECK(self.Says() == Said::kWaiting);
	CHECK(self.WaitsForHelp());
	CHECK(self.SecondsLeft(t + 100ms) == 45);
	CHECK(self.SecondsLeft(t + 10100ms) == 35);

	// A friend's help: taken once, a second does nothing.
	CHECK(self.Help(t + 5s));
	CHECK(!self.Help(t + 5100ms));
	CHECK(self.counts.helpsRefused == 1u);
	CHECK(self.Says() == Said::kGettingUp);
	CHECK(self.TakeHelpPending());
	CHECK(!self.TakeHelpPending());
	// Still down for a moment: nothing by hand before GET_UP_WAIT.
	step = self.Frame(Down(), t + 5100ms);
	CHECK(!step.standUp);
	CHECK(!step.kill);
	// Up: said, the engine's recovery let be again.
	step = self.Frame(Standing(), t + 5600ms);
	CHECK(step.gotUp);
	CHECK(step.recovery);
	CHECK(step.say);
	CHECK(self.Says() == Said::kUp);
	CHECK(self.counts.gotUp == 1u);
	CHECK(self.counts.downs == 1u);
}

TEST("downed rules: a get-up the engine does not finish is done by hand, again each second, and never leaves us down")
{
	DownRules::Self self;
	auto            t = Steady::now();
	(void)self.Frame(Standing(), t);
	(void)self.Frame(Down(), t);
	CHECK(self.Help(t));
	std::size_t byHand = 0;
	bool        bled = false;
	for (int i = 1; i <= 2200 && !bled; ++i) {
		t += 10ms;
		const auto step = self.Frame(Down(), t);
		byHand += step.standUp ? 1 : 0;
		if (step.standUp) {
			CHECK(step.health);
		}
		bled = step.kill;
	}
	// First by hand at 1.5 s of play, then once a second until 20 s: about 19, then the bleed-out's death.
	CHECK(byHand >= 17u);
	CHECK(byHand <= 20u);
	CHECK(bled);
	CHECK(self.Now() == Phase::kBledOut);
	CHECK(self.counts.neverUp == 1u);
}

TEST("downed rules: menus stop the get-up's time, not the wait's (the friends' games go on)")
{
	DownRules::Self self;
	auto            t = Steady::now();
	(void)self.Frame(Standing(), t);
	(void)self.Frame(Down(), t);
	auto paused = Down();
	paused.paused = true;
	// 50 s in a menu while waiting: bled out all the same.
	bool killed = false;
	for (int i = 0; i < 50 && !killed; ++i) {
		t += 1s;
		killed = self.Frame(paused, t).kill;
	}
	CHECK(killed);

	DownRules::Self other;
	t = Steady::now();
	(void)other.Frame(Standing(), t);
	(void)other.Frame(Down(), t);
	CHECK(other.Help(t));
	// A minute in a menu while getting up: no stand-up by hand, no death.
	for (int i = 0; i < 60; ++i) {
		t += 1s;
		const auto step = other.Frame(paused, t);
		CHECK(!step.kill);
		CHECK(!step.standUp);
	}
	CHECK(other.Now() == Phase::kGettingUp);
}

TEST("downed rules: no help in time: our flag off and the kill, tried again every 2 s until it takes; friends leaving end nothing")
{
	DownRules::Self self;
	auto            t = Steady::now();
	(void)self.Frame(Standing(), t);
	(void)self.Frame(Down(), t);
	auto alone = Down();
	alone.friends = false;  // they left: the down goes on its clock (one may come back)
	for (int i = 0; i < 44; ++i) {
		t += 1s;
		const auto step = self.Frame(alone, t);
		CHECK(!step.kill);
		CHECK(!step.essential || *step.essential);
	}
	CHECK(self.SecondsLeft(t) == 1);
	t += 1s;
	auto step = self.Frame(Down(), t);
	CHECK(step.kill);
	CHECK(step.essential == std::optional<bool>{ false });
	CHECK(step.say);
	CHECK(self.Says() == Said::kUp);
	CHECK(self.counts.bledOut == 1u);
	// The kill did not take; our flag is off (no "ours" any more): tried again after 2 s, never ours again.
	auto notTaken = Down();
	notTaken.ours = false;
	CHECK(!self.Frame(notTaken, t + 1s).kill);
	step = self.Frame(notTaken, t + 2s);
	CHECK(step.kill);
	CHECK(!step.essential || !*step.essential);
	// Dead: nothing more (the game loads the save).
	auto dead = notTaken;
	dead.dead = true;
	dead.down = false;
	step = self.Frame(dead, t + 10s);
	CHECK(!step.kill);
	CHECK(!step.essential);
	// The load: up, and our flag judged again.
	self.Forget();
	CHECK(self.Frame(DownRules::Facts{ .friends = true }, t + 20s).essential == std::optional<bool>{ true });
}

TEST("downed rules: reminders of the seconds left at 30 and 10, once each, and the down said again every 5 s")
{
	DownRules::Self self;
	auto            t = Steady::now();
	(void)self.Frame(Standing(), t);
	(void)self.Frame(Down(), t);
	std::vector<int> reminded;
	std::size_t      said = 0;
	for (int i = 0; i < 440; ++i) {
		t += 100ms;
		const auto step = self.Frame(Down(), t);
		if (step.remind != 0) {
			reminded.push_back(step.remind);
		}
		said += step.say ? 1 : 0;
	}
	CHECK(reminded == std::vector<int>({ 30, 10 }));
	CHECK(said >= 8u);
	CHECK(said <= 9u);
}

TEST("downed rules: stood up by another path while down is up; a save that took our flag off has it back; a script's kill ends it")
{
	DownRules::Self self;
	auto            t = Steady::now();
	(void)self.Frame(Standing(), t);
	(void)self.Frame(Down(), t);
	auto saved = Down();
	saved.ours = false;  // BeforeSave took it off
	CHECK(self.Frame(saved, t + 1s).essential == std::optional<bool>{ true });
	auto step = self.Frame(Standing(), t + 2s);  // a console's resurrect
	CHECK(step.gotUp);
	CHECK(self.counts.upElsewise == 1u);
	CHECK(self.Now() == Phase::kUp);

	(void)self.Frame(Down(), t + 3s);
	auto dead = Down();
	dead.dead = true;
	step = self.Frame(dead, t + 4s);
	CHECK(self.Now() == Phase::kBledOut);
	CHECK(step.say);
	// A down that another flag began (a quest's essential) is the engine's own: never ours.
	DownRules::Self quest;
	auto            questDown = DownRules::Facts{ .friends = true, .elsewise = true, .down = true };
	step = quest.Frame(questDown, t);
	CHECK(!step.wentDown);
	CHECK(quest.Now() == Phase::kUp);
}

TEST("downed rules: a save made while down, loaded, is a down no flag holds: stood up after 1.5 s of play, never a fresh down")
{
	for (const bool friends : { true, false }) {
		DownRules::Self self;
		auto            t = Steady::now();
		(void)self.Frame(Standing(), t);
		(void)self.Frame(Down(), t);
		REQUIRE(self.Now() == Phase::kDown);
		// The load: our flags were off for the save, which holds the engine's bleedout.
		self.Forget();
		const auto loaded = DownRules::Facts{ .friends = friends, .down = true };
		auto       step = self.Frame(loaded, t + 10s);
		CHECK(!step.essential);  // never ours again: that would be a fresh 45 s down, and a death that loads this save
		CHECK(!step.wentDown);
		CHECK(!step.standUp);
		// A menu's time does not count.
		auto paused = loaded;
		paused.paused = true;
		CHECK(!self.Frame(paused, t + 11s).standUp);
		CHECK(!self.Frame(loaded, t + 12s).standUp);
		CHECK(!self.Frame(loaded, t + 12400ms).standUp);
		step = self.Frame(loaded, t + 12600ms);
		CHECK(step.standUp);
		CHECK(step.flagless);
		CHECK(step.health);
		CHECK(step.recovery);
		CHECK(step.say);
		CHECK(!step.kill);
		CHECK(self.Now() == Phase::kGettingUp);
		CHECK(self.Says() == Said::kGettingUp);  // nobody helps one getting up
		CHECK(self.counts.flagless == 1u);
		CHECK(self.counts.downs == 1u);
		// Still down: stood up again each second, and kept from dying meanwhile.
		step = self.Frame(loaded, t + 13700ms);
		CHECK(step.standUp);
		CHECK(step.essential == std::optional<bool>{ true });
		// Up: said, and our flag judged again as ever.
		step = self.Frame(DownRules::Facts{ .friends = friends, .ours = true }, t + 14s);
		CHECK(step.gotUp);
		CHECK(self.Now() == Phase::kUp);
		step = self.Frame(DownRules::Facts{ .friends = friends, .ours = true }, t + 15s);
		CHECK((step.essential.has_value() == !friends));
	}
	// One that never gets up ends in the bleed-out's death, never left there.
	DownRules::Self stuck;
	auto            t = Steady::now();
	stuck.Forget();
	const auto loaded = DownRules::Facts{ .friends = true, .down = true };
	bool       killed = false;
	for (int i = 0; i < 400 && !killed; ++i) {
		t += 100ms;
		auto facts = loaded;
		facts.ours = stuck.Now() == Phase::kGettingUp;
		killed = stuck.Frame(facts, t).kill;
	}
	CHECK(killed);
	CHECK(stuck.counts.neverUp == 1u);
	// A down another flag holds (a quest's essential, another mod's) is that flag's: never stood up by us.
	DownRules::Self quest;
	quest.Forget();
	const auto theirs = DownRules::Facts{ .friends = true, .elsewise = true, .down = true };
	for (int i = 0; i < 100; ++i) {
		const auto step = quest.Frame(theirs, t + std::chrono::milliseconds(100 * i));
		CHECK(!step.standUp);
		CHECK(!step.essential);
	}
	CHECK(quest.Now() == Phase::kUp);
}

TEST("downed rules: a mark that no quest answers for is taken while a friend is here; a quest's and our own are left")
{
	using DownRules::HolderOf;
	using DownRules::Holder;
	using DownRules::Marks;
	CHECK(HolderOf(Marks{}) == Holder::kNobody);
	CHECK(HolderOf(Marks{ .baseEssential = true, .actorEssential = true, .baseOurs = true, .actorOurs = true }) == Holder::kNobody);
	// Another co-op mod's, left in the save: on the base, on the actor, or both; protected is never ours.
	for (const auto& left : { Marks{ .baseEssential = true }, Marks{ .actorEssential = true }, Marks{ .baseEssential = true, .actorEssential = true }, Marks{ .baseProtected = true },
			 Marks{ .actorProtected = true }, Marks{ .baseEssential = true, .actorEssential = true, .actorOurs = true },
			 Marks{ .baseEssential = true, .actorEssential = true, .actorProtected = true, .baseOurs = true, .actorOurs = true } }) {
		CHECK(HolderOf(left) == Holder::kStray);
		CHECK(DownRules::TakesMark(true, left));
		CHECK(!DownRules::TakesMark(false, left));  // alone nothing changes
		auto quest = left;  // a brawl, a first night as a werewolf
		quest.questHolds = true;
		CHECK(HolderOf(quest) == Holder::kQuest);
		CHECK(!DownRules::TakesMark(true, quest));
	}
	CHECK(HolderOf(Marks{ .baseEssential = true, .actorEssential = true, .baseOurs = true, .actorOurs = true, .questHolds = true }) == Holder::kNobody);  // ours came first
	// Turned off by the console while ours stood on the same bit: not given back.
	CHECK(DownRules::Cured(Marks{ .actorEssential = true, .baseOurs = true, .actorOurs = true }));
	CHECK(!DownRules::Cured(Marks{ .baseEssential = true, .actorEssential = true, .baseOurs = true, .actorOurs = true }));
	CHECK(!DownRules::Cured(Marks{}));
	// No down would end with the engine's recovery off, a quest's neither.
	CHECK(DownRules::TakesNoRecovery(true, true, false));
	CHECK(!DownRules::TakesNoRecovery(true, true, true));
	CHECK(!DownRules::TakesNoRecovery(false, true, false));
	CHECK(!DownRules::TakesNoRecovery(true, false, false));
}

TEST("downed rules: with a stray mark taken, a killing blow is a down like any other: said, waited out, helped or ended")
{
	const auto marks = DownRules::Marks{ .baseEssential = true, .actorEssential = true };
	REQUIRE(DownRules::TakesMark(true, marks));
	// As Downed::Frame does it: taken off first, then the facts are read.
	const auto after = DownRules::Marks{};
	auto       facts = DownRules::Facts{ .friends = true, .elsewise = DownRules::HolderOf(after) != DownRules::Holder::kNobody };
	DownRules::Self self;
	const auto      t = Steady::now();
	CHECK(self.Frame(facts, t).essential == std::optional<bool>{ true });
	const auto step = self.Frame(Down(), t + 1s);
	CHECK(step.wentDown);
	CHECK(step.say);
	CHECK(self.Says() == Said::kWaiting);
	CHECK(self.Help(t + 5s));
	CHECK(self.Says() == Said::kGettingUp);
	DownRules::Self alone;  // nobody comes: it ends
	(void)alone.Frame(facts, t);
	(void)alone.Frame(Down(), t + 1s);
	CHECK(alone.Frame(Down(), t + 47s).kill);
	// Already lying there as the friend comes (the mark gone, no flag of ours yet): stood up.
	DownRules::Self lying;
	facts.down = true;
	(void)lying.Frame(facts, t);
	(void)lying.Frame(facts, t + 1s);
	CHECK(lying.Frame(facts, t + 2s).standUp);
}

TEST("downed rules: a save took our no-recovery flag off while down: the next frame puts it back")
{
	DownRules::Self self;
	auto            t = Steady::now();
	(void)self.Frame(Standing(), t);
	auto down = Down();
	(void)self.Frame(down, t);
	down.noRecovery = true;
	CHECK(!self.Frame(down, t + 1s).noRecovery);
	auto saved = Down();  // both off for the save
	saved.ours = false;
	const auto step = self.Frame(saved, t + 2s);
	CHECK(step.noRecovery);
	CHECK(step.essential == std::optional<bool>{ true });
	// Getting up, the engine's recovery is let be: never put back then.
	CHECK(self.Help(t + 3s));
	CHECK(!self.Frame(saved, t + 3100ms).noRecovery);
}

TEST("downed rules: a bleedout camera with nobody down is ended after a second, again every 2 s while it stays")
{
	DownRules::Self self;
	auto            t = Steady::now();
	auto            facts = Standing();
	facts.bleedCamera = true;
	CHECK(!self.Frame(facts, t).fixCamera);
	CHECK(!self.Frame(facts, t + 500ms).fixCamera);
	CHECK(self.Frame(facts, t + 1s).fixCamera);
	CHECK(!self.Frame(facts, t + 2s).fixCamera);
	CHECK(self.Frame(facts, t + 3s).fixCamera);
	// While down it is the down's own camera.
	auto down = Down();
	down.bleedCamera = true;
	CHECK(!self.Frame(down, t + 10s).fixCamera);
	CHECK(!self.Frame(down, t + 20s).fixCamera);
}

TEST("downed rules: a bleedout camera that stays is ended three times at most, then said once and left")
{
	DownRules::Self self;
	auto            t = Steady::now();
	auto            facts = Standing();
	facts.bleedCamera = true;
	int fixes = 0, stuck = 0;
	for (int s = 0; s <= 60; ++s) {
		const auto step = self.Frame(facts, t + std::chrono::seconds{ s });
		fixes += step.fixCamera;
		stuck += step.cameraStuck;
	}
	CHECK(fixes == DownRules::CAMERA_TRIES);
	CHECK(stuck == 1);
	CHECK(self.counts.cameraFixes == static_cast<std::uint64_t>(DownRules::CAMERA_TRIES));
	CHECK(self.counts.camerasStuck == 1);
	// It ended, then came again: a new stray, its tries anew.
	auto clear = Standing();
	CHECK(!self.Frame(clear, t + 61s).fixCamera);
	CHECK(!self.Frame(facts, t + 62s).fixCamera);
	CHECK(self.Frame(facts, t + 64s).fixCamera);
}

TEST("downed rules: 2000 random frames never leave us down past the bleed-out with nobody acting, nor with our flag on alone and up")
{
	std::mt19937 rng{ 7 };
	for (int run = 0; run < 50; ++run) {
		DownRules::Self self;
		auto            t = Steady::now();
		bool            down = false;
		bool            ours = false;
		bool            dead = false;
		std::optional<Steady::time_point> downSince;
		for (int i = 0; i < 2000; ++i) {
			t += std::chrono::milliseconds(10 + rng() % 200);
			DownRules::Facts facts{ .friends = rng() % 4 != 0, .ours = ours, .down = down, .dead = dead, .paused = rng() % 10 == 0 };
			const auto       step = self.Frame(facts, t);
			if (step.essential) {
				ours = *step.essential;
			}
			if (rng() % 50 == 0 && self.Now() == Phase::kDown) {
				(void)self.Help(t);
			}
			// The world: a lethal blow now and then (down when ours, dead when not), the engine's get-up after help,
			// a kill that takes now and then, a load after a death.
			if (!down && !dead && rng() % 40 == 0) {
				(ours ? down : dead) = true;
			}
			if (step.kill && rng() % 2 == 0) {
				down = false;
				dead = true;
			}
			if ((step.standUp || self.Now() == Phase::kGettingUp) && down && rng() % 5 == 0) {
				down = false;
			}
			if (dead && rng() % 20 == 0) {
				dead = false;
				self.Forget();
			}
			// Now and then a save made while down is loaded: our flags were off for it, the bleedout is in it.
			if (down && rng() % 300 == 0) {
				ours = false;
				self.Forget();
			}
			if (down) {
				downSince = downSince.value_or(t);
				// A down never outlives the bleed-out (and a get-up's most) by more than the kill retries.
				CHECK(t - *downSince < DownRules::BLEED_OUT + DownRules::GET_UP_MAX + 2min);
			} else {
				downSince.reset();
			}
			if (self.Now() == Phase::kUp && !down && !dead && !facts.friends && step.essential) {
				CHECK(!*step.essential);
			}
		}
	}
}

// ---- helping a friend up ----

TEST("downed helper: near a friend who waits for 2 s is a help, not again for 3 s; away, unable or not waiting starts again")
{
	DownRules::Helper helper;
	const auto        t = Steady::now();
	CHECK(!helper.Frame(true, true, 200.0f, t));
	CHECK(!helper.Frame(true, true, 200.0f, t + 1s));
	CHECK(helper.Frame(true, true, 299.0f, t + 2s));
	CHECK(!helper.Frame(true, true, 200.0f, t + 3s));
	CHECK(helper.Frame(true, true, 200.0f, t + 5s));  // still waits: asked again
	CHECK(helper.sent == 2u);
	// Away: the time starts again.
	DownRules::Helper away;
	CHECK(!away.Frame(true, true, 200.0f, t));
	CHECK(!away.Frame(true, true, 400.0f, t + 1s));
	CHECK(!away.Frame(true, true, 200.0f, t + 2s));
	CHECK(!away.Frame(true, true, 200.0f, t + 3s));
	CHECK(away.Frame(true, true, 200.0f, t + 4s));
	// No stand-in here, unable (down ourselves, in a menu), or the friend not waiting: never.
	DownRules::Helper never;
	for (int i = 0; i < 10; ++i) {
		CHECK(!never.Frame(true, true, std::nullopt, t + i * 1s));
		CHECK(!never.Frame(true, false, 100.0f, t + i * 1s + 100ms));
		CHECK(!never.Frame(false, true, 100.0f, t + i * 1s + 200ms));
	}
	CHECK(never.sent == 0u);
}

TEST("downed helper: an approach that ends before its help says why, once")
{
	using Off = DownRules::Helper::Off;
	DownRules::Helper helper;
	const auto        t = Steady::now();
	CHECK(helper.TakeEnded() == Off::kNone);
	CHECK(!helper.Frame(true, true, 200.0f, t));
	CHECK(!helper.Frame(true, true, std::nullopt, t + 1s));  // the stand-in taken away
	CHECK(helper.TakeEnded() == Off::kNoStandIn);
	CHECK(helper.TakeEnded() == Off::kNone);
	CHECK(!helper.Frame(true, true, std::nullopt, t + 1500ms));  // no approach to end
	CHECK(helper.TakeEnded() == Off::kNone);
	CHECK(!helper.Frame(true, true, 200.0f, t + 2s));
	CHECK(!helper.Frame(true, false, 200.0f, t + 3s));
	CHECK(helper.TakeEnded() == Off::kUnable);
	CHECK(!helper.Frame(true, true, 200.0f, t + 4s));
	CHECK(!helper.Frame(true, true, 400.0f, t + 5s));
	CHECK(!helper.Frame(true, true, 200.0f, t + 6s));
	CHECK(!helper.Frame(false, true, 200.0f, t + 7s));
	CHECK(helper.approaches == 4u);
	CHECK(helper.EndedBy(Off::kFar) == 1u);
	CHECK(helper.EndedBy(Off::kNoStandIn) == 1u);
	CHECK(helper.EndedBy(Off::kUnable) == 1u);
	CHECK(helper.EndedBy(Off::kNotWaiting) == 1u);
	CHECK(DownRules::Helper::OffName(Off::kFar) == "far");
}

// ---- a downed friend's stand-in ----

TEST("downed stand-in: kneels while its friend is down and gets up with them; a new stand-in is asked again; a refusal asked again, soon and then slower")
{
	using DownRules::Kneel;
	using DownRules::Said;
	constexpr DownRules::StandInBody BODY{ .graph = 0x1000, .attached = true };
	DownRules::StandInKneel kneel;
	const auto              t = Steady::now();
	CHECK(kneel.Frame(Said::kUp, 0x101, BODY, t) == Kneel::kNothing);
	CHECK(kneel.Frame(Said::kWaiting, 0x101, BODY, t) == Kneel::kStart);
	kneel.Took(true);
	CHECK(kneel.Kneeling());
	CHECK(kneel.Frame(Said::kWaiting, 0x101, BODY, t + 2s) == Kneel::kNothing);
	CHECK(kneel.Frame(Said::kUp, 0x101, BODY, t + 3s) == Kneel::kStop);
	kneel.Took(true);
	CHECK(kneel.Frame(Said::kUp, 0x101, BODY, t + 4s) == Kneel::kNothing);
	// Placed again while down: the new one kneels too.
	CHECK(kneel.Frame(Said::kWaiting, 0x101, BODY, t + 5s) == Kneel::kStart);
	kneel.Took(true);
	CHECK(kneel.Frame(Said::kWaiting, 0x202, BODY, t + 6s) == Kneel::kStart);
	kneel.Took(false);
	// Turned away: again each second, KNEEL_TRIES times, then every KNEEL_LATE.
	std::size_t asked = 1;
	for (int i = 1; i <= 20; ++i) {
		const auto what = kneel.Frame(Said::kWaiting, 0x202, BODY, t + 6s + i * 500ms);
		if (what == Kneel::kStart) {
			++asked;
			kneel.Took(false);
		}
	}
	CHECK(asked == DownRules::KNEEL_TRIES + 1);
	CHECK(kneel.turnedAway == DownRules::KNEEL_TRIES + 1);
	CHECK(!kneel.Kneeling());  // it never took it
	// Gone: nothing, and a stand-in placed later while its friend is up does nothing.
	CHECK(kneel.Frame(Said::kWaiting, 0, BODY, t + 30s) == Kneel::kNothing);
	CHECK(!kneel.Kneeling());
	CHECK(kneel.Frame(Said::kUp, 0x303, BODY, t + 31s) == Kneel::kNothing);
}

TEST("downed stand-in: a graph busy for longer than the quick tries still hears of a down and of an up, for what is true by then")
{
	using DownRules::Kneel;
	using DownRules::Said;
	constexpr DownRules::StandInBody BODY{ .graph = 0x1000, .attached = true };
	const auto t = Steady::now();
	for (const bool down : { true, false }) {
		DownRules::StandInKneel kneel;
		if (!down) {  // kneeling already, its friend now up
			CHECK(kneel.Frame(Said::kWaiting, 0x101, BODY, t - 1s) == Kneel::kStart);
			kneel.Took(true);
		}
		int  asked = 0;
		bool taken = false;
		for (int i = 0; i < 600 && !taken; ++i) {
			const auto what = kneel.Frame(down ? Said::kWaiting : Said::kUp, 0x101, BODY, t + i * 100ms);
			if (what != Kneel::kNothing) {
				CHECK(what == (down ? Kneel::kStart : Kneel::kStop));
				++asked;
				taken = i >= 200;  // its graph takes nothing for 20 s
				kneel.Took(taken);
			}
		}
		CHECK(taken);
		CHECK(kneel.Kneeling() == down);
		CHECK(asked <= 10);  // not every frame meanwhile
	}
	{
		// Down again while its up was still turned away: it kneels as it is, nothing more is asked.
		DownRules::StandInKneel kneel;
		CHECK(kneel.Frame(Said::kWaiting, 0x101, BODY, t) == Kneel::kStart);
		kneel.Took(true);
		CHECK(kneel.Frame(Said::kUp, 0x101, BODY, t + 1s) == Kneel::kStop);
		kneel.Took(false);
		CHECK(kneel.Kneeling());
		CHECK(kneel.Frame(Said::kWaiting, 0x101, BODY, t + 20s) == Kneel::kNothing);
	}
}

TEST("downed stand-in: a friend down before their body is there: nothing asked and no try spent until it is, then it kneels")
{
	using DownRules::Kneel;
	using DownRules::Said;
	using Body = DownRules::StandInBody;
	const auto t = Steady::now();
	{
		DownRules::StandInKneel kneel;
		for (int i = 0; i < 40; ++i) {  // longer than all the tries would last
			CHECK(kneel.Frame(Said::kWaiting, 0x101, i < 20 ? Body{} : Body{ .graph = 0x1000 }, t + i * 500ms) == Kneel::kNothing);
		}
		CHECK(!kneel.Kneeling());
		CHECK(kneel.Frame(Said::kWaiting, 0x101, { 0x1000, true }, t + 20s) == Kneel::kStart);
		kneel.Took(true);
		CHECK(kneel.Kneeling());
		CHECK(kneel.turnedAway == 0u);
		// Its cell let go and back with the same body: it kneels still. A new body under the same id stands: asked again.
		CHECK(kneel.Frame(Said::kWaiting, 0x101, { 0x1000, false }, t + 21s) == Kneel::kNothing);
		CHECK(kneel.Kneeling());
		CHECK(kneel.Frame(Said::kWaiting, 0x101, { 0x1000, true }, t + 22s) == Kneel::kNothing);
		CHECK(kneel.Frame(Said::kWaiting, 0x101, { 0x2000, true }, t + 23s) == Kneel::kStart);
		kneel.Took(true);
		// Up while the cell was away: it rises as the cell is back.
		CHECK(kneel.Frame(Said::kUp, 0x101, { 0x2000, false }, t + 24s) == Kneel::kNothing);
		CHECK(kneel.Frame(Said::kUp, 0x101, { 0x2000, true }, t + 25s) == Kneel::kStop);
	}
	for (const auto said : { Said::kUp, Said::kGettingUp }) {
		// Helped, or up, before the body came: no kneel begun late, and nothing to rise from.
		DownRules::StandInKneel kneel;
		CHECK(kneel.Frame(Said::kWaiting, 0x101, {}, t) == Kneel::kNothing);
		CHECK(kneel.Frame(said, 0x101, { 0x1000, true }, t + 1s) == Kneel::kNothing);
		CHECK(kneel.Frame(Said::kUp, 0x101, { 0x1000, true }, t + 2s) == Kneel::kNothing);
		CHECK(!kneel.Kneeling());
	}
	{
		// One that kneels stays down while it is helped, and rises when it is up; one turned away never knelt.
		DownRules::StandInKneel kneel;
		CHECK(kneel.Frame(Said::kWaiting, 0x101, { 0x1000, true }, t) == Kneel::kStart);
		kneel.Took(false);
		CHECK(kneel.Frame(Said::kGettingUp, 0x101, { 0x1000, true }, t + 2s) == Kneel::kNothing);
		CHECK(kneel.Frame(Said::kUp, 0x101, { 0x1000, true }, t + 3s) == Kneel::kNothing);
		CHECK(kneel.Frame(Said::kWaiting, 0x101, { 0x1000, true }, t + 4s) == Kneel::kStart);
		kneel.Took(true);
		CHECK(kneel.Frame(Said::kGettingUp, 0x101, { 0x1000, true }, t + 5s) == Kneel::kNothing);
		CHECK(kneel.Frame(Said::kUp, 0x101, { 0x1000, true }, t + 6s) == Kneel::kStop);
	}
}

TEST("downed controls: a stale stored set of controls gets the ones on now (StoredOnDown, LostOnUp)")
{
	using namespace DownRules;
	constexpr std::uint32_t all = 0xFFFFFFFFu & ~NONE_STORED;
	// The engine's fresh store: nothing to add.
	CHECK(!StoredOnDown(all & ~BLEEDOUT_OFF, NONE_STORED));
	CHECK(!StoredOnDown(all & ~BLEEDOUT_OFF, all));
	// Left from before with movement (1) and looking (2) off: those back, BLEEDOUT_OFF stays as stored.
	const auto fixed = StoredOnDown(all & ~BLEEDOUT_OFF, all & ~0x3u & ~BLEEDOUT_OFF);
	REQUIRE(fixed);
	CHECK((*fixed & 0x3u) == 0x3u);
	CHECK((*fixed & BLEEDOUT_OFF) == 0u);
	// Up with movement and looking off that were on at the down: given back; BLEEDOUT_OFF never counted.
	CHECK(LostOnUp(all & ~BLEEDOUT_OFF, all & ~0x3u) == 0x3u);
	CHECK(LostOnUp(all & ~BLEEDOUT_OFF, all) == 0u);
	CHECK(LostOnUp(0x3u, BLEEDOUT_OFF) == 0x3u);
	CHECK(LostOnUp(BLEEDOUT_OFF, 0u) == 0u);
}

TEST("downed rules: a knocked player's bleedout camera is the knock's: never ended under it, its stray time counted from the up")
{
	DownRules::Self self;
	auto            t = Steady::now();
	auto            knocked = Standing();
	knocked.bleedCamera = true;
	knocked.knocked = true;
	for (int s = 0; s <= 30; ++s) {
		const auto step = self.Frame(knocked, t + std::chrono::seconds{ s });
		CHECK(!step.fixCamera);
		CHECK(!step.cameraStuck);
	}
	// Up from the knock with the view left: a stray from then on.
	auto up = Standing();
	up.bleedCamera = true;
	CHECK(!self.Frame(up, t + 31s).fixCamera);
	CHECK(self.Frame(up, t + 32s).fixCamera);
}

namespace
{
	// A duel's down of a player who lies on the ground, and up from it: a_rising sees each second after, still in the knock.
	// The seconds, from the up on, at which its end was asked for, and the one at which it was given up.
	struct Asked
	{
		std::vector<int>   ends;
		std::optional<int> stuck;
	};
	template <class Rising>
	Asked UpFromTheGround(int a_seconds, Rising a_rising)
	{
		DownRules::Self self;
		const auto      t = Steady::now();
		auto            down = Down();
		down.duel = down.knocked = true;
		(void)self.Frame(down, t);
		REQUIRE(self.Frame(down, t + 5s).ownUp);
		auto up = Standing();
		up.knocked = true;  // lying still as the bleedout ends
		REQUIRE(self.Frame(up, t + 6s).gotUp);
		Asked asked;
		for (int s = 1; s <= a_seconds; ++s) {
			a_rising(up, s);
			const auto step = self.Frame(up, t + 6s + std::chrono::seconds{ s });
			if (step.endKnock) {
				asked.ends.push_back(s);
			}
			if (step.knockStuck) {
				REQUIRE(!asked.stuck);
				asked.stuck = s;
			}
		}
		return asked;
	}
}

TEST("downed rules: up from a down on the ground, a get-up that never ends is ended after six seconds, three times at most, then said once")
{
	const auto asked = UpFromTheGround(40, [](DownRules::Facts& a_up, int) { a_up.offGround = true; });
	CHECK(asked.ends == std::vector<int>({ 6, 8, 10 }));
	CHECK(asked.stuck == std::optional<int>{ 12 });
}

TEST("downed rules: a get-up off the ground that ends by itself, or has not begun, is let be; a menu's time doesn't count")
{
	// Three seconds of getting up, then on their feet; thrown again later: that knock is no down's.
	const auto ends = UpFromTheGround(60, [](DownRules::Facts& a_up, int a_s) {
		a_up.offGround = a_s <= 3 || a_s >= 20;
		a_up.knocked = a_s <= 3 || a_s >= 20;
	});
	CHECK((ends.ends.empty() && !ends.stuck));
	// Lying on (a second paralysis) for ten seconds: counted from the moment they get up.
	const auto lies = UpFromTheGround(17, [](DownRules::Facts& a_up, int a_s) { a_up.offGround = a_s > 10; });
	CHECK(lies.ends == std::vector<int>({ 16 }));
	// The journal open from second 3 to 9.
	const auto menu = UpFromTheGround(13, [](DownRules::Facts& a_up, int a_s) {
		a_up.offGround = true;
		a_up.paused = a_s >= 3 && a_s <= 9;
	});
	CHECK(menu.ends == std::vector<int>({ 13 }));
}

TEST("downed rules: a knock with no down of ours is the engine's to end")
{
	DownRules::Self self;
	const auto      t = Steady::now();
	auto            thrown = Standing();
	thrown.knocked = thrown.offGround = true;
	for (int s = 0; s <= 60; ++s) {
		CHECK(!self.Frame(thrown, t + std::chrono::seconds{ s }).endKnock);
	}
}
