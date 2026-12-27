#include "Test.h"

#include "FormTranslate.h"
#include "PuzzleBook.h"
#include "ServerFixture.h"
#include "game/WorldRecordRules.h"

#include <cmath>
#include <limits>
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
		return { a_ref, CELL, { { "PillarLever", std::move(a_state), { PuzzleValue::Of("doorOpened", false), PuzzleValue::Of("numPillarsSolved", a_solved) } } } };
	}
	PuzzlePart Pillar(std::uint32_t a_ref, std::string a_state, bool a_solved)
	{
		return { a_ref, CELL, { { "Pillar", std::move(a_state), { PuzzleValue::Of("doOnce", true), PuzzleValue::Of("pillarSolved", a_solved) } } } };
	}
	PuzzleGroup Group(std::vector<PuzzlePart> a_parts) { return { std::move(a_parts) }; }

	std::vector<std::uint8_t> Used(PuzzleGroup a_group) { return Protocol::Encode(Puzzles{ .group = std::move(a_group) }, MT::kPuzzles); }
	std::vector<std::uint8_t> Remembered(PuzzleGroup a_group) { return Protocol::Encode(Puzzles{ .record = true, .group = std::move(a_group) }, MT::kPuzzles); }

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
	refused([](PuzzleGroup& a_g) { a_g.parts[1].scripts[0].values[0].name = "numPillarsSolved"; });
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
			a_g.parts[0].scripts.push_back({ "Script" + std::to_string(i), "", {} });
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
			PuzzlePart part{ p, 0, { { "Script", "", {} } } };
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
		return Group({ { LEVER, 0, { { "PillarLever", std::move(a_state), { PuzzleValue::Of("doorOpened", a_opened) } }, { "Other", "", {} } } } });
	};
	CHECK(book.Add(alone("done", true), whole) == Take::kNews);
	REQUIRE(whole.parts.size() == 1);
	CHECK(whole.parts[0].cell == CELL);
	REQUIRE(whole.parts[0].scripts.size() == 2);
	const auto& lever = whole.parts[0].scripts[1];
	CHECK(lever.state == "done");
	CHECK((lever.values == std::vector{ PuzzleValue::Of("doorOpened", true), PuzzleValue::Of("numPillarsSolved", 2) }));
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

	// a group that grows past one message is forgotten whole
	PuzzleBook big;
	for (std::uint32_t i = 0; i + 1 < Protocol::MAX_PUZZLE_PARTS; ++i) {
		CHECK(big.Add(Group({ Pillar(0x100 + i, "", true), Lever(static_cast<std::int32_t>(i)) }), whole) == Take::kNews);
	}
	CHECK(big.Find(LEVER)->parts.size() == Protocol::MAX_PUZZLE_PARTS);
	CHECK(big.Add(Group({ Pillar(0x200, "", true), Lever(99) }), whole) == Take::kTooBig);
	CHECK(big.Size() == 0);
	CHECK(!big.Find(LEVER));
	CHECK(!big.Find(0x100));
	book.Clear();
	CHECK(book.Size() == 0);
	CHECK(!book.Find(LEVER));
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
	f.fake->Deliver(1, Used(Group({ Pillar(FIRST, "position02", true), Lever(1) })));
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

TEST("puzzle server: a game that says them faster than its budget is not passed on")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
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
