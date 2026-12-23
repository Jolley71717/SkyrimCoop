#include "Test.h"

#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/HealXpRules.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

// Restoration experience for healing a friend (docs/DESIGN.md, "Restoration experience for healing a friend"): what a heal
// restored as the friend's game sees it, what the healer's game pays for it, and the message between them.

namespace
{
	using namespace std::chrono_literals;
	using namespace HealXpRules;
	using MT = Protocol::MessageType;

	constexpr std::uint32_t HEAL_OTHER = 0x00012FD2;
	constexpr std::uint32_t HEALING_HANDS = 0x0004D3F2;
	constexpr std::int32_t  HEALTH = EffectRules::AV_HEALTH;
	constexpr std::int32_t  STAMINA = 26;
	constexpr std::int32_t  RESTORATION = 22;
	constexpr std::uint32_t RUN = 7;
	constexpr float         NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
	constexpr float         ENDLESS = std::numeric_limits<float>::infinity();

	const auto T0 = Clock::time_point{} + 100s;

	bool Near(double a_a, double a_b) { return std::fabs(a_a - a_b) < 1.0e-3; }

	constexpr Given::Key  KEY{ 0x1234, 0x5000 };
	constexpr Given::Key  OTHER_KEY{ 0x1234, 0x6000 };
	constexpr Given::Heal First(std::uint32_t a_seq) { return { .healer = 2, .run = RUN, .seq = a_seq }; }

	constexpr Worth ONCE{ .item = HEAL_OTHER, .skill = RESTORATION, .points = 80.0f };
	constexpr Worth HELD{ .item = HEALING_HANDS, .skill = RESTORATION, .points = 40.0f };

	// What Earned pays for an answer, in points; -1 for none.
	double Paid(Earned& a_earned, std::uint32_t a_friend, std::uint32_t a_seq, float a_share, Clock::time_point a_now, std::uint32_t a_run = RUN)
	{
		const auto pay = a_earned.Answered(a_friend, a_run, a_seq, a_share, a_now);
		return pay ? pay->points : -1.0;
	}

	Protocol::HealsRestored Answers(std::uint32_t a_healer, std::vector<Protocol::HealRestored> a_heals)
	{
		return { .healer = a_healer, .run = RUN, .heals = std::move(a_heals) };
	}

	std::vector<std::pair<Protocol::HealsRestored, bool>> SentTo(Fixture& a_f, PeerId a_peer)
	{
		std::vector<std::pair<Protocol::HealsRestored, bool>> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kHealsRestored) {
				if (auto msg = Protocol::DecodeHealsRestored(sent.data)) {
					out.emplace_back(std::move(*msg), sent.reliable);
				}
			}
		}
		return out;
	}

	void AllIn(Fixture& a_f, PeerId a_count)
	{
		const char* names[] = { "Ada", "Bo", "Cy" };
		for (PeerId peer = 1; peer <= a_count; ++peer) {
			REQUIRE(a_f.Join(peer, Fixture::MakeHello(names[peer - 1])));
		}
		REQUIRE(a_f.fake->Settle());
		for (PeerId peer = 1; peer <= a_count; ++peer) {
			(void)a_f.fake->Take(peer);
		}
	}
}

// ---- which heals ----

TEST("heal xp: only health given for good by our own spell is a heal, cast once or held")
{
	const auto kind = [](std::int32_t a_archetype, std::int32_t a_first, bool a_harmful = false, bool a_recovers = false, bool a_own = true) {
		return KindOf(a_own, a_archetype, a_first, a_harmful, a_recovers, CAST_ONCE);
	};
	CHECK(kind(EffectRules::kValueModifier, HEALTH) == Kind::kOnce);
	CHECK(kind(EffectRules::kValueAndParts, HEALTH) == Kind::kOnce);
	CHECK(kind(EffectRules::kDualValueModifier, HEALTH) == Kind::kOnce);
	CHECK(kind(EffectRules::kDualValueModifier, STAMINA) == Kind::kNone);          // health second: the game pays by the first
	CHECK(kind(EffectRules::kValueModifier, STAMINA) == Kind::kNone);              // Respite's stamina
	CHECK(kind(EffectRules::kValueModifier, HEALTH, false, false, false) == Kind::kNone);  // a staff, a scroll
	CHECK(kind(EffectRules::kValueModifier, HEALTH, true) == Kind::kNone);         // it harms
	CHECK(kind(EffectRules::kValueModifier, HEALTH, false, true) == Kind::kNone);  // Fortify Health: taken back at its end
	CHECK(kind(EffectRules::kRally, HEALTH) == Kind::kNone);                       // Courage

	const auto cast = [](std::uint8_t a_casting) { return KindOf(true, EffectRules::kValueModifier, HEALTH, false, false, a_casting); };
	CHECK(cast(CAST_HELD) == Kind::kHeld);
	CHECK(cast(CAST_ONCE) == Kind::kOnce);  // at once or over a time
	CHECK(cast(0) == Kind::kNone);          // an ability
}

TEST("heal xp: a spell is worth its skill use only when the game says one, paid by its result")
{
	CHECK(IsWorth(true, true, RESTORATION, 12.0f));
	CHECK(!IsWorth(false, true, RESTORATION, 12.0f));  // a power, a shout
	CHECK(!IsWorth(true, false, RESTORATION, 12.0f));
	CHECK(!IsWorth(true, true, -1, 12.0f));
	CHECK(!IsWorth(true, true, RESTORATION, 0.0f));
	CHECK(!IsWorth(true, true, RESTORATION, NOT_A_NUMBER));
	CHECK(!IsWorth(true, true, RESTORATION, ENDLESS));
}

// ---- the friend's game: what a heal restored ----

TEST("heal xp: a change restored the share of the effect that was missing and came back")
{
	CHECK(Near(ShareOf(100.0f, 25.0f, 75.0f, 75.0f), 1.0));
	CHECK(Near(ShareOf(30.0f, 0.0f, 75.0f, 75.0f), 0.4));    // the rest was wasted
	CHECK(Near(ShareOf(100.0f, 99.0f, 1.0f, 10.0f), 0.1));   // a tenth of a second of a held spell
	CHECK(ShareOf(50.0f, 50.0f, 75.0f, 75.0f) == 0.0f);      // nothing came of it
	CHECK(ShareOf(50.0f, 60.0f, 75.0f, 75.0f) == 0.0f);      // hurt meanwhile
}

TEST("heal xp: at full health nothing is restored, whatever the rounding")
{
	CHECK(ShareOf(0.0f, 0.0f, 75.0f, 75.0f) == 0.0f);
	CHECK(ShareOf(-0.0f, 0.0f, 75.0f, 75.0f) == 0.0f);
	CHECK(ShareOf(-5.0f, 0.0f, 75.0f, 75.0f) == 0.0f);
	CHECK(ShareOf(0.0f, -75.0f, 75.0f, 75.0f) == 0.0f);      // read as more than full after it
	CHECK(ShareOf(0.00001f, 0.0f, 75.0f, 75.0f) == 0.0f);    // a rounding's rest
	CHECK(ShareOf(0.009f, 0.0f, 0.001f, 0.001f) == 0.0f);    // ... under a spell as weak
	CHECK(ShareOf(1.0f, 0.0f, 75.0f, 75.0f) > 0.0f);         // a scratch is a wound
}

TEST("heal xp: health that came from something else in the same moment is not the heal's")
{
	CHECK(Near(ShareOf(100.0f, 0.0f, 10.0f, 10.0f), 1.0));   // 100 came back, the heal gives 10
	CHECK(Near(ShareOf(100.0f, 90.0f, 1.0f, 10.0f), 0.1));   // a held spell's tenth of a second beside a potion
	CHECK(Near(ShareOf(4.0f, -50.0f, 10.0f, 10.0f), 0.4));   // no more than was missing
}

TEST("heal xp: amounts that are none restore nothing")
{
	for (const float bad : { NOT_A_NUMBER, ENDLESS, -ENDLESS }) {
		CHECK(ShareOf(bad, 0.0f, 10.0f, 10.0f) == 0.0f);
		CHECK(ShareOf(10.0f, bad, 10.0f, 10.0f) == 0.0f);
		CHECK(ShareOf(10.0f, 0.0f, bad, 10.0f) == 0.0f);
		CHECK(ShareOf(10.0f, 0.0f, 10.0f, bad) == 0.0f);
	}
	CHECK(ShareOf(10.0f, 0.0f, 0.0f, 10.0f) == 0.0f);
	CHECK(ShareOf(10.0f, 0.0f, -10.0f, 10.0f) == 0.0f);
	CHECK(ShareOf(10.0f, 0.0f, 10.0f, 0.0f) == 0.0f);
	CHECK(ShareOf(100.0f, 0.0f, 50.0f, 10.0f) == 1.0f);  // more than the effect has in one change: all of it, no more
}

TEST("heal xp: a heal cast once is said once, by its first change")
{
	Given given;
	CHECK(!given.Watches(KEY));
	given.Took(KEY, First(1), Kind::kOnce, T0);
	CHECK(given.Watches(KEY));
	CHECK(given.Take(T0).empty());  // it did nothing yet
	given.Restored(KEY, 0.5f);
	CHECK(!given.Watches(KEY));  // nothing more is measured for it, said or not
	given.Restored(KEY, 0.5f);
	const auto said = given.Take(T0 + 10ms);
	REQUIRE(said.size() == 1u);
	CHECK((said[0].heal == First(1)));
	CHECK(said[0].share == 0.5f);
	CHECK(!given.Watches(KEY));
	CHECK(given.Take(T0 + 20ms).empty());
}

TEST("heal xp: a heal that restored nothing is not said, and what comes after it is not its own")
{
	Given given;
	given.Took(KEY, First(1), Kind::kOnce, T0);
	given.Restored(KEY, 0.0f);  // full
	given.Restored(KEY, 1.0f);
	CHECK(given.Take(T0).empty());
	given.Took(KEY, First(2), Kind::kOnce, T0);
	CHECK(given.Take(T0 + Given::WAIT - 1ms).empty());
	CHECK(given.Watches(KEY));
	CHECK(given.Take(T0 + Given::WAIT).empty());  // it never took hold: no longer waited for
	CHECK(!given.Watches(KEY));
}

TEST("heal xp: two heals of one spell in one moment are each said, in turn")
{
	Given given;
	given.Took(KEY, First(1), Kind::kOnce, T0);
	given.Took(KEY, First(2), Kind::kOnce, T0);
	given.Took(OTHER_KEY, First(3), Kind::kOnce, T0);
	given.Restored(KEY, 1.0f);
	given.Restored(KEY, 0.25f);
	const auto said = given.Take(T0);
	REQUIRE(said.size() == 2u);
	CHECK((said[0].heal == First(1)));
	CHECK(said[0].share == 1.0f);
	CHECK((said[1].heal == First(2)));
	CHECK(said[1].share == 0.25f);
	CHECK(given.Watches(OTHER_KEY));  // the other effect waits for its own
}

TEST("heal xp: a held spell's changes go to the newest message of it, each said when the next comes or its second is over")
{
	Given given;
	given.Took(KEY, First(1), Kind::kHeld, T0);
	for (int i = 0; i < 25; ++i) {
		given.Restored(KEY, 0.01f);
	}
	CHECK(given.Take(T0 + 249ms).empty());
	given.Took(KEY, First(2), Kind::kHeld, T0 + 250ms);
	given.Restored(KEY, 0.1f);
	auto said = given.Take(T0 + 260ms);
	REQUIRE(said.size() == 1u);
	CHECK((said[0].heal == First(1)));
	CHECK(Near(said[0].share, 0.25));
	CHECK(given.Take(T0 + 250ms + Given::PIECE - 1ms).empty());
	said = given.Take(T0 + 250ms + Given::PIECE);
	REQUIRE(said.size() == 1u);
	CHECK((said[0].heal == First(2)));
	CHECK(Near(said[0].share, 0.1));
	given.Restored(KEY, 0.5f);  // the effect goes on by itself: nobody's
	CHECK(given.Take(T0 + 5s).empty());
}

TEST("heal xp: two spells at once keep their own changes, and the messages of one do not end the other's")
{
	Given given;
	given.Took(KEY, First(1), Kind::kHeld, T0);
	given.Took(OTHER_KEY, First(2), Kind::kHeld, T0);
	CHECK(given.Take(T0 + 10ms).empty());
	given.Restored(OTHER_KEY, 0.25f);
	given.Restored(KEY, 0.5f);
	const auto said = given.Take(T0 + Given::PIECE);
	REQUIRE(said.size() == 2u);
	CHECK((said[0].heal == First(1)));
	CHECK(said[0].share == 0.5f);
	CHECK((said[1].heal == First(2)));
	CHECK(said[1].share == 0.25f);
}

TEST("heal xp: no heal is said to have given more than all of it")
{
	Given given;
	given.Took(KEY, First(1), Kind::kHeld, T0);
	for (int i = 0; i < 30; ++i) {
		given.Restored(KEY, 0.1f);
	}
	const auto said = given.Take(T0 + Given::PIECE);
	REQUIRE(said.size() == 1u);
	CHECK(said[0].share == 1.0f);
}

TEST("heal xp: an effect the game did not take, or one past the most kept, is not waited for")
{
	Given given;
	given.Took(KEY, First(1), Kind::kOnce, T0);
	given.Took(KEY, First(2), Kind::kOnce, T0);
	given.Refused(First(2));
	given.Restored(KEY, 1.0f);
	given.Restored(KEY, 1.0f);
	const auto said = given.Take(T0);
	REQUIRE(said.size() == 1u);
	CHECK((said[0].heal == First(1)));

	for (std::uint32_t seq = 1; seq <= Given::MAX_OPEN + 5; ++seq) {
		given.Took(KEY, First(seq), Kind::kOnce, T0);
	}
	for (std::size_t i = 0; i < Given::MAX_OPEN + 5; ++i) {
		given.Restored(KEY, 1.0f);
	}
	CHECK(given.Take(T0).size() == Given::MAX_OPEN);
	given.Took(KEY, First(1), Kind::kOnce, T0);
	given.Clear();
	CHECK(!given.Watches(KEY));
}

// ---- the healer's game: what is paid ----

TEST("heal xp: a heal cast once pays its points by the share restored, once")
{
	Earned earned;
	earned.Sent(RUN, 1, 2, 0, Kind::kOnce, ONCE, T0);
	earned.Sent(RUN, 2, 2, 0, Kind::kOnce, ONCE, T0 + 1s);
	const auto pay = earned.Answered(2, RUN, 1, 1.0f, T0 + 1s);
	REQUIRE(pay);
	CHECK(pay->item == HEAL_OTHER);
	CHECK(pay->skill == RESTORATION);
	CHECK(Near(pay->points, 80.0));
	CHECK(Paid(earned, 2, 1, 1.0f, T0 + 1s) == -1.0);  // a second answer
	CHECK(Near(Paid(earned, 2, 2, 0.5f, T0 + 2s), 40.0));
	CHECK(Paid(earned, 2, 2, 0.5f, T0 + 2s) == -1.0);  // nor does a second one bring the other half
}

TEST("heal xp: an answer for no heal of ours, from another friend, of another run, or late pays nothing")
{
	Earned earned;
	CHECK(Paid(earned, 2, 1, 1.0f, T0) == -1.0);
	earned.Sent(RUN, 1, 2, 0, Kind::kOnce, ONCE, T0);
	CHECK(Paid(earned, 2, 9, 1.0f, T0) == -1.0);
	CHECK(Paid(earned, 3, 1, 1.0f, T0) == -1.0);
	CHECK(Paid(earned, 2, 1, 1.0f, T0, RUN + 1) == -1.0);
	CHECK(Near(Paid(earned, 2, 1, 1.0f, T0 + Earned::LATE - 1ms), 80.0));  // none of those spent it

	earned.Sent(RUN, 2, 2, 0, Kind::kOnce, ONCE, T0);
	CHECK(Paid(earned, 2, 2, 1.0f, T0 + Earned::LATE) == -1.0);
	earned.Sent(RUN, 3, 2, 0, Kind::kOnce, ONCE, T0);
	earned.Clear();
	CHECK(Paid(earned, 2, 3, 1.0f, T0) == -1.0);
}

TEST("heal xp: an answer never pays more than the spell gives, and nothing for a share that is none")
{
	Earned        earned;
	std::uint32_t seq = 0;
	const auto    paid = [&](float a_share) {
        earned.Sent(RUN, ++seq, 2, 0, Kind::kOnce, ONCE, T0);
        return Paid(earned, 2, seq, a_share, T0);
	};
	CHECK(Near(paid(1000.0f), 80.0));
	CHECK(paid(0.0f) == -1.0);
	CHECK(paid(-1.0f) == -1.0);
	CHECK(paid(NOT_A_NUMBER) == -1.0);
	CHECK(paid(ENDLESS) == -1.0);
}

TEST("heal xp: a held spell pays for the seconds it was held, not for its messages")
{
	Earned        earned;
	std::uint32_t seq = 0;
	double        points = 0.0;
	// Two seconds, put on the friend a hundred times a second, sent every 250 ms; each message says a whole second.
	for (int ms = 0; ms <= 2000; ms += 10) {
		const auto now = T0 + std::chrono::milliseconds{ ms };
		earned.Held(2, HEALING_HANDS, 0, now);
		earned.Held(2, HEALING_HANDS, 0, now);  // the other hand's, in the same moment
		if (ms % 250 == 0) {
			earned.Sent(RUN, ++seq, 2, 0, Kind::kHeld, HELD, now);
			if (seq > 1) {
				points += std::max(0.0, Paid(earned, 2, seq - 1, 1.0f, now));
			}
		}
	}
	points += std::max(0.0, Paid(earned, 2, seq, 1.0f, T0 + 3s));
	CHECK(Near(points, 80.0));  // 2 s of 40
}

TEST("heal xp: answers that come unevenly pay the same time once")
{
	Earned earned;
	for (int i = 0; i <= 4; ++i) {
		const auto now = T0 + i * 250ms;
		earned.Held(2, HEALING_HANDS, 0, now);
		earned.Sent(RUN, 1 + i, 2, 0, Kind::kHeld, HELD, now);
	}
	// One second held. The friend's game had the messages 100, 400, 100 and 400 ms apart.
	double points = 0.0;
	for (int i = 0; i < 4; ++i) {
		points += Paid(earned, 2, 1 + i, i % 2 == 0 ? 0.1f : 0.4f, T0 + 1s);
	}
	CHECK(Near(points, 40.0));
	CHECK(Paid(earned, 2, 5, 1.0f, T0 + 2s) == -1.0);  // the effect's last second, let go of already
}

TEST("heal xp: a held spell pays only the time that restored something")
{
	Earned earned;
	for (int i = 0; i <= 40; ++i) {
		earned.Held(2, HEALING_HANDS, 0, T0 + i * 250ms);
	}
	earned.Sent(RUN, 1, 2, 0, Kind::kHeld, HELD, T0 + 10s);
	CHECK(Near(Paid(earned, 2, 1, 0.2f, T0 + 11s), 8.0));
}

TEST("heal xp: one answer pays a second of a held spell at most, and a share that is none takes nothing from the next")
{
	Earned earned;
	for (int i = 0; i <= 40; ++i) {
		earned.Held(2, HEALING_HANDS, 0, T0 + i * 250ms);
	}
	for (std::uint32_t seq = 1; seq <= 3; ++seq) {
		earned.Sent(RUN, seq, 2, 0, Kind::kHeld, HELD, T0 + 10s);
	}
	CHECK(Near(Paid(earned, 2, 1, 5.0f, T0 + 11s), 40.0));
	CHECK(Paid(earned, 2, 2, -1.0f, T0 + 11s) == -1.0);
	CHECK(Near(Paid(earned, 2, 3, 0.5f, T0 + 11s), 20.0));
}

TEST("heal xp: the time between two casts of a held spell is not held")
{
	Earned earned;
	earned.Held(2, HEALING_HANDS, 0, T0);
	earned.Held(2, HEALING_HANDS, 0, T0 + 200ms);
	earned.Sent(RUN, 1, 2, 0, Kind::kHeld, HELD, T0 + 200ms);
	const auto again = T0 + 200ms + Earned::GAP + 1ms;
	earned.Held(2, HEALING_HANDS, 0, again);
	earned.Held(2, HEALING_HANDS, 0, again + 100ms);
	earned.Sent(RUN, 2, 2, 0, Kind::kHeld, HELD, again + 100ms);
	CHECK(Near(Paid(earned, 2, 1, 1.0f, again + 200ms), 8.0));
	CHECK(Near(Paid(earned, 2, 2, 1.0f, again + 200ms), 4.0));
	// A tap that was put on the friend once was held for no time.
	earned.Held(2, HEALING_HANDS, 0, again + 10s);
	earned.Sent(RUN, 3, 2, 0, Kind::kHeld, HELD, again + 10s);
	CHECK(Paid(earned, 2, 3, 1.0f, again + 11s) == -1.0);
}

TEST("heal xp: each effect of a spell, and each friend, has its own time")
{
	Earned earned;
	for (const auto at : { T0, T0 + 400ms }) {
		earned.Held(2, HEALING_HANDS, 0, at);
		earned.Held(2, HEALING_HANDS, 1, at);
	}
	earned.Held(3, HEALING_HANDS, 0, T0 + 400ms);
	earned.Sent(RUN, 1, 2, 0, Kind::kHeld, HELD, T0 + 400ms);
	earned.Sent(RUN, 2, 2, 1, Kind::kHeld, HELD, T0 + 400ms);
	earned.Sent(RUN, 3, 3, 0, Kind::kHeld, HELD, T0 + 400ms);
	CHECK(Near(Paid(earned, 2, 1, 1.0f, T0 + 1s), 16.0));
	CHECK(Near(Paid(earned, 2, 2, 1.0f, T0 + 1s), 16.0));
	CHECK(Paid(earned, 3, 3, 1.0f, T0 + 1s) == -1.0);
}

TEST("heal xp: a bounded number of heals is waited for")
{
	Earned earned;
	for (std::uint32_t seq = 1; seq <= Earned::MAX_SENT + 5; ++seq) {
		earned.Sent(RUN, seq, 2, 0, Kind::kOnce, ONCE, T0);
	}
	CHECK(earned.Waiting() == Earned::MAX_SENT);
	earned.Sent(RUN, 9999, 2, 0, Kind::kOnce, ONCE, T0 + Earned::LATE);  // the late ones make room
	CHECK(earned.Waiting() == 1u);
	CHECK(Near(Paid(earned, 2, 9999, 1.0f, T0 + Earned::LATE), 80.0));
}

// ---- both together ----

namespace
{
	// A minute of a spell held on a friend with a_missing health to start with, who regenerates and loses by the frame what
	// a_drift says: the points the healer gets.
	double AMinute(float a_missing, float a_drift)
	{
		constexpr float PER_SECOND = 10.0f;
		Given           given;
		Earned          earned;
		std::uint32_t   seq = 0;
		float           missing = a_missing;
		double          points = 0.0;
		for (int ms = 0; ms < 62'000; ms += 10) {
			const auto now = T0 + std::chrono::milliseconds{ ms };
			if (ms < 60'000) {
				earned.Held(2, HEALING_HANDS, 0, now);
				if (ms % 250 == 0) {
					earned.Sent(RUN, ++seq, 2, 0, Kind::kHeld, HELD, now);
					given.Took(KEY, First(seq), Kind::kHeld, now);
				}
				const float asked = PER_SECOND * 0.01f;
				const float after = std::max(0.0f, missing - asked);
				given.Restored(KEY, ShareOf(missing, after, asked, PER_SECOND));
				missing = std::max(0.0f, after + (ms % 20 == 0 ? a_drift : -a_drift));
			}
			for (const auto& said : given.Take(now)) {
				points += std::max(0.0, Paid(earned, 2, said.heal.seq, said.share, now));
			}
		}
		return points;
	}
}

TEST("heal xp: a minute of healing at full health pays nothing at all, and a wound only its own healing")
{
	CHECK(AMinute(0.0f, 0.0f) == 0.0);
	CHECK(AMinute(0.0f, 0.00005f) == 0.0);  // rounding, back and forth
	const auto wound = AMinute(50.0f, 0.0f);
	CHECK(wound > 0.98 * 5.0 * HELD.points);  // 50 health at 10 a second: 5 s of 40
	CHECK(wound < 1.001 * 5.0 * HELD.points);
}

// ---- the message ----

TEST("heal xp protocol: what heals restored reads back as written, as message 230 of protocol 49, and carries no forms")
{
	static_assert(Protocol::VERSION >= 49);
	static_assert(static_cast<std::uint8_t>(MT::kHealsRestored) == 230);
	const Protocol::HealsRestored msg{ .sender = 1, .healer = 2, .run = 0xABCD0001, .heals = { { 1, 1.0f }, { 2, 0.25f } } };
	CHECK(Protocol::PeekType(Protocol::Encode(msg)) == MT::kHealsRestored);
	const auto back = Protocol::DecodeHealsRestored(Protocol::Encode(msg));
	REQUIRE(back);
	CHECK((*back == msg));
	CHECK(!FormTranslate::CarriesForms(MT::kHealsRestored));
}

TEST("heal xp protocol: none, too many, a heal with no number, a share that is none, or a byte off is refused")
{
	Protocol::HealsRestored full = Answers(2, {});
	CHECK(!Protocol::DecodeHealsRestored(Protocol::Encode(full)));
	for (std::uint32_t i = 1; i <= Protocol::MAX_HEALS_RESTORED; ++i) {
		full.heals.push_back({ i, 0.5f });
	}
	const auto bytes = Protocol::Encode(full);
	CHECK(bytes.size() == Protocol::MAX_HEALS_RESTORED_SIZE);
	CHECK(Protocol::DecodeHealsRestored(bytes));
	auto over = bytes;
	over[13] = static_cast<std::uint8_t>(Protocol::MAX_HEALS_RESTORED + 1);
	over.resize(over.size() + 8, 1);
	CHECK(!Protocol::DecodeHealsRestored(over));
	auto extra = bytes;
	extra.push_back(0);
	CHECK(!Protocol::DecodeHealsRestored(extra));
	auto shortOne = bytes;
	shortOne.pop_back();
	CHECK(!Protocol::DecodeHealsRestored(shortOne));

	const auto holds = [](std::uint32_t a_seq, float a_share) { return Protocol::DecodeHealsRestored(Protocol::Encode(Answers(2, { { a_seq, a_share } }))).has_value(); };
	CHECK(holds(1, 0.001f));
	CHECK(!holds(0, 1.0f));
	CHECK(!holds(1, 0.0f));
	CHECK(!holds(1, -1.0f));
	CHECK(!holds(1, NOT_A_NUMBER));
	CHECK(!holds(1, ENDLESS));
}

// ---- the server ----

TEST("heal xp server: what a heal restored goes to its healer alone, the sender named and the share capped")
{
	Fixture f;
	AllIn(f, 3);
	auto msg = Answers(2, { { 1, 0.5f }, { 2, 900.0f } });
	msg.sender = 99;
	f.fake->Deliver(1, Protocol::Encode(msg));
	REQUIRE(f.fake->Settle());
	const auto got = SentTo(f, 2);
	REQUIRE(got.size() == 1u);
	CHECK(got[0].second);
	CHECK(got[0].first.sender == 1u);
	CHECK(got[0].first.healer == 2u);
	CHECK(got[0].first.run == RUN);
	CHECK(got[0].first.heals == std::vector<Protocol::HealRestored>({ { 1, 0.5f }, { 2, Protocol::MAX_HEAL_SHARE } }));
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(3).empty());

	// Of its own heals, or to a player not here: nowhere.
	f.fake->Deliver(1, Protocol::Encode(Answers(1, { { 3, 1.0f } })));
	f.fake->Deliver(1, Protocol::Encode(Answers(9, { { 4, 1.0f } })));
	REQUIRE(f.fake->Settle());
	for (PeerId peer = 1; peer <= 3; ++peer) {
		CHECK(SentTo(f, peer).empty());
	}
}

TEST("heal xp server: a sender's answers past its budget are dropped, and another's still pass")
{
	Fixture       f;
	std::uint32_t seq = 0;
	AllIn(f, 3);
	for (int i = 0; i < 20; ++i) {
		auto msg = Answers(2, {});
		for (std::size_t k = 0; k < Protocol::MAX_HEALS_RESTORED; ++k) {
			msg.heals.push_back({ ++seq, 1.0f });
		}
		f.fake->Deliver(1, Protocol::Encode(msg));
	}
	f.fake->Deliver(3, Protocol::Encode(Answers(2, { { 1, 1.0f } })));
	REQUIRE(f.fake->Settle());
	std::size_t first = 0;
	std::size_t other = 0;
	for (const auto& [msg, reliable] : SentTo(f, 2)) {
		(msg.sender == 1 ? first : other) += msg.heals.size();
	}
	CHECK(first >= 32u);
	CHECK(first < 20u * Protocol::MAX_HEALS_RESTORED);
	CHECK(other == 1u);
}

TEST("heal xp: what is paid says what it was paid for, a held spell's in seconds, never more than it was held")
{
	Earned earned;
	earned.Sent(RUN, 1, 2, 0, Kind::kOnce, ONCE, T0);
	const auto once = earned.Answered(2, RUN, 1, 0.5f, T0 + 1s);
	REQUIRE(once);
	CHECK(!once->held);
	CHECK(Near(once->share, 0.5));
	double seconds = 0;
	for (std::uint32_t i = 0; i <= 12; ++i) {  // three seconds, four times a second, each said to have restored a whole one
		earned.Held(2, ONCE.item, 0, T0 + i * 250ms);
		earned.Sent(RUN, 10 + i, 2, 0, Kind::kHeld, ONCE, T0 + i * 250ms);
		if (const auto pay = earned.Answered(2, RUN, 10 + i, 1.0f, T0 + i * 250ms)) {
			CHECK(pay->held);
			seconds += pay->share;
		}
	}
	CHECK(Near(seconds, 3.0));
}

TEST("heal xp: a heal over time cast once is paid by its first change alone, at full health too; a held one by the second")
{
	Given given;
	given.Took(KEY, First(1), Kind::kOnce, T0);
	given.Changed(KEY, 50.0f, 49.8f, 0.2f, 10.0f);  // 10 a second, a fiftieth of one: all of that change restored
	given.Changed(KEY, 49.8f, 49.6f, 0.2f, 10.0f);
	const auto said = given.Take(T0 + 20ms);
	REQUIRE(said.size() == 1u);
	CHECK(Near(said[0].share, 1.0));
	given.Took(KEY, First(2), Kind::kOnce, T0 + 1s);
	given.Changed(KEY, 0.0f, 0.0f, 0.2f, 10.0f);  // begun at full health
	given.Changed(KEY, 50.0f, 49.8f, 0.2f, 10.0f);
	CHECK(given.Take(T0 + 10s).empty());
	given.Took(KEY, First(3), Kind::kHeld, T0 + 20s);
	given.Changed(KEY, 50.0f, 49.0f, 1.0f, 10.0f);
	given.Changed(KEY, 49.0f, 48.0f, 1.0f, 10.0f);
	const auto held = given.Take(T0 + 30s);
	REQUIRE(held.size() == 1u);
	CHECK(Near(held[0].share, 0.2));
}
