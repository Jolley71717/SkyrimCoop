#include "Test.h"

#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/PlayerHitRules.h"

#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// One pipe for what NPCs do to players (docs/DESIGN.md, "Combat"): which game decides each hit on a player, the message
// that carries the one kind a copy never replays, the server passing it on, and the numbers that keep it to once.

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using namespace PlayerHitRules;

	constexpr Protocol::NpcKey BANDIT{ 0x00012345, 0 };
	constexpr Protocol::NpcKey DRAGON{ 0x0001CA05, 0 };
	constexpr Protocol::NpcKey WOLF_OF_1{ 0xFF000801, 1 };

	constexpr std::uint8_t TARGET_ACTOR = static_cast<std::uint8_t>(Delivery::kTargetActor);

	Protocol::PlayerHit Hit(std::uint32_t a_seq, Protocol::NpcKey a_key = BANDIT)
	{
		return Protocol::PlayerHit{ .seq = a_seq, .attacker = a_key, .item = 0x0001C789, .index = 0, .source = 0, .magnitude = 25.0f, .power = 1.0f, .castingSource = 3, .flags = 0 };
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

	// The host's and a guest's load orders: B.esp is 03 in the host's game and 01 in the guest's; Extra.esp is the host's.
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

// ---- the rules ----

TEST("player hit rules: a target-actor spell alone goes from the NPC's runner's game; a blow, a projectile, an area, a touch, a self or a constant effect is the victim's")
{
	CHECK(PipeOf(TARGET_ACTOR, false) == Pipe::kRunner);
	CHECK(PipeOf(TARGET_ACTOR, true) == Pipe::kVictim);  // an ability, a worn enchantment: the wearer's own
	for (const auto delivery : { Delivery::kSelf, Delivery::kTouch, Delivery::kAimed, Delivery::kTargetLocation, Delivery::kNone }) {
		CHECK(PipeOf(static_cast<std::uint8_t>(delivery), false) == Pipe::kVictim);
	}
}

TEST("player hit rules: the runner sends its NPC's target-actor harm on a stand-in, spares its player's companion's, and leaves the rest")
{
	CHECK(JudgeAtRunner(true, false, Pipe::kRunner, true) == AtRunner::kSend);
	CHECK(JudgeAtRunner(true, false, Pipe::kRunner, false) == AtRunner::kSend);   // a buff or a curse that helps: the victim's game decides
	CHECK(JudgeAtRunner(true, true, Pipe::kRunner, true) == AtRunner::kSpared);   // friendly fire is off
	CHECK(JudgeAtRunner(true, true, Pipe::kRunner, false) == AtRunner::kSend);    // a companion's heal on a friend
	CHECK(JudgeAtRunner(false, false, Pipe::kRunner, true) == AtRunner::kNotOurs);  // a copy of another game's NPC: its runner sends
	CHECK(JudgeAtRunner(true, false, Pipe::kVictim, true) == AtRunner::kNotOurs);   // the friend's game sees it from its copy
}

TEST("player hit rules: with friendly fire on, a player's harm goes the way their help does, and a stand-in's blow lands on our player alone")
{
	CHECK(JudgeOurs(Pipe::kRunner, false, true) == AtRunner::kSend);
	CHECK(JudgeOurs(Pipe::kVictim, false, true) == AtRunner::kNotOurs);  // aimed: the friend's game replays it, and takes it there
	CHECK(JudgeHeard(true, false, true, true, true, false, true) == Heard::kApply);
	CHECK(JudgeHeard(true, false, true, true, true, false, false) == Heard::kFriendly);  // the victim's own word on the rule
	CHECK(JudgeHeard(true, false, false, true, true, false, true) == Heard::kFriendly);  // neither harm nor help: a script's
	CHECK(JudgeHeard(true, true, true, true, false, false, true) == Heard::kFriendly);   // a friend's companion is spared still
	CHECK(JudgeHeard(false, false, true, true, true, false, true) == Heard::kDupe);
	CHECK(PlayerHitRules::StandInBlowCounts(true, true, true));
	CHECK(!PlayerHitRules::StandInBlowCounts(true, true, false));
	CHECK(!PlayerHitRules::StandInBlowCounts(true, false, true));   // on an NPC: dealt in the friend's game
	CHECK(!PlayerHitRules::StandInBlowCounts(false, true, true));
}

TEST("player hit rules: our player's own spell on a friend is sent only when it helps and only the target-actor kind; nothing else of theirs is taken")
{
	CHECK(JudgeOurs(Pipe::kRunner, true) == AtRunner::kSend);      // Healing Hands, Heal Other
	CHECK(JudgeOurs(Pipe::kRunner, false) == AtRunner::kNotOurs);  // friendly fire is off
	CHECK(JudgeOurs(Pipe::kVictim, true) == AtRunner::kNotOurs);   // aimed or around them (Courage, Grand Healing): the friend's game replays it

	CHECK(JudgeHeard(true, false, false, true, true, true) == Heard::kApply);
	CHECK(JudgeHeard(true, false, false, true, true, false) == Heard::kFriendly);  // not one that helps: never from a player
	CHECK(JudgeHeard(true, false, true, true, true, false) == Heard::kFriendly);
	CHECK(JudgeHeard(false, false, false, true, true, true) == Heard::kDupe);
	CHECK(JudgeHeard(true, false, false, false, true, true) == Heard::kNoPlayer);
}

TEST("player hit rules: a heal is as strong as its caster's perks and hands make it")
{
	CHECK(CasterPower(75.0f, 75.0f, 1.0f) == 1.0f);
	CHECK(CasterPower(10.0f, 15.0f, 1.0f) == 1.5f);  // a perk that gives half again
	CHECK(CasterPower(10.0f, 15.0f, 2.0f) == 3.0f);  // ... with both hands
	CHECK(CasterPower(0.0f, 0.0f, 1.0f) == 1.0f);    // a cure: no magnitude to be stronger than
	CHECK(CasterPower(10.0f, 10.0f, 0.0f) == 1.0f);
}

TEST("player hit rules: a copy's target-actor effect on our player is refused (its runner sends it); everything else from a copy stands")
{
	CHECK(RefusesFromCopy(true, Pipe::kRunner));
	CHECK(!RefusesFromCopy(true, Pipe::kVictim));
	CHECK(!RefusesFromCopy(false, Pipe::kRunner));  // an NPC our game runs: no one else sends it
}

TEST("player hit rules: a copy's blow lands only on a player it fights here (the engine's own check for a fighter)")
{
	// A friend's blow with friendly fire on: as hard as their own game says, over what their stand-in's would do.
	CHECK(BlowScale(60.0f, 15.0f) == 4.0f);
	CHECK(BlowScale(5.0f, 10.0f) == 0.5f);   // weaker than the stand-in's (a poor hand at it)
	CHECK(BlowScale(0.0f, 10.0f) == 1.0f);   // not said yet: the weapon alone
	CHECK(BlowScale(60.0f, 0.0f) == 1.0f);   // nothing to scale by
	CHECK(BlowScale(100000.0f, 1.0f) == 100.0f);
	CHECK(BlowScale(1.0f, 1000.0f) == 0.05f);
	CHECK(BlowScale(std::numeric_limits<float>::quiet_NaN(), 10.0f) == 1.0f);
	CHECK(!CopyBlowLands(false, false, false));  // a townsman fighting its runner's player: our player beside them is spared
	CHECK(CopyBlowLands(true, false, false));    // a bandit: hostile to our player here
	CHECK(CopyBlowLands(false, true, false));    // our player struck it lately: their fight
	CHECK(CopyBlowLands(false, false, true));    // its combat target here is our player (its AI ran)
}

TEST("player hit rules: a hit heard is put on once, spared from a friend's companion, and waits for nobody")
{
	CHECK(JudgeHeard(true, false, true, true) == Heard::kApply);
	CHECK(JudgeHeard(false, false, true, true) == Heard::kDupe);
	CHECK(JudgeHeard(true, true, true, true) == Heard::kFriendly);
	CHECK(JudgeHeard(true, true, false, true) == Heard::kApply);
	CHECK(JudgeHeard(true, false, true, false) == Heard::kNoPlayer);
	CHECK(Name(Heard::kDupe) == "dupes");
}

TEST("player hit rules: each number of a sender's run is fresh once; an old one past the window, a zero, is not; a new run starts again")
{
	SeqBook book;
	CHECK(book.Fresh(1, 7, 1));
	CHECK(!book.Fresh(1, 7, 1));
	CHECK(book.Fresh(1, 7, 3));
	CHECK(book.Fresh(1, 7, 2));  // late, not heard
	CHECK(!book.Fresh(1, 7, 2));
	CHECK(!book.Fresh(1, 7, 0));
	CHECK(book.Fresh(1, 7, 3 + SeqBook::WINDOW));
	CHECK(!book.Fresh(1, 7, 3));  // past the window: taken as heard
	CHECK(book.Fresh(1, 8, 1));   // the sender's game started again
	CHECK(book.Fresh(2, 7, 1));   // another sender
	book.Forget(1);
	CHECK(book.Fresh(1, 7, 1));
	for (std::uint32_t run = 100; run < 100 + SeqBook::MAX_RUNS + 4; ++run) {
		CHECK(book.Fresh(3, run, 1));
	}
}

// ---- the message ----

TEST("player hit protocol: hits read back as written, as message 103 of protocol 39, and carry forms")
{
	static_assert(Protocol::VERSION >= 39);
	static_assert(static_cast<std::uint8_t>(MT::kPlayerHits) == 103);
	const Protocol::PlayerHits hits{ .sender = 2, .victim = 1, .run = 0xABCD0001, .hits = { Hit(1), Hit(2, WOLF_OF_1) } };
	CHECK(Protocol::PeekType(Protocol::Encode(hits)) == MT::kPlayerHits);
	const auto back = Protocol::DecodePlayerHits(Protocol::Encode(hits));
	REQUIRE(back);
	CHECK((*back == hits));
	CHECK(FormTranslate::CarriesForms(MT::kPlayerHits));
}

TEST("player hit protocol: the most fit in a datagram; more, a hit with no number, NPC or item, an amount that is none, or a byte off is refused")
{
	Protocol::PlayerHits full{ .victim = 1, .run = 1 };
	for (std::uint32_t i = 1; i <= Protocol::MAX_PLAYER_HITS; ++i) {
		full.hits.push_back(Hit(i));
	}
	const auto bytes = Protocol::Encode(full);
	CHECK(bytes.size() == Protocol::MAX_PLAYER_HITS_SIZE);
	CHECK(Protocol::DecodePlayerHits(bytes));

	auto over = bytes;
	over[13] = static_cast<std::uint8_t>(Protocol::MAX_PLAYER_HITS + 1);
	CHECK(!Protocol::DecodePlayerHits(over));
	auto extra = bytes;
	extra.push_back(0);
	CHECK(!Protocol::DecodePlayerHits(extra));
	auto shortOne = bytes;
	shortOne.pop_back();
	CHECK(!Protocol::DecodePlayerHits(shortOne));

	const auto refused = [](Protocol::PlayerHit a_hit) { return !Protocol::DecodePlayerHits(Protocol::Encode(Protocol::PlayerHits{ .victim = 1, .run = 1, .hits = { a_hit } })); };
	auto       h = Hit(1);
	h.seq = 0;
	CHECK(refused(h));
	h = Hit(1);
	h.attacker = { 0, 1 };  // no NPC, and not the sender itself
	CHECK(refused(h));
	h = Hit(1);
	h.attacker = {};  // the sender's own (a heal)
	CHECK(!refused(h));
	CHECK(Protocol::FromSender(h));
	CHECK(!Protocol::FromSender(Hit(1)));
	h = Hit(1);
	h.item = 0;
	CHECK(refused(h));
	h = Hit(1);
	h.magnitude = std::numeric_limits<float>::quiet_NaN();
	CHECK(refused(h));
	h = Hit(1);
	h.castingSource = Protocol::MAX_CASTING_SOURCE + 1;
	CHECK(refused(h));
	h = Hit(1);
	h.flags = 0x80;
	CHECK(refused(h));
	CHECK(Protocol::DecodePlayerHits(Protocol::Encode(Protocol::PlayerHits{ .victim = 1, .run = 1 })));  // none: the translation left all out
}

TEST("player hit form translate: a hit by an NPC the reader lacks, or of an item it lacks, is left out; a source it lacks is none")
{
	const Edges e;
	auto        onB = Hit(1, Protocol::NpcKey{ 0x03000ABC, 0 });
	onB.item = 0x03000123;
	onB.source = 0x04000777;
	auto extraItem = Hit(2);
	extraItem.item = 0x04000456;
	const auto byExtra = Hit(3, Protocol::NpcKey{ 0x04000ABC, 0 });
	const auto spawn = Hit(4, WOLF_OF_1);
	auto       heal = Hit(5, {});  // the sender's own: no NPC to translate
	heal.item = 0x03000124;
	const auto back = Protocol::DecodePlayerHits(e.HostToGuest(Protocol::Encode(Protocol::PlayerHits{ .sender = 1, .victim = 2, .run = 5, .hits = { onB, extraItem, byExtra, spawn, heal } })));
	REQUIRE(back);
	REQUIRE(back->hits.size() == 3u);
	CHECK(Protocol::FromSender(back->hits[2]));
	CHECK(back->hits[2].item == 0x01000124u);
	CHECK((back->hits[0].attacker == Protocol::NpcKey{ 0x01000ABC, 0 }));
	CHECK(back->hits[0].item == 0x01000123u);
	CHECK(back->hits[0].source == 0u);
	CHECK(back->hits[1].seq == 4u);
	CHECK(back->victim == 2u);
	CHECK(back->run == 5u);
}

// ---- the server ----

TEST("player hit server: a hit goes to its victim's game alone, the sender named, only by an NPC the sender runs; none to the sender or a player not here")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcClaims{ .claims = { { BANDIT, Why::kHave } } }));
	f.fake->Deliver(3, Protocol::Encode(Protocol::NpcClaims{ .claims = { { DRAGON, Why::kHave } } }));
	Forget(f, { 1, 2, 3 });

	f.fake->Deliver(2, Protocol::Encode(Protocol::PlayerHits{ .sender = 99, .victim = 1, .run = 7, .hits = { Hit(1), Hit(2, DRAGON), Hit(3, WOLF_OF_1) } }));
	REQUIRE(f.fake->Settle());
	const auto toAda = SentOf<Protocol::PlayerHits>(f, 1, MT::kPlayerHits, Protocol::DecodePlayerHits);
	REQUIRE(toAda.size() == 1u);
	CHECK(toAda[0].second);
	CHECK(toAda[0].first.sender == 2u);
	CHECK(toAda[0].first.run == 7u);
	CHECK(toAda[0].first.hits == std::vector<Protocol::PlayerHit>({ Hit(1) }));
	CHECK(f.fake->Take(2).empty());
	CHECK(f.fake->Take(3).empty());

	// On the sender itself, on a player not here, or all by NPCs it does not run: nowhere.
	f.fake->Deliver(2, Protocol::Encode(Protocol::PlayerHits{ .victim = 2, .run = 7, .hits = { Hit(4) } }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::PlayerHits{ .victim = 9, .run = 7, .hits = { Hit(5) } }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::PlayerHits{ .victim = 1, .run = 7, .hits = { Hit(6, DRAGON) } }));
	REQUIRE(f.fake->Settle());
	for (PeerId peer = 1; peer <= 3; ++peer) {
		CHECK(SentOf<Protocol::PlayerHits>(f, peer, MT::kPlayerHits, Protocol::DecodePlayerHits).empty());
	}
}

TEST("player hit server: a player's own heal goes to the friend it is on, whoever runs what")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(2, Protocol::Encode(Protocol::PlayerHits{ .victim = 1, .run = 7, .hits = { Hit(1, {}), Hit(2, DRAGON) } }));
	REQUIRE(f.fake->Settle());
	const auto toAda = SentOf<Protocol::PlayerHits>(f, 1, MT::kPlayerHits, Protocol::DecodePlayerHits);
	REQUIRE(toAda.size() == 1u);
	CHECK(toAda[0].first.sender == 2u);
	CHECK(toAda[0].first.hits == std::vector<Protocol::PlayerHit>({ Hit(1, {}) }));  // not the one by an NPC it does not run
	CHECK(f.fake->Take(3).empty());
}

TEST("player hit server: a sender's hits past its budget are dropped")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcClaims{ .claims = { { BANDIT, Why::kHave } } }));
	Forget(f, { 1, 2 });
	std::uint32_t seq = 1;
	for (int i = 0; i < 10; ++i) {
		Protocol::PlayerHits many{ .victim = 1, .run = 1 };
		for (std::size_t k = 0; k < Protocol::MAX_PLAYER_HITS; ++k) {
			many.hits.push_back(Hit(seq++));
		}
		f.fake->Deliver(2, Protocol::Encode(many));
	}
	REQUIRE(f.fake->Settle());
	std::size_t passed = 0;
	for (const auto& [msg, reliable] : SentOf<Protocol::PlayerHits>(f, 1, MT::kPlayerHits, Protocol::DecodePlayerHits)) {
		passed += msg.hits.size();
	}
	CHECK(passed >= 32u);
	CHECK(passed < 10u * Protocol::MAX_PLAYER_HITS);
}
