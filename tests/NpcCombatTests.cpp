#include "Test.h"

#include "FormTranslate.h"
#include "NpcFates.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/CopyHealth.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// NPCs' health and deaths (docs/DESIGN.md, "NPC health and deaths"): their messages, the server sending each hit to its
// NPC's runner alone and taking one death of each NPC, and what a copy of an NPC shows of its runner's word.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using Verdict = Protocol::HitVerdict;
	using Do = CopyHealth::Do;
	using Steady = std::chrono::steady_clock;

	constexpr Protocol::NpcKey GUARD{ 0x00012345, 0 };
	constexpr Protocol::NpcKey WOLF{ 0x00023456, 0 };
	constexpr Protocol::NpcKey ATRONACH_OF_1{ 0xFF000801, 1 };

	bool Near(float a_a, float a_b) { return std::fabs(a_a - a_b) < 1e-4f; }

	Protocol::NpcClaims Claims(std::initializer_list<Protocol::NpcClaim> a_claims) { return Protocol::NpcClaims{ .claims = a_claims }; }

	// Every message of type T the server sent a_peer so far, decoded, with whether it went reliably.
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

	// Players 1 to a_count in a session, everything they were sent so far forgotten.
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

	// One copy's health, looked at as a game would, its clock moved by hand.
	struct Run
	{
		CopyHealth::Copy   copy;
		CopyHealth::Counts counts;
		std::uint32_t      seq = 0;
		Steady::time_point t = Steady::now();

		CopyHealth::Step Look(const CopyHealth::Seen& a_seen, std::optional<CopyHealth::OurHit> a_hit = std::nullopt, bool a_mayRevive = true, bool a_hostsSave = false)
		{
			return copy.Look(GUARD, a_seen, a_hit, [this] { return ++seq; }, a_mayRevive, a_hostsSave, t, counts);
		}

		CopyHealth::OurHit Hit(std::uint8_t a_flags = 0) const { return { t, a_flags }; }
	};
}

// ---- the messages ----

TEST("npc combat protocol: hits, answers, healths and deaths read back as they were written")
{
	const Protocol::NpcHits hits{ .hitter = 2,
		.hits = { { GUARD, 1, 0.25f, Protocol::kHitPower | Protocol::kHitSneak, 38.5f }, { ATRONACH_OF_1, 2, 1.0f, Protocol::kHitKilling | Protocol::kHitKillMove }, { WOLF, 3, 0.5f, Protocol::kHitScript } } };
	CHECK(Protocol::DecodeNpcHits(Protocol::Encode(hits)) == hits);
	CHECK(Protocol::PeekType(Protocol::Encode(hits)) == MT::kNpcHits);

	const Protocol::NpcHitAnswers answers{ .answers = { { GUARD, 2, 1, Verdict::kApplied, 0.5f }, { WOLF, 2, 3, Verdict::kBusy, 0.0f } } };
	CHECK(Protocol::DecodeNpcHitAnswers(Protocol::Encode(answers)) == answers);
	CHECK(Protocol::PeekType(Protocol::Encode(answers)) == MT::kNpcHitAnswers);

	const Protocol::NpcHealths healths{ .runner = 1, .npcs = { { GUARD, 0.5f }, { WOLF, 1.0f } } };
	CHECK(Protocol::DecodeNpcHealths(Protocol::Encode(healths)) == healths);
	CHECK(Protocol::PeekType(Protocol::Encode(healths)) == MT::kNpcHealths);

	const Protocol::NpcDeaths deaths{ .runner = 1, .full = true, .deaths = { { GUARD, 2, Protocol::kDeathKillMove, 3 }, { WOLF, 0, 0 } } };
	CHECK(Protocol::DecodeNpcDeaths(Protocol::Encode(deaths)) == deaths);
	CHECK(Protocol::PeekType(Protocol::Encode(deaths)) == MT::kNpcDeaths);

	// Empty lists read (a translation may leave every entry out).
	CHECK(Protocol::DecodeNpcHits(Protocol::Encode(Protocol::NpcHits{})));
	// A hit's points below 0 or not a number: the message is refused.
	for (const float bad : { -1.0f, std::nanf(""), std::numeric_limits<float>::infinity() }) {
		Protocol::NpcHits badHits{ .hitter = 2, .hits = { { GUARD, 1, 0.25f, 0, bad } } };
		CHECK(!Protocol::DecodeNpcHits(Protocol::Encode(badHits)));
	}
	CHECK(Protocol::DecodeNpcDeaths(Protocol::Encode(Protocol::NpcDeaths{})));
}

TEST("npc combat protocol: the longest of each fits, and one past a limit, cut short, or with a value out of range is refused")
{
	Protocol::NpcHits manyHits;
	Protocol::NpcHitAnswers manyAnswers;
	for (std::uint32_t i = 0; i < Protocol::MAX_NPC_HITS; ++i) {
		manyHits.hits.push_back({ { 0x00100000 + i, 0 }, i + 1, 0.5f, Protocol::kHitAllFlags });
		manyAnswers.answers.push_back({ { 0x00100000 + i, 0 }, 2, i + 1, Verdict::kApplied, 0.5f, 0.25f, Protocol::kHitAllFlags });
	}
	Protocol::NpcHealths manyHealths;
	Protocol::NpcDeaths  manyDeaths{ .full = true };
	for (std::uint32_t i = 0; i < Protocol::MAX_NPCS; ++i) {
		manyHealths.npcs.push_back({ { 0x00100000 + i, 0 }, 0.5f });
		manyDeaths.deaths.push_back({ { 0x00100000 + i, 0 }, 2, Protocol::kDeathAllFlags });
	}
	CHECK(Protocol::Encode(manyHits).size() == Protocol::MAX_NPC_HITS_SIZE);
	CHECK(Protocol::Encode(manyAnswers).size() == Protocol::MAX_NPC_HIT_ANSWERS_SIZE);
	CHECK(Protocol::Encode(manyHealths).size() == Protocol::MAX_NPC_HEALTHS_SIZE);
	CHECK(Protocol::Encode(manyDeaths).size() == Protocol::MAX_NPC_DEATHS_SIZE);
	CHECK(Protocol::DecodeNpcHits(Protocol::Encode(manyHits)) == manyHits);
	CHECK(Protocol::DecodeNpcHitAnswers(Protocol::Encode(manyAnswers)) == manyAnswers);
	CHECK(Protocol::DecodeNpcHealths(Protocol::Encode(manyHealths)) == manyHealths);
	CHECK(Protocol::DecodeNpcDeaths(Protocol::Encode(manyDeaths)) == manyDeaths);

	// Encoding stops at the limit; a count past it is refused.
	auto tooMany = manyHits;
	tooMany.hits.push_back({ GUARD, 999, 0.5f, 0 });
	CHECK(Protocol::DecodeNpcHits(Protocol::Encode(tooMany))->hits.size() == Protocol::MAX_NPC_HITS);
	auto countPast = Protocol::Encode(manyHits);
	countPast[5] = static_cast<std::uint8_t>(Protocol::MAX_NPC_HITS + 1);  // type, hitter, then the count
	CHECK(!Protocol::DecodeNpcHits(countPast));
	auto answersPast = Protocol::Encode(manyAnswers);
	answersPast[1] = static_cast<std::uint8_t>(Protocol::MAX_NPC_HITS + 1);
	CHECK(!Protocol::DecodeNpcHitAnswers(answersPast));

	// Cut short, or something after the end.
	for (auto bytes : { Protocol::Encode(manyHits), Protocol::Encode(manyAnswers), Protocol::Encode(manyHealths), Protocol::Encode(manyDeaths) }) {
		auto shorter = bytes;
		shorter.pop_back();
		auto longer = bytes;
		longer.push_back(0);
		for (const auto& changed : { shorter, longer }) {
			const auto type = Protocol::PeekType(changed);
			CHECK(type.has_value());
			switch (type.value_or(MT::kNpcDeaths)) {
			case MT::kNpcHits:
				CHECK(!Protocol::DecodeNpcHits(changed));
				break;
			case MT::kNpcHitAnswers:
				CHECK(!Protocol::DecodeNpcHitAnswers(changed));
				break;
			case MT::kNpcHealths:
				CHECK(!Protocol::DecodeNpcHealths(changed));
				break;
			default:
				CHECK(!Protocol::DecodeNpcDeaths(changed));
				break;
			}
		}
	}

	// A hit of no NPC, numbered 0, of no share, or of a flag unknown.
	const auto hitOf = [](Protocol::NpcHit a_hit) { return Protocol::DecodeNpcHits(Protocol::Encode(Protocol::NpcHits{ .hits = { a_hit } })); };
	CHECK(hitOf({ GUARD, 1, 0.0f, 0 }));
	CHECK(!hitOf({ { 0, 0 }, 1, 0.5f, 0 }));
	CHECK(!hitOf({ GUARD, 0, 0.5f, 0 }));
	CHECK(!hitOf({ GUARD, 1, 1.5f, 0 }));
	CHECK(!hitOf({ GUARD, 1, -0.1f, 0 }));
	CHECK(!hitOf({ GUARD, 1, std::nanf(""), 0 }));
	CHECK(!hitOf({ GUARD, 1, 0.5f, Protocol::kHitEssential }));  // a KillEssential is only ever a script's kill
	CHECK(hitOf({ GUARD, 1, 0.5f, Protocol::kHitScript | Protocol::kHitEssential }));

	// An answer of no hitter, no hit, an unknown verdict or no share.
	const auto answerOf = [](Protocol::NpcHitAnswer a_answer) {
		return Protocol::DecodeNpcHitAnswers(Protocol::Encode(Protocol::NpcHitAnswers{ .answers = { a_answer } }));
	};
	CHECK(answerOf({ GUARD, 2, 1, Verdict::kNotHere, 0.0f }));
	CHECK(!answerOf({ GUARD, 0, 1, Verdict::kApplied, 0.5f }));
	CHECK(!answerOf({ GUARD, 2, 0, Verdict::kApplied, 0.5f }));
	CHECK(!answerOf({ GUARD, 2, 1, static_cast<Verdict>(Protocol::HIT_VERDICT_COUNT), 0.5f }));
	CHECK(!answerOf({ GUARD, 2, 1, Verdict::kApplied, 2.0f }));
	// Protocol 44: the blow dealt and the hit's flags go there and back; a blow that is no share is none.
	CHECK((answerOf({ GUARD, 2, 1, Verdict::kApplied, 0.5f, 0.25f, Protocol::kHitKilling })->answers[0].blow == 0.25f));
	CHECK((answerOf({ GUARD, 2, 1, Verdict::kApplied, 0.5f, 0.25f, Protocol::kHitKilling })->answers[0].flags == Protocol::kHitKilling));
	CHECK(!answerOf({ GUARD, 2, 1, Verdict::kApplied, 0.5f, 1.5f, 0 }));
	CHECK(!answerOf({ GUARD, 2, 1, Verdict::kApplied, 0.5f, std::nanf(""), 0 }));

	// A health of none is a death, said as one; more than all is none.
	const auto healthOf = [](float a_share) { return Protocol::DecodeNpcHealths(Protocol::Encode(Protocol::NpcHealths{ .npcs = { { GUARD, a_share } } })); };
	CHECK(healthOf(0.001f));
	CHECK(healthOf(1.0f));
	CHECK(!healthOf(0.0f));
	CHECK(!healthOf(1.01f));
	CHECK(!healthOf(std::nanf("")));

	// A death of no NPC or of a flag unknown, and a full flag that is no flag.
	CHECK(!Protocol::DecodeNpcDeaths(Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { { 0, 0 }, 1, 0 } } })));
	CHECK(!Protocol::DecodeNpcDeaths(Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { GUARD, 1, 0x04 } } })));
	auto fullTwo = Protocol::Encode(Protocol::NpcDeaths{ .full = true, .deaths = { { GUARD, 1, 0 } } });
	fullTwo[5] = 2;  // type, runner, then full
	CHECK(!Protocol::DecodeNpcDeaths(fullTwo));
}

TEST("npc combat protocol: hits, answers, healths and deaths carry forms, and came in protocol version 8")
{
	for (const auto type : { MT::kNpcHits, MT::kNpcHitAnswers, MT::kNpcHealths, MT::kNpcDeaths }) {
		CHECK(FormTranslate::CarriesForms(type));
	}
	static_assert(Protocol::VERSION >= 8);
	static_assert(static_cast<int>(MT::kNpcHits) == 35 && static_cast<int>(MT::kNpcDeaths) == 38);
}

// ---- each game's edge ----

namespace
{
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

		// What the guest reads of a_packet the host sent (the server passes it on as it is).
		std::vector<std::uint8_t> HostToGuest(const std::vector<std::uint8_t>& a_packet) const
		{
			auto       out = FormTranslate::Translate(hostEdge, FormTranslate::Way::kToSession, a_packet);
			const auto wire = out.kind == FormTranslate::Result::Kind::kChanged ? out.packet : a_packet;
			auto       in = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, wire);
			return in.kind == FormTranslate::Result::Kind::kChanged ? in.packet : wire;
		}
	};
}

TEST("npc combat form translate: each NPC is named as each game's own, and one only the sender has is left out")
{
	const Edges            e;
	const Protocol::NpcKey ofB{ 0x03000ABC, 0 };      // B.esp's reference in the host's numbering
	const Protocol::NpcKey ofExtra{ 0x04000ABC, 0 };  // Extra.esp's: the guest lacks it
	const Protocol::NpcKey ofSkyrim{ 0x00013BBF, 0 };
	const Protocol::NpcKey inGuest{ 0x01000ABC, 0 };

	const auto hits = Protocol::DecodeNpcHits(e.HostToGuest(Protocol::Encode(Protocol::NpcHits{
		.hitter = 1, .hits = { { ofB, 4, 0.25f, Protocol::kHitPower }, { ofExtra, 5, 0.5f, 0 }, { ATRONACH_OF_1, 6, 1.0f, Protocol::kHitKilling } } })));
	REQUIRE(hits);
	CHECK(hits->hitter == 1u);
	CHECK(hits->hits == std::vector<Protocol::NpcHit>({ { inGuest, 4, 0.25f, Protocol::kHitPower }, { ATRONACH_OF_1, 6, 1.0f, Protocol::kHitKilling } }));

	const auto answers = Protocol::DecodeNpcHitAnswers(e.HostToGuest(Protocol::Encode(Protocol::NpcHitAnswers{
		.answers = { { ofExtra, 2, 1, Verdict::kApplied, 0.5f }, { ofB, 2, 2, Verdict::kDead, 0.0f }, { ofSkyrim, 2, 3, Verdict::kApplied, 0.25f } } })));
	REQUIRE(answers);
	CHECK(answers->answers == std::vector<Protocol::NpcHitAnswer>({ { inGuest, 2, 2, Verdict::kDead, 0.0f }, { ofSkyrim, 2, 3, Verdict::kApplied, 0.25f } }));

	const auto healths = Protocol::DecodeNpcHealths(e.HostToGuest(Protocol::Encode(Protocol::NpcHealths{ .npcs = { { ofB, 0.5f }, { ofExtra, 0.25f } } })));
	REQUIRE(healths);
	CHECK(healths->npcs == std::vector<Protocol::NpcHealth>({ { inGuest, 0.5f } }));

	const auto deaths = Protocol::DecodeNpcDeaths(
		e.HostToGuest(Protocol::Encode(Protocol::NpcDeaths{ .full = true, .deaths = { { ofExtra, 1, 0 }, { ofB, 1, Protocol::kDeathKillMove }, { ofSkyrim, 0, 0 } } })));
	REQUIRE(deaths);
	CHECK(deaths->full);
	CHECK(deaths->deaths == std::vector<Protocol::NpcDeath>({ { inGuest, 1, Protocol::kDeathKillMove }, { ofSkyrim, 0, 0 } }));
}

// ---- the server's book of health and deaths ----

TEST("npc fates: a hit goes to its NPC's runner; one that can go nowhere is answered: nobody runs it, the hitter does, it is dead")
{
	NpcFates::Book         book;
	const auto             now = NpcFates::Clock::now();
	const Protocol::NpcHit hit{ GUARD, 1, 0.2f, 0 };
	const auto             toRunner = book.RouteHit(2, 1, hit);
	CHECK(toRunner.runner == 1u);
	CHECK(!toRunner.refused);
	CHECK(book.RouteHit(2, 0, hit).refused == Verdict::kNobody);
	CHECK(book.RouteHit(1, 1, hit).refused == Verdict::kYours);
	CHECK(book.Died(1, 1, { GUARD, 2, 0 }, now) == NpcFates::Death::kNew);
	CHECK(book.RouteHit(2, 1, hit).refused == Verdict::kDead);
	CHECK(book.RouteHit(2, 0, hit).refused == Verdict::kDead);  // dead before anything else
}

TEST("npc fates: only a runner's word counts, a death once; a runner that says a dead NPC lives brings it back")
{
	NpcFates::Book book;
	const auto     now = NpcFates::Clock::now();
	CHECK(book.Said(2, 1, { GUARD, 0.5f }, now) == NpcFates::Health::kRefused);
	CHECK(book.Said(0, 0, { GUARD, 0.5f }, now) == NpcFates::Health::kRefused);
	CHECK(book.Healths().empty());
	CHECK(book.Said(1, 1, { GUARD, 0.5f }, now) == NpcFates::Health::kTaken);
	CHECK(book.Said(1, 1, { WOLF, 1.0f }, now) == NpcFates::Health::kTaken);
	CHECK(book.Healths() == std::vector<Protocol::NpcHealth>({ { GUARD, 0.5f }, { WOLF, 1.0f } }));

	CHECK(book.Died(2, 1, { GUARD, 2, 0 }, now) == NpcFates::Death::kRefused);
	CHECK(!book.IsDead(GUARD));
	const Protocol::NpcDeath death{ GUARD, 2, Protocol::kDeathKillMove };
	CHECK(book.Died(1, 1, death, now) == NpcFates::Death::kNew);
	CHECK(book.Died(1, 1, { GUARD, 1, 0 }, now) == NpcFates::Death::kKnown);
	CHECK(book.IsDead(GUARD));
	CHECK(book.Dead() == std::vector<Protocol::NpcDeath>({ death }));
	CHECK(book.Healths() == std::vector<Protocol::NpcHealth>({ { WOLF, 1.0f } }));

	// Raised in its runner's game: alive again, and it may die again.
	CHECK(book.Said(1, 1, { GUARD, 0.3f }, now) == NpcFates::Health::kRevived);
	CHECK(!book.IsDead(GUARD));
	CHECK(book.Dead().empty());
	CHECK(book.Died(1, 1, death, now) == NpcFates::Death::kNew);
}

TEST("npc fates: an NPC let go of keeps no word, a dead one stays dead; a player who leaves takes their spawns with them")
{
	NpcFates::Book book;
	const auto     now = NpcFates::Clock::now();
	CHECK(book.Said(1, 1, { GUARD, 0.5f }, now) == NpcFates::Health::kTaken);
	book.Released(GUARD);
	CHECK(book.Healths().empty());
	CHECK(book.Died(1, 1, { WOLF, 0, 0 }, now) == NpcFates::Death::kNew);
	book.Released(WOLF);
	CHECK(book.IsDead(WOLF));

	CHECK(book.Said(1, 1, { ATRONACH_OF_1, 0.5f }, now) == NpcFates::Health::kTaken);
	CHECK(book.Died(1, 1, { { 0xFF000802, 1 }, 0, 0 }, now) == NpcFates::Death::kNew);
	book.Left(1);
	CHECK(book.Healths().empty());
	CHECK(book.Dead() == std::vector<Protocol::NpcDeath>({ { WOLF, 0, 0 } }));  // a load-order NPC's death stands
	book.Clear();
	CHECK(book.Dead().empty());
}

TEST("npc fates: a death from the game that ran it a moment ago is taken, told to all; the new runner's word of it alive then is dropped")
{
	NpcFates::Book book;
	const auto     now = NpcFates::Clock::now();
	// Ada (1) ran the guard; Bo's (2) fight claim won it. Ada's game says it died there before it heard.
	book.HandedOver(GUARD, 1, now);
	CHECK(book.Died(3, 2, { GUARD, 0, 0 }, now) == NpcFates::Death::kRefused);  // Cy never ran it
	CHECK(book.Died(1, 2, { GUARD, 1, 0 }, now + 1s) == NpcFates::Death::kLate);
	CHECK(book.IsDead(GUARD));
	CHECK(book.Dead() == std::vector<Protocol::NpcDeath>({ { GUARD, 1, 0 } }));
	// Bo's game said it alive before it heard: dropped, it stays dead. Bo's own death of it is known.
	CHECK(book.Said(2, 2, { GUARD, 0.8f }, now + 2s) == NpcFates::Health::kStale);
	CHECK(book.IsDead(GUARD));
	CHECK(book.Died(2, 2, { GUARD, 0, 0 }, now + 2s) == NpcFates::Death::kKnown);
	// Past the grace, Bo's word of it alive is a raise.
	CHECK(book.Said(2, 2, { GUARD, 0.8f }, now + 1s + NpcFates::DEATH_GRACE) == NpcFates::Health::kRevived);
	CHECK(!book.IsDead(GUARD));

	// Ada let the wolf go (nobody runs it): her death of it, a moment later, is taken; long after, it is not.
	book.HandedOver(WOLF, 1, now);
	CHECK(book.Died(1, 0, { WOLF, 0, 0 }, now + NpcFates::DEATH_GRACE + 1ms) == NpcFates::Death::kRefused);
	CHECK(book.Died(1, 0, { WOLF, 0, 0 }, now + NpcFates::DEATH_GRACE) == NpcFates::Death::kLate);
	// The same runner's death and raise are as ever: no grace in its own word.
	CHECK(book.Died(1, 1, { ATRONACH_OF_1, 0, 0 }, now) == NpcFates::Death::kNew);
	CHECK(book.Said(1, 1, { ATRONACH_OF_1, 0.4f }, now) == NpcFates::Health::kRevived);
	// A player who leaves is nobody's last runner.
	book.HandedOver({ 0x00034567, 0 }, 3, now);
	book.Left(3);
	CHECK(book.Died(3, 0, { { 0x00034567, 0 }, 0, 0 }, now) == NpcFates::Death::kRefused);
}

TEST("npc fates: a blow the last runner dealt after a takeover goes on to the runner now as the hitter's hit; the runner's own answers reach the hitter only (TLA+ NpcBlow F6, F7)")
{
	NpcFates::Book book;
	const auto     now = NpcFates::Clock::now();
	const Protocol::NpcHitAnswer cysHit{ .key = GUARD, .hitter = 3, .seq = 7, .verdict = Verdict::kApplied, .share = 0.6f, .blow = 0.1f, .flags = Protocol::kHitPower };

	// Ada (1) runs the guard: her answer to Cy's (3) hit goes to Cy, nothing more.
	auto route = book.RouteAnswer(1, 1, cysHit, now);
	CHECK(!route.refused);
	CHECK(route.toHitter);
	CHECK(!route.passOn);
	// Her answer for her own player's blow goes nowhere.
	const Protocol::NpcHitAnswer adasBlow{ .key = GUARD, .hitter = 1, .seq = 4, .verdict = Verdict::kApplied, .share = 0.5f, .blow = 0.2f };
	route = book.RouteAnswer(1, 1, adasBlow, now);
	CHECK(!route.refused);
	CHECK(!route.toHitter);
	CHECK(!route.passOn);

	// Bo (2) took it over. Ada's game dealt Cy's hit before it heard (F6): Cy hears it, and Bo deals it as Cy's.
	book.HandedOver(GUARD, 1, now);
	route = book.RouteAnswer(1, 2, cysHit, now + 1s);
	CHECK(route.toHitter);
	REQUIRE(route.passOn.has_value());
	CHECK((*route.passOn == Protocol::NpcHit{ GUARD, 7, 0.1f, Protocol::kHitPower }));
	// Ada's own blow in that moment (F7): Bo deals it as Ada's.
	route = book.RouteAnswer(1, 2, adasBlow, now + 1s);
	CHECK(!route.toHitter);
	REQUIRE(route.passOn.has_value());
	CHECK((*route.passOn == Protocol::NpcHit{ GUARD, 4, 0.2f, 0 }));
	// Not to a new runner that is the hitter (its copy took that blow, and it stands as it takes the NPC over), nor a
	// refusal, an answer that dealt nothing, or to nobody.
	CHECK(!book.RouteAnswer(1, 3, cysHit, now + 1s).passOn);
	auto notHere = cysHit;
	notHere.verdict = Verdict::kNotHere;
	notHere.blow = 0.0f;
	CHECK(!book.RouteAnswer(1, 2, notHere, now + 1s).passOn);
	auto none = cysHit;
	none.blow = 0.0f;
	CHECK(!book.RouteAnswer(1, 2, none, now + 1s).passOn);
	CHECK(!book.RouteAnswer(1, 0, cysHit, now + 1s).passOn);
	// Bo's own answers as the runner are passed on to no one.
	CHECK(!book.RouteAnswer(2, 2, cysHit, now + 1s).passOn);
	// Past the grace, or from a game that never ran it: refused.
	CHECK(book.RouteAnswer(1, 2, cysHit, now + NpcFates::DEATH_GRACE + 1ms).refused);
	CHECK(book.RouteAnswer(4, 2, cysHit, now).refused);
	// Dead to the session: nothing to deal.
	CHECK(book.Died(2, 2, { GUARD, 2, 0 }, now + 2s) == NpcFates::Death::kNew);
	CHECK(!book.RouteAnswer(1, 2, cysHit, now + 2s).passOn);
}

TEST("npc fates: blows the runner dealt with no health said since go to a game that takes the NPC over before that health comes (TLA+ NpcBlow F6, F7)")
{
	NpcFates::Book book;
	const auto     now = NpcFates::Clock::now();
	const Protocol::NpcHitAnswer cysHit{ .key = GUARD, .hitter = 3, .seq = 7, .verdict = Verdict::kApplied, .share = 0.6f, .blow = 0.1f, .flags = Protocol::kHitPower };
	const Protocol::NpcHitAnswer adasBlow{ .key = GUARD, .hitter = 1, .seq = 4, .verdict = Verdict::kApplied, .share = 0.5f, .blow = 0.2f };
	const Protocol::NpcHitAnswer bosHit{ .key = GUARD, .hitter = 2, .seq = 2, .verdict = Verdict::kApplied, .share = 0.4f, .blow = 0.1f };

	// Ada (1) runs the guard: Cy's hit and her own blow dealt and answered, her health with them not yet heard. Bo (2)
	// takes it over now: both go to Bo as Cy's and Ada's hits.
	book.Dealt(1, 1, cysHit);
	book.Dealt(1, 1, adasBlow);
	auto blows = book.TakeUnsaid(GUARD, 2);
	REQUIRE(blows.size() == 2u);
	CHECK((blows[0] == NpcFates::Book::Unsaid{ 3, { GUARD, 7, 0.1f, Protocol::kHitPower } }));
	CHECK((blows[1] == NpcFates::Book::Unsaid{ 1, { GUARD, 4, 0.2f, 0 } }));
	CHECK(book.TakeUnsaid(GUARD, 2).empty());  // handed over once

	// Her health said after them: they are in it, nothing to hand over.
	book.Dealt(1, 1, cysHit);
	CHECK(book.Said(1, 1, { GUARD, 0.5f }, now) == NpcFates::Health::kTaken);
	CHECK(book.TakeUnsaid(GUARD, 2).empty());

	// Not the new runner's own hit (its copy took it, and it stands as it takes the NPC over).
	book.Dealt(1, 1, bosHit);
	CHECK(book.TakeUnsaid(GUARD, 2).empty());

	// Only the runner's applied answers with a blow in them: not another game's, a refusal, or one that dealt nothing.
	book.Dealt(2, 1, cysHit);
	auto notHere = cysHit;
	notHere.verdict = Verdict::kNotHere;
	book.Dealt(1, 1, notHere);
	auto none = cysHit;
	none.blow = 0.0f;
	book.Dealt(1, 1, none);
	CHECK(book.TakeUnsaid(GUARD, 2).empty());

	// Let go of, dead, or the runner gone: forgotten.
	book.Dealt(1, 1, cysHit);
	book.Released(GUARD);
	CHECK(book.TakeUnsaid(GUARD, 2).empty());
	book.Dealt(1, 1, cysHit);
	CHECK(book.Died(1, 1, { GUARD, 1, 0 }, now) == NpcFates::Death::kNew);
	CHECK(book.TakeUnsaid(GUARD, 2).empty());
	book.Dealt(1, 1, cysHit);  // dead: not kept
	CHECK(book.TakeUnsaid(GUARD, 2).empty());
}

// ---- a copy's health (CopyHealth.h) ----

TEST("copy health: a copy shows its runner's word less our hits not answered yet, never healed for a hit on its way")
{
	Run r;
	CHECK(r.Look({ .share = 1.0f }).what == Do::kNothing);  // no word yet: where it starts
	REQUIRE(r.copy.RunnersWord());
	CHECK(*r.copy.RunnersWord() == 1.0f);

	const auto hit = r.Hit(Protocol::kHitPower);
	const auto sent = r.Look({ .share = 0.7f }, hit);
	CHECK(sent.what == Do::kSend);
	CHECK(sent.hit.key == GUARD);
	CHECK(sent.hit.seq == 1u);
	CHECK(Near(sent.hit.share, 0.3f));
	CHECK(sent.hit.flags == Protocol::kHitPower);
	CHECK(r.copy.InFlight() == 1u);

	// The runner's word from before the hit landed: what the copy shows stands (no heal for a hit on its way), and the
	// same hit's event is no second hit.
	r.copy.Word(1.0f);
	r.t += 50ms;
	CHECK(r.Look({ .share = 0.7f }, hit).what == Do::kNothing);
	CHECK(r.copy.InFlight() == 1u);

	// Applied: the runner's health after it is what the copy shows, at once.
	r.copy.Answer(1, Verdict::kApplied, 0.6f, r.counts);
	CHECK(r.copy.InFlight() == 0u);
	const auto set = r.Look({ .share = 0.7f }, hit);
	CHECK(set.what == Do::kSet);
	CHECK(Near(set.share, 0.6f));
	CHECK(r.Look({ .share = 0.6f }, hit).what == Do::kNothing);
	CHECK(r.counts.sent == 1u);
	CHECK(r.counts.applied == 1u);
	CHECK(r.counts.refused == 0u);
}

TEST("copy health: a runner's answer that differs from what the copy took is set, never sent again as more hits")
{
	Run r;
	r.Look({ .share = 1.0f });
	const auto hit = r.Hit();
	CHECK(r.Look({ .share = 0.7f }, hit).what == Do::kSend);
	r.copy.Answer(1, Verdict::kApplied, 0.75f, r.counts);  // the runner's NPC took less (its own armor's roll)
	r.t += 16ms;
	const auto set = r.Look({ .share = 0.7f }, hit);
	CHECK(set.what == Do::kSet);
	CHECK(Near(set.share, 0.75f));
	CHECK(r.counts.sent == 1u);
	// A new blow is a new hit.
	r.t += 300ms;
	const auto next = r.Look({ .share = 0.6f }, r.Hit());
	CHECK(next.what == Do::kSend);
	CHECK(next.hit.seq == 2u);
	CHECK(Near(next.hit.share, 0.15f));
}

TEST("copy health: a refused hit is given back at once, one never answered after LOST_AFTER, and an unknown answer changes nothing")
{
	Run r;
	r.Look({ .share = 1.0f });
	const auto hit = r.Hit();
	CHECK(r.Look({ .share = 0.8f }, hit).what == Do::kSend);
	r.copy.Answer(1, Verdict::kBusy, 0.0f, r.counts);
	CHECK(r.counts.refused == 1u);
	const auto back = r.Look({ .share = 0.8f }, hit);
	CHECK(back.what == Do::kSet);
	CHECK(Near(back.share, 1.0f));
	CHECK(r.Look({ .share = 1.0f }, hit).what == Do::kNothing);

	// An answer to no hit in flight (given up on, or not ours): nothing.
	r.copy.Answer(7, Verdict::kApplied, 0.1f, r.counts);
	CHECK(r.counts.applied == 0u);
	CHECK(*r.copy.RunnersWord() == 1.0f);

	r.t += 2s;
	CHECK(r.Look({ .share = 0.9f }, r.Hit()).what == Do::kSend);
	r.t += CopyHealth::LOST_AFTER - 1ms;
	CHECK(r.Look({ .share = 0.9f }).what == Do::kNothing);
	r.t += 1ms;
	const auto lost = r.Look({ .share = 0.9f });
	CHECK(lost.what == Do::kSet);
	CHECK(Near(lost.share, 1.0f));
	CHECK(r.counts.lost == 1u);
	CHECK(r.copy.InFlight() == 0u);
}

TEST("copy health: kYours: our game runs the NPC now, and what the copy took stands")
{
	Run r;
	r.Look({ .share = 1.0f });
	CHECK(r.Look({ .share = 0.7f }, r.Hit()).what == Do::kSend);
	r.copy.Answer(1, Verdict::kYours, 0.0f, r.counts);
	CHECK(Near(*r.copy.RunnersWord(), 0.7f));
	CHECK(r.counts.refused == 0u);
	CHECK(r.copy.InFlight() == 0u);
}

TEST("copy health: what no hit of ours explains is set back after JUDGE_AFTER, our hit's late event is ours, the runner's word is set at once")
{
	Run r;
	r.Look({ .share = 1.0f });
	// A trap, a fall or an NPC's blow on the copy: no hit of ours. The runner's game deals those.
	CHECK(r.Look({ .share = 0.8f }).what == Do::kNothing);
	r.t += CopyHealth::JUDGE_AFTER - 1ms;
	CHECK(r.Look({ .share = 0.8f }).what == Do::kNothing);
	r.t += 1ms;
	const auto back = r.Look({ .share = 0.8f });
	CHECK(back.what == Do::kSet);
	CHECK(Near(back.share, 1.0f));
	CHECK(r.counts.givenBack == 1u);

	// Our hit's event a frame after its drop: booked, not given back.
	r.t += 1s;
	CHECK(r.Look({ .share = 0.5f }).what == Do::kNothing);
	r.t += 16ms;
	const auto late = r.Look({ .share = 0.5f }, r.Hit(Protocol::kHitSneak));
	CHECK(late.what == Do::kSend);
	CHECK(Near(late.hit.share, 0.5f));
	CHECK(late.hit.flags == Protocol::kHitSneak);
	r.copy.Answer(late.hit.seq, Verdict::kApplied, 0.5f, r.counts);
	CHECK(r.Look({ .share = 0.5f }).what == Do::kNothing);

	// Its own regeneration: taken back.
	r.t += 1s;
	CHECK(r.Look({ .share = 0.6f }).what == Do::kNothing);
	r.t += CopyHealth::JUDGE_AFTER;
	const auto regen = r.Look({ .share = 0.6f });
	CHECK(regen.what == Do::kSet);
	CHECK(Near(regen.share, 0.5f));
	CHECK(r.counts.takenBack == 1u);

	// A change under EPSILON is left until it adds up.
	CHECK(r.Look({ .share = 0.502f }).what == Do::kNothing);
	r.t += 1s;
	CHECK(r.Look({ .share = 0.502f }).what == Do::kNothing);

	// The runner's word (its NPC healed, or hit by its own NPCs): set at once.
	r.copy.Word(0.9f);
	const auto word = r.Look({ .share = 0.5f });
	CHECK(word.what == Do::kSet);
	CHECK(Near(word.share, 0.9f));
}

TEST("copy health: a spell's hit event explains one drop, as a blow's; a later drop is not ours for it (a follower's axe)")
{
	Run r;
	r.Look({ .share = 1.0f });
	const auto fire = r.Hit(Protocol::kHitSpell);
	const auto first = r.Look({ .share = 0.9f }, fire);
	CHECK(first.what == Do::kSend);
	CHECK(first.hit.flags == Protocol::kHitSpell);
	// The VM's follower's axe, inside the spell's second and after it: never sent as our player's hit, set back.
	r.t += 300ms;
	CHECK(r.Look({ .share = 0.8f }, fire).what == Do::kNothing);
	r.t += CopyHealth::JUDGE_AFTER;
	const auto back = r.Look({ .share = 0.8f }, fire);
	CHECK(back.what == Do::kSet);
	CHECK(Near(back.share, 0.9f));
	CHECK(r.counts.sent == 1u);
	CHECK(r.counts.givenBack == 1u);

	Run b;
	b.Look({ .share = 1.0f });
	const auto blow = b.Hit();
	b.t += CopyHealth::HIT_REACH + 1ms;
	CHECK(b.Look({ .share = 0.9f }, blow).what == Do::kNothing);
	CHECK(b.counts.sent == 0u);
}

namespace
{
	// A copy looked at every 20 ms for a_for, our player's lasting effects taking a_drain a second of it, counted as the
	// engine takes it, and a_alsoOnce more on the second look (another's blow, not counted as ours); then a second with
	// none. Each hit is answered (applied) after 60 ms if a_answers: what was sent as ours, the hits, the most the runner's
	// NPC and the copy differed at the end.
	struct Ticks
	{
		float       sent = 0;
		float       shown = 1;
		float       runner = 1;
		std::size_t hits = 0;
		bool        allSpell = true;
	};

	Ticks Tick(Run& a_r, float a_drain, std::chrono::milliseconds a_for, float a_alsoOnce = 0, bool a_answers = true)
	{
		using Ours = CopyHealth::OurDamage;
		Ticks                                                           out;
		std::vector<std::pair<Steady::time_point, Protocol::NpcHit>> coming;
		a_r.Look({ .share = 1.0f, .ourDamage = Ours{} });
		for (auto at = 20ms; at <= a_for + 1000ms; at += 20ms) {
			a_r.t += 20ms;
			const float took = at <= a_for ? a_drain * 0.02f : 0.0f;
			out.shown -= took + (at == 40ms ? a_alsoOnce : 0.0f);
			while (a_answers && !coming.empty() && coming.front().first <= a_r.t) {
				out.runner -= coming.front().second.share;
				a_r.copy.Answer(coming.front().second.seq, Verdict::kApplied, out.runner, a_r.counts);
				coming.erase(coming.begin());
			}
			const auto step = a_r.Look({ .share = out.shown, .ourDamage = Ours{ .effect = took } });
			if (step.what == Do::kSend) {
				out.sent += step.hit.share;
				++out.hits;
				out.allSpell = out.allSpell && step.hit.flags == Protocol::kHitSpell;
				coming.emplace_back(a_r.t + 60ms, step.hit);
			} else if (step.what == Do::kSet) {
				out.shown = step.share;
			}
		}
		return out;
	}
}

TEST("copy health: what our player's burn takes from a copy is sent whole, however small its ticks and whenever its answers come")
{
	// A burn of 2 % a second for two seconds (0.04 % a frame): all 4 % sent, a few hits, nothing set back, and both games
	// show the same health after it.
	Run burn;
	const auto alone = Tick(burn, 0.02f, 2000ms);
	CHECK(Near(alone.sent, 0.04f));
	CHECK(alone.allSpell);
	CHECK(alone.hits <= 9u);
	CHECK(burn.counts.ticks == alone.hits);
	CHECK(burn.counts.givenBack == 0u);
	CHECK(burn.counts.takenBack == 0u);
	CHECK(Near(alone.runner, 0.96f));
	CHECK(std::fabs(alone.shown - alone.runner) <= CopyHealth::EPSILON);

	// One so small it never comes to half a percent (a dying flame on a dragon): sent once it is over.
	Run ember;
	const auto small = Tick(ember, 0.001f, 1000ms);
	CHECK(Near(small.sent, 0.001f));
	CHECK(small.hits == 1u);

	// A hard one (30 % a second): four hits a second at most, whole.
	Run blaze;
	const auto hard = Tick(blaze, 0.3f, 2000ms);
	CHECK(Near(hard.sent, 0.6f));
	CHECK(hard.hits <= 10u);
	CHECK(Near(hard.runner, 0.4f));
}

TEST("copy health: another's blow while our burn ticks is never sent as ours, however near; it is set back")
{
	Run axe;
	const auto mixed = Tick(axe, 0.02f, 2000ms, 0.2f);
	CHECK(Near(mixed.sent, 0.04f));
	CHECK(mixed.allSpell);
	CHECK(axe.counts.givenBack + axe.counts.sent >= 1u);
	CHECK(std::fabs(mixed.shown - 0.96f) <= CopyHealth::EPSILON);  // the axe's 20 % given back

	// Our own blow in the same frame as a follower's: ours alone goes, with its event's flags.
	using Ours = CopyHealth::OurDamage;
	Run both;
	both.Look({ .share = 1.0f, .ourDamage = Ours{} });
	const auto blow = both.Look({ .share = 0.6f, .ourDamage = Ours{ .blow = 0.1f } }, both.Hit(Protocol::kHitPower));
	CHECK(blow.what == Do::kSend);
	CHECK(Near(blow.hit.share, 0.1f));
	CHECK(blow.hit.flags == Protocol::kHitPower);

	// No effect of ours on it (a follower's burn, a trap's poison): nothing is ours, every drop is set back.
	Run theirs;
	const auto none = Tick(theirs, 0.0f, 500ms, 0.1f);
	CHECK(none.sent == 0.0f);
	CHECK(theirs.counts.givenBack == 1u);
	CHECK(Near(none.shown, 1.0f));
}

TEST("copy health: our counted blow is sent however small, in the frame a word comes too, and as the first thing seen of a copy")
{
	using Ours = CopyHealth::OurDamage;
	Run r;
	r.Look({ .share = 1.0f, .ourDamage = Ours{} });
	const auto scratch = r.Look({ .share = 0.998f, .ourDamage = Ours{ .blow = 0.002f } });  // a dagger on a dragon
	CHECK(scratch.what == Do::kSend);
	CHECK(Near(scratch.hit.share, 0.002f));
	r.copy.Word(0.5f);
	const auto inWord = r.Look({ .share = 0.9f, .ourDamage = Ours{ .blow = 0.098f } });
	CHECK(inWord.what == Do::kSend);
	CHECK(Near(inWord.hit.share, 0.098f));
	const auto set = r.Look({ .share = 0.9f, .ourDamage = Ours{} });
	CHECK(set.what == Do::kSet);
	CHECK(Near(set.share, 0.5f - 0.1f));

	Run first;  // our arrow lands as the copy is first looked at
	CHECK(first.Look({ .share = 0.7f, .ourDamage = Ours{ .blow = 0.3f } }).what == Do::kNothing);
	CHECK(Near(*first.copy.RunnersWord(), 1.0f));
	const auto said = first.Look({ .share = 0.7f, .ourDamage = Ours{} });
	CHECK(said.what == Do::kSend);
	CHECK(Near(said.hit.share, 0.3f));
}

TEST("copy health: a counted hit the server was too busy for is kept and sent again, never given back; a killing blow closes the count")
{
	using Ours = CopyHealth::OurDamage;
	Run r;
	r.Look({ .share = 1.0f, .ourDamage = Ours{} });
	const auto hit = r.Look({ .share = 0.8f, .ourDamage = Ours{ .blow = 0.2f } });
	REQUIRE(hit.what == Do::kSend);
	r.copy.Answer(hit.hit.seq, Verdict::kBusy, 0.0f, r.counts);
	CHECK(r.counts.refused == 0u);
	CHECK(r.counts.again == 1u);
	r.t += 20ms;
	CHECK(r.Look({ .share = 0.8f, .ourDamage = Ours{} }).what == Do::kNothing);
	r.t += CopyHealth::TICK_EVERY;
	const auto again = r.Look({ .share = 0.8f, .ourDamage = Ours{} });
	CHECK(again.what == Do::kSend);
	CHECK(Near(again.hit.share, 0.2f));
	r.copy.Answer(again.hit.seq, Verdict::kApplied, 0.8f, r.counts);

	// A burn that takes the last of it: held at one point, the killing blow all it stood at, and nothing after it.
	const auto kill = r.Look({ .share = 0.001f, .floor = 0.001f, .ourDamage = Ours{ .effect = 0.9f }, .heldByUs = true });
	CHECK(kill.what == Do::kSend);
	CHECK((kill.hit.flags & Protocol::kHitKilling) != 0);
	CHECK(Near(kill.hit.share, 0.8f));
	r.t += 1s;
	CHECK(r.Look({ .share = 0.001f, .floor = 0.001f, .ourDamage = Ours{} }).what == Do::kNothing);

	// The ticks that brought it down went a moment before the blow that would have killed it: it is said to die all the same.
	Run late;
	late.Look({ .share = 0.1f, .floor = 0.001f, .ourDamage = Ours{} });
	CHECK(late.Look({ .share = 0.001f, .floor = 0.001f, .ourDamage = Ours{ .effect = 0.1f } }).what == Do::kSend);
	const auto dies = late.Look({ .share = 0.001f, .floor = 0.001f, .ourDamage = Ours{}, .heldByUs = true });
	CHECK(dies.what == Do::kSend);
	CHECK((dies.hit.flags & Protocol::kHitKilling) != 0);
}

TEST("copy health: a copy our player killed sends its killing blow once, as all it had left, a kill move said so")
{
	Run r;
	r.Look({ .share = 1.0f });
	CHECK(r.Look({ .share = 0.4f }, r.Hit()).what == Do::kSend);
	r.copy.Answer(1, Verdict::kApplied, 0.4f, r.counts);
	CHECK(r.Look({ .share = 0.4f }).what == Do::kNothing);
	r.t += 2s;
	const auto blow = r.Hit(Protocol::kHitPower);
	const auto kill = r.Look({ .share = 0.0f, .dead = true }, blow);
	CHECK(kill.what == Do::kSend);
	CHECK(Near(kill.hit.share, 0.4f));
	CHECK(kill.hit.flags == (Protocol::kHitPower | Protocol::kHitKilling));
	r.t += 16ms;
	CHECK(r.Look({ .share = 0.0f, .dead = true }, blow).what == Do::kNothing);
	// Its runner's word of its death: dead here already.
	r.copy.Died();
	r.t += 10s;
	CHECK(r.Look({ .share = 0.0f, .dead = true }).what == Do::kNothing);
	CHECK(r.counts.kills == 0u);

	Run m;
	m.Look({ .share = 1.0f });
	const auto move = m.Look({ .share = 0.0f, .dead = true, .inKillMove = true }, m.Hit(Protocol::kHitKillMove));
	CHECK(move.what == Do::kSend);
	CHECK(Near(move.hit.share, 1.0f));
	CHECK(move.hit.flags == (Protocol::kHitKilling | Protocol::kHitKillMove));
}

TEST("copy health: a copy an NPC of ours killed in a kill move goes to its runner once, as a death that names nobody, and stays dead")
{
	Run r;
	r.Look({ .share = 1.0f });
	// The move takes no health: all it stood at goes. It is no blow of our player's.
	const auto kill = r.Look({ .share = 1.0f, .dead = true, .killedByOurNpc = true });
	CHECK(kill.what == Do::kSend);
	CHECK(kill.hit.flags == (Protocol::kHitScript | Protocol::kHitKillMove));
	CHECK(Near(kill.hit.share, 1.0f));
	CHECK(CopyHealth::DiesOf(kill.hit.flags, 100.0f, 0.0f));
	const auto wire = Protocol::DecodeNpcHits(Protocol::Encode(Protocol::NpcHits{ .hitter = 1, .hits = { kill.hit } }));
	REQUIRE(wire);
	CHECK(wire->hits[0].flags == kill.hit.flags);
	r.t += 16ms;
	CHECK(r.Look({ .share = 1.0f, .dead = true }).what == Do::kNothing);  // once
	// Its runner answers it is dying of it: never raised here.
	r.copy.Answer(kill.hit.seq, Verdict::kApplied, 0.0f, r.counts);
	r.t += 10s;
	CHECK(r.Look({ .share = 0.0f, .dead = true }).what == Do::kNothing);
	CHECK(r.counts.revived == 0u);
}

TEST("copy health: a copy dies here only on its runner's word, or in a kill move of ours with it")
{
	CHECK(CopyHealth::DiesHere(true, false));
	CHECK(CopyHealth::DiesHere(false, true));
	CHECK(!CopyHealth::DiesHere(false, false));
}

TEST("copy health: our player's blow that would have killed a copy is held: a killing blow goes, and it dies on its runner's word")
{
	Run r;
	const float floor = 0.01f;
	r.Look({ .share = 1.0f, .floor = floor });
	r.copy.Word(0.4f);
	r.Look({ .share = 0.4f, .floor = floor });
	// Our blow took it to nothing; it was held at one point, alive.
	const auto blow = r.Hit(Protocol::kHitPower);
	const auto kill = r.Look({ .share = floor, .floor = floor, .heldByUs = true }, blow);
	CHECK(kill.what == Do::kSend);
	CHECK(Near(kill.hit.share, 0.4f));
	CHECK(kill.hit.flags == (Protocol::kHitPower | Protocol::kHitKilling));
	CHECK(r.counts.heldKills == 1u);
	// Held at its floor while the blow is on its way: no second blow (another held one of ours, a frame later), no set back.
	r.t += 16ms;
	CHECK(r.Look({ .share = floor, .floor = floor, .heldByUs = true }, blow).what == Do::kNothing);
	r.t += CopyHealth::JUDGE_AFTER;
	CHECK(r.Look({ .share = floor, .floor = floor }).what == Do::kNothing);
	CHECK(r.counts.sent == 1u);
	// Applied: its runner's NPC died. The death word kills it here, never before.
	r.copy.Answer(kill.hit.seq, Verdict::kApplied, 0.0f, r.counts);
	r.copy.Died();
	CHECK(r.Look({ .share = floor, .floor = floor }).what == Do::kKill);
	CHECK(r.counts.kills == 1u);
	CHECK(r.counts.revived == 0u);
}

TEST("copy health: a held killing blow refused is given back, and the next held blow of ours is sent again; another's held blow is set back")
{
	Run r;
	const float floor = 0.01f;
	r.Look({ .share = 1.0f, .floor = floor });
	r.copy.Word(0.5f);
	r.Look({ .share = 0.5f, .floor = floor });
	const auto kill = r.Look({ .share = floor, .floor = floor, .heldByUs = true }, r.Hit());
	CHECK(kill.what == Do::kSend);
	r.copy.Answer(kill.hit.seq, Verdict::kNotHere, 0.0f, r.counts);
	const auto back = r.Look({ .share = floor, .floor = floor });
	CHECK(back.what == Do::kSet);
	CHECK(Near(back.share, 0.5f));
	r.t += 2s;
	const auto again = r.Look({ .share = floor, .floor = floor, .heldByUs = true }, r.Hit());
	CHECK(again.what == Do::kSend);
	CHECK((again.hit.flags & Protocol::kHitKilling) != 0);
	CHECK(r.counts.heldKills == 2u);
	// Never answered: given back after LOST_AFTER.
	r.t += CopyHealth::LOST_AFTER;
	CHECK(r.Look({ .share = floor, .floor = floor }).what == Do::kSet);

	// A guard's blow (an NPC this game runs) held it at one point: not ours, so set back once it has stood; nothing sent.
	Run g;
	g.Look({ .share = 1.0f, .floor = floor });
	g.copy.Word(0.7f);
	g.Look({ .share = 0.7f, .floor = floor });
	CHECK(g.Look({ .share = floor, .floor = floor }).what == Do::kNothing);
	g.t += CopyHealth::JUDGE_AFTER;
	const auto setBack = g.Look({ .share = floor, .floor = floor });
	CHECK(setBack.what == Do::kSet);
	CHECK(Near(setBack.share, 0.7f));
	CHECK(g.counts.sent == 0u);
}

TEST("copy health: a script's held kill of a copy goes to its runner as a death, essential or not, our player its killer only if named")
{
	Run r;
	const float floor = 0.01f;
	r.Look({ .share = 1.0f, .floor = floor });
	r.copy.Word(0.8f);
	r.Look({ .share = 0.8f, .floor = floor });
	// A quest's Kill() on it here: held, alive at what it had.
	const auto kill = r.Look({ .share = 0.8f, .floor = floor, .heldScript = true });
	CHECK(kill.what == Do::kSend);
	CHECK(Near(kill.hit.share, 0.8f));
	CHECK(kill.hit.flags == Protocol::kHitScript);  // no killer named: nobody's kill
	CHECK(r.counts.scriptKills == 1u);
	CHECK(r.counts.heldKills == 0u);
	// On its way: not sent again.
	r.t += 16ms;
	CHECK(r.Look({ .share = 0.8f, .floor = floor, .heldScript = true }).what == Do::kNothing);
	// Applied: the runner's death kills it here.
	r.copy.Answer(kill.hit.seq, Verdict::kApplied, 0.0f, r.counts);
	r.copy.Died();
	CHECK(r.Look({ .share = 0.8f, .floor = floor }).what == Do::kKill);

	// Its runner's NPC is down at none (an essential one): a KillEssential still goes, at least its floor, and kills it.
	Run e;
	e.Look({ .share = 1.0f, .floor = floor });
	e.copy.Word(0.0f);
	e.Look({ .share = floor, .floor = floor });
	const auto down = e.Look({ .share = floor, .floor = floor, .heldByUs = true, .heldScript = true });
	CHECK(down.what == Do::kSend);
	CHECK(Near(down.hit.share, floor));
	CHECK(down.hit.flags == (Protocol::kHitScript | Protocol::kHitKilling));  // Kill(player): our player its killer
}

TEST("copy health: a death's player: whom the engine names, else whose kill move it was, else nobody for a nobody's kill, else the last hit")
{
	using CopyHealth::Killer;
	using CopyHealth::KILLER_HOLD;
	constexpr auto          NOBODY = std::nullopt;
	constexpr std::uint32_t FRIEND = 2, THIRD = 3;
	// 1. A player the engine names, whatever else is known.
	CHECK(Killer(1u, NOBODY, false, FRIEND, 1s) == 1u);  // our player's kill of an NPC a friend hit a moment before is ours
	CHECK(Killer(1u, FRIEND, true, THIRD, 0s) == 1u);
	CHECK(Killer(FRIEND, 1u, false, THIRD, 0s) == FRIEND);
	// 2. Whose kill move it was, only when the engine names nobody: before a nobody's note (such a move's kill can leave one) and a hit.
	CHECK(Killer(NOBODY, 1u, false, 0, 0s) == 1u);
	CHECK(Killer(NOBODY, 1u, true, FRIEND, 0s) == 1u);
	CHECK(Killer(NOBODY, 0u, false, FRIEND, 0s) == 0u);  // an NPC's move: no player's
	CHECK(Killer(0u, 1u, false, 0, 0s) == 0u);           // the engine names an NPC: not the move's player
	// 3. Nobody's.
	CHECK(Killer(NOBODY, NOBODY, true, FRIEND, 0s) == 0u);
	// 4. The last hit, a moment ago: also after an NPC's blow, as before.
	CHECK(Killer(NOBODY, NOBODY, false, FRIEND, KILLER_HOLD) == FRIEND);
	CHECK(Killer(NOBODY, NOBODY, false, FRIEND, KILLER_HOLD + 1ms) == 0u);
	CHECK(Killer(0u, NOBODY, false, FRIEND, 0s) == FRIEND);
	CHECK(Killer(0u, 0u, false, FRIEND, 0s) == FRIEND);  // in that NPC's kill move too
	CHECK(Killer(NOBODY, NOBODY, false, 0, 0s) == 0u);
}

TEST("copy health: a copy its runner's death finds alive here dies as a copy, by whom its runner said; one that died while it was away does not")
{
	Run           r;
	std::uint64_t look = 0;
	const auto    lives = [&] {
		r.copy.Lived(++look);
		(void)r.Look({ .share = 1.0f });
		r.t += 16ms;
	};
	CHECK(!r.copy.DiesAsCopy(0));  // never looked at
	r.copy.Died();
	CHECK(!r.copy.DiesAsCopy(0));  // the session had it dead before it was ever seen here
	r.copy.Word(1.0f);
	lives();
	lives();
	CHECK(!r.copy.DiesAsCopy(look));  // its runner's NPC lives

	// The word of its death comes between two looks, whether the pass over the session's dead runs in that frame or not.
	r.copy.Died();
	CHECK(r.copy.DiesAsCopy(look));
	// In a kill move, or its runner's body still falling: it waits, still the copy's own to die.
	r.copy.Lived(++look);
	CHECK(r.Look({ .share = 0.1f, .inKillMove = true }).what == Do::kNothing);
	CHECK(r.copy.DiesAsCopy(look));
	r.copy.Lived(++look);
	CHECK(r.Look({ .share = 0.1f, .crashing = true }).what == Do::kNothing);
	CHECK(r.copy.DiesAsCopy(look));
	// Killed for it. Did that not take, the pass over the session's dead has it from here.
	r.copy.Lived(++look);
	CHECK(r.Look({ .share = 0.1f }).what == Do::kKill);
	CHECK(!r.copy.DiesAsCopy(look));

	// Raised in its runner's game and killed again: a death of its own.
	r.copy.Word(1.0f);
	r.t += 3s;
	lives();
	r.copy.Died();
	CHECK(r.copy.DiesAsCopy(look));

	// Gone from here before it died (our player walked off, a door, a load), and back later alive: an old death.
	r.copy.Word(1.0f);
	lives();
	++look;  // a look without it
	r.copy.Died();
	CHECK(!r.copy.DiesAsCopy(look));
	++look;
	CHECK(!r.copy.DiesAsCopy(look));
}

TEST("copy health: our player is named for a copy's death once, as it comes, and never for an old one (a save, a load)")
{
	constexpr std::uint32_t US = 1;
	// The frames of a game that shows a copy (NpcSync's order): the pass over whom the session has dead, in some frames only,
	// then the look over the copies. dies: the player it dies by in this frame (none: it does not die); lives: as it stands.
	struct Game
	{
		Run           r;
		std::uint64_t looks = 0;
		std::uint32_t killer = US;  // as its runner said it
		bool          lives = true;

		std::optional<std::uint32_t> Frame(bool a_scan)
		{
			r.t += 16ms;
			std::optional<std::uint32_t> dies;
			if (a_scan && r.copy.RunnerDead() && lives && !CopyHealth::LeftToCopy(lives, &r.copy, looks)) {
				dies = killer == US ? 0 : killer;  // that pass knows our player for nobody (RemotePlayers::StandInOf)
				lives = false;
			}
			++looks;
			if (lives) {
				r.copy.Lived(looks);
			}
			const auto step = r.Look({ .share = lives ? 1.0f : 0.0f, .dead = !lives });
			if (step.what == Do::kKill) {
				CHECK(!dies);
				dies = CopyHealth::CopysKiller(killer, US, false, step.old);
				lives = false;
			}
			return dies;
		}
	};
	for (const bool scan : { false, true }) {
		Game g;
		g.r.copy.Word(1.0f);
		CHECK(!g.Frame(true));
		CHECK(!g.Frame(false));
		// Our player's kill: theirs, whether the scan falls on the frame its death comes in or not.
		g.r.copy.Died();
		CHECK(g.Frame(scan) == US);
		CHECK(!g.Frame(true));

		// Three saves: its body is taken out and placed again alive each time. Killed again, by nobody.
		for (int save = 0; save < 3; ++save) {
			g.looks += 5;  // looks without it
			g.r.t += 5s;
			g.lives = true;
			CHECK(g.Frame(scan) == 0u);
			CHECK(!g.Frame(true));
		}

		// Raised in its runner's game, and killed by our player once more: theirs, a death of its own.
		g.r.copy.Word(1.0f);
		g.lives = true;
		CHECK(!g.Frame(false));
		CHECK(!g.Frame(true));
		g.r.copy.Died();
		CHECK(g.Frame(scan) == US);

		// A save loaded in which it still lives, its runner's body lying since: an old death.
		++g.looks;  // (NpcSync::ForgetWorld)
		g.r.t += 5s;
		g.lives = true;
		CHECK(g.Frame(scan) == 0u);

		// The session had it dead before it was ever seen here.
		Game never;
		never.r.copy.Died();
		CHECK(never.Frame(scan) == 0u);

		// It died in its runner's game while it was away from ours.
		Game away;
		away.r.copy.Word(1.0f);
		CHECK(!away.Frame(false));
		CHECK(!away.Frame(false));
		away.looks += 5;
		away.r.copy.Died();
		CHECK(away.Frame(scan) == 0u);

		// A friend's kill keeps their name, however old.
		Game theirs;
		theirs.killer = 3;
		theirs.r.copy.Died();
		CHECK(theirs.Frame(false) == 3u);
	}
	// Back in the session with a save in which it lives: who runs it comes first, and it is seen alive here before the list of
	// the session's dead comes (NpcDeaths::full), some frames later.
	for (const bool scan : { false, true }) {
		for (const int frames : { 0, 1, 2, 5 }) {
			Game back;
			for (int i = 0; i < frames; ++i) {
				CHECK(!back.Frame(i % 2 == 0));
			}
			back.r.copy.Died(true);
			CHECK(back.Frame(scan) == 0u);
			CHECK(!back.Frame(true));
			// Raised in its runner's game since, and killed by our player there: theirs.
			back.r.copy.Word(1.0f);
			back.lives = true;
			CHECK(!back.Frame(false));
			CHECK(!back.Frame(true));
			back.r.copy.Died();
			CHECK(back.Frame(scan) == US);
		}
		// It waits for a kill move to end first: old all the same.
		Game held;
		CHECK(!held.Frame(false));
		CHECK(!held.Frame(false));
		held.r.copy.Died(true);
		held.r.copy.Lived(++held.looks);
		CHECK(held.r.Look({ .share = 0.1f, .inKillMove = true }).what == Do::kNothing);
		CHECK(held.Frame(scan) == 0u);
		// A friend's keeps their name.
		Game theirs;
		theirs.killer = 3;
		CHECK(!theirs.Frame(false));
		CHECK(!theirs.Frame(false));
		theirs.r.copy.Died(true);
		CHECK(theirs.Frame(false) == 3u);
	}
	// Waiting for a kill move to end or a body to fall, seen alive all along: still ours.
	Game wait;
	wait.r.copy.Word(1.0f);
	CHECK(!wait.Frame(false));
	CHECK(!wait.Frame(false));
	wait.r.copy.Died();
	wait.r.copy.Lived(++wait.looks);
	CHECK(wait.r.Look({ .share = 0.1f, .inKillMove = true }).what == Do::kNothing);
	CHECK(wait.Frame(true) == US);
	// That kill did not take (it lives on, looked at all along): tried again, not a second one of theirs.
	wait.r.t += 5s;
	wait.lives = true;
	CHECK(wait.Frame(false) == 0u);

	CHECK(!CopyHealth::LeftToCopy(true, nullptr, 3));  // no copy of it: the pass's own
}

TEST("copy health: a death with nobody behind it is named after nobody, a friend's blow, burn or named kill after them")
{
	using namespace CopyHealth;
	constexpr std::uint32_t FRIEND = 2;
	// A script's kill in a friend's game that named no killer is not their player's; one that named them is, and any blow.
	CHECK(!IsHittersOwn(Protocol::kHitScript));
	CHECK(!IsHittersOwn(Protocol::kHitScript | Protocol::kHitEssential));
	CHECK(IsHittersOwn(Protocol::kHitScript | Protocol::kHitKilling));
	CHECK(IsHittersOwn(Protocol::kHitKilling | Protocol::kHitPower));
	CHECK(IsHittersOwn(Protocol::kHitSpell));
	CHECK(IsHittersOwn(0));
	// A copy dies by whom its runner says, but not by our player for a kill we sent as nobody's (an older runner's word).
	CHECK(CopysKiller(FRIEND, FRIEND, true, false) == 0u);
	CHECK(CopysKiller(FRIEND, FRIEND, false, false) == FRIEND);
	CHECK(CopysKiller(3, FRIEND, true, false) == 3u);
	CHECK(CopysKiller(0, FRIEND, false, false) == 0u);
	// The kills of our own game: a quest's or the console's is nobody's; a burn or a fall (health at nothing), a named
	// killer's and one of our player's effect are not.
	CHECK(IsNobodysKill(true, false, false));
	CHECK(!IsNobodysKill(false, false, false));
	CHECK(!IsNobodysKill(true, true, false));
	CHECK(!IsNobodysKill(true, false, true));

	const Steady::time_point t{ 100s };
	NobodysKills             kills;
	kills.Add(0x35534, t);
	CHECK(!kills.Take(0x13482, t));           // another one's death
	CHECK(kills.Take(0x35534, t + 16ms));     // its own, once
	CHECK(!kills.Take(0x35534, t + 32ms));
	kills.Add(0x35534, t);                    // refused by the engine (essential): no later death's
	CHECK(!kills.Take(0x35534, t + KILLER_HOLD + 1ms));
	kills.Add(0x35534, t);
	kills.Forget(t + KILLER_HOLD);
	CHECK(kills.Size() == 1u);
	kills.Forget(t + KILLER_HOLD + 1ms);
	CHECK(kills.Size() == 0u);
	for (std::uint32_t id = 1; id <= NobodysKills::MOST + 1; ++id) {
		kills.Add(id, t);
	}
	CHECK(kills.Size() == NobodysKills::MOST);
}

TEST("copy health: a held kill no blow explains is owed until the NPC dies: sent again, waits for the word, put on here if this game runs it")
{
	using Held = CopyHealth::HeldKills;
	const Steady::time_point t0{ 100s };
	Held held;
	// Held before any word of its runner: waits for it.
	held.Script(0x1234, false, false);
	CHECK(!held.Look(0x1234, false, t0).script);
	CHECK(held.Owes(0x1234));
	const auto first = held.Look(0x1234, true, t0);
	CHECK(first.script);
	CHECK(!first.blow);
	CHECK(!first.byUs);
	// Due again only SCRIPT_RESEND later (a runner that could not apply it: not loaded there, handed on).
	CHECK(!held.Look(0x1234, true, t0 + 100ms).script);
	CHECK(held.Look(0x1234, true, t0 + Held::SCRIPT_RESEND).script);
	// Never forgotten while it lives, however long.
	held.Forget(t0 + 1h);
	CHECK(held.Owes(0x1234));
	// This game comes to run it: put on here, nobody its killer; then owed no more.
	CHECK(held.Run(0x1234, false, t0) == std::optional<bool>{ false });
	CHECK(!held.Owes(0x1234));
	CHECK(!held.Run(0x1234, false, t0));
	// A Kill(player) on another: our player its killer; it died: owed no more.
	held.Script(0x5678, true, false);
	CHECK(held.Look(0x5678, true, t0).byUs);
	held.Dead(0x5678);
	CHECK(!held.Owes(0x5678));
	CHECK(held.Size() == 0u);
}

TEST("copy health: our player's held blow is owed only a moment: one never looked at in time is never sent later")
{
	using Held = CopyHealth::HeldKills;
	const Steady::time_point t0{ 100s };
	Held held;
	held.Blow(0x1234, t0);
	const auto due = held.Look(0x1234, true, t0 + 16ms);
	CHECK(due.blow);
	CHECK(due.byUs);
	CHECK(!due.script);
	CHECK(!held.Owes(0x1234));  // taken
	// A copy that unloaded (or that this game came to run) before a look: the blow lapses.
	held.Blow(0x2345, t0);
	held.Forget(t0 + Held::OUR_BLOW_FRESH);
	CHECK(!held.Owes(0x2345));
	held.Blow(0x3456, t0);
	CHECK(!held.Look(0x3456, true, t0 + Held::OUR_BLOW_FRESH).blow);
	// Held before the word: waits for it, a moment only.
	held.Blow(0x4567, t0);
	CHECK(!held.Look(0x4567, false, t0 + 100ms).blow);
	CHECK(held.Look(0x4567, true, t0 + 200ms).blow);
	// A blow is never put on here when this game comes to run it (only a script's kill is).
	held.Blow(0x5678, t0);
	CHECK(!held.Run(0x5678, false, t0));
	CHECK(held.Size() == 0u);
}

TEST("copy health: our player's kill counts however late its hit event; a kill by anyone else is not ours, and is raised")
{
	// Our player's arrow killed it, its hit event long gone (or never seen): its killer says it is ours.
	Run late;
	late.Look({ .share = 1.0f });
	late.t += 5s;
	const auto kill = late.Look({ .share = 0.0f, .dead = true, .killedByUs = true });
	CHECK(kill.what == Do::kSend);
	CHECK(Near(kill.hit.share, 1.0f));
	CHECK(kill.hit.flags == Protocol::kHitKilling);
	CHECK(late.counts.saveKills == 0u);
	late.t += CopyHealth::REVIVE_AFTER;
	CHECK(late.Look({ .share = 0.0f, .dead = true, .killedByUs = true }).what == Do::kNothing);  // its killing blow is on its way

	// Killed in a kill move of our player's, paired: said so.
	Run move;
	move.Look({ .share = 1.0f });
	const auto moved = move.Look({ .share = 0.0f, .dead = true, .inKillMove = true, .killedByUs = true });
	CHECK(moved.what == Do::kSend);
	CHECK(moved.hit.flags == (Protocol::kHitKilling | Protocol::kHitKillMove));

	// Killed by a follower (its own kill move too): nothing sent, raised after REVIVE_AFTER.
	Run other;
	other.Look({ .share = 1.0f });
	CHECK(other.Look({ .share = 0.0f, .dead = true, .inKillMove = true }).what == Do::kNothing);
	other.t += CopyHealth::REVIVE_AFTER;
	CHECK(other.Look({ .share = 0.0f, .dead = true }).what == Do::kRevive);
	CHECK(other.counts.sent == 0u);
}

TEST("copy health: its runner's death kills a copy laid down by a friend's kill move at once, though that move never ended here")
{
	Run r;
	r.Look({ .share = 1.0f });
	CHECK(r.Look({ .share = 1.0f, .inKillMove = true, .laid = true }).what == Do::kNothing);  // no word yet
	r.copy.Died();
	CHECK(r.Look({ .share = 1.0f, .inKillMove = true, .laid = true }).what == Do::kKill);
}

TEST("copy health: its runner's death kills a copy, after any kill move it is in, and again if the game did not take it")
{
	Run r;
	r.Look({ .share = 1.0f });
	r.copy.Died();
	CHECK(r.copy.RunnerDead());
	CHECK(r.Look({ .share = 0.5f, .inKillMove = true }).what == Do::kNothing);
	CHECK(r.Look({ .share = 0.5f }).what == Do::kKill);
	CHECK(r.counts.kills == 1u);
	r.t += CopyHealth::KILL_AGAIN - 1ms;
	CHECK(r.Look({ .share = 0.5f }).what == Do::kNothing);
	r.t += 1ms;
	CHECK(r.Look({ .share = 0.5f }).what == Do::kKill);
	CHECK(r.Look({ .share = 0.0f, .dead = true }).what == Do::kNothing);
	CHECK(r.counts.kills == 2u);
	// Its runner's word that it lives (raised there): alive again here.
	r.copy.Word(0.5f);
	CHECK(!r.copy.RunnerDead());
}

TEST("copy health: a flyer shot down in its runner's game dies here once its body lies still, not in the air")
{
	Run r;
	r.Look({ .share = 1.0f });
	r.copy.Died();
	// Its runner's body still falls and slides (NpcRules::Crash): the copy follows it, alive.
	CHECK(r.Look({ .share = 0.5f, .crashing = true }).what == Do::kNothing);
	r.t += 5s;
	CHECK(r.Look({ .share = 0.5f, .crashing = true }).what == Do::kNothing);
	CHECK(r.counts.kills == 0u);
	// It lies still: killed there.
	CHECK(r.Look({ .share = 0.5f }).what == Do::kKill);
	CHECK(r.counts.kills == 1u);
}

TEST("copy health: a copy dead here while its runner's NPC lives is raised after REVIVE_AFTER, unless it may not be or is down at none")
{
	Run r;
	r.Look({ .share = 1.0f });
	r.copy.Word(0.6f);
	CHECK(r.Look({ .share = 0.0f, .dead = true }).what == Do::kNothing);  // a fall, a trap: not ours
	r.t += CopyHealth::REVIVE_AFTER - 1ms;
	CHECK(r.Look({ .share = 0.0f, .dead = true }).what == Do::kNothing);
	r.t += 1ms;
	const auto raised = r.Look({ .share = 0.0f, .dead = true });
	CHECK(raised.what == Do::kRevive);
	CHECK(Near(raised.share, 0.6f));
	CHECK(r.counts.revived == 1u);
	CHECK(r.Look({ .share = 0.6f }).what == Do::kNothing);

	Run no;
	no.Look({ .share = 1.0f });
	no.copy.Word(0.6f);
	no.Look({ .share = 0.0f, .dead = true }, std::nullopt, false);
	no.t += 10s;
	CHECK(no.Look({ .share = 0.0f, .dead = true }, std::nullopt, false).what == Do::kNothing);

	Run down;
	down.Look({ .share = 1.0f });
	down.copy.Word(0.001f);  // an essential NPC down in its runner's game
	down.Look({ .share = 0.0f, .dead = true });
	down.t += 10s;
	CHECK(down.Look({ .share = 0.0f, .dead = true }).what == Do::kNothing);
}

TEST("copy health: a placed copy seen alive says nothing of the host's own body: the host's save still has it dead")
{
	Run h;
	h.copy.Word(0.8f);
	h.copy.ShownBy(0xFF000812);
	CHECK(h.Look({ .share = 0.8f }, std::nullopt, false, true).what == Do::kNothing);  // the copy, alive
	h.copy.ShownBy(0xFF000812);
	CHECK(h.copy.SeenAlive());
	// Our own is drawn here, dead in the save, whether the copy stood till then or went long before (a door, a save).
	h.copy.ShownBy(0x0001A693);
	CHECK(!h.copy.SeenAlive());
	const auto blow = h.Look({ .share = 0.0f, .dead = true }, std::nullopt, h.copy.SeenAlive(), true);
	CHECK(blow.what == Do::kSend);
	CHECK(blow.hit.flags == Protocol::kHitKilling);
	h.t += 10s;
	CHECK(h.Look({ .share = 0.0f, .dead = true }, std::nullopt, h.copy.SeenAlive(), true).what == Do::kNothing);
	CHECK(h.counts.revived == 0u);

	// The copy lived at the last look and its runner says it died as ours is drawn: ours, dead in the save, is an old death.
	std::uint64_t look = 0;
	Run           d;
	d.copy.Word(0.8f);
	d.copy.ShownBy(0xFF000812);
	d.copy.Lived(++look);
	d.copy.Lived(++look);
	d.copy.Died();
	CHECK(d.copy.DiesAsCopy(look));  // still the copy's own to die
	d.copy.ShownBy(0x0001A693);
	CHECK(!d.copy.DiesAsCopy(look));

	// One the session raised is raised whichever actor shows it.
	Run s;
	s.copy.ShownBy(0xFF000812);
	s.copy.SessionRaised();
	s.copy.ShownBy(0x0001A693);
	CHECK(s.copy.SeenAlive());
}

TEST("copy health: in the host's game a body of its save never alive this session is killed in its runner's game, not raised")
{
	Run h;  // never seen alive here
	h.copy.Word(0.8f);
	const auto blow = h.Look({ .share = 0.0f, .dead = true }, std::nullopt, false, true);
	CHECK(blow.what == Do::kSend);
	CHECK(Near(blow.hit.share, 0.8f));
	CHECK(blow.hit.flags == Protocol::kHitKilling);
	CHECK(h.counts.saveKills == 1u);
	h.t += 10s;
	CHECK(h.Look({ .share = 0.0f, .dead = true }, std::nullopt, false, true).what == Do::kNothing);

	// No word of it yet: nothing to send.
	Run n;
	CHECK(n.Look({ .share = 0.0f, .dead = true }, std::nullopt, false, true).what == Do::kNothing);
	CHECK(n.counts.sent == 0u);

	// One seen alive this session is no body of the save: raised as anywhere.
	Run g;
	g.Look({ .share = 1.0f }, std::nullopt, true, true);
	g.copy.Word(0.5f);
	CHECK(g.Look({ .share = 0.0f, .dead = true }, std::nullopt, true, true).what == Do::kNothing);
	g.t += CopyHealth::REVIVE_AFTER;
	CHECK(g.Look({ .share = 0.0f, .dead = true }, std::nullopt, true, true).what == Do::kRevive);
}

TEST("copy health: a living copy is never set below one point, so a runner's NPC down at none is set once, not every frame")
{
	Run r;
	r.Look({ .share = 1.0f });
	r.copy.Word(0.0f);
	const auto set = r.Look({ .share = 1.0f, .floor = 0.01f });
	CHECK(set.what == Do::kSet);
	CHECK(Near(set.share, 0.01f));
	CHECK(r.Look({ .share = 0.01f, .floor = 0.01f }).what == Do::kNothing);
	r.t += 1s;
	CHECK(r.Look({ .share = 0.01f, .floor = 0.01f }).what == Do::kNothing);
}

TEST("copy health: the runner says an NPC's health first, after a friend's hit at once, else on a change at most every REPORT_EVERY")
{
	CopyHealth::Reporter rep;
	const auto           t = Steady::now();
	CHECK(rep.Due(1.0f, false, t));
	rep.Sent(1.0f, t);
	CHECK(!rep.Due(1.0f, false, t + 1s));
	CHECK(!rep.Due(0.998f, false, t + 1s));
	CHECK(!rep.Due(0.9f, false, t + CopyHealth::REPORT_EVERY - 1ms));
	CHECK(rep.Due(0.9f, false, t + CopyHealth::REPORT_EVERY));
	CHECK(rep.Due(1.0f, true, t + 1ms));
	rep.Reset();
	CHECK(rep.Due(1.0f, false, t));
}

TEST("copy health: a friend's hit takes its points off the runner's own health, which may be more than their copy's; it dies only when that is gone")
{
	using CopyHealth::DiesOf;
	using CopyHealth::HitPoints;
	using CopyHealth::PointsOf;
	// The rig's case: the host's wolf at 3022 (a console modav), the VM's copy at its base 22; the VM's 38-point Firebolt
	// brought the copy to nothing (a killing blow there, held at a point), and the host took 3022 and killed it.
	const auto said = HitPoints(1.0f, Protocol::kHitKilling | Protocol::kHitSpell, CopyHealth::OurDamage{ .effect = 38.0f / 22.0f }, 22.0f);
	CHECK(std::fabs(said - 38.0f) < 0.01f);
	const auto took = PointsOf(1.0f, said, 3022.0f);
	CHECK(std::fabs(took - 38.0f) < 0.01f);
	CHECK(!DiesOf(Protocol::kHitKilling | Protocol::kHitSpell, 3022.0f, took));
	// A plain blow: its share of the copy's most, in points; the runner's NPC at less dies of it.
	CHECK(HitPoints(0.25f, Protocol::kHitPower, std::nullopt, 200.0f) == 50.0f);
	CHECK(HitPoints(0.25f, 0, CopyHealth::OurDamage{ .blow = 0.9f }, 200.0f) == 50.0f);  // more counted only for a killing blow
	CHECK(DiesOf(0, 40.0f, 50.0f));
	CHECK(DiesOf(0, 50.0f, 50.0f));
	CHECK(!DiesOf(0, 50.5f, 50.0f));
	// A kill move that killed the copy, and a kill no blow explains, kill it whatever it has; a kill move's other drops do not.
	CHECK(DiesOf(Protocol::kHitKilling | Protocol::kHitKillMove, 3022.0f, 10.0f));
	CHECK(!DiesOf(Protocol::kHitKillMove, 3022.0f, 10.0f));
	CHECK(DiesOf(Protocol::kHitScript, 3022.0f, 0.0f));
	CHECK(HitPoints(1.0f, Protocol::kHitScript | Protocol::kHitKilling, CopyHealth::OurDamage{ .blow = 5.0f }, 22.0f) == 22.0f);
	// A hit that says no points (one the server passes on after a takeover): its share of the runner's most.
	CHECK(PointsOf(0.25f, 0.0f, 400.0f) == 100.0f);
	CHECK(PointsOf(0.25f, std::nanf(""), 400.0f) == 100.0f);
	CHECK(HitPoints(std::nanf(""), 0, std::nullopt, 100.0f) == 0.0f);
	CHECK(HitPoints(0.5f, 0, std::nullopt, 0.0f) == 0.0f);
}

TEST("copy health: a hit takes the same share of the most in every game; changes and shares never pass their bounds")
{
	CHECK(CopyHealth::DamageOf(0.25f, 200.0f) == 50.0f);
	CHECK(CopyHealth::DamageOf(2.0f, 100.0f) == 100.0f);
	CHECK(CopyHealth::DamageOf(std::nanf(""), 200.0f) == 0.0f);
	CHECK(CopyHealth::DamageOf(0.5f, 0.0f) == 0.0f);
	CHECK(CopyHealth::ChangeTo(0.5f, 200.0f, 150.0f) == -50.0f);
	CHECK(CopyHealth::ChangeTo(1.0f, 200.0f, 150.0f) == 50.0f);
	CHECK(CopyHealth::ChangeTo(0.5f, std::nanf(""), 150.0f) == 0.0f);
	CHECK(CopyHealth::ShareOf(50.0f, 200.0f) == 0.25f);
	CHECK(CopyHealth::ShareOf(300.0f, 200.0f) == 1.0f);
	CHECK(CopyHealth::ShareOf(-5.0f, 200.0f) == 0.0f);
	CHECK(CopyHealth::ShareOf(5.0f, 0.0f) == 0.0f);
	// The host's game keeps its own save's dead; every other game kills what the session has dead.
	static_assert(!CopyHealth::KillsOnLoad(true, true));
	static_assert(CopyHealth::KillsOnLoad(true, false));
	static_assert(CopyHealth::KillsOnLoad(false, true));
	static_assert(CopyHealth::KillsOnLoad(false, false));
}

// ---- the server ----

TEST("npc combat server: a hit on a copy goes to its runner alone, the hitter named; the answer to the hitter alone")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	Forget(f, { 1, 2, 3 });

	const Protocol::NpcHit hit{ GUARD, 1, 0.25f, Protocol::kHitPower };
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcHits{ .hitter = 99, .hits = { hit } }));
	REQUIRE(f.fake->Settle());
	const auto toRunner = SentOf<Protocol::NpcHits>(f, 1, MT::kNpcHits, Protocol::DecodeNpcHits);
	REQUIRE(toRunner.size() == 1u);
	CHECK(toRunner[0].second);
	CHECK(toRunner[0].first.hitter == 2u);
	CHECK(toRunner[0].first.hits == std::vector<Protocol::NpcHit>({ hit }));
	CHECK(f.fake->Take(2).empty());
	CHECK(f.fake->Take(3).empty());

	// The runner's answers: each to its hitter alone; one naming the runner itself goes nowhere.
	const Protocol::NpcHitAnswer applied{ GUARD, 2, 1, Verdict::kApplied, 0.75f };
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcHitAnswers{ .answers = { applied, { GUARD, 1, 5, Verdict::kApplied, 0.5f }, { GUARD, 3, 9, Verdict::kDead, 0.0f } } }));
	REQUIRE(f.fake->Settle());
	const auto toBo = SentOf<Protocol::NpcHitAnswers>(f, 2, MT::kNpcHitAnswers, Protocol::DecodeNpcHitAnswers);
	REQUIRE(toBo.size() == 1u);
	CHECK(toBo[0].second);
	CHECK(toBo[0].first.answers == std::vector<Protocol::NpcHitAnswer>({ applied }));
	const auto toCy = SentOf<Protocol::NpcHitAnswers>(f, 3, MT::kNpcHitAnswers, Protocol::DecodeNpcHitAnswers);
	REQUIRE(toCy.size() == 1u);
	CHECK(toCy[0].first.answers == std::vector<Protocol::NpcHitAnswer>({ { GUARD, 3, 9, Verdict::kDead, 0.0f } }));
	CHECK(f.fake->Take(1).empty());
}

TEST("npc combat server: only an NPC's runner answers hits on it; another game's answer goes nowhere; one that let go of it a moment ago still may")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	f.fake->Deliver(2, Protocol::Encode(Claims({ { WOLF, Why::kHave } })));
	Forget(f, { 1, 2, 3 });

	// Bo runs the wolf, not the guard: his answers for Ada's guard, to Cy, are dropped (said once); his wolf's goes.
	const Protocol::NpcHitAnswer forged{ GUARD, 3, 4, Verdict::kApplied, 1.0f };
	const Protocol::NpcHitAnswer wolf{ WOLF, 3, 5, Verdict::kApplied, 0.5f };
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcHitAnswers{ .answers = { forged, wolf, { GUARD, 3, 6, Verdict::kDead, 0.0f } } }));
	REQUIRE(f.fake->Settle());
	const auto toCy = SentOf<Protocol::NpcHitAnswers>(f, 3, MT::kNpcHitAnswers, Protocol::DecodeNpcHitAnswers);
	REQUIRE(toCy.size() == 1u);
	CHECK(toCy[0].first.answers == std::vector<Protocol::NpcHitAnswer>({ wolf }));
	CHECK(f.LoggedSoon("server: player 2 answered 2 hit(s) on NPCs it does not run: dropped (said once)"));
	CHECK(f.fake->Take(1).empty());

	// An answer for an NPC nobody runs goes nowhere either.
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcHitAnswers{ .answers = { { ATRONACH_OF_1, 3, 7, Verdict::kApplied, 0.2f } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(3).empty());

	// Ada lets go of her guard and Bo's game takes it: Ada's answer to a hit sent to her before the hand-over still goes.
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kRelease } })));
	f.fake->Deliver(2, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	Forget(f, { 1, 2, 3 });
	const Protocol::NpcHitAnswer late{ GUARD, 3, 8, Verdict::kApplied, 0.6f };
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcHitAnswers{ .answers = { late } }));
	REQUIRE(f.fake->Settle());
	const auto lateToCy = SentOf<Protocol::NpcHitAnswers>(f, 3, MT::kNpcHitAnswers, Protocol::DecodeNpcHitAnswers);
	REQUIRE(lateToCy.size() == 1u);
	CHECK(lateToCy[0].first.answers == std::vector<Protocol::NpcHitAnswer>({ late }));
}

TEST("npc combat server: a hit that can go nowhere is answered by the server: nobody runs it, the hitter does, it is dead, past the budget")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	f.fake->Deliver(2, Protocol::Encode(Claims({ { WOLF, Why::kHave } })));
	Forget(f, { 1, 2 });

	// Ada hits an NPC nobody runs and her own guard.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcHits{ .hits = { { ATRONACH_OF_1, 1, 0.1f, 0 }, { GUARD, 2, 0.1f, 0 } } }));
	REQUIRE(f.fake->Settle());
	const auto toAda = SentOf<Protocol::NpcHitAnswers>(f, 1, MT::kNpcHitAnswers, Protocol::DecodeNpcHitAnswers);
	REQUIRE(toAda.size() == 1u);
	CHECK(toAda[0].first.answers ==
		  std::vector<Protocol::NpcHitAnswer>({ { ATRONACH_OF_1, 1, 1, Verdict::kNobody, 0.0f }, { GUARD, 1, 2, Verdict::kYours, 0.0f } }));
	CHECK(f.fake->Take(2).empty());

	// Ada says her guard died: Bo's hit on it is answered dead, and goes nowhere.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { GUARD, 2, 0 } } }));
	Forget(f, { 1, 2 });
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcHits{ .hits = { { GUARD, 3, 0.1f, 0 } } }));
	REQUIRE(f.fake->Settle());
	const auto dead = SentOf<Protocol::NpcHitAnswers>(f, 2, MT::kNpcHitAnswers, Protocol::DecodeNpcHitAnswers);
	REQUIRE(dead.size() == 1u);
	CHECK(dead[0].first.answers == std::vector<Protocol::NpcHitAnswer>({ { GUARD, 2, 3, Verdict::kDead, 0.0f } }));
	CHECK(f.fake->Take(1).empty());

	// A flurry on Bo's wolf past Ada's budget: what is past it is answered busy, never dropped.
	for (std::uint32_t round = 0; round < 2; ++round) {
		Protocol::NpcHits many;
		for (std::uint32_t i = 0; i < Protocol::MAX_NPC_HITS; ++i) {
			many.hits.push_back({ WOLF, 100 + round * 100 + i, 0.01f, 0 });
		}
		f.fake->Deliver(1, Protocol::Encode(many));
	}
	REQUIRE(f.fake->Settle());
	std::size_t forwarded = 0;
	for (const auto& sent : SentOf<Protocol::NpcHits>(f, 2, MT::kNpcHits, Protocol::DecodeNpcHits)) {
		CHECK(sent.first.hitter == 1u);
		forwarded += sent.first.hits.size();
	}
	std::size_t busy = 0;
	for (const auto& sent : SentOf<Protocol::NpcHitAnswers>(f, 1, MT::kNpcHitAnswers, Protocol::DecodeNpcHitAnswers)) {
		busy += static_cast<std::size_t>(std::ranges::count_if(sent.first.answers, [](const Protocol::NpcHitAnswer& a_a) { return a_a.verdict == Verdict::kBusy; }));
	}
	CHECK(forwarded >= Protocol::MAX_NPC_HITS);
	CHECK(busy >= Protocol::MAX_NPC_HITS / 2);
	CHECK(forwarded + busy == 2 * Protocol::MAX_NPC_HITS);
}

TEST("npc combat server: only a runner's word of health and deaths is passed on, a death once; a joiner hears both")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave }, { WOLF, Why::kHave } })));
	Forget(f, { 1, 2 });

	// Bo's word on Ada's NPCs is nobody's.
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcHealths{ .npcs = { { GUARD, 0.5f } } }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { GUARD, 2, 0 } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(2).empty());

	// Ada's: to Bo, named as hers; the one she does not run is left out.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcHealths{ .runner = 77, .npcs = { { GUARD, 0.5f }, { WOLF, 1.0f }, { ATRONACH_OF_1, 0.3f } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	const auto healths = SentOf<Protocol::NpcHealths>(f, 2, MT::kNpcHealths, Protocol::DecodeNpcHealths);
	REQUIRE(healths.size() == 1u);
	CHECK(healths[0].second);
	CHECK(healths[0].first.runner == 1u);
	CHECK(healths[0].first.npcs == std::vector<Protocol::NpcHealth>({ { GUARD, 0.5f }, { WOLF, 1.0f } }));

	const Protocol::NpcDeath wolf{ WOLF, 2, Protocol::kDeathKillMove };
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { wolf } }));
	REQUIRE(f.fake->Settle());
	const auto deaths = SentOf<Protocol::NpcDeaths>(f, 2, MT::kNpcDeaths, Protocol::DecodeNpcDeaths);
	REQUIRE(deaths.size() == 1u);
	CHECK(deaths[0].first.runner == 1u);
	CHECK(!deaths[0].first.full);
	CHECK(deaths[0].first.deaths == std::vector<Protocol::NpcDeath>({ wolf }));
	// Said again, or a full list from a game: dropped.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { wolf } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .full = true, .deaths = { { GUARD, 0, 0 } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(2).empty());

	// Cy joins: the guard's health and the wolf's death.
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	std::optional<Protocol::NpcHealths> joinHealths;
	std::optional<Protocol::NpcDeaths>  joinDeaths;
	for (const auto& packet : f.fake->TakeSent(3)) {
		if (Protocol::PeekType(packet.data) == MT::kNpcHealths) {
			joinHealths = Protocol::DecodeNpcHealths(packet.data);
		} else if (Protocol::PeekType(packet.data) == MT::kNpcDeaths) {
			joinDeaths = Protocol::DecodeNpcDeaths(packet.data);
		}
	}
	REQUIRE(joinHealths);
	CHECK(joinHealths->npcs == std::vector<Protocol::NpcHealth>({ { GUARD, 0.5f } }));
	REQUIRE(joinDeaths);
	CHECK(joinDeaths->full);
	CHECK(joinDeaths->deaths == std::vector<Protocol::NpcDeath>({ wolf }));
	Forget(f, { 1, 2, 3 });

	// Ada says the wolf lives (raised): everyone hears it, and the session has it dead no more.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcHealths{ .npcs = { { WOLF, 0.2f } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.LoggedSoon("server: player 1 says 1 NPC(s) the session had dead live again"));
	for (const PeerId peer : { 2u, 3u }) {
		const auto told = SentOf<Protocol::NpcHealths>(f, peer, MT::kNpcHealths, Protocol::DecodeNpcHealths);
		REQUIRE(told.size() == 1u);
		CHECK(told[0].first.npcs == std::vector<Protocol::NpcHealth>({ { WOLF, 0.2f } }));
	}

	// Ada leaves: her NPCs' health goes with them. Di, joining after, hears no health and no death.
	f.fake->Drop(1);
	Forget(f, { 2, 3 });
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	for (const auto& packet : f.fake->TakeSent(4)) {
		CHECK(Protocol::PeekType(packet.data) != MT::kNpcHealths);
		CHECK(Protocol::PeekType(packet.data) != MT::kNpcDeaths);
	}
}

TEST("npc combat server: a death from the game that let go of its NPC a moment ago reaches every game, that one too; the next runner's word of it alive then is dropped")
{
	Fixture f;
	AllIn(f, 2);
	// Ada ran the guard and let it go; Bo's game has it now. Ada's game says it died there before it heard.
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kRelease } })));
	f.fake->Deliver(2, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	Forget(f, { 1, 2 });
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { GUARD, 1, 0 } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.LoggedSoon("server: player 1 says 1 NPC(s) it ran a moment ago died there: everyone is told"));
	for (const PeerId peer : { 1u, 2u }) {
		const auto told = SentOf<Protocol::NpcDeaths>(f, peer, MT::kNpcDeaths, Protocol::DecodeNpcDeaths);
		REQUIRE(told.size() == 1u);
		CHECK(told[0].second);
		CHECK(told[0].first.runner == 0u);
		CHECK(!told[0].first.full);
		CHECK(told[0].first.deaths == std::vector<Protocol::NpcDeath>({ { GUARD, 1, 0 } }));
	}

	// Bo's game said it alive before it heard: nobody hears that. Its own death of it, after, is known: nobody hears it again.
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcHealths{ .npcs = { { GUARD, 0.9f } } }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { GUARD, 0, 0 } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());

	// A game that never ran an NPC is refused as ever.
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { WOLF, 1, 0 } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(2).empty());
}

TEST("npc combat rules: the session's dead that live here are killed, a kill that did not take tried again then given up once, and one that rises here killed again")
{
	using CopyHealth::DeadDo;
	CopyHealth::DeadHere dead;
	const auto           t = Steady::now();

	// Loaded alive: killed at once, not again before KILL_AGAIN, then again while it lives.
	CHECK(dead.Look(1, true, t) == DeadDo::kKill);
	CHECK(dead.Tries(1) == 1);
	CHECK(dead.Look(1, true, t + 100ms) == DeadDo::kNothing);
	CHECK(dead.Look(1, true, t + CopyHealth::KILL_AGAIN) == DeadDo::kKill);
	CHECK(dead.Tries(1) == 2);

	// It died: nothing more; left dead it is left alone.
	CHECK(dead.Look(1, false, t + 3s) == DeadDo::kNothing);
	CHECK(dead.Look(1, false, t + 10s) == DeadDo::kNothing);
	CHECK(dead.Tries(1) == 0);

	// It rises here (this game's respawn, a raise here alone): killed again at once, counted.
	CHECK(dead.Look(1, true, t + 20s) == DeadDo::kKill);
	CHECK(dead.risen == 1u);

	// One that never dies here: KILL_TRIES kills, then given up once, then nothing.
	auto at = t;
	int  kills = 0;
	for (int i = 0; i < 200; ++i, at += 500ms) {
		switch (dead.Look(2, true, at)) {
		case DeadDo::kKill:
			++kills;
			break;
		case DeadDo::kGiveUp:
			CHECK(kills == CopyHealth::KILL_TRIES);
			break;
		case DeadDo::kNothing:
			break;
		}
	}
	CHECK(kills == CopyHealth::KILL_TRIES);
	CHECK(dead.givenUp == 1u);

	// Given up, it still gets another round if it dies and rises again.
	CHECK(dead.Look(2, false, at) == DeadDo::kNothing);
	CHECK(dead.Look(2, true, at + 1s) == DeadDo::kKill);
	CHECK(dead.risen == 2u);

	// Seen dead first (a body as it loads): nothing to do; forgotten, a later rise is a first load again.
	CHECK(dead.Look(3, false, t) == DeadDo::kNothing);
	dead.Forget(3);
	CHECK(dead.Look(3, true, t + 1s) == DeadDo::kKill);
	CHECK(dead.risen == 2u);
	dead.Clear();
	CHECK(dead.Size() == 0u);
}

TEST("npc combat rules: a new spawn of ours under a dead one's form id lives, the old one's end said before or after it is born, or a late word of its death")
{
	using CopyHealth::DeadLooks;
	using CopyHealth::LookOfDead;
	using CopyHealth::SessionDead;
	const auto     t = Steady::now();
	constexpr auto US = 1u;  // ATRONACH_OF_1's game, not the host's
	const auto     died = Protocol::NpcDeath{ .key = ATRONACH_OF_1, .killer = 1 };
	// Our spawn died here, was said dead, and lay here as a body.
	const auto oneDied = [&] {
		SessionDead dead;
		dead.dead[ATRONACH_OF_1] = died;
		dead.ours.insert(ATRONACH_OF_1);
		CHECK(dead.here.Look(ATRONACH_OF_1.id, false, t) == CopyHealth::DeadDo::kNothing);
		return dead;
	};
	const auto newBorn = LookOfDead(false, false, false, false, false);
	CHECK(newBorn == DeadLooks::kRisen);

	// Its end was seen first: nothing of its death is left for the next one.
	auto dead = oneDied();
	dead.Ended(ATRONACH_OF_1);
	CHECK(dead.dead.empty());
	CHECK(dead.ours.empty());
	CHECK(dead.here.Size() == 0u);
	CHECK(!dead.Kills(ATRONACH_OF_1, newBorn, false));

	// The new one is seen before the old one's end, or its end is never seen (a body left behind, deleted unloaded).
	dead = oneDied();
	CHECK(dead.Born(ATRONACH_OF_1, newBorn, US));
	CHECK(!dead.Kills(ATRONACH_OF_1, newBorn, false));
	CHECK(dead.here.Size() == 0u);
	CHECK(!dead.Born(ATRONACH_OF_1, newBorn, US));  // once

	// Seen first as this game runs it, the old one's death said by it: the same.
	dead = oneDied();
	CHECK(dead.Born(ATRONACH_OF_1, LookOfDead(false, false, true, true, false), US));
	CHECK(dead.dead.empty());

	// A late word of the old one's death (the server's, to everyone) comes after the new one was born: not its own.
	dead = oneDied();
	dead.Ended(ATRONACH_OF_1);
	CHECK(!dead.Word(died, US));
	CHECK(!dead.Kills(ATRONACH_OF_1, newBorn, false));
	CHECK(dead.dead.empty());

	// The new one dies in its turn: dead as any.
	dead.dead[ATRONACH_OF_1] = died;
	dead.ours.insert(ATRONACH_OF_1);
	CHECK(!dead.Born(ATRONACH_OF_1, DeadLooks::kBody, US));
	CHECK(dead.dead.contains(ATRONACH_OF_1));
}

TEST("npc combat rules: what really is dead stays dead: a body of our spawn through a load, a load-order NPC and a friend's spawn alive here killed, after a load and a rejoin too")
{
	using CopyHealth::DeadDo;
	using CopyHealth::DeadLooks;
	using CopyHealth::SessionDead;
	const auto     t = Steady::now();
	constexpr auto US = 1u;
	SessionDead    dead;

	// Our spawn's body, looked at again as the world loads: its death is kept, never taken for a new one.
	dead.dead[ATRONACH_OF_1] = { .key = ATRONACH_OF_1, .killer = 1 };
	dead.ours.insert(ATRONACH_OF_1);
	dead.here.Clear();
	CHECK(!dead.Born(ATRONACH_OF_1, DeadLooks::kBody, US));
	CHECK(dead.dead.contains(ATRONACH_OF_1));
	CHECK(dead.here.Look(ATRONACH_OF_1.id, false, t) == DeadDo::kNothing);

	// A load-order NPC this game said dead, alive in the older save it loads: killed, not taken for a new one; the host's
	// game keeps its own save's word, as ever.
	dead.dead[GUARD] = { .key = GUARD, .killer = 1 };
	dead.ours.insert(GUARD);
	CHECK(!dead.Born(GUARD, DeadLooks::kRisen, US));
	CHECK(dead.Kills(GUARD, DeadLooks::kRisen, false));
	CHECK(!dead.Kills(GUARD, DeadLooks::kRisen, true));
	CHECK(dead.here.Look(GUARD.id, true, t) == DeadDo::kKill);
	CHECK(!dead.Kills(GUARD, DeadLooks::kSessionsRaise, false));

	// A rejoin: everything is forgotten and the server's list says it all again.
	dead.Clear();
	CHECK(dead.dead.empty() && dead.ours.empty() && dead.here.Size() == 0u);
	CHECK(dead.Word({ .key = GUARD, .killer = 1 }, US));
	CHECK(dead.Kills(GUARD, DeadLooks::kRisen, false));
	CHECK(dead.Kills(GUARD, DeadLooks::kRisen, true));  // not this game's own word now

	// Another player's spawn's death is news here, and no life here is a new one of ours.
	constexpr Protocol::NpcKey THEIRS{ ATRONACH_OF_1.id, 2 };
	CHECK(dead.Word({ .key = THEIRS, .killer = 1 }, US));
	CHECK(!dead.Born(THEIRS, DeadLooks::kRisen, US));
	CHECK(dead.dead.contains(THEIRS));
}

TEST("npc combat rules: a runner's raise of one it saw die is the session's, and a spell's thrall or zombie stays a body; any other rise is killed")
{
	using CopyHealth::DeadLooks;
	using CopyHealth::LookOfDead;
	// Dead here: a body, whoever runs it.
	CHECK(LookOfDead(true, false, false, false, false) == DeadLooks::kBody);
	CHECK(LookOfDead(true, false, true, true, false) == DeadLooks::kBody);
	// Up as a thrall or a zombie (life state kReanimate), whatever the engine's dead flag says: still a body, in the
	// runner's game too, so a player's Raise Zombie or Dead Thrall on a co-op kill is never killed again.
	CHECK(LookOfDead(false, true, false, false, false) == DeadLooks::kBody);
	CHECK(LookOfDead(false, true, true, true, false) == DeadLooks::kBody);
	CHECK(LookOfDead(true, true, true, false, false) == DeadLooks::kBody);
	// Alive in the game that runs it, which saw it die while it ran it (a quest's Resurrect, the console): the session's
	// raise, said next, never killed.
	CHECK(LookOfDead(false, false, true, true, false) == DeadLooks::kSessionsRaise);
	// Alive by no raise seen here: a respawn (its cell reset across an unload), in a game that does not run it, in a runner
	// that took it over after its death was said (a hand-over on its way), or in one that loaded it alive from its save.
	CHECK(LookOfDead(false, false, false, true, false) == DeadLooks::kRisen);
	CHECK(LookOfDead(false, false, false, false, false) == DeadLooks::kRisen);
	CHECK(LookOfDead(false, false, true, false, false) == DeadLooks::kRisen);
	// A deliberate raise seen here (Raises: the engine's resurrect, or a body that rose while loaded) is the session's in
	// any game: the console's resurrect in a game that does not run it (a friend's kill), a quest's Resurrect in the runner
	// after the body unloaded and loaded again (it no longer saw it die), or in a game that never ran it.
	CHECK(LookOfDead(false, false, false, false, true) == DeadLooks::kSessionsRaise);
	CHECK(LookOfDead(false, false, true, false, true) == DeadLooks::kSessionsRaise);
	CHECK(LookOfDead(false, false, false, true, true) == DeadLooks::kSessionsRaise);
	// Still a body, raise or not: a thrall's.
	CHECK(LookOfDead(false, true, false, false, true) == DeadLooks::kBody);
}

TEST("npc combat rules: a body that rises while loaded, or that the engine's resurrect raised, was raised on purpose; one back after an unload respawned")
{
	using CopyHealth::Raises;
	const Steady::time_point t0{ 100s };
	// The console's resurrect on a body seen dead here: raised (once).
	Raises r;
	CHECK(!r.Look(1, true, false, t0));
	CHECK(!r.Look(1, true, false, t0 + 250ms));
	CHECK(r.Look(1, false, false, t0 + 500ms));
	CHECK(!r.Look(1, false, false, t0 + 750ms));
	// A respawn: seen dead, unloaded (its cell reset while nobody was there), back alive: no raise.
	CHECK(!r.Look(2, true, false, t0));
	r.Unloaded(2);
	CHECK(!r.Look(2, false, false, t0 + 1h));
	// Loaded alive, never seen dead here: no raise.
	CHECK(!r.Look(3, false, false, t0));
	// A quest's Resurrect as its cell loads, before any scan saw the body dead: the engine's resurrect says so.
	r.Hooked(4, t0);
	CHECK(r.Look(4, false, false, t0 + 250ms));
	// A hooked raise seen too late is not one (another actor of that id later, a respawn), and is forgotten.
	r.Hooked(5, t0);
	CHECK(!r.Look(5, false, false, t0 + Raises::RAISE_FRESH));
	r.Hooked(6, t0);
	r.Forget(t0 + Raises::RAISE_FRESH);
	CHECK(!r.Look(6, false, false, t0 + Raises::RAISE_FRESH));
	// A thrall or a zombie (a spell's) is still a body: never a raise, and the body it falls back to is not one either.
	CHECK(!r.Look(7, true, false, t0));
	CHECK(!r.Look(7, false, true, t0 + 1s));
	CHECK(!r.Look(7, true, false, t0 + 60s));
	r.Hooked(8, t0);
	CHECK(!r.Look(8, false, true, t0 + 1s));
	CHECK(!r.Look(8, false, false, t0 + 2s));
	// Bodies seen dead are kept until they unload; a load clears all.
	CHECK(r.Size() == 1u);  // 7, lying dead
	r.Clear();
	CHECK(r.Size() == 0u);
}

TEST("copy health: the session's raise raises a body here, in the host's game too, where its save's death would be killed in its runner's game")
{
	Run h;
	h.copy.Word(0.8f);
	h.copy.SessionRaised();
	CHECK(h.copy.SeenAlive());
	// What NpcSync passes: a_mayRevive = SeenAlive() || not the host's.
	CHECK(h.Look({ .share = 0.0f, .dead = true }, std::nullopt, h.copy.SeenAlive(), true).what == Do::kNothing);
	CHECK(h.counts.saveKills == 0u);
	h.t += CopyHealth::REVIVE_AFTER;
	const auto up = h.Look({ .share = 0.0f, .dead = true }, std::nullopt, h.copy.SeenAlive(), true);
	CHECK(up.what == Do::kRevive);
	CHECK(Near(up.share, 0.8f));
}

TEST("copy health: a kill no blow explains on an essential NPC: owed nothing here; the runner kills it only for a KillEssential, else refuses")
{
	// Essential here: the engine's refusal (the console's kill, a quest's Kill() on an essential quest giver): nothing owed.
	CHECK(!CopyHealth::OwesScriptKill(true));
	CHECK(CopyHealth::OwesScriptKill(false));
	// The runner: not essential there, it dies (Kill or KillEssential alike); essential there, only of a KillEssential.
	using SK = CopyHealth::ScriptKill;
	CHECK(CopyHealth::OnScriptKill(false, false) == SK::kKill);
	CHECK(CopyHealth::OnScriptKill(false, true) == SK::kKill);
	CHECK(CopyHealth::OnScriptKill(true, true) == SK::kKillEssential);
	CHECK(CopyHealth::OnScriptKill(true, false) == SK::kRefuse);
	// A sure one still leaves alive an NPC a running quest here holds, and one whose record protects others too.
	using LK = CopyHealth::LiftedKill;
	CHECK(CopyHealth::OnLiftedKill(true, true, false) == LK::kKill);
	CHECK(CopyHealth::OnLiftedKill(false, false, false) == LK::kKill);
	CHECK(CopyHealth::OnLiftedKill(true, false, false) == LK::kSharedRecord);
	CHECK(CopyHealth::OnLiftedKill(false, true, true) == LK::kQuestHolds);
	CHECK(CopyHealth::OnLiftedKill(true, true, true) == LK::kQuestHolds);
	CHECK(CopyHealth::OnLiftedKill(true, false, true) == LK::kQuestHolds);
}

TEST("copy health: one only a player may kill dies by a friend's stand-in as the session has it; an essential one's tries stay as they were")
{
	using SK = CopyHealth::SaidKill;
	CHECK(CopyHealth::OnSaidKill(false, true, false) == SK::kUnprotected);  // by a stand-in, an NPC or nobody
	CHECK(CopyHealth::OnSaidKill(false, true, true) == SK::kPlain);         // our own player: the engine lets it
	CHECK(CopyHealth::OnSaidKill(false, false, false) == SK::kPlain);
	CHECK(CopyHealth::OnSaidKill(true, true, false) == SK::kPlain);
	CHECK(CopyHealth::OnSaidKill(true, false, false) == SK::kPlain);
}

TEST("copy health: a kill goes past an alias's protection, never past a hold on the death nor on a child")
{
	constexpr std::uint8_t engines = 0;
	for (const bool blow : { true, false }) {
		CHECK(CopyHealth::KillsPastAlias(false, blow, 0, engines, false));
		CHECK(CopyHealth::KillsPastAlias(false, blow, 0, CopyHealth::SCRIPTS_HOLD, false));  // whose it was stays written, the hold is over
		CHECK(!CopyHealth::KillsPastAlias(true, blow, 0, engines, false));                    // dead already
		CHECK(!CopyHealth::KillsPastAlias(false, blow, 2, CopyHealth::SCRIPTS_HOLD, false));
		CHECK(!CopyHealth::KillsPastAlias(false, blow, 0, engines, true));
	}
	CHECK(!CopyHealth::KillsPastAlias(false, true, 2, engines, false));  // a dragon hit in the air comes down first
	CHECK(CopyHealth::KillsPastAlias(false, false, 2, engines, false));  // the session has it dead: now
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSyncKills.cpp"));
	const auto said = code.find("void KillAsSaid(");
	REQUIRE(said != std::string::npos);
	const auto asked = code.find("const bool again = CopyHealth::KillsPastAlias(a_actor->IsDead(), a_blow, hold.waiting, hold.whose, a_actor->IsChild());", said);
	const auto killed = code.find("if (again) {\n\t\t\t\t\ta_actor->KillImmediate();", said);
	CHECK(asked != std::string::npos);
	CHECK(killed != std::string::npos);
	CHECK(asked < killed);
	const auto first = code.find("KillImmediate();", said);
	CHECK(first != std::string::npos);
	CHECK(code.find("KillImmediate();", first + 1) == std::string::npos);
	const auto health = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSyncHealth.cpp"));
	const auto plays = health.find("bool MoveStillPlays(");
	REQUIRE(plays != std::string::npos);
	const auto move = health.find("if (!Pairs::KillForMove(actor.get(), by) && kill.by != 0 && !EssentialNow(actor.get())) {", plays);
	const auto then = health.find("KillAsSaid(actor.get(), by);", plays);
	CHECK(then < health.find("\n\t\t}\n", plays));  // in this function, not a later one's
	CHECK(move != std::string::npos);
	CHECK(then != std::string::npos);
	CHECK(move < then);
}

TEST("copy health: only a script's run that took an NPC's protection off and then killed it is an essential one's kill")
{
	using CopyHealth::ScriptLifts;
	constexpr std::uint32_t  NPC = 0x1A677, BASE = 0x13BBD, OTHER = 0x1A68F, RUN = 41, ANOTHER = 42;
	const std::array         ids{ NPC, BASE };
	const Steady::time_point t0{ 100s };
	// The game's KillEssential, and a quest's by hand: the flag off the base record, or the alias that holds the actor
	// cleared, then the kill, in one run; however long the script waits between.
	for (const auto id : { NPC, BASE }) {
		ScriptLifts lifts;
		lifts.Lifted(RUN, id);
		CHECK(lifts.Kill(RUN, NPC, ids, t0 + 1h));
		CHECK(!lifts.Take(OTHER, t0 + 1h));
		CHECK(lifts.Take(NPC, t0 + 1h + 16ms));   // the engine comes to it
		CHECK(!lifts.Take(NPC, t0 + 1h + 32ms));  // one kill
	}
	// A plain Kill the very same moment, from another script's run: not one, whatever was lifted.
	ScriptLifts lifts;
	lifts.Lifted(RUN, NPC);
	lifts.Lifted(RUN, BASE);
	CHECK(!lifts.Kill(ANOTHER, NPC, ids, t0));
	CHECK(!lifts.Take(NPC, t0));
	// The same run kills somebody else, whose protection it never touched.
	CHECK(!lifts.Kill(RUN, OTHER, std::array{ OTHER, 0x1A68Eu }, t0));
	CHECK(!lifts.Take(OTHER, t0));
	// A friend's blow or the console's kill asks nothing of a script: nothing to take.
	CHECK(!lifts.Take(NPC, t0));
	// A kill the engine never came to says nothing of a later one; another world knows none.
	CHECK(lifts.Kill(RUN, NPC, ids, t0));
	CHECK(!lifts.Take(NPC, t0 + ScriptLifts::KILL_FRESH + 1ms));
	CHECK(lifts.Kill(RUN, NPC, ids, t0));
	lifts.Clear();
	CHECK(!lifts.Take(NPC, t0));
	CHECK(!lifts.Kill(RUN, NPC, ids, t0));
}

TEST("copy health: an essential one's kill goes with kHitLifted, a plain one never, and an older game's guess kills nobody essential")
{
	using Held = CopyHealth::HeldKills;
	const Steady::time_point t0{ 100s };
	Held held;
	REQUIRE(held.Script(0x2345, false, false));
	CHECK(!held.Look(0x2345, true, t0).essential);
	held.Sent(0x2345, 1, false);
	held.Answered(1, true);  // refused there: essential
	CHECK(!held.Look(0x2345, true, t0 + Held::SCRIPT_RESEND).script);
	// Its quest then takes the protection off and kills it: sent, though the plain one was answered.
	REQUIRE(held.Script(0x2345, false, true));
	const auto due = held.Look(0x2345, true, t0 + Held::SCRIPT_RESEND + 16ms);
	CHECK(due.script);
	CHECK(due.essential);
	held.Sent(0x2345, 3, true);
	CHECK(held.Look(0x2345, true, t0 + Held::SCRIPT_RESEND * 2 + 16ms).script);
	held.Answered(3, true);
	CHECK(!held.Look(0x2345, true, t0 + 1h).script);
	REQUIRE(held.Script(0x2345, false, true));  // killed so again: sent again
	CHECK(held.Look(0x2345, true, t0 + 2h).essential);
	// Our player's blow on one just lifted is a blow.
	held.Blow(0x3456, t0);
	const auto blow = held.Look(0x3456, true, t0);
	CHECK(blow.blow);
	CHECK(!blow.script);
	CHECK(!blow.essential);

	const auto sent = [](bool a_lifted) {
		Run         r;
		const float floor = 0.01f;
		r.Look({ .share = 1.0f, .floor = floor });
		r.copy.Word(1.0f);
		r.Look({ .share = 1.0f, .floor = floor });
		return r.Look({ .share = 1.0f, .floor = floor, .heldScript = true, .heldEssential = a_lifted }).hit.flags;
	};
	CHECK(sent(true) == Protocol::kHitLifted);
	CHECK(sent(false) == Protocol::kHitScript);
	const auto sure = [](std::uint8_t a_flags) { return (a_flags & Protocol::kHitLifted) == Protocol::kHitLifted; };
	CHECK(sure(Protocol::kHitLifted));
	CHECK(sure(Protocol::kHitLifted | Protocol::kHitKilling));                       // KillEssential(player)
	CHECK(!sure(Protocol::kHitScript | Protocol::kHitEssential));                    // 0.3.1 to 0.3.3
	CHECK(!sure(Protocol::kHitScript | Protocol::kHitEssential | Protocol::kHitKilling));
	CHECK(!sure(Protocol::kHitBash | Protocol::kHitKilling | Protocol::kHitPower));  // a blow
}

TEST("copy health: a refusal that crosses a take-over still ends a script's kill, and an older runner's answer, and a death in the wait")
{
	using Held = CopyHealth::HeldKills;
	const Steady::time_point t0{ 100s };
	const auto               onItsWay = [&](bool a_lifted) {
		Held held;
		CHECK(held.Script(0x1234, false, a_lifted));
		CHECK(held.Look(0x1234, true, t0).script);
		held.Sent(0x1234, 7, a_lifted);
		return held;
	};
	for (const bool lifted : { false, true }) {
		// This game takes the NPC over with the kill on its way: it waits. The refusal comes: the NPC lives, for good.
		auto held = onItsWay(lifted);
		CHECK(!held.Run(0x1234, false, t0 + 16ms));
		CHECK(!held.Run(0x1234, false, t0 + 1s));
		held.Answered(7, true);
		CHECK(!held.Run(0x1234, false, t0 + 1s));
		CHECK(!held.Run(0x1234, false, t0 + 1h));
		CHECK(!held.Owes(0x1234));
		// It lost the NPC before the kill reached it (not there, or ours now), or dealt it: put on here at once.
		held = onItsWay(lifted);
		CHECK(!held.Run(0x1234, false, t0 + 16ms));
		held.Answered(7, false);
		CHECK(held.Run(0x1234, false, t0 + 32ms) == std::optional<bool>{ false });
		// No answer: put on after the wait, counted from the take-over, not from the send.
		held = onItsWay(lifted);
		CHECK(!held.Run(0x1234, false, t0 + 10s));
		CHECK(!held.Run(0x1234, false, t0 + 10s + Held::ANSWER_WAIT - 1ms));
		CHECK(held.Run(0x1234, false, t0 + 10s + Held::ANSWER_WAIT) == std::optional<bool>{ false });
	}
	// Another hit's answer says nothing of it; a plain kill's refusal ends no essential one's.
	auto held = onItsWay(false);
	held.Answered(8, true);
	CHECK(held.Owes(0x1234));
	REQUIRE(held.Script(0x1234, false, true));
	held.Answered(7, true);
	CHECK(held.Run(0x1234, false, t0 + 16ms) == std::optional<bool>{ false });

	const auto answer = [](Verdict a_verdict, float a_share, std::uint8_t a_flags) {
		return Protocol::NpcHitAnswer{ .hitter = 1, .seq = 7, .verdict = a_verdict, .share = a_share, .flags = a_flags };
	};
	using CopyHealth::EndsKill;
	for (const bool weRun : { false, true }) {
		CHECK(EndsKill(answer(Verdict::kApplied, 1.0f, 0), weRun));
		CHECK(EndsKill(answer(Verdict::kApplied, 0.0f, 0), weRun));                                              // an older runner's refusal, its NPC down
		CHECK(EndsKill(answer(Verdict::kApplied, 0.5f, Protocol::kHitLifted), weRun));                           // dealt, and the engine let it live
		CHECK(EndsKill(answer(Verdict::kApplied, CopyHealth::LivingShare(0.0f), Protocol::kHitLifted), weRun));  // and it is down
		CHECK(!EndsKill(answer(Verdict::kNotHere, 0.0f, 0), weRun));
		CHECK(!EndsKill(answer(Verdict::kYours, 0.0f, 0), weRun));
	}
	// A runner of 0.3.1 to 0.3.3 with the NPC alive, essential: no health, the hit's flags. It is sent no more, and a take-over
	// later does not put it on. The same answer to a game that runs the NPC by now: it may have died there unsaid, so it is.
	const auto old = answer(Verdict::kApplied, 0.0f, Protocol::kHitLifted);
	CopyHealth::Counts counts;
	CopyHealth::Copy   copy;
	held = onItsWay(true);
	CopyHealth::TakeAnswer(held, &copy, old, false, counts);
	CHECK(!held.Look(0x1234, true, t0 + 1h).script);
	CHECK(!held.Run(0x1234, false, t0 + 1h));
	held = onItsWay(true);
	CopyHealth::TakeAnswer(held, nullptr, old, true, counts);
	CHECK(held.Run(0x1234, false, t0 + 16ms) == std::optional<bool>{ false });
	// The take-over erased the copy's book before the refusal came: heard all the same.
	held = onItsWay(true);
	CHECK(!held.Run(0x1234, false, t0 + 16ms));
	CopyHealth::TakeAnswer(held, nullptr, answer(Verdict::kApplied, 1.0f, 0), true, counts);
	CHECK(!held.Run(0x1234, false, t0 + 1h));
	// It dies here in the wait, and a quest raises it later: it lives.
	held = onItsWay(true);
	CHECK(!held.Run(0x1234, false, t0 + 16ms));
	CHECK(!held.Run(0x1234, true, t0 + 1s));
	CHECK(!held.Run(0x1234, false, t0 + 1h));
	CHECK(!held.Owes(0x1234));
}

TEST("copy health: a script that restrains a dying or dead NPC does not stand it up")
{
	using namespace CopyHealth;
	for (const std::uint32_t now : { LIFE_DYING, LIFE_DEAD }) {
		CHECK(StaysDead(now, LIFE_RESTRAINED));
		CHECK(StaysDead(now, LIFE_UNCONSCIOUS));
		CHECK(StaysDead(now, LIFE_DONT_MOVE));
		CHECK(!StaysDead(now, 0));          // raised
		CHECK(!StaysDead(now, 4));          // up as a thrall or a zombie
		CHECK(!StaysDead(now, LIFE_DEAD));  // dying ends in dead
	}
	// Every living state: the script has its way (restrained, bleeding out, down, let go again).
	for (const std::uint32_t now : { 0u, 3u, 4u, 5u, 6u, 7u, 8u, 9u }) {
		for (std::uint32_t wanted = 0; wanted <= 9; ++wanted) {
			CHECK(!StaysDead(now, wanted));
		}
	}
}

TEST("copy health: a kill owed in the world before a load is not made in the one loaded, and one owed after it is")
{
	using Held = CopyHealth::HeldKills;
	const Steady::time_point t0{ 100s };
	Held               held;
	CopyHealth::Raises raises;
	raises.Look(0x1234, true, false, t0);                 // a body seen there
	CHECK(!held.Look(0x2345, true, t0).script);     // one essential there
	REQUIRE(held.Script(0x1234, true, false));               // a quest's kill, not answered yet: owed for a take-over
	REQUIRE(held.Owes(0x1234));
	CopyHealth::WorldGone(raises, held);
	CHECK(!held.Look(0x1234, true, t0 + 1s).script);
	CHECK(!held.Run(0x1234, false, t0));                             // this game comes to run it: it lives
	CHECK(held.Size() == 0u);
	CHECK(!raises.Look(0x1234, false, false, t0 + 1s));   // alive in the loaded world: no raise
	// The loaded world's own: owed as ever, and the essential one of before is no reason for a KillEssential.
	REQUIRE(held.Script(0x2345, false, false));
	const auto due = held.Look(0x2345, true, t0 + 1s);
	CHECK(due.script);
	CHECK(!due.essential);
	CHECK(held.Run(0x2345, false, t0) == std::optional<bool>{ false });
}

TEST("copy health: a script's kill its runner answered is owed no more, not for a take-over either; resends are bounded")
{
	using Held = CopyHealth::HeldKills;
	const Steady::time_point t0{ 100s };
	// The copy: the answer to its script kill settles it (applied, alive: refused there, essential); a blow's answer does not.
	Run r;
	const float floor = 0.01f;
	r.Look({ .share = 1.0f, .floor = floor });
	r.copy.Word(1.0f);
	r.Look({ .share = 1.0f, .floor = floor });
	const auto kill = r.Look({ .share = 1.0f, .floor = floor, .heldScript = true });
	REQUIRE(kill.what == Do::kSend);
	r.copy.Answer(kill.hit.seq, Verdict::kApplied, 1.0f, r.counts);
	CHECK(r.Look({ .share = 1.0f, .floor = floor }).what == Do::kNothing);  // it stands where its runner's NPC stands
	r.t += 16ms;
	const auto again = r.Look({ .share = 1.0f, .floor = floor, .heldScript = true });
	REQUIRE(again.what == Do::kSend);
	// The book: a friend's game refuses the kill, as a quest there needs the NPC. It is due no more, however long, and when
	// this game comes to run the NPC it is not put on: it lives. For a plain kill and for an essential one's.
	Held held;
	for (const bool lifted : { false, true }) {
		REQUIRE(held.Script(0x1234, true, lifted));
		CHECK(held.Look(0x1234, true, t0).script);
		held.Sent(0x1234, 7, lifted);
		held.Answered(7, true);
		CHECK(!held.Look(0x1234, true, t0 + 1h).script);
		CHECK(!held.Owes(0x1234));
		CHECK(!held.Run(0x1234, false, t0));
	}
	// The quest asks again: sent again. Before its runner answers, this game comes to run the NPC: put on.
	REQUIRE(held.Script(0x1234, true, true));
	CHECK(held.Look(0x1234, true, t0 + 1h).essential);
	CHECK(held.Run(0x1234, false, t0) == std::optional<bool>{ true });
	// A blow of our player's held meanwhile is still theirs.
	REQUIRE(held.Script(0x1234, false, false));
	held.Blow(0x1234, t0);
	held.Sent(0x1234, 8, false);
	held.Answered(8, true);
	const auto blowOnly = held.Look(0x1234, true, t0);
	CHECK(blowOnly.blow);
	CHECK(!blowOnly.script);
	// Never answered (a runner that never has it loaded): sent SCRIPT_SENDS_MOST times, then no more; still owed.
	REQUIRE(held.Script(0x2345, false, false));
	int sends = 0;
	for (int i = 0; i < 3 * Held::SCRIPT_SENDS_MOST; ++i) {
		sends += held.Look(0x2345, true, t0 + i * Held::SCRIPT_RESEND).script ? 1 : 0;
	}
	CHECK(sends == Held::SCRIPT_SENDS_MOST);
	CHECK(held.Owes(0x2345));
	// A death of it said anywhere (Deaths, loaded here or not) ends it: raised later, it is never killed for it.
	held.Dead(0x2345);
	CHECK(!held.Run(0x2345, false, t0));
	// Too many owed: a new one is dropped, and says so.
	Held full;
	for (std::uint32_t i = 0; i < Held::MOST; ++i) {
		REQUIRE(full.Script(0x10000 + i, false, false));
	}
	CHECK(!full.Script(0x90000, false, false));
	CHECK(full.Script(0x10000, true, false));  // one owed already is no more
}

TEST("copy health: a spawn's owed kill goes with the spawn, not with its copy's id: to its next copy, and to none once it is gone")
{
	using Held = CopyHealth::HeldKills;
	const Steady::time_point t0{ 100s };
	const Held::Spawn        spawn{ 0xFF000D80u, 1u };
	Held                     held;
	// Its copy is taken away for a save and placed again under another id.
	held.Script(0xFF000AAA, true, false);
	held.Away(0xFF000AAA, spawn);
	CHECK(!held.Owes(0xFF000AAA));  // the id is free: whatever the engine gives it to owes nothing
	held.Back(0xFF000BBB, spawn);
	CHECK(held.Owes(0xFF000BBB));
	CHECK(held.Look(0xFF000BBB, true, t0).byUs);
	// Said gone while its copy is away: the next spawn under its key owes nothing.
	held.Away(0xFF000BBB, spawn);
	held.Ended(spawn);
	held.Back(0xFF000CCC, spawn);
	CHECK(!held.Owes(0xFF000CCC));
	// A copy placed under an id something is still held under starts owing nothing of it.
	held.Script(0xFF000DDD, false, false);
	held.Back(0xFF000DDD, spawn);
	CHECK(!held.Owes(0xFF000DDD));
	// Our player's blow is owed only a moment, by the copy it hit.
	held.Blow(0xFF000EEE, t0);
	held.Away(0xFF000EEE, spawn);
	held.Back(0xFF000FFF, spawn);
	CHECK(!held.Owes(0xFF000FFF));
	// A session's end or a load: nothing waits.
	held.Script(0xFF000AAA, false, false);
	held.Away(0xFF000AAA, spawn);
	held.Clear();
	held.Back(0xFF000BBB, spawn);
	CHECK(!held.Owes(0xFF000BBB));
}

TEST("copy health: a script's kill owed by an NPC of the load order goes from a copy placed for it to our own reference, and back")
{
	using Held = CopyHealth::HeldKills;
	constexpr std::uint32_t  OURS = 0x0001A693u, PLACED = 0xFF000812u, NEXT = 0xFF000813u;
	const Steady::time_point t0{ 100s };
	const Held::Spawn        npc{ OURS, 0u };
	// Placed, then ours is drawn: ours owes it, and is sent as such.
	Held held;
	held.Script(PLACED, true, true);
	REQUIRE(held.Look(PLACED, true, t0).script);
	held.Sent(PLACED, 7, true);
	held.Away(PLACED, npc);
	CHECK(!held.Owes(PLACED));
	REQUIRE(held.Owes(OURS));
	const auto due = held.Look(OURS, true, t0 + 3s);
	CHECK(due.script);
	CHECK(due.essential);
	CHECK(due.byUs);
	// Ours goes elsewhere and a copy is placed: the copy owes it, ours no more.
	held.Back(NEXT, npc);
	CHECK(!held.Owes(OURS));
	REQUIRE(held.Owes(NEXT));
	// The answer to the hit sent from the first copy still ends it.
	held.Answered(7, true);
	CHECK(!held.Owes(NEXT));

	// Placed, and this game comes to run it: put on our own at once.
	Held run;
	run.Script(PLACED, true, false);
	run.Away(PLACED, npc);
	CHECK(run.Run(OURS, false, t0) == std::optional{ true });
	// Said dead in between: owed by none.
	Held died;
	died.Script(PLACED, false, false);
	died.Away(PLACED, npc);
	died.Dead(OURS);
	died.Back(NEXT, npc);
	CHECK(!died.Owes(NEXT));
	// Our own shown again under its own id keeps what it owes; what an id was held for before is not the copy's.
	Held again;
	again.Script(OURS, false, false);
	again.Back(OURS, npc);
	CHECK(again.Owes(OURS));
	Held old;
	old.Script(NEXT, false, false);
	old.Back(NEXT, npc);
	CHECK(!old.Owes(NEXT));
	// Our player's blow is owed only by the actor it hit.
	Held blow;
	blow.Blow(PLACED, t0);
	blow.Away(PLACED, npc);
	CHECK(blow.Size() == 0u);
}

TEST("copy health: the answer to a spawn's script's kill ends it while its copy is away for a save too")
{
	using Held = CopyHealth::HeldKills;
	const Steady::time_point t0{ 100s };
	const Held::Spawn        spawn{ 0xFF000D80u, 1u };
	const auto               away = [&](Held& a_held, bool a_lifted) {
		a_held.Script(0xFF000AAA, false, a_lifted);
		REQUIRE(a_held.Look(0xFF000AAA, true, t0).script);
		a_held.Sent(0xFF000AAA, 7, false);
		a_held.Away(0xFF000AAA, spawn);
	};
	Held refused;
	away(refused, false);
	refused.Answered(7, true);
	refused.Back(0xFF000BBB, spawn);
	CHECK(!refused.Owes(0xFF000BBB));  // or it would be killed here by a kill its runner refused
	// Not ended by it (not loaded there), or an essential one's by a plain kill's answer: still owed by the next copy.
	Held notThere;
	away(notThere, false);
	notThere.Answered(7, false);
	notThere.Back(0xFF000BBB, spawn);
	CHECK(notThere.Owes(0xFF000BBB));
	Held essential;
	away(essential, true);
	essential.Answered(7, true);
	essential.Back(0xFF000BBB, spawn);
	CHECK(essential.Owes(0xFF000BBB));
}

// One kept from a friend is no copy we placed, so TakeAwaySpawn never sees it: the ways it leaves our world, in the source.
TEST("copy health: an NPC kept from a friend leaves nothing noted of its kills under its id as it is taken out")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSync.cpp"));
	const auto between = [](const std::string& a_code, std::string_view a_from, std::string_view a_to) {
		const auto from = a_code.find(a_from);
		REQUIRE(from != std::string::npos);
		const auto to = a_code.find(a_to, from);
		REQUIRE(to != std::string::npos);
		return a_code.substr(from, to - from);
	};
	const auto save = between(code, "void BeforeSave()", "\n\t}\n");  // (a session's end clears all of it)
	// Taken out for a save: what it owes is its next copy's, and is passed on before the copy forgets the id.
	const auto twin = between(save, "if (adopted.contains(copy.actorId)) {", "copy.actorId = 0;");
	CHECK(twin.contains("if (!copy.OldBody()) {"));
	CHECK(twin.contains("HeldAway(copy.actorId, key);"));
	CHECK(save.contains("AdoptedGoForSave();"));
	const auto made = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSyncMade.cpp"));
	const auto goes = between(made, "std::size_t AdoptedGoForSave()", "\n\t\t}\n");
	CHECK(between(goes, "for (const auto& [id, kept] : adopted) {", "adopted.clear();").contains("OurIdGone(id);"));
	// Left our loaded world.
	CHECK(between(made, "adopted.erase(adoptedIt);", "it = ourMade.erase(it);").contains("OurIdGone(it->first);"));
}

TEST("copy health: nothing noted of the kills of one that is gone is the next one's under its id")
{
	using namespace CopyHealth;
	const Steady::time_point      t0{ 100s };
	constexpr std::uint32_t       GONE = 0xFF000AAA;
	constexpr std::uint32_t       OTHER = 0xFF000BBB;
	constexpr std::uint32_t       STACK = 5;
	constexpr std::uint32_t       LATER = 6;
	HeldKills                     held;
	ScriptLifts                   lifts;
	NobodysKills                  nobodys;
	std::unordered_map<std::uint32_t, Clock::time_point> moves;
	for (const auto id : { GONE, OTHER }) {
		REQUIRE(held.Script(id, true, false));
		lifts.Lifted(STACK, id);
		lifts.Lifted(LATER, id);
		REQUIRE(lifts.Kill(STACK, id, std::span{ &id, 1 }, t0));
		nobodys.Add(id, t0);
		moves[id] = t0;
	}
	IdGone(GONE, held, lifts, nobodys, moves);
	CHECK(!held.Owes(GONE));
	CHECK(!lifts.Take(GONE, t0));  // an essential next one's plain kill would be sent as one that ended its protection
	CHECK(!lifts.Kill(LATER, GONE, std::span{ &GONE, 1 }, t0));
	CHECK(!nobodys.Take(GONE, t0));  // a friend's kill of the next one would be nobody's
	CHECK(!moves.contains(GONE));    // our NPC's kill move would be said to have killed the next one
	// Another's stay.
	CHECK(held.Owes(OTHER));
	CHECK(lifts.Take(OTHER, t0));
	CHECK(lifts.Kill(LATER, OTHER, std::span{ &OTHER, 1 }, t0));
	CHECK(nobodys.Take(OTHER, t0));
	CHECK(moves.contains(OTHER));
}

TEST("copy health: in the game, a death in the list of the session's dead a joiner gets is an old one")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto files = SourceTree::Code(*root, "src");
	const auto has = [&](std::string_view a_text) { return std::ranges::any_of(files, [&](const auto& a_file) { return a_file.second.contains(a_text); }); };
	CHECK(has("health[death.key].Died(a_msg.full);"));
}

// ---- a death is of one life (docs/DESIGN.md, "Shared enemy rolls") ---------------------------------------------------

TEST("npc fates: a levelled NPC its cell brought back is dead no more, and a late death of the life before does not kill it")
{
	NpcFates::Book book;
	const auto     t = Steady::now();
	CHECK(!book.NextLife(GUARD, 1));  // it lives: nothing to end
	CHECK(book.Died(1, 1, { GUARD, 1 }, t, 0) == NpcFates::Death::kNew);
	CHECK(!book.NextLife(GUARD, 0));  // said again of the life that ended
	CHECK(book.IsDead(GUARD));
	book.HandedOver(GUARD, 1, t);
	CHECK(book.NextLife(GUARD, 1));
	CHECK(!book.IsDead(GUARD));
	CHECK(book.Dead().empty());
	// The same death again, from who runs it now or ran it a moment ago.
	CHECK(book.Died(1, 1, { GUARD, 1 }, t, 1) == NpcFates::Death::kOld);
	CHECK(book.Died(2, 2, { GUARD, 2 }, t, 1) == NpcFates::Death::kOld);
	CHECK(!book.IsDead(GUARD));
	// Its own death is one like any other, and its next life ends that.
	CHECK(book.Died(2, 2, { .key = GUARD, .killer = 2, .life = 1 }, t, 1) == NpcFates::Death::kNew);
	CHECK(!book.NextLife(GUARD, 1));
	CHECK(book.NextLife(GUARD, 2));
}

TEST("npc combat rules: the session's dead lives again here with its cell's next life, whoever killed it; one of that life stays dead, whichever is heard first")
{
	using CopyHealth::DeadLooks;
	using CopyHealth::SessionDead;
	for (const bool weAreHost : { true, false }) {
		SessionDead dead;
		CHECK(dead.Word({ .key = GUARD, .killer = 0 }, 1));
		CHECK(dead.Kills(GUARD, DeadLooks::kRisen, weAreHost));
		CHECK(dead.NextLife(GUARD, 1));
		CHECK(!dead.Kills(GUARD, DeadLooks::kRisen, weAreHost));
		CHECK(!dead.NextLife(GUARD, 1));  // once
		CHECK(!dead.Word({ .key = GUARD, .killer = 0 }, 1, 1));  // the old death said late
		CHECK(dead.dead.empty());
		CHECK(dead.Word({ .key = GUARD, .killer = 2, .life = 1 }, 1, 1));
		CHECK(!dead.NextLife(GUARD, 1));
		CHECK(dead.Kills(GUARD, DeadLooks::kRisen, weAreHost));
	}
}

TEST("npc combat rules: nothing is said of the health of one that lives here and is to be killed for the session's death, or the server reads a raise")
{
	using CopyHealth::DeadLooks;
	// Its next life was refused after this game had come to run it: dead by the session's word until the next look kills it.
	CopyHealth::SessionDead dead;
	CHECK(dead.Word({ .key = GUARD, .killer = 2 }, 1));
	CHECK(dead.Kills(GUARD, DeadLooks::kRisen, false));
	CHECK(dead.Kills(GUARD, DeadLooks::kRisen, true));
	// The host's own kill, alive in the save it loaded, and one raised on purpose, forgotten as it rose: both are said.
	dead.ours.insert(GUARD);
	CHECK(!dead.Kills(GUARD, DeadLooks::kRisen, true));
	dead.Forget(GUARD);
	CHECK(!dead.Kills(GUARD, DeadLooks::kRisen, false));

	// So it is asked after a raise this game saw has ended the death, and before its health is said.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSyncHealth.cpp"));
	const auto fates = code.find("void SendFates(");
	REQUIRE(fates != std::string::npos);
	const auto raised = code.find("SharedRolls::Lives(key.id);", fates);
	const auto asked = code.find("if (theDead.Kills(key, CopyHealth::DeadLooks::kRisen, ourId == hostId)) {\n\t\t\t\t\tcontinue;", fates);
	const auto said = code.find("healths.npcs.push_back(", fates);
	REQUIRE(raised != std::string::npos);
	REQUIRE(asked != std::string::npos);
	REQUIRE(said != std::string::npos);
	CHECK(raised < asked);
	CHECK(asked < said);
}

TEST("npc death: a hold on a death is ended where a script began it, and no other")
{
	CHECK(CopyHealth::HeldByScript(1, 1));
	CHECK(CopyHealth::HeldByScript(3, 1));   // kills wait
	CHECK(!CopyHealth::HeldByScript(1, 0));  // the engine's own, for a kill move
	CHECK(!CopyHealth::HeldByScript(0, 1));  // nothing is held
}

TEST("npc combat rules: a stage's word that it raises one is kept, loaded or not, until they are next seen here; a death heard after it ends it")
{
	using CopyHealth::Raises;
	const auto        t = CopyHealth::Clock::time_point{} + 100s;
	constexpr auto    ID = 0x02007A31u;
	constexpr auto    QUEST = 0x0200C73Au;
	{
		Raises raises;  // raised out of sight, seen on his perch an hour later
		raises.Asked(ID, QUEST, true, t);
		raises.Unloaded(ID);
		raises.Forget(t + 1h);
		CHECK(!raises.Look(ID, false, false, t + 1h));  // the other signs say nothing
		const auto word = raises.Told(ID, false, false, true, t + 1h);
		REQUIRE(word);
		CHECK(word->quest == QUEST && word->friends);
		CHECK(!raises.Told(ID, false, false, true, t + 1h));  // once
		CHECK(!raises.Told(ID + 1, false, false, true, t + 1h));
	}
	{
		Raises raises;  // the look comes before the raise is done
		raises.Asked(ID, QUEST, false, t);
		CHECK(!raises.Told(ID, true, false, true, t + 1s));
		CHECK(raises.Told(ID, false, false, true, t + 2s));
	}
	{
		Raises raises;  // the raise did not take, or they died again: a later life is no raise
		raises.Asked(ID, QUEST, false, t);
		CHECK(!raises.Told(ID, true, false, true, t + Raises::RAISE_FRESH));
		CHECK(!raises.Told(ID, false, false, true, t + 1min));
	}
	{
		Raises raises;  // a spell has the body up
		raises.Asked(ID, QUEST, false, t);
		CHECK(!raises.Told(ID, false, true, true, t + 1min));
		CHECK(!raises.Told(ID, false, false, true, t + 2min));
	}
	{
		Raises raises;  // a real death after it
		raises.Asked(ID, QUEST, false, t);
		raises.Died(ID, t + 30s);
		CHECK(!raises.Told(ID, false, false, true, t + 1min));
		raises.Asked(ID, QUEST, false, t);
		raises.Clear();
		CHECK(!raises.Told(ID, false, false, true, t + 1min));
	}
}

TEST("npc combat rules: a stage heard just before the death it answers raises them, not loaded here")
{
	using CopyHealth::Raises;
	const auto t = CopyHealth::Clock::time_point{} + 100s;
	const auto lives = [&](std::chrono::milliseconds a_after) {  // the stage heard and made at t, the death heard a_after later
		Raises                  raises;
		CopyHealth::SessionDead dead;
		raises.Asked(GUARD.id, 0x000DA100, true, t, t);
		REQUIRE(dead.Word({ .key = GUARD, .killer = 2 }, 1, 0, t + a_after));
		raises.Died(GUARD.id, t + a_after);
		const auto word = raises.Told(GUARD.id, false, false, true, t + 1h);
		return CopyHealth::RaisedOnPurpose(raises.Look(GUARD.id, false, false, t + 1h), word ? std::optional{ dead.RaisedBy(GUARD, *word, true) } : std::nullopt, true);
	};
	CHECK(lives(250ms));
	CHECK(lives(3s));
	CHECK(!lives(4s));
	CHECK(!lives(1min));
}

TEST("npc combat rules: a stage heard just before the death it answers judges that death, made at once or late")
{
	using CopyHealth::Raises;
	const auto t = CopyHealth::Clock::time_point{} + 100s;
	const auto counts = [&](std::chrono::milliseconds a_after) {  // the stage heard at t, the death a_after later, made here at t + 2 min
		CopyHealth::SessionDead dead;
		REQUIRE(dead.Word({ .key = GUARD, .killer = 2 }, 1, 0, t + a_after));
		return dead.RaisedBy(GUARD, Raises::Word{ .quest = 0x000DA100, .friends = true, .at = t + 2min, .heard = t }, true);
	};
	CHECK(counts(-10s));
	CHECK(counts(250ms));
	CHECK(counts(3s));
	CHECK(!counts(4s));
	CHECK(!counts(1min));
}

TEST("npc combat rules: a stage's word stays with one who lives here while the death it answers may be on its way")
{
	using CopyHealth::Raises;
	const auto t = CopyHealth::Clock::time_point{} + 100s;
	Raises     raises;
	raises.Asked(GUARD.id, 0x000DA100, true, t, t);
	CHECK(!raises.Told(GUARD.id, false, false, false, t + 100ms));  // a look before the death is heard
	raises.Died(GUARD.id, t + 250ms);
	CHECK(raises.Told(GUARD.id, false, false, true, t + 300ms));
	raises.Asked(GUARD.id, 0x000DA100, true, t, t);  // no death came: it is over
	CHECK(raises.Told(GUARD.id, false, false, false, t + 4s));
	CHECK(!raises.Told(GUARD.id, false, false, true, t + 5s));
}

TEST("npc combat rules: a stage's word decides over the body seen to rise here")
{
	using CopyHealth::Raises;
	using CopyHealth::RaisedOnPurpose;
	const auto t = CopyHealth::Clock::time_point{} + 100s;
	// They lie dead in front of our player, who is in a talk; the stage heard at t is made after it and raises the body.
	const auto rises = [&](std::chrono::milliseconds a_after) {
		Raises                  raises;
		CopyHealth::SessionDead dead;
		REQUIRE(dead.Word({ .key = GUARD, .killer = 2 }, 1, 0, t + a_after));
		CHECK(!raises.Look(GUARD.id, true, false, t + 90s));
		raises.Asked(GUARD.id, 0x000DA100, true, t + 2min, t);
		raises.Hooked(GUARD.id, t + 2min);
		const bool seen = raises.Look(GUARD.id, false, false, t + 2min + 1s);
		CHECK(seen);
		const auto word = raises.Told(GUARD.id, false, false, true, t + 2min + 1s);
		REQUIRE(word);
		return RaisedOnPurpose(seen, dead.RaisedBy(GUARD, *word, true), true);
	};
	CHECK(rises(250ms));
	CHECK(!rises(1min));
	CHECK(RaisedOnPurpose(true, std::nullopt, true));  // no stage's: what was seen here tells
	CHECK(!RaisedOnPurpose(false, std::nullopt, true));
	CHECK(RaisedOnPurpose(false, true, true));

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSyncOurs.cpp"));
	CHECK(code.contains("raisedHere = CopyHealth::RaisedOnPurpose(raisedHere, counts, shared);"));
	CHECK(code.contains("raises.Told(npc.id, actor->IsDead(), reanimated, sessionDead.contains(key), a_now);"));
}

TEST("npc combat rules: a quest each player has alone raises one who lies here as ever, its stage's word or not")
{
	using CopyHealth::Raises;
	using CopyHealth::RaisedOnPurpose;
	const auto              t = CopyHealth::Clock::time_point{} + 100s;
	Raises                  raises;
	CopyHealth::SessionDead dead;
	REQUIRE(dead.Word({ .key = GUARD, .killer = 1 }, 1, 0, t));
	CHECK(!raises.Look(GUARD.id, true, false, t + 1s));
	raises.Asked(GUARD.id, 0x000DA100, false, t + 1min);
	const bool seen = raises.Look(GUARD.id, false, false, t + 1min + 1s);
	const auto word = raises.Told(GUARD.id, false, false, true, t + 1min + 1s);
	REQUIRE(seen && word);
	const bool counts = dead.RaisedBy(GUARD, *word, false);
	CHECK(!counts);
	CHECK(RaisedOnPurpose(seen, counts, false));  // seen to rise: everybody's raise, as before there was a word
	CHECK(!RaisedOnPurpose(false, counts, false));  // out of sight it is only theirs
	CHECK(!RaisedOnPurpose(false, true, false));
}

TEST("npc combat rules: a stage's raise ends the session's death; a friend's stage made here late does not undo a death heard after it")
{
	using CopyHealth::DeadLooks;
	using CopyHealth::Raises;
	using CopyHealth::SessionDead;
	const auto     t = CopyHealth::Clock::time_point{} + 100s;
	constexpr auto QUEST = 0x0200C73Au;
	// The note as it is seen alive here: a friend's stage heard at a_heard and made at a_made; ours as it runs.
	const auto word = [&](bool a_friends, CopyHealth::Clock::time_point a_heard, CopyHealth::Clock::time_point a_made) {
		Raises raises;
		raises.Asked(GUARD.id, QUEST, a_friends, a_made, a_heard);
		const auto told = raises.Told(GUARD.id, false, false, true, a_made + 1s);
		return told ? *told : Raises::Word{};
	};
	const auto friends = word(true, t, t + 2min);
	CHECK(friends.friends && friends.heard == t && friends.at == t + 2min);
	const auto ours = word(false, {}, t);
	CHECK(!ours.friends && ours.heard == t);

	SessionDead dead;
	CHECK(dead.Word({ .key = GUARD, .killer = 1 }, 1, 0, t - 10s));
	CHECK(dead.RaisedBy(GUARD, friends, true));
	CHECK(dead.RaisedBy(GUARD, ours, true));
	CHECK(!dead.RaisedBy(GUARD, ours, false));  // a quest each player has alone
	CHECK(dead.Kills(GUARD, DeadLooks::kRisen, false));  // everybody else the session has dead stays dead
	CHECK(dead.Word({ .key = GUARD, .killer = 1 }, 1, 0, t + 1min));  // the same death, said again
	CHECK(dead.RaisedBy(GUARD, friends, true));

	// The stage raises one who lives, our player is in a talk, the friend kills them, and only then is it made here.
	SessionDead boss;
	CHECK(boss.Word({ .key = GUARD, .killer = 2 }, 1, 0, t + 1min));
	CHECK(!boss.RaisedBy(GUARD, friends, true));
	CHECK(boss.RaisedBy(GUARD, ours, true));
	CHECK(boss.Kills(GUARD, DeadLooks::kRisen, false));
	// ... or this game does, which runs them.
	SessionDead own;
	own.Said({ .key = GUARD, .killer = 1 }, t + 1min);
	CHECK(own.dead.contains(GUARD) && own.ours.contains(GUARD));
	CHECK(!own.RaisedBy(GUARD, friends, true));

	// Had back by the session and dead anew since: the new death's time counts, and a stage heard after that one raises them.
	dead.Rose(GUARD);
	CHECK(!dead.dead.contains(GUARD) && !dead.ours.contains(GUARD) && dead.since.empty());
	CHECK(dead.Word({ .key = GUARD, .killer = 2 }, 1, 0, t + 1min));
	CHECK(!dead.RaisedBy(GUARD, friends, true));
	CHECK(dead.RaisedBy(GUARD, word(true, t + 2min, t + 3min), true));
	dead.Clear();
	CHECK(dead.since.empty());

	SessionDead next;  // a death of their cell's next life is another
	CHECK(next.Word({ .key = GUARD, .killer = 0 }, 1, 0, t - 10s));
	CHECK(next.Word({ .key = GUARD, .killer = 0, .life = 1 }, 1, 1, t + 1min));
	CHECK(!next.RaisedBy(GUARD, friends, true));

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSync.cpp"));
	const auto health = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSyncHealth.cpp"));
	CHECK(SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSyncOurs.cpp")).contains("theDead.RaisedBy(key, *word, shared)"));
	CHECK(health.contains("raises.Died(death.key.id, Clock::now());"));
	CHECK(health.contains("theDead.Rose(npc.key);"));
	CHECK(health.contains("theDead.Said(death, a_now);"));
	CHECK(health.contains("SharedRolls::SessionLife(death.key.id), Clock::now())"));
	CHECK(code.contains("raises.Asked(a_id, a_quest, a_friends, Clock::now(), a_heard);"));
	CHECK(SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Keeps.cpp")).contains("whose != KeepRules::Whose::kOurs, whose.heard);"));
	CHECK(SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp")).contains("step->want.nearAtStep, step->want.came);"));
}
