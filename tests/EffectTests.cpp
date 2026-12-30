#include "Test.h"

#include "SourceTree.h"

#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/EffectRules.h"
#include "game/PeaceRules.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// A player's magic on NPCs other games run, dealt in their runners' games, and Slow Time shared (docs/DESIGN.md, "Magic
// on NPCs"): the messages, the server routing them, and the rules a game sorts its effects by.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using EffectRules::Route;

	constexpr Protocol::NpcKey BANDIT{ 0x00012345, 0 };
	constexpr Protocol::NpcKey DRAGON{ 0x0001CA05, 0 };
	constexpr Protocol::NpcKey WOLF_OF_1{ 0xFF000801, 1 };  // a spawn, the key its spawner's game gave it

	// Unrelenting Force's first word's push on a bandit.
	Protocol::NpcEffect Push(Protocol::NpcKey a_key = BANDIT)
	{
		return Protocol::NpcEffect{ .key = a_key, .item = 0x00013F39, .index = 1, .magnitude = 1.0f, .power = 1.0f, .castingSource = 2, .flags = Protocol::kEffectArea };
	}

	template <class T, class Decode>
	std::vector<std::pair<T, bool>> SentOf(Fixture& a_fixture, PeerId a_peer, MT a_type, Decode a_decode)
	{
		std::vector<std::pair<T, bool>> out;
		for (auto& sent : a_fixture.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == a_type) {
				if (auto msg = a_decode(sent.data)) {
					out.emplace_back(std::move(*msg), sent.reliable);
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

	void Forget(Fixture& a_f, std::initializer_list<PeerId> a_peers)
	{
		REQUIRE(a_f.fake->Settle());
		for (const auto peer : a_peers) {
			(void)a_f.fake->Take(peer);
		}
	}

	using Names = std::vector<std::string>;

	// The host's and a guest's load orders: B.esp is 03 in the host's game and 01 in the guest's; Extra.esp is the
	// host's alone.
	struct Edges
	{
		Names           host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp", "B.esp", "Extra.esp" }, {});
		Names           guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "Update.esm", "A.esp" }, {});
		Names           session;
		FormIds::Mapper hostEdge;
		FormIds::Mapper guestEdge;

		Edges()
		{
			FormIds::Extend(session, host);
			FormIds::Extend(session, guest);
			hostEdge = FormIds::Mapper(host, session);
			guestEdge = FormIds::Mapper(guest, session);
		}

		std::vector<std::uint8_t> HostToGuest(const std::vector<std::uint8_t>& a_packet) const
		{
			auto       out = FormTranslate::Translate(hostEdge, FormTranslate::Way::kToSession, a_packet);
			const auto wire = out.kind == FormTranslate::Result::Kind::kChanged ? out.packet : a_packet;
			auto       in = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, wire);
			return in.kind == FormTranslate::Result::Kind::kChanged ? in.packet : wire;
		}
	};
}

// ---- the messages ----

TEST("effect protocol: effects and Slow Times read back as written, as messages 81 and 82 of protocol 29, and carry forms")
{
	static_assert(Protocol::VERSION >= 29);
	static_assert(static_cast<std::uint8_t>(MT::kNpcEffects) == 81);
	static_assert(static_cast<std::uint8_t>(MT::kSlowTimes) == 82);
	Protocol::NpcEffect poison{ .key = WOLF_OF_1, .item = 0x0003A5A4, .index = 0, .source = 0x00012EB7, .magnitude = 25.0f, .power = 1.0f, .castingSource = 1 };
	Protocol::NpcEffect dual = Push(DRAGON);
	dual.flags = Protocol::kEffectDual;
	dual.castingSource = 0;
	const Protocol::NpcEffects effects{ .caster = 2, .effects = { Push(), poison, dual } };
	CHECK(Protocol::DecodeNpcEffects(Protocol::Encode(effects)) == effects);
	CHECK(Protocol::PeekType(Protocol::Encode(effects)) == MT::kNpcEffects);
	CHECK(Protocol::DecodeNpcEffects(Protocol::Encode(Protocol::NpcEffects{})) == Protocol::NpcEffects{});

	const Protocol::SlowTime slow{ .player = 3, .item = 0x00048AC9, .index = 0, .magnitude = 0.3f, .power = 1.0f };
	CHECK(Protocol::DecodeSlowTime(Protocol::Encode(slow)) == slow);
	CHECK(Protocol::PeekType(Protocol::Encode(slow)) == MT::kSlowTimes);

	CHECK(FormTranslate::CarriesForms(MT::kNpcEffects));
	CHECK(FormTranslate::CarriesForms(MT::kSlowTimes));
}

TEST("effect protocol: the most fit; more, an effect of no NPC or no item, an amount that is none, an unknown hand or flag, or a byte off are refused")
{
	Protocol::NpcEffects most{ .caster = 1 };
	for (std::size_t i = 0; i < Protocol::MAX_NPC_EFFECTS; ++i) {
		most.effects.push_back(Push());
	}
	auto bytes = Protocol::Encode(most);
	CHECK(bytes.size() == Protocol::MAX_NPC_EFFECTS_SIZE);
	CHECK(bytes.size() <= 1200u);
	CHECK(Protocol::DecodeNpcEffects(bytes) == most);
	bytes[5] = static_cast<std::uint8_t>(Protocol::MAX_NPC_EFFECTS + 1);
	CHECK(!Protocol::DecodeNpcEffects(bytes));
	most.effects.push_back(Push());
	CHECK(Protocol::DecodeNpcEffects(Protocol::Encode(most))->effects.size() == Protocol::MAX_NPC_EFFECTS);

	const auto refused = [](Protocol::NpcEffect a_effect) {
		return !Protocol::DecodeNpcEffects(Protocol::Encode(Protocol::NpcEffects{ .effects = { Push(), a_effect } }));
	};
	auto bad = Push({ 0, 0 });
	CHECK(refused(bad));
	bad = Push();
	bad.item = 0;
	CHECK(refused(bad));
	bad = Push();
	bad.magnitude = std::numeric_limits<float>::quiet_NaN();
	CHECK(refused(bad));
	bad = Push();
	bad.magnitude = -1.0f;
	CHECK(refused(bad));
	bad = Push();
	bad.power = std::numeric_limits<float>::infinity();
	CHECK(refused(bad));
	bad = Push();
	bad.magnitude = 2.0e6f;
	CHECK(refused(bad));
	bad = Push();
	bad.castingSource = Protocol::MAX_CASTING_SOURCE + 1;
	CHECK(refused(bad));
	bad = Push();
	bad.flags = Protocol::kEffectAllFlags + 1;
	CHECK(refused(bad));
	auto extra = Protocol::Encode(Protocol::NpcEffects{ .effects = { Push() } });
	extra.push_back(0);
	CHECK(!Protocol::DecodeNpcEffects(extra));
	auto shorter = Protocol::Encode(Protocol::NpcEffects{ .effects = { Push() } });
	shorter.pop_back();
	CHECK(!Protocol::DecodeNpcEffects(shorter));

	CHECK(!Protocol::DecodeSlowTime(Protocol::Encode(Protocol::SlowTime{ .item = 0, .magnitude = 0.3f })));
	CHECK(!Protocol::DecodeSlowTime(Protocol::Encode(Protocol::SlowTime{ .item = 0x00048AC9, .magnitude = std::nanf("") })));
	auto slowExtra = Protocol::Encode(Protocol::SlowTime{ .item = 0x00048AC9, .magnitude = 0.3f });
	slowExtra.push_back(0);
	CHECK(!Protocol::DecodeSlowTime(slowExtra));
}

TEST("effect form translate: an effect on an NPC the reader lacks, or of an item it lacks, is left out; a source it lacks is none")
{
	const Edges            e;
	const Protocol::NpcKey ofExtra{ 0x04000ABC, 0 };  // Extra.esp's: the guest lacks it
	const Protocol::NpcKey ofB{ 0x03000ABC, 0 };
	const Protocol::NpcKey inGuest{ 0x01000ABC, 0 };

	auto onB = Push(ofB);
	onB.item = 0x03000123;    // B.esp's spell: renumbered
	onB.source = 0x04000777;  // Extra.esp's weapon: none
	auto extraItem = Push();
	extraItem.item = 0x04000456;  // Extra.esp's spell: left out
	const auto onExtra = Push(ofExtra);
	const auto spawn = Push(WOLF_OF_1);

	const auto effects = Protocol::DecodeNpcEffects(e.HostToGuest(Protocol::Encode(Protocol::NpcEffects{ .caster = 1, .effects = { onB, extraItem, onExtra, spawn } })));
	REQUIRE(effects);
	REQUIRE(effects->effects.size() == 2u);
	CHECK((effects->effects[0].key == inGuest));
	CHECK(effects->effects[0].item == 0x01000123u);
	CHECK(effects->effects[0].source == 0u);
	CHECK((effects->effects[1].key == WOLF_OF_1));

	// A Slow Time of an item the reader lacks reads none, which its reader refuses.
	CHECK(!Protocol::DecodeSlowTime(e.HostToGuest(Protocol::Encode(Protocol::SlowTime{ .player = 1, .item = 0x04000456, .magnitude = 0.3f }))));
	const auto kept = Protocol::DecodeSlowTime(e.HostToGuest(Protocol::Encode(Protocol::SlowTime{ .player = 1, .item = 0x00048AC9, .magnitude = 0.3f })));
	REQUIRE(kept);
	CHECK(kept->item == 0x00048AC9u);
}

// ---- the server ----

TEST("effect server: each effect goes to its NPC's runner alone, the caster named; one on an NPC nobody runs, or the caster's own, goes nowhere")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { BANDIT, Why::kHave } } }));
	f.fake->Deliver(3, Protocol::Encode(Protocol::NpcClaims{ .claims = { { DRAGON, Why::kHave } } }));
	Forget(f, { 1, 2, 3 });

	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcEffects{ .caster = 99, .effects = { Push(BANDIT), Push(DRAGON), Push(WOLF_OF_1) } }));
	REQUIRE(f.fake->Settle());
	const auto toAda = SentOf<Protocol::NpcEffects>(f, 1, MT::kNpcEffects, Protocol::DecodeNpcEffects);
	REQUIRE(toAda.size() == 1u);
	CHECK(toAda[0].second);
	CHECK(toAda[0].first.caster == 2u);
	CHECK(toAda[0].first.effects == std::vector<Protocol::NpcEffect>({ Push(BANDIT) }));
	const auto toCy = SentOf<Protocol::NpcEffects>(f, 3, MT::kNpcEffects, Protocol::DecodeNpcEffects);
	REQUIRE(toCy.size() == 1u);
	CHECK(toCy[0].first.effects == std::vector<Protocol::NpcEffect>({ Push(DRAGON) }));
	CHECK(f.fake->Take(2).empty());

	// The runner's own on its NPC (a copy it held a moment ago, its game refused it there): back to it, and to nobody else.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcEffects{ .effects = { Push(BANDIT) } }));
	REQUIRE(f.fake->Settle());
	const auto back = SentOf<Protocol::NpcEffects>(f, 1, MT::kNpcEffects, Protocol::DecodeNpcEffects);
	REQUIRE(back.size() == 1u);
	CHECK(back[0].first.caster == 1u);
	CHECK(back[0].first.effects == std::vector<Protocol::NpcEffect>({ Push(BANDIT) }));
	for (PeerId peer = 2; peer <= 3; ++peer) {
		CHECK(SentOf<Protocol::NpcEffects>(f, peer, MT::kNpcEffects, Protocol::DecodeNpcEffects).empty());
	}
}

TEST("effect server: a caster's effects past its budget are dropped")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { BANDIT, Why::kHave } } }));
	Forget(f, { 1, 2 });
	std::size_t passed = 0;
	for (int i = 0; i < 10; ++i) {
		Protocol::NpcEffects many;
		for (std::size_t k = 0; k < Protocol::MAX_NPC_EFFECTS; ++k) {
			many.effects.push_back(Push());
		}
		f.fake->Deliver(2, Protocol::Encode(many));
	}
	REQUIRE(f.fake->Settle());
	for (const auto& [msg, reliable] : SentOf<Protocol::NpcEffects>(f, 1, MT::kNpcEffects, Protocol::DecodeNpcEffects)) {
		passed += msg.effects.size();
	}
	CHECK(passed >= 96u);
	CHECK(passed < 10u * Protocol::MAX_NPC_EFFECTS);
}

TEST("effect server: a player's Slow Time goes to the others, the player named, within its budget")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(2, Protocol::Encode(Protocol::SlowTime{ .player = 7, .item = 0x00048AC9, .magnitude = 0.3f }));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 3 } }) {
		const auto got = SentOf<Protocol::SlowTime>(f, peer, MT::kSlowTimes, Protocol::DecodeSlowTime);
		REQUIRE(got.size() == 1u);
		CHECK(got[0].second);
		CHECK(got[0].first.player == 2u);
		CHECK(got[0].first.item == 0x00048AC9u);
	}
	CHECK(SentOf<Protocol::SlowTime>(f, 2, MT::kSlowTimes, Protocol::DecodeSlowTime).empty());
	for (int i = 0; i < 20; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::SlowTime{ .item = 0x00048AC9, .magnitude = 0.3f }));
	}
	REQUIRE(f.fake->Settle());
	CHECK(SentOf<Protocol::SlowTime>(f, 1, MT::kSlowTimes, Protocol::DecodeSlowTime).size() < 20u);
}

// ---- what players made, looks and companions (protocol 38) ----

namespace
{
	// A player's own paralysis poison on a bandit.
	Protocol::MadeEffect Poison(Protocol::NpcKey a_key = BANDIT)
	{
		return Protocol::MadeEffect{ .key = a_key, .base = 0x00073F30, .source = 0x00012EB7, .magnitude = 0.0f, .power = 1.0f, .seconds = 7, .area = 0, .type = 5, .casting = 1, .castingSource = 1 };
	}
	Protocol::Look Burn(Protocol::NpcKey a_key = BANDIT) { return Protocol::Look{ .key = a_key, .base = 0x00012FD0, .seconds = 1.0f }; }
	Protocol::Look BurnOn(std::uint32_t a_player) { return Protocol::Look{ .player = a_player, .base = 0x00012FD0, .seconds = 4.0f }; }
}

TEST("damage protocol: made effects, looks and companions read back as written, as messages 100 to 102, and carry forms")
{
	static_assert(Protocol::VERSION >= 38);
	static_assert(static_cast<std::uint8_t>(MT::kMadeEffects) == 100);
	static_assert(static_cast<std::uint8_t>(MT::kLooks) == 101);
	static_assert(static_cast<std::uint8_t>(MT::kAllies) == 102);
	const Protocol::MadeEffects made{ .caster = 2, .effects = { Poison(), Poison(WOLF_OF_1) } };
	CHECK(Protocol::DecodeMadeEffects(Protocol::Encode(made)) == made);
	auto flagged = Burn(WOLF_OF_1);
	flagged.flags = Protocol::kLookRunnerHas;
	const Protocol::Looks looks{ .sender = 3, .looks = { Burn(), flagged, BurnOn(3) } };
	CHECK(Protocol::DecodeLooks(Protocol::Encode(looks)) == looks);
	const Protocol::Allies allies{ .player = 1, .npcs = { BANDIT, WOLF_OF_1 } };
	CHECK(Protocol::DecodeAllies(Protocol::Encode(allies)) == allies);
	CHECK(Protocol::DecodeAllies(Protocol::Encode(Protocol::Allies{ .player = 1 })) == Protocol::Allies{ .player = 1 });
	for (const auto type : { MT::kMadeEffects, MT::kLooks, MT::kAllies }) {
		CHECK(FormTranslate::CarriesForms(type));
	}
}

TEST("damage protocol: the most fit in a datagram; more, or one that does not hold, is refused")
{
	Protocol::MadeEffects made;
	Protocol::Looks       looks;
	Protocol::Allies      allies;
	made.effects.assign(Protocol::MAX_NPC_EFFECTS, Poison());
	looks.looks.assign(Protocol::MAX_LOOKS, Burn());
	allies.npcs.assign(Protocol::MAX_ALLIES, BANDIT);
	auto madeBytes = Protocol::Encode(made);
	auto lookBytes = Protocol::Encode(looks);
	auto allyBytes = Protocol::Encode(allies);
	CHECK(madeBytes.size() == Protocol::MAX_MADE_EFFECTS_SIZE);
	CHECK(lookBytes.size() == Protocol::MAX_LOOKS_SIZE);
	CHECK(allyBytes.size() == Protocol::MAX_ALLIES_SIZE);
	CHECK(Protocol::DecodeMadeEffects(madeBytes) == made);
	CHECK(Protocol::DecodeLooks(lookBytes) == looks);
	CHECK(Protocol::DecodeAllies(allyBytes) == allies);
	madeBytes[5]++;
	lookBytes[5]++;
	allyBytes[5]++;
	CHECK(!Protocol::DecodeMadeEffects(madeBytes));
	CHECK(!Protocol::DecodeLooks(lookBytes));
	CHECK(!Protocol::DecodeAllies(allyBytes));

	const auto madeRefused = [](auto a_change) {
		auto effect = Poison();
		a_change(effect);
		return !Protocol::DecodeMadeEffects(Protocol::Encode(Protocol::MadeEffects{ .effects = { effect } }));
	};
	CHECK(madeRefused([](auto& a_e) { a_e.key = {}; }));
	CHECK(madeRefused([](auto& a_e) { a_e.base = 0; }));
	CHECK(madeRefused([](auto& a_e) { a_e.magnitude = std::nanf(""); }));
	CHECK(madeRefused([](auto& a_e) { a_e.power = -1.0f; }));
	CHECK(madeRefused([](auto& a_e) { a_e.seconds = Protocol::MAX_EFFECT_SECONDS + 1; }));
	CHECK(madeRefused([](auto& a_e) { a_e.area = Protocol::MAX_EFFECT_AREA + 1; }));
	CHECK(madeRefused([](auto& a_e) { a_e.type = Protocol::MAX_SPELL_TYPE + 1; }));
	CHECK(madeRefused([](auto& a_e) { a_e.casting = Protocol::MAX_CASTING_TYPE + 1; }));
	CHECK(madeRefused([](auto& a_e) { a_e.castingSource = Protocol::MAX_CASTING_SOURCE + 1; }));
	CHECK(madeRefused([](auto& a_e) { a_e.flags = Protocol::kEffectAllFlags + 1; }));
	const auto lookRefused = [](auto a_change) {
		auto look = Burn();
		a_change(look);
		return !Protocol::DecodeLooks(Protocol::Encode(Protocol::Looks{ .looks = { look } }));
	};
	CHECK(lookRefused([](auto& a_l) { a_l.key = {}; }));
	CHECK(lookRefused([](auto& a_l) { a_l.player = 1; }));  // on a player and an NPC both
	CHECK(lookRefused([](auto& a_l) { a_l.base = 0; }));
	CHECK(lookRefused([](auto& a_l) { a_l.seconds = 0.0f; }));
	CHECK(lookRefused([](auto& a_l) { a_l.seconds = std::nanf(""); }));
	CHECK(lookRefused([](auto& a_l) { a_l.seconds = Protocol::MAX_LOOK_SECONDS + 1.0f; }));
	CHECK(lookRefused([](auto& a_l) { a_l.flags = 2; }));
	CHECK(!Protocol::DecodeAllies(Protocol::Encode(Protocol::Allies{ .npcs = { {} } })));
}

TEST("damage form translate: an NPC or a magic effect the reader lacks is left out; a source it lacks is none; a player's look is kept")
{
	const Edges            e;
	const Protocol::NpcKey ofExtra{ 0x04000ABC, 0 };
	const Protocol::NpcKey ofB{ 0x03000ABC, 0 };
	const Protocol::NpcKey inGuest{ 0x01000ABC, 0 };
	auto                   poison = Poison(ofB);
	poison.source = 0x04000777;
	auto extraBase = Poison();
	extraBase.base = 0x04000456;
	const auto made = Protocol::DecodeMadeEffects(e.HostToGuest(Protocol::Encode(Protocol::MadeEffects{ .caster = 1, .effects = { poison, extraBase, Poison(ofExtra) } })));
	REQUIRE(made);
	REQUIRE(made->effects.size() == 1u);
	CHECK((made->effects[0].key == inGuest));
	CHECK(made->effects[0].source == 0u);
	CHECK(made->effects[0].base == 0x00073F30u);

	const auto looks = Protocol::DecodeLooks(e.HostToGuest(Protocol::Encode(Protocol::Looks{ .sender = 1, .looks = { Burn(ofB), Burn(ofExtra), BurnOn(1) } })));
	REQUIRE(looks);
	REQUIRE(looks->looks.size() == 2u);
	CHECK((looks->looks[0].key == inGuest));
	CHECK(looks->looks[1].player == 1u);

	const auto allies = Protocol::DecodeAllies(e.HostToGuest(Protocol::Encode(Protocol::Allies{ .player = 1, .npcs = { ofExtra, ofB, WOLF_OF_1 } })));
	REQUIRE(allies);
	CHECK(allies->npcs == std::vector<Protocol::NpcKey>({ inGuest, WOLF_OF_1 }));
}

TEST("damage server: a made effect goes to its NPC's runner alone; a look to every other player; companions only of those the sender runs")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { BANDIT, Why::kHave } } }));
	f.fake->Deliver(3, Protocol::Encode(Protocol::NpcClaims{ .claims = { { DRAGON, Why::kHave } } }));
	Forget(f, { 1, 2, 3 });

	f.fake->Deliver(2, Protocol::Encode(Protocol::MadeEffects{ .caster = 99, .effects = { Poison(BANDIT), Poison(WOLF_OF_1) } }));
	REQUIRE(f.fake->Settle());
	const auto made = SentOf<Protocol::MadeEffects>(f, 1, MT::kMadeEffects, Protocol::DecodeMadeEffects);
	REQUIRE(made.size() == 1u);
	CHECK(made[0].first.caster == 2u);
	CHECK(made[0].first.effects == std::vector<Protocol::MadeEffect>({ Poison(BANDIT) }));
	CHECK(f.fake->Take(2).empty());
	CHECK(f.fake->Take(3).empty());

	// A look on an NPC somebody runs and on the sender; not on another player, nor on an NPC nobody runs.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Looks{ .sender = 99, .looks = { Burn(BANDIT), BurnOn(2), BurnOn(1), Burn(WOLF_OF_1) } }));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 3 } }) {
		const auto looks = SentOf<Protocol::Looks>(f, peer, MT::kLooks, Protocol::DecodeLooks);
		REQUIRE(looks.size() == 1u);
		CHECK(looks[0].first.sender == 2u);
		CHECK(looks[0].first.looks == std::vector<Protocol::Look>({ Burn(BANDIT), BurnOn(2) }));
	}
	CHECK(f.fake->Take(2).empty());

	f.fake->Deliver(1, Protocol::Encode(Protocol::Allies{ .player = 99, .npcs = { BANDIT, DRAGON } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::Allies{}));
	REQUIRE(f.fake->Settle());
	const auto allies = SentOf<Protocol::Allies>(f, 2, MT::kAllies, Protocol::DecodeAllies);
	REQUIRE(allies.size() == 2u);
	CHECK(allies[0].second);
	CHECK((allies[0].first == Protocol::Allies{ .player = 1, .npcs = { BANDIT } }));
	CHECK((allies[1].first == Protocol::Allies{ .player = 1 }));
	CHECK(SentOf<Protocol::Allies>(f, 1, MT::kAllies, Protocol::DecodeAllies).empty());
}

TEST("damage server: looks, companions and made effects past their budgets are dropped")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { BANDIT, Why::kHave } } }));
	Forget(f, { 1, 2 });
	Protocol::Looks       looks;
	Protocol::MadeEffects made;
	looks.looks.assign(Protocol::MAX_LOOKS, Burn());
	made.effects.assign(Protocol::MAX_NPC_EFFECTS, Poison());
	for (int i = 0; i < 20; ++i) {
		f.fake->Deliver(2, Protocol::Encode(looks));
		f.fake->Deliver(2, Protocol::Encode(made));
		f.fake->Deliver(2, Protocol::Encode(Protocol::Allies{}));
	}
	REQUIRE(f.fake->Settle());
	std::size_t shown = 0, put = 0, said = 0;
	for (const auto& sent : f.fake->TakeSent(1)) {
		if (const auto one = Protocol::PeekType(sent.data) == MT::kLooks ? Protocol::DecodeLooks(sent.data) : std::nullopt) {
			shown += one->looks.size();
			CHECK(!sent.reliable);
		} else if (const auto effects = Protocol::PeekType(sent.data) == MT::kMadeEffects ? Protocol::DecodeMadeEffects(sent.data) : std::nullopt) {
			put += effects->effects.size();
		} else if (Protocol::PeekType(sent.data) == MT::kAllies) {
			++said;
		}
	}
	CHECK(shown >= 64u);
	CHECK(shown < 20u * Protocol::MAX_LOOKS);
	CHECK(put >= 96u);
	CHECK(put < 20u * Protocol::MAX_NPC_EFFECTS);
	CHECK(said >= 8u);
	CHECK(said < 20u);
}

// ---- the rules ----

TEST("effect rules: what a shout or a spell does to an NPC goes to its runner; what takes its health is taken in both, and what makes or moves something here")
{
	using namespace EffectRules;
	constexpr std::int32_t STAMINA = 26;
	constexpr std::int32_t SPEED_MULT = 30;
	// Unrelenting Force: its push to the runner, its health damage here.
	CHECK(OnCopy(kStagger, -1) == Route::kRunner);
	CHECK(OnCopy(kValueModifier, AV_HEALTH) == Route::kBoth);
	// Fire and Frost Breath: the fire's and the frost's on health in both; frost's slow, its push and paralysis to the runner.
	CHECK(OnCopy(kDualValueModifier, AV_HEALTH) == Route::kBoth);
	// A dual one whose second value is health, too.
	CHECK(OnCopy(kDualValueModifier, STAMINA, { .second = AV_HEALTH }) == Route::kBoth);
	CHECK(OnCopy(kDualValueModifier, STAMINA, { .second = 25 }) == Route::kRunner);
	// What gives health (Healing Hands on a friend's follower) is the real NPC's; what gives it back as it ends, too.
	CHECK(OnCopy(kValueModifier, AV_HEALTH, { .harms = false }) == Route::kRunner);
	CHECK(OnCopy(kValueModifier, AV_HEALTH, { .recovers = true }) == Route::kRunner);
	CHECK(OnCopy(kPeakValueModifier, SPEED_MULT) == Route::kRunner);
	CHECK(OnCopy(kParalysis, -1) == Route::kRunner);
	// Dismay, Kyne's Peace, Disarm, Dragonrend's and Soul Tear's scripts, Marked for Death's armor, a stamina drain.
	CHECK(OnCopy(kDemoralize, -1) == Route::kRunner);
	CHECK(OnCopy(kCalm, -1) == Route::kRunner);
	CHECK(OnCopy(kFrenzy, -1) == Route::kRunner);
	CHECK(OnCopy(kDisarm, -1) == Route::kRunner);
	CHECK(OnCopy(kScript, -1) == Route::kRunner);
	CHECK(OnCopy(kValueModifier, STAMINA) == Route::kRunner);
	CHECK(OnCopy(kAccumulateMagnitude, AV_HEALTH) == Route::kBoth);
	CHECK(OnCopy(kAbsorb, AV_HEALTH) == Route::kHere);
	CHECK(OnCopy(kTurnUndead, -1) == Route::kRunner);
	CHECK(OnCopy(kBanish, -1) == Route::kRunner);
	CHECK(OnCopy(kDispel, -1) == Route::kRunner);
	// Ours: an absorb gives to our player; a soul trap fills our gem; a raised corpse, a summon are this world's.
	CHECK(OnCopy(kAbsorb, STAMINA) == Route::kHere);
	CHECK(OnCopy(kSoulTrap, -1) == Route::kHere);
	CHECK(OnCopy(kReanimate, -1) == Route::kHere);
	CHECK(OnCopy(kCommandSummoned, -1) == Route::kHere);
	CHECK(OnCopy(kGrabActor, -1) == Route::kRunner);  // Vampiric Grip: the copy is put where its runner's NPC is
	CHECK(OnCopy(kTelekinesis, -1) == Route::kHere);
	CHECK(OnCopy(kSpawnHazard, -1) == Route::kHere);
	CHECK(OnCopy(kArchNone, -1) == Route::kHere);
	// What only shows: both.
	CHECK(OnCopy(kInvisibility, -1) == Route::kBoth);
	CHECK(OnCopy(kEtherealize, -1) == Route::kBoth);
	CHECK(RouteName(Route::kRunner) == "runner");

	// Every kind is sorted: a kind the game has but the list names not goes to the runner.
	for (std::int32_t kind = kValueModifier; kind <= kVampireLord; ++kind) {
		const auto route = OnCopy(kind, -1);
		CHECK((route == Route::kHere || route == Route::kRunner || route == Route::kBoth));
	}
}

TEST("effect rules: the scripts of a copy are told of an effect held back from it, by one game and once")
{
	using namespace EffectRules;
	constexpr std::uint32_t OURS = 2;
	constexpr std::uint32_t FRIENDS = 1;
	// Dragonrend and Unrelenting Force's push on a friend's Alduin, Einarth or phantom; one nobody runs just now.
	CHECK(TellsScripts(Route::kRunner, FRIENDS, OURS, false));
	CHECK(TellsScripts(Route::kRunner, 0, OURS, false));
	// Told by the engine: Fire Breath, taken here too; one whose NPC is ours by the time it goes, or is to be.
	CHECK(!TellsScripts(Route::kBoth, FRIENDS, OURS, false));
	CHECK(!TellsScripts(Route::kHere, FRIENDS, OURS, false));
	CHECK(!TellsScripts(Route::kRunner, OURS, OURS, false));
	CHECK(!TellsScripts(Route::kTake, FRIENDS, OURS, false));
	CHECK(!TellsScripts(Route::kRunner, FRIENDS, OURS, true));  // a phantom struck down by the word before
}

TEST("effect rules: an effect told and come back, its NPC ours on the way, is not told again; each telling answers for one")
{
	using namespace EffectRules;
	const Clock::time_point  t0{ 100s };
	ToldBook<std::uint32_t> book;
	CHECK(!book.Back(1, 0x100, t0));  // never told: the engine tells
	book.Told(1, 0x100, t0);
	CHECK(!book.Back(2, 0x100, t0));
	CHECK(!book.Back(1, 0x200, t0));
	CHECK(book.Back(1, 0x100, t0 + 1s));
	CHECK(!book.Back(1, 0x100, t0 + 1s));
	book.Told(1, 0x100, t0);  // two shouts on their way
	book.Told(1, 0x100, t0 + 1s);
	CHECK(book.Back(1, 0x100, t0 + 2s));
	CHECK(book.Back(1, 0x100, t0 + 2s));
	book.Told(1, 0x100, t0);
	CHECK(!book.Back(1, 0x100, t0 + ToldBook<std::uint32_t>::KEPT_FOR));  // its runner had it: this is another one
	book.Clear();
	CHECK(!book.Back(1, 0x100, t0));
}

TEST("effect rules: one that waits for its NPC is put on once the NPC is ours, and never in a world loaded meanwhile")
{
	using namespace EffectRules;
	const Clock::time_point t0{ std::chrono::hours(1) };
	Taking<int>             taking;
	std::vector<int>        put, lost;
	bool                    ours = false;
	const auto              look = [&](Clock::time_point a_now) {
		taking.Look(a_now, [&](int) { return ours; }, [&](int a_one) { put.push_back(a_one); }, [&](int a_one) { lost.push_back(a_one); });
	};
	taking.Wait(1, t0 + std::chrono::seconds{ 3 });
	look(t0);
	CHECK((put.empty() && lost.empty()));
	ours = true;
	look(t0 + std::chrono::seconds{ 1 });
	look(t0 + std::chrono::seconds{ 2 });
	CHECK((put == std::vector{ 1 } && lost.empty()));  // once
	ours = false;
	taking.Wait(2, t0 + std::chrono::seconds{ 3 });
	look(t0 + std::chrono::seconds{ 3 });
	CHECK((put.size() == 1 && lost == std::vector{ 2 }));
	// Asked for, then another save is loaded, and the word that the NPC is ours is read in the first frame there.
	taking.Wait(3, t0 + std::chrono::seconds{ 6 });
	taking.Forget();
	ours = true;
	look(t0 + std::chrono::seconds{ 5 });
	CHECK((put.size() == 1 && lost.size() == 1));
	while (!taking.Full()) {
		taking.Wait(4, t0);
	}
	taking.Forget();
	CHECK(!taking.Full());

	// The game's side: a load, a new game and the reset let go of all that is of the world, and the session's end of that too.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto effects = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Effects.cpp"));
	const auto body = [&](std::string_view a_head) {
		const auto from = effects.find(a_head);
		return from == std::string::npos ? std::string{} : effects.substr(from, effects.find("\n\t}\n", from) - from);
	};
	for (const char* gone : { "noted.clear();", "fails.clear();", "slowNoted.reset();", "looksNoted.clear();", "taking.Forget();", "lookBook.Clear();", "repeats.Clear();", "levels.Clear();", "toldOf.Clear();" }) {
		CHECK(body("\tvoid ForgetWorld()").contains(gone));
	}
	CHECK(body("\tvoid Clear()").contains("ForgetWorld();"));
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	std::size_t lists = 0;
	for (auto at = main.find("Effects::ForgetWorld();"); at != std::string::npos; at = main.find("Effects::ForgetWorld();", at + 1)) {
		++lists;
	}
	CHECK(lists == 3);
}

TEST("effect rules: the game's side keeps what is only told apart, and leaves out the second telling")
{
	const auto root = SourceTree::Root();
	if (!root) {
		return;
	}
	auto source = SourceTree::Read(*root / "src/game/Effects.cpp");
	std::erase_if(source, [](unsigned char a_c) { return a_c == ' ' || a_c == '\t' || a_c == '\n' || a_c == '\r'; });
	const auto count = [&](std::string_view a_what) {
		std::size_t n = 0;
		for (auto at = source.find(a_what); at != std::string::npos; at = source.find(a_what, at + 1)) {
			++n;
		}
		return n;
	};
	CHECK(count("fails.size()<MAX_FAILS){") == 1u);  // a flood of effects that hold on nobody takes no real one's room
	CHECK(count("noted.push_back(") == 1u);
	CHECK(count("toldOf.Told(*key,one.base,now);") == 1u);
	CHECK(count("a_msg.caster==ourId&&toldOf.Back(effect.key,") == 2u);  // a spell's, and what the player made
}

TEST("effect rules: a friend's effect put on here takes no health for good: it comes as their hit; everything else it does stands")
{
	using namespace EffectRules;
	CHECK(HoldsHealth(true, AV_HEALTH, -8.0f, false));
	CHECK(!HoldsHealth(true, AV_HEALTH, 8.0f, false));   // a heal
	CHECK(!HoldsHealth(true, AV_HEALTH, -8.0f, true));   // given back as it ends: the runner's alone
	CHECK(!HoldsHealth(true, 26, -8.0f, false));         // frost's stamina, shock's magicka
	CHECK(!HoldsHealth(false, AV_HEALTH, -8.0f, false));  // our player's, an NPC's, a trap's
}

TEST("effect rules: a friend's heal or cure helps our player; nothing harmful, lasting for ever or of another kind does")
{
	using namespace EffectRules;
	CHECK(HelpsPlayer(kValueModifier, false, false));
	CHECK(HelpsPlayer(kCureDisease, false, false));
	CHECK(!HelpsPlayer(kValueModifier, true, false));
	CHECK(!HelpsPlayer(kPeakValueModifier, false, true));
	CHECK(!HelpsPlayer(kScript, false, false));
	CHECK(!HelpsPlayer(kSummonCreature, false, false));
	CHECK(!HelpsPlayer(kAbsorb, false, false));
	CHECK(PeaceRules::JudgeMagic(true, false, false, false, true) == PeaceRules::Magic::kHelps);
	CHECK(PeaceRules::JudgeMagic(true, false, false, false) == PeaceRules::Magic::kRefused);
	CHECK(PeaceRules::JudgeMagic(true, true, false, false, true) == PeaceRules::Magic::kRefusedOn);
	CHECK(PeaceRules::JudgeMagic(true, false, false, false, false, true) == PeaceRules::Magic::kHarms);  // friendly fire on
	CHECK(PeaceRules::JudgeMagic(true, true, false, false, false, true) == PeaceRules::Magic::kRefusedOn);
	CHECK(PeaceRules::JudgeMagic(true, true, true, false, false, true) == PeaceRules::Magic::kRefused);
}

TEST("effect rules: a look is said once while it lasts, and again as it nears its end")
{
	using namespace EffectRules;
	CHECK(LookSeconds(0.0f, 15.0f) == 1.0f);
	CHECK(LookSeconds(4.0f, 15.0f) == 4.0f);
	CHECK(LookSeconds(60.0f, 15.0f) == 15.0f);
	const Clock::time_point t0{ 100s };
	LookBook                book;
	CHECK(book.Due(1, 0x10, 1.0f, t0));
	CHECK(!book.Due(1, 0x10, 1.0f, t0 + 500ms));
	CHECK(book.Due(1, 0x11, 1.0f, t0 + 500ms));
	CHECK(book.Due(2, 0x10, 1.0f, t0 + 500ms));
	CHECK(book.Due(1, 0x10, 1.0f, t0 + 850ms));
	CHECK(!book.Due(1, 0x10, 1.0f, t0 + 1500ms));
	// Full of looks that last: no more until one is over.
	book.Clear();
	for (std::uint32_t i = 0; i < LookBook::MAX_KEPT; ++i) {
		CHECK(book.Due(100 + i, 0x10, 15.0f, t0));
	}
	CHECK(!book.Due(1, 0x10, 1.0f, t0 + 1s));
	CHECK(book.Due(1, 0x10, 1.0f, t0 + 16s));
	CHECK(book.Size() == 1u);
}

TEST("effect rules: the Slow Time shout alone is shared, with a player in the same space within reach of the shouter")
{
	using namespace EffectRules;
	CHECK(SharedWithPlayers(kSlowTime, true));
	CHECK(!SharedWithPlayers(kSlowTime, false));  // a perk's, a potion's or a mod's slow: its player's own
	CHECK(!SharedWithPlayers(kEtherealize, true));
	CHECK(!SharedWithPlayers(kStagger, true));
	CHECK(SharesSlowTime(true, 100.0f));
	CHECK(SharesSlowTime(true, SLOW_TIME_WITHIN));
	CHECK(!SharesSlowTime(true, SLOW_TIME_WITHIN + 1.0f));
	CHECK(!SharesSlowTime(false, std::nullopt));
	CHECK(!SharesSlowTime(true, std::nullopt));
}

TEST("effect rules: the same effect on the same NPC goes once per RESEND_AFTER; another effect, NPC or item goes at once")
{
	using namespace EffectRules;
	const Clock::time_point t0{ 100s };
	Repeats<std::uint32_t> r;
	CHECK(r.Due(1, 0x100, 0, t0));
	CHECK(!r.Due(1, 0x100, 0, t0 + 100ms));
	CHECK(r.Due(1, 0x100, 1, t0 + 100ms));
	CHECK(r.Due(2, 0x100, 0, t0 + 100ms));
	CHECK(r.Due(1, 0x200, 0, t0 + 100ms));
	CHECK(r.Due(1, 0x100, 0, t0 + RESEND_AFTER));
	// It forgets old ones past MAX_KEPT.
	for (std::uint32_t i = 0; i < 300; ++i) {
		r.Due(1000 + i, 0x100, 0, t0 + 10s);
	}
	CHECK(r.Due(1000, 0x100, 0, t0 + 11s));
	CHECK(r.Size() <= 304u);
	r.Clear();
	CHECK(r.Size() == 0u);
}
