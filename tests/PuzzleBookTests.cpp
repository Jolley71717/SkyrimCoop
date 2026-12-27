#include "Test.h"

#include "FormTranslate.h"
#include "PuzzleBook.h"
#include "ServerFixture.h"
#include "game/WorldRecordRules.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// How puzzles stand (docs/DESIGN.md, "Puzzles"): the message, the server's book of whole groups (common/PuzzleBook.h) and what the
// server tells whom.

namespace
{
	using MT = Protocol::MessageType;
	using Protocol::PuzzleGroup;
	using Protocol::PuzzlePart;
	using Protocol::Puzzles;
	using Protocol::PuzzleScript;
	using Protocol::PuzzleValue;
	using Take = PuzzleBook::Take;

	constexpr std::uint32_t LEVER = 0x0AA8C3, FIRST = 0x0AA8CB, SECOND = 0x0AA8CC, THIRD = 0x0AA8CD, ELSEWHERE = 0x0AD654, CELL = 0x013A7C;
	constexpr std::uint64_t HOST = 0x4057;

	PuzzlePart Lever(std::int32_t a_solved, std::string a_state = "ready", std::uint32_t a_ref = LEVER)
	{
		return { a_ref, CELL, { { "pillarlever", std::move(a_state), { PuzzleValue::Of("dooropened", false), PuzzleValue::Of("numpillarssolved", a_solved) } } } };
	}
	PuzzlePart Pillar(std::uint32_t a_ref, std::string a_state, bool a_solved)
	{
		return { a_ref, CELL, { { "pillar", std::move(a_state), { PuzzleValue::Of("doonce", true), PuzzleValue::Of("pillarsolved", a_solved) } } } };
	}
	PuzzleGroup Group(std::vector<PuzzlePart> a_parts) { return { std::move(a_parts) }; }

	std::vector<std::uint8_t> Used(PuzzleGroup a_group) { return Protocol::Encode(Puzzles{ .group = std::move(a_group) }, MT::kPuzzles); }
	std::vector<std::uint8_t> Remembered(PuzzleGroup a_group) { return Protocol::Encode(Puzzles{ .record = true, .group = std::move(a_group) }, MT::kPuzzles); }

	std::vector<std::uint8_t> MovedOn(PuzzleGroup a_group) { return Protocol::Encode(Puzzles{ .moved = true, .group = std::move(a_group) }, MT::kPuzzles); }

	std::vector<std::uint8_t> UseOf(std::uint32_t a_ref) { return Protocol::Encode(Protocol::Activation{ .refId = a_ref }); }

	std::vector<Puzzles> WordsIn(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<Puzzles> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kPuzzleWords) {
				if (auto msg = Protocol::DecodePuzzles(packet)) {
					out.push_back(std::move(*msg));
				}
			}
		}
		return out;
	}

	Server::Options Hosted()
	{
		Server::Options options;
		options.hostIdentity = HOST;
		return options;
	}
}

TEST("puzzles: a group comes back from the wire as it was said, each kind of value and its bounds")
{
	Puzzles said{ .playerId = 0, .record = true, .group = Group({ Pillar(FIRST, "position02", true), Lever(2) }) };
	said.group.parts[0].scripts[0].values.push_back(PuzzleValue::Of("::angle_var", -1.25f));
	said.group.parts[0].scripts[0].values.push_back(PuzzleValue::Of("lowest", (std::numeric_limits<std::int32_t>::min)()));
	const auto back = Protocol::DecodePuzzles(Protocol::Encode(said, MT::kPuzzles));
	REQUIRE(back);
	CHECK(*back == said);
	said.record = false;
	said.playerId = 9;
	const auto word = Protocol::DecodePuzzles(Protocol::Encode(said, MT::kPuzzleWords));
	REQUIRE(word);
	CHECK(*word == said);
	const auto packet = Protocol::Encode(said, MT::kPuzzleWords);
	for (std::size_t size = 0; size < packet.size(); ++size) {
		CHECK(!Protocol::DecodePuzzles(std::span{ packet }.first(size)));
	}
	auto longer = packet;
	longer.push_back(0);
	CHECK(!Protocol::DecodePuzzles(longer));
	Puzzles gone{ .playerId = 3, .moved = true, .group = said.group };
	auto    bytes = Protocol::Encode(gone, MT::kPuzzleWords);
	CHECK(Protocol::DecodePuzzles(bytes) == gone);
	bytes[5] = 2;
	CHECK(!Protocol::DecodePuzzles(bytes));
	gone.playerId = 0;
	bytes = Protocol::Encode(gone, MT::kPuzzles);
	CHECK(Protocol::DecodePuzzles(bytes) == gone);
	bytes[1] = 3;
	CHECK(!Protocol::DecodePuzzles(bytes));
}

TEST("puzzles: a name is the same however it is spelled, for a game gives it as it first met it")
{
	auto said = Group({ Lever(2), Pillar(FIRST, "position02", true) });
	auto spelled = said;
	spelled.parts[0].scripts[0].type = "PillarLever";
	spelled.parts[0].scripts[0].state = "READY";
	spelled.parts[0].scripts[0].values[1].name = "NumPillarsSolved";
	spelled.parts[1].scripts[0].values[0].name = "DoOnce";
	CHECK(!Protocol::PuzzleFits(spelled));  // nobody keeps one so
	const auto back = Protocol::DecodePuzzles(Used(spelled));
	REQUIRE(back);
	CHECK(back->group == said);
	CHECK(Protocol::PuzzleName("::DOONCE_var9") == "::doonce_var9");
}

TEST("puzzles: what no game would say is refused whole")
{
	const auto refused = [](auto a_spoil) {
		auto group = Group({ Pillar(FIRST, "position02", true), Lever(2) });
		CHECK(Protocol::PuzzleFits(group));
		a_spoil(group);
		CHECK(!Protocol::PuzzleFits(group));
		CHECK(!Protocol::DecodePuzzles(Used(group)));
		PuzzleBook  book;
		PuzzleGroup whole;
		CHECK(book.Add(group, whole) == Take::kRefused);
		CHECK(book.Fill(group) == Take::kRefused);
	};
	refused([](PuzzleGroup& a_g) { a_g.parts.clear(); });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].ref = 0; });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].ref = FIRST; });  // a thing twice
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts.clear(); });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts.push_back(a_g.parts[1].scripts[0]); });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts[0].type.clear(); });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts[0].state = "a state"; });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts[0].values[0].name = "numpillarssolved"; });
	refused([](PuzzleGroup& a_g) {
		a_g.parts.clear();
		a_g.parts.push_back(Lever(1));
		a_g.parts[0].scripts.push_back(a_g.parts[0].scripts[0]);
		a_g.parts[0].scripts[1].type = "PILLARLEVER";  // the same, spelled otherwise
	});
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts[0].values[0].name.clear(); });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts[0].values[0].kind = 3; });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts[0].values[0].whole = 2; });
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts[0].values[0] = PuzzleValue::Of("turn", std::numeric_limits<float>::infinity()); });
	refused([](PuzzleGroup& a_g) {
		for (std::uint32_t i = 0; i < Protocol::MAX_PUZZLE_PARTS; ++i) {
			a_g.parts.push_back(Lever(0, "", 0x100 + i));
		}
	});
	refused([](PuzzleGroup& a_g) {
		for (int i = 0; i < static_cast<int>(Protocol::MAX_PUZZLE_SCRIPTS); ++i) {
			a_g.parts[0].scripts.push_back({ "script" + std::to_string(i), "", {} });
		}
	});
	refused([](PuzzleGroup& a_g) {
		for (int i = 0; i < static_cast<int>(Protocol::MAX_PUZZLE_VALUES); ++i) {
			a_g.parts[0].scripts[0].values.push_back(PuzzleValue::Of("v" + std::to_string(i), i));
		}
	});
	// within every count, and past what a message holds
	refused([](PuzzleGroup& a_g) {
		a_g.parts.clear();
		for (std::uint32_t p = 1; p <= Protocol::MAX_PUZZLE_PARTS; ++p) {
			PuzzlePart part{ p, 0, { { "script", "", {} } } };
			for (int i = 0; i < static_cast<int>(Protocol::MAX_PUZZLE_VALUES); ++i) {
				part.scripts[0].values.push_back(PuzzleValue::Of(std::string(50, 'v') + std::to_string(i), i));
			}
			a_g.parts.push_back(std::move(part));
		}
	});
	CHECK(Protocol::PuzzleNameFits(std::string(Protocol::MAX_PUZZLE_NAME, 'a')));
	CHECK(!Protocol::PuzzleNameFits(std::string(Protocol::MAX_PUZZLE_NAME + 1, 'a')));
	// a runtime reference is no other game's: read, but never kept
	PuzzleBook  book;
	PuzzleGroup whole;
	CHECK(book.Add(Group({ Lever(1, "ready", 0xFF000801) }), whole) == Take::kRefused);
	CHECK(book.Size() == 0);
}

TEST("puzzle book: groups that share a thing are one, and each thing's newest word is the group's")
{
	PuzzleBook  book;
	PuzzleGroup whole;
	CHECK(book.Add(Group({ Pillar(FIRST, "position02", true), Lever(1) }), whole) == Take::kNews);
	CHECK((whole == Group({ Lever(1), Pillar(FIRST, "position02", true) })));  // by thing
	CHECK(book.Add(Group({ Lever(1), Pillar(FIRST, "position02", true) }), whole) == Take::kSame);
	CHECK(book.Add(Group({ Pillar(SECOND, "position03", true), Lever(2) }), whole) == Take::kNews);
	const auto both = Group({ Lever(2), Pillar(FIRST, "position02", true), Pillar(SECOND, "position03", true) });
	CHECK(whole == both);
	CHECK(book.Size() == 1);
	REQUIRE(book.Find(FIRST));
	CHECK(*book.Find(FIRST) == both);
	CHECK(book.Find(FIRST) == book.Find(LEVER));

	// two of their own, and the use that shows they are one
	CHECK(book.Add(Group({ Pillar(THIRD, "position01", false) }), whole) == Take::kNews);
	CHECK(book.Add(Group({ Lever(0, "ready", ELSEWHERE) }), whole) == Take::kNews);
	CHECK(book.Size() == 3);
	CHECK(book.Add(Group({ Pillar(THIRD, "position02", true), Lever(3) }), whole) == Take::kNews);
	CHECK(book.Size() == 2);
	CHECK(whole.parts.size() == 4);
	REQUIRE(whole.Find(THIRD));
	CHECK(*whole.Find(THIRD) == Pillar(THIRD, "position02", true));
	CHECK(*whole.Find(LEVER) == Lever(3));
	CHECK(book.All().size() == 2);
	CHECK(book.All().back() == whole);  // the newest last

	// one of its things put back: the whole group is no word any more, the other stays
	CHECK(book.Forget(SECOND));
	CHECK(!book.Forget(SECOND));
	CHECK(!book.Find(LEVER));
	CHECK(book.Find(ELSEWHERE));
	CHECK(book.Size() == 1);
}

TEST("puzzle book: a word on a thing keeps what it doesn't say of it")
{
	PuzzleBook  book;
	PuzzleGroup whole;
	CHECK(book.Add(Group({ Lever(2) }), whole) == Take::kNews);
	const auto alone = [](std::string a_state, bool a_opened) {
		return Group({ { LEVER, 0, { { "pillarlever", std::move(a_state), { PuzzleValue::Of("dooropened", a_opened) } }, { "other", "", {} } } } });
	};
	CHECK(book.Add(alone("done", true), whole) == Take::kNews);
	REQUIRE(whole.parts.size() == 1);
	CHECK(whole.parts[0].cell == CELL);
	REQUIRE(whole.parts[0].scripts.size() == 2);
	const auto& lever = whole.parts[0].scripts[1];
	CHECK(lever.state == "done");
	CHECK((lever.values == std::vector{ PuzzleValue::Of("dooropened", true), PuzzleValue::Of("numpillarssolved", 2) }));
	CHECK(book.Add(alone("done", true), whole) == Take::kSame);
	CHECK(PuzzleHas(whole.parts[0], alone("done", true).parts[0]));
	CHECK(!PuzzleHas(whole.parts[0], alone("ready", true).parts[0]));
	CHECK(!PuzzleHas(whole.parts[0], alone("done", false).parts[0]));
	CHECK(!PuzzleHas(alone("done", true).parts[0], whole.parts[0]));
}

TEST("puzzle book: the host's record fills in only what the session has no word on, and the book is bounded")
{
	PuzzleBook  book{ 2 };
	PuzzleGroup whole;
	CHECK(book.Add(Group({ Pillar(FIRST, "position02", true), Lever(1) }), whole) == Take::kNews);
	CHECK(book.Fill(Group({ Pillar(SECOND, "position03", true), Lever(3) })) == Take::kSame);  // the lever is the session's
	CHECK(!book.Find(SECOND));
	CHECK(*book.Find(LEVER)->Find(LEVER) == Lever(1));
	CHECK(book.Fill(Group({ Lever(4, "ready", ELSEWHERE) })) == Take::kNews);
	CHECK(book.Add(Group({ Pillar(THIRD, "", false) }), whole) == Take::kFull);
	CHECK(book.Fill(Group({ Pillar(THIRD, "", false) })) == Take::kFull);
	CHECK(book.Add(Group({ Pillar(THIRD, "", false), Lever(2) }), whole) == Take::kNews);  // of a group kept already
	CHECK(book.Size() == 2);

	// a word by which a group would grow past one message is not taken, and what was kept stays
	PuzzleBook big;
	for (std::uint32_t i = 0; i + 1 < Protocol::MAX_PUZZLE_PARTS; ++i) {
		CHECK(big.Add(Group({ Pillar(0x100 + i, "", true), Lever(static_cast<std::int32_t>(i)) }), whole) == Take::kNews);
	}
	CHECK(big.Find(LEVER)->parts.size() == Protocol::MAX_PUZZLE_PARTS);
	CHECK(big.Add(Group({ Pillar(0x200, "", true), Lever(99) }), whole) == Take::kTooBig);
	REQUIRE(big.Find(LEVER));
	CHECK(big.Size() == 1);
	CHECK(big.Find(LEVER)->parts.size() == Protocol::MAX_PUZZLE_PARTS);
	CHECK(big.Find(0x100));
	CHECK(!big.Find(0x200));
	book.Clear();
	CHECK(book.Size() == 0);
	CHECK(!book.Find(LEVER));
}

TEST("puzzle book: a group one of whose things is used waits until a word on that thing comes, and keeps the others' words")
{
	PuzzleBook  book;
	PuzzleGroup whole;
	CHECK(book.Add(Group({ Pillar(FIRST, "position02", true), Lever(1) }), whole) == Take::kNews);
	CHECK(book.Add(Group({ Pillar(SECOND, "position03", true), Lever(2) }), whole) == Take::kNews);
	book.Unsay(ELSEWHERE);  // of no group
	CHECK(book.Size() == 1);
	book.Unsay(FIRST);
	const auto each = [&] {
		int count = 0;
		book.Each([&](const PuzzleGroup&) { ++count; });
		return count;
	};
	CHECK(book.Size() == 0);
	CHECK(book.All().empty());
	CHECK(each() == 0);
	CHECK(!book.Find(LEVER));
	CHECK(book.Has(LEVER));
	CHECK(book.Fill(Group({ Lever(7) })) == Take::kSame);  // a record's older word doesn't come in its place
	book.Unsay(SECOND);
	CHECK(book.Add(Group({ Pillar(SECOND, "position01", false), Lever(1) }), whole) == Take::kWaits);
	CHECK(book.Size() == 0);
	CHECK(book.Add(Group({ Pillar(FIRST, "position02", true), Lever(1) }), whole) == Take::kNews);  // what it said before is news again
	CHECK((whole == Group({ Lever(1), Pillar(FIRST, "position02", true), Pillar(SECOND, "position01", false) })));
	CHECK(each() == 1);
	CHECK(book.All().size() == 1);
	book.Unsay(FIRST);
	CHECK((book.ForgetEach([](const PuzzleGroup& a_g) { return a_g.Find(LEVER) != nullptr; }).size() == 3));
	CHECK(!book.Has(LEVER));
}

TEST("puzzle book: a thing used by two waits for the word of who used it last")
{
	PuzzleBook  book;
	PuzzleGroup whole;
	CHECK(book.Add(Group({ Pillar(FIRST, "position02", true), Lever(1) }), whole, 5) == Take::kNews);
	book.Unsay(FIRST, 5);
	book.Unsay(FIRST, 6);
	CHECK(!book.Stands(Pillar(FIRST, "position02", true)));
	CHECK(book.Stands(Lever(1)));  // not used itself
	CHECK(!book.Stands(Lever(2)));
	CHECK(!book.Stands(Pillar(SECOND, "position02", true)));
	CHECK(book.Add(Group({ Pillar(FIRST, "position03", true), Lever(2) }), whole, 5) == Take::kWaits);
	CHECK(!book.Find(LEVER));
	CHECK(book.Add(Group({ Pillar(FIRST, "position01", true), Lever(3) }), whole, 6) == Take::kNews);
	CHECK((*book.Find(LEVER) == Group({ Lever(3), Pillar(FIRST, "position01", true) })));
	CHECK(book.Stands(Pillar(FIRST, "position01", true)));
}

TEST("puzzle book: each player has a share of it, of what they said last, and a word past it takes nothing from the others")
{
	PuzzleBook  book{ 100, 2, 1000 };
	PuzzleGroup whole;
	CHECK(book.Add(Group({ Lever(1, "ready", 0x100) }), whole, 5) == Take::kNews);
	CHECK(book.Add(Group({ Lever(1, "ready", 0x101) }), whole, 5) == Take::kNews);
	CHECK(book.Add(Group({ Lever(2, "ready", 0x100) }), whole, 5) == Take::kNews);  // one of theirs again: now the newer
	CHECK(book.Size() == 2);
	CHECK(book.Add(Group({ Lever(1, "ready", 0x106) }), whole, 5) == Take::kNews);
	CHECK(!book.Has(0x101));
	CHECK(book.Has(0x100));
	CHECK(book.Add(Group({ Lever(1, "ready", 0x102) }), whole, 6) == Take::kNews);
	CHECK(book.Add(Group({ Lever(1, "ready", 0x103) }), whole) == Take::kNews);  // the host's record has none
	CHECK(book.Add(Group({ Lever(1, "ready", 0x104) }), whole) == Take::kNews);
	CHECK(book.Add(Group({ Lever(1, "ready", 0x105) }), whole) == Take::kNews);
	CHECK(book.Size() == 6);
	CHECK(book.Add(Group({ Lever(2, "ready", 0x102) }), whole, 5) == Take::kNews);  // another's thing, which they used: theirs now
	CHECK(!book.Has(0x100));
	CHECK(book.Has(0x106));
	CHECK(book.Size() == 5);

	const auto one = Protocol::PuzzleBytes(Group({ Lever(1) }));
	PuzzleBook bytes{ 100, 50, 2 * one };
	CHECK(bytes.Add(Group({ Lever(1, "ready", 0x100) }), whole, 5) == Take::kNews);
	CHECK(bytes.Add(Group({ Lever(1, "ready", 0x101) }), whole, 5) == Take::kNews);
	CHECK(bytes.Add(Group({ Lever(1, "ready", 0x102) }), whole, 5) == Take::kNews);
	CHECK(!bytes.Has(0x100));
	CHECK(bytes.Size() == 2);
	CHECK(bytes.Add(Group({ Lever(1, "ready", 0x103) }), whole, 6) == Take::kNews);
	CHECK(bytes.Size() == 3);
	PuzzleBook small{ 100, 50, one - 1 };
	CHECK(small.Add(Group({ Lever(1) }), whole, 5) == Take::kFull);

	PuzzleBook full{ 2, 2, 10000 };
	CHECK(full.Add(Group({ Lever(1, "ready", 0x100) }), whole, 5) == Take::kNews);
	CHECK(full.Add(Group({ Lever(1, "ready", 0x101) }), whole, 6) == Take::kNews);
	CHECK(full.Add(Group({ Lever(1, "ready", 0x102) }), whole, 7) == Take::kFull);  // none of it is theirs
	CHECK(full.Add(Group({ Lever(1, "ready", 0x102) }), whole, 6) == Take::kNews);
	CHECK(full.Has(0x100));
	CHECK(!full.Has(0x101));
}

TEST("puzzle book: a thing that moved on with no use holds its group back, and is of it no more once another of it is used")
{
	PuzzleBook  book;
	PuzzleGroup whole;
	REQUIRE(book.Add(Group({ Pillar(FIRST, "position02", true), Lever(1) }), whole, 1) == Take::kNews);
	CHECK(!book.Moved(Lever(2)));                       // not how it stood: an older look
	CHECK(!book.Moved(Lever(1, "ready", ELSEWHERE)));  // none of ours
	CHECK(book.Find(FIRST) != nullptr);
	CHECK(book.Moved(Lever(1)));
	CHECK(!book.Moved(Lever(1)));  // once
	CHECK(book.Find(FIRST) == nullptr);
	CHECK(book.All().empty());
	REQUIRE(book.Kept(LEVER) != nullptr);
	CHECK(book.Kept(LEVER)->cell == CELL);
	auto again = book;
	// The pillar alone, used after: the lever isn't told with it, for nobody knows how it stands.
	again.Unsay(FIRST, 2);
	CHECK(again.Add(Group({ Pillar(FIRST, "position03", false) }), whole, 2) == Take::kNews);
	CHECK((whole == Group({ Pillar(FIRST, "position03", false) })));
	CHECK(!again.Has(LEVER));
	// Said again with the pillar, whoever says it: in force.
	book.Unsay(FIRST, 2);
	CHECK(book.Add(Group({ Pillar(FIRST, "position03", false), Lever(0) }), whole, 2) == Take::kNews);
	CHECK((*book.Find(LEVER) == Group({ Lever(0), Pillar(FIRST, "position03", false) })));
	// Used after it moved on: it waits for that player's word, as ever.
	REQUIRE(book.Moved(Lever(0)));
	book.Unsay(LEVER, 1);
	CHECK(book.Add(Group({ Pillar(FIRST, "position01", false) }), whole, 2) == Take::kWaits);
	CHECK(book.Has(LEVER));
}

TEST("puzzle uses: a group follows a use of one of its things for as long as a game may take to say it")
{
	using namespace std::chrono_literals;
	const PuzzleUses::Clock::time_point start{ 100h };
	const auto                          group = Group({ Lever(1), Pillar(FIRST, "", true) });
	PuzzleUses                          uses;
	CHECK(!uses.Follows(group, start));
	uses.Used(ELSEWHERE, start);
	CHECK(!uses.Follows(group, start));
	uses.Used(FIRST, start);
	CHECK(uses.Follows(group, start));
	CHECK(uses.Follows(group, start + 35s));
	CHECK(!uses.Follows(group, start + 36s));
	for (std::uint32_t i = 1; i <= PuzzleUses::MOST; ++i) {
		uses.Used(0x1000 + i, start + 40s);
	}
	uses.Used(LEVER, start + 41s);
	CHECK(!uses.Follows(group, start + 41s));  // no room till the others are old
	uses.Used(LEVER, start + 80s);
	CHECK(uses.Follows(group, start + 80s));
}

TEST("puzzles: a group goes to a game that has all its things, and not at all to one that lacks one")
{
	using FormTranslate::Way;
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "A.esp" }, {});
	const Names guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp" }, {});
	Names       session;
	FormIds::Extend(session, guest);
	FormIds::Extend(session, host);
	const FormIds::Mapper hostEdge(host, session);
	const FormIds::Mapper guestEdge(guest, session);
	CHECK(FormTranslate::CarriesForms(MT::kPuzzles));
	CHECK(FormTranslate::CarriesForms(MT::kPuzzleWords));
	auto of = Lever(1, "ready", 0x02000010);
	of.cell = 0x02000099;
	const auto out = FormTranslate::Translate(hostEdge, Way::kToSession, Used(Group({ Pillar(0x20, "", true), of })));
	CHECK(Protocol::PeekType(out.packet) == MT::kPuzzles);
	const auto there = Protocol::DecodePuzzles(out.packet);
	REQUIRE(there);
	CHECK(there->group.parts[0].ref == 0x20u);
	CHECK(there->group.parts[1].ref == 0x01000010u);
	CHECK(there->group.parts[1].cell == 0x01000099u);
	// the guest lacks B.esp, 02 in the session: a cell of it is none, a thing of it takes the whole group with it
	auto far = Lever(1, "ready", 0x20);
	far.cell = 0x02000099;
	const auto in = FormTranslate::Translate(guestEdge, Way::kToLocal, Protocol::Encode(Puzzles{ .group = Group({ far }) }, MT::kPuzzleWords));
	REQUIRE(Protocol::DecodePuzzles(in.packet));
	CHECK(Protocol::DecodePuzzles(in.packet)->group.parts[0].cell == 0u);
	CHECK(FormTranslate::Translate(guestEdge, Way::kToLocal,
			  Protocol::Encode(Puzzles{ .group = Group({ Pillar(0x21, "", true), Lever(1, "ready", 0x02000010) }) }, MT::kPuzzleWords))
			  .kind == FormTranslate::Result::Kind::kDrop);
}

TEST("puzzle server: a use's group goes to the others whole with all it belongs to, and to whoever joins or loads")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, UseOf(FIRST));
	f.fake->Deliver(1, Used(Group({ Pillar(FIRST, "position02", true), Lever(1) })));
	f.fake->Deliver(2, UseOf(SECOND));
	f.fake->Deliver(2, Used(Group({ Pillar(SECOND, "position03", true), Lever(2) })));
	f.fake->Deliver(2, Used(Group({ Pillar(SECOND, "position03", true), Lever(2) })));  // said again: nothing new
	REQUIRE(f.fake->Settle());
	const auto both = Group({ Lever(2), Pillar(FIRST, "position02", true), Pillar(SECOND, "position03", true) });
	const auto bo = WordsIn(f.fake->Take(2));
	REQUIRE(bo.size() == 1);
	CHECK(bo[0].playerId == 1u);
	CHECK(bo[0].group.parts.size() == 2);
	const auto ada = WordsIn(f.fake->Take(1));
	REQUIRE(ada.size() == 1);
	CHECK(ada[0].playerId == 2u);
	CHECK(ada[0].group == both);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto cy = WordsIn(f.fake->Take(3));
	REQUIRE(cy.size() == 1);
	CHECK(cy[0].playerId == 0u);
	CHECK(cy[0].group == both);
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskRefStates }.Data());
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(1)).size() == 1);
}

TEST("puzzle server: the host's record fills in, a friend's is ignored, and what was put back or is another world's is forgotten")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(2, Remembered(Group({ Lever(4, "ready", ELSEWHERE) })));
	f.fake->Deliver(2, UseOf(FIRST));
	f.fake->Deliver(2, Used(Group({ Pillar(FIRST, "position02", true), Lever(1) })));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Remembered(Group({ Pillar(SECOND, "position03", true), Lever(3) })));  // the session has a word on that lever
	f.fake->Deliver(1, Remembered(Group({ Lever(2, "ready", ELSEWHERE) })));
	REQUIRE(f.fake->Settle());
	const auto bo = WordsIn(f.fake->Take(2));
	REQUIRE(bo.size() == 1);
	CHECK(bo[0].playerId == 0u);
	CHECK((bo[0].group == Group({ Lever(2, "ready", ELSEWHERE) })));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostForgot{ { FIRST } }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto cy = WordsIn(f.fake->Take(3));
	REQUIRE(cy.size() == 1);
	CHECK((cy[0].group == Group({ Lever(2, "ready", ELSEWHERE) })));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 8 }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(4)).empty());
}

TEST("puzzle server: a puzzle's state follows a use, and after one it is told to nobody until it is said")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	const auto word = Group({ Lever(1), Pillar(FIRST, "position02", true) });
	f.fake->Deliver(1, Used(word));
	f.fake->Deliver(1, UseOf(ELSEWHERE));
	f.fake->Deliver(1, Used(word));
	f.fake->Deliver(2, UseOf(FIRST));  // another's use is not theirs
	f.fake->Deliver(1, Used(word));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(2)).empty());
	f.fake->Deliver(1, UseOf(FIRST));
	f.fake->Deliver(1, Used(word));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(2)).size() == 1);

	f.fake->Deliver(2, UseOf(LEVER));  // and nothing of it is said
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(3)).empty());
	f.fake->Deliver(2, Used(Group({ Lever(2) })));
	REQUIRE(f.fake->Settle());
	const auto cy = WordsIn(f.fake->Take(3));
	REQUIRE(cy.size() == 1);
	CHECK((cy[0].group == Group({ Lever(2), Pillar(FIRST, "position02", true) })));
}

TEST("puzzle server: a gate opened with no use after the last is told shut to nobody any more, neither who is here nor who joins")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	const auto say = [&] {
		f.fake->Deliver(2, UseOf(LEVER));
		f.fake->Deliver(2, Used(Group({ Lever(1, "shut") })));
		REQUIRE(f.fake->Settle());
		for (PeerId peer = 1; peer <= 3; ++peer) {
			(void)f.fake->Take(peer);
		}
	};
	std::uint32_t sequence = 0;
	const auto    stand = [&](PeerId a_peer, std::uint32_t a_cell) {
		Protocol::PlayerState state;
		state.cell = a_cell;
		state.worldspace = a_cell == 0 ? 0x3C : 0;
		state.sequence = ++sequence;
		f.fake->Deliver(a_peer, Protocol::Encode(state));
		REQUIRE(f.fake->Settle());
	};
	say();
	f.fake->Deliver(1, MovedOn(Group({ Lever(1, "open") })));  // no word of the session's
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(2)).empty());
	f.fake->Deliver(1, MovedOn(Group({ Lever(1, "shut") })));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(1)).empty());
	const auto bo = WordsIn(f.fake->Take(2));
	REQUIRE(bo.size() == 1);
	CHECK(bo[0].moved);
	CHECK(bo[0].playerId == 1u);
	CHECK((bo[0].group == Group({ Lever(1, "shut") })));
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(4)).empty());

	// A friend's game may say so of a place the host isn't in, and not of one the host sees for themselves.
	say();
	stand(1, CELL);
	f.fake->Deliver(3, MovedOn(Group({ Lever(1, "shut") })));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(2)).empty());
	f.fake->Deliver(1, MovedOn(Group({ Lever(1, "shut") })));  // they do
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(2)).size() == 1);
	say();
	stand(1, 0);
	f.fake->Deliver(3, MovedOn(Group({ Lever(1, "shut") })));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(2)).size() == 1);
	CHECK(WordsIn(f.fake->Take(3)).empty());
}

TEST("puzzle server: a player past their share is still passed on, and their oldest is told no more")
{
	auto options = Hosted();
	options.puzzlesEach = 2;
	Fixture f{ options };
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	for (std::uint32_t ref = 0x100; ref < 0x103; ++ref) {
		f.fake->Deliver(1, UseOf(ref));
		f.fake->Deliver(1, Used(Group({ Lever(1, "ready", ref) })));
	}
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(2)).size() == 3);
	f.fake->Deliver(2, UseOf(0x103));
	f.fake->Deliver(2, Used(Group({ Lever(1, "ready", 0x103) })));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(1)).size() == 1);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto told = WordsIn(f.fake->Take(3));
	CHECK(told.size() == 3);
	CHECK(std::ranges::none_of(told, [](const auto& a_word) { return a_word.group.Find(0x100) != nullptr; }));
}

TEST("puzzle server: a word from before another's newer use of the same thing doesn't stand for theirs")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, UseOf(FIRST));
	f.fake->Deliver(1, Used(Group({ Lever(1), Pillar(FIRST, "position02", true) })));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, UseOf(FIRST));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(2, UseOf(FIRST));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, Used(Group({ Lever(2), Pillar(FIRST, "position03", true) })));
	REQUIRE(f.fake->Settle());
	CHECK(WordsIn(f.fake->Take(2)).empty());
	f.fake->Deliver(2, Used(Group({ Lever(3), Pillar(FIRST, "position01", true) })));
	REQUIRE(f.fake->Settle());
	const auto told = WordsIn(f.fake->Take(1));
	REQUIRE(told.size() == 1);
	CHECK((told[0].group == Group({ Lever(3), Pillar(FIRST, "position01", true) })));
}

TEST("puzzle server: a game that says them faster than its budget is not passed on")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	f.fake->Deliver(1, UseOf(LEVER));
	for (std::int32_t i = 0; i < 200; ++i) {
		f.fake->Deliver(1, Used(Group({ Lever(i) })));
	}
	REQUIRE(f.fake->Settle());
	const auto passed = WordsIn(f.fake->Take(2)).size();
	CHECK(passed >= 16);
	CHECK(passed < 100);
}

TEST("world record: puzzles are kept as groups, owed until made, and told whole or not at all")
{
	using WorldRecordRules::Record;
	constexpr std::uint32_t NEXT = 0x013A7D;
	const auto all = [](std::uint32_t) { return true; };
	Record     record;
	CHECK(record.Note(Group({ Pillar(FIRST, "position02", true), Lever(1) })));
	CHECK(!record.Empty());
	CHECK(record.Puzzles() == 1);
	CHECK(record.Owed() == 0);
	CHECK(!record.Note(Group({ Lever(1) }), true));  // so here already
	CHECK(record.Owed() == 0);
	auto far = Pillar(SECOND, "position03", true);
	far.cell = NEXT;
	const auto owed = Group({ Lever(2), far });
	CHECK(record.Note(owed, true));
	CHECK(record.Owed() == 1);
	CHECK((record.CellsOwed().size() == 2));
	CHECK(*record.FindPuzzle(LEVER)->Find(LEVER) == Lever(1));  // this world's stays as it is
	CHECK(*record.FindPuzzle(LEVER, true)->Find(LEVER) == Lever(2));

	auto said = record.Tell(all);
	REQUIRE(said.puzzles.size() == 1);  // this world's older word on the lever is not said beside it
	CHECK(said.puzzles[0] == owed);
	CHECK(said.owedPuzzles == said.puzzles);
	said = record.Tell([](std::uint32_t a_cell) { return a_cell == CELL; });
	CHECK(said.puzzles.empty());  // the pillar's cell is not as it was left: nor is the lever said
	CHECK(said.kept == 1);

	// the cell of one of its things put back: the group is forgotten whole, the session's stays owed
	const auto gone = record.ForgetMade(CELL);
	CHECK(gone.size() == 2);
	CHECK(record.FindPuzzle(FIRST) == nullptr);
	CHECK(record.OwedPuzzlesOf(gone) == std::vector{ owed });
	CHECK(record.OwedPuzzlesOf(std::vector{ ELSEWHERE }).empty());

	// made here: no longer owed
	CHECK(record.Note(owed));
	CHECK(record.Owed() == 0);
	CHECK(record.FindPuzzle(SECOND) != nullptr);
	CHECK(record.Note(Group({ Lever(3) }), true));
	CHECK(record.ForgetOwed(NEXT) == 0);
	CHECK(record.ForgetOwed(CELL) == 1);
	CHECK(record.Note(Group({ Lever(3) }), true));
	record.DropOwedPuzzle(LEVER);
	CHECK(record.Owed() == 0);
	CHECK(record.Puzzles() == 1);
	record.Clear();
	CHECK(record.Empty());
	CHECK(!record.Note(Group({ Lever(3, "ready", 0xFF000801) })));
	CHECK(record.Empty());
}

TEST("world record: a use of a thing leaves its group out until it is said, and what was owed to it is not made")
{
	using WorldRecordRules::Record;
	Record record;
	CHECK(record.Note(Group({ Pillar(FIRST, "position02", true), Lever(1) })));
	CHECK(record.Note(Group({ Lever(4, "ready", ELSEWHERE) }), true));
	record.PuzzleUsed(FIRST);
	record.PuzzleUsed(ELSEWHERE);
	CHECK(record.Puzzles() == 0);
	CHECK(record.Owed() == 0);
	CHECK(record.Tell([](std::uint32_t) { return true; }).puzzles.empty());
	CHECK(!record.HasPuzzle(Group({ Lever(1) })));
	CHECK(!record.PuzzleStood(Pillar(FIRST, "position02", true)));
	CHECK(record.PuzzleStood(Lever(1)));  // which nobody used
	CHECK(!record.PuzzleStood(Lever(2)));
	CHECK(!record.PuzzleStood(Lever(4, "ready", ELSEWHERE)));
	CHECK(record.Note(Group({ Pillar(FIRST, "position01", false) })));
	CHECK(record.HasPuzzle(Group({ Lever(1), Pillar(FIRST, "position01", false) })));
	record.PuzzleUsed(FIRST);
	CHECK(record.ForgetMade(CELL).size() == 2);  // put back, waiting or not
	CHECK(record.Note(Group({ Lever(1) })));
	CHECK(record.Puzzles() == 1);
	record.DropPuzzles();
	CHECK(record.Puzzles() == 0);
}

TEST("world record: a thing that moved on with no use is remembered no more, nor owed")
{
	WorldRecordRules::Record record;
	REQUIRE(record.Note(Group({ Lever(1, "shut") })));
	record.PuzzleMoved(Lever(1, "open"));
	CHECK(record.Puzzles() == 1);
	record.PuzzleMoved(Lever(1, "shut"));
	CHECK(record.Puzzles() == 0);
	CHECK(!record.PuzzleStood(Lever(1, "shut")));
	REQUIRE(record.Note(Group({ Lever(1, "shut", ELSEWHERE) }), true));
	record.PuzzleMoved(Lever(1, "open", ELSEWHERE));
	CHECK(record.OwedPuzzlesOf(std::vector<std::uint32_t>{ ELSEWHERE }).size() == 1);
	record.PuzzleMoved(Lever(1, "shut", ELSEWHERE));
	CHECK(record.OwedPuzzlesOf(std::vector<std::uint32_t>{ ELSEWHERE }).empty());
}

TEST("world record: one with no puzzle is written as before there were any, so an older mod still reads it")
{
	using WorldRecordRules::Record;
	const auto same = [](std::uint32_t a_id) { return std::optional{ a_id }; };
	Record     record;
	record.world = 7;
	record.Note(Protocol::RefState{ .refId = 0x10, .open = Protocol::RefState::kYes, .cell = CELL });
	CHECK(record.SaveVersion() == 3);
	auto bytes = record.Save(record.SaveVersion());
	REQUIRE(Record::Load(bytes, same, 3));
	CHECK(Record::Load(bytes, same, 3)->Doors() == 1);
	bytes.insert(bytes.end(), 4, 0);
	CHECK(record.Save(4) == bytes);  // but for the puzzles' count
	record.Note(Group({ Lever(1) }));
	CHECK(record.SaveVersion() == 4);
	CHECK(Record::Load(record.Save(record.SaveVersion()), same, 4)->Puzzles() == 1);
}

TEST("world record: puzzles come back from the co-save, by the load order as it is now, and a spoiled one is no record")
{
	using WorldRecordRules::Record;
	const auto same = [](std::uint32_t a_id) { return std::optional{ a_id }; };
	Record     record;
	record.world = 7;
	record.Note(Group({ Pillar(FIRST, "position02", true), Lever(1) }));
	record.Note(Group({ Lever(5, "ready", 0x02000010), Pillar(0x20, "", true) }));
	record.Note(Group({ Lever(2) }), true);
	const auto bytes = record.Save();
	const auto back = Record::Load(bytes, same);
	REQUIRE(back);
	CHECK(back->Save() == bytes);
	CHECK(back->Puzzles() == 3);
	CHECK(back->Owed() == 1);
	CHECK(*back->FindPuzzle(FIRST) == *record.FindPuzzle(FIRST));
	const auto moved = Record::Load(bytes, [](std::uint32_t a_id) { return a_id >> 24 == 2 ? std::nullopt : std::optional{ a_id }; });
	REQUIRE(moved);
	CHECK(moved->Puzzles() == 2);
	CHECK(moved->FindPuzzle(0x20) == nullptr);  // its lever's plugin is gone, and it goes with it
	for (std::size_t size = 0; size < bytes.size(); ++size) {
		CHECK(!Record::Load(std::span{ bytes }.first(size), same));
	}
	auto bad = bytes;
	const auto first = bytes.size() - Protocol::Encode(Puzzles{ .group = Group({ Lever(2) }) }, MT::kPuzzles).size() + 2 - 5;
	REQUIRE(bad[first] == 1);  // the last one's owed
	bad[first] = 2;
	CHECK(!Record::Load(bad, same));
	bad = bytes;
	++bad[first + 1];  // its length
	CHECK(!Record::Load(bad, same));
}
