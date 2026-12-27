#include "Test.h"

#include "FormTranslate.h"
#include "SourceTree.h"
#include "ServerFixture.h"
#include "UseMarkBook.h"
#include "game/RefRules.h"
#include "game/UseRules.h"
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

	std::vector<std::uint8_t> Changes(std::vector<UseEffect> a_effects)
	{
		return Protocol::Encode(Protocol::UseEffects{ .playerId = 0, .seq = 0, .mechanism = 0, .effects = std::move(a_effects) }, MT::kPieceChanges);
	}
	// What a game says after reading that kept piece enabled or not at a time (src/game/WorldObjects.cpp, FollowPieces).
	std::vector<std::vector<std::uint8_t>> Look(UseRules::PieceWatch& a_watch, UseRules::PieceSays& a_says, bool a_disabled, std::uint8_t a_kept, UseRules::Clock::time_point a_at)
	{
		a_watch.Begin();
		if (a_watch.Read(WALL, a_disabled, a_kept, a_at)) {
			a_says.Add(Switched(WALL, !a_disabled), a_at);
		}
		a_watch.End();
		std::vector<std::vector<std::uint8_t>> out;
		for (const auto& batch : a_says.Due(false, a_at)) {
			out.push_back(Protocol::Encode(batch, MT::kPieceChanges));
		}
		return out;
	}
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

TEST("world record: versions 1 to 4 are read; the trigger areas of a save are carried through as they are")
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
	one.resize(one.size() - 12);  // version 1 ends with the traps
	auto two = one;
	for (const auto value : { 2u, 0x01000030u, CELL, 0x31u, 0x02000099u }) {
		number(two, value);  // version 2: two areas set off
	}
	auto three = two;
	number(three, 0);  // version 3: and the pieces
	auto four = three;
	number(four, 0);  // version 4: and how puzzles stand
	CHECK(!Record::Load(one, Same, 0));
	CHECK(!Record::Load(four, Same, 5));
	CHECK(!Record::Load(three, Same));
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
	CHECK(second->Save() == four);
	const auto third = Record::Load(three, Same, 3);
	REQUIRE(third);
	CHECK(third->Save() == four);
	const auto fourth = Record::Load(four, Same);
	REQUIRE(fourth);
	CHECK(fourth->Save() == four);
	// By the load order as it is now: an area whose plugin is gone is left out, one whose cell's is keeps no cell.
	const auto moved = Record::Load(four, [](std::uint32_t a_id) { return a_id >> 24 == 2 ? std::nullopt : std::optional{ a_id >> 24 == 1 ? a_id + 0x04000000 : a_id }; });
	REQUIRE(moved);
	auto want = one;
	for (const auto value : { 2u, 0x05000030u, CELL, 0x31u, 0u, 0u, 0u }) {
		number(want, value);
	}
	CHECK(moved->Save() == want);
	const auto gone = Record::Load(four, [](std::uint32_t a_id) { return a_id >> 24 == 1 ? std::nullopt : std::optional{ a_id }; });
	REQUIRE(gone);
	CHECK(gone->Save().size() == four.size() - Record::AREA_BYTES);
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
	for (const auto type : { MT::kHostMarks, MT::kUseMarks, MT::kPieceMarks }) {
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
	const auto followed = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(Protocol::UseMarks{ { Mark(0x01000010, UseMark::kUnknown, "Close") } }, MT::kPieceMarks));
	CHECK(Protocol::PeekType(followed.packet) == MT::kPieceMarks);
	CHECK((MarksIn({ followed.packet }) == std::vector{ Mark(0x02000010, UseMark::kUnknown, "Close") }));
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

TEST("server: a piece used, then moved back by itself a minute later: who joins gets it as it is now")
{
	using namespace std::chrono_literals;
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(1, Uses({ Switched(WALL, false), Played(GATE, "Open") }));
	UseRules::PieceWatch watch;
	UseRules::PieceSays  says;
	const auto           start = UseRules::Clock::time_point{} + 1h;
	CHECK(Look(watch, says, true, UseMark::kDisabled, start).empty());
	CHECK(Look(watch, says, true, UseMark::kDisabled, start + 30s).empty());
	CHECK(Look(watch, says, false, UseMark::kDisabled, start + 60s).empty());  // back: said in a moment
	const auto said = Look(watch, says, false, UseMark::kEnabled, start + 62s);
	REQUIRE(said.size() == 1);
	f.fake->Deliver(1, said[0]);
	f.fake->Deliver(1, Changes({ Played(GATE, "Close") }));
	REQUIRE(f.fake->Settle());
	const auto told = f.fake->Take(2);  // those here are told both: one who has the piece loaded leaves the animation to its script
	CHECK((MarksIn(told) == std::vector{ Mark(WALL, UseMark::kEnabled), Mark(GATE, UseMark::kUnknown, "Close") }));
	CHECK(std::ranges::count_if(told, [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kPieceMarks; }) == 2);
	CHECK(std::ranges::count_if(told, [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kUseMarks; }) == 0);
	f.fake->Deliver(2, Changes({ Switched(WALL, true), Played(GATE, "Close") }));  // seen in another game too: no news
	REQUIRE(f.fake->Settle());
	CHECK(MarksIn(f.fake->Take(1)).empty());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	CHECK((MarksIn(f.fake->Take(3)) == std::vector{ Mark(WALL, UseMark::kEnabled), Mark(GATE, UseMark::kUnknown, "Close") }));
	// One no use ever moved is not kept, and a quest's is kept no more.
	f.fake->Deliver(2, Changes({ Switched(PILLAR, false), Switched(WALL, false, true) }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	CHECK((MarksIn(f.fake->Take(4)) == std::vector{ Mark(GATE, UseMark::kUnknown, "Close") }));
	CHECK(MarksIn(f.fake->Take(1)).empty());
}

TEST("server: a piece moved back unseen, and the host loads: what it reads replaces the session's word, in its own world too")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(1, Uses({ Switched(WALL, false) }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	// The load: its record says disabled, the piece in memory is enabled (WorldRecord::Frame).
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(1, HostMarks({ Mark(WALL, UseMark::kEnabled) }));
	f.fake->Deliver(1, Changes({ Switched(WALL, true) }));
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskRefStates }.Data());
	REQUIRE(f.fake->Settle());
	CHECK((MarksIn(f.fake->Take(1)) == std::vector{ Mark(WALL, UseMark::kEnabled) }));  // no old word back that would switch it off
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	CHECK((MarksIn(f.fake->Take(2)) == std::vector{ Mark(WALL, UseMark::kEnabled) }));
}

TEST("followed piece: a gate opened by a friend's use while the host is away, then closed by its script, is closed as the host comes")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	f.fake->Deliver(2, Uses({ Played(GATE, "Open") }));
	f.fake->Deliver(2, Changes({ Played(GATE, "Close") }));
	REQUIRE(f.fake->Settle());
	// The host's game, the gate not loaded: the use's animation waits and is owed (WorldObjects, Later), then the later one.
	UseMarkBook waiting;
	Record      record;
	CHECK(waiting.Add(Mark(GATE, UseMark::kUnknown, "Open")) == UseMarkBook::Take::kNews);
	record.Note(Mark(GATE, UseMark::kUnknown, "Open"), true);
	const auto heard = MarksIn(f.fake->Take(1));
	REQUIRE(heard.size() == 1);
	CHECK(UseRules::TakesFollowed(false, true, true));
	(void)waiting.Add(heard[0]);
	record.Note(heard[0], true);
	CHECK((waiting.All() == std::vector{ Mark(GATE, UseMark::kUnknown, "Close") }));
	REQUIRE(record.FindMark(GATE));
	CHECK(record.FindMark(GATE)->Of(true) == Mark(GATE, UseMark::kUnknown, "Close"));
	// Loaded there, its own script closes it: not a second time. One whose older word waits still takes the newer.
	CHECK(!UseRules::TakesFollowed(true, false, true));
	CHECK(UseRules::TakesFollowed(true, true, true));
	CHECK(UseRules::TakesFollowed(false, false, true));
}

TEST("piece watch: what a friend's own script switches as the piece loads or against the session's word is not said; the host's is")
{
	using namespace std::chrono_literals;
	const auto           now = UseRules::Clock::time_point{} + 1h;
	UseRules::PieceWatch watch;
	watch.Begin();
	(void)watch.Read(WALL, false, UseMark::kUnknown, now);
	watch.End();
	CHECK(!watch.MaySay(WALL, false, now + 4s));
	CHECK(watch.MaySay(WALL, true, now));
	CHECK(watch.MaySay(WALL, false, now + 5s));
	watch.Made(Mark(WALL, UseMark::kDisabled), now + 60s);
	CHECK(!watch.MaySay(WALL, false, now + 64s));
	CHECK(watch.MaySay(WALL, true, now + 64s));
	CHECK(watch.MaySay(WALL, false, now + 65s));
	watch.Begin();
	CHECK(watch.Read(WALL, false, UseMark::kUnknown, now + 61s));  // made disabled: enabled again is a change
	watch.End();
	watch.Made(Mark(WALL, UseMark::kUnknown, "Fall"), now + 70s);  // an animation holds no switching back
	CHECK(watch.MaySay(WALL, false, now + 71s));
	CHECK(!watch.MaySay(GATE, false, now + 71s));  // not loaded
}

TEST("piece flips: two games whose scripts want a piece otherwise stop saying it, and it is said again once it has rested")
{
	using namespace std::chrono_literals;
	using By = UseRules::PieceFlips::By;
	auto                 now = UseRules::Clock::time_point{} + 1h;
	UseRules::PieceFlips on;   // its script enables the piece whenever it is disabled
	UseRules::PieceFlips off;  // ... and the other's disables it
	int                  said = 0;
	bool                 going = off.Note(WALL, true, By::kSelf, false, now);
	while (going && said < 100) {
		++said;
		now += 3s;
		(void)on.Note(WALL, true, By::kWord, false, now);
		going = on.Note(WALL, false, By::kSelf, false, now);
		if (!going) {
			break;
		}
		++said;
		now += 3s;
		(void)off.Note(WALL, false, By::kWord, false, now);
		going = off.Note(WALL, true, By::kSelf, false, now);
	}
	CHECK(said == 4);
	CHECK(on.Log(WALL));
	CHECK(!on.Log(WALL));
	CHECK(on.Log(GATE));
	CHECK(on.Note(GATE, true, By::kSelf, false, now));  // each piece on its own
	CHECK(on.Note(WALL, true, By::kSelf, false, now + 61s));
	CHECK(off.Note(WALL, true, By::kSelf, false, now + 61s));
	// At rest for a minute, the next switching is a first one again, not an opposite one.
	UseRules::PieceFlips rested;
	CHECK(rested.Note(WALL, true, By::kSelf, false, now));
	bool way = false;
	for (int i = 0; i < 4; ++i, way = !way) {
		CHECK(rested.Note(WALL, way, By::kSelf, false, now + 61s + i * 1s));
	}
	CHECK(!rested.Note(WALL, way, By::kSelf, false, now + 65s));
	// The same way each time, as a use's gate that a timer shuts in every game: never stopped.
	UseRules::PieceFlips timer;
	for (int i = 0; i < 20; ++i) {
		CHECK(timer.Note(GATE, true, By::kSelf, false, now + i * 2s));
	}
}

TEST("piece flips: once a piece switched back and forth rests, the host says how it is in its world, once")
{
	using namespace std::chrono_literals;
	using By = UseRules::PieceFlips::By;
	const auto                                        start = UseRules::Clock::time_point{} + 1h;
	const std::vector<std::pair<std::uint32_t, bool>> none;
	UseRules::PieceFlips                              host;  // its script disables the wall, a friend's enables it
	const auto nothing = [](std::uint32_t) { return false; };
	const auto fight = [&](UseRules::Clock::time_point a_at) {
		bool said = true;
		for (int i = 0; i < 5; ++i) {
			said = host.Note(WALL, i % 2 == 0, i % 2 == 0 ? By::kSelf : By::kWord, false, a_at + i * 1s);
		}
		return said;
	};
	CHECK(!fight(start));  // the session was told enabled last, and it is disabled here
	CHECK(host.Rested(start + 63s, nothing) == none);
	CHECK(host.Note(GATE, true, By::kSelf, false, start + 64s));  // another piece's change meanwhile loses nothing
	CHECK((host.Rested(start + 64s, nothing) == std::vector<std::pair<std::uint32_t, bool>>{ { WALL, true } }));
	CHECK(host.Rested(start + 200s, nothing) == none);
	CHECK(!fight(start + 300s));
	CHECK(host.Rested(start + 400s, nothing) == none);  // once: a slow script of a friend's would begin it anew each time
	host.Clear();
	CHECK(!fight(start));
	host.Used(WALL);  // a use's word is newer
	CHECK(host.Rested(start + 100s, nothing) == none);
	host.Clear();
	CHECK(!fight(start));
	host.Used(WALL);  // a friend's use while the host is out of its cell, owed to this world (WorldObjects::Later): newer too
	CHECK(host.Rested(start + 64s, nothing) == none);
	CHECK(host.Rested(start + 300s, nothing) == none);
	host.Clear();
	CHECK(!fight(start));  // a switching said by a friend waits, the host standing in the cell
	CHECK(host.Rested(start + 64s, [](std::uint32_t a_ref) { return a_ref == WALL; }) == none);
	CHECK(host.Rested(start + 300s, nothing) == none);
	CHECK(!fight(start + 400s));  // ... which was no saying of ours: a later rest is said
	CHECK(host.Rested(start + 500s, [](std::uint32_t a_ref) { return a_ref == GATE; }).size() == 1);
	host.Clear();
	CHECK(!fight(start));
	CHECK(!host.Note(WALL, false, By::kWord, false, start + 5s));  // it stands as the session says
	CHECK(host.Rested(start + 100s, nothing) == none);
}

TEST("piece flips: switchings while a friend's use is being made are not counted")
{
	using namespace std::chrono_literals;
	using By = UseRules::PieceFlips::By;
	const auto           start = UseRules::Clock::time_point{} + 1h;
	UseRules::PieceFlips flips;
	for (int i = 0; i < 20; ++i) {
		CHECK(flips.Note(WALL, i % 2 == 0, By::kSelf, true, start + i * 1s));
	}
	// ... but how it stands is known: the next one the same way is no opposite one.
	CHECK(flips.Note(WALL, false, By::kSelf, false, start + 21s));
	for (int i = 0; i < 3; ++i) {
		CHECK(flips.Note(WALL, i % 2 == 0, By::kSelf, false, start + 22s + i * 1s));
	}
	CHECK(!flips.Note(WALL, false, By::kSelf, false, start + 25s));
}

TEST("piece watch: who comes to a gate between a use and its script's later animation has that one made; who saw the use does not")
{
	using namespace std::chrono_literals;
	const auto           now = UseRules::Clock::time_point{} + 1h;
	UseRules::PieceWatch watch;
	const auto           scan = [&](bool a_gate, UseRules::Clock::time_point a_at) {
		watch.Begin();
		if (a_gate) {
			(void)watch.Read(GATE, false, UseMark::kUnknown, a_at);
		}
		watch.End();
	};
	const auto takes = [&] { return UseRules::TakesFollowed(true, false, watch.Lived(GATE)); };
	scan(true, now);
	watch.Made(Mark(GATE, UseMark::kUnknown, "Open"), now + 1s);  // the session's word, as we came in
	CHECK(takes());
	watch.Live(GATE);  // a use, with the gate loaded here: its script runs here
	CHECK(!takes());
	scan(true, now + 2s);
	CHECK(!takes());
	scan(false, now + 3s);  // we left
	scan(true, now + 4s);
	CHECK(takes());
	watch.Live(GATE);
	watch.Clear();  // a load
	CHECK(takes());
}

TEST("piece watch: a change is read against the last read, or first against this world's record when that may be trusted")
{
	using namespace std::chrono_literals;
	const auto           now = UseRules::Clock::time_point{} + 1h;
	UseRules::PieceWatch watch;
	watch.Begin();
	CHECK(watch.Read(WALL, false, UseMark::kDisabled, now));  // changed while nobody looked
	CHECK(!watch.Read(GATE, true, UseMark::kDisabled, now));
	CHECK(!watch.Read(PILLAR, true, UseMark::kUnknown, now));  // a friend's game: its own record may be old
	watch.End();
	CHECK(!watch.Settled(WALL, now + 4s));  // it is loading: its script may pose it
	CHECK(watch.Settled(WALL, now + 5s));
	CHECK(!watch.Settled(0x00020009, now + 5s));
	watch.Set(Mark(GATE, UseMark::kEnabled));  // made so here
	watch.Set(Mark(GATE, UseMark::kUnknown, "Open"));
	watch.Begin();
	CHECK(!watch.Read(GATE, false, UseMark::kEnabled, now + 1s));
	CHECK(watch.Read(PILLAR, false, UseMark::kUnknown, now + 1s));
	watch.End();  // the wall not read: unloaded
	CHECK(!watch.Settled(WALL, now + 10s));
	watch.Begin();
	CHECK(!watch.Read(WALL, true, UseMark::kUnknown, now + 10s));
	watch.End();
}

TEST("piece says: the newest of each part, together, and not while a friend's use is being made")
{
	using namespace std::chrono_literals;
	const auto          now = UseRules::Clock::time_point{} + 1h;
	UseRules::PieceSays says;
	says.Add(Switched(WALL, false), now);
	says.Add(Played(WALL, "Rise"), now);
	says.Add(Switched(WALL, true), now + 1s);
	CHECK(says.Without(Mark(WALL, UseMark::kDisabled, "Fall")) == Mark(WALL, UseMark::kUnknown));
	CHECK(says.Without(Mark(GATE, UseMark::kDisabled)) == Mark(GATE, UseMark::kDisabled));
	CHECK(says.Due(false, now + 1s).empty());
	CHECK(says.Due(true, now + 29s).empty());
	const auto due = says.Due(true, now + 30s);
	REQUIRE(due.size() == 1);
	CHECK((due[0].effects == std::vector{ Played(WALL, "Rise"), Switched(WALL, true) }));
	CHECK(says.Due(false, now + 60s).empty());
	says.Add(Switched(WALL, false), now + 60s);
	says.Add(Played(WALL, "Fall"), now + 60s);
	says.Drop(Mark(WALL, UseMark::kEnabled));  // a friend's use since
	REQUIRE(says.Due(false, now + 62s).size() == 1);
	for (std::uint32_t i = 0; i < Protocol::MAX_USE_EFFECTS + 1; ++i) {
		says.Add(Switched(0x00030000 + i, false), now + 70s);
	}
	CHECK(says.Due(false, now + 72s).size() == 2);
}

TEST("own changes: a kept word sent before our own use of just now is not made over it")
{
	using namespace std::chrono_literals;
	const auto           now = UseRules::Clock::time_point{} + 1h;
	UseRules::OwnChanges own;
	own.Note(Mark(WALL, UseMark::kEnabled), now);
	CHECK(own.Without(Mark(WALL, UseMark::kDisabled, "Rise"), now + 1s) == Mark(WALL, UseMark::kUnknown, "Rise"));
	CHECK(own.Without(Mark(GATE, UseMark::kDisabled), now + 1s) == Mark(GATE, UseMark::kDisabled));
	CHECK(own.Without(Mark(WALL, UseMark::kDisabled), now + 5s) == Mark(WALL, UseMark::kDisabled));
}

TEST("refused plays: a few tries while the piece is loaded, then none until it loads again")
{
	using namespace std::chrono_literals;
	auto                   now = UseRules::Clock::time_point{} + 1h;
	UseRules::RefusedPlays plays;
	int                    tries = 0;
	for (int i = 0; i < 100; ++i, now += 500ms) {
		if (plays.May(GATE, now)) {
			CHECK(plays.Refused(GATE, now) == ++tries);
		}
	}
	CHECK(tries == UseRules::RefusedPlays::TRIES);
	CHECK(plays.May(WALL, now));
	plays.Over(GATE);
	CHECK(plays.May(GATE, now));
	CHECK(plays.Refused(GATE, now) == 1);
	CHECK(!plays.May(GATE, now + 1s));
	CHECK(plays.May(GATE, now + 2s));
}

TEST("server: a cell's reset forgets what the host's world had of a piece, not what a friend said of it since")
{
	Record record;
	record.world = 7;
	record.Note(Mark(WALL, UseMark::kDisabled));
	record.Note(Mark(WALL, UseMark::kUnknown, "Rise"), true);  // a friend's, not made here yet
	record.Note(Mark(GATE, UseMark::kDisabled));
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	f.fake->Deliver(1, HostMarks({ Mark(WALL, UseMark::kDisabled, "Rise"), Mark(GATE, UseMark::kDisabled) }));
	const auto gone = record.ForgetMade(CELL);
	CHECK(gone.size() == 2);
	const auto owed = record.OwedOf(gone);
	CHECK((owed == std::vector{ Mark(WALL, UseMark::kUnknown, "Rise") }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostForgot{ gone }));
	f.fake->Deliver(1, HostMarks(owed));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	CHECK((MarksIn(f.fake->Take(2)) == std::vector{ Mark(WALL, UseMark::kUnknown, "Rise") }));
}

TEST("world record: the pieces of the cells loaded here, with what this world has of them")
{
	Record record;
	record.Note(Mark(WALL, UseMark::kDisabled, "Rise"));
	record.Note(Mark(WALL, UseMark::kEnabled), true);
	record.Note(Mark(GATE, UseMark::kDisabled, {}, OTHER));
	record.Note(Mark(PILLAR, UseMark::kDisabled, {}, 0));
	int asked = 0;
	CHECK((record.MarksHere([&](std::uint32_t a_cell) { ++asked; return a_cell == CELL; }) == std::vector{ Mark(WALL, UseMark::kUnknown, "Rise") }));
	CHECK(asked == 2);
}

TEST("world record: one that says more pieces than are ever kept is not read")
{
	Record record;
	record.world = 7;
	auto bytes = record.Save();
	bytes.resize(bytes.size() - 4);  // the puzzles' count, after the pieces
	const auto count = [&](std::uint32_t a_count) {
		auto out = bytes;
		for (std::size_t i = 0; i < 4; ++i) {
			out[out.size() - 4 + i] = static_cast<std::uint8_t>(a_count >> (8 * i));
		}
		for (std::uint32_t i = 0; i < a_count; ++i) {
			const auto ref = 0x00030000 + i;
			for (const auto value : { ref, CELL }) {
				for (int shift = 0; shift < 32; shift += 8) {
					out.push_back(static_cast<std::uint8_t>(value >> shift));
				}
			}
			out.insert(out.end(), { UseMark::kDisabled, 0, 0 });
		}
		out.insert(out.end(), 4, 0);
		return out;
	};
	const auto most = Record::Load(count(Record::MAX), Same);
	REQUIRE(most);
	CHECK(most->Marks() == Record::MAX);
	CHECK(!Record::Load(count(Record::MAX + 1), Same));
}

TEST("use marks: in the game, a late word waits while our player is in the cell, and a quest's takes the older one away")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto files = SourceTree::Code(*root, "src");
	const auto has = [&](std::string_view a_text) { return std::ranges::any_of(files, [&](const auto& a_file) { return a_file.second.contains(a_text); }); };
	CHECK(has("lateMarks.Heard(mark.ref,"));
	CHECK(has("lateMarks.At(OurCell());"));
	CHECK(has("else if (lateMarks.Holds(part.ref) && PlacedOf(ref) == UseRules::Placed::kFixed)"));
	CHECK(has("if (a_effect.quest) {\n\t\t\t\twaitingMarks.Drop(mark);"));
	RefRules::LateWords late;
	late.Heard(WALL, CELL, CELL);
	late.Heard(GATE, OTHER, CELL);
	CHECK(late.Holds(WALL));
	CHECK(!late.Holds(GATE));  // elsewhere: made whole as our player comes there
	late.At(CELL);
	CHECK(late.Holds(WALL));
	late.At(OTHER);
	CHECK(!late.Holds(WALL));
}

TEST("use marks: in the game, no word of the host's last world is made, what waits goes with its world, and a pillar is not turned twice")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto files = SourceTree::Code(*root, "src");
	const auto has = [&](std::string_view a_text) { return std::ranges::any_of(files, [&](const auto& a_file) { return a_file.second.contains(a_text); }); };
	CHECK(has("DecodeUseMarks(a_data); msg && welcomed && !WorldRecord::OldWorld()"));
	CHECK(has("msg->playerId != playerId && !WorldRecord::OldWorld()) {\n\t\t\t\t\tWorldObjects::HeardEffects"));
	CHECK(has("walks.Clear();\n\t\t\t}\n\t\t\twaitingMarks.Clear();"));
	CHECK(has("walks.NewWorld();\n\t\t}\n\t\twaitingMarks.Clear();\n\t\tlateMarks.Clear();"));
	CHECK(has("if (const auto has = WorldRecord::Has(mark); has.Says())"));
	CHECK(has("if (mirror.Awaits(a_mark.ref)) {\n\t\t\t\treturn a_mark;"));
	CHECK(has("if (Traps::IsTrap(ref) || Unkept(ref, a_mark.on == Protocol::UseMark::kEnabled ? Protocol::UseEffect::kEnable : Protocol::UseEffect::kDisable) || HeldLink(ref))"));
	CHECK(has("WorldObjects::HeardMarks(*msg, true);"));
	CHECK(has("if (!a_mark.event.empty()) {\n\t\t\t\tpieceWatch.Live(a_mark.ref);"));
	CHECK(has("if (mark.on != Protocol::UseMark::kUnknown) {\n\t\t\t\tpieceFlips.Used(mark.ref);\n\t\t\t}\n\t\t\tif (a_effect.quest) {"));
	CHECK(has("pieceWatch.Live(note.ref);\n\t\t\t\tif (Protocol::UseEffect effect"));
	CHECK(has("for (const auto& [id, disabled] : pieceFlips.Rested(a_now, waitsFor))"));
	CHECK(has("if (!pieceWatch.MaySay(a_effect.ref, WorldRecord::Hosts(), a_now))"));
	CHECK(has("pieceSays.Clear();\n\t\t\tpieceFlips.Clear();"));
}
