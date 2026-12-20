#include "Test.h"

#include "EffectLookBook.h"
#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/EffectLookRules.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <string>
#include <vector>

// Lasting effects seen (docs/DESIGN.md, "Lasting effects seen"): what shows on an actor on the wire, the server's book of
// it, what a game says of the actors it runs, and how another game shows it on the actor that shows it there.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Look = Protocol::EffectLook;
	using LookEffect = Protocol::LookEffect;
	using Facts = EffectLookRules::Facts;
	using Rider = EffectLookRules::Rider;
	using Where = EffectLookRules::Where;
	using Steady = std::chrono::steady_clock;

	constexpr Protocol::NpcKey SOLDIER{ 0x00012345, 0 };
	constexpr Protocol::NpcKey MAGE{ 0x00012346, 0 };
	constexpr Protocol::NpcKey SPAWN_OF_1{ 0xFF000801, 1 };

	constexpr std::uint32_t OAKFLESH = 0x0003AE9F;      // a flesh spell's effect (a kept shader)
	constexpr std::uint32_t OAKFLESH_SPELL = 0x0005AD5C;
	constexpr std::uint32_t FLAME_CLOAK = 0x0003AEA0;   // a cloak's (a kept shader and art)
	constexpr std::uint32_t INVISIBLE = 0x0001EA6A;     // Invisibility (no shader: refraction)
	constexpr std::uint32_t FORTIFY = 0x0003EB15;       // a fortify: nothing shows
	constexpr std::uint32_t BURNING = 0x000E40CD;       // a burn another's spell left (a kept shader)

	LookEffect E(std::uint32_t a_effect, std::uint16_t a_left = Protocol::LOOK_LASTING, std::uint32_t a_source = 0) { return { .effect = a_effect, .source = a_source, .left = a_left }; }

	Look PlayerLook(std::uint32_t a_player, std::vector<LookEffect> a_effects)
	{
		Look look;
		look.player = a_player;
		look.on = true;
		look.effects = std::move(a_effects);
		return look;
	}
	Look NpcLook(Protocol::NpcKey a_npc, std::vector<LookEffect> a_effects)
	{
		Look look;
		look.rider = a_npc;
		look.on = true;
		look.effects = std::move(a_effects);
		return look;
	}
	Look PlayerNone(std::uint32_t a_player) { return EffectLookBook::None({ a_player, {} }); }
	Look NpcNone(Protocol::NpcKey a_npc) { return EffectLookBook::None({ 0, a_npc }); }

	// A flesh spell's effect as the game reads it: a kept shader, a_left s left of a_duration.
	Facts Flesh(float a_elapsed = 10.0f, float a_duration = 60.0f)
	{
		return Facts{ .effect = OAKFLESH, .source = OAKFLESH_SPELL, .persist = true, .shader = true, .elapsed = a_elapsed, .duration = a_duration };
	}
	Facts Cloak(float a_elapsed = 0.0f, float a_duration = 60.0f)
	{
		return Facts{ .effect = FLAME_CLOAK, .source = 0x0003AE9E, .persist = true, .shader = true, .art = true, .elapsed = a_elapsed, .duration = a_duration };
	}
	Facts Invisible(float a_elapsed = 0.0f, float a_duration = 30.0f)
	{
		return Facts{ .effect = INVISIBLE, .source = 0x00027EB6, .invisibility = true, .elapsed = a_elapsed, .duration = a_duration };
	}
	Facts Fortify() { return Facts{ .effect = FORTIFY, .source = 0x0003EB16, .elapsed = 1.0f, .duration = 60.0f }; }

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

	std::vector<Protocol::EffectLooks> LooksTo(Fixture& a_fixture, PeerId a_peer)
	{
		std::vector<Protocol::EffectLooks> out;
		for (auto& sent : a_fixture.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kEffectLooks) {
				CHECK(sent.reliable);
				if (auto msg = Protocol::DecodeEffectLooks(sent.data)) {
					out.push_back(std::move(*msg));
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

	auto RunsNone() { return [](const Protocol::NpcKey&) { return false; }; }
	auto RunsSoldier() { return [](const Protocol::NpcKey& a_key) { return a_key == SOLDIER; }; }

	std::set<std::uint32_t> Ids(const std::vector<std::uint32_t>& a_ids) { return { a_ids.begin(), a_ids.end() }; }
}

// ---- the message ----

TEST("effect looks protocol: sets read back as they were written, as message 91 of protocol 35, and carry forms")
{
	const Protocol::EffectLooks msg{ .sender = 2,
		.full = true,
		.looks = { PlayerLook(2, { E(OAKFLESH, 512, OAKFLESH_SPELL), E(INVISIBLE, 300) }), NpcLook(SOLDIER, { E(FLAME_CLOAK) }), NpcLook(SPAWN_OF_1, { E(BURNING, 40, 0x000E40CC) }),
			NpcLook(MAGE, {}), PlayerNone(3), NpcNone({ 0x00054321, 0 }) } };
	CHECK(Protocol::DecodeEffectLooks(Protocol::Encode(msg)) == msg);
	CHECK(Protocol::PeekType(Protocol::Encode(msg)) == MT::kEffectLooks);
	CHECK(Protocol::DecodeEffectLooks(Protocol::Encode(Protocol::EffectLooks{})) == Protocol::EffectLooks{});
	static_assert(static_cast<int>(MT::kEffectLooks) == 91);
	static_assert(Protocol::VERSION >= 35);
	CHECK(FormTranslate::CarriesForms(MT::kEffectLooks));
}

TEST("effect looks protocol: an end is written with no effects; the longest fits; nobody, a player's naming an NPC, an effect 0 or twice, too many, on or full not 0 or 1 are refused")
{
	// Whatever effects the caller left in an end are not written.
	auto end = PlayerLook(1, { E(OAKFLESH) });
	end.on = false;
	const auto read = Protocol::DecodeEffectLooks(Protocol::Encode(Protocol::EffectLooks{ .looks = { end } }));
	REQUIRE(read);
	REQUIRE(read->looks.size() == 1u);
	CHECK(read->looks[0] == PlayerNone(1));

	Protocol::EffectLooks many{ .full = true };
	for (std::uint32_t i = 0; i < Protocol::MAX_EFFECT_LOOKS; ++i) {
		std::vector<LookEffect> effects;
		for (std::uint32_t e = 0; e < Protocol::MAX_LOOK_EFFECTS; ++e) {
			effects.push_back(E(0x00100000 + e, static_cast<std::uint16_t>(e), 0x00200000 + e));
		}
		many.looks.push_back(NpcLook({ 0x00300000 + i, 0 }, effects));
	}
	const auto bytes = Protocol::Encode(many);
	CHECK(bytes.size() == Protocol::MAX_EFFECT_LOOKS_SIZE);
	CHECK(Protocol::DecodeEffectLooks(bytes) == many);
	many.looks.push_back(NpcLook(SOLDIER, { E(OAKFLESH) }));
	CHECK(Protocol::DecodeEffectLooks(Protocol::Encode(many))->looks.size() == Protocol::MAX_EFFECT_LOOKS);  // cut by the writer
	many.looks.resize(1);
	many.looks[0].effects.push_back(E(OAKFLESH));
	CHECK(Protocol::DecodeEffectLooks(Protocol::Encode(many))->looks[0].effects.size() == Protocol::MAX_LOOK_EFFECTS);

	CHECK(!Protocol::DecodeEffectLooks(Protocol::Encode(Protocol::EffectLooks{ .looks = { NpcLook({ 0, 0 }, { E(OAKFLESH) }) } })));
	CHECK(!Protocol::DecodeEffectLooks(Protocol::Encode(Protocol::EffectLooks{ .looks = { NpcLook(SOLDIER, { E(0) }) } })));
	CHECK(!Protocol::DecodeEffectLooks(Protocol::Encode(Protocol::EffectLooks{ .looks = { NpcLook(SOLDIER, { E(OAKFLESH, 10), E(OAKFLESH, 20) }) } })));
	// The writer leaves a player's NPC out; written by hand, a player's set that names one is refused.
	constexpr std::size_t FIRST = 1 + 4 + 1 + 1;  // type, sender, full, count
	auto withNpc = Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, { E(OAKFLESH) }) } });
	withNpc[FIRST + 4] = 0x01;
	CHECK(!Protocol::DecodeEffectLooks(withNpc));
	auto badOn = Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, {}) } });
	badOn[FIRST + 12] = 2;
	CHECK(!Protocol::DecodeEffectLooks(badOn));
	// An end with effects (written by hand) is refused.
	auto endWith = Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, { E(OAKFLESH) }) } });
	endWith[FIRST + 12] = 0;
	CHECK(!Protocol::DecodeEffectLooks(endWith));
	auto badFull = Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, {}) } });
	badFull[5] = 2;
	CHECK(!Protocol::DecodeEffectLooks(badFull));
	auto tooMany = Protocol::Encode(Protocol::EffectLooks{});
	tooMany[6] = static_cast<std::uint8_t>(Protocol::MAX_EFFECT_LOOKS + 1);
	CHECK(!Protocol::DecodeEffectLooks(tooMany));
	auto tooManyEffects = Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, {}) } });
	tooManyEffects[FIRST + 13] = static_cast<std::uint8_t>(Protocol::MAX_LOOK_EFFECTS + 1);
	CHECK(!Protocol::DecodeEffectLooks(tooManyEffects));
	auto shortOne = Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, { E(OAKFLESH) }) } });
	shortOne.pop_back();
	CHECK(!Protocol::DecodeEffectLooks(shortOne));
	auto longOne = Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, { E(OAKFLESH) }) } });
	longOne.push_back(0);
	CHECK(!Protocol::DecodeEffectLooks(longOne));
	CHECK(Protocol::EffectLookHolds(PlayerNone(1)));
	CHECK(Protocol::EffectLookHolds(NpcLook(SOLDIER, {})));
	CHECK(!Protocol::EffectLookHolds(Look{}));
}

TEST("effect looks form translate: an NPC the reader lacks is left out; an effect it lacks is left out of the set, a source it lacks becomes none")
{
	const Edges         e;
	const std::uint32_t ofB = 0x03000ABC;      // B.esp's in the host's numbering
	const std::uint32_t ofExtra = 0x04000ABC;  // Extra.esp's: the guest lacks it
	const std::uint32_t inGuest = 0x01000ABC;

	const auto looks = Protocol::DecodeEffectLooks(e.HostToGuest(Protocol::Encode(Protocol::EffectLooks{ .sender = 1,
		.looks = { PlayerLook(1, { E(OAKFLESH, 100, ofExtra), E(ofB, 50, ofB), E(ofExtra) }), NpcLook({ ofExtra, 0 }, { E(OAKFLESH) }), NpcLook(SOLDIER, { E(ofExtra) }),
			NpcLook(SPAWN_OF_1, { E(BURNING, 20, 0x000E40CC) }), NpcNone(MAGE) } })));
	REQUIRE(looks);
	CHECK(looks->sender == 1u);
	CHECK(looks->looks == std::vector<Look>({ PlayerLook(1, { E(OAKFLESH, 100, 0), E(inGuest, 50, inGuest) }), NpcLook(SOLDIER, {}), NpcLook(SPAWN_OF_1, { E(BURNING, 20, 0x000E40CC) }),
							  NpcNone(MAGE) }));
}

// ---- the server's book ----

TEST("effect looks book: a player says only their own set, an NPC's only its runner; each change once; an end of nothing is nothing")
{
	EffectLookBook::Book book;
	const auto           flesh = PlayerLook(1, { E(OAKFLESH, 600) });
	CHECK(book.Take(1, { flesh }, RunsNone()) == std::vector<Look>({ flesh }));
	CHECK(book.Take(1, { flesh }, RunsNone()).empty());  // the same again
	CHECK(book.Take(2, { PlayerLook(1, { E(INVISIBLE) }) }, RunsNone()).empty());  // not Bo's to say
	const auto recast = PlayerLook(1, { E(OAKFLESH, 900) });
	CHECK(book.Take(1, { recast }, RunsNone()) == std::vector<Look>({ recast }));  // cast again: its time left grew
	CHECK(book.Take(1, { NpcLook(SOLDIER, { E(FLAME_CLOAK) }) }, RunsNone()).empty());  // Ada does not run the soldier
	CHECK(book.Take(2, { NpcLook(SOLDIER, { E(FLAME_CLOAK) }) }, RunsSoldier()) == std::vector<Look>({ NpcLook(SOLDIER, { E(FLAME_CLOAK) }) }));
	CHECK(book.Take(0, { PlayerLook(0, {}) }, RunsNone()).empty());
	CHECK(book.Refused() == 3u);
	CHECK(book.Count() == 2u);
	CHECK(book.Take(2, { PlayerNone(2) }, RunsNone()).empty());  // nothing showed on Bo
	CHECK(book.Take(1, { PlayerNone(1) }, RunsNone()) == std::vector<Look>({ PlayerNone(1) }));
	CHECK(book.All() == std::vector<Look>({ NpcLook(SOLDIER, { E(FLAME_CLOAK) }) }));
}

TEST("effect looks book: a leaver's sets and their NPCs' end; owed changes go as their newest state; a handed NPC's set is its new runner's")
{
	EffectLookBook::Book book;
	(void)book.Take(1, { PlayerLook(1, { E(OAKFLESH) }), NpcLook(SOLDIER, { E(BURNING, 30) }) }, RunsSoldier());
	(void)book.Take(2, { PlayerLook(2, { E(INVISIBLE, 200) }) }, RunsNone());
	const auto ended = book.Leave(1);
	CHECK(ended.size() == 2u);
	CHECK(std::ranges::find(ended, PlayerNone(1)) != ended.end());
	CHECK(std::ranges::find(ended, NpcNone(SOLDIER)) != ended.end());
	CHECK(book.All() == std::vector<Look>({ PlayerLook(2, { E(INVISIBLE, 200) }) }));

	book.Owe(2, PlayerLook(2, { E(INVISIBLE, 200) }));
	(void)book.Take(2, { PlayerNone(2) }, RunsNone());
	Look next;
	CHECK(book.NextOwed(2, next));
	CHECK(next == PlayerNone(2));
	CHECK(!book.Owes(2));

	// The soldier goes from Ada's game to Bo's with the same burn: passed on again with its new sender; Ada's leave keeps it.
	CHECK(book.Take(1, { NpcLook(SOLDIER, { E(BURNING) }) }, RunsSoldier()).size() == 1u);
	CHECK(book.Take(2, { NpcLook(SOLDIER, { E(BURNING) }) }, RunsSoldier()).size() == 1u);
	CHECK(book.Leave(1).empty());
	CHECK(book.Leave(2) == std::vector<Look>({ NpcNone(SOLDIER) }));
	book.Owe(3, PlayerLook(3, {}));
	book.Clear();
	CHECK(!book.Owes(3));
	CHECK(book.Count() == 0u);
}

TEST("effect looks server: a set goes to the others with its sender named, only from whoever may say it; a joiner hears them all; a leaver's end")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { SOLDIER, Protocol::ClaimWhy::kHave } } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	// Bo's word of Ada's player and of Ada's soldier is nobody's.
	f.fake->Deliver(2, Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, { E(OAKFLESH) }), NpcLook(SOLDIER, { E(FLAME_CLOAK) }) } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(2).empty());

	f.fake->Deliver(1, Protocol::Encode(Protocol::EffectLooks{ .sender = 99,
		.looks = { PlayerLook(1, { E(OAKFLESH, 600) }), NpcLook(SOLDIER, { E(FLAME_CLOAK) }), PlayerLook(2, { E(INVISIBLE) }) } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	const auto toBo = LooksTo(f, 2);
	REQUIRE(toBo.size() == 1u);
	CHECK(toBo[0].sender == 1u);
	CHECK(!toBo[0].full);
	CHECK(toBo[0].looks == std::vector<Look>({ PlayerLook(1, { E(OAKFLESH, 600) }), NpcLook(SOLDIER, { E(FLAME_CLOAK) }) }));

	// The same again is not passed on.
	f.fake->Deliver(1, Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerLook(1, { E(OAKFLESH, 600) }) } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(2).empty());

	// Cy joins: every set, as a full list (a cloak cast before Cy joined shows for Cy too).
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto toCy = LooksTo(f, 3);
	REQUIRE(toCy.size() == 1u);
	CHECK(toCy[0].full);
	CHECK(toCy[0].looks.size() == 2u);
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	// Ada's flesh ends: Bo and Cy hear it.
	f.fake->Deliver(1, Protocol::Encode(Protocol::EffectLooks{ .looks = { PlayerNone(1) } }));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 2 }, PeerId{ 3 } }) {
		const auto none = LooksTo(f, peer);
		REQUIRE(none.size() == 1u);
		CHECK(none[0].looks == std::vector<Look>({ PlayerNone(1) }));
	}

	// Ada leaves: Bo and Cy hear her soldier's cloak end.
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { PeerId{ 2 }, PeerId{ 3 } }) {
		const auto ends = LooksTo(f, peer);
		REQUIRE(ends.size() == 1u);
		CHECK(ends[0].looks == std::vector<Look>({ NpcNone(SOLDIER) }));
	}
}

// ---- what a game says of its own ----

TEST("effect looks visible: a kept shader or art, or Invisibility; not a flash, a hidden one, one off, over, dispelled, or of a record made as the game ran")
{
	CHECK(EffectLookRules::Visible(Flesh()));
	CHECK(EffectLookRules::Visible(Cloak()));
	CHECK(EffectLookRules::Visible(Invisible()));
	auto lasting = Flesh(500.0f, 0.0f);  // an ability's or a worn enchantment's: no end of its own
	CHECK(EffectLookRules::Visible(lasting));
	CHECK(!EffectLookRules::Visible(Fortify()));
	auto flash = Flesh();
	flash.persist = false;  // its shader plays on the hit only
	CHECK(!EffectLookRules::Visible(flash));
	auto hidden = Flesh();
	hidden.noHitEffect = true;
	CHECK(!EffectLookRules::Visible(hidden));
	auto bare = Flesh();
	bare.shader = false;
	CHECK(!EffectLookRules::Visible(bare));
	auto off = Flesh();
	off.inactive = true;
	CHECK(!EffectLookRules::Visible(off));
	auto gone = Flesh();
	gone.dispelled = true;
	CHECK(!EffectLookRules::Visible(gone));
	CHECK(!EffectLookRules::Visible(Flesh(60.0f, 60.0f)));
	auto runtime = Flesh();
	runtime.runtime = true;
	CHECK(!EffectLookRules::Visible(runtime));
	CHECK(!EffectLookRules::Visible(Facts{}));
}

TEST("effect looks left: tenths of a second left, at least one; none of its own is lasting")
{
	CHECK(EffectLookRules::LeftOf(Flesh(10.0f, 60.0f)) == 500);
	CHECK(EffectLookRules::LeftOf(Flesh(59.99f, 60.0f)) == 1);
	CHECK(EffectLookRules::LeftOf(Flesh(0.0f, 0.0f)) == Protocol::LOOK_LASTING);
	CHECK(EffectLookRules::LeftOf(Flesh(0.0f, -1.0f)) == Protocol::LOOK_LASTING);
	CHECK(EffectLookRules::LeftOf(Flesh(0.0f, 1.0e9f)) == Protocol::LOOK_LASTING - 1);
	CHECK(EffectLookRules::LeftOf(Flesh(-5.0f, 10.0f)) == 100);
	CHECK(EffectLookRules::Longer(Protocol::LOOK_LASTING, 10));
	CHECK(!EffectLookRules::Longer(10, Protocol::LOOK_LASTING));
	CHECK(!EffectLookRules::Longer(Protocol::LOOK_LASTING, Protocol::LOOK_LASTING));
	CHECK(EffectLookRules::Longer(11, 10));
}

TEST("effect looks pick: the visible ones, each record once with its longest time left, Invisibility first past the most, sorted; a runtime source is none")
{
	auto runtimeSource = Cloak();
	runtimeSource.source = 0xFF000123;  // a potion the player made
	const auto set = EffectLookRules::Pick({ Fortify(), Flesh(50.0f), Flesh(10.0f), runtimeSource, Invisible(5.0f) });
	CHECK(set == std::vector<LookEffect>({ E(INVISIBLE, 250, 0x00027EB6), E(OAKFLESH, 500, OAKFLESH_SPELL), E(FLAME_CLOAK, 600, 0) }));
	CHECK(EffectLookRules::Pick({ Fortify() }).empty());
	CHECK(EffectLookRules::Pick({}).empty());

	// More than fit: Invisibility kept, then the longest left.
	std::vector<Facts> many;
	for (std::uint32_t i = 0; i < Protocol::MAX_LOOK_EFFECTS + 4; ++i) {
		auto one = Flesh(0.0f, 10.0f + static_cast<float>(i));
		one.effect = 0x00100000 + i;
		many.push_back(one);
	}
	many.push_back(Invisible(0.0f, 1.0f));
	const auto picked = EffectLookRules::Pick(many);
	REQUIRE(picked.size() == Protocol::MAX_LOOK_EFFECTS);
	CHECK(std::ranges::is_sorted(picked, {}, &LookEffect::effect));
	CHECK(std::ranges::any_of(picked, [](const LookEffect& a_one) { return a_one.effect == INVISIBLE; }));
	CHECK(std::ranges::none_of(picked, [](const LookEffect& a_one) { return a_one.effect == 0x00100000; }));  // the shortest out
	CHECK(std::ranges::any_of(picked, [](const LookEffect& a_one) { return a_one.effect == 0x00100000 + Protocol::MAX_LOOK_EFFECTS + 3; }));
	CHECK(Protocol::EffectLookHolds(EffectLookRules::LookOf({ 1, {} }, picked)));
	CHECK(EffectLookRules::LookOf({ 0, SOLDIER }, {}) == NpcNone(SOLDIER));
}

TEST("effect looks said: a set is said when it changes or an effect is cast again, not as its time runs down; nothing said before and nothing now is nothing; one gone ends")
{
	EffectLookRules::Said said;
	const auto            t0 = Steady::now();
	const Rider           ada{ 1, {} };
	const Rider           soldier{ 0, SOLDIER };
	CHECK(!said.Due(ada, {}, t0));  // nothing shows, nothing said
	CHECK(said.Due(ada, { E(OAKFLESH, 600) }, t0));
	said.Note(ada, { E(OAKFLESH, 600) }, t0);
	CHECK(!said.Due(ada, { E(OAKFLESH, 600) }, t0));
	CHECK(!said.Due(ada, { E(OAKFLESH, 500) }, t0 + 10s));  // running down
	CHECK(!said.Due(ada, { E(OAKFLESH, 510) }, t0 + 10s));  // a little slack (a frame's reading)
	CHECK(said.Due(ada, { E(OAKFLESH, 600) }, t0 + 10s));   // cast again: 10 s more than it should have
	CHECK(said.Due(ada, { E(OAKFLESH, 600), E(INVISIBLE, 300) }, t0 + 1s));  // another
	CHECK(said.Due(ada, { E(FLAME_CLOAK, 600) }, t0 + 1s));  // a different one
	CHECK(said.Due(ada, { E(OAKFLESH) }, t0 + 1s));  // now lasting (worn)
	CHECK(said.Due(ada, {}, t0 + 1s));  // ended
	said.Note(soldier, { E(BURNING, 40) }, t0);
	CHECK(said.Count() == 2u);
	said.Note(ada, {}, t0 + 2s);  // its end said
	CHECK(said.Count() == 1u);
	CHECK(!said.Due(ada, {}, t0 + 3s));
	// The soldier is no longer ours (handed over, or gone): its end is said once.
	CHECK(said.Gone({ ada }) == std::vector<Rider>({ soldier }));
	CHECK(said.Gone({ ada }).empty());
	CHECK(said.Count() == 0u);

	// Batches of at most MAX_EFFECT_LOOKS.
	std::vector<Look> looks(Protocol::MAX_EFFECT_LOOKS + 3, NpcLook(SOLDIER, { E(BURNING) }));
	const auto        batches = EffectLookRules::Batch(looks);
	REQUIRE(batches.size() == 2u);
	CHECK(batches[0].looks.size() == Protocol::MAX_EFFECT_LOOKS);
	CHECK(batches[1].looks.size() == 3u);
	CHECK(EffectLookRules::Batch({}).empty());
}

// ---- shown here ----

TEST("effect looks wanted: each set replaces its actor's, an end takes it away, a full list replaces all; each effect until its time left and a grace; a leaver's go")
{
	EffectLookRules::Wanted wanted;
	const auto              t0 = Steady::now();
	const Rider             ada{ 1, {} };
	const Rider             bo{ 2, {} };
	const Rider             soldier{ 0, SOLDIER };
	wanted.Heard({ .sender = 1, .looks = { PlayerLook(1, { E(OAKFLESH, 100), E(INVISIBLE) }), NpcLook(SOLDIER, { E(BURNING, 20) }) } }, t0);
	wanted.Heard({ .sender = 2, .looks = { PlayerLook(2, { E(FLAME_CLOAK) }) } }, t0);
	CHECK(wanted.Count() == 3u);
	CHECK(wanted.Of(ada, t0 + 5s).size() == 2u);
	CHECK(wanted.Has(ada, OAKFLESH, t0 + 12s));                  // 10 s left and the grace
	CHECK(!wanted.Has(ada, OAKFLESH, t0 + 10s + EffectLookRules::END_GRACE + 1s));
	CHECK(wanted.Has(ada, INVISIBLE, t0 + 1000s));               // lasting
	CHECK(wanted.SenderOf(soldier) == 1u);
	// A new set replaces the old; an empty one (the reader lacks them all) is kept, empty.
	wanted.Heard({ .sender = 1, .looks = { PlayerLook(1, { E(FLAME_CLOAK, 50) }), NpcLook(MAGE, {}) } }, t0 + 1s);
	CHECK(!wanted.Has(ada, OAKFLESH, t0 + 1s));
	CHECK(wanted.Has(ada, FLAME_CLOAK, t0 + 1s));
	CHECK(wanted.Count() == 4u);
	CHECK(wanted.Of({ 0, MAGE }, t0).empty());
	// An end.
	wanted.Heard({ .sender = 1, .looks = { NpcNone(MAGE) } }, t0 + 2s);
	CHECK(wanted.Count() == 3u);
	// Ada leaves: her set and her soldier's go; Bo's stays.
	wanted.Left(1);
	CHECK(wanted.Riders() == std::vector<Rider>({ bo }));
	// A full list (a joiner's) replaces everything known.
	wanted.Heard({ .sender = 0, .full = true, .looks = { NpcLook(SOLDIER, { E(BURNING) }) } }, t0 + 3s);
	CHECK(wanted.Riders() == std::vector<Rider>({ soldier }));
	CHECK(wanted.SenderOf(soldier) == 0u);
	wanted.Clear();
	CHECK(wanted.Count() == 0u);
}

TEST("effect looks judge: put on what is wanted and not shown; kept while alive; again once dropped after a cool; off when not wanted, shown by the engine, or not a stand-in or copy")
{
	const auto                      t0 = Steady::now();
	const std::vector<EffectLookRules::Want> wants{ { .effect = OAKFLESH }, { .effect = FLAME_CLOAK }, { .effect = INVISIBLE } };
	// Nothing of ours yet, the engine shows the cloak (the stand-in cast it too).
	auto plan = EffectLookRules::Judge(Where::kStandIn, wants, { FLAME_CLOAK }, {}, t0);
	CHECK(Ids(plan.apply) == std::set<std::uint32_t>({ OAKFLESH, INVISIBLE }));
	CHECK(plan.native == std::vector<std::uint32_t>({ FLAME_CLOAK }));
	CHECK(plan.keep.empty());
	CHECK(plan.stop.empty());

	// Ours: the flesh alive, the invisibility dropped just now, a burn no longer wanted, and the cloak the engine shows now.
	std::map<std::uint32_t, EffectLookRules::Shown> ours{ { OAKFLESH, { .alive = true, .at = t0 } }, { INVISIBLE, { .alive = false, .at = t0 } },
		{ BURNING, { .alive = true, .at = t0 } }, { FLAME_CLOAK, { .alive = true, .at = t0 } } };
	plan = EffectLookRules::Judge(Where::kCopy, wants, { FLAME_CLOAK }, ours, t0 + 500ms);
	CHECK(plan.keep == std::vector<std::uint32_t>({ OAKFLESH }));
	CHECK(plan.apply.empty());  // the invisibility within its cool
	CHECK(Ids(plan.stop) == std::set<std::uint32_t>({ BURNING, FLAME_CLOAK }));
	plan = EffectLookRules::Judge(Where::kCopy, wants, { FLAME_CLOAK }, ours, t0 + EffectLookRules::REAPPLY_COOL);
	CHECK(plan.apply == std::vector<std::uint32_t>({ INVISIBLE }));

	// Our own player or an NPC we run, or none: nothing put on, ours all off.
	for (const auto where : { Where::kOurs, Where::kNone }) {
		plan = EffectLookRules::Judge(where, wants, {}, ours, t0);
		CHECK(plan.apply.empty());
		CHECK(plan.keep.empty());
		CHECK(plan.stop.size() == ours.size());
	}

	// Invisibility's refraction: wanted on a stand-in or copy, not when the engine shows it, never on ours.
	CHECK(EffectLookRules::Refract(Where::kStandIn, true, false));
	CHECK(EffectLookRules::Refract(Where::kCopy, true, false));
	CHECK(!EffectLookRules::Refract(Where::kCopy, true, true));
	CHECK(!EffectLookRules::Refract(Where::kCopy, false, false));
	CHECK(!EffectLookRules::Refract(Where::kOurs, true, false));
}

TEST("effect looks natives: a stand-in's or a copy's own visible effect it cast itself, its runner's set lacking it, old enough, in a session old enough, is ended; nothing else")
{
	EffectLookRules::NativeFacts native{ .facts = Flesh(3.0f), .selfCast = true, .wanted = false, .session = 10s };
	CHECK(EffectLookRules::EndNative(Where::kStandIn, native));
	CHECK(EffectLookRules::EndNative(Where::kCopy, native));
	CHECK(!EffectLookRules::EndNative(Where::kOurs, native));  // ours is ours
	CHECK(!EffectLookRules::EndNative(Where::kNone, native));
	auto wanted = native;
	wanted.wanted = true;  // its runner has it too
	CHECK(!EffectLookRules::EndNative(Where::kStandIn, wanted));
	auto another = native;
	another.selfCast = false;  // another's spell on it
	CHECK(!EffectLookRules::EndNative(Where::kStandIn, another));
	auto young = native;
	young.facts = Flesh(1.0f);  // its runner's set is still on its way
	CHECK(!EffectLookRules::EndNative(Where::kStandIn, young));
	auto early = native;
	early.session = 1s;
	CHECK(!EffectLookRules::EndNative(Where::kStandIn, early));
	auto unseen = native;
	unseen.facts = Fortify();  // nothing of it shows: not the look's
	CHECK(!EffectLookRules::EndNative(Where::kStandIn, unseen));
}

TEST("effect looks text: a set and an actor for the developer channel")
{
	CHECK(EffectLookRules::Text({}) == "none");
	CHECK(EffectLookRules::Text({ E(OAKFLESH, 500), E(INVISIBLE) }) == "0003AE9F@500,0001EA6A@lasting");
	CHECK(EffectLookRules::RiderText({ 2, {} }) == "player:2");
	CHECK(EffectLookRules::RiderText({ 0, SOLDIER }) == "npc:00012345");
	CHECK(EffectLookRules::RiderText({ 0, SPAWN_OF_1 }) == "npc:FF000801@1");
}
