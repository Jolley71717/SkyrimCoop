#include "Test.h"

#include "DragonBook.h"
#include "FormTranslate.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/DragonRules.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// Dragon attacks that happen for the whole group (docs/DESIGN.md, "Dragon attacks"): the messages, the server's book of the
// attacks each game's Story Manager starts, the wait for the next one, and the dragon a quest holds until it rises.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using DragonBook::Verdict;
	using DragonRules::Clock;

	constexpr std::uint32_t    TAMRIEL = 0x3C;
	constexpr std::uint32_t    ON_THE_ROAD = 0x0009C1B8;
	constexpr std::uint32_t    AT_A_TOWN = 0x00050AF1;
	constexpr Protocol::NpcKey OF_1{ 0xFF000801, 1 };
	constexpr Protocol::NpcKey OF_2{ 0xFF000901, 2 };
	constexpr Protocol::NpcKey PLACED{ 0x000FDBAF, 0 };
	constexpr float            OWN = 4.0f;  // the days this game's own scripts would give
	const Clock::time_point    T0 = Clock::time_point{} + 1000s;

	Protocol::DragonAttack Attack(std::uint32_t a_quest, Protocol::NpcKey a_key, float a_x = 0.0f, float a_y = 0.0f, std::uint32_t a_world = TAMRIEL)
	{
		return { .quest = a_quest, .key = a_key, .world = a_world, .x = a_x, .y = a_y };
	}

	template <class T, class Decode>
	std::vector<T> SentTo(Fixture& a_f, PeerId a_peer, MT a_type, Decode a_decode)
	{
		std::vector<T> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == a_type) {
				auto msg = a_decode(sent.data);
				REQUIRE(msg);
				CHECK(sent.reliable);
				out.push_back(std::move(*msg));
			}
		}
		return out;
	}
	const auto attacksTo = [](Fixture& a_f, PeerId a_peer) { return SentTo<Protocol::DragonAttacks>(a_f, a_peer, MT::kDragonAttacks, Protocol::DecodeDragonAttacks); };
	const auto standDownsTo = [](Fixture& a_f, PeerId a_peer) { return SentTo<Protocol::DragonStandDown>(a_f, a_peer, MT::kDragonStandDown, Protocol::DecodeDragonStandDown); };
	const auto waitsTo = [](Fixture& a_f, PeerId a_peer) { return SentTo<Protocol::DragonWait>(a_f, a_peer, MT::kDragonWait, Protocol::DecodeDragonWait); };
	const auto upsTo = [](Fixture& a_f, PeerId a_peer) { return SentTo<Protocol::DragonsUp>(a_f, a_peer, MT::kDragonsUp, Protocol::DecodeDragonsUp); };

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

	void Say(Fixture& a_f, PeerId a_peer, const Protocol::DragonAttack& a_attack)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::DragonAttacks{ .attacks = { a_attack } }));
	}
}

// ---- the messages ----

TEST("dragon protocol: the four messages read back as written, as 155 to 158 since protocol 49, and carry forms")
{
	static_assert(Protocol::VERSION >= 49);
	CHECK(static_cast<int>(MT::kDragonAttacks) == 155);
	CHECK(static_cast<int>(MT::kDragonStandDown) == 156);
	CHECK(static_cast<int>(MT::kDragonWait) == 157);
	CHECK(static_cast<int>(MT::kDragonsUp) == 158);
	auto over = Attack(AT_A_TOWN, PLACED, 1.5f, -2.5f);
	over.player = 2;
	over.over = true;
	const Protocol::DragonAttacks attacks{ .attacks = { Attack(ON_THE_ROAD, OF_1, -50010.0f, 30385.0f), over } };
	CHECK(Protocol::DecodeDragonAttacks(Protocol::Encode(attacks)) == attacks);
	const Protocol::DragonStandDown stand{ .by = 1, .quest = AT_A_TOWN, .key = OF_2 };
	CHECK(Protocol::DecodeDragonStandDown(Protocol::Encode(stand)) == stand);
	const Protocol::DragonWait wait{ .player = 3, .days = 2.25f };
	CHECK(Protocol::DecodeDragonWait(Protocol::Encode(wait)) == wait);
	const Protocol::DragonsUp ups{ .runner = 1, .dragons = { { OF_1, true }, { PLACED, false }, { OF_2, false, true }, { PLACED, true, false, true } } };
	CHECK(Protocol::DecodeDragonsUp(Protocol::Encode(ups)) == ups);
	CHECK(FormTranslate::CarriesForms(MT::kDragonAttacks));
	CHECK(FormTranslate::CarriesForms(MT::kDragonStandDown));
	CHECK(FormTranslate::CarriesForms(MT::kDragonsUp));
}

TEST("dragon protocol: a message no game could mean is refused whole")
{
	const auto attack = [](Protocol::DragonAttack a_attack) { return Protocol::DecodeDragonAttacks(Protocol::Encode(Protocol::DragonAttacks{ .attacks = { a_attack } })); };
	CHECK(attack(Attack(ON_THE_ROAD, OF_1)));
	CHECK(!attack(Attack(ON_THE_ROAD, {})));
	CHECK(!attack(Attack(ON_THE_ROAD, OF_1, std::numeric_limits<float>::quiet_NaN())));
	CHECK(!attack(Attack(ON_THE_ROAD, OF_1, 0.0f, 1.0e9f)));
	const auto wait = [](float a_days) { return Protocol::DecodeDragonWait(Protocol::Encode(Protocol::DragonWait{ .days = a_days })); };
	CHECK(wait(Protocol::MAX_DRAGON_WAIT));
	CHECK(!wait(0.0f));
	CHECK(!wait(-1.0f));
	CHECK(!wait(Protocol::MAX_DRAGON_WAIT + 1.0f));
	CHECK(!wait(std::numeric_limits<float>::quiet_NaN()));
	CHECK(!Protocol::DecodeDragonStandDown(Protocol::Encode(Protocol::DragonStandDown{ .by = 1 })));
	CHECK(!Protocol::DecodeDragonsUp(Protocol::Encode(Protocol::DragonsUp{ .dragons = { {} } })));
	CHECK(!Protocol::DecodeDragonsUp(Protocol::Encode(Protocol::DragonsUp{ .dragons = { { OF_1, true, true, true } } })));  // held and let out
	for (auto packet : { Protocol::Encode(Protocol::DragonAttacks{ .attacks = { Attack(1, OF_1) } }), Protocol::Encode(Protocol::DragonsUp{ .dragons = { { OF_1, true } } }) }) {
		packet.back() = 8;  // no such answer
		CHECK(!Protocol::DecodeDragonAttacks(packet) && !Protocol::DecodeDragonsUp(packet));
		packet.back() = 1;
		packet.push_back(0);
		CHECK(!Protocol::DecodeDragonAttacks(packet) && !Protocol::DecodeDragonsUp(packet));
	}
}

TEST("dragon translation: a dragon, a quest and a land go by their plugins; a placed dragon the other game lacks is left out")
{
	const auto               host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "Extra.esp" }, {});
	const auto               guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "A.esp" }, {});
	std::vector<std::string> session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper hostEdge{ host, session };
	const FormIds::Mapper guestEdge{ guest, session };
	const auto            across = [&](const std::vector<std::uint8_t>& a_packet) {
        const auto out = FormTranslate::Translate(hostEdge, FormTranslate::Way::kToSession, a_packet);
        const auto wire = out.kind == FormTranslate::Result::Kind::kChanged ? out.packet : a_packet;
        const auto in = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, wire);
        return in.kind == FormTranslate::Result::Kind::kChanged ? in.packet : wire;
	};
	const auto attacks = Protocol::DecodeDragonAttacks(across(Protocol::Encode(Protocol::DragonAttacks{
		.attacks = { Attack(0x01000AAA, { 0x01000001, 0 }, 1.0f, 2.0f, 0x01000BBB), Attack(ON_THE_ROAD, { 0x02000001, 0 }), Attack(0x02000AAA, OF_1, 0.0f, 0.0f, 0x02000BBB) } })));
	REQUIRE(attacks && attacks->attacks.size() == 2u);
	CHECK(attacks->attacks[0] == Attack(0x02000AAA, { 0x02000001, 0 }, 1.0f, 2.0f, 0x02000BBB));
	CHECK(attacks->attacks[1] == Attack(0, OF_1, 0.0f, 0.0f, 0));  // a run-time dragon, sent by a mod's quest it lacks
	const auto ups = Protocol::DecodeDragonsUp(across(Protocol::Encode(Protocol::DragonsUp{ .dragons = { { { 0x01000001, 0 }, false }, { { 0x02000001, 0 }, true }, { OF_1, true } } })));
	REQUIRE(ups && ups->dragons.size() == 2u);
	CHECK(ups->dragons[0] == (Protocol::DragonUp{ { 0x02000001, 0 }, false }));
	CHECK(ups->dragons[1] == (Protocol::DragonUp{ OF_1, true }));
	const auto stand = Protocol::DecodeDragonStandDown(across(Protocol::Encode(Protocol::DragonStandDown{ .by = 1, .quest = 0x01000AAA, .key = OF_2 })));
	REQUIRE(stand);
	CHECK(stand->quest == 0x02000AAAu);
	CHECK(stand->key == OF_2);
}

// ---- the server's book ----

TEST("dragon book: of two attacks of two games in one place the first stands; elsewhere, in another land, or of one quest both do")
{
	std::uint32_t by = 0;
	const float   near = DragonBook::ONE_PLACE - 1.0f;
	const float   far = DragonBook::ONE_PLACE + 1.0f;
	DragonBook::Book book;
	CHECK(book.Began(1, Attack(ON_THE_ROAD, OF_1), by) == Verdict::kStands);
	CHECK(book.Began(2, Attack(AT_A_TOWN, OF_2, near), by) == Verdict::kStandDown);
	CHECK(by == 1u);
	CHECK(book.All().size() == 1u);
	CHECK(book.Began(2, Attack(AT_A_TOWN, OF_2, far), by) == Verdict::kStands);
	CHECK(by == 0u);
	CHECK(book.Began(3, Attack(AT_A_TOWN, { 0xFF000001, 3 }, 0.0f, 0.0f, 0x1234), by) == Verdict::kStands);
	CHECK(book.Began(3, Attack(ON_THE_ROAD, { 0xFF000002, 3 }, near), by) == Verdict::kStandDown);  // player 1's is of the same quest, player 2's is not
	CHECK(by == 2u);
	DragonBook::Book twins;
	CHECK(twins.Began(1, Attack(ON_THE_ROAD, OF_1), by) == Verdict::kStands);
	CHECK(twins.Began(2, Attack(ON_THE_ROAD, OF_2, near), by) == Verdict::kStands);  // one dragon already, by the quest's alias
}

TEST("dragon book: one dragon under two quests is one attack, and is never ended for its own sake")
{
	std::uint32_t    by = 0;
	DragonBook::Book book;
	CHECK(book.Began(1, Attack(ON_THE_ROAD, OF_1), by) == Verdict::kStands);
	CHECK(book.Began(1, Attack(AT_A_TOWN, OF_1), by) == Verdict::kKnown);
	CHECK(by == 0u);
	CHECK(book.All().size() == 1u);
	// Nor is it, held by a second quest, taken for one that began where another's is.
	CHECK(book.Began(2, Attack(AT_A_TOWN, OF_2, DragonBook::ONE_PLACE + 1.0f), by) == Verdict::kStands);
	CHECK(book.Began(2, Attack(0x000E8929, OF_2), by) == Verdict::kKnown);
	CHECK(by == 0u);
}

TEST("dragon book: a place is free again once the attack is over, its dragon dead or its player gone")
{
	std::uint32_t by = 0;
	const auto    first = Attack(ON_THE_ROAD, OF_1);
	const auto    second = Attack(AT_A_TOWN, OF_2);
	for (int how = 0; how < 3; ++how) {
		DragonBook::Book book;
		REQUIRE(book.Began(1, first, by) == Verdict::kStands);
		REQUIRE(book.Began(2, second, by) == Verdict::kStandDown);
		if (how == 0) {
			book.Ended(2, first);  // not theirs to end
			CHECK(book.All().size() == 1u);
			book.Ended(1, first);
		} else if (how == 1) {
			book.Gone(OF_1);
		} else {
			book.Leave(1);
		}
		CHECK(book.All().empty());
		CHECK(book.Began(2, second, by) == Verdict::kStands);
	}
}

TEST("dragon book: a game says its own dragons, once each, and no more than a player's share")
{
	std::uint32_t    by = 0;
	DragonBook::Book book;
	CHECK(book.Began(2, Attack(ON_THE_ROAD, OF_1), by) == Verdict::kRefused);  // player 1's
	CHECK(book.Began(1, Attack(ON_THE_ROAD, PLACED), by) == Verdict::kRefused);  // a placed dragon is no attack: Odahviing, called
	auto over = Attack(ON_THE_ROAD, OF_1);
	over.over = true;
	CHECK(book.Began(1, over, by) == Verdict::kRefused);
	CHECK(book.Began(1, Attack(ON_THE_ROAD, OF_1), by) == Verdict::kStands);
	CHECK(book.Began(1, Attack(ON_THE_ROAD, OF_1), by) == Verdict::kKnown);
	for (std::uint32_t i = 1; i < DragonBook::MAX_EACH; ++i) {
		CHECK(book.Began(1, Attack(ON_THE_ROAD, { 0xFF001000 + i, 1 }), by) == Verdict::kStands);
	}
	CHECK(book.Began(1, Attack(ON_THE_ROAD, { 0xFF002000, 1 }), by) == Verdict::kRefused);
	CHECK(book.All().size() == DragonBook::MAX_EACH);
}

// ---- the server ----

TEST("dragon server: an attack is told to the others, a second one there is told to stand down, a joiner hears what goes on")
{
	Fixture f;
	AllIn(f, 3);
	Say(f, 1, Attack(ON_THE_ROAD, OF_1));
	REQUIRE(f.fake->Settle());
	CHECK(attacksTo(f, 1).empty());
	const auto heard = attacksTo(f, 2);
	REQUIRE(heard.size() == 1u);
	REQUIRE(heard[0].attacks.size() == 1u);
	CHECK(heard[0].attacks[0].player == 1u);
	CHECK(heard[0].attacks[0].key == OF_1);
	(void)f.fake->Take(3);
	Say(f, 2, Attack(AT_A_TOWN, OF_2, 5000.0f));
	REQUIRE(f.fake->Settle());
	const auto told = standDownsTo(f, 2);
	REQUIRE(told.size() == 1u);
	CHECK(told[0] == (Protocol::DragonStandDown{ .by = 1, .quest = AT_A_TOWN, .key = OF_2 }));
	CHECK(attacksTo(f, 1).empty());
	CHECK(attacksTo(f, 3).empty());
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	const auto joiner = attacksTo(f, 4);
	REQUIRE(joiner.size() == 1u);
	REQUIRE(joiner[0].attacks.size() == 1u);
	CHECK(joiner[0].attacks[0].player == 1u);
}

TEST("dragon server: a dead dragon holds its place no longer, and its attack's end is still told")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { OF_1, Why::kHave } } }));
	Say(f, 1, Attack(ON_THE_ROAD, OF_1));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { OF_1, 1, 0 } } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	Say(f, 2, Attack(AT_A_TOWN, OF_2));
	auto over = Attack(ON_THE_ROAD, OF_1);
	over.over = true;
	Say(f, 1, over);
	REQUIRE(f.fake->Settle());
	CHECK(attacksTo(f, 1).size() == 1u);  // player 2's stands
	const auto heard = f.fake->TakeSent(2);
	std::size_t ends = 0;
	for (const auto& sent : heard) {
		CHECK(Protocol::PeekType(sent.data) != MT::kDragonStandDown);
		if (const auto msg = Protocol::PeekType(sent.data) == MT::kDragonAttacks ? Protocol::DecodeDragonAttacks(sent.data) : std::nullopt) {
			ends += msg->attacks.size() == 1 && msg->attacks[0].over ? 1 : 0;
		}
	}
	CHECK(ends == 1u);
}

TEST("dragon server: the wait goes to the others under its sender's name, and past a budget no more")
{
	Fixture f;
	AllIn(f, 3);
	f.fake->Deliver(2, Protocol::Encode(Protocol::DragonWait{ .player = 9, .days = 3.0f }));
	REQUIRE(f.fake->Settle());
	CHECK(waitsTo(f, 2).empty());
	const auto heard = waitsTo(f, 1);
	REQUIRE(heard.size() == 1u);
	CHECK(heard[0] == (Protocol::DragonWait{ .player = 2, .days = 3.0f }));
	(void)f.fake->Take(3);
	for (int i = 0; i < 200; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::DragonWait{ .days = 3.0f }));
	}
	REQUIRE(f.fake->Settle());
	const auto many = waitsTo(f, 3).size();
	CHECK(many >= 10u);
	CHECK(many < 100u);
}

TEST("dragon book: the wait runs down by one owner's calendar, and no shorter word shortens it")
{
	DragonBook::Wait wait;
	CHECK(!wait.Left());
	wait.Clock(1, 10.0f);
	wait.Said({ .player = 2, .days = 4.0f });
	wait.Said({ .player = 3, .days = 1.0f });
	CHECK(wait.Left() == std::optional(Protocol::DragonWait{ .player = 2, .days = 4.0f }));
	wait.Clock(1, 11.5f);
	CHECK(wait.Left() == std::optional(Protocol::DragonWait{ .player = 2, .days = 2.5f }));
	wait.Clock(3, 300.0f);  // another owner's calendar: no days went by
	wait.Clock(3, 299.0f);  // ... who loaded an older save
	CHECK(wait.Left() == std::optional(Protocol::DragonWait{ .player = 2, .days = 2.5f }));
	wait.Clock(3, 302.0f);
	CHECK(!wait.Left());
}

TEST("dragon server: with no host in, a joiner hears what is left of the group's wait")
{
	Fixture f;
	AllIn(f, 2);
	const auto clock = [&](float a_days) {
		f.fake->Deliver(1, Protocol::Encode(Protocol::ClockState{ .gameHour = 12.0f, .daysPassed = a_days, .timeScale = 20.0f }));
	};
	clock(10.0f);
	f.fake->Deliver(2, Protocol::Encode(Protocol::DragonWait{ .days = 4.0f }));
	clock(11.0f);
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto heard = waitsTo(f, 3);
	REQUIRE(heard.size() == 1u);
	CHECK(heard[0] == (Protocol::DragonWait{ .player = 2, .days = 3.0f }));
	// All gone: the next session's wait is its own.
	for (PeerId peer = 1; peer <= 3; ++peer) {
		f.fake->Drop(peer);
	}
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	CHECK(waitsTo(f, 4).empty());
}

TEST("dragon server: a host's own game says the wait, the server does not")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 0x4057)));
	f.fake->Deliver(1, Protocol::Encode(Protocol::DragonWait{ .days = 4.0f }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	CHECK(waitsTo(f, 2).empty());
	f.fake->Drop(1);  // the host's game is gone: what it said still goes
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	CHECK(waitsTo(f, 3).size() == 1u);
}

TEST("dragon server: a dragon is said to be up by the game that runs it alone, and only while it lives")
{
	Fixture f;
	AllIn(f, 2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcClaims{ .claims = { { PLACED, Why::kHave } } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	const auto up = Protocol::Encode(Protocol::DragonsUp{ .runner = 7, .dragons = { { PLACED, false } } });
	f.fake->Deliver(2, up);
	REQUIRE(f.fake->Settle());
	CHECK(upsTo(f, 1).empty());
	f.fake->Deliver(1, up);
	REQUIRE(f.fake->Settle());
	const auto heard = upsTo(f, 2);
	REQUIRE(heard.size() == 1u);
	CHECK(heard[0] == (Protocol::DragonsUp{ .runner = 1, .dragons = { { PLACED, false } } }));
	(void)f.fake->Take(1);
	// A mound that raises it is told by any game it does so in; that it is held, by its runner alone.
	f.fake->Deliver(2, Protocol::Encode(Protocol::DragonsUp{ .dragons = { { PLACED, true, false, true }, { PLACED, true, true } } }));
	REQUIRE(f.fake->Settle());
	const auto raised = upsTo(f, 1);
	REQUIRE(raised.size() == 1u);
	CHECK(raised[0] == (Protocol::DragonsUp{ .runner = 2, .dragons = { { PLACED, true, false, true } } }));
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::DragonsUp{ .dragons = { { PLACED, false, true }, { PLACED, true, false, true } } }));
	REQUIRE(f.fake->Settle());
	const auto held = upsTo(f, 2);
	REQUIRE(held.size() == 1u);
	CHECK(held[0] == (Protocol::DragonsUp{ .runner = 1, .dragons = { { PLACED, false, true }, { PLACED, true } } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { PLACED, 1, 0 } } }));
	f.fake->Deliver(1, up);
	REQUIRE(f.fake->Settle());
	CHECK(upsTo(f, 2).empty());
}

// ---- the rules ----

TEST("dragon rules: what is left of the wait goes, and only ever puts the other game's next dragon off")
{
	CHECK(DragonRules::DaysLeft(12.0f, 10.0f) == std::optional{ 2.0f });
	CHECK(!DragonRules::DaysLeft(10.0f, 12.0f));
	CHECK(!DragonRules::DaysLeft(10.0f, 10.0f));
	CHECK(!DragonRules::DaysLeft(99999.0f, 10.0f));  // a mod that wants none: its own game's business
	CHECK(DragonRules::PutOff(3.0f, 40.0f, 2.0f, OWN) == std::optional{ 42.0f });  // by its own calendar
	CHECK(!DragonRules::PutOff(43.0f, 40.0f, 2.0f, OWN));
	CHECK(!DragonRules::PutOff(42.0f, 40.0f, 2.0f, OWN));
}

TEST("dragon rules: a player's save never gets a longer wait than their own game's scripts would give")
{
	CHECK(DragonRules::OwnDays(4.0f, false) == 4.0f);
	CHECK(DragonRules::OwnDays(4.0f, true) == 7.0f);
	CHECK(DragonRules::OwnDays(-1.0f, false) == 0.0f);
	CHECK(DragonRules::PutOff(3.0f, 40.0f, 60.0f, OWN) == std::optional{ 44.0f });
	CHECK(!DragonRules::PutOff(44.0f, 40.0f, 60.0f, OWN));
	DragonRules::Word word;
	word.Set(60.0f, OWN, 40.0f, T0);
	CHECK(word.Due(3.0f, 40.0f, OWN, T0) == std::optional{ 44.0f });
	word.Look(41.0f, 7, T0 + 90s);  // a day on, it is a day less, not four anew
	word.Loaded(T0 + 90s);
	word.Look(41.0f, 7, T0 + 90s);
	CHECK(word.Due(3.0f, 41.0f, OWN, T0 + 90s) == std::optional{ 44.0f });
}

TEST("dragon rules: a day we wrote comes back within the player's own wait when the clock is set back after it")
{
	DragonRules::Word word;
	word.Loaded(T0);
	word.Set(60.0f, OWN, 40.0f, T0);
	REQUIRE(word.Due(3.0f, 40.0f, OWN, T0) == std::optional{ 44.0f });
	word.Look(39.5f, 7, T0 + 5s);  // lined up: twelve hours back
	auto other = word;
	CHECK(!other.Due(45.0f, 39.5f, OWN, T0 + 5s));  // the player's own scripts wrote that one
	CHECK(word.Due(44.0f, 39.5f, OWN, T0 + 5s) == std::optional{ 43.5f });
	CHECK(!word.Due(43.5f, 39.5f, OWN, T0 + 6s));
	// Another friend's clock is the session's later on: the same, long after the word.
	word.Look(39.25f, 7, T0 + 1h);
	CHECK(word.Due(43.5f, 39.25f, OWN, T0 + 1h) == std::optional{ 43.25f });
	// Another character's save owes nothing, whatever day it holds.
	word.Look(39.0f, 8, T0 + 1h);
	CHECK(!word.Due(43.25f, 39.0f, OWN, T0 + 1h));
}

TEST("dragon rules: an attack's change is told, another script's shorter peace is its player's own")
{
	CHECK(DragonRules::OfAttack(4.0f, 4.0f));
	CHECK(DragonRules::OfAttack(3.99f, 4.0f));  // looked at a moment later
	CHECK(DragonRules::OfAttack(7.0f, 4.0f));   // after the main quest
	CHECK(!DragonRules::OfAttack(1.0f, 4.0f));  // Meridia's day
}

TEST("dragon rules: our game's own change is told, not a load's and not a friend's word made here")
{
	DragonRules::Wait wait;
	CHECK(!wait.Moved(5.0f));  // the first look
	CHECK(!wait.Moved(5.0f));
	CHECK(wait.Moved(7.0f));
	CHECK(!wait.Moved(7.0f));
	wait.Seen(9.0f);
	CHECK(!wait.Moved(9.0f));
	CHECK(!wait.Moved(6.0f));  // nearer: no news
	wait.Forget();
	CHECK(!wait.Moved(20.0f));
}

TEST("dragon rules: a word is put again while a session settles and after a load, less the days gone by, and not for good")
{
	DragonRules::Word word;
	CHECK(!word.Due(0.0f, 10.0f, OWN, T0));
	word.Loaded(T0);
	word.Set(2.0f, OWN, 10.0f, T0);
	CHECK(word.Due(0.0f, 10.0f, OWN, T0) == std::optional{ 12.0f });
	CHECK(!word.Due(12.0f, 10.0f, OWN, T0 + 10s));
	word.Look(30.0f, 7, T0 + 10s);
	CHECK(word.Due(12.0f, 30.0f, OWN, T0 + 10s) == std::optional{ 32.0f });  // the clock lined up: days went by at once
	CHECK(!word.Due(12.0f, 30.0f, OWN, T0 + 61s));
	word.Look(30.5f, 7, T0 + 1h);  // half a day of play and rest
	word.Loaded(T0 + 1h);          // an older save
	word.Look(10.0f, 7, T0 + 1h);
	CHECK(word.Due(0.0f, 10.0f, OWN, T0 + 1h) == std::optional{ 11.5f });
	word.Forget();
	CHECK(!word.Due(0.0f, 10.0f, OWN, T0 + 1h));
}

TEST("dragon rules: a wait slept through does not come back with a load, and another character owes none")
{
	const auto told = [] {
		DragonRules::Word word;
		word.Set(2.0f, OWN, 10.0f, T0);
		word.Look(10.0f, 7, T0);
		return word;
	};
	auto word = told();
	word.Look(13.0f, 7, T0 + 90s);  // three days in bed, a minute and a half of ours
	word.Loaded(T0 + 100s);
	word.Look(10.0f, 7, T0 + 100s);
	CHECK(!word.Due(0.0f, 10.0f, OWN, T0 + 100s));
	word = told();
	word.Loaded(T0 + 100s);  // the same load without the sleep
	word.Look(10.0f, 7, T0 + 100s);
	CHECK(word.Due(0.0f, 10.0f, OWN, T0 + 100s) == std::optional{ 12.0f });
	word.Look(10.0f, 0, T0 + 100s);  // not known: as before
	CHECK(word.Due(0.0f, 10.0f, OWN, T0 + 100s));
	word.Loaded(T0 + 110s);
	word.Look(10.0f, 8, T0 + 110s);
	CHECK(!word.Due(0.0f, 10.0f, OWN, T0 + 110s));
}

TEST("dragon rules: an attack is ended for another's only while it is new and nobody fights its dragon")
{
	CHECK(DragonRules::MayStandDown(0s, false, false));
	CHECK(DragonRules::MayStandDown(DragonRules::STAND_DOWN_WITHIN, false, false));
	CHECK(!DragonRules::MayStandDown(DragonRules::STAND_DOWN_WITHIN + 1ms, false, false));
	CHECK(!DragonRules::MayStandDown(1s, true, false));
	CHECK(!DragonRules::MayStandDown(1s, false, true));
}

TEST("dragon rules: a runner says a dragon up as its mound raises it and while it fights free")
{
	using DragonRules::SaysUp;
	const DragonRules::Held free{};
	const DragonRules::Held ghost{ .ghost = true };
	const DragonRules::Held tied{ .restrained = true };
	CHECK(SaysUp(true, false, free, false));
	CHECK(!SaysUp(false, false, free, false));
	CHECK(!SaysUp(true, false, ghost, false));
	CHECK(!SaysUp(true, false, tied, false));
	CHECK(SaysUp(false, false, ghost, true));
	CHECK(!SaysUp(true, true, free, true));
}

TEST("dragon rules: a runner says a dragon up again and again, a change at once, and once that it is held again")
{
	using Protocol::DragonUp;
	DragonRules::Told told;
	CHECK(!told.Due(PLACED, false, true, true, T0));  // held, and never said up: nobody asked
	CHECK(told.Due(PLACED, true, false, true, T0) == std::optional(DragonUp{ PLACED, true }));
	CHECK(!told.Due(PLACED, true, false, true, T0 + 1s));
	CHECK(told.Due(PLACED, true, false, false, T0 + 2s) == std::optional(DragonUp{ PLACED, false }));
	CHECK(told.Due(PLACED, true, false, false, T0 + 2s + DragonRules::SAY_EVERY) == std::optional(DragonUp{ PLACED, false }));
	CHECK(!told.Due(PLACED, false, false, true, T0 + 20s));  // it fights no more
	CHECK(told.Due(PLACED, false, true, false, T0 + 21s) == std::optional(DragonUp{ PLACED, false, true }));
	CHECK(!told.Due(PLACED, false, true, false, T0 + 60s));
	CHECK(told.Due(PLACED, true, false, true, T0 + 61s) == std::optional(DragonUp{ PLACED, true }));
}

namespace
{
	using DragonRules::Wake;
	constexpr DragonRules::Held FREE{};
	constexpr DragonRules::Held HELD{ .ghost = true, .restrained = true };
	constexpr Protocol::DragonUp FLIES{ PLACED, true };
	constexpr Protocol::DragonUp GROUNDED{ PLACED, false };
	constexpr Protocol::DragonUp HELD_THERE{ PLACED, true, true };
}

TEST("dragon rules: a held dragon is let out by its mound, by hand when the mound does not, and a free one is left alone")
{
	DragonRules::Up up;
	up.Heard(FLIES, T0);
	CHECK(up.Asked(T0));
	CHECK(up.Next(HELD, true, false, T0) == Wake::kRise);
	CHECK(up.Next(HELD, false, true, T0 + 5s) == Wake::kNothing);  // its script is at it
	CHECK(up.Next(HELD, false, true, T0 + DragonRules::RISING + 5s) == Wake::kNothing);  // still, on a slow machine
	CHECK(up.Next(HELD, false, false, T0 + DragonRules::RISING + 5s) == Wake::kLetGo);
	CHECK(up.Next(FREE, false, false, T0 + 25s) == Wake::kNothing);
	DragonRules::Up stuck;
	stuck.Heard(FLIES, T0);
	CHECK(stuck.Next(HELD, true, false, T0) == Wake::kRise);
	CHECK(stuck.Next(HELD, false, true, T0 + DragonRules::RISING_AT_MOST) == Wake::kLetGo);
	DragonRules::Up placed;
	placed.Heard(FLIES, T0);
	CHECK(placed.Next({ .restrained = true }, false, false, T0) == Wake::kLetGo);  // no mound: at once
	DragonRules::Up own;
	own.Heard(FLIES, T0);
	CHECK(own.Next(HELD, false, true, T0) == Wake::kNothing);  // our own scene is letting it out
	DragonRules::Up old;
	old.Heard(FLIES, T0);
	CHECK(old.Next(HELD, false, false, T0 + DragonRules::UP_FOR + 1ms) == Wake::kNothing);
	CHECK(!old.Over(T0 + DragonRules::UP_FOR + 1ms));  // what was seen is remembered a while
	CHECK(old.Over(T0 + DragonRules::UP_KEPT + 1ms));
}

TEST("dragon rules: a hold that begins after its runner said it up stays, till the runner's own was held and ended too")
{
	DragonRules::Up up;
	up.Heard(FLIES, T0);
	CHECK(up.Next(FREE, false, false, T0) == Wake::kNothing);
	CHECK(up.Next(HELD, false, false, T0 + 1s) == Wake::kNothing);  // the trap at Dragonsreach
	up.Heard(FLIES, T0 + 5s);                                       // its runner's is not in it yet
	CHECK(up.Next(HELD, true, false, T0 + 5s) == Wake::kNothing);
	up.Heard(FLIES, T0 + 10min);  // a fight later
	CHECK(up.Next(HELD, false, false, T0 + 10min) == Wake::kNothing);
	up.Heard(HELD_THERE, T0 + 11min);
	CHECK(up.Next(HELD, false, false, T0 + 11min) == Wake::kNothing);
	up.Heard(FLIES, T0 + 12min);  // let out there: here too
	CHECK(up.Next(HELD, false, false, T0 + 12min) == Wake::kLetGo);
	CHECK(up.Next(FREE, false, false, T0 + 12min) == Wake::kNothing);
	CHECK(up.Next(HELD, false, false, T0 + 12min + 1s) == Wake::kNothing);  // and one after that stays again
	DragonRules::Up ours;
	ours.Heard(FLIES, T0);
	ours.Ours();
	CHECK(ours.Next(HELD, true, false, T0) == Wake::kNothing);  // our game runs it: its holds are ours
}

TEST("dragon rules: whether it may fly is made so once for each change its runner says")
{
	DragonRules::Up up;
	up.Heard(GROUNDED, T0);
	CHECK(!up.Flight(HELD, T0));
	CHECK(up.Flight(FREE, T0) == std::optional{ false });
	up.Heard(GROUNDED, T0 + 5s);
	CHECK(!up.Flight(FREE, T0 + 5s));  // our own quest may have changed it since
	up.Heard(FLIES, T0 + 6s);
	CHECK(!up.Flight(FREE, T0 + 6s + DragonRules::UP_FOR + 1ms));  // too old to be made so
	up.Heard(GROUNDED, T0 + 60s);
	CHECK(up.Flight(FREE, T0 + 60s) == std::optional{ false });
}

TEST("dragon rules: a mound raised in a game that does not run the dragon raises ours, and lets go of nothing by hand")
{
	DragonRules::Up up;
	up.Raised(T0);
	CHECK(up.Asked(T0));
	CHECK(up.Next(HELD, false, false, T0) == Wake::kNothing);
	CHECK(up.Next(HELD, true, false, T0 + 1s) == Wake::kRise);
	CHECK(up.Next(HELD, false, false, T0 + 1s + DragonRules::RISING) == Wake::kNothing);
	DragonRules::Up runner;  // its runner hears it as well
	runner.Ours();
	runner.Raised(T0);
	CHECK(runner.Next(HELD, true, false, T0) == Wake::kRise);
}
