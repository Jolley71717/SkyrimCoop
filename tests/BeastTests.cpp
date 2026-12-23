#include "Test.h"

#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/BeastRules.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

// Beast forms (docs/DESIGN.md, "Beast forms"): a vampire lord in the air and an NPC a script changed, on the wire, through
// the server, and the rules each game goes by. A friend's own body: tests/StandInTests.cpp.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using Protocol::Hover;
	using Protocol::NpcRace;
	using BeastRules::Form;

	constexpr Protocol::NpcKey AELA{ 0x0001A697, 0 };
	constexpr Protocol::NpcKey HARKON{ 0x02003BA8, 0 };
	constexpr Protocol::NpcKey WOLF_OF_1{ 0xFF000801, 1 };
	constexpr std::uint32_t    NORD = 0x00013746;
	constexpr std::uint32_t    WEREWOLF = 0x000CDD84;
	constexpr std::uint32_t    LORD = 0x0200283A;

	const BeastRules::Clock::time_point T0 = BeastRules::Clock::time_point{} + 1000s;

	template <class T, class Decode>
	std::vector<T> SentOf(Fixture& a_f, PeerId a_peer, MT a_type, Decode a_decode)
	{
		std::vector<T> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == a_type) {
				auto msg = a_decode(sent.data);
				REQUIRE(msg);
				CHECK(sent.reliable);
				out.push_back(*msg);
			}
		}
		return out;
	}
	std::vector<Hover>   Hovers(Fixture& a_f, PeerId a_peer) { return SentOf<Hover>(a_f, a_peer, MT::kHover, Protocol::DecodeHover); }
	std::vector<NpcRace> Races(Fixture& a_f, PeerId a_peer) { return SentOf<NpcRace>(a_f, a_peer, MT::kNpcRace, Protocol::DecodeNpcRace); }

	void Join(Fixture& a_f, PeerId a_peer)
	{
		REQUIRE(a_f.Join(a_peer, Fixture::MakeHello("Player " + std::to_string(a_peer))));
	}

	void Run(Fixture& a_f, PeerId a_peer, Protocol::NpcKey a_key)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { a_key, Why::kHave } } }));
	}

	void Quiet(Fixture& a_f, std::initializer_list<PeerId> a_peers)
	{
		REQUIRE(a_f.fake->Settle());
		for (const auto peer : a_peers) {
			(void)a_f.fake->Take(peer);
		}
	}
}

TEST("beast rules: a stand-in the wrong way round in the air is toggled, but its own event goes first and it is not fought for ever")
{
	BeastRules::Hover hover;
	CHECK(!hover.Due(false, false, T0));
	CHECK(!hover.Due(true, false, T0));  // just said: its event may still play
	CHECK(!hover.Due(true, false, T0 + 900ms));
	CHECK(hover.Due(true, false, T0 + 1s));
	CHECK(!hover.Due(true, false, T0 + 1100ms));  // it is rising
	CHECK(!hover.Due(true, true, T0 + 2s));
	CHECK(!hover.Due(true, true, T0 + 60s));

	int toggles = 0;  // a graph that never takes it
	for (auto at = T0 + 100s; at < T0 + 200s; at += 100ms) {
		toggles += hover.Due(true, false, at) ? 1 : 0;
	}
	CHECK(toggles == BeastRules::HOVER_TRIES);
	CHECK(!hover.Due(false, true, T0 + 201s));  // a new word is tried again
	CHECK(hover.Due(false, true, T0 + 202s));
}

TEST("beast rules: a change by a script here is said once, and its end as its own race again")
{
	Form form;
	auto step = form.Look(NORD, NORD, 0, true, false);
	CHECK((!step.say && step.give == 0));
	step = form.Look(WEREWOLF, NORD, 0, true, false);
	REQUIRE(step.say);
	CHECK(*step.say == WEREWOLF);
	CHECK(step.give == 0);
	step = form.Look(WEREWOLF, NORD, WEREWOLF, true, false);
	CHECK((!step.say && step.give == 0));
	step = form.Look(NORD, NORD, WEREWOLF, true, false);
	REQUIRE(step.say);
	CHECK(*step.say == 0);
	CHECK(step.give == 0);  // never put back to the old word
	step = form.Look(NORD, NORD, 0, true, false);
	CHECK((!step.say && step.give == 0));
}

TEST("beast rules: an NPC that is a beast already is its runner's to say, where the session has no word, and no other game's news")
{
	Form runner;
	const auto said = runner.Look(LORD, NORD, 0, true, false);
	REQUIRE(said.say);
	CHECK(*said.say == LORD);
	Form guest;
	CHECK(!guest.Look(LORD, NORD, 0, false, false).say);
	Form late;  // the session has a word: a save's says nothing against it
	CHECK(!late.Look(LORD, NORD, WEREWOLF, true, false).say);
	Form plain;  // a beast by its own record is no change
	CHECK(!plain.Look(WEREWOLF, WEREWOLF, 0, true, false).say);
}

TEST("beast rules: a friend's word is given here and never said again; what is ours to take back is known until its own race is back")
{
	Form form;
	auto step = form.Look(NORD, NORD, WEREWOLF, false, false);
	CHECK((!step.say && step.give == WEREWOLF));
	CHECK(form.ours == 0);
	step = form.Look(NORD, NORD, WEREWOLF, false, false);  // refused in a paired animation: asked again
	CHECK(step.give == WEREWOLF);
	form.Given(WEREWOLF, NORD);
	CHECK(form.ours == WEREWOLF);
	CHECK(form.was == NORD);
	step = form.Look(WEREWOLF, NORD, WEREWOLF, true, false);  // nor when we come to run it
	CHECK((!step.say && step.give == 0));

	step = form.Look(WEREWOLF, NORD, LORD, false, false);  // one form to the next: what it was before ours stays known
	CHECK(step.give == LORD);
	form.Given(LORD, NORD);
	CHECK((form.ours == LORD && form.was == NORD));

	step = form.Look(LORD, NORD, 0, false, false);
	CHECK((!step.say && step.give == NORD));
	form.Given(NORD, NORD);
	CHECK(form.ours == 0);
	step = form.Look(NORD, NORD, 0, false, false);
	CHECK((!step.say && step.give == 0));
}

TEST("beast rules: our own scripts changing one we changed make it theirs, never taken back")
{
	Form form;
	(void)form.Look(NORD, NORD, WEREWOLF, true, false);
	form.Given(WEREWOLF, NORD);
	const auto step = form.Look(LORD, NORD, WEREWOLF, true, false);
	REQUIRE(step.say);
	CHECK(*step.say == LORD);
	CHECK(form.ours == 0);
}

TEST("beast rules: a friend's 'its own again' never undoes what our own script or save made of it")
{
	Form script;
	(void)script.Look(NORD, NORD, 0, false, false);
	(void)script.Look(WEREWOLF, NORD, 0, false, false);  // our quest's
	CHECK(script.Look(WEREWOLF, NORD, WEREWOLF, false, false).give == 0);
	CHECK(script.Look(WEREWOLF, NORD, 0, false, false).give == 0);  // theirs is over first
	CHECK(script.Look(WEREWOLF, NORD, LORD, false, false).give == 0);
	CHECK(script.Look(WEREWOLF, NORD, 0, false, true).give == 0);
	CHECK(script.ours == 0);
	Form save;
	CHECK(save.Look(WEREWOLF, NORD, WEREWOLF, false, false).give == 0);
	CHECK(save.Look(WEREWOLF, NORD, 0, false, false).give == 0);
}

TEST("beast rules: one a script here may change is never given a friend's word, and one given before is put back at once")
{
	Form form;
	CHECK(form.Look(NORD, NORD, WEREWOLF, false, true).give == 0);
	CHECK(form.Look(NORD, NORD, WEREWOLF, false, false).give == WEREWOLF);
	form.Given(WEREWOLF, NORD);
	CHECK(form.Look(WEREWOLF, NORD, WEREWOLF, false, true).give == NORD);  // our quest begins
	form.Given(NORD, NORD);
	CHECK(form.ours == 0);
	CHECK(form.Look(NORD, NORD, WEREWOLF, false, true).give == 0);

	auto step = form.Look(WEREWOLF, NORD, WEREWOLF, false, true);  // our script, the same race as the friend's word
	CHECK((!step.say && step.give == 0));
	CHECK(form.ours == 0);                                           // ours to keep, in every save
	CHECK(form.Look(WEREWOLF, NORD, 0, false, false).give == 0);     // ... after the hold too
}

TEST("beast rules: a change of ours that is over does not end a friend's that came after, once we run the NPC")
{
	Form form;
	(void)form.Look(NORD, NORD, 0, false, false);
	(void)form.Look(WEREWOLF, NORD, 0, false, false);
	(void)form.Look(NORD, NORD, 0, false, false);
	const auto step = form.Look(NORD, NORD, LORD, true, false);
	CHECK(!step.say);
	CHECK(step.give == LORD);
	Form over;  // ... one we said ourselves is ended as before
	(void)over.Look(NORD, NORD, 0, false, false);
	(void)over.Look(WEREWOLF, NORD, WEREWOLF, false, false);
	CHECK(over.Look(NORD, NORD, WEREWOLF, true, false).say == 0u);
}

TEST("beast rules: what our script changed back stays so until a word that came after")
{
	Form form;
	(void)form.Look(NORD, NORD, 0, false, false);
	(void)form.Look(WEREWOLF, NORD, WEREWOLF, false, false);
	CHECK(form.Look(NORD, NORD, WEREWOLF, false, false).give == 0);  // the friend's is not over yet
	CHECK(form.Look(NORD, NORD, WEREWOLF, false, false).give == 0);
	CHECK(form.Look(NORD, NORD, 0, false, false).give == 0);
	CHECK(form.Look(NORD, NORD, WEREWOLF, false, false).give == WEREWOLF);  // the next one
}

TEST("beast rules: a change by our script on an NPC another game runs is said once ours runs it; a look that differs for no script's doing is not")
{
	Form form;
	(void)form.Look(NORD, NORD, 0, false, false);
	CHECK(!form.Look(WEREWOLF, NORD, 0, false, false).say);
	const auto step = form.Look(WEREWOLF, NORD, 0, true, false);
	REQUIRE(step.say);
	CHECK(*step.say == WEREWOLF);
	Form held;  // never given the beast: its own race is no word against it
	CHECK(!held.Look(NORD, NORD, WEREWOLF, false, true).say);
	CHECK(!held.Look(NORD, NORD, WEREWOLF, true, true).say);
}

TEST("beast messages: numbers, round trips, and what is refused")
{
	static_assert(static_cast<std::uint8_t>(MT::kHover) == 220);
	static_assert(static_cast<std::uint8_t>(MT::kNpcRace) == 221);
	for (const Hover& msg : { Hover{ .hovers = true }, Hover{ .player = 2 }, Hover{ .key = HARKON, .hovers = true } }) {
		CHECK(Protocol::DecodeHover(Protocol::Encode(msg)) == msg);
	}
	for (const NpcRace& msg : { NpcRace{ .player = 1, .key = AELA, .race = WEREWOLF }, NpcRace{ .key = WOLF_OF_1 } }) {
		CHECK(Protocol::DecodeNpcRace(Protocol::Encode(msg)) == msg);
	}
	CHECK(!Protocol::DecodeHover(Protocol::Encode(Hover{ .player = 1, .key = AELA })));  // whose?
	CHECK(!Protocol::DecodeNpcRace(Protocol::Encode(NpcRace{ .race = WEREWOLF })));
	auto bytes = Protocol::Encode(Hover{ .hovers = true });
	bytes.back() = 2;
	CHECK(!Protocol::DecodeHover(bytes));
	for (auto packet : { Protocol::Encode(Hover{}), Protocol::Encode(NpcRace{ .key = AELA }) }) {
		CHECK(FormTranslate::CarriesForms(static_cast<MT>(packet[0])));
		packet.push_back(0);
		CHECK((!Protocol::DecodeHover(packet) && !Protocol::DecodeNpcRace(packet)));
	}
}

TEST("beast messages: another load order's numbers; an NPC or a race the friend lacks is not sent, never read as the player or as its own race")
{
	using Kind = FormTranslate::Result::Kind;
	const auto               host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "B.esp" }, {});
	const auto               guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp" }, {});
	const FormIds::Mapper    edge(guest, host);  // the session's order is the host's
	const auto               in = [&](const auto& a_msg) { return FormTranslate::Translate(edge, FormTranslate::Way::kToLocal, Protocol::Encode(a_msg)); };
	const Protocol::NpcKey   ofB{ 0x02000ABC, 0 };
	const Protocol::NpcKey   ofA{ 0x01000ABC, 0 };

	const auto race = in(NpcRace{ .player = 1, .key = ofB, .race = 0x02000DEF });
	REQUIRE(race.kind == Kind::kChanged);
	CHECK((Protocol::DecodeNpcRace(race.packet) == NpcRace{ .player = 1, .key = { 0x01000ABC, 0 }, .race = 0x01000DEF }));
	const auto hover = in(Hover{ .key = ofB, .hovers = true });
	REQUIRE(hover.kind == Kind::kChanged);
	CHECK((Protocol::DecodeHover(hover.packet) == Hover{ .key = { 0x01000ABC, 0 }, .hovers = true }));

	CHECK(in(NpcRace{ .key = ofA, .race = WEREWOLF }).kind == Kind::kDrop);
	CHECK(in(NpcRace{ .key = ofB, .race = 0x01000DEF }).kind == Kind::kDrop);
	CHECK(in(Hover{ .key = ofA, .hovers = true }).kind == Kind::kDrop);
	CHECK(in(Hover{ .player = 1, .hovers = true }).kind == Kind::kSame);
}

TEST("beast server: a player's hovering and an NPC's by its runner alone go to the others, and to a friend who joins while it lasts")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { HARKON, Why::kHave } } }));
	Quiet(f, { 1, 2 });

	f.fake->Deliver(1, Protocol::Encode(Hover{ .hovers = true }));
	f.fake->Deliver(1, Protocol::Encode(Hover{ .key = HARKON, .hovers = true }));
	f.fake->Deliver(2, Protocol::Encode(Hover{ .key = HARKON, .hovers = false }));  // not its runner
	REQUIRE(f.fake->Settle());
	CHECK((Hovers(f, 2) == std::vector<Hover>{ { .player = 1, .hovers = true }, { .key = HARKON, .hovers = true } }));
	CHECK(Hovers(f, 1).empty());

	Join(f, 3);
	REQUIRE(f.fake->Settle());
	CHECK((Hovers(f, 3) == std::vector<Hover>{ { .player = 1, .hovers = true }, { .key = HARKON, .hovers = true } }));

	f.fake->Deliver(1, Protocol::Encode(Hover{}));
	f.fake->Deliver(1, Protocol::Encode(Hover{ .key = HARKON }));
	REQUIRE(f.fake->Settle());
	CHECK(Hovers(f, 2).size() == 2u);
	Join(f, 4);
	REQUIRE(f.fake->Settle());
	CHECK(Hovers(f, 4).empty());
}

TEST("beast server: an NPC's race is its runner's to say, the same word twice goes nowhere, and whoever joins hears the last")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Run(f, 1, AELA);
	Quiet(f, { 1, 2 });

	f.fake->Deliver(2, Protocol::Encode(NpcRace{ .key = AELA, .race = LORD }));  // not its runner
	f.fake->Deliver(2, Protocol::Encode(NpcRace{ .key = HARKON, .race = LORD }));  // nobody's
	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .player = 9, .key = AELA, .race = WEREWOLF }));
	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .key = AELA, .race = WEREWOLF }));
	REQUIRE(f.fake->Settle());
	// The two refused are answered with the word there is, none yet, then player 1's is heard.
	CHECK((Races(f, 2) == std::vector<NpcRace>{ { .key = AELA }, { .key = HARKON }, { .player = 1, .key = AELA, .race = WEREWOLF } }));
	CHECK(Races(f, 1).empty());
	f.fake->Deliver(2, Protocol::Encode(NpcRace{ .key = AELA, .race = LORD }));
	REQUIRE(f.fake->Settle());
	CHECK((Races(f, 2) == std::vector<NpcRace>{ { .key = AELA, .race = WEREWOLF } }));
	CHECK(Races(f, 1).empty());

	Join(f, 3);
	REQUIRE(f.fake->Settle());
	CHECK((Races(f, 3) == std::vector<NpcRace>{ { .key = AELA, .race = WEREWOLF } }));

	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .key = AELA }));
	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .key = AELA }));
	REQUIRE(f.fake->Settle());
	CHECK((Races(f, 2) == std::vector<NpcRace>{ { .player = 1, .key = AELA } }));
	Join(f, 4);  // its own again is no word to keep
	REQUIRE(f.fake->Settle());
	CHECK(Races(f, 4).empty());
}

TEST("beast server: one who no longer runs an NPC is told their own word still stands, as nobody's echo")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Run(f, 1, AELA);
	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .key = AELA, .race = WEREWOLF }));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { AELA, Protocol::ClaimWhy::kRelease } } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .key = AELA }));
	REQUIRE(f.fake->Settle());
	CHECK((Races(f, 1) == std::vector<NpcRace>{ { .key = AELA, .race = WEREWOLF } }));
}

TEST("beast server: a new session has no word of the last one's NPCs")
{
	Fixture f;
	Join(f, 1);
	Run(f, 1, AELA);
	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .key = AELA, .race = WEREWOLF }));
	REQUIRE(f.fake->Settle());
	Join(f, 2);
	REQUIRE(f.fake->Settle());
	CHECK(Races(f, 2).size() == 1u);  // it was kept
	f.fake->Drop(1);
	f.fake->Drop(2);
	REQUIRE(f.fake->Settle());
	Join(f, 3);
	REQUIRE(f.fake->Settle());
	CHECK(Races(f, 3).empty());
}

TEST("beast server: what a leaver said of NPCs is over for all, their hovering ones too, and a flood is dropped")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	Run(f, 1, WOLF_OF_1);
	Run(f, 1, AELA);
	Run(f, 1, HARKON);
	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .key = WOLF_OF_1, .race = WEREWOLF }));
	f.fake->Deliver(1, Protocol::Encode(NpcRace{ .key = AELA, .race = WEREWOLF }));
	f.fake->Deliver(1, Protocol::Encode(Hover{ .key = HARKON, .hovers = true }));
	REQUIRE(f.fake->Settle());
	CHECK(Races(f, 2).size() == 2u);
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	CHECK((Races(f, 2) == std::vector<NpcRace>{ { .key = AELA }, { .key = WOLF_OF_1 } }));
	Run(f, 2, HARKON);
	REQUIRE(f.fake->Settle());
	Join(f, 3);
	REQUIRE(f.fake->Settle());
	const auto sent = f.fake->TakeSent(3);
	CHECK(!sent.empty());
	for (const auto& one : sent) {
		CHECK(Protocol::PeekType(one.data) != MT::kNpcRace);
		CHECK(Protocol::PeekType(one.data) != MT::kHover);
	}

	(void)f.fake->Take(2);
	for (int i = 0; i < 60; ++i) {
		f.fake->Deliver(3, Protocol::Encode(Hover{ .hovers = i % 2 == 0 }));
	}
	REQUIRE(f.fake->Settle());
	const auto passed = Hovers(f, 2).size();
	CHECK(passed >= 16u);
	CHECK(passed < 40u);
}
