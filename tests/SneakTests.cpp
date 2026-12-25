#include "Test.h"

#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/SneakRules.h"
#include "game/StateBuffer.h"

#include <atomic>
#include <limits>
#include <optional>
#include <thread>
#include <vector>

// Sneaking as two (docs/DESIGN.md, "Sneaking as two"): the two messages, the server sending what an NPC has noticed to the
// one who sneaks alone and only from its runner, and the rules: what is worth saying, a friend's numbers in the engine's
// formula, the runner's words and when they end, and where they count.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using Protocol::SneakSelf;
	using Steady = std::chrono::steady_clock;

	constexpr Protocol::NpcKey GUARD{ 0x00012345, 0 };
	constexpr Protocol::NpcKey WOLF{ 0x00023456, 0 };
	const Steady::time_point   T0 = Steady::time_point{} + 1h;

	const SneakSelf THIEF{ 0, 80.0f, 0.5f, 12.0f, 25.0f, 0.5f, -5.0f, 0.5f, SneakSelf::kLightFoot };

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

	void Forget(Fixture& a_f, std::initializer_list<PeerId> a_peers)
	{
		REQUIRE(a_f.fake->Settle());
		for (const auto peer : a_peers) {
			(void)a_f.fake->Take(peer);
		}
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

// ---- the messages ----

TEST("sneak protocol: both messages read back as written, as 113 and 114 of protocol 50; only NPCs are forms")
{
	static_assert(Protocol::VERSION >= 50);
	static_assert(static_cast<int>(MT::kSneakSelf) == 113 && static_cast<int>(MT::kSneakSeen) == 114);
	auto self = THIEF;
	self.player = 3;
	const auto bytes = Protocol::Encode(self);
	CHECK(Protocol::PeekType(bytes) == MT::kSneakSelf);
	CHECK(Protocol::DecodeSneakSelf(bytes) == self);
	CHECK(!FormTranslate::CarriesForms(MT::kSneakSelf));

	const Protocol::SneakSeen seen{ 2, { { GUARD, 100 }, { WOLF, -100 }, { GUARD, 0 } } };
	CHECK(Protocol::DecodeSneakSeen(Protocol::Encode(seen)) == seen);
	CHECK(FormTranslate::CarriesForms(MT::kSneakSeen));
	CHECK(Protocol::DecodeSneakSeen(Protocol::Encode(Protocol::SneakSeen{})));
}

TEST("sneak protocol: no number, one past the most, an unknown flag or level, an NPC of no id and a wrong length are refused")
{
	const auto refused = [](auto a_change) {
		auto self = THIEF;
		a_change(self);
		return !Protocol::DecodeSneakSelf(Protocol::Encode(self));
	};
	CHECK(refused([](SneakSelf& a_s) { a_s.skill = std::numeric_limits<float>::quiet_NaN(); }));
	CHECK(refused([](SneakSelf& a_s) { a_s.moving = std::numeric_limits<float>::infinity(); }));
	CHECK(refused([](SneakSelf& a_s) { a_s.light = SneakSelf::MOST * 2; }));
	CHECK(refused([](SneakSelf& a_s) { a_s.flags = 16; }));
	auto bytes = Protocol::Encode(THIEF);
	bytes.push_back(0);
	CHECK(!Protocol::DecodeSneakSelf(bytes));
	bytes.resize(bytes.size() - 2);
	CHECK(!Protocol::DecodeSneakSelf(bytes));

	CHECK(!Protocol::DecodeSneakSeen(Protocol::Encode(Protocol::SneakSeen{ 2, { { { 0, 0 }, 5 } } })));
	auto level = Protocol::Encode(Protocol::SneakSeen{ 2, { { GUARD, 100 } } });
	REQUIRE(level.back() == 200);
	level.back() = 201;
	CHECK(!Protocol::DecodeSneakSeen(level));
	level.pop_back();
	CHECK(!Protocol::DecodeSneakSeen(level));
}

// ---- the server ----

TEST("sneak server: how a player sneaks goes to the others by name, and to one who joins later")
{
	Fixture f;
	AllIn(f, 2);
	auto lied = THIEF;
	lied.player = 9;
	f.fake->Deliver(1, Protocol::Encode(lied));
	REQUIRE(f.fake->Settle());
	auto named = THIEF;
	named.player = 1;
	CHECK((SentTo<SneakSelf>(f, 2, MT::kSneakSelf, Protocol::DecodeSneakSelf) == std::vector{ named }));
	CHECK(SentTo<SneakSelf>(f, 1, MT::kSneakSelf, Protocol::DecodeSneakSelf).empty());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto late = f.fake->WaitFor(3, Fixture::Type(MT::kSneakSelf));
	REQUIRE(late);
	CHECK(Protocol::DecodeSneakSelf(*late) == named);
}

TEST("sneak server: what an NPC has noticed goes from its runner to the one who sneaks alone")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { GUARD, Why::kHave } } }));
	Forget(f, { 1, 2, 3 });
	// The wolf is nobody's: Ada's word on it goes nowhere.
	f.fake->Deliver(1, Protocol::Encode(Protocol::SneakSeen{ 2, { { GUARD, 40 }, { WOLF, 40 } } }));
	REQUIRE(f.fake->Settle());
	const auto toBo = SentTo<Protocol::SneakSeen>(f, 2, MT::kSneakSeen, Protocol::DecodeSneakSeen);
	CHECK((toBo == std::vector{ Protocol::SneakSeen{ 1, { { GUARD, 40 } } } }));
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(3).empty());
	// One who does not run it knows nothing of it, and nobody is told of themselves.
	f.fake->Deliver(3, Protocol::Encode(Protocol::SneakSeen{ 2, { { GUARD, -40 } } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::SneakSeen{ 1, { { GUARD, -40 } } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::SneakSeen{ 77, { { GUARD, -40 } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(2).empty());
}

// ---- our own player ----

TEST("sneak rules: our numbers are said first and when they change by what an NPC would notice, looked at four times a second")
{
	SneakRules::SelfTeller teller;
	CHECK(teller.Due(T0));
	CHECK(!teller.Due(T0 + 249ms));
	CHECK(teller.Due(T0 + 250ms));
	auto self = THIEF;
	CHECK(teller.Say(self));
	CHECK(!teller.Say(self));
	self.light += 2.0f;  // a torch flickers
	CHECK(!teller.Say(self));
	self.light += 1.0f;  // three from what was said, not from the last look
	CHECK(teller.Say(self));
	const auto worth = [&](auto a_change) {
		auto now = self;
		a_change(now);
		return SneakRules::Worth(self, now);
	};
	CHECK(worth([](SneakSelf& a_s) { a_s.skill += 1.0f; }));
	CHECK(worth([](SneakSelf& a_s) { a_s.noise = 0.0f; }));
	CHECK(worth([](SneakSelf& a_s) { a_s.weight += 1.0f; }));
	CHECK(worth([](SneakSelf& a_s) { a_s.lightTimes = 1.0f; }));
	CHECK(worth([](SneakSelf& a_s) { a_s.lightPlus = 0.0f; }));
	CHECK(worth([](SneakSelf& a_s) { a_s.moving = 1.0f; }));
	CHECK(worth([](SneakSelf& a_s) { a_s.flags |= SneakSelf::kUnseen; }));
	CHECK(worth([](SneakSelf& a_s) { a_s.flags |= SneakSelf::kMoving; }));
	CHECK(worth([](SneakSelf& a_s) { a_s.flags |= SneakSelf::kRunning; }));
	teller.Clear();
	CHECK(teller.Say(self));  // a new session hears it anew
	CHECK(SneakRules::Sound(std::numeric_limits<float>::quiet_NaN(), 1.0f) == 1.0f);
	CHECK(SneakRules::Sound(1e9f, 1.0f) == SneakSelf::MOST);
}

// ---- the formula ----

TEST("sneak rules: the formula is given the friend's numbers for the stand-in's, and the observer's stay")
{
	const SneakRules::Asked standIn{ .skill = 15, .light = 50, .blind = 0, .unseen = false, .weight = 40, .moving = true, .sneaking = true, .noise = 1, .running = true };
	const auto              thief = SneakRules::Theirs(THIEF, standIn);
	CHECK((thief == SneakRules::Asked{ .skill = 80, .light = 20, .blind = 50, .unseen = false, .weight = 12, .moving = false, .sneaking = true, .noise = 0.5f, .running = false }));

	// A light foot who runs: standing, they are heard moving, as the engine has it.
	auto standing = standIn;
	standing.sneaking = false;
	auto runner = THIEF;
	runner.flags |= SneakSelf::kMoving | SneakSelf::kRunning;
	CHECK(SneakRules::Theirs(runner, standing).moving);
	CHECK(!SneakRules::Theirs(runner, standing).running);
	CHECK(!SneakRules::Theirs(runner, standIn).moving);

	// One with no perks and nothing on: the observer's blindness and the rest as they were.
	auto plain = standIn;
	plain.blind = 30;
	plain.unseen = true;
	const auto theirs = SneakRules::Theirs(SneakSelf{ .skill = 15, .noise = 1, .weight = 40, .light = 50, .flags = SneakSelf::kMoving | SneakSelf::kRunning }, plain);
	plain.unseen = false;  // a stand-in shown as unseen a moment longer than its friend is
	CHECK(theirs == plain);
	CHECK(SneakRules::Theirs(SneakSelf{ .flags = SneakSelf::kUnseen }, standIn).unseen);
	// A perk that makes them easier to see moving, on an observer half blind: 50 of 100 counts, twice that all.
	auto half = standIn;
	half.blind = 50;
	CHECK(SneakRules::Theirs(SneakSelf{ .moving = 2.0f }, half).blind == 0);
}

TEST("sneak rules: a friend is heard moving and running as their own game says, whatever the stand-in's controller has")
{
	// What the engine reads of a stand-in: its AI goes nowhere, so it never moves nor runs.
	const SneakRules::Asked still{ .skill = 15, .weight = 0, .moving = false, .sneaking = true, .noise = 1, .running = false };
	SneakSelf               plate{ .skill = 15, .noise = 1, .weight = 80 };
	CHECK(!SneakRules::Theirs(plate, still).moving);
	plate.flags = SneakSelf::kMoving;
	CHECK(SneakRules::Theirs(plate, still).moving);
	CHECK(!SneakRules::Theirs(plate, still).running);
	plate.flags |= SneakSelf::kRunning;
	CHECK((SneakRules::Theirs(plate, still) == SneakRules::Asked{ .skill = 15, .weight = 80, .moving = true, .sneaking = true, .noise = 1, .running = true }));
	// The controller of one still pushed along says nothing for a friend who stands.
	auto pushed = still;
	pushed.moving = pushed.running = true;
	plate.flags = 0;
	CHECK((!SneakRules::Theirs(plate, pushed).moving && !SneakRules::Theirs(plate, pushed).running));
}

TEST("sneak rules: a friend whose states stop is no longer heard running, and is again when they come")
{
	SneakSelf runner{ .skill = 15, .weight = 80, .flags = SneakSelf::kUnseen | SneakSelf::kMoving | SneakSelf::kRunning };
	StateBuffer::Buffer buffer;
	const auto          heard = [&](Steady::time_point a_at) {
        const auto sampled = buffer.Sample(a_at);
        return SneakRules::WhileComing(runner, sampled && !sampled->held).flags;
	};
	CHECK(heard(T0) == SneakSelf::kUnseen);  // none came yet
	std::uint32_t n = 0;
	const auto    come = [&](Steady::time_point a_from) {
        for (int i = 0; i < 10; ++i) {
            ++n;
            CHECK(buffer.Push({ .sequence = n, .worldspace = 0x3C, .x = 18.0f * static_cast<float>(n), .speed = 370.0f }, a_from + i * 50ms));
        }
	};
	come(T0);
	CHECK(heard(T0 + 460ms) == runner.flags);
	CHECK(heard(T0 + 1s) == SneakSelf::kUnseen);  // half a second without one: it stands
	CHECK(heard(T0 + 60s) == SneakSelf::kUnseen);
	come(T0 + 61s);
	CHECK(heard(T0 + 61s + 460ms) == runner.flags);
}

TEST("sneak rules: the friends' table is found by form and by process, and one who left is gone")
{
	SneakRules::Friends friends;
	int                 one = 0, two = 0;
	auto                other = THIEF;
	other.skill = 20.0f;
	const std::array both{ SneakRules::Friends::Entry{ 0xFF000801, &one, THIEF }, SneakRules::Friends::Entry{ 0xFF000802, &two, other } };
	friends.Assign(both);
	CHECK(friends.Of(0xFF000801) == THIEF);
	CHECK(friends.Of(0xFF000802) == other);
	CHECK(friends.OfProcess(&two) == other);
	CHECK(!friends.Of(0));
	CHECK(!friends.OfProcess(nullptr));
	CHECK(!friends.Of(0xFF000803));
	friends.Assign(std::span{ both }.last(1));
	CHECK(!friends.Of(0xFF000801));
	CHECK(friends.Of(0xFF000802) == other);
	friends.Assign({});
	CHECK(!friends.OfProcess(&two));
}

TEST("sneak rules: a reader on another thread never has half of one friend's numbers and half of another's")
{
	SneakRules::Friends friends;
	std::atomic<bool>   stop{ false };
	std::atomic<int>    torn{ 0 }, read{ 0 };
	const auto          filled = [](float a_v) { return SneakSelf{ 0, a_v, a_v, a_v, a_v, a_v, a_v, a_v, 0 }; };
	std::thread         reader{ [&] {
        while (!stop.load()) {
            if (const auto self = friends.Of(1)) {
                read.fetch_add(1);
                torn.fetch_add(*self == filled(self->skill) ? 0 : 1);
            }
        }
	} };
	for (int i = 0; i < 200000 || (read.load() == 0 && i < 50000000); ++i) {
		const SneakRules::Friends::Entry entry{ 1, nullptr, filled(static_cast<float>(i % 100)) };
		friends.Assign({ &entry, 1 });
	}
	stop.store(true);
	reader.join();
	CHECK(read.load() > 0);
	CHECK(torn.load() == 0);
}

// ---- the runner ----

TEST("sneak rules: a level is said when it is news, and again every two seconds")
{
	SneakRules::Watch watch;
	CHECK(watch.Look(2, GUARD, -20, T0) == std::int8_t{ -20 });
	CHECK(!watch.Look(2, GUARD, -15, T0 + 250ms));
	CHECK(watch.Look(3, GUARD, -15, T0 + 250ms) == std::int8_t{ -15 });  // another friend's own
	CHECK(watch.Look(2, GUARD, 1, T0 + 500ms) == std::int8_t{ 1 });      // noticed: at once, however little
	CHECK(watch.Look(2, GUARD, 0, T0 + 750ms) == std::int8_t{ 0 });      // and lost again
	CHECK(watch.Look(2, GUARD, -10, T0 + 1000ms) == std::int8_t{ -10 });
	CHECK(!watch.Look(2, GUARD, -10, T0 + 2750ms));
	CHECK(watch.Look(2, GUARD, -10, T0 + 3000ms) == std::int8_t{ -10 });
	CHECK(watch.Look(2, GUARD, 5000, T0 + 3250ms) == std::int8_t{ 100 });
}

TEST("sneak rules: the engine's empty answer is no word until it stands three times in a row")
{
	SneakRules::Watch watch;
	CHECK(!watch.Look(2, GUARD, SneakRules::NO_LEVEL, T0));
	CHECK(!watch.Look(2, GUARD, SneakRules::NO_LEVEL, T0 + 250ms));
	CHECK(watch.Look(2, GUARD, 30, T0 + 500ms) == std::int8_t{ 30 });
	CHECK(!watch.Look(2, GUARD, SneakRules::NO_LEVEL, T0 + 750ms));
	CHECK(!watch.Look(2, GUARD, SneakRules::NO_LEVEL, T0 + 1000ms));
	CHECK(watch.Look(2, GUARD, SneakRules::NO_LEVEL, T0 + 1250ms) == std::int8_t{ -100 });  // too far off to notice anybody
	// Not looked at for a while (they stood up): said anew when they sneak again.
	watch.Forget(T0 + 1500ms);
	CHECK(watch.Size() == 1u);
	watch.Forget(T0 + 2s);
	CHECK(watch.Size() == 0u);
	CHECK(watch.Look(2, GUARD, -99, T0 + 2100ms) == std::int8_t{ -99 });
}

// ---- the one who sneaks ----

TEST("sneak rules: a word ends at once when its NPC changes hands or its runner leaves, and by itself when it is not said again")
{
	SneakRules::Words                        words;
	std::map<Protocol::NpcKey, std::uint32_t> runners{ { GUARD, 1 }, { WOLF, 3 } };
	const auto live = [&](Steady::time_point a_now) {
		return words.Live(a_now, true, [&](const Protocol::NpcKey& a_key) { return runners[a_key]; });
	};
	using Live = std::vector<std::pair<Protocol::NpcKey, std::int8_t>>;
	words.Heard({ 1, { { GUARD, -30 } } }, T0);
	words.Heard({ 3, { { WOLF, 50 } } }, T0);
	CHECK((live(T0) == Live{ { GUARD, -30 }, { WOLF, 50 } }));

	runners[GUARD] = 3;  // changed hands
	CHECK((live(T0 + 10ms) == Live{ { WOLF, 50 } }));
	runners[GUARD] = 1;  // and back: the old word does not come back with it
	CHECK((live(T0 + 20ms) == Live{ { WOLF, 50 } }));
	words.Heard({ 3, { { GUARD, 10 } } }, T0 + 30ms);  // a late word of one who no longer runs it
	CHECK((live(T0 + 40ms) == Live{ { WOLF, 50 } }));
	runners[WOLF] = 0;  // its runner left: nobody's
	CHECK(live(T0 + 50ms).empty());

	words.Heard({ 1, { { GUARD, -30 } } }, T0 + 1s);
	CHECK(live(T0 + 6s).size() == 1u);
	CHECK(live(T0 + 6s + 1ms).empty());
	static_assert(SneakRules::KEEP > 2 * SneakRules::SAY_AGAIN);  // one said late does not end it
}

TEST("sneak rules: standing up ends every word, and the next crouch has none until the runner says one anew")
{
	SneakRules::Words words;
	const auto        size = [&](Steady::time_point a_now, bool a_sneaking) { return words.Live(a_now, a_sneaking, [](const Protocol::NpcKey&) { return 1u; }).size(); };
	words.Heard({ 1, { { GUARD, -30 }, { WOLF, 50 } } }, T0);
	CHECK(size(T0, true) == 2u);
	CHECK(size(T0 + 100ms, false) == 0u);
	CHECK(size(T0 + 200ms, true) == 0u);
	words.Heard({ 1, { { GUARD, 20 } } }, T0 + 300ms);
	CHECK(size(T0 + 300ms, true) == 1u);

	// The runner's side: the same level is news again after they stood, and another friend's is not.
	SneakRules::Watch watch;
	CHECK(watch.Look(2, GUARD, -30, T0));
	CHECK(watch.Look(3, GUARD, -30, T0));
	watch.Stood(2);
	CHECK(watch.Look(2, GUARD, -30, T0 + 250ms) == std::int8_t{ -30 });
	CHECK(!watch.Look(3, GUARD, -30, T0 + 250ms));
}

TEST("sneak rules: how long a crowd's questions take is told once, over forty looks, and small ones don't count")
{
	SneakRules::Cost cost;
	CHECK(!cost.Took(SneakRules::Cost::CROWD - 1, 900us));
	for (int i = 1; i < SneakRules::Cost::LOOKS; ++i) {
		CHECK(!cost.Took(30, 100us));
	}
	const auto told = cost.Took(60, 500us);
	REQUIRE(told);
	CHECK((told->most == 60u && told->average == 110us && told->longest == 500us));
	CHECK(!cost.Took(60, 500us));
	for (int i = 0; i < 2 * SneakRules::Cost::LOOKS; ++i) {
		CHECK(!cost.Took(60, 500us));
	}
}

TEST("sneak rules: the copies' table keeps each level with its own copy")
{
	SneakRules::Sights                                    sights;
	const std::vector<std::pair<std::uint32_t, std::int8_t>> two{ { 0x12345, std::int8_t{ -30 } }, { 0xFF000900, std::int8_t{ 100 } } };
	sights.Assign(two);
	CHECK(sights.Of(0x12345) == -30);
	CHECK(sights.Of(0xFF000900) == 100);
	CHECK(!sights.Of(0));
	CHECK(!sights.Of(0x12346));
	const std::vector<std::pair<std::uint32_t, std::int8_t>> next{ { 0xFF000900, std::int8_t{ 0 } }, { 0x777, std::int8_t{ 1 } } };
	sights.Assign(next);
	CHECK(!sights.Of(0x12345));
	CHECK(sights.Of(0xFF000900) == 0);
	CHECK(sights.Of(0x777) == 1);
	sights.Assign({});
	CHECK(!sights.Of(0x777));
}

TEST("sneak rules: a sneak attack goes by the runner's word, and the eye by whichever noticed more")
{
	// The copy here noticed nobody, the real one has: no bonus. The other way round, the bonus.
	CHECK(SneakRules::ForSneakAttack(SneakRules::NO_LEVEL, 40) == 40);
	CHECK(SneakRules::ForSneakAttack(40, -5) == -5);
	CHECK(SneakRules::ForSneakAttack(40, std::nullopt) == 40);  // no word: as before
	CHECK(SneakRules::ForEye(-20, 40) == 40);
	CHECK(SneakRules::ForEye(40, -20) == 40);  // a witness here sees them: the eye never says hidden
	CHECK(SneakRules::ForEye(-20, std::nullopt) == -20);
}
