#include "Test.h"

#include "FormTranslate.h"
#include "SourceTree.h"
#include "ServerFixture.h"
#include "UseMarkBook.h"
#include "game/WorldRecordRules.h"

#include <algorithm>

// The pieces uses switched or moved, kept for who joins or loads (docs/DESIGN.md, "What a use did"): the book
// (common/UseMarkBook.h), the messages, the server, and the host's world's record of them (src/game/WorldRecordRules.h).

namespace
{
	using MT = Protocol::MessageType;
	using Protocol::UseEffect;
	using Protocol::UseMark;
	using Take = UseMarkBook::Take;
	using WorldRecordRules::Record;

	constexpr std::uint32_t WALL = 0x00020001, PILLAR = 0x00020002, GATE = 0x00020003, CELL = 0x00013A7C, OTHER = 0x00013A7D;
	constexpr std::uint64_t HOST = 0x4057;

	UseEffect Switched(std::uint32_t a_ref, bool a_on, bool a_quest = false)
	{
		return UseEffect{ .ref = a_ref, .what = a_on ? UseEffect::kEnable : UseEffect::kDisable, .atMs = 0, .event = {}, .cell = CELL, .quest = a_quest };
	}
	// Whether this world's piece played that animation last.
	bool Has(const Record& a_record, std::uint32_t a_ref, std::string a_event)
	{
		return a_record.Has({ .ref = a_ref, .event = std::move(a_event) }).Says();
	}
	UseEffect Played(std::uint32_t a_ref, std::string a_event, bool a_quest = false)
	{
		return UseEffect{ .ref = a_ref, .what = UseEffect::kAnim, .atMs = 0, .event = std::move(a_event), .cell = CELL, .quest = a_quest };
	}
	UseMark Mark(std::uint32_t a_ref, std::uint8_t a_on, std::string a_event = {}, std::uint32_t a_cell = CELL)
	{
		return UseMark{ .ref = a_ref, .cell = a_cell, .on = a_on, .event = std::move(a_event) };
	}

	std::vector<UseMark> MarksIn(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<UseMark> out;
		for (const auto& packet : a_packets) {
			if (const auto msg = Protocol::DecodeUseMarks(packet)) {
				out.insert(out.end(), msg->marks.begin(), msg->marks.end());
			}
		}
		return out;
	}
	std::vector<std::uint8_t> Uses(std::vector<UseEffect> a_effects)
	{
		return Protocol::Encode(Protocol::UseEffects{ .playerId = 0, .seq = 1, .mechanism = GATE, .effects = std::move(a_effects) });
	}
	std::vector<std::uint8_t> HostMarks(std::vector<UseMark> a_marks) { return Protocol::Encode(Protocol::UseMarks{ std::move(a_marks) }, MT::kHostMarks); }

	Server::Options Hosted()
	{
		Server::Options options;
		options.hostIdentity = HOST;
		return options;
	}

	std::optional<std::uint32_t> Same(std::uint32_t a_id) { return a_id; }
}

TEST("use marks: the last word on each part of a piece stands, said oldest first")
{
	UseMarkBook book;
	CHECK(book.Add(Switched(WALL, false)) == Take::kNews);
	CHECK(book.Add(Played(PILLAR, "Trigger01")) == Take::kNews);
	CHECK(book.Add(Played(PILLAR, "Trigger02")) == Take::kNews);
	CHECK(book.Add(Played(PILLAR, "Trigger02")) == Take::kSame);
	CHECK(book.Add(Played(WALL, "Fall")) == Take::kNews);
	CHECK((book.All() == std::vector{ Mark(PILLAR, UseMark::kUnknown, "Trigger02"), Mark(WALL, UseMark::kDisabled, "Fall") }));
	CHECK(book.Add(Switched(WALL, true)) == Take::kNews);
	CHECK(book.Find(WALL) == Mark(WALL, UseMark::kEnabled, "Fall"));
	// A word with no cell keeps the one known.
	CHECK(book.Add(Mark(WALL, UseMark::kDisabled, {}, 0)) == Take::kNews);
	CHECK(book.Find(WALL)->cell == CELL);
	book.Forget(WALL);
	CHECK(!book.Find(WALL));
	CHECK(book.Size() == 1u);
}

TEST("use marks: nothing is kept of no reference, a runtime one or a word that says nothing, nor past the most")
{
	UseMarkBook book{ 2 };
	CHECK(book.Add(Mark(0, UseMark::kEnabled)) == Take::kRefused);
	CHECK(book.Add(Mark(0xFF000800, UseMark::kEnabled)) == Take::kRefused);
	CHECK(book.Add(Mark(WALL, UseMark::kUnknown)) == Take::kRefused);
	CHECK(book.Add(Mark(WALL, UseMark::kEnabled)) == Take::kNews);
	CHECK(book.Add(Mark(PILLAR, UseMark::kEnabled)) == Take::kNews);
	CHECK(book.Add(Mark(GATE, UseMark::kEnabled)) == Take::kFull);
	CHECK(book.Add(Mark(WALL, UseMark::kDisabled)) == Take::kNews);  // one it holds goes on
}

TEST("use marks: a piece a quest holds is not kept, and what was kept of that part is true no more")
{
	UseMarkBook book;
	(void)book.Add(Switched(WALL, true));
	(void)book.Add(Played(WALL, "Rise"));
	CHECK(book.Add(Switched(WALL, false, true)) == Take::kRefused);
	CHECK(book.Find(WALL) == Mark(WALL, UseMark::kUnknown, "Rise"));
	(void)book.Add(Played(WALL, "Fall", true));
	CHECK(book.Size() == 0u);
	(void)book.Add(Switched(PILLAR, false, true));
	CHECK(book.Size() == 0u);
}

TEST("use marks: the host's record fills in only the parts there is no word on")
{
	UseMarkBook book;
	UseMark     news;
	(void)book.Add(Switched(WALL, false));
	CHECK(book.Fill(Mark(WALL, UseMark::kEnabled, "Rise"), news) == Take::kNews);
	CHECK(news == Mark(WALL, UseMark::kUnknown, "Rise"));
	CHECK(book.Find(WALL) == Mark(WALL, UseMark::kDisabled, "Rise"));
	CHECK(book.Fill(Mark(WALL, UseMark::kEnabled, "Fall"), news) == Take::kSame);
	CHECK(book.Fill(Mark(PILLAR, UseMark::kEnabled), news) == Take::kNews);
	CHECK(news == Mark(PILLAR, UseMark::kEnabled));
}

TEST("use marks: they go in batches and are read back; a malformed one is none")
{
	std::vector<UseMark> many;
	for (std::uint32_t i = 1; i <= Protocol::MAX_USE_MARK_BATCH + 1; ++i) {
		many.push_back(Mark(0x100 + i, UseMark::kDisabled, "Fall"));
	}
	const auto packets = Protocol::UseMarkBatches(many, MT::kUseMarks);
	REQUIRE(packets.size() == 2u);
	CHECK(Protocol::PeekType(packets[0]) == MT::kUseMarks);
	CHECK(MarksIn(packets) == many);
	CHECK(Protocol::UseMarkBatches({}, MT::kUseMarks).empty());
	CHECK(!Protocol::DecodeUseMarks(Protocol::Encode(Protocol::UseMarks{}, MT::kUseMarks)));
	CHECK(!Protocol::DecodeUseMarks(HostMarks({ Mark(0, UseMark::kEnabled) })));
	CHECK(!Protocol::DecodeUseMarks(HostMarks({ Mark(WALL, UseMark::kUnknown) })));
	CHECK(!Protocol::DecodeUseMarks(HostMarks({ Mark(WALL, 3) })));
	auto bad = HostMarks({ Mark(WALL, UseMark::kEnabled) });
	REQUIRE(Protocol::DecodeUseMarks(bad));
	bad.push_back(0);
	CHECK(!Protocol::DecodeUseMarks(bad));
	bad.resize(bad.size() - 2);
	CHECK(!Protocol::DecodeUseMarks(bad));
	bad = HostMarks(many);
	bad[1] = static_cast<std::uint8_t>(Protocol::MAX_USE_MARK_BATCH + 1);
	CHECK(!Protocol::DecodeUseMarks(bad));
}

TEST("server: one who joins later is told what uses switched and moved, but not a quest's; so is one who asks again")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(1, Uses({ Switched(WALL, false), Played(PILLAR, "Trigger01"), Switched(GATE, false, true) }));
	f.fake->Deliver(2, Uses({ Played(PILLAR, "Trigger02") }));
	REQUIRE(f.fake->Settle());
	CHECK(MarksIn(f.fake->Take(2)).empty());  // told as it happened (kRemoteUseEffects)
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const std::vector kept{ Mark(WALL, UseMark::kDisabled), Mark(PILLAR, UseMark::kUnknown, "Trigger02") };
	CHECK(MarksIn(f.fake->Take(3)) == kept);
	(void)f.fake->Take(1);
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskRefStates }.Data());
	REQUIRE(f.fake->Settle());
	CHECK(MarksIn(f.fake->Take(1)) == kept);  // a load took its own from its world too
}

TEST("server: the host's record of moved pieces fills in, a friend's is ignored, and what was put back is forgotten")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(2, HostMarks({ Mark(GATE, UseMark::kDisabled) }));
	f.fake->Deliver(2, Uses({ Switched(WALL, false) }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	f.fake->Deliver(1, HostMarks({ Mark(WALL, UseMark::kEnabled), Mark(PILLAR, UseMark::kUnknown, "Trigger01") }));
	REQUIRE(f.fake->Settle());
	CHECK((MarksIn(f.fake->Take(2)) == std::vector{ Mark(PILLAR, UseMark::kUnknown, "Trigger01") }));
	CHECK(MarksIn(f.fake->Take(1)).empty());
	// Of a piece known in part, the part that was not.
	f.fake->Deliver(1, HostMarks({ Mark(WALL, UseMark::kEnabled, "Rise") }));
	REQUIRE(f.fake->Settle());
	CHECK((MarksIn(f.fake->Take(2)) == std::vector{ Mark(WALL, UseMark::kUnknown, "Rise") }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostForgot{ { WALL } }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	CHECK((MarksIn(f.fake->Take(3)) == std::vector{ Mark(PILLAR, UseMark::kUnknown, "Trigger01") }));
	// Another character: the last world's pieces are the session's no more.
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 8 }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	CHECK(MarksIn(f.fake->Take(4)).empty());
}

TEST("world record: moved pieces are kept, owed until made, told by their cell and go with its reset")
{
	Record record;
	record.Note(Mark(WALL, UseMark::kDisabled));
	record.Note(Mark(WALL, UseMark::kUnknown, "Fall"));
	record.Note(Mark(PILLAR, UseMark::kUnknown, "Trigger01"), true);
	record.Note(Mark(GATE, UseMark::kEnabled, {}, OTHER));
	record.Note(Mark(0xFF000800, UseMark::kEnabled));
	record.Note(Mark(0x5, UseMark::kUnknown));
	CHECK(record.Marks() == 3u);
	CHECK(record.Owed() == 1u);
	CHECK(!record.Empty());
	CHECK((record.CellsOwed() == std::vector<std::uint32_t>{ CELL }));
	CHECK(record.CellsNamed().size() == 2u);
	// What it played last is not played again, unless it is only owed.
	CHECK(Has(record, WALL, "Fall"));
	CHECK(!Has(record, WALL, "Rise"));
	CHECK(!Has(record, PILLAR, "Trigger01"));
	const auto said = record.Tell([](std::uint32_t a_cell) { return a_cell == CELL; });
	CHECK((said.marks == std::vector{ Mark(WALL, UseMark::kDisabled, "Fall"), Mark(PILLAR, UseMark::kUnknown, "Trigger01") }));
	CHECK((said.owedMarks == std::vector{ Mark(PILLAR, UseMark::kUnknown, "Trigger01") }));
	CHECK(said.kept == 1u);
	record.DropMark(Mark(WALL, UseMark::kEnabled));  // that part, whatever it said
	CHECK(record.FindMark(WALL)->mark == Mark(WALL, UseMark::kUnknown, "Fall"));
	CHECK((record.ForgetMade(CELL) == std::vector<std::uint32_t>{ WALL }));
	CHECK(record.FindMark(PILLAR) != nullptr);  // owed: made once the cell is in
	CHECK(record.ForgetOwed(CELL) == 1u);
	CHECK(record.Marks() == 1u);
	record.Clear();
	CHECK(record.Empty());
}

TEST("world record: each part of a piece is owed on its own, and what this world has already is not")
{
	Record record;
	record.world = 7;
	record.Note(Mark(WALL, UseMark::kDisabled));
	record.Note(Mark(WALL, UseMark::kDisabled, "Fall"), true);
	REQUIRE(record.FindMark(WALL));
	CHECK(record.FindMark(WALL)->Of(true) == Mark(WALL, UseMark::kUnknown, "Fall"));
	CHECK(record.FindMark(WALL)->Of(false) == Mark(WALL, UseMark::kDisabled));
	CHECK(!Has(record, WALL, "Fall"));
	CHECK((record.Tell([](std::uint32_t) { return true; }).owedMarks == std::vector{ Mark(WALL, UseMark::kUnknown, "Fall") }));
	const auto back = Record::Load(record.Save(), Same);
	REQUIRE(back);
	CHECK(back->FindMark(WALL)->Of(true) == Mark(WALL, UseMark::kUnknown, "Fall"));
	// A reset takes what this world had, not what it is owed; coming there alone, the other way round.
	auto reset = record;
	CHECK((reset.ForgetMade(CELL) == std::vector<std::uint32_t>{ WALL }));
	REQUIRE(reset.FindMark(WALL));
	CHECK(reset.FindMark(WALL)->mark == Mark(WALL, UseMark::kUnknown, "Fall"));
	CHECK(record.ForgetOwed(CELL) == 1u);
	REQUIRE(record.FindMark(WALL));
	CHECK(record.FindMark(WALL)->mark == Mark(WALL, UseMark::kDisabled));
	CHECK(record.Owed() == 0u);
	// Owed, then made; said again by the session, it is this world's still.
	record.Note(Mark(WALL, UseMark::kUnknown, "Fall"), true);
	record.Note(Mark(WALL, UseMark::kUnknown, "Fall"));
	CHECK(Has(record, WALL, "Fall"));
	CHECK(record.Has(Mark(WALL, UseMark::kDisabled, "Fall")) == Mark(WALL, UseMark::kDisabled, "Fall"));
	CHECK(record.Has(Mark(WALL, UseMark::kEnabled, "Rise")).Says() == false);
	record.Note(Mark(WALL, UseMark::kDisabled, "Fall"), true);
	CHECK(record.Owed() == 0u);
	record.Note(Mark(PILLAR, UseMark::kUnknown, "Trigger01"), true);
	record.DropMark(Mark(PILLAR, UseMark::kUnknown, "Trigger01"));
	CHECK(!record.FindMark(PILLAR));
}

TEST("world record: moved pieces are saved and loaded; a record from before them is read; a bad one is not")
{
	Record record;
	record.world = 7;
	record.Note(Mark(WALL, UseMark::kDisabled, "Fall"));
	record.Note(Mark(PILLAR, UseMark::kUnknown, std::string(Protocol::MAX_ANIM_EVENT, 'x')), true);
	const auto bytes = record.Save();
	const auto back = Record::Load(bytes, Same);
	REQUIRE(back);
	CHECK(back->Marks() == 2u);
	REQUIRE(back->FindMark(WALL));
	CHECK(back->FindMark(WALL)->mark == Mark(WALL, UseMark::kDisabled, "Fall"));
	CHECK(!back->FindMark(WALL)->owed);
	CHECK(back->FindMark(PILLAR)->owed);
	CHECK(back->FindMark(PILLAR)->mark.event.size() == Protocol::MAX_ANIM_EVENT);
	// One whose plugin is gone is left out.
	const auto less = Record::Load(bytes, [](std::uint32_t a_id) { return a_id == WALL ? std::nullopt : std::optional{ a_id }; });
	REQUIRE(less);
	CHECK(less->Marks() == 1u);
	for (std::size_t cut = 1; cut < bytes.size(); ++cut) {
		CHECK(!Record::Load(std::span{ bytes }.first(bytes.size() - cut), Same));
	}
	auto bad = bytes;
	bad[8 + 4 + 4 + 4 + 4 + 8] = 3;  // the world, no doors, no traps, no areas, two pieces: the first's reference and cell, then `on`
	CHECK(!Record::Load(bad, Same));
	bad = bytes;
	bad[8 + 4 + 4 + 4 + 4 + 9] = 4;  // which parts are owed: one there is none of
	CHECK(!Record::Load(bad, Same));
}

TEST("world record: versions 1, 2 and 3 are read; the trigger areas of a save are carried through as they are")
{
	Record record;
	record.world = 7;
	record.Note(Protocol::RefState{ .refId = 0x10, .open = Protocol::RefState::kYes, .cell = CELL });
	const auto number = [](std::vector<std::uint8_t>& a_to, std::uint32_t a_value) {
		for (int shift = 0; shift < 32; shift += 8) {
			a_to.push_back(static_cast<std::uint8_t>(a_value >> shift));
		}
	};
	auto one = record.Save();
	one.resize(one.size() - 8);  // version 1 ends with the traps
	auto two = one;
	for (const auto value : { 2u, 0x01000030u, CELL, 0x31u, 0x02000099u }) {
		number(two, value);  // version 2: two areas set off
	}
	auto three = two;
	number(three, 0);  // version 3: and the pieces
	CHECK(!Record::Load(one, Same, 0));
	CHECK(!Record::Load(three, Same, 4));
	CHECK(!Record::Load(one, Same));
	CHECK(!Record::Load(two, Same));
	CHECK(!Record::Load(three, Same, 2));
	const auto first = Record::Load(one, Same, 1);
	REQUIRE(first);
	CHECK(first->Doors() == 1u);
	CHECK(first->Save() == record.Save());
	const auto second = Record::Load(two, Same, 2);
	REQUIRE(second);
	CHECK(second->Doors() == 1u);
	CHECK(second->Save() == three);
	const auto third = Record::Load(three, Same);
	REQUIRE(third);
	CHECK(third->Save() == three);
	// By the load order as it is now: an area whose plugin is gone is left out, one whose cell's is keeps no cell.
	const auto moved = Record::Load(three, [](std::uint32_t a_id) { return a_id >> 24 == 2 ? std::nullopt : std::optional{ a_id >> 24 == 1 ? a_id + 0x04000000 : a_id }; });
	REQUIRE(moved);
	auto want = one;
	for (const auto value : { 2u, 0x05000030u, CELL, 0x31u, 0u, 0u }) {
		number(want, value);
	}
	CHECK(moved->Save() == want);
	const auto gone = Record::Load(three, [](std::uint32_t a_id) { return a_id >> 24 == 1 ? std::nullopt : std::optional{ a_id }; });
	REQUIRE(gone);
	CHECK(gone->Save().size() == three.size() - Record::AREA_BYTES);
	auto many = one;
	number(many, static_cast<std::uint32_t>(Record::MAX_AREAS) + 1);
	many.resize(many.size() + (Record::MAX_AREAS + 1) * Record::AREA_BYTES + 4);
	CHECK(!Record::Load(many, Same));
}

TEST("use marks: named by their plugin on the wire, left out where the other side lacks it")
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
	for (const auto type : { MT::kHostMarks, MT::kUseMarks }) {
		CHECK(FormTranslate::CarriesForms(type));
	}
	const auto out = FormTranslate::Translate(hostEdge, Way::kToSession,
		HostMarks({ Mark(0x02000010, UseMark::kDisabled, {}, 0x02000099), Mark(0xFF000010, UseMark::kEnabled) }));
	CHECK(Protocol::PeekType(out.packet) == MT::kHostMarks);
	CHECK((MarksIn({ out.packet }) == std::vector{ Mark(0x01000010, UseMark::kDisabled, {}, 0x01000099) }));
	// The guest lacks B.esp (session 02): its piece is left out, its cell is none, and a batch of nothing else is not sent.
	const auto in = FormTranslate::Translate(guestEdge, Way::kToLocal,
		Protocol::Encode(Protocol::UseMarks{ { Mark(0x02000010, UseMark::kDisabled), Mark(0x20, UseMark::kUnknown, "Fall", 0x02000099) } }, MT::kUseMarks));
	CHECK((MarksIn({ in.packet }) == std::vector{ Mark(0x20, UseMark::kUnknown, "Fall", 0) }));
	CHECK(FormTranslate::Translate(guestEdge, Way::kToLocal, Protocol::Encode(Protocol::UseMarks{ { Mark(0x02000010, UseMark::kDisabled) } }, MT::kUseMarks)).kind ==
		  FormTranslate::Result::Kind::kDrop);
	auto effect = Switched(0x20, false);
	effect.cell = 0x02000099;
	const auto use = FormTranslate::Translate(guestEdge, Way::kToLocal,
		Protocol::Encode(Protocol::UseEffects{ .playerId = 1, .seq = 1, .mechanism = 0x30, .effects = { effect } }, MT::kRemoteUseEffects));
	const auto used = Protocol::DecodeUseEffects(use.packet);
	REQUIRE(used);
	CHECK(used->effects[0].cell == 0u);
}

TEST("use marks: in the game, no word of the host's last world is made, what waits goes with its world, and a pillar is not turned twice")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto files = SourceTree::Code(*root, "src");
	const auto has = [&](std::string_view a_text) { return std::ranges::any_of(files, [&](const auto& a_file) { return a_file.second.contains(a_text); }); };
	CHECK(has("DecodeUseMarks(a_data); msg && welcomed && !WorldRecord::OldWorld()"));
	CHECK(has("msg->playerId != playerId && !WorldRecord::OldWorld()) {\n\t\t\t\t\tWorldObjects::HeardEffects"));
	CHECK(has("mirror.Clear();\n\t\t\twaitingMarks.Clear();"));
	CHECK(has("again.Clear();\n\t\twaitingMarks.Clear();\n\t\taskAgain"));
	CHECK(has("if (const auto has = WorldRecord::Has(mark); has.Says())"));
	CHECK(has("!cell->IsAttached() || mirror.Awaits(a_mark.ref)"));
	CHECK(has("if (Traps::IsTrap(ref) || QuestHolds(ref))"));
}
