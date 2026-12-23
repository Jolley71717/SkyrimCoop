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

TEST("dragon protocol: the four messages read back as written, as 155 to 158 of protocol 49, and carry forms")
{
	CHECK(Protocol::VERSION == 49);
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
	const Protocol::DragonsUp ups{ .runner = 1, .dragons = { { OF_1, true }, { PLACED, false } } };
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
	for (auto packet : { Protocol::Encode(Protocol::DragonAttacks{ .attacks = { Attack(1, OF_1) } }), Protocol::Encode(Protocol::DragonsUp{ .dragons = { { OF_1, true } } }) }) {
		packet.back() = 2;  // neither yes nor no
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
	CHECK(DragonRules::PutOff(3.0f, 40.0f, 2.0f) == std::optional{ 42.0f });  // by its own calendar
	CHECK(!DragonRules::PutOff(43.0f, 40.0f, 2.0f));
	CHECK(!DragonRules::PutOff(42.0f, 40.0f, 2.0f));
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

TEST("dragon rules: a word is put again while a session settles and after a load, less the time gone by, and not for good")
{
	DragonRules::Word word;
	CHECK(!word.Due(0.0f, 10.0f, 20.0f, T0));
	word.Set(2.0f, T0);
	CHECK(word.Due(0.0f, 10.0f, 20.0f, T0) == std::optional{ 12.0f });
	CHECK(!word.Due(12.0f, 10.0f, 20.0f, T0 + 10s));
	CHECK(word.Due(12.0f, 30.0f, 20.0f, T0 + 10s));   // the clock lined up: days went by at once
	CHECK(!word.Due(12.0f, 30.0f, 20.0f, T0 + 61s));  // later on it is a sleep: the wait is over
	word.Loaded(T0 + 3600s);                          // an older save
	const auto due = word.Due(0.0f, 10.0f, 20.0f, T0 + 3600s);
	REQUIRE(due);
	CHECK(std::fabs(*due - (12.0f - 20.0f / 24.0f)) < 0.01f);  // an hour of play, twenty of the game's
	word.Loaded(T0 + 3h);
	CHECK(!word.Due(0.0f, 10.0f, 20.0f, T0 + 3h));  // 60 hours gone: over
	word.Set(2.0f, T0);
	word.Forget();
	CHECK(!word.Due(0.0f, 10.0f, 20.0f, T0));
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

TEST("dragon rules: a held dragon is let out by its mound, by hand when the mound does not, and a free one is left alone")
{
	using DragonRules::Wake;
	const DragonRules::Held held{ .ghost = true, .restrained = true };
	DragonRules::Up         up{ .heard = T0 };
	CHECK(up.Next({}, true, T0) == Wake::kNothing);
	CHECK(up.Next(held, true, T0) == Wake::kRise);
	CHECK(up.Next(held, true, T0 + 5s) == Wake::kNothing);  // its script is at it
	CHECK(!up.Over(T0 + 60s));                               // seen through
	CHECK(up.Next(held, true, T0 + DragonRules::RISING) == Wake::kLetGo);
	CHECK(up.Next({}, false, T0 + 20s) == Wake::kNothing);
	CHECK(up.Over(T0 + 20s));
	CHECK(!up.Over(T0 + DragonRules::UP_FOR));
	DragonRules::Up placed{ .heard = T0 };
	CHECK(placed.Next({ .restrained = true }, false, T0) == Wake::kLetGo);  // no mound: at once
}
