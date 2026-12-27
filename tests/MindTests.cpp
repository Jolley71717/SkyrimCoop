#include "Test.h"

#include "FormTranslate.h"
#include "MindBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/MindRules.h"

#include <chrono>
#include <limits>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// What calms, frightens, enrages or paralyses an NPC, held in every game (docs/DESIGN.md, "Magic on NPCs", "In every
// game"): the message, the server's book of it (the next runner, a joiner, the last runner's word), and the rules by
// which a game says its NPCs' and makes the others' so.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using MindRules::Clock;

	constexpr Protocol::NpcKey BANDIT{ 0x00012345, 0 };
	constexpr Protocol::NpcKey ORC{ 0x0001CA05, 0 };
	constexpr Protocol::NpcKey WOLF_OF_1{ 0xFF000801, 1 };
	const Clock::time_point    T0 = Clock::time_point{} + 1000s;

	Protocol::MindEffect Calm(float a_left = 30.0f, std::uint32_t a_caster = 2)
	{
		return { .item = 0x0004DEE9, .index = 1, .base = 0x0004DEE7, .magnitude = 9.0f, .casting = 1, .castingSource = 1, .seconds = 30.0f, .left = a_left, .caster = a_caster };
	}

	Protocol::MindEffect Fury(float a_left = 60.0f)
	{
		return { .item = 0x0004DEEB, .index = 0, .base = 0x0004DEE6, .magnitude = 6.0f, .casting = 1, .castingSource = 1, .seconds = 60.0f, .left = a_left, .caster = 1 };
	}

	Protocol::MindEffect Paralysis(float a_left = 10.0f)
	{
		return { .item = 0x0005AD5F, .index = 0, .base = 0x0001EA6E, .casting = 1, .castingSource = 1, .seconds = 10.0f, .left = a_left, .caster = 1 };
	}

	// A player's own poison: no item another game has.
	Protocol::MindEffect OwnPoison(float a_left = 20.0f)
	{
		return { .item = 0, .index = 0, .base = 0x00073F29, .magnitude = 4.0f, .type = 5, .casting = 1, .castingSource = 3, .seconds = 30.0f, .left = a_left, .caster = 2 };
	}

	void Hear(MindRules::Npc& a_npc, std::vector<Protocol::MindEffect> a_effects, bool a_ours, Clock::time_point a_now, std::uint32_t a_by = 1, bool a_lacks = false)
	{
		a_npc.Heard({ .key = BANDIT, .effects = std::move(a_effects), .lacks = a_lacks }, a_by, a_ours, a_ours, a_now);
	}

	const auto isParalysis = [](const Protocol::MindEffect& a_effect) { return a_effect.base == 0x0001EA6E; };

	using Effects = std::vector<Protocol::MindEffect>;

	std::vector<Protocol::NpcMinds> SentTo(Fixture& a_f, PeerId a_peer)
	{
		std::vector<Protocol::NpcMinds> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kNpcMinds) {
				auto msg = Protocol::DecodeNpcMinds(sent.data);
				REQUIRE(msg);
				CHECK(sent.reliable);
				out.push_back(std::move(*msg));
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

	void Forget(Fixture& a_f, PeerId a_count)
	{
		REQUIRE(a_f.fake->Settle());
		for (PeerId peer = 1; peer <= a_count; ++peer) {
			(void)a_f.fake->Take(peer);
		}
	}

	void Claim(Fixture& a_f, PeerId a_peer, Protocol::NpcKey a_key, Why a_why = Why::kHave)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcClaims{ .claims = { { a_key, a_why } } }));
	}

	void Say(Fixture& a_f, PeerId a_peer, Protocol::NpcKey a_key, Effects a_effects)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::NpcMinds{ .runner = 99, .npcs = { { a_key, std::move(a_effects) } } }));
	}
}

// ---- the message ----

TEST("mind protocol: minds read back as written, as message 150 of protocol 49, and carry forms")
{
	static_assert(Protocol::VERSION >= 49);
	static_assert(static_cast<std::uint8_t>(MT::kNpcMinds) == 150);
	const Protocol::NpcMinds minds{ .runner = 3, .last = true, .npcs = { { BANDIT, { Calm(12.5f), OwnPoison() } }, { WOLF_OF_1, {} } } };
	CHECK(Protocol::DecodeNpcMinds(Protocol::Encode(minds)) == minds);
	CHECK(Protocol::PeekType(Protocol::Encode(minds)) == MT::kNpcMinds);
	CHECK(FormTranslate::CarriesForms(MT::kNpcMinds));

	Protocol::NpcMinds most;
	most.npcs.assign(Protocol::MAX_MIND_NPCS, { BANDIT, Effects(Protocol::MAX_MINDS, Calm()) });
	auto bytes = Protocol::Encode(most);
	CHECK(bytes.size() == Protocol::MAX_NPC_MINDS_SIZE);
	CHECK(Protocol::DecodeNpcMinds(bytes) == most);
	CHECK(Protocol::MindMessages(std::vector<Protocol::NpcMind>(Protocol::MAX_MIND_NPCS + 1, { BANDIT, { Calm() } })).size() == 2u);
	CHECK(Protocol::MindMessages({}).empty());
}

TEST("mind protocol: a message no game could mean is refused whole")
{
	const auto refused = [](auto&& a_change) {
		auto effect = Calm();
		a_change(effect);
		return !Protocol::DecodeNpcMinds(Protocol::Encode(Protocol::NpcMinds{ .npcs = { { BANDIT, { Calm(), effect } } } }));
	};
	CHECK(!refused([](auto&) {}));
	CHECK(refused([](auto& a_e) { a_e.base = 0; }));
	CHECK(refused([](auto& a_e) { a_e.seconds = 0.0f; }));
	CHECK(refused([](auto& a_e) { a_e.left = 30.5f; }));  // more left than it lasts
	CHECK(refused([](auto& a_e) { a_e.left = -1.0f; }));
	CHECK(refused([](auto& a_e) { a_e.left = std::numeric_limits<float>::quiet_NaN(); }));
	CHECK(refused([](auto& a_e) { a_e.seconds = std::numeric_limits<float>::infinity(); }));
	CHECK(refused([](auto& a_e) { a_e.magnitude = -1.0f; }));
	CHECK(refused([](auto& a_e) { a_e.type = Protocol::MAX_SPELL_TYPE + 1; }));
	CHECK(refused([](auto& a_e) { a_e.casting = Protocol::MAX_CASTING_TYPE + 1; }));
	CHECK(refused([](auto& a_e) { a_e.castingSource = Protocol::MAX_CASTING_SOURCE + 1; }));
	CHECK(refused([](auto& a_e) { a_e.area = Protocol::MAX_EFFECT_AREA + 1; }));
	CHECK(!Protocol::DecodeNpcMinds(Protocol::Encode(Protocol::NpcMinds{ .npcs = { { Protocol::NpcKey{}, {} } } })));
	auto bytes = Protocol::Encode(Protocol::NpcMinds{ .npcs = { { BANDIT, { Calm() } } } });
	auto more = bytes;
	more.push_back(0);
	CHECK(!Protocol::DecodeNpcMinds(more));
	bytes.pop_back();
	CHECK(!Protocol::DecodeNpcMinds(bytes));
	auto many = Protocol::Encode(Protocol::NpcMinds{});
	many[6] = static_cast<std::uint8_t>(Protocol::MAX_MIND_NPCS + 1);
	CHECK(!Protocol::DecodeNpcMinds(many));
}

TEST("mind translation: an NPC the other game lacks goes, and so does an effect of a spell it lacks, not its NPC")
{
	const auto                      host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "Extra.esp" }, {});
	const auto                      guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "A.esp" }, {});
	std::vector<std::string>        session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper hostEdge{ host, session };
	const FormIds::Mapper guestEdge{ guest, session };
	auto                  ofA = Calm();
	ofA.item = 0x01000AAA;
	ofA.base = 0x01000AAB;
	auto ofExtra = Fury();
	ofExtra.item = 0x02000BBB;
	auto poisonOfExtra = OwnPoison();
	poisonOfExtra.base = 0x02000BBC;
	const auto packet = Protocol::Encode(Protocol::NpcMinds{ .npcs = { { { 0x01000001, 0 }, { ofA, ofExtra, poisonOfExtra, OwnPoison() } }, { { 0x02000001, 0 }, { Calm() } } } });
	const auto out = FormTranslate::Translate(hostEdge, FormTranslate::Way::kToSession, packet);
	const auto wire = out.kind == FormTranslate::Result::Kind::kChanged ? out.packet : packet;
	const auto in = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, wire);
	REQUIRE(in.kind == FormTranslate::Result::Kind::kChanged);
	const auto heard = Protocol::DecodeNpcMinds(in.packet);
	REQUIRE(heard && heard->npcs.size() == 1u);
	CHECK(heard->npcs[0].leftOut);  // and the reader is told that it does not hear of all
	CHECK(heard->npcs[0].key == (Protocol::NpcKey{ 0x02000001, 0 }));
	REQUIRE(heard->npcs[0].effects.size() == 2u);
	CHECK(heard->npcs[0].effects[0].item == 0x02000AAAu);
	CHECK(heard->npcs[0].effects[0].base == 0x02000AABu);
	CHECK(heard->npcs[0].effects[1] == OwnPoison());
}

// ---- the server ----

TEST("mind server: the runner's word goes to the others, the runner named; nobody else's does")
{
	Fixture f;
	AllIn(f, 3);
	Claim(f, 1, BANDIT);
	Forget(f, 3);
	Say(f, 1, BANDIT, { Calm(30.0f, 1) });
	Say(f, 2, BANDIT, { Fury() });  // runs it not
	Say(f, 2, ORC, { Fury() });     // nobody does
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 2 }, PeerId{ 3 } }) {
		const auto heard = SentTo(f, peer);
		REQUIRE(heard.size() == 1u);
		CHECK(heard[0].runner == 1u && !heard[0].last);
		CHECK(heard[0].npcs == std::vector<Protocol::NpcMind>({ { BANDIT, { Calm(30.0f, 1) } } }));
	}
	CHECK(SentTo(f, 1).empty());
}

TEST("mind server: a caster named on a game's word alone is taken out; one whose effect went there is kept, and what a runner lacks is said")
{
	Fixture f;
	AllIn(f, 3);
	Claim(f, 1, BANDIT);
	Claim(f, 1, ORC);
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcEffects{ .effects = { { .key = BANDIT, .item = 0x0004DEE9, .index = 1, .magnitude = 9.0f, .castingSource = 1 } } }));
	Forget(f, 3);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcMinds{ .npcs = { { BANDIT, { Calm(30.0f, 2) }, true, true }, { ORC, { Calm(30.0f, 2) } } } }));
	REQUIRE(f.fake->Settle());
	const auto heard = SentTo(f, 3);
	REQUIRE(heard.size() == 1u);
	REQUIRE(heard[0].npcs.size() == 2u);
	CHECK(heard[0].npcs[0] == (Protocol::NpcMind{ BANDIT, { Calm(30.0f, 2) }, true }));  // leftOut: never from a game
	CHECK(heard[0].npcs[1] == (Protocol::NpcMind{ ORC, { Calm(30.0f, 0) } }));
}

TEST("mind server: a joiner hears what still holds, with less left, though its runner is gone; not of the dead")
{
	Fixture f;
	AllIn(f, 2);
	Claim(f, 1, BANDIT);
	Claim(f, 1, ORC);
	Claim(f, 1, WOLF_OF_1);
	Say(f, 1, BANDIT, { Calm() });
	Say(f, 1, ORC, { Fury() });
	Say(f, 1, WOLF_OF_1, { Fury() });
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { ORC, 1, 0 } } }));
	REQUIRE(f.fake->Settle());
	std::this_thread::sleep_for(60ms);
	f.fake->Drop(1);  // its spawn goes with it, the bandit stays
	Forget(f, 2);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto heard = SentTo(f, 3);
	REQUIRE(heard.size() == 1u);
	CHECK(heard[0].runner == 0u);
	REQUIRE(heard[0].npcs.size() == 1u);
	CHECK(heard[0].npcs[0].key == BANDIT);
	REQUIRE(heard[0].npcs[0].effects.size() == 1u);
	CHECK(heard[0].npcs[0].effects[0].left < 29.99f);
	CHECK(heard[0].npcs[0].effects[0].left > 20.0f);
}

TEST("mind server: the game that lost an NPC a moment ago has a last word, marked so; a game that never ran it has none")
{
	Fixture f;
	AllIn(f, 3);
	Claim(f, 1, BANDIT);
	Claim(f, 1, BANDIT, Why::kRelease);
	Claim(f, 2, BANDIT);
	Forget(f, 3);
	Say(f, 1, BANDIT, { Paralysis() });
	Say(f, 3, BANDIT, { Fury() });
	REQUIRE(f.fake->Settle());
	const auto heard = SentTo(f, 2);
	REQUIRE(heard.size() == 1u);
	CHECK(heard[0].runner == 1u && heard[0].last);
	CHECK(heard[0].npcs[0].effects == Effects{ Paralysis() });
}

TEST("mind server: a player's effect that reaches the server after its own game took the NPC over comes back to that game")
{
	Fixture f;
	AllIn(f, 2);
	Claim(f, 1, BANDIT);
	Claim(f, 1, BANDIT, Why::kRelease);
	Claim(f, 2, BANDIT, Why::kFight);
	Forget(f, 2);
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcEffects{ .effects = { { .key = BANDIT, .item = 0x0004DEE9, .index = 1, .magnitude = 9.0f, .castingSource = 1, .flags = Protocol::kEffectMet } } }));
	REQUIRE(f.fake->Settle());
	int came = 0;
	for (const auto& sent : f.fake->TakeSent(2)) {
		if (const auto msg = Protocol::PeekType(sent.data) == MT::kNpcEffects ? Protocol::DecodeNpcEffects(sent.data) : std::nullopt) {
			++came;
			CHECK(msg->caster == 2u);
			CHECK(msg->effects.size() == 1u && msg->effects[0].flags == Protocol::kEffectMet);
		}
	}
	CHECK(came == 1);
	CHECK(f.fake->Take(1).empty());
}

TEST("mind server: words past a player's budget are dropped")
{
	Fixture f;
	AllIn(f, 2);
	Claim(f, 1, BANDIT);
	Forget(f, 2);
	for (int i = 0; i < 200; ++i) {
		Say(f, 1, BANDIT, { Calm() });
	}
	REQUIRE(f.fake->Settle());
	const auto passed = SentTo(f, 2).size();
	CHECK(passed >= 96u);
	CHECK(passed < 190u);
}

TEST("mind book: a last runner's word never undoes the new one's, and what is over is forgotten")
{
	MindBook::Book book;
	using MindBook::Taken;
	CHECK(book.Said(1, 1, false, { BANDIT, { Calm(30.0f) } }, T0) == Taken::kSaid);
	CHECK(book.Said(3, 1, false, { BANDIT, { Fury() } }, T0) == Taken::kRefused);
	// Player 2 has it now; player 1's last word stands while player 2 has said nothing...
	CHECK(book.Said(1, 2, true, { BANDIT, { Calm(29.0f), Paralysis() } }, T0 + 1s) == Taken::kLast);
	REQUIRE(book.All(T0 + 1s).size() == 1u);
	CHECK(book.All(T0 + 1s)[0].effects.size() == 2u);
	// ... and is passed on, not kept, once it has.
	CHECK(book.Said(2, 2, false, { BANDIT, { Fury(60.0f) } }, T0 + 2s) == Taken::kSaid);
	CHECK(book.Said(1, 2, true, { BANDIT, {} }, T0 + 2s) == Taken::kLast);
	REQUIRE(book.All(T0 + 12s).size() == 1u);
	CHECK(book.All(T0 + 12s)[0].effects == Effects{ Fury(50.0f) });
	CHECK(book.All(T0 + 63s).empty());
	book.Prune(T0 + 63s);
	CHECK(book.Size() == 0u);
}

TEST("mind book: a caster is named only by themselves, or once an effect of theirs went to that NPC")
{
	MindBook::Book    book;
	Protocol::NpcMind mind{ BANDIT, { Calm(30.0f, 2), Paralysis(), OwnPoison() } };  // of players 2, 1 and 2
	book.CheckCasters(1, mind);
	CHECK(mind.effects[0].caster == 0u);
	CHECK(mind.effects[1].caster == 1u);
	CHECK(mind.effects[2].caster == 0u);
	book.Cast(2, BANDIT);
	mind = { BANDIT, { Calm(30.0f, 2), Paralysis() } };
	book.CheckCasters(3, mind);  // the next runner goes on naming both
	CHECK(mind.effects[0].caster == 2u);
	CHECK(mind.effects[1].caster == 1u);
	Protocol::NpcMind other{ ORC, { Calm(30.0f, 2) } };
	book.CheckCasters(3, other);
	CHECK(other.effects[0].caster == 0u);
	CHECK(book.Said(1, 1, false, mind, T0) == MindBook::Taken::kSaid);
	book.Leave(2);
	CHECK(book.All(T0)[0].effects[0].caster == 0u);
	book.CheckCasters(3, mind);
	CHECK(mind.effects[0].caster == 0u);
}

TEST("mind book: what a runner's game lacks is kept for the next one and for a joiner")
{
	MindBook::Book book;
	(void)book.Said(1, 1, false, { BANDIT, { Calm(30.0f), OwnPoison(20.0f) } }, T0);
	(void)book.Said(2, 2, false, { BANDIT, { Calm(28.0f) }, true }, T0 + 2s);
	REQUIRE(book.All(T0 + 2s).size() == 1u);
	CHECK(book.All(T0 + 2s)[0].effects.size() == 2u);
	(void)book.Said(2, 2, false, { BANDIT, { Calm(26.0f) } }, T0 + 4s);
	CHECK(book.All(T0 + 4s)[0].effects == Effects{ Calm(26.0f) });
}

// ---- the rules ----

TEST("mind rules: which effects are held is told by their kind, the value they change and their time")
{
	using namespace EffectRules;
	for (const auto kind : { kCalm, kDemoralize, kFrenzy, kTurnUndead, kRally, kParalysis }) {
		CHECK(MindRules::Carried(kind, 0, 30.0f, false));
		CHECK(!MindRules::Carried(kind, 0, 30.0f, true));  // an ability's, a worn enchantment's
		CHECK(!MindRules::Carried(kind, 0, 0.0f, false));  // of a moment
	}
	CHECK(MindRules::Carried(kValueModifier, MindRules::AV_AGGRESSION, 10.0f, false));
	CHECK(MindRules::Carried(kPeakValueModifier, MindRules::AV_CONFIDENCE, 10.0f, false));
	// Dragonrend: what makes a dragon mortal, and Alduin above all, is asked of the dragon in each game.
	CHECK(MindRules::Carried(kValueModifier, MindRules::AV_DRAGONREND, 15.0f, false));
	CHECK(!MindRules::Carried(kValueModifier, MindRules::AV_DRAGONREND, 0.0f, false));
	CHECK(!MindRules::Paralyses(kValueModifier, MindRules::AV_DRAGONREND));  // so a copy gets it too
	CHECK(!MindRules::Carried(kValueModifier, AV_HEALTH, 10.0f, false));
	CHECK(!MindRules::Carried(kScript, 0, 10.0f, false));
	CHECK(!MindRules::Carried(kStagger, 0, 10.0f, false));
	CHECK(MindRules::Paralyses(kParalysis, 0));
	CHECK(MindRules::Paralyses(kPeakValueModifier, MindRules::AV_PARALYSIS));
	CHECK(!MindRules::Paralyses(kCalm, 0));
	CHECK(MindRules::LevelCapped(kCalm) && !MindRules::LevelCapped(kParalysis));
}

TEST("mind rules: a runner says a change, a cast anew and an end, not the time going by")
{
	MindRules::Npc npc;
	const Effects  calm{ Calm(30.0f) };
	CHECK(npc.Says(calm, T0));
	CHECK(!npc.Says(Effects{ Calm(29.8f) }, T0 + 200ms));
	CHECK(!npc.Says(Effects{ Calm(25.2f) }, T0 + 5s));   // the time going by
	CHECK(npc.Says(Effects{ Calm(30.0f) }, T0 + 6s));    // cast anew
	CHECK(!npc.Says(Effects{ Calm(29.7f), Fury() }, T0 + 6300ms));  // too soon after the last
	CHECK(npc.Says(Effects{ Calm(29.4f), Fury() }, T0 + 6600ms));
	CHECK(npc.Says(Effects{ Calm(28.4f) }, T0 + 7600ms));  // one ended
	CHECK(!npc.Says(Effects{ Calm(18.9f) }, T0 + 17s));
	CHECK(npc.Says(Effects{ Calm(18.0f) }, T0 + 18s));   // still there: said again
	CHECK(npc.Says(Effects{}, T0 + 19s));
	CHECK(!npc.Says(Effects{}, T0 + 21s));
	npc.ran = true;
	CHECK(!npc.Done(T0 + 30s));  // an end still to be said again: the first word of it may have been dropped
	CHECK(npc.Says(Effects{}, T0 + 22s));
	CHECK(npc.Says(Effects{}, T0 + 25s));
	CHECK(!npc.Says(Effects{}, T0 + 60s));
	CHECK(npc.Done(T0 + 60s));
}

TEST("mind rules: what a word asks is put on only as one of the mind by this game's own data, no stronger or longer than its item")
{
	using namespace EffectRules;
	auto asked = Calm(3000.0f);
	asked.seconds = 3600.0f;
	asked.magnitude = 5000.0f;
	const auto bound = MindRules::Bounded(asked, { .archetype = kCalm, .magnitude = 9.0f, .seconds = 30.0f });
	REQUIRE(bound);
	CHECK(bound->seconds == 30.0f && bound->left == 30.0f && bound->magnitude == 9.0f);
	CHECK(MindRules::Bounded(Calm(12.0f), { .archetype = kCalm, .magnitude = 9.0f, .seconds = 30.0f }) == std::optional{ Calm(12.0f) });
	CHECK(!MindRules::Bounded(asked, { .archetype = kValueModifier, .value = AV_HEALTH, .magnitude = 9.0f, .seconds = 30.0f }));  // a poison named as a calm
	CHECK(!MindRules::Bounded(asked, { .archetype = kScript, .magnitude = 9.0f, .seconds = 30.0f }));
	CHECK(!MindRules::Bounded(asked, { .archetype = kCalm, .always = true, .magnitude = 9.0f, .seconds = 30.0f }));
	CHECK(!MindRules::Bounded(asked, { .archetype = kCalm, .magnitude = 9.0f }));  // its item gives it no time here
	// One that lasts longer where it was cast is set anew while the word holds.
	CHECK(MindRules::PlanFor(std::vector{ *bound }, {}, Effects{ Calm(28.0f) }, false, isParalysis).retime.size() == 1u);
}

TEST("mind rules: Dragonrend said by the game that runs the dragon is put on its copy, with what is left, and ends there with it")
{
	// Its item gives it no strength, as the engine gives it 1 by itself.
	const MindRules::Own           own{ .archetype = EffectRules::kValueModifier, .value = MindRules::AV_DRAGONREND, .magnitude = 0.0f, .seconds = 15.0f, .strengthless = true };
	const Protocol::MindEffect     said{ .item = 0x00044254, .index = 2, .base = 0x0003EA30, .magnitude = 1.0f, .type = 2, .casting = 1, .castingSource = 2, .seconds = 15.0f, .left = 14.0f, .caster = 1 };
	const auto                     bound = MindRules::Bounded(said, own);
	REQUIRE(bound.has_value());
	CHECK(bound->magnitude == 1.0f);
	CHECK(bound->left == 14.0f);
	const auto paralyses = [](const Protocol::MindEffect&) { return MindRules::Paralyses(EffectRules::kValueModifier, MindRules::AV_DRAGONREND); };
	const std::vector word{ *bound };
	const auto        plan = MindRules::PlanFor(word, {}, {}, false, paralyses);
	REQUIRE(plan.put.size() == 1);
	const std::vector<MindRules::Id> ended{ MindRules::IdOf(*bound) };
	CHECK(MindRules::PlanFor({}, ended, word, false, paralyses).end.size() == 1);
}

TEST("mind rules: a paralysis taken over holds, though its item gives it no strength")
{
	using namespace EffectRules;
	// Ice Form's: its item says 0, the engine makes it with 1, and a game that has it on says so.
	const MindRules::Own iceForm{ .archetype = kParalysis, .value = MindRules::AV_PARALYSIS, .magnitude = 0.0f, .seconds = 60.0f, .strengthless = true };
	auto                 asked = Calm(30.0f);
	asked.seconds = 60.0f;
	for (const float said : { 1.0f, 0.0f, 5000.0f }) {
		asked.magnitude = said;
		const auto bound = MindRules::Bounded(asked, iceForm);
		REQUIRE(bound);
		CHECK(bound->magnitude == 1.0f);
		CHECK(bound->seconds == 60.0f && bound->left == 30.0f);
	}
	// One that has a strength keeps its item's as the most.
	auto withStrength = iceForm;
	withStrength.strengthless = false;
	withStrength.magnitude = 3.0f;
	const auto bound = MindRules::Bounded(asked, withStrength);
	REQUIRE(bound);
	CHECK(bound->magnitude == 3.0f);
}

TEST("mind rules: what ended while its copy was not loaded is taken off once it is, and said twice it is still taken off")
{
	MindRules::Npc npc;
	Hear(npc, { Calm() }, false, T0);
	Hear(npc, {}, false, T0 + 2s);
	Hear(npc, {}, false, T0 + 5s);  // the end, said again
	CHECK(!npc.Done(T0 + 60s));
	REQUIRE(npc.ended.size() == 1u);
	npc.Looked(T0 + 60s);  // loaded only now
	CHECK(MindRules::PlanFor(npc.Word(T0 + 60s), npc.ended, Effects{ Calm(20.0f) }, false, isParalysis).end.size() == 1u);
	npc.Looked(T0 + 60s + MindRules::ENDS_FOR + 1ms);
	CHECK(npc.ended.empty());
	CHECK(npc.Done(T0 + 66s));
	MindRules::Npc never;
	Hear(never, { Calm() }, false, T0);
	Hear(never, {}, false, T0 + 2s);
	CHECK(never.Done(T0 + 2s + MindRules::ENDED_KEPT + 1s));
}

TEST("mind rules: the last runner's word only adds in a third game too")
{
	MindRules::Npc npc;
	Hear(npc, { Calm(30.0f) }, false, T0, 1);
	Hear(npc, { Calm(28.0f), Fury(60.0f) }, false, T0 + 2s, 2);  // the new runner's
	npc.Heard({ .key = BANDIT, .effects = { Calm(28.0f), Paralysis(10.0f) } }, 1, true, false, T0 + 2s);
	CHECK(npc.ended.empty());
	CHECK(npc.Word(T0 + 2s).size() == 3u);
	CHECK(!npc.takeOver);
}

TEST("mind rules: a runner whose game lacks an effect ends it for nobody, and does end what it has said itself")
{
	MindRules::Npc npc;
	Hear(npc, { Calm(30.0f), OwnPoison(20.0f) }, false, T0, 1);
	Hear(npc, { Calm(28.0f) }, false, T0 + 2s, 2, true);  // it lacks the other
	CHECK(npc.ended.empty());
	CHECK(npc.Word(T0 + 2s) == MindBook::Once({ Calm(28.0f), OwnPoison(18.0f) }));
	Hear(npc, {}, false, T0 + 4s, 2, true);
	CHECK(npc.ended == std::vector{ MindRules::IdOf(Calm()) });
	CHECK(npc.Word(T0 + 4s) == Effects{ OwnPoison(16.0f) });
	CHECK(npc.Word(T0 + 21s).empty());  // over in its own time
	MindRules::Npc whole;
	Hear(whole, { Calm(30.0f), OwnPoison(20.0f) }, false, T0, 1);
	Hear(whole, { Calm(28.0f) }, false, T0 + 2s, 2);
	CHECK(whole.ended == std::vector{ MindRules::IdOf(OwnPoison()) });
	// A game told of effects it lacks says so when it runs the NPC.
	MindRules::Npc lacking;
	lacking.Heard({ .key = BANDIT, .leftOut = true }, 1, false, false, T0);
	CHECK(lacking.lacks);
	CHECK(!lacking.Done(T0 + 60s));
}

TEST("mind rules: a level that went out with our perks comes back without them, once and for a moment")
{
	MindRules::Levels levels;
	levels.Sent(BANDIT, 0x0004DEE9, 1, 9.0f, T0);
	CHECK(levels.Plain(BANDIT, 0x0004DEE9, 1, T0 + 1s) == std::optional{ 9.0f });
	CHECK(!levels.Plain(ORC, 0x0004DEE9, 1, T0 + 1s));
	CHECK(!levels.Plain(BANDIT, 0x0004DEE9, 0, T0 + 1s));
	levels.Sent(BANDIT, 0x0004DEE9, 1, 18.0f, T0 + 2s);  // cast anew, with both hands
	CHECK(levels.Plain(BANDIT, 0x0004DEE9, 1, T0 + 3s) == std::optional{ 18.0f });
	CHECK(!levels.Plain(BANDIT, 0x0004DEE9, 1, T0 + 60s));
}

TEST("mind rules: a copy gets what its runner says and lacks, with what is left; a paralysis only where the NPC runs")
{
	MindRules::Npc npc;
	Hear(npc, { Calm(30.0f), Paralysis(10.0f) }, false, T0);
	auto plan = MindRules::PlanFor(npc.Word(T0 + 4s), npc.ended, {}, false, isParalysis);
	REQUIRE(plan.put.size() == 1u);
	CHECK(plan.put[0] == Calm(26.0f));
	CHECK(plan.end.empty() && plan.retime.empty());
	plan = MindRules::PlanFor(npc.Word(T0 + 4s), npc.ended, {}, true, isParalysis);
	CHECK(plan.put.size() == 2u);  // the game that runs it now: both
	// It has it, a cast behind: the time alone.
	plan = MindRules::PlanFor(npc.Word(T0 + 4s), npc.ended, Effects{ Calm(12.0f) }, false, isParalysis);
	CHECK(plan.put.empty());
	REQUIRE(plan.retime.size() == 1u);
	CHECK(plan.retime[0].left == 26.0f);
	CHECK(MindRules::PlanFor(npc.Word(T0 + 4s), npc.ended, Effects{ Calm(25.5f) }, false, isParalysis).Nothing());
}

TEST("mind rules: what its runner's word had and has no more is ended on a copy, and nothing else is")
{
	MindRules::Npc npc;
	Hear(npc, { Calm(), Fury(), Paralysis() }, false, T0);
	Hear(npc, { Calm(28.0f) }, false, T0 + 2s);
	const Effects has{ Calm(28.0f), Fury(58.0f), Paralysis(8.0f), OwnPoison() };  // the poison: this game's own, never said
	const auto    plan = MindRules::PlanFor(npc.Word(T0 + 2s), npc.ended, has, false, isParalysis);
	CHECK(plan.put.empty());
	CHECK(plan.end == std::vector<MindRules::Id>({ MindRules::IdOf(Fury()), MindRules::IdOf(Paralysis()) }));
	Hear(npc, { Fury(60.0f) }, false, T0 + 3s);  // enraged again: not ended
	CHECK(MindRules::PlanFor(npc.Word(T0 + 3s), npc.ended, Effects{ Fury(60.0f) }, false, isParalysis).Nothing());
}

TEST("mind rules: a new runner takes the last one's words on, says nothing before, and keeps what it has cast itself")
{
	MindRules::Npc npc;
	Hear(npc, { Calm(30.0f) }, false, T0);
	npc.ran = npc.takeOver = true;
	CHECK(!npc.Says(Effects{}, T0 + 1s));  // not "nothing is on it": it has not been put on yet
	npc.takeOver = false;
	CHECK(npc.Says(Effects{ Calm(28.0f), Fury(60.0f) }, T0 + 2s));  // and our player's own fury
	// The last runner's word, crossing it: a paralysis that took hold there; it knows nothing of the fury.
	Hear(npc, { Calm(28.0f), Paralysis(10.0f) }, true, T0 + 2s);
	CHECK(npc.takeOver);
	const auto plan = MindRules::PlanFor(npc.Word(T0 + 2s), npc.ended, Effects{ Calm(28.0f), Fury(60.0f) }, true, isParalysis);
	CHECK(plan.end.empty());
	CHECK(plan.put == Effects{ Paralysis(10.0f) });
}

TEST("mind rules: two casters' effects of one spell are one, the longer; at most as many as a message holds")
{
	const auto once = MindRules::Once({ Calm(10.0f, 1), Fury(), Calm(25.0f, 2) });
	REQUIRE(once.size() == 2u);
	CHECK(MindRules::Find(once, MindRules::IdOf(Calm()))->left == 25.0f);
	Effects many;
	for (std::uint32_t i = 0; i < Protocol::MAX_MINDS + 3; ++i) {
		many.push_back(OwnPoison(1.0f + static_cast<float>(i)));
		many.back().base = 0x100 + i;
	}
	const auto kept = MindRules::Once(many);
	REQUIRE(kept.size() == Protocol::MAX_MINDS);
	CHECK(kept.front().left == static_cast<float>(Protocol::MAX_MINDS + 3));
}

TEST("mind rules: conditions that ask of the caster are the caster's game's to judge, but for a dual cast")
{
	using C = MindRules::Condition;
	const std::vector<C> undead{ { .object = 0, .function = 560 } };
	CHECK(!MindRules::AsksCaster({}));
	CHECK(!MindRules::AsksCaster(undead));
	CHECK(MindRules::AsksCaster(std::vector<C>{ undead[0], { .object = 1, .function = 448 } }));             // a perk of the caster's
	CHECK(MindRules::AsksCaster(std::vector<C>{ { .object = 2, .ofPlayer = true, .function = 448 } }));      // ... asked of the player
	CHECK(!MindRules::AsksCaster(std::vector<C>{ { .object = 2, .function = 448 } }));                       // of someone in the world
	CHECK(MindRules::AsksCaster(std::vector<C>{ { .object = 0, .swapped = true, .function = 448 } }));
	CHECK(!MindRules::AsksCaster(std::vector<C>{ { .object = 1, .swapped = true, .function = 448 } }));
	CHECK(!MindRules::AsksCaster(std::vector<C>{ { .object = 1, .function = MindRules::IS_DUAL_CASTING } }));
	CHECK(!MindRules::AsksCaster(std::vector<C>{ { .object = 1, .function = 448 }, { .object = 1, .function = MindRules::IS_DUAL_CASTING } }));
}
