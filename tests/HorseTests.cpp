#include "Test.h"

#include "FormTranslate.h"
#include "HorseBook.h"
#include "game/NpcRules.h"
#include "ServerFixture.h"
#include "game/HorseRules.h"

#include <vector>

// A player's own horse (docs/DESIGN.md, "Your own horse"): named with its owner, borrowed by one friend at a time, and never
// lost or left far away by a friend's ride.

using namespace std::chrono_literals;

namespace
{
	using HorseBook::Answer;
	using HorseBook::Horse;
	using HorseRules::Back;
	using HorseRules::Loan;
	using HorseRules::Shown;
	using Do = Loan::Do;

	constexpr std::uint32_t SHADOWMERE = 0x0009CCD8;
	constexpr std::uint32_t BOUGHT = 0xFF001234;

	const HorseRules::Clock::time_point T0{ 1000s };

	std::uint32_t ByIn(const HorseBook::Book& a_book, const Horse& a_horse)
	{
		for (const auto& one : a_book.Entries()) {
			if (one.player == a_horse.owner && one.id == a_horse.id) {
				return one.by;
			}
		}
		return 999;  // not in the session
	}
}

// ---- the server's book ----

TEST("horses: two players with the same one have two, and each is lent by itself")
{
	HorseBook::Book book;
	CHECK(book.Say(1, { SHADOWMERE }));
	CHECK(book.Say(2, { SHADOWMERE }));
	CHECK(!book.Say(2, { SHADOWMERE }));  // said again: nothing new
	CHECK(book.Entries().size() == 2u);
	CHECK((book.Ask(3, { 1, SHADOWMERE }, false) == Answer::kLent));
	CHECK((ByIn(book, { 1, SHADOWMERE }) == 3u));
	CHECK((ByIn(book, { 2, SHADOWMERE }) == 0u));
}

TEST("horses: one friend at a time has it, and it is free again as they get off")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	const Horse horse{ 1, BOUGHT };
	CHECK((book.Ask(2, horse, false) == Answer::kLent));
	CHECK((book.Ask(3, horse, false) == Answer::kTaken));
	CHECK((book.Ask(2, horse, false) == Answer::kLent));  // asked again, an answer lost
	CHECK(!book.Back(3));
	const auto back = book.Back(2);
	CHECK((back && *back == horse));
	CHECK((book.Ask(3, horse, false) == Answer::kLent));
}

TEST("horses: none is lent that is unknown, the asker's own, or under its owner")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	CHECK((book.Ask(2, { 1, SHADOWMERE }, false) == Answer::kUnknown));
	CHECK((book.Ask(2, { 3, BOUGHT }, false) == Answer::kUnknown));
	CHECK((book.Ask(1, { 1, BOUGHT }, false) == Answer::kOwn));
	CHECK((book.Ask(2, { 1, BOUGHT }, true) == Answer::kRidden));
	CHECK((ByIn(book, { 1, BOUGHT }) == 0u));
}

TEST("horses: who takes another friend's gives back the one before, but not for one they can't have")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	book.Say(2, { SHADOWMERE });
	book.Ask(3, { 1, BOUGHT }, false);
	CHECK((book.Ask(3, { 2, SHADOWMERE }, true) == Answer::kRidden));
	CHECK((ByIn(book, { 1, BOUGHT }) == 3u));
	CHECK((book.Ask(3, { 2, SHADOWMERE }, false) == Answer::kLent));
	CHECK((ByIn(book, { 1, BOUGHT }) == 0u));
	CHECK((ByIn(book, { 2, SHADOWMERE }) == 3u));
}

TEST("horses: a borrower who leaves gives it back")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	book.Ask(2, { 1, BOUGHT }, false);
	CHECK(book.Left(2));
	CHECK((ByIn(book, { 1, BOUGHT }) == 0u));
	CHECK(!book.Left(2));
}

TEST("horses: an owner who leaves and is back finds theirs still under the friend who rides it")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT });
	book.Ask(2, { 1, BOUGHT }, false);
	CHECK(book.Left(1));
	CHECK(book.Entries().empty());
	book.Say(1, { BOUGHT });
	CHECK((ByIn(book, { 1, BOUGHT }) == 2u));  // not there twice
	book.Back(2);
	CHECK((ByIn(book, { 1, BOUGHT }) == 0u));
}

TEST("horses: a loan ends when its owner has the horse no more, and when they load a world, where the same number may be another")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT, SHADOWMERE });
	book.Ask(2, { 1, BOUGHT }, false);
	book.Ask(3, { 1, SHADOWMERE }, false);
	CHECK(book.Say(1, { SHADOWMERE }));
	CHECK(book.By({ 1, BOUGHT }) == 0u);
	CHECK(book.By({ 1, SHADOWMERE }) == 3u);
	CHECK(!book.Say(1, { SHADOWMERE }));
	CHECK(book.Say(1, { SHADOWMERE }, true));  // the same list, another world
	CHECK(book.By({ 1, SHADOWMERE }) == 0u);
	CHECK(!book.Say(1, { SHADOWMERE }, true));
	book.Say(2, { SHADOWMERE });
	book.Ask(3, { 2, SHADOWMERE }, false);
	book.Say(1, {}, true);  // another's stay lent
	CHECK(book.By({ 2, SHADOWMERE }) == 3u);
}

TEST("horses: one no longer said is gone, and a game says no more than the book takes")
{
	HorseBook::Book book;
	book.Say(1, { BOUGHT, SHADOWMERE });
	CHECK(!book.Say(1, { SHADOWMERE, BOUGHT, BOUGHT, 0 }));  // the same, in another order
	CHECK(book.Say(1, { SHADOWMERE }));  // sold, dead, or an older save
	CHECK((ByIn(book, { 1, BOUGHT }) == 999u));
	CHECK(book.Say(1, {}));
	CHECK(!book.Say(1, {}));
	CHECK(!book.Say(0, { BOUGHT }));
	std::vector<std::uint32_t> many;
	for (std::uint32_t i = 0; i < 100; ++i) {
		many.push_back(0xFF000001 + i);
	}
	book.Say(1, many);
	CHECK(book.Entries().size() == HorseBook::MAX_OWNED);
}

// ---- which are ours ----

TEST("horses: a bought one is ours wherever it is, one of the world's stays that however often ridden, a stolen one never")
{
	CHECK(HorseRules::Ours({ .mount = true, .ownerUs = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .lastRidden = true }));  // a hunter's
	CHECK(HorseRules::InUse({ .mount = true, .lastRidden = true }));
	CHECK(!HorseRules::InUse({ .mount = true, .ownerUs = true, .lastRidden = true }));
	CHECK(!HorseRules::InUse({ .mount = true }));
	CHECK(!HorseRules::Ours({ .mount = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .ownerOther = true, .lastRidden = true }));
	CHECK(!HorseRules::Ours({ .ownerUs = true }));
	CHECK(HorseRules::Ours({ .mount = true, .horseFaction = true }));  // a homestead's
	CHECK(HorseRules::Ours({ .mount = true, .given = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .gone = true, .given = true }));  // the quest is yet to come
	CHECK(!HorseRules::Ours({ .mount = true, .horseFaction = true, .ownerOther = true }));
}

TEST("horses: a dead one, a summon and a friend's under us are none of ours")
{
	CHECK(!HorseRules::Ours({ .mount = true, .dead = true, .ownerUs = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .commanded = true, .ownerUs = true, .lastRidden = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .borrowed = true, .ownerUs = true, .lastRidden = true }));
}

// ---- our own reference ----

TEST("horses: ours is out of sight while lent, and the world's while the same one of a friend's is near")
{
	CHECK((HorseRules::ShownAs({ .ours = true }) == Shown::kOurs));
	CHECK((HorseRules::ShownAs({ .ours = true, .friendsNear = true }) == Shown::kOurs));  // two Shadowmeres
	CHECK((HorseRules::ShownAs({ .ours = true, .lent = true }) == Shown::kUnseen));
	CHECK((HorseRules::ShownAs({}) == Shown::kWorld));
	CHECK((HorseRules::ShownAs({ .friendsNear = true }) == Shown::kUnseen));
	CHECK((HorseRules::ShownAs({ .friendsNear = true, .free = false }) == Shown::kWorld));
}

// ---- back to its owner ----

TEST("horses: given back close by it stands where the friend got off, far away where it stood")
{
	CHECK((HorseRules::GoesBack({ .leftFrom = 500.0f, .standsFrom = 900.0f, .outdoors = true }) == Back::kWhereLeft));
	CHECK((HorseRules::GoesBack({ .leftFrom = 50000.0f, .standsFrom = 900.0f, .lastRidden = true, .outdoors = true }) == Back::kStays));
	CHECK((HorseRules::GoesBack({ .leftFrom = std::nullopt, .standsFrom = 900.0f, .lastRidden = true, .outdoors = true }) == Back::kStays));
}

TEST("horses: the one that goes with us comes to our side when we went on without it, a stabled one stays")
{
	CHECK((HorseRules::GoesBack({ .standsFrom = 60000.0f, .lastRidden = true, .outdoors = true }) == Back::kToUs));
	CHECK((HorseRules::GoesBack({ .lastRidden = true, .outdoors = true }) == Back::kToUs));
	CHECK((HorseRules::GoesBack({ .lastRidden = false, .outdoors = true }) == Back::kStays));
}

TEST("horses: never moved indoors, nor from under a quest")
{
	CHECK((HorseRules::GoesBack({ .leftFrom = 500.0f, .lastRidden = true, .outdoors = false }) == Back::kStays));
	CHECK((HorseRules::GoesBack({ .leftFrom = 500.0f, .lastRidden = true, .outdoors = true, .held = true }) == Back::kStays));
}

// ---- borrowing ----

TEST("horses: borrowed by a press, ridden, and given back once we are off for good")
{
	Loan loan;
	CHECK(loan.Press(T0));
	CHECK(!loan.Press(T0 + 1s));  // pressed twice: asked once
	CHECK((loan.Answered(true, T0 + 1s) == Do::kGetOn));
	CHECK((loan.Tick({ .on = false }, T0 + 10s) == Do::kNothing));
	CHECK((loan.Tick({ .on = true }, T0 + 12s) == Do::kNothing));
	CHECK((loan.Tick({ .on = true }, T0 + 500s) == Do::kNothing));
	CHECK((loan.Tick({ .on = false }, T0 + 502s) == Do::kNothing));
	CHECK((loan.Tick({ .on = true }, T0 + 504s) == Do::kNothing));  // up again
	CHECK((loan.Tick({ .on = false }, T0 + 506s) == Do::kNothing));
	CHECK((loan.Tick({ .on = false }, T0 + 507s) == Do::kGiveBack));
	CHECK((loan.Now() == Loan::State::kNone));
	CHECK((loan.Tick({ .on = false }, T0 + 600s) == Do::kNothing));  // once
}

TEST("horses: one we never got on goes back, and so does one that is gone or dies under us")
{
	Loan loan;
	loan.Press(T0);
	loan.Answered(true, T0);
	CHECK((loan.Tick({ .on = false }, T0 + 14s) == Do::kNothing));
	CHECK((loan.Tick({ .on = false }, T0 + 15s) == Do::kGiveBack));
	loan.Press(T0 + 20s);
	loan.Answered(true, T0 + 20s);
	loan.Tick({ .on = true }, T0 + 21s);
	CHECK((loan.Tick({ .on = true, .there = false }, T0 + 22s) == Do::kGiveBack));
}

TEST("horses: a refusal leaves us free to ask again, and a yes too late is given back")
{
	Loan loan;
	loan.Press(T0);
	CHECK((loan.Answered(false, T0 + 1s) == Do::kNothing));
	CHECK(loan.Press(T0 + 2s));
	loan.Tick({}, T0 + 7s);
	CHECK((loan.Now() == Loan::State::kNone));
	CHECK((loan.Answered(true, T0 + 8s) == Do::kGiveBack));
	CHECK((loan.Answered(false, T0 + 9s) == Do::kNothing));
}

TEST("horses: a load or the session's end gives back only what we have")
{
	Loan loan;
	CHECK(!loan.Drop());
	loan.Press(T0);
	CHECK(!loan.Drop());
	loan.Press(T0);
	loan.Answered(true, T0);
	CHECK(loan.Drop());
	CHECK((loan.Now() == Loan::State::kNone));
}

TEST("horses: after a borrowed one our own is the horse that travels with us again")
{
	HorseRules::LastMount last;
	last.Borrowed(BOUGHT);
	last.Borrowed(0xFF00AAAA);  // the first borrowed one, as the second is taken
	const auto back = last.Returned(0xFF00BBBB, 0xFF00BBBB);
	CHECK((back && *back == BOUGHT));
	CHECK(!last.Returned(0xFF00BBBB, 0xFF00BBBB));  // once
	last.Borrowed(BOUGHT);
	CHECK(!last.Returned(SHADOWMERE, 0xFF00BBBB));  // another was ridden since
	last.Borrowed(0);  // had none: none again
	const auto none = last.Returned(0xFF00BBBB, 0xFF00BBBB);
	CHECK((none && *none == 0u));
}

// ---- the server ----

namespace
{
	using MT = Protocol::MessageType;

	std::vector<std::uint8_t> SayHorses(std::vector<std::uint32_t> a_ids) { return Protocol::Encode(Protocol::Horses{ .ids = std::move(a_ids) }); }

	std::optional<Protocol::HorseOwners> NextHorses(Fixture& a_fixture, PeerId a_peer)
	{
		const auto packet = a_fixture.fake->WaitFor(a_peer, Fixture::Type(MT::kHorseOwners));
		return packet ? Protocol::DecodeHorseOwners(*packet) : std::nullopt;
	}
}

TEST("horses: the server says whose each is to everyone and to one who joins later, and a leaver's go with them")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Ben")));
	f.fake->Deliver(1, SayHorses({ SHADOWMERE }));
	const Protocol::HorseOwners adas{ { { 1, SHADOWMERE, 0 } } };
	CHECK(NextHorses(f, 1) == adas);
	CHECK(NextHorses(f, 2) == adas);
	f.fake->Deliver(2, SayHorses({ SHADOWMERE, BOUGHT }));
	const Protocol::HorseOwners both{ { { 1, SHADOWMERE, 0 }, { 2, SHADOWMERE, 0 }, { 2, BOUGHT, 0 } } };
	CHECK(NextHorses(f, 2) == both);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cid")));
	CHECK(NextHorses(f, 3) == both);
	f.fake->Drop(2);
	CHECK(NextHorses(f, 3) == adas);
}

TEST("horses: one is named by the other game's own id, one made as a game ran as it is, and one of a mod it lacks not at all")
{
	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "Horse.esp" };
	const std::vector<std::string> guest{ "Skyrim.esm", "Horse.esp" };
	std::vector<std::string>       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper edge(guest, session);
	const auto            out = FormTranslate::Translate(edge, FormTranslate::Way::kToSession, SayHorses({ SHADOWMERE, 0x01000800, BOUGHT }));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	const auto said = Protocol::DecodeHorses(out.packet);
	REQUIRE(said);
	CHECK((said->ids == std::vector<std::uint32_t>{ SHADOWMERE, 0x02000800, BOUGHT }));
	const auto in = FormTranslate::Translate(edge, FormTranslate::Way::kToLocal,
		Protocol::Encode(Protocol::HorseOwners{ { { 1, BOUGHT, 0 }, { 1, 0x01000900, 0 }, { 2, 0x02000800, 1 } } }));
	REQUIRE(in.kind == FormTranslate::Result::Kind::kChanged);
	const auto heard = Protocol::DecodeHorseOwners(in.packet);
	REQUIRE(heard);
	CHECK((heard->horses == std::vector<Protocol::HorseOwner>{ { 1, BOUGHT, 0 }, { 2, 0x01000800, 1 } }));
}

TEST("horses: ours is named as ours when it lies dead too, a stolen or a friend's never")
{
	CHECK(HorseRules::Named({ .mount = true, .ownerUs = true }));
	CHECK(HorseRules::Named({ .mount = true, .dead = true, .ownerUs = true }));
	CHECK(!HorseRules::Ours({ .mount = true, .dead = true, .ownerUs = true }));  // none to lend
	CHECK(!HorseRules::Named({ .mount = true, .dead = true }));
	CHECK(!HorseRules::Named({ .mount = true, .dead = true, .borrowed = true, .ownerUs = true }));
	CHECK(!HorseRules::Named({ .mount = true, .horseFaction = true, .ownerOther = true }));
}

TEST("horses: a copy of one of the load order is of one of a kind, named with its owner or not")
{
	CHECK(NpcRules::OfLoadOrder({ SHADOWMERE, 0 }));
	CHECK(NpcRules::OfLoadOrder({ SHADOWMERE, 2 }));
	CHECK(!NpcRules::OfLoadOrder({ BOUGHT, 2 }));
}

TEST("horses: named with its owner, one of a plugin goes by that plugin, what is taken from its body too")
{
	const std::vector<std::string> host{ "Skyrim.esm", "A.esp", "Horse.esp" };
	const std::vector<std::string> guest{ "Skyrim.esm", "Horse.esp" };
	std::vector<std::string>       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper edge(guest, session);
	using Way = FormTranslate::Way;

	Protocol::NpcOwners owners;
	owners.owners = { { { 0x02000800, 1 }, 1 }, { { 0x01000900, 1 }, 1 }, { { BOUGHT, 1 }, 1 } };
	const auto in = FormTranslate::Translate(edge, Way::kToLocal, Protocol::Encode(owners));
	REQUIRE(in.kind == FormTranslate::Result::Kind::kChanged);
	const auto heard = Protocol::DecodeNpcOwners(in.packet);
	REQUIRE(heard);
	REQUIRE(heard->owners.size() == 2u);
	CHECK((heard->owners[0].key == Protocol::NpcKey{ 0x01000800, 1 }));
	CHECK((heard->owners[1].key == Protocol::NpcKey{ BOUGHT, 1 }));

	Protocol::LootBatch batch;
	batch.entries = { { .holderId = 0x01000800, .itemId = 0xF, .count = 1, .spawner = 2 }, { .holderId = BOUGHT, .itemId = 0xF, .count = 1, .spawner = 2 } };
	const auto out = FormTranslate::Translate(edge, Way::kToSession, Protocol::Encode(batch, MT::kLoot));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	const auto sent = Protocol::DecodeLootBatch(out.packet);
	REQUIRE(sent);
	CHECK(sent->entries[0].holderId == 0x02000800u);
	CHECK(sent->entries[1].holderId == BOUGHT);
	auto passed = *sent;
	for (auto& move : passed.entries) {
		move.number = 1;
		move.playerId = 2;
	}
	const auto back = FormTranslate::Translate(edge, Way::kToLocal, Protocol::Encode(passed, MT::kRemoteLoot));
	const auto got = Protocol::DecodeLootBatch(back.packet);
	REQUIRE(got);
	CHECK(got->entries[0].holderId == 0x01000800u);
	CHECK(got->entries[1].holderId == BOUGHT);
}
