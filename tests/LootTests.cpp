#include "Test.h"

#include "FormTranslate.h"
#include "LootLog.h"
#include "LootSaveRecord.h"
#include "LootMarksRecord.h"
#include "LootWaitRecord.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/EachRules.h"
#include "game/LootRules.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// Containers and loot (docs/DESIGN.md, "Containers and loot"): the messages (common/Protocol.h), their form IDs on the
// wire (common/FormTranslate.h), the server's numbered log (common/LootLog.h) and passing on (common/Server.cpp), and
// each game's rules (src/game/LootRules.h). What reads and changes the game itself (src/game/LootSync.cpp) is tested in
// a game only: tools/rig/steps/loot.sh.

using Protocol::LootAsk;
using Protocol::LootBatch;
using Protocol::LootCaughtUp;
using namespace LootRules;

namespace
{
	using MT = Protocol::MessageType;
	using namespace std::chrono_literals;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	LootEntry Take(std::uint32_t a_holder, std::uint32_t a_item, std::uint32_t a_count)
	{
		return LootEntry{ .holderId = a_holder, .itemId = a_item, .count = a_count, .kind = LootEntry::kTake };
	}
	LootEntry Put(std::uint32_t a_holder, std::uint32_t a_item, std::uint32_t a_count)
	{
		return LootEntry{ .holderId = a_holder, .itemId = a_item, .count = a_count, .kind = LootEntry::kPut };
	}
	LootEntry Emptied(std::uint32_t a_holder, std::uint32_t a_asOf)
	{
		return LootEntry{ .holderId = a_holder, .itemId = 0, .count = a_asOf, .kind = LootEntry::kEmptied };
	}
	// The session's move: numbered, with who made it.
	LootEntry Numbered(LootEntry a_move, std::uint32_t a_number, std::uint32_t a_player)
	{
		a_move.number = a_number;
		a_move.playerId = a_player;
		return a_move;
	}

	std::vector<std::uint8_t> Report(std::vector<LootEntry> a_entries) { return Protocol::Encode(LootBatch{ 0, std::move(a_entries) }, MT::kLoot); }

	// The moves of every batch of a_type in a_packets, in order.
	std::vector<LootEntry> MovesIn(const std::vector<std::vector<std::uint8_t>>& a_packets, MT a_type = MT::kRemoteLoot)
	{
		std::vector<LootEntry> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == a_type) {
				if (const auto batch = Protocol::DecodeLootBatch(packet)) {
					out.insert(out.end(), batch->entries.begin(), batch->entries.end());
				}
			}
		}
		return out;
	}

	std::vector<LootCaughtUp> CaughtUpsIn(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<LootCaughtUp> out;
		for (const auto& packet : a_packets) {
			if (const auto msg = Protocol::DecodeLootCaughtUp(packet)) {
				out.push_back(*msg);
			}
		}
		return out;
	}

	// Whether every kRemoteLoot batch in a_packets answers the ask a_ask (0: moves passed on as they came).
	bool AllAsk(const std::vector<std::vector<std::uint8_t>>& a_packets, std::uint32_t a_ask)
	{
		return std::ranges::all_of(a_packets, [&](const auto& a_packet) {
			if (Protocol::PeekType(a_packet) != MT::kRemoteLoot) {
				return true;
			}
			const auto batch = Protocol::DecodeLootBatch(a_packet);
			return batch && batch->ask == a_ask;
		});
	}

	const Clock::time_point T0 = Clock::time_point{} + 1h;

	constexpr Holder CHEST{ .kind = HolderKind::kContainer };
	constexpr Holder BODY{ .kind = HolderKind::kActor, .dead = true };
	constexpr Holder LIVING{ .kind = HolderKind::kActor };
	constexpr Item   SWORD{ .kind = ItemKind::kWeapon };
	constexpr Item   GOLD{ .kind = ItemKind::kMisc };
}

// ---- the messages -------------------------------------------------------------------------------------------------

TEST("loot: a batch goes to the server, back numbered with its player, and an answer carries why; each move keeps its tag")
{
	std::vector<LootEntry> moves{ Take(0x0001A332, 0x0000000F, 25), Put(0x0001A332, 0x00012EB7, 1), Emptied(0x0001A332, 7) };
	moves[0].tag = 1;
	moves[1].tag = 0xFFFFFFFF;
	moves[2].tag = 0x12345678;
	const auto report = Report(moves);
	CHECK(Protocol::PeekType(report) == MT::kLoot);
	auto back = Protocol::DecodeLootBatch(report);
	REQUIRE(back);
	CHECK(back->entries == moves);
	CHECK(back->ask == 0);

	std::vector<LootEntry> numbered;
	for (std::uint32_t i = 0; i < moves.size(); ++i) {
		numbered.push_back(Numbered(moves[i], 40 + i, 3));
	}
	for (const std::uint32_t ask : { 0u, 1u, 0xFFFFFFFFu }) {
		back = Protocol::DecodeLootBatch(Protocol::Encode(LootBatch{ ask, numbered }, MT::kRemoteLoot));
		REQUIRE(back);
		CHECK(back->entries == numbered);
		CHECK(back->ask == ask);
	}

	auto answered = moves;
	answered[0].answer = LootEntry::kBusy;
	answered[1].answer = LootEntry::kFull;
	answered[2].answer = LootEntry::kRefused;
	back = Protocol::DecodeLootBatch(Protocol::Encode(LootBatch{ 0, answered }, MT::kLootAnswer));
	REQUIRE(back);
	CHECK(back->entries == answered);
	// A game's move does not carry a number, a player or an answer: they are the server's to give.
	auto stray = moves[0];
	stray.number = 9;
	stray.playerId = 9;
	stray.answer = LootEntry::kRefused;
	back = Protocol::DecodeLootBatch(Report({ stray }));
	REQUIRE(back);
	CHECK(back->entries[0] == moves[0]);
	CHECK(Protocol::VERSION >= 10);
}

TEST("loot: a batch that can't be read is none: empty, a kind or an answer not known, a count out of range, an emptied marker with an item")
{
	const auto none = [](const std::vector<std::uint8_t>& a_packet) { return !Protocol::DecodeLootBatch(a_packet); };
	CHECK(none(Report({})));
	auto move = Take(0x1A332, 0xF, 1);
	move.kind = LootEntry::KIND_MAX + 1;
	CHECK(none(Report({ move })));
	CHECK(none(Report({ Take(0x1A332, 0xF, 0) })));
	CHECK(none(Report({ Take(0x1A332, 0xF, Protocol::MAX_LOOT_COUNT + 1) })));
	CHECK(!none(Report({ Take(0x1A332, 0xF, Protocol::MAX_LOOT_COUNT) })));
	auto marker = Emptied(0x1A332, 3);
	marker.itemId = 0xF;
	CHECK(none(Report({ marker })));
	auto answer = Take(0x1A332, 0xF, 1);
	answer.answer = LootEntry::ANSWER_MAX + 1;
	CHECK(none(Protocol::Encode(LootBatch{ 0, { answer } }, MT::kLootAnswer)));

	// The session's move needs its number and an item; a game's own and an answer are read with an item no form named
	// (FormTranslate made it 0), so the server answers it.
	CHECK(none(Protocol::Encode(LootBatch{ 0, { Take(0x1A332, 0xF, 1) } }, MT::kRemoteLoot)));
	CHECK(none(Protocol::Encode(LootBatch{ 0, { Numbered(Take(0x1A332, 0, 1), 1, 1) } }, MT::kRemoteLoot)));
	CHECK(!none(Protocol::Encode(LootBatch{ 0, { Numbered(Emptied(0x1A332, 1), 1, 1) } }, MT::kRemoteLoot)));
	CHECK(!none(Report({ Take(0x1A332, 0, 1) })));
	CHECK(!none(Protocol::Encode(LootBatch{ 0, { Take(0x1A332, 0, 1) } }, MT::kLootAnswer)));

	// Short, long.
	auto packet = Report({ Take(0x1A332, 0xF, 1) });
	CHECK(none(std::vector<std::uint8_t>(packet.begin(), packet.end() - 1)));
	packet.push_back(0);
	CHECK(none(packet));
	auto remote = Protocol::Encode(LootBatch{ 3, { Numbered(Take(0x1A332, 0xF, 1), 1, 1) } }, MT::kRemoteLoot);
	CHECK(!none(remote));
	CHECK(none(std::vector<std::uint8_t>(remote.begin(), remote.end() - 1)));
	CHECK(!Protocol::DecodeLootBatch(Protocol::Encode(LootAsk{})));
}

TEST("loot: a long list goes in batches of MAX_LOOT_BATCH, in order, and nothing for none")
{
	CHECK(Protocol::LootBatches({}, MT::kLoot).empty());
	std::vector<LootEntry> moves;
	for (std::uint32_t i = 0; i < 2 * Protocol::MAX_LOOT_BATCH + 2; ++i) {
		moves.push_back(Numbered(Take(0x1A332, 0x100 + i, 1), i + 1, 2));
	}
	const auto packets = Protocol::LootBatches(moves, MT::kRemoteLoot, 5);
	REQUIRE(packets.size() == 3);
	CHECK(AllAsk(packets, 5));
	CHECK(MovesIn(packets) == moves);
	CHECK(Protocol::DecodeLootBatch(packets[2])->entries.size() == 2);
	// Encode alone writes no more than a batch holds.
	CHECK(Protocol::DecodeLootBatch(Protocol::Encode(LootBatch{ 0, moves }, MT::kRemoteLoot))->entries.size() == Protocol::MAX_LOOT_BATCH);
}

TEST("loot: an ask and the end of its catch-up go there and back, named by the ask's number; numbers start at 1")
{
	const LootAsk ask{ .ask = 0xFFFFFFFF, .logId = 0x1234'5678'9ABC'DEF0ull, .from = 41 };
	CHECK(Protocol::DecodeLootAsk(Protocol::Encode(ask)) == ask);
	CHECK(Protocol::DecodeLootAsk(Protocol::Encode(LootAsk{})) == LootAsk{});
	CHECK(!Protocol::DecodeLootAsk(Protocol::Encode(LootAsk{ .logId = 5, .from = 0 })));
	CHECK(!Protocol::DecodeLootAsk(Protocol::Encode(LootAsk{ .ask = 0, .logId = 5, .from = 1 })));
	auto packet = Protocol::Encode(ask);
	packet.push_back(0);
	CHECK(!Protocol::DecodeLootAsk(packet));

	const LootCaughtUp done{ .ask = 9, .logId = 7, .from = 3, .next = 9 };
	CHECK(Protocol::DecodeLootCaughtUp(Protocol::Encode(done)) == done);
	CHECK(!Protocol::DecodeLootCaughtUp(Protocol::Encode(LootCaughtUp{ .ask = 0, .logId = 7, .from = 3, .next = 9 })));

	CHECK(Protocol::DecodeLootCaughtUp(Protocol::Encode(LootCaughtUp{ .logId = 7, .from = 1, .next = 1 })));
	CHECK(!Protocol::DecodeLootCaughtUp(Protocol::Encode(LootCaughtUp{ .logId = 7, .from = 0, .next = 9 })));
	CHECK(!Protocol::DecodeLootCaughtUp(Protocol::Encode(LootCaughtUp{ .logId = 7, .from = 10, .next = 9 })));
	CHECK(!Protocol::DecodeLootCaughtUp(Protocol::Encode(LootCaughtUp{ .logId = 7, .from = 1, .next = 0 })));

	CHECK(FormTranslate::CarriesForms(MT::kLoot));
	CHECK(FormTranslate::CarriesForms(MT::kRemoteLoot));
	CHECK(FormTranslate::CarriesForms(MT::kLootAnswer));
	CHECK(!FormTranslate::CarriesForms(MT::kAskLoot));
	CHECK(!FormTranslate::CarriesForms(MT::kLootCaughtUp));
}

// ---- form IDs on the wire -----------------------------------------------------------------------------------------

TEST("loot: holders and items are named by their plugin on the wire; a move another game can't name is left out there, never a game's own")
{
	using FormTranslate::Result;
	using FormTranslate::Way;
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp", "B.esp" }, {});
	const Names guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "Update.esm", "A.esp", "Extra.esp" }, {});
	Names       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper hostEdge(host, session);
	const FormIds::Mapper guestEdge(guest, session);

	// The guest takes from a chest of B.esp (its 01) an item of Extra.esp, which the host lacks, and gold from it; and
	// says it emptied it. A runtime item has no ID in the session: it becomes 0 (the server refuses it, answered).
	const auto out = FormTranslate::Translate(guestEdge, Way::kToSession,
		Report({ Take(0x01000D62, 0x04000800, 1), Take(0x01000D62, 0x0000000F, 30), Emptied(0x01000D62, 4), Take(0x01000D62, 0xFF000123, 1) }));
	REQUIRE(out.kind == Result::Kind::kChanged);
	auto batch = Protocol::DecodeLootBatch(out.packet);
	REQUIRE(batch);
	REQUIRE(batch->entries.size() == 4);
	CHECK(batch->entries[0] == Take(0x03000D62, 0x04000800, 1));  // B.esp is the session's 03, Extra.esp its 04
	CHECK(batch->entries[1] == Take(0x03000D62, 0x0000000F, 30));
	CHECK(batch->entries[2] == Emptied(0x03000D62, 4));          // a ledger number, not a form: as it was
	CHECK(batch->entries[3] == Take(0x03000D62, 0, 1));

	// Passed on to the host: Extra.esp's move is left out, the rest named in the host's numbering.
	std::vector<LootEntry> numbered;
	for (std::uint32_t i = 0; i < 3; ++i) {
		numbered.push_back(Numbered(batch->entries[i], i + 1, 2));
	}
	numbered[1].tag = 41;  // the reporter's tag and the ask a catch-up answers go through as they were
	const auto in = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(LootBatch{ 6, numbered }, MT::kRemoteLoot));
	REQUIRE(in.kind == Result::Kind::kChanged);
	CHECK(in.entries == 1);
	batch = Protocol::DecodeLootBatch(in.packet);
	REQUIRE(batch);
	CHECK(batch->ask == 6);
	CHECK(batch->entries[0].tag == 41);
	batch->entries[0].tag = 0;  // the checks below are of the forms
	REQUIRE(batch->entries.size() == 2);
	CHECK(batch->entries[0] == Numbered(Take(0x03000D62, 0x0000000F, 30), 2, 2));
	CHECK(batch->entries[1] == Numbered(Emptied(0x03000D62, 4), 3, 2));

	// A batch of only a move the host can't name is not read at all; an answer keeps every move, one not named made 0.
	CHECK(FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(LootBatch{ 0, { numbered[0] } }, MT::kRemoteLoot)).kind == Result::Kind::kDrop);
	auto answer = Take(0x03000D62, 0x04000800, 1);
	answer.answer = LootEntry::kRefused;
	answer.tag = 77;
	const auto told = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(LootBatch{ 0, { answer } }, MT::kLootAnswer));
	REQUIRE(told.kind == Result::Kind::kChanged);
	batch = Protocol::DecodeLootBatch(told.packet);
	REQUIRE(batch);
	REQUIRE(batch->entries.size() == 1);
	CHECK(batch->entries[0].itemId == 0);
	CHECK(batch->entries[0].answer == LootEntry::kRefused);
	CHECK(batch->entries[0].tag == 77);  // the reporter knows its move by it, the item gone to 0
	CHECK(FormTranslate::Translate(FormIds::Mapper(), Way::kToSession, Report({ Take(0x0001A332, 0xF, 1) })).kind == Result::Kind::kSame);
	CHECK(FormTranslate::Translate(FormIds::Mapper(), Way::kToSession, Protocol::Encode(LootAsk{ .logId = 3, .from = 2 })).kind == Result::Kind::kSame);
}

// ---- the server's log ---------------------------------------------------------------------------------------------

TEST("loot log: moves are numbered from 1 with their player; no holder, a runtime form or a move no game could make is refused")
{
	LootLog   book;
	LootEntry out;
	CHECK(book.Report(Take(0x1A332, 0xF, 5), 2, out) == LootLog::Take::kNews);
	CHECK(out == Numbered(Take(0x1A332, 0xF, 5), 1, 2));
	CHECK(book.Report(Emptied(0x1A332, 2), 3, out) == LootLog::Take::kNews);
	CHECK(out.number == 2);
	CHECK(out.playerId == 3);
	CHECK(book.Next() == 3);

	CHECK(book.Report(Take(0, 0xF, 5), 2, out) == LootLog::Take::kRefused);
	CHECK(book.Report(Take(0xFF000800, 0xF, 5), 2, out) == LootLog::Take::kRefused);
	CHECK(book.Report(Put(0x1A332, 0xFF000801, 1), 2, out) == LootLog::Take::kRefused);
	CHECK(book.Report(Take(0x1A332, 0, 1), 2, out) == LootLog::Take::kRefused);  // an item the session can't name
	CHECK(book.Report(Take(0x1A332, 0xF, 0), 2, out) == LootLog::Take::kRefused);
	CHECK(book.Next() == 3);
	CHECK(book.Size() == 2);
}

TEST("loot log: past its most a new move is full, never the oldest dropped; the moves from a number come back in order")
{
	LootLog   book{ 3 };
	LootEntry out;
	for (std::uint32_t i = 1; i <= 3; ++i) {
		REQUIRE(book.Report(Take(0x1A332, 0x100 + i, 1), 1, out) == LootLog::Take::kNews);
	}
	CHECK(book.Report(Take(0x1A332, 0x200, 1), 1, out) == LootLog::Take::kFull);
	CHECK(book.Size() == 3);
	CHECK(book.From(0).size() == 3);
	CHECK(book.From(1).size() == 3);
	const auto later = book.From(2);
	REQUIRE(later.size() == 2);
	CHECK(later[0].number == 2);
	CHECK(later[1].number == 3);
	CHECK(book.From(4).empty());
}

TEST("loot log: a catch-up starts at a ledger of this log; another session's, none, or one past the end starts at 1; a restart is a new log")
{
	LootLog book;
	book.Restart(0xABCD);
	LootEntry out;
	for (int i = 0; i < 4; ++i) {
		book.Report(Take(0x1A332, 0xF, 1), 1, out);
	}
	CHECK(book.StartFor(0xABCD, 3) == 3);
	CHECK(book.StartFor(0xABCD, 5) == 5);  // holds them all: nothing to send
	CHECK(book.StartFor(0xABCD, 6) == 1);  // past this log's end: not this log's ledger after all
	CHECK(book.StartFor(0xABCE, 3) == 1);
	CHECK(book.StartFor(0, 3) == 1);

	book.Restart(0);
	CHECK(book.Id() != 0);
	CHECK(book.Next() == 1);
	CHECK(book.Size() == 0);
	CHECK(book.StartFor(0xABCD, 3) == 1);
}

// ---- the server ---------------------------------------------------------------------------------------------------

TEST("server: a move of loot goes to every game numbered, its reporter's too; one it refused goes back to the reporter alone")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	auto take = Take(0x1A332, 0xF, 25);
	auto put = Put(0x1A332, 0x12EB7, 1);
	take.tag = 900;
	put.tag = 901;
	f.fake->Deliver(2, Report({ take, put }));
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 } }) {
		const auto packets = f.fake->TakeThrough(peer, Type(MT::kRemoteLoot));
		CHECK(AllAsk(packets, 0));
		const auto heard = MovesIn(packets);
		REQUIRE(heard.size() == 2);
		CHECK(heard[0].tag == 900);  // the reporter's tags, carried to every game
		CHECK(heard[1].tag == 901);
		CHECK(heard[0] == Numbered(take, 1, 2));
		CHECK(heard[1] == Numbered(put, 2, 2));

	}
	f.fake->Deliver(1, Report({ Take(0, 0xF, 1), Emptied(0x1A332, 3), Take(0xFF000800, 0xF, 1) }));
	REQUIRE(f.fake->Settle());
	const auto toA = f.fake->Take(1);
	const auto news = MovesIn(toA);
	REQUIRE(news.size() == 1);
	CHECK(news[0] == Numbered(Emptied(0x1A332, 3), 3, 1));
	const auto answers = MovesIn(toA, MT::kLootAnswer);
	REQUIRE(answers.size() == 2);
	CHECK(answers[0].holderId == 0);
	CHECK(answers[0].answer == LootEntry::kRefused);
	CHECK(answers[1].holderId == 0xFF000800);
	CHECK(answers[1].answer == LootEntry::kRefused);
	const auto toB = f.fake->Take(2);
	CHECK(MovesIn(toB).size() == 1);
	CHECK(MovesIn(toB, MT::kLootAnswer).empty());
}

TEST("server: every move of loot is answered: past the budget the reporter hears busy, and the others nothing")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	constexpr int BATCHES = 200;  // the budget holds 64 at once, and 16 more a second
	for (int i = 0; i < BATCHES; ++i) {
		f.fake->Deliver(1, Report({ Take(0x1A332, 0x100 + static_cast<std::uint32_t>(i), 1), Put(0x1A332, 0xF, 1) }));
	}
	REQUIRE(f.fake->Settle());
	const auto toA = f.fake->Take(1);
	const auto news = MovesIn(toA);
	const auto answers = MovesIn(toA, MT::kLootAnswer);
	CHECK(news.size() + answers.size() == BATCHES * 2);
	REQUIRE(!answers.empty());
	for (const auto& answer : answers) {
		CHECK(answer.answer == LootEntry::kBusy);
	}
	for (std::size_t i = 0; i < news.size(); ++i) {
		CHECK(news[i].number == i + 1);  // numbered without a gap: a busy move took no number
	}
	CHECK(MovesIn(f.fake->Take(2)).size() == news.size());
	CHECK(f.LoggedSoon("reports loot faster than the server passes it on"));
}

TEST("server: an ask hears the moves from its ledger as a catch-up, then the log's id and next number; another log's ledger hears them all")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	f.fake->Deliver(1, Report({ Take(0x1A332, 0xF, 1), Take(0x1A332, 0xF, 2), Put(0x1A332, 0x12EB7, 1) }));
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteLoot)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));

	// Bo's world never was in a session.
	f.fake->Deliver(2, Protocol::Encode(LootAsk{}));
	auto packets = f.fake->TakeThrough(2, Type(MT::kLootCaughtUp));
	CHECK(AllAsk(packets, 1));
	auto heard = MovesIn(packets);
	REQUIRE(heard.size() == 3);
	CHECK(heard[0] == Numbered(Take(0x1A332, 0xF, 1), 1, 1));
	CHECK(heard[2].number == 3);
	auto done = CaughtUpsIn(packets);
	REQUIRE(done.size() == 1);
	CHECK(done[0].from == 1);
	CHECK(done[0].next == 4);
	CHECK(Protocol::PeekType(packets.back()) == MT::kLootCaughtUp);  // the moves first, then the end
	const auto logId = done[0].logId;

	// Its ledger after a save: the moves from 3 on.
	f.fake->Deliver(2, Protocol::Encode(LootAsk{ .logId = logId, .from = 3 }));
	packets = f.fake->TakeThrough(2, Type(MT::kLootCaughtUp));
	heard = MovesIn(packets);
	REQUIRE(heard.size() == 1);
	CHECK(heard[0].number == 3);
	done = CaughtUpsIn(packets);
	REQUIRE(done.size() == 1);
	CHECK((done[0] == LootCaughtUp{ .logId = logId, .from = 3, .next = 4 }));

	// A ledger of another log (an old session's save): every move.
	f.fake->Deliver(2, Protocol::Encode(LootAsk{ .logId = logId + 1, .from = 3 }));
	packets = f.fake->TakeThrough(2, Type(MT::kLootCaughtUp));
	CHECK(MovesIn(packets).size() == 3);
	CHECK(CaughtUpsIn(packets).at(0).from == 1);
	REQUIRE(f.fake->Settle());
	CHECK(MovesIn(f.fake->Take(1)).empty());  // Ada heard nothing of Bo's asks
}

TEST("server: an ask past its budget is owed and answered once there is room, never dropped; a game that asked them all is left asking none")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(2, Report({ Take(0x1A332, 0xF, 1), Put(0x1A332, 0x12EB7, 1) }));
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteLoot)));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);

	// Ada's game quickloads faster than the ask budget (4 at once, then one in 2 s): seven loads, seven asks.
	Ledger ledger;
	constexpr std::uint32_t ASKS = 7;
	std::uint32_t           newest = 0;
	for (std::uint32_t i = 1; i <= ASKS; ++i) {
		ledger.Loaded({ .logId = 0, .next = 1 });
		ledger.Begin();
		const auto ask = ledger.AskDue();
		REQUIRE(ask);
		newest = ask->ask;
		f.fake->Deliver(1, Protocol::Encode(*ask));
	}
	REQUIRE(f.fake->Settle());
	auto packets = f.fake->Take(1);
	auto done = CaughtUpsIn(packets);
	REQUIRE(done.size() >= 4);
	// The newest one owed is answered once the budget has room; the ones it replaced never are.
	if (done.empty() || done.back().ask != newest) {
		auto later = f.fake->TakeThrough(1, Type(MT::kLootCaughtUp));
		packets.insert(packets.end(), later.begin(), later.end());
		done = CaughtUpsIn(packets);
	}
	REQUIRE(done.size() == 5);
	REQUIRE(!done.empty());
	CHECK(done.back().ask == newest);
	for (const auto& end : done) {
		CHECK(end.from == 1);  // a ledger of no log: from the first move
		CHECK(end.next == 3);
	}

	// The game hears it all in order: the older asks' catch-ups are void, the newest one's made, and it asks no more.
	std::uint32_t made = 0;
	std::uint32_t voided = 0;
	for (const auto& packet : packets) {
		if (Protocol::PeekType(packet) == MT::kRemoteLoot) {
			const auto batch = Protocol::DecodeLootBatch(packet);
			REQUIRE(batch);
			for (const auto& move : batch->entries) {
				const auto heard = ledger.Take(move, batch->ask, 1);
				made += heard == Ledger::Heard::kMake ? 1 : 0;
				voided += heard == Ledger::Heard::kVoid ? 1 : 0;
			}
		} else if (const auto end = Protocol::DecodeLootCaughtUp(packet)) {
			(void)ledger.CaughtUp(*end);
		}
	}
	CHECK(made == 2);
	CHECK(voided == 2 * (done.size() - 1));  // every answer but the newest is to an ask replaced since
	CHECK(!ledger.Asking());
	CHECK(ledger.Saved().next == 3);
}

TEST("server: a new session starts the log again under a new id")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	f.fake->Deliver(1, Report({ Take(0x1A332, 0xF, 1) }));
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteLoot)));
	f.fake->Deliver(1, Protocol::Encode(LootAsk{}));
	const auto old = CaughtUpsIn(f.fake->TakeThrough(1, Type(MT::kLootCaughtUp)));
	REQUIRE(old.size() == 1);
	CHECK(old[0].next == 2);
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));  // the first player in again: a new session
	f.fake->Deliver(2, Protocol::Encode(LootAsk{ .logId = old[0].logId, .from = 2 }));
	const auto packets = f.fake->TakeThrough(2, Type(MT::kLootCaughtUp));
	CHECK(MovesIn(packets).empty());
	const auto fresh = CaughtUpsIn(packets);
	REQUIRE(fresh.size() == 1);
	CHECK(fresh[0].logId != old[0].logId);
	CHECK(fresh[0].from == 1);
	CHECK(fresh[0].next == 1);
	f.fake->Deliver(2, Report({ Put(0x1A332, 0xF, 1) }));
	const auto heard = MovesIn(f.fake->TakeThrough(2, Type(MT::kRemoteLoot)));
	REQUIRE(heard.size() == 1);
	CHECK(heard[0].number == 1);
}

// ---- what the session shares --------------------------------------------------------------------------------------

TEST("loot scope: every container and every dead actor's body shares its plain items; a living actor, a merchant's chest and barter never")
{
	CHECK(Of(CHEST, SWORD, false) == Scope::kShared);
	CHECK(Of(CHEST, GOLD, false) == Scope::kShared);
	CHECK(Of(BODY, SWORD, false) == Scope::kShared);
	for (const auto kind : { ItemKind::kArmor, ItemKind::kAmmo, ItemKind::kPotion, ItemKind::kIngredient, ItemKind::kSoulGem, ItemKind::kScroll,
			 ItemKind::kLight, ItemKind::kApparatus }) {
		CHECK(Of(CHEST, Item{ .kind = kind }, false) == Scope::kShared);
	}
	CHECK(Of(LIVING, GOLD, false) == Scope::kLiving);
	// A player's follower, or one that died as one: what they carry is their owner's, body and pockets.
	CHECK(Of(Holder{ .kind = HolderKind::kActor, .follower = true }, GOLD, false, true) == Scope::kFollower);
	CHECK(Of(Holder{ .kind = HolderKind::kActor, .dead = true, .follower = true }, SWORD, false) == Scope::kFollower);
	CHECK(Judge(true, Holder{ .kind = HolderKind::kActor, .dead = true, .follower = true }, SWORD, false).verdict == Verdict::kSkip);
	CHECK(!Countable(true, Holder{ .kind = HolderKind::kActor, .dead = true, .follower = true }));
	CHECK(Of(Holder{ .kind = HolderKind::kContainer, .vendor = true }, GOLD, false) == Scope::kVendor);
	CHECK(Of(CHEST, GOLD, true) == Scope::kBarter);
	CHECK(Of(Holder{ .kind = HolderKind::kContainer, .runtime = true }, GOLD, false) == Scope::kRuntimeHolder);
	// What a player made stays theirs on their own dead horse too: its moves go by a spawn's key, which says none of it.
	const Item made{ .kind = SWORD.kind, .instance = true, .told = true };
	CHECK(Of(Holder{ .kind = HolderKind::kActor, .dead = true }, made, false) == Scope::kShared);
	CHECK(Of(Holder{ .kind = HolderKind::kActor, .dead = true, .asSpawn = true }, made, false) == Scope::kInstance);
	CHECK(Of(Holder{}, GOLD, false) == Scope::kNotHolder);
	// Storage shares its moves (the marker leaves it alone: Judge).
	CHECK(Of(Holder{ .kind = HolderKind::kContainer, .storage = true }, GOLD, false) == Scope::kShared);
	// The holder decides first: a living actor's key is the living actor's.
	CHECK(Of(LIVING, Item{ .kind = ItemKind::kKey }, false) == Scope::kLiving);
}

// ---- what is taken from a player and given back -------------------------------------------------------------------------

namespace
{
	constexpr std::uint32_t GOLD_ID = 0xF, SWORD_ID = 0x12EB7, ARMOR_ID = 0x12E49, ARROWS_ID = 0x1397D;

	// A stack a player carries: plain, or with its own extras (tempered or enchanted by a player).
	using Carried = std::map<std::pair<std::uint32_t, bool>, std::int64_t>;

	const Carried ANNA{ { { GOLD_ID, false }, 500 }, { { SWORD_ID, false }, 1 }, { { ARROWS_ID, false }, 40 }, { { SWORD_ID, true }, 1 } };
	const Carried BEN{ { { GOLD_ID, false }, 120 }, { { SWORD_ID, false }, 2 }, { { ARMOR_ID, false }, 1 }, { { ARMOR_ID, true }, 1 } };

	// One game: its player, its own copy of one container, and what LootSync does with a move by the real rules: a script
	// or the engine moves everything, each stack is judged as our player's move and reported if it is the session's.
	struct StashGame
	{
		std::uint32_t                         id;
		std::uint32_t                         chest;
		const std::unordered_set<std::uint32_t>& jails;
		Carried                               carried, held;
		LootRules::TakenBook                  taken;

		Holder Facts() const { return { .kind = HolderKind::kContainer, .stash = LootRules::IsStash(chest, jails, std::set<std::uint32_t>{}) }; }

		std::vector<LootEntry> MoveAll(Carried& a_from, Carried& a_to, bool a_take)
		{
			std::vector<LootEntry> said;
			for (const auto& [item, n] : a_from) {
				a_to[item] += n;
				if (n > 0 && Of(Facts(), Item{ .kind = ItemKind::kWeapon, .instance = item.second }, false) == Scope::kShared) {
					said.push_back(a_take ? Take(chest, item.first, static_cast<std::uint32_t>(n)) : ::Put(chest, item.first, static_cast<std::uint32_t>(n)));
				}
			}
			a_from.clear();
			if (a_take && !said.empty()) {
				said.push_back(Emptied(chest, 1000));
			}
			return said;
		}
		std::vector<LootEntry> Stripped() { return MoveAll(carried, held, false); }
		std::vector<LootEntry> GivenBack() { return MoveAll(held, carried, true); }

		void Hear(const std::vector<LootEntry>& a_moves, std::uint32_t a_player)
		{
			for (const auto& m : a_moves) {
				const bool marker = m.kind == LootEntry::kEmptied;
				if (Judge(true, Facts(), Item{ .kind = ItemKind::kWeapon }, marker).verdict != Verdict::kMake) {
					continue;
				}
				auto& here = held[{ m.itemId, false }];
				if (m.kind == LootEntry::kPut) {
					here += m.count;
					taken.Put(chest, m.itemId, m.count, 1);
				} else if (m.kind == LootEntry::kTake) {
					here -= LootRules::TakeHere(m.count, here);
					taken.Took(chest, m.itemId, a_player != id);
				} else {
					for (const auto& [item, keep] : taken.Emptied(chest, m.count, [](std::uint32_t) { return 0u; })) {
						auto& left = held[{ item, false }];
						left -= LootRules::EmptyHere(left, keep);
					}
				}
			}
		}
	};

	constexpr std::uint32_t JAIL_CHEST = 0x267E8, EVIDENCE_CHEST = 0x9DC64;
	const std::unordered_set<std::uint32_t> JAILS{ JAIL_CHEST, EVIDENCE_CHEST };

	std::vector<std::uint32_t> StashChests()
	{
		std::vector<std::uint32_t> out(LootRules::STASHES.begin(), LootRules::STASHES.end());
		out.insert(out.end(), JAILS.begin(), JAILS.end());
		return out;
	}
}

TEST("loot stash: both players' things are taken and both get all of theirs back, whichever game is first")
{
	for (const auto chest : StashChests()) {
		for (const bool annaBackFirst : { true, false }) {
			for (const bool annaTakenFirst : { true, false }) {
				StashGame anna{ 1, chest, JAILS, ANNA, {}, {} };
				StashGame ben{ 2, chest, JAILS, BEN, {}, {} };
				auto&     in1 = annaTakenFirst ? anna : ben;
				auto&     in2 = annaTakenFirst ? ben : anna;
				in2.Hear(in1.Stripped(), in1.id);
				in1.Hear(in2.Stripped(), in2.id);
				CHECK(anna.carried.empty());
				CHECK(ben.carried.empty());
				auto& out1 = annaBackFirst ? anna : ben;
				auto& out2 = annaBackFirst ? ben : anna;
				out2.Hear(out1.GivenBack(), out1.id);  // the other game hears it before its own gives theirs back
				out1.Hear(out2.GivenBack(), out2.id);
				CHECK(anna.carried == ANNA);  // gold, plain gear, and what a player tempered or enchanted: the same counts
				CHECK(ben.carried == BEN);
			}
		}
	}
}

TEST("loot stash: a friend who leaves while their things are kept finds them all when they come back for them")
{
	for (const auto chest : StashChests()) {
		StashGame anna{ 1, chest, JAILS, ANNA, {}, {} };
		StashGame ben{ 2, chest, JAILS, BEN, {}, {} };
		ben.Hear(anna.Stripped(), anna.id);
		(void)ben.Stripped();  // sent as he leaves: nobody hears it, and he hears nothing more
		(void)anna.GivenBack();
		CHECK(anna.carried == ANNA);
		(void)ben.GivenBack();
		CHECK(ben.carried == BEN);
	}
	// and one player taken alone, the other a free friend whose own copy hears of it
	StashGame anna{ 1, JAIL_CHEST, JAILS, ANNA, {}, {} };
	StashGame ben{ 2, JAIL_CHEST, JAILS, BEN, {}, {} };
	ben.Hear(anna.Stripped(), anna.id);
	CHECK(ben.held.empty());  // nothing of hers for him to take
	ben.Hear(anna.GivenBack(), anna.id);
	CHECK(anna.carried == ANNA);
	CHECK(ben.carried == BEN);
}

TEST("loot stash: the scan's containers and the jails' are each player's own, taken by hand too; any other container is not")
{
	const std::unordered_set<std::uint32_t> none;
	for (const std::uint32_t ref : { 0x000D0754u, 0x000539EFu, 0x00039CF1u, 0x0002AC73u }) {  // the Augur's, Delphine's, the embassy's, Sheogorath's
		CHECK(LootRules::IsStash(ref, none, none));
	}
	CHECK(LootRules::IsStash(0x000C0BDA, none, none));  // the Thieves Guild's, with the Nightingales' armour: a friend's gift is no take of the session's
	CHECK(LootRules::IsStash(JAIL_CHEST, JAILS, none));
	CHECK(!LootRules::IsStash(JAIL_CHEST, none, none));  // known only by the crime data
	CHECK(!LootRules::IsStash(0x000D9A2C, JAILS, none));
	CHECK(!LootRules::IsStash(0, JAILS, none));
	const Holder stash{ .kind = HolderKind::kContainer, .stash = true };
	CHECK(Of(stash, GOLD, false) == Scope::kStash);
	CHECK(LootRules::HolderScope(stash, false) == Scope::kStash);  // never said empty
	CHECK(Judge(true, stash, GOLD, false).verdict == Verdict::kSkip);
	CHECK(Judge(true, stash, Item{}, true).verdict == Verdict::kSkip);
	CHECK(Judge(false, stash, GOLD, false).verdict == Verdict::kSkip);  // not kept waiting for its place to load
}

TEST("loot stash: a container a script once put all our player carried in is theirs alone from then on; a person, a body and a runtime one are not marked")
{
	const std::set<std::uint32_t> none;
	LootRules::KeptBook           kept;
	constexpr std::uint32_t       MOD_CHEST = 0x05000D62;
	CHECK(!LootRules::IsStash(MOD_CHEST, JAILS, kept));
	CHECK(kept.Took(MOD_CHEST, true, false));
	CHECK(!kept.Took(MOD_CHEST, true, false));  // said once
	CHECK(LootRules::IsStash(MOD_CHEST, JAILS, kept));
	CHECK(!LootRules::IsStash(MOD_CHEST + 1, JAILS, kept));
	CHECK(!kept.Took(0x14, false, false));
	CHECK(!kept.Took(0xFF000D62, true, true));
	CHECK(!kept.Took(0, true, false));
	CHECK(kept.All().size() == std::size_t{ 1 });
	kept.Clear();
	CHECK(!LootRules::IsStash(MOD_CHEST, JAILS, kept));
}

TEST("loot scope: keys, books, quest items, instances and runtime forms stay each player's own")
{
	CHECK(Of(CHEST, Item{ .kind = ItemKind::kKey }, false) == Scope::kKey);
	CHECK(Of(CHEST, Item{ .kind = ItemKind::kBook }, false) == Scope::kBook);
	CHECK(Of(BODY, Item{ .kind = ItemKind::kWeapon, .quest = true }, false) == Scope::kQuest);
	CHECK(Of(CHEST, Item{ .kind = ItemKind::kWeapon, .instance = true }, false) == Scope::kInstance);
	CHECK(Of(CHEST, Item{ .kind = ItemKind::kPotion, .runtime = true }, false) == Scope::kRuntimeItem);
	CHECK(Of(CHEST, Item{}, false) == Scope::kNotItem);
	for (std::size_t i = 0; i < SCOPE_COUNT; ++i) {
		CHECK(std::string_view{ ScopeName(static_cast<Scope>(i)) } != "?");
	}
}

TEST("loot judge: made when loaded and shared here; a holder not loaded waits, a body alive here waits for its death, the rest is skipped")
{
	CHECK(Judge(true, CHEST, SWORD, false).verdict == Verdict::kMake);
	CHECK(Judge(false, CHEST, SWORD, false).verdict == Verdict::kWait);
	CHECK(Judge(false, LIVING, SWORD, false).verdict == Verdict::kWait);
	CHECK(Judge(true, LIVING, SWORD, false).verdict == Verdict::kDead);
	const Holder raised{ .kind = HolderKind::kActor, .raised = true };
	CHECK(Judge(true, raised, SWORD, false).verdict == Verdict::kWait);
	CHECK(Judge(true, raised, SWORD, false).scope == Scope::kLiving);
	CHECK(!Countable(true, raised));
	CHECK(Judge(true, BODY, SWORD, false).verdict == Verdict::kMake);
	const auto vendor = Judge(true, Holder{ .kind = HolderKind::kContainer, .vendor = true }, GOLD, false);
	CHECK(vendor.verdict == Verdict::kSkip);
	CHECK(vendor.scope == Scope::kVendor);
	const auto book = Judge(true, CHEST, Item{ .kind = ItemKind::kBook }, false);
	CHECK(book.verdict == Verdict::kSkip);
	CHECK(book.scope == Scope::kBook);
	// The emptied marker: judged by its holder alone; storage keeps each player's own.
	CHECK(Judge(true, CHEST, Item{}, true).verdict == Verdict::kMake);
	CHECK(Judge(true, BODY, Item{}, true).verdict == Verdict::kMake);
	CHECK(Judge(true, LIVING, Item{}, true).verdict == Verdict::kDead);
	CHECK(Judge(true, Holder{ .kind = HolderKind::kContainer, .storage = true }, Item{}, true).verdict == Verdict::kSkip);
	CHECK(Judge(true, Holder{ .kind = HolderKind::kContainer, .house = true }, Item{}, true).verdict == Verdict::kSkip);  // a player's house, whosever
	CHECK(Judge(true, Holder{ .kind = HolderKind::kContainer, .storage = true }, GOLD, false).verdict == Verdict::kMake);
}

/// ---- the ledger ---------------------------------------------------------------------------------------------------

TEST("loot ledger: a world in no session asks from 1; moves heard while it asks are held, the catch-up makes them, then live moves go on")
{
	Ledger ledger;
	CHECK(ledger.Saved() == Ledger::Mark{});
	CHECK(!ledger.AskDue());  // nothing asked before a welcome or a load in a session
	ledger.Begin();
	const auto ask = ledger.AskDue();
	REQUIRE(ask);
	CHECK((*ask == LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
	CHECK(!ledger.AskDue());  // once
	CHECK(ledger.Asking());
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 3, 2), 0, 1) == Ledger::Heard::kHeld);
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 1, 2), 1, 1) == Ledger::Heard::kMake);
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 2, 1), 1, 1) == Ledger::Heard::kUndone);  // our own: not out, a world replaced made it
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 3, 2), 1, 1) == Ledger::Heard::kMake);
	CHECK(ledger.CaughtUp(LootCaughtUp{ .ask = 1, .logId = 77, .from = 1, .next = 4 }));
	CHECK(!ledger.Asking());
	CHECK((ledger.Saved() == Ledger::Mark{ .logId = 77, .next = 4 }));
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 4, 2), 0, 1) == Ledger::Heard::kMake);
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 3, 2), 0, 1) == Ledger::Heard::kHad);
	CHECK(ledger.Saved().next == 5);
	// A catch-up nobody asked for, and its end, are strays.
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 9, 2), 1, 1) == Ledger::Heard::kVoid);
	CHECK(!ledger.CaughtUp(LootCaughtUp{ .ask = 1, .logId = 77, .from = 9, .next = 10 }));
	CHECK(ledger.Saved().next == 5);
}

TEST("loot ledger: a move heard between a load and its ask (the loading screen) is held, never moving the ledger past moves this world lacks")
{
	// The friend's save is at 100, the session's log at 150; the host does a Take All (151) while the friend loads.
	Ledger ledger;
	ledger.Loaded({ .logId = 5, .next = 160 });  // the world before the load had them all
	ledger.Loaded({ .logId = 5, .next = 100 });  // the save's
	ledger.Begin();                              // at the load: the ask can't go out yet (not in the world)
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 50), 151, 2), 0, 1) == Ledger::Heard::kHeld);
	CHECK(ledger.Saved().next == 100);
	const auto ask = ledger.AskDue();  // in the world: from the save's ledger, not from 152
	REQUIRE(ask);
	CHECK(ask->from == 100);
	CHECK(ask->logId == 5);
	for (std::uint32_t n = 100; n <= 151; ++n) {
		CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), n, 2), ask->ask, 1) == Ledger::Heard::kMake);
	}
	CHECK(ledger.CaughtUp(LootCaughtUp{ .ask = ask->ask, .logId = 5, .from = 100, .next = 152 }));
	CHECK((ledger.Saved() == Ledger::Mark{ .logId = 5, .next = 152 }));
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 152, 2), 0, 1) == Ledger::Heard::kMake);

	// Out of a session a load asks nothing, and holds nothing (no session passes moves on).
	Ledger alone;
	alone.Loaded({ .logId = 5, .next = 7 });
	CHECK(!alone.Asking());
	CHECK(!alone.AskDue());
}

TEST("loot ledger: our own move comes back as ours by its tag, in any order, whatever its forms came back as; the same move by another is theirs")
{
	Ledger ledger;
	ledger.FirstTag(0xFFFF'FFFF);
	ledger.Loaded({ .logId = 5, .next = 1 });
	const auto a = ledger.Sent(Take(0x1A332, 0xF, 10), T0);
	const auto b = ledger.Sent(Put(0x1A332, 0x12EB7, 1), T0);
	CHECK(a.tag == 0xFFFF'FFFF);
	CHECK(b.tag == 1);  // past the last, from 1 again (0 is no tag)
	CHECK(a.holderId == 0x1A332);
	CHECK(ledger.Out() == 2);
	// b answered busy before a's echo, with its holder made 0 on the way (a form the session can't name): still ours.
	auto answered = b;
	answered.holderId = 0;
	answered.answer = LootEntry::kBusy;
	LootEntry sent;
	CHECK(ledger.Answered(answered, sent) == Ledger::Mine::kNow);
	CHECK(sent == b);  // as we sent it
	CHECK(ledger.Unsent() == 1);  // to go again
	CHECK(ledger.PutsOut(0x1A332, 0x12EB7) == 1);
	auto theirs = Numbered(a, 1, 4);  // another player's take of the same, even with our tag on it
	CHECK(ledger.Take(theirs, 0, 3) == Ledger::Heard::kMake);
	CHECK(ledger.Out() == 2);
	CHECK(ledger.Take(Numbered(a, 2, 3), 0, 3) == Ledger::Heard::kOwn);
	CHECK(ledger.Out() == 1);
	answered.answer = LootEntry::kFull;
	CHECK(ledger.Answered(answered, sent) == Ledger::Mine::kNow);
	CHECK(ledger.Out() == 0);
	CHECK(ledger.Answered(answered, sent) == Ledger::Mine::kNone);  // given once
	CHECK(ledger.Saved().next == 3);
	auto untagged = Take(0x1A332, 0xF, 10);
	CHECK(ledger.Answered(untagged, sent) == Ledger::Mine::kNone);
}

TEST("loot: a move that fails in the middle of a catch-up takes no other with it, and the numbers end where they should")
{
	Ledger ledger;
	ledger.Begin();
	REQUIRE(ledger.AskDue());
	std::vector<LootEntry> moves;
	for (std::uint32_t n = 1; n <= 50; ++n) {
		moves.push_back(Numbered(Take(0x1A332, 0xF, 1), n, 2));
	}
	// BREAK: looking at one holder throws, with the numbers moved on already: 3 to 50 would never be made, and no ask brings them again.
	const auto steps = ledger.CatchUp(moves, LootCaughtUp{ .ask = 1, .logId = 77, .from = 1, .next = 51 }, 1, [](const LootEntry&) -> std::optional<std::int64_t> { throw std::runtime_error("no holder"); });
	REQUIRE(steps);
	CHECK(ledger.uncounted == 1);
	CHECK(!ledger.Asking());
	CHECK((ledger.Saved() == Ledger::Mark{ .logId = 77, .next = 51 }));
	std::vector<std::uint32_t> made;
	std::vector<std::uint32_t> failed;
	const auto                 count = EachRules::Each(*steps, [&](const Ledger::Step& a_step) {
        CHECK(a_step.what == Ledger::Heard::kMake);
        if (a_step.move.number == 3) {
            throw std::runtime_error("this one");
        }
        made.push_back(static_cast<std::uint32_t>(a_step.move.number)); }, [&](const Ledger::Step& a_step, const char* a_why) {
        CHECK(std::string_view{ a_why } == "this one");
        failed.push_back(static_cast<std::uint32_t>(a_step.move.number)); });
	CHECK(count == 1);
	CHECK(made.size() == 49);
	CHECK(made.back() == 50);
	CHECK((failed == std::vector<std::uint32_t>{ 3 }));
	// Joined again, nothing of it comes twice.
	CHECK(ledger.Take(moves[2], 0, 1) == Ledger::Heard::kHad);
	CHECK(ledger.Take(moves[49], 0, 1) == Ledger::Heard::kHad);

	// Every place that makes a session's moves goes by it: their numbers are counted before the first is made.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/LootSync.cpp"));
	CHECK(code.contains("EachRules::Each(a_batch.entries, [&](const LootEntry& a_move) {"));
	CHECK(code.contains("EachRules::Each(*steps, "));
	CHECK(code.contains("EachRules::Each(moves, "));
}

TEST("loot ledger: each ask has its number; an older ask's catch-up is void, and one the server replaced and never answered leaves nothing asking")
{
	Ledger ledger;
	ledger.Loaded({ .logId = 5, .next = 3 });
	ledger.Begin();
	const auto first = ledger.AskDue();
	REQUIRE(first);
	CHECK((*first == LootAsk{ .ask = 1, .logId = 5, .from = 3 }));
	// Quickloads faster than the server's ask budget: three more asks; the server answers the first at once, owes the
	// newest and never answers the two it replaced.
	std::uint32_t newest = 0;
	for (std::uint32_t next : { 8u, 9u, 10u }) {
		ledger.Loaded({ .logId = 5, .next = next });
		ledger.Begin();
		const auto ask = ledger.AskDue();
		REQUIRE(ask);
		CHECK(ask->from == next);
		CHECK(ask->ask > first->ask);
		newest = ask->ask;
	}
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 3, 2), first->ask, 1) == Ledger::Heard::kVoid);
	CHECK(!ledger.CaughtUp(LootCaughtUp{ .ask = first->ask, .logId = 5, .from = 3, .next = 12 }));
	CHECK(ledger.Asking());
	CHECK(ledger.Saved().next == 10);
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 11, 2), 0, 1) == Ledger::Heard::kHeld);
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 10, 2), newest, 1) == Ledger::Heard::kMake);
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 11, 2), newest, 1) == Ledger::Heard::kMake);
	CHECK(ledger.CaughtUp(LootCaughtUp{ .ask = newest, .logId = 5, .from = 10, .next = 12 }));
	CHECK(!ledger.Asking());  // live moves are made again
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 12, 2), 0, 1) == Ledger::Heard::kMake);
	CHECK((ledger.Saved() == Ledger::Mark{ .logId = 5, .next = 13 }));

	// A save of no number reads as 1; the session's end leaves the mark (the world's) and what was out (a rejoin's
	// catch-up may echo it), and stops asking.
	(void)ledger.Sent(Take(0x1A332, 0xF, 1), T0);
	ledger.Begin();
	ledger.Disconnected();
	CHECK(ledger.Out() == 1);
	CHECK(!ledger.Asking());
	CHECK(!ledger.AskDue());
	CHECK(ledger.Saved().next == 13);
	ledger.Loaded({ .logId = 6, .next = 0 });
	CHECK((ledger.Saved() == Ledger::Mark{ .logId = 6, .next = 1 }));
}

TEST("loot ledger: our move made after a load while its ask is owed is matched in the catch-up, never made twice; one of a world the load replaced is undone")
{
	Ledger ledger;
	const auto before = ledger.Sent(Put(0x1A332, 0xF, 4), T0);  // made in the world the load replaces, still out
	ledger.Loaded({ .logId = 5, .next = 10 });
	ledger.Begin();
	const auto ask = ledger.AskDue();
	REQUIRE(ask);
	CHECK(ledger.PutsOut(0x1A332, 0xF) == 0);  // not in this world
	const auto now = ledger.Sent(Take(0x1A332, 0xF, 3), T0);  // taken in this world while the ask is owed
	CHECK(ledger.Out() == 2);
	// Its live echo comes before the catch-up (the server numbered it first): held, and still out.
	CHECK(ledger.Take(Numbered(now, 12, 1), 0, 1) == Ledger::Heard::kHeld);
	CHECK(ledger.Out() == 2);
	CHECK(ledger.Take(Numbered(Take(0x1A332, 0xF, 1), 10, 2), ask->ask, 1) == Ledger::Heard::kMake);
	CHECK(ledger.Take(Numbered(before, 11, 1), ask->ask, 1) == Ledger::Heard::kUndone);  // this world lacks it
	CHECK(ledger.Take(Numbered(now, 12, 1), ask->ask, 1) == Ledger::Heard::kOwn);      // made here already
	CHECK(ledger.Out() == 0);
	CHECK(ledger.CaughtUp(LootCaughtUp{ .ask = ask->ask, .logId = 5, .from = 10, .next = 13 }));

	// A move of the world before answered busy is that world's: not sent again from this one.
	const auto old = ledger.Sent(Take(0x1A332, 0xF, 1), T0);
	ledger.Loaded({ .logId = 5, .next = 13 });
	auto busy = old;
	busy.answer = LootEntry::kBusy;
	LootEntry sent;
	CHECK(ledger.Answered(busy, sent) == Ledger::Mine::kBefore);
}

TEST("loot ledger: a move out too long is lost; our puts out count for the marker, by holder and item")
{
	Ledger ledger;
	(void)ledger.Sent(Put(0x1A332, 0xF, 10), T0);
	(void)ledger.Sent(Put(0x1A332, 0xF, 5), T0 + 30s);
	(void)ledger.Sent(Put(0x1A333, 0xF, 7), T0 + 30s);
	(void)ledger.Sent(Take(0x1A332, 0xF, 3), T0 + 30s);
	CHECK(ledger.PutsOut(0x1A332, 0xF) == 15);
	CHECK(ledger.PutsOut(0x1A332, 0x10) == 0);
	ledger.Expire(T0 + 61s);
	CHECK(ledger.Out() == 3);
	CHECK(ledger.Lost() == 1);
	CHECK(ledger.PutsOut(0x1A332, 0xF) == 5);
}

// ---- a save from before moves of ours -------------------------------------------------------------------------------

namespace
{
	// Two games and the server's log, each game's chest and bags moved as LootSync moves them, so what a load leaves in
	// all of them can be counted. One item, one chest (or one person's pockets), its place loaded in both games.
	struct Looting
	{
		static constexpr std::uint32_t CHEST = 0x1A332;
		static constexpr std::uint32_t ITEM = 0xF;

		struct World
		{
			int                    chest = 0;
			int                    bags = 0;
			Ledger::Mark           mark;
			std::string            name;
			std::vector<std::uint8_t> record;      // the co-save's, of our moves on their way (LootSaveRecord)
			bool                   alive = false;  // the holder is an enemy, alive in this world
			std::vector<LootEntry> waiting;        // the moves at it that wait for its death here
		};
		struct Game
		{
			std::uint32_t          id = 0;
			std::uint64_t          identity = 0;  // what its hello says (Protocol::Hello)
			World                  world;
			Ledger                 ledger;
			TakenBook              taken;
			EmptyWatch             empty;
			SaveBook               saves;
			std::vector<LootEntry> outbox;
			std::vector<LootEntry> told;  // what it told the session to take back since its last catch-up began
		};

		LootLog           log;
		Game              us;
		Game              them;
		Clock::time_point now = T0;
		int               saved = 0;
		bool              lostOnTheWay = false;  // the session hears our moves, and nobody hears it
		bool              busy = false;          // the server answers busy
		bool              loaded = true;         // the chest's place is loaded as a catch-up ends

		Looting(int a_chest, int a_bags)
		{
			log.Restart(77);
			us.id = 1;
			them.id = 2;
			us.identity = 0x1234;
			them.identity = 0x5678;
			us.ledger.FirstTag(100);
			them.ledger.FirstTag(9000);
			for (auto* game : { &us, &them }) {
				game->world.chest = a_chest;
				game->world.bags = a_bags;
				Joins(*game);
			}
		}

		// LootSync's Do and Make.
		static void Does(Game& a_game, const LootEntry& a_move, Ledger::Heard a_what)
		{
			auto& w = a_game.world;
			if (a_what == Ledger::Heard::kOwn) {
				a_game.ledger.Reached(a_move);
			}
			if (a_what == Ledger::Heard::kOwn && a_move.Puts()) {
				a_game.taken.Put(CHEST, ITEM, a_move.count, a_move.number);
			}
			if (a_what != Ledger::Heard::kMake) {
				return;
			}
			if (w.alive && !a_move.Pocket()) {
				w.waiting.push_back(a_move);
				return;
			}
			if (a_move.kind == LootEntry::kEmptied) {
				const auto keeps = [&](std::uint32_t a_item) { return a_game.ledger.PutsOut(CHEST, a_item) + a_game.ledger.TakesUndone(CHEST, 0, a_item); };
				for (const auto& [item, keep] : a_game.taken.Emptied(CHEST, a_move.count, keeps)) {
					w.chest -= static_cast<int>(EmptyHere(w.chest, keep));
				}
			} else if (a_move.Puts()) {
				w.chest += static_cast<int>(a_move.count);
				a_game.taken.Put(CHEST, ITEM, a_move.count, a_move.number);
				a_game.empty.AfterPut(CHEST);
			} else {
				w.chest -= static_cast<int>(TakeHere(a_move.count, w.chest));
				a_game.taken.Took(CHEST, ITEM, true);
			}
		}
		static void Hears(Game& a_game, const LootEntry& a_move) { Does(a_game, a_move, a_game.ledger.Take(a_move, 0, a_game.id)); }

		// LootSync's Flush, and the server.
		void Flushes(Game& a_from)
		{
			std::vector<LootEntry> tagged;
			for (const auto& move : a_from.ledger.TakeBack()) {
				a_from.told.push_back(move);
				tagged.push_back(a_from.ledger.Sent(move, now, false, true));
			}
			for (const auto& move : std::exchange(a_from.outbox, {})) {
				(void)a_from.ledger.Sent(move, now, true);
			}
			for (const auto& move : a_from.ledger.Due(now)) {
				tagged.push_back(move);
			}
			for (auto move : tagged) {
				LootEntry numbered;
				if (busy) {
					move.answer = LootEntry::kBusy;
					CHECK(a_from.ledger.Answered(move, numbered, now) == Ledger::Mine::kNow);
				} else if (log.Report(move, a_from.id, numbered) == LootLog::Take::kNews && !lostOnTheWay) {
					Hears(us, numbered);
					Hears(them, numbered);
				}
			}
		}
		void Goes(Game& a_from, const LootEntry& a_move)
		{
			a_from.outbox.push_back(a_move);
			Flushes(a_from);
		}
		void Takes(Game& a_game, int a_count, LootEntry::Kind a_kind = LootEntry::kTake)
		{
			a_game.world.chest -= a_count;
			a_game.world.bags += a_count;
			Goes(a_game, { .holderId = CHEST, .itemId = ITEM, .count = static_cast<std::uint32_t>(a_count), .kind = a_kind });
		}
		void Puts(Game& a_game, int a_count, LootEntry::Kind a_kind = LootEntry::kPut)
		{
			a_game.world.chest += a_count;
			a_game.world.bags -= a_count;
			a_game.empty.AfterPut(CHEST);
			Goes(a_game, { .holderId = CHEST, .itemId = ITEM, .count = static_cast<std::uint32_t>(a_count), .kind = a_kind });
		}
		// Our player's take was the last of it: whether the marker went out.
		bool SaysEmpty(Game& a_game)
		{
			CHECK(a_game.world.chest == 0);
			if (!a_game.empty.AfterTake(CHEST, a_game.world.chest > 0)) {
				return false;
			}
			Goes(a_game, { .holderId = CHEST, .itemId = 0, .count = a_game.ledger.Saved().next, .kind = LootEntry::kEmptied });
			return true;
		}

		// LootSync's BeforeSave and the co-save.
		World Saves(Game& a_game)
		{
			for (const auto& move : a_game.ledger.TakeBack()) {
				(void)a_game.ledger.Sent(move, now, true, true);
			}
			for (const auto& move : std::exchange(a_game.outbox, {})) {
				(void)a_game.ledger.Sent(move, now, true);
			}
			auto save = a_game.world;
			save.mark = a_game.ledger.Saved();
			save.name = std::format("Save{}", ++saved);
			a_game.saves.Note(save.name, save.mark, a_game.ledger.StillOut());
			save.record = LootSaveRecord::Write({ save.mark.logId, save.mark.next, LootSaveRecord::Owner(a_game.identity, save.mark.logId), a_game.ledger.StillOut() });
			return save;
		}
		LootAsk Asks(Game& a_game)
		{
			const auto ask = a_game.ledger.AskDue();
			REQUIRE(ask);
			a_game.told.clear();
			CHECK(a_game.ledger.TakeBack().empty());  // not while more may come
			return *ask;
		}
		void Answers(Game& a_game, const LootAsk& a_ask)
		{
			const auto from = log.StartFor(a_ask.logId, a_ask.from);
			const auto steps = a_game.ledger.CatchUp(log.From(from), { .ask = a_ask.ask, .logId = log.Id(), .from = from, .next = log.Next() }, a_game.id,
				[&](const LootEntry& a_move) {
					const Holder holder{ .kind = a_game.world.alive ? HolderKind::kActor : HolderKind::kContainer };
					return Countable(loaded, holder, a_move.Pocket()) ? std::optional<std::int64_t>{ a_game.world.chest } : std::nullopt;
				});
			REQUIRE(steps);
			for (const auto& step : *steps) {
				Does(a_game, step.move, step.what);
			}
		}
		void CatchesUp(Game& a_game)
		{
			Answers(a_game, Asks(a_game));
			Flushes(a_game);
			CHECK(a_game.ledger.TakeBack().empty());  // once
		}
		void Joins(Game& a_game)
		{
			a_game.ledger.Disconnected();
			a_game.outbox.clear();
			a_game.ledger.Begin();
			CatchesUp(a_game);
		}
		void Reads(Game& a_game, const World& a_save, bool a_known = true)
		{
			a_game.world = a_save;
			a_game.taken.Clear();
			a_game.empty.Clear();
			a_game.outbox.clear();
			const auto out = JudgeOut(!a_save.record.empty(), LootSaveRecord::Read(LootSaveRecord::VERSION, a_save.record), a_save.mark, a_game.saves.Of(a_save.name + ".ess", a_save.mark), a_game.identity);
			a_game.ledger.Loaded(a_save.mark, out.moves, now, a_known && out.Known());
		}
		void Loads(Game& a_game, const World& a_save)
		{
			Reads(a_game, a_save);
			a_game.ledger.Begin();
			CatchesUp(a_game);
		}
		// The enemy dies in this game's world, and has what its death gives it; then the moves that waited are made.
		static void Dies(Game& a_game, int a_has)
		{
			a_game.world.alive = false;
			a_game.world.chest += a_has;
			for (const auto& move : std::exchange(a_game.world.waiting, {})) {
				Does(a_game, move, Ledger::Heard::kMake);
			}
		}
		// The game started anew: it knows nothing of its moves but the number in the save.
		static void Restarts(Game& a_game)
		{
			a_game.ledger = Ledger{};
			a_game.ledger.FirstTag(500'000);
			a_game.saves = SaveBook{};
		}
		// All there is: the chest is one, whichever game it is looked at in.
		int  All() const { return us.world.chest + us.world.bags + them.world.bags; }
		bool Same() const { return us.world.chest == them.world.chest; }
	};
}

TEST("loot and saves: what we took after the save is in the chest again when it is loaded, in every game, and not in our bags")
{
	Looting s{ 10, 0 };
	const auto save = s.Saves(s.us);
	s.Takes(s.us, 10);
	s.SaysEmpty(s.us);
	CHECK(s.them.world.chest == 0);
	s.Loads(s.us, save);  // we died: the last save
	CHECK(s.us.world.chest == 10);
	CHECK(s.us.world.bags == 0);
	CHECK(s.them.world.chest == 10);
	REQUIRE(s.us.told.size() == 1);
	CHECK(s.us.told[0].kind == LootEntry::kPut);
	CHECK(s.us.told[0].count == 10);
	s.Takes(s.us, 4);  // and taken again, by us and by them
	s.Takes(s.them, 6);
	CHECK(s.Same());
	CHECK(s.All() == 10);
}

TEST("loot and saves: what we put there after the save is in our bags again, and in no game's chest")
{
	Looting s{ 3, 8 };
	const auto save = s.Saves(s.us);
	s.Puts(s.us, 5);
	s.Puts(s.us, 2);
	s.Takes(s.us, 1);  // the sum is told, not each move
	CHECK(s.them.world.chest == 9);
	s.Loads(s.us, save);
	CHECK(s.us.world.bags == 8);
	CHECK(s.us.world.chest == 3);
	CHECK(s.them.world.chest == 3);
	REQUIRE(s.us.told.size() == 1);
	CHECK(s.us.told[0].kind == LootEntry::kTake);
	CHECK(s.us.told[0].count == 6);
}

TEST("loot and saves: what a friend took or put since the save stays theirs; what we put and they took, both have")
{
	Looting s{ 10, 5 };
	auto       save = s.Saves(s.us);
	s.Takes(s.us, 3);
	s.Takes(s.them, 4);
	s.Puts(s.them, 1);
	s.Loads(s.us, save);
	CHECK(s.us.world.chest == 7);  // 10 less their 4, and their 1
	CHECK(s.Same());
	CHECK(s.All() == 20);
	// Our put, taken by them before the load: ours again from the save, theirs by their hand (as with dropped items).
	Looting t{ 0, 5 };
	save = t.Saves(t.us);
	t.Puts(t.us, 5);
	t.Takes(t.them, 5);
	t.Loads(t.us, save);
	CHECK(t.us.world.bags == 5);
	CHECK(t.them.world.bags == 10);
	CHECK(t.us.world.chest == 0);
	CHECK(t.Same());
}

TEST("loot and saves: a friend who emptied the chest after our take did not empty it of what the save gives back")
{
	Looting s{ 10, 0 };
	const auto save = s.Saves(s.us);
	s.Takes(s.us, 6);
	s.Takes(s.them, 4);
	s.SaysEmpty(s.them);
	s.Loads(s.us, save);
	CHECK(s.us.world.chest == 6);
	CHECK(s.Same());
	CHECK(s.All() == 10);
	s.Takes(s.them, 6);  // theirs now: this time it is empty here too
	CHECK(s.SaysEmpty(s.them));  // said once more: it held something again
	CHECK(s.us.world.chest == 0);
	CHECK(s.All() == 10);
}

TEST("loot and saves: loaded again and again, an older save and a newer one, nothing is told twice")
{
	Looting s{ 10, 0 };
	const auto older = s.Saves(s.us);
	s.Takes(s.us, 4);
	const auto newer = s.Saves(s.us);
	for (int i = 0; i < 3; ++i) {
		s.Loads(s.us, older);
		CHECK(s.us.told.size() == (i == 0 ? 1u : 0u));  // the opposite is in the log: the sum from there is nothing
		CHECK(s.us.world.chest == 10);
		CHECK(s.us.world.bags == 0);
		CHECK(s.Same());
	}
	s.Loads(s.us, newer);  // it holds the take, and lacks what was told since: that is taken back in turn
	CHECK(s.us.world.bags == 4);
	CHECK(s.us.world.chest == 6);
	CHECK(s.Same());
	s.Loads(s.us, older);
	CHECK(s.us.world.chest == 10);
	CHECK(s.Same());
	// Two loads in a row, the second before what the first had undone was told.
	s.Takes(s.us, 1);
	s.Reads(s.us, older);
	s.us.ledger.Begin();
	s.Answers(s.us, s.Asks(s.us));
	s.Loads(s.us, older);
	CHECK(s.us.world.chest == 10);
	CHECK(s.Same());
	// ... and before the first one's catch-up came.
	s.Takes(s.us, 2);
	s.Reads(s.us, older);
	s.us.ledger.Begin();
	REQUIRE(s.us.ledger.AskDue());
	s.Loads(s.us, older);
	CHECK(s.us.world.chest == 10);
	CHECK(s.Same());
	CHECK(s.All() == 10);
}

TEST("loot and saves: joined again with an older save, and with none of this session")
{
	Looting s{ 10, 0 };
	const auto save = s.Saves(s.us);
	s.Takes(s.us, 4);
	s.us.ledger.Disconnected();
	s.Reads(s.us, save);  // played alone from it
	s.Joins(s.us);
	CHECK(s.us.world.chest == 10);
	CHECK(s.Same());
	// The game started anew in between: no move is out by its tag.
	s.Takes(s.us, 3);
	Looting::Restarts(s.us);
	s.Reads(s.us, save);
	s.Joins(s.us);
	CHECK(s.us.world.chest == 10);
	CHECK(s.Same());
	// A world that never was in a session, or was in another one: every move of ours is one it lacks.
	s.Takes(s.us, 5);
	s.Loads(s.us, { .chest = 10, .bags = 1, .mark = { .logId = 3, .next = 40 } });
	CHECK(s.us.world.chest == 10);
	CHECK(s.us.world.bags == 1);
	CHECK(s.Same());
	s.Takes(s.them, 2);  // that session's number is none of this one's: a friend's low number is news here
	s.Takes(s.us, 5);
	s.Loads(s.us, { .chest = 10, .bags = 1, .mark = { .logId = 3, .next = 40 } });
	CHECK(s.us.world.chest == 8);
	CHECK(s.us.world.bags == 1);
	CHECK(s.Same());
	CHECK(s.us.ledger.Saved().next == s.log.Next());
}

TEST("loot and saves: in a new session the log has none of ours, and nothing is told")
{
	Looting s{ 10, 0 };
	s.Takes(s.us, 4);
	const auto save = s.Saves(s.us);
	s.log.Restart(78);
	s.Reads(s.us, save);
	s.Joins(s.us);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.chest == 6);
	CHECK(s.us.world.bags == 4);
}

TEST("loot and saves: a save made while our move was on its way holds it; so does our world when its echo was lost")
{
	Looting s{ 10, 0 };
	s.lostOnTheWay = true;
	s.Takes(s.us, 4);
	const auto save = s.Saves(s.us);
	CHECK(s.us.ledger.StillOut().size() == 1);
	CHECK(save.mark.next == 1);
	s.lostOnTheWay = false;
	s.Joins(s.them);
	CHECK(s.them.world.chest == 6);
	for (int i = 0; i < 2; ++i) {  // each time that save is loaded in this run of the game
		s.Loads(s.us, save);
		CHECK(s.us.told.empty());
		CHECK(s.us.world.chest == 6);
		CHECK(s.us.world.bags == 4);
		CHECK(s.Same());
	}
	// The connection lost with the echo, joined again long after: the world holds the move still.
	s.lostOnTheWay = true;
	s.Takes(s.us, 1);
	s.lostOnTheWay = false;
	s.us.ledger.Disconnected();
	s.Joins(s.them);
	s.us.ledger.Begin();
	s.us.ledger.Expire(T0 + 10min);
	CHECK(s.us.ledger.Out() == 0);
	CHECK(s.us.ledger.Lost() == 1);
	s.CatchesUp(s.us);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.chest == 5);
	CHECK(s.Same());
	CHECK(s.All() == 10);
}

TEST("loot and saves: a save without the record, our move on its way, loaded once the game was started anew: nothing is lost, though it may be there twice")
{
	for (const bool arrived : { true, false }) {
		// A take: in the save's bags.
		Looting s{ 10, 0 };
		s.lostOnTheWay = true;
		s.busy = !arrived;
		s.Takes(s.us, 4);
		auto save = s.Saves(s.us);
		save.record.clear();
		s.lostOnTheWay = s.busy = false;
		s.Joins(s.them);
		Looting::Restarts(s.us);
		s.Loads(s.us, save);
		CHECK(s.us.world.bags == 4);
		CHECK(s.us.world.chest == 6);
		CHECK(s.them.world.chest == 10);
		// All of it taken: our copy has none, so there is nothing to give back, and it is there once.
		Looting all{ 10, 0 };
		all.lostOnTheWay = true;
		all.busy = !arrived;
		all.Takes(all.us, 10);
		save = all.Saves(all.us);
		save.record.clear();
		all.lostOnTheWay = all.busy = false;
		all.Joins(all.them);
		Looting::Restarts(all.us);
		all.Loads(all.us, save);
		CHECK(all.us.world.bags == 10);
		CHECK(all.them.world.chest == (arrived ? 0 : 10));
		// A put: in the save's chest, and it stays there.
		Looting t{ 0, 5 };
		t.lostOnTheWay = true;
		t.busy = !arrived;
		t.Puts(t.us, 5);
		save = t.Saves(t.us);
		save.record.clear();
		t.lostOnTheWay = t.busy = false;
		t.Joins(t.them);
		Looting::Restarts(t.us);
		t.Loads(t.us, save);
		CHECK(t.us.world.bags == 0);
		CHECK(t.us.world.chest == 5);
	}
}

TEST("loot saves: a save's page is found by its name with folder, .ess and any case, is the newest of that name, and only for the ledger it had")
{
	SaveBook           book;
	const Ledger::Mark mark{ .logId = 5, .next = 9 };
	CHECK(!book.Of("Quicksave0", mark));
	book.Note("Quicksave0", mark, { Take(0xA, 0xF, 3) });
	REQUIRE(book.Of("C:\\Saves\\quicksave0.ESS", mark));
	CHECK(book.Of("Quicksave0", mark)->size() == 1);
	CHECK(!book.Of("Quicksave0", { .logId = 5, .next = 10 }));  // another file has that name now
	CHECK(!book.Of("Quicksave", mark));
	book.Note("QUICKSAVE0", mark, {});
	REQUIRE(book.Of("Quicksave0", mark));
	CHECK(book.Of("Quicksave0", mark)->empty());
	CHECK(book.Size() == 1);
	book.Note("", mark, { Take(0xA, 0xF, 3) });  // no name: nothing to find it by
	CHECK(!book.Of("", mark));
	for (std::size_t i = 0; i < SaveBook::MAX_SAVES; ++i) {
		book.Note(std::format("Save{}", i), mark, {});
	}
	CHECK(book.Size() == SaveBook::MAX_SAVES);
	CHECK(!book.Of("Quicksave0", mark));  // the oldest goes
	CHECK(book.Of("Save0", mark));
}

TEST("loot and saves: out of a living person's pockets and into them, taken back by the same kinds")
{
	Looting s{ 6, 3 };
	const auto save = s.Saves(s.us);
	s.Takes(s.us, 2, LootEntry::kPick);
	s.Loads(s.us, save);
	REQUIRE(s.us.told.size() == 1);
	CHECK(s.us.told[0].kind == LootEntry::kPlant);
	CHECK(s.us.told[0].count == 2);
	CHECK(s.Same());
	s.Puts(s.us, 3, LootEntry::kPlant);
	s.Loads(s.us, save);
	REQUIRE(s.us.told.size() == 1);
	CHECK(s.us.told[0].kind == LootEntry::kPick);
	CHECK(s.us.told[0].count == 3);
	CHECK(s.us.world.chest == 6);
	CHECK(s.Same());
}

TEST("loot and saves: stolen goods a load takes back out of the others' games go back as stolen from the same")
{
	constexpr std::uint32_t INN = 0x35D44;
	Looting                 s{ 6, 3 };
	const auto              save = s.Saves(s.us);
	s.us.world.chest -= 2;
	s.us.world.bags += 2;
	s.Goes(s.us, { .holderId = Looting::CHEST, .itemId = Looting::ITEM, .count = 2, .stolenFrom = INN, .kind = LootEntry::kTake });
	s.Loads(s.us, save);
	REQUIRE(s.us.told.size() == 1);
	CHECK(s.us.told[0].kind == LootEntry::kPut);
	CHECK(s.us.told[0].count == 2);
	CHECK(s.us.told[0].stolenFrom == INN);
	CHECK(s.Same());
}

TEST("loot and saves: of one stolen arrow and nine clean ones a load takes back, one comes back stolen")
{
	constexpr std::uint32_t INN = 0x35D44;
	constexpr std::uint32_t SMITH = 0x13475;
	const auto take = [](Looting& a_s, std::uint32_t a_count, std::uint32_t a_from) {
		a_s.us.world.chest -= static_cast<int>(a_count);
		a_s.us.world.bags += static_cast<int>(a_count);
		a_s.Goes(a_s.us, { .holderId = Looting::CHEST, .itemId = Looting::ITEM, .count = a_count, .stolenFrom = a_from, .kind = LootEntry::kTake });
	};
	{
		Looting    s{ 12, 0 };
		const auto save = s.Saves(s.us);
		take(s, 1, INN);
		take(s, 9, 0);
		s.Loads(s.us, save);
		REQUIRE(s.us.told.size() == 2);
		CHECK(s.us.told[0].kind == LootEntry::kPut);
		CHECK(s.us.told[0].count == 9);
		CHECK(s.us.told[0].stolenFrom == 0);
		CHECK(s.us.told[1].kind == LootEntry::kPut);
		CHECK(s.us.told[1].count == 1);
		CHECK(s.us.told[1].stolenFrom == INN);
		CHECK(s.Same());
	}
	{
		// Two owners' goods go back to each.
		Looting    s{ 12, 0 };
		const auto save = s.Saves(s.us);
		take(s, 2, INN);
		take(s, 3, SMITH);
		s.Loads(s.us, save);
		REQUIRE(s.us.told.size() == 2);
		CHECK(s.us.told[0].count == 3);
		CHECK(s.us.told[0].stolenFrom == SMITH);
		CHECK(s.us.told[1].count == 2);
		CHECK(s.us.told[1].stolenFrom == INN);
		CHECK(s.Same());
	}
	{
		// Stolen ones taken, clean ones put in their place: as many as before, and not the same.
		Looting    s{ 6, 4 };
		const auto save = s.Saves(s.us);
		take(s, 4, INN);
		s.Puts(s.us, 4);
		s.Loads(s.us, save);
		REQUIRE(s.us.told.size() == 2);
		CHECK(s.us.told[0].kind == LootEntry::kPut);
		CHECK(s.us.told[0].stolenFrom == INN);
		CHECK(s.us.told[1].kind == LootEntry::kTake);
		CHECK(s.us.told[1].stolenFrom == 0);
		CHECK(s.Same());
	}
}

TEST("loot and saves: a friend who takes the stolen goods we had put in leaves the clean ones to be taken back")
{
	constexpr std::uint32_t INN = 0x35D44;
	Looting                 s{ 0, 8 };
	const auto              save = s.Saves(s.us);
	for (const auto from : { INN, 0u }) {
		s.us.world.chest += 3;
		s.us.world.bags -= 3;
		s.Goes(s.us, { .holderId = Looting::CHEST, .itemId = Looting::ITEM, .count = 3, .stolenFrom = from, .kind = LootEntry::kPut });
	}
	s.them.world.chest -= 3;
	s.them.world.bags += 3;
	s.Goes(s.them, { .holderId = Looting::CHEST, .itemId = Looting::ITEM, .count = 3, .stolenFrom = INN, .kind = LootEntry::kTake });
	s.Loads(s.us, save);
	REQUIRE(s.us.told.size() == 1);
	CHECK(s.us.told[0].kind == LootEntry::kTake);
	CHECK(s.us.told[0].count == 3);
	CHECK(s.us.told[0].stolenFrom == 0);
	CHECK(s.Same());
}

TEST("loot and saves: a taking back the session refuses is over: nothing moves in the ledger, and it is not told again")
{
	Looting s{ 10, 0 };
	const auto save = s.Saves(s.us);
	s.Takes(s.us, 4);
	s.Reads(s.us, save);
	s.us.ledger.Begin();
	s.Answers(s.us, s.Asks(s.us));
	const auto told = s.us.ledger.TakeBack();
	REQUIRE(told.size() == 1);
	const auto mark = s.us.ledger.Saved();
	auto       refused = s.us.ledger.Sent(told[0], T0);
	CHECK(s.us.ledger.Out() == 1);
	refused.answer = LootEntry::kRefused;
	LootEntry sent;
	CHECK(s.us.ledger.Answered(refused, sent) == Ledger::Mine::kNow);
	CHECK(s.us.ledger.Out() == 0);
	CHECK(s.us.ledger.Saved() == mark);
	CHECK(s.us.ledger.TakeBack().empty());
	CHECK(s.us.world.chest == 10);
}

TEST("loot and saves: what a friend puts into the chest after taking what we had put there stays")
{
	Looting s{ 0, 5 };
	const auto save = s.Saves(s.us);
	s.Puts(s.us, 5);
	s.Takes(s.them, 5);
	s.Puts(s.them, 2);
	s.Loads(s.us, save);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.chest == 2);
	CHECK(s.Same());
	CHECK(s.us.world.bags == 5);
}

TEST("loot and saves: what we take before the catch-up is done is told after what the load undid")
{
	enum class Then
	{
		kSent,
		kBusy,   // answered busy, and sent again
		kSaved,  // a save between, and that loaded
	};
	for (const auto then : { Then::kSent, Then::kBusy, Then::kSaved }) {
		Looting    s{ 10, 0 };
		const auto save = s.Saves(s.us);
		s.Takes(s.us, 4);
		s.Reads(s.us, save);
		s.us.ledger.Begin();
		const auto ask = s.Asks(s.us);
		s.Takes(s.us, 10);
		s.Flushes(s.us);
		CHECK(s.them.world.chest == 6);  // not told yet
		s.Answers(s.us, ask);
		if (then == Then::kBusy) {
			s.busy = true;
			s.Flushes(s.us);
			s.busy = false;
			CHECK(s.them.world.chest == 6);
			s.now += Ledger::AGAIN_AFTER;
		} else if (then == Then::kSaved) {
			const auto between = s.Saves(s.us);
			s.Loads(s.us, between);
		}
		s.Flushes(s.us);
		CHECK(s.us.world.chest == 0);
		CHECK(s.Same());
		CHECK(s.All() == 10);
	}
}

TEST("loot and saves: a save made while a load's catch-up is coming, or before what it undid was told, loses none of it")
{
	for (const bool done : { false, true }) {
		for (const bool atOnce : { false, true }) {
			Looting s{ 10, 0 };
			const auto save = s.Saves(s.us);
			s.Takes(s.us, 4);
			s.Reads(s.us, save);
			s.us.ledger.Begin();
			const auto ask = s.Asks(s.us);
			if (done) {
				s.Answers(s.us, ask);
			}
			const auto between = s.Saves(s.us);
			if (!atOnce) {
				if (!done) {
					s.Answers(s.us, ask);
				}
				s.Flushes(s.us);
				CHECK(s.Same());
			}
			s.Loads(s.us, between);
			CHECK(s.us.world.chest == 10);
			CHECK(s.us.world.bags == 0);
			CHECK(s.Same());
		}
	}
}

TEST("loot and saves: a friend emptied the chest before our take, and our game heard it only with the load: what we took is still there")
{
	Looting s{ 10, 0 };
	s.them.world.chest = 4;  // their game's roll
	const auto save = s.Saves(s.us);
	s.lostOnTheWay = true;
	s.Takes(s.them, 4);
	CHECK(s.SaysEmpty(s.them));
	s.Takes(s.us, 10);
	s.lostOnTheWay = false;
	s.Loads(s.us, save);
	CHECK(s.us.world.chest == 6);
	CHECK(s.us.world.bags == 0);
	CHECK(s.Same());
	CHECK(s.All() == 10);
}

TEST("loot and saves: a friend and we took the last of it before either heard the other: a load gives nothing back that they have")
{
	for (const int ours : { 10, 4 }) {
		Looting    s{ 10, 0 };
		const auto save = s.Saves(s.us);
		s.lostOnTheWay = true;
		s.Takes(s.them, 10);
		s.Takes(s.us, ours);
		s.lostOnTheWay = false;
		s.Loads(s.us, save);
		CHECK(s.us.told.empty());
		CHECK(s.us.world.chest == 0);
		CHECK(s.Same());
		CHECK(s.All() == 10);
	}
	// They took a part, so our take found the rest.
	Looting    s{ 10, 0 };
	const auto save = s.Saves(s.us);
	s.lostOnTheWay = true;
	s.Takes(s.them, 7);
	s.Takes(s.us, 10);
	s.them.world.chest = 0;  // what the session made of ours in their copy
	s.lostOnTheWay = false;
	s.Reads(s.us, save);
	s.us.ledger.Begin();
	const auto ask = s.Asks(s.us);
	s.Takes(s.us, 2);  // and two again before the catch-up is done
	s.Answers(s.us, ask);
	s.Flushes(s.us);
	CHECK(s.us.told.size() == 1);
	CHECK(s.us.world.chest == 1);
	CHECK(s.Same());
	CHECK(s.All() == 10);
}

TEST("loot and saves: the games' rolls differ, and a friend took more after our take than our copy had: no more is told back than there is here")
{
	Looting s{ 4, 0 };
	s.them.world.chest = 10;
	const auto save = s.Saves(s.us);
	s.Takes(s.us, 4);
	s.Takes(s.them, 6);
	CHECK(s.them.world.chest == 0);
	s.Loads(s.us, save);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.chest == 0);
	CHECK(s.Same());
}

TEST("loot and saves: a friend took the last of our put just before our taking back came: loaded once more, nothing is told")
{
	Looting    s{ 0, 5 };
	const auto save = s.Saves(s.us);
	s.Puts(s.us, 5);
	s.Takes(s.them, 3);
	s.Reads(s.us, save);
	s.us.ledger.Begin();
	s.Answers(s.us, s.Asks(s.us));
	s.Takes(s.them, 2);
	s.Flushes(s.us);
	CHECK(s.us.told.size() == 1);
	CHECK(s.Same());
	s.Loads(s.us, save);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.chest == 0);
	CHECK(s.Same());
}

TEST("loot and saves: an enemy we killed after the save is alive again: what a friend took from its body is gone from it once it dies again")
{
	Looting s{ 0, 0 };
	s.us.world.alive = s.them.world.alive = true;
	const auto save = s.Saves(s.us);
	Looting::Dies(s.us, 3);
	Looting::Dies(s.them, 3);
	s.Takes(s.them, 1);
	s.Takes(s.us, 2);
	CHECK(s.them.world.chest == 0);
	s.Loads(s.us, save);  // we died in that fight
	CHECK(s.us.world.waiting.size() == 1);
	CHECK(s.them.world.chest == 2);  // ours, back in their body of it
	Looting::Dies(s.us, 3);
	CHECK(s.us.world.chest == 2);
	CHECK(s.Same());
	CHECK(s.All() == 3);
}

TEST("loot rules: what a holder has is counted where its place is loaded, never on an actor alive here")
{
	const Holder chest{ .kind = HolderKind::kContainer };
	const Holder living{ .kind = HolderKind::kActor };
	const Holder body{ .kind = HolderKind::kActor, .dead = true };
	CHECK(Countable(true, chest));
	CHECK(Countable(true, body));
	CHECK(!Countable(true, living));
	// ... but for what goes out of their pockets, or into them: that is made while they live.
	CHECK(Countable(true, living, true));
	CHECK(Countable(true, body, true));
	CHECK(!Countable(false, living, true));
	CHECK(!Countable(true, Holder{ .kind = HolderKind::kActor, .follower = true }, true));
	CHECK(!Countable(false, chest));
	CHECK(!Countable(false, body));
}

TEST("loot and saves: a chest whose place is not loaded as the catch-up ends: our whole take is told")
{
	Looting    s{ 10, 0 };
	const auto save = s.Saves(s.us);
	s.Takes(s.us, 4);
	s.loaded = false;
	s.Loads(s.us, save);
	CHECK(s.us.told.size() == 1);
	CHECK(s.us.world.chest == 10);
	CHECK(s.Same());
}

TEST("loot and saves: what we put there while the catch-up is coming stays, whatever a friend emptied before")
{
	Looting    s{ 10, 5 };
	const auto save = s.Saves(s.us);
	s.lostOnTheWay = true;
	s.Takes(s.them, 10);
	CHECK(s.SaysEmpty(s.them));
	s.lostOnTheWay = false;
	s.Reads(s.us, save);
	s.us.ledger.Begin();
	const auto ask = s.Asks(s.us);
	s.Puts(s.us, 5);
	s.Answers(s.us, ask);
	s.Flushes(s.us);
	CHECK(s.us.world.chest == 5);
	CHECK(s.us.world.bags == 0);
	CHECK(s.Same());
	CHECK(s.All() == 20);
	// Their game's roll was more than ours, and they took it all: not out of what we put in.
	Looting t{ 4, 5 };
	t.them.world.chest = 10;
	t.lostOnTheWay = true;
	t.Takes(t.them, 10);
	t.lostOnTheWay = false;
	t.us.ledger.Begin();
	const auto again = t.Asks(t.us);
	t.Puts(t.us, 5);
	t.Answers(t.us, again);
	t.Flushes(t.us);
	CHECK(t.us.world.chest == 5);
	CHECK(t.Same());
}

TEST("loot and saves: the connection lost with a move waiting, or with what a load undid not told yet: told once we are back in that session")
{
	Looting    s{ 10, 0 };
	const auto save = s.Saves(s.us);
	s.us.ledger.Begin();
	(void)s.Asks(s.us);
	s.Takes(s.us, 4);  // waits for the catch-up, which never comes
	CHECK(s.them.world.chest == 10);
	s.Joins(s.us);
	CHECK(s.us.world.chest == 6);
	CHECK(s.Same());
	s.Reads(s.us, save);
	s.us.ledger.Begin();
	s.Answers(s.us, s.Asks(s.us));
	s.Joins(s.us);  // back before a frame told it
	CHECK(s.us.world.chest == 10);
	CHECK(s.Same());
	CHECK(s.All() == 10);
}

TEST("loot and saves: a move answered busy is the save's, whether it was answered before the save or after")
{
	for (const bool before : { false, true }) {
		for (const bool resent : { false, true }) {
			Looting s{ 10, 0 };
			auto    save = s.Saves(s.us);
			if (before) {
				s.busy = true;
				s.Takes(s.us, 4);
				s.busy = false;
				save = s.Saves(s.us);
			} else {
				// Out at the save, answered after it.
				s.us.world.chest -= 4;
				s.us.world.bags += 4;
				auto move = s.us.ledger.Sent({ .holderId = Looting::CHEST, .itemId = Looting::ITEM, .count = 4, .kind = LootEntry::kTake }, s.now);
				save = s.Saves(s.us);
				move.answer = LootEntry::kBusy;
				LootEntry sent;
				CHECK(s.us.ledger.Answered(move, sent, s.now) == Ledger::Mine::kNow);
			}
			CHECK(s.us.ledger.StillOut().size() == 1);
			CHECK(s.them.world.chest == 10);
			if (resent) {
				s.now += Ledger::AGAIN_AFTER;
				s.Flushes(s.us);
				CHECK(s.them.world.chest == 6);
			}  // else loaded before it went again: the save's page has it sent
			s.Loads(s.us, save);
			CHECK(s.us.told.empty());
			CHECK(s.us.world.chest == 6);
			CHECK(s.us.world.bags == 4);
			CHECK(s.Same());
		}
	}
}

TEST("loot and saves: a save whose ledger can't be read undoes none of our moves; a session's end forgets what was not told yet")
{
	Looting s{ 10, 0 };
	s.Takes(s.us, 4);
	const auto save = s.Saves(s.us);
	Looting::Restarts(s.us);
	s.Reads(s.us, { .chest = save.chest, .bags = save.bags }, false);
	s.us.ledger.Begin();
	s.CatchesUp(s.us);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.bags == 4);
	CHECK(s.Same());
	// The connection lost between a catch-up and the telling, and then another session.
	Looting    t{ 10, 0 };
	const auto older = t.Saves(t.us);
	t.Takes(t.us, 4);
	t.Reads(t.us, older);
	t.us.ledger.Begin();
	t.Answers(t.us, t.Asks(t.us));
	CHECK(t.us.ledger.AnyTakesUndone(Looting::CHEST, 0));
	t.log.Restart(78);
	t.Joins(t.us);
	CHECK(t.us.told.empty());
	CHECK(t.log.Next() == 1);
}

TEST("loot and saves: a spawn's body keeps its spawner's name, holders and items apart, and a sum past what one move carries goes in several")
{
	Ledger ledger;
	ledger.Loaded({ .logId = 5, .next = 1 });
	ledger.Begin();
	const auto ask = ledger.AskDue();
	REQUIRE(ask);
	auto body = Take(0xFF000801, 0xF, 7);
	body.spawner = 2;
	auto own = body;
	own.spawner = 1;
	auto housed = Take(0x1A332, 0x12EB7, 1);
	housed.house = 0x165A3;
	const auto undoing = [](LootEntry a_move, std::uint32_t a_house = 0) {
		a_move.undo = true;
		a_move.house = a_house;
		return a_move;
	};
	std::uint32_t n = 0;
	for (const auto& move : { body, own, housed, Put(0x1A333, 0xF, Protocol::MAX_LOOT_COUNT), Put(0x1A333, 0xF, 5), Emptied(0x1A332, 1) }) {
		CHECK(ledger.Take(Numbered(move, ++n, 1), ask->ask, 1) == Ledger::Heard::kUndone);
	}
	CHECK(ledger.AnyTakesUndone(0xFF000801, 2));
	CHECK(!ledger.AnyTakesUndone(0xFF000801, 3));
	CHECK(!ledger.AnyTakesUndone(0x1A333, 0));  // a put undone: nothing more is there
	CHECK(ledger.CaughtUp({ .ask = ask->ask, .logId = 5, .from = 1, .next = n + 1 }));
	const auto told = ledger.TakeBack();
	REQUIRE(told.size() == 5);
	CHECK(told[0] == undoing(Put(0x1A332, 0x12EB7, 1), 0x165A3));
	CHECK(told[1] == undoing(Take(0x1A333, 0xF, Protocol::MAX_LOOT_COUNT)));
	CHECK(told[2] == undoing(Take(0x1A333, 0xF, 5)));
	auto back = undoing(Put(0xFF000801, 0xF, 7));
	back.spawner = 1;
	CHECK(told[3] == back);
	back.spawner = 2;
	CHECK(told[4] == back);
	CHECK(!ledger.AnyTakesUndone(0xFF000801, 2));
}

// ---- moves that wait ----------------------------------------------------------------------------------------------

TEST("loot waiting: each holder's moves in order, a waiting one holding back its later ones, other holders not")
{
	Waiting waiting;
	waiting.Add(Numbered(Put(0xA, 0xF, 5), 1, 2), T0);
	waiting.Add(Numbered(Take(0xA, 0xF, 5), 2, 2), T0);
	waiting.Add(Numbered(Take(0xB, 0xF, 1), 3, 2), T0);
	CHECK(waiting.Has(0xA));
	CHECK(!waiting.Has(0xC));
	std::vector<std::uint32_t> tried;
	waiting.Retry(T0, [&](const LootEntry& a_move) {
		tried.push_back(a_move.number);
		return a_move.holderId == 0xA ? Verdict::kWait : Verdict::kMake;
	});
	CHECK((tried == std::vector<std::uint32_t>{ 1, 3 }));
	CHECK(waiting.Size() == 2);
	tried.clear();
	waiting.Retry(T0, [&](const LootEntry& a_move) {
		tried.push_back(a_move.number);
		return a_move.number == 1 ? Verdict::kMake : Verdict::kSkip;
	});
	CHECK((tried == std::vector<std::uint32_t>{ 1, 2 }));
	CHECK(waiting.Size() == 0);

	std::vector<std::uint32_t> all;
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 4, 2), T0);
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 5, 2), T0);
	waiting.ForEach([&](const LootEntry& a_move) { all.push_back(a_move.number); });
	CHECK((all == std::vector<std::uint32_t>{ 4, 5 }));
	waiting.Clear();
	CHECK(waiting.Size() == 0);
}

TEST("loot waiting: a waiting move that fails is left out of the list and of the save, and the ones behind it are made")
{
	Waiting waiting;
	waiting.Add(Numbered(Put(0xA, 0x1397E, 1), 1, 2), T0);
	waiting.Add(Numbered(Put(0xA, 0xF, 5), 2, 2), T0);
	std::vector<std::uint32_t> made;
	std::vector<std::uint32_t> failed;
	const auto                 make = [&](const LootEntry& a_move) {
        if (a_move.number == 1) {
            throw std::runtime_error("this one");
        }
        made.push_back(a_move.number);
        return Verdict::kMake;
	};
	const auto leftOut = [&](const LootEntry& a_move, const char* a_why) {
		CHECK(std::string_view{ a_why } == "this one");
		failed.push_back(a_move.number);
	};
	// BREAK: the first throws out of the list, stays in it, and the second is never reached: each time, after each load too.
	waiting.Retry(T0, [&](const LootEntry& a_move) { return EachRules::Or(a_move, make, leftOut, Verdict::kSkip); });
	CHECK((made == std::vector<std::uint32_t>{ 2 }));
	CHECK((failed == std::vector<std::uint32_t>{ 1 }));
	CHECK(waiting.Size() == 0);
	std::size_t saved = 0;
	waiting.ForEach([&](const LootEntry&) { ++saved; });
	CHECK(saved == 0);

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/LootSync.cpp"));
	CHECK(code.contains("return EachRules::Or(a_move, Make, LeftOut, LootRules::Verdict::kSkip);"));
}

// What is thrown on the way of a load, at each of its points, leaves no ledger but an unknown one: the world before's would go into
// the next save, and the moves that world had would never be asked for in this one.
TEST("loot load: whatever fails on its way, the ledger of the world before is gone and every move is asked for")
{
	for (int at = 0; at < 4; ++at) {
		Ledger  ledger;
		Waiting waiting;
		ledger.Loaded({ .logId = 5, .next = 160 });  // the world before
		waiting.Add(Numbered(Take(0xA, 0xF, 1), 150, 2), T0);
		const auto fails = [&](int a_point) {
			if (at == a_point) {
				throw std::runtime_error("planted");
			}
		};
		bool thrown = false;
		try {
			TakeWorld(ledger, waiting, true, T0, [&] {
				CHECK(ledger.Saved().logId == 0u);  // before anything that can fail
				CHECK(waiting.Size() == 0);
				fails(0);
				ledger.Loaded({ .logId = 5, .next = 100 }, {}, T0);
				fails(1);
				waiting.Add(Numbered(Take(0xB, 0xF, 1), 90, 2), T0);
				fails(2);
			});
		} catch (const std::exception&) {
			thrown = true;
		}
		CHECK(thrown == (at < 3));
		const auto ask = ledger.AskDue();
		REQUIRE(ask);  // from the world, once
		CHECK(!ledger.AskDue());
		CHECK(ledger.Asking());
		if (at < 3) {
			CHECK((ledger.Saved().logId == 0u && ledger.Saved().next == 1u));
			CHECK((ask->logId == 0u && ask->from == 1u));
			CHECK(waiting.Size() == 0);  // each comes with the ask: none twice
		} else {
			CHECK((ledger.Saved().logId == 5u && ledger.Saved().next == 100u));
			CHECK(ask->from == 100u);
			CHECK(waiting.Size() == 1);
		}
	}
	Ledger  alone;
	Waiting none;
	alone.Loaded({ .logId = 5, .next = 160 });
	TakeWorld(alone, none, false, T0, [&] { alone.Loaded({ .logId = 6, .next = 3 }); });
	CHECK(!alone.Asking());  // no session: nobody to ask
	CHECK(alone.Saved().logId == 6u);

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/LootSync.cpp"));
	const auto from = code.find("void AfterLoad(bool a_worked)");
	REQUIRE(from != std::string::npos);
	const auto body = code.substr(from, code.find("\n\t}\n", from) - from);
	const auto taken = body.find("LootRules::TakeWorld(ledger, waiting, ourId != 0, Clock::now(), [&] {");
	REQUIRE(taken != std::string::npos);
	for (const std::string_view step : { "Forget();", "LootRules::JudgeOut(", "ledger.Loaded(mark, out.moves", "Wait(move, now, {});" }) {
		const auto at = body.find(step);
		CHECK((at != std::string::npos && at > taken && at < body.find("\n\t\t});", taken)));
	}
}

TEST("loot: our player is told once a session that a move was left out")
{
	EachRules::Told told;
	CHECK(!told.Due());
	told.Failed();
	told.Failed();
	CHECK(told.Due());
	CHECK(!told.Due());
	told.Failed();
	CHECK(!told.Due());
	told.NewSession();
	CHECK(!told.Due());
	told.Failed();
	CHECK(told.Due());
}

TEST("loot waiting: what was taken from a body a spell has up waits for its fall, however long, and is made then")
{
	Waiting waiting;
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 1, 2), T0);
	Holder     body{ .kind = HolderKind::kActor, .raised = true };
	const auto judge = [&](const LootEntry&) { return Judge(true, body, Item{ .kind = ItemKind::kWeapon }, false).verdict; };
	waiting.Retry(T0, judge);
	waiting.Retry(T0 + Waiting::LIVING_WAIT + 1s, judge);
	waiting.Retry(T0 + 10h, judge);
	CHECK(waiting.Size() == 1);
	CHECK(waiting.Expired() == 0);
	body = { .kind = HolderKind::kActor, .dead = true };  // it fell
	CHECK(Judge(true, body, Item{ .kind = ItemKind::kWeapon }, false).verdict == Verdict::kMake);
	waiting.Retry(T0 + 10h, judge);
	CHECK(waiting.Size() == 0);
}

TEST("loot waiting: a body alive here is waited for LIVING_WAIT, counted from when it was first seen alive; past MAX_WAITING the oldest is handed back")
{
	Waiting waiting;
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 1, 2), T0);
	const auto alive = [](const LootEntry&) { return Verdict::kDead; };
	waiting.Retry(T0 + 1h, alive);  // unloaded an hour, then seen alive: the wait starts now
	waiting.Retry(T0 + 1h + Waiting::LIVING_WAIT, alive);
	CHECK(waiting.Size() == 1);
	waiting.Retry(T0 + 1h + Waiting::LIVING_WAIT + 1s, alive);
	CHECK(waiting.Size() == 0);
	CHECK(waiting.Expired() == 1);

	// Unloaded again in between: the living wait starts over.
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 2, 2), T0);
	waiting.Retry(T0, alive);
	waiting.Retry(T0 + 9min, [](const LootEntry&) { return Verdict::kWait; });
	waiting.Retry(T0 + 12min, alive);
	waiting.Retry(T0 + 21min, alive);
	CHECK(waiting.Size() == 1);

	waiting.Clear();
	for (std::uint32_t i = 0; i <= Waiting::MAX_WAITING; ++i) {
		const auto lost = waiting.Add(Numbered(Take(i % 2 == 0 ? 0xB : 0xA, 0xF, 1), i + 1, 2), T0);
		CHECK(lost.has_value() == (i == Waiting::MAX_WAITING));
		CHECK((!lost || lost->number == 1u));  // the oldest of all, whichever holder's
	}
	CHECK(waiting.Size() == Waiting::MAX_WAITING);
	CHECK(Waiting::MAX_WAITING >= Protocol::MAX_LOOT_LOG);  // a whole session's log fits
	CHECK(waiting.Dropped() == 1);
	std::uint32_t first = 0;
	waiting.ForEach([&](const LootEntry& a_move) {
		if (first == 0) {
			first = a_move.number;
		}
	});
	CHECK(first == 2);
}

TEST("loot waiting: a holder that is not in memory is waited for if a plugin here numbers it, and passed over if none does")
{
	CHECK(Absent(false, true, false) == Verdict::kFar);
	CHECK(Absent(false, false, false) == Verdict::kSkip);  // its plugin is not here
	CHECK(Absent(true, false, false) == Verdict::kSkip);   // made as a game ran
	CHECK(Absent(false, true, true) == Verdict::kSkip);    // a stash or a trader's chest: never shared
}

TEST("loot waiting: a far holder is not tried until it came; then its moves are made in order, once")
{
	Waiting waiting;
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 1, 2), T0);
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 2, 2), T0);
	waiting.Add(Numbered(Take(0xB, 0xF, 1), 3, 2), T0);
	int                        tries = 0;
	bool                       here = false;
	std::vector<std::uint32_t> made;
	const auto                 look = [&](const LootEntry& a_move) {
        ++tries;
        if (a_move.holderId == 0xA && here) {
            made.push_back(a_move.number);
            return Verdict::kMake;
        }
        return Verdict::kFar;
	};
	waiting.Retry(T0, look);
	CHECK(tries == 2);  // each holder's first
	CHECK(waiting.FarCount() == 2u);
	waiting.Retry(T0 + 1s, look);
	CHECK(tries == 2);
	CHECK(waiting.Has(0xA));  // a new move goes behind them
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 4, 2), T0);
	waiting.Retry(T0 + 2s, look);
	CHECK(tries == 2);

	// The word came before the cell reads attached: tried for a while all the same.
	waiting.Came(0xA, T0 + 3s);
	waiting.Came(0xC, T0 + 3s);  // nobody waits for it
	waiting.Retry(T0 + 3s, look);
	CHECK(tries == 3);
	here = true;
	waiting.Retry(T0 + 4s, look);
	CHECK((made == std::vector<std::uint32_t>{ 1, 2, 4 }));
	CHECK(waiting.Size() == 1u);
	CHECK(!waiting.Has(0xA));

	// It came and went: far again after NEAR_FOR.
	waiting.Came(0xB, T0 + 5s);
	waiting.Retry(T0 + 5s + Waiting::NEAR_FOR, look);
	CHECK(waiting.FarCount() == 1u);
}

TEST("loot waiting: a far holder whose word did not come is found by the sweep, round all of them")
{
	Waiting waiting;
	for (std::uint32_t i = 1; i <= 10; ++i) {
		waiting.Add(Numbered(Take(i, 0xF, 1), i, 2), T0);
	}
	waiting.Retry(T0, [](const LootEntry&) { return Verdict::kFar; });
	int        looked = 0;
	const auto here = [&](std::uint32_t a_id) { ++looked; return a_id == 9; };
	waiting.Sweep(4, T0, here);
	waiting.Sweep(4, T0, here);
	CHECK(waiting.FarCount() == 10u);
	waiting.Sweep(4, T0, here);
	CHECK(waiting.FarCount() == 9u);
	CHECK(looked == 12);
	std::vector<std::uint32_t> made;
	waiting.Retry(T0, [&](const LootEntry& a_move) { made.push_back(a_move.number); return Verdict::kMake; });
	CHECK((made == std::vector<std::uint32_t>{ 9 }));
	waiting.Sweep(100, T0, here);  // each once at most
	CHECK(looked == 21);
}

TEST("loot waiting: a holder that never comes leaves the list with all its moves, and they are named; a save keeps the far ones")
{
	Waiting waiting;
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 1, 2), T0);
	waiting.Add(Numbered(Take(0xB, 0xF, 1), 2, 2), T0);
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 3, 2), T0);
	waiting.Retry(T0, [](const LootEntry&) { return Verdict::kFar; });
	CHECK((waiting.Far() == std::vector<std::uint32_t>{ 0xA, 0xB }));
	std::size_t saved = 0;
	waiting.ForEach([&](const LootEntry&) { ++saved; });
	CHECK(saved == 3u);
	const auto out = waiting.LeaveOut(0xA);
	REQUIRE(out.size() == 2u);
	CHECK(out[0].number == 1u);
	CHECK(out[1].number == 3u);
	CHECK(waiting.LeaveOut(0xA).empty());
	CHECK(waiting.Size() == 1u);
	CHECK((waiting.Far() == std::vector<std::uint32_t>{ 0xB }));
}

// ---- the emptied marker -------------------------------------------------------------------------------------------

TEST("loot marker: what another player took from a holder comes out of our copy, but the puts the sender had not seen stay")
{
	TakenBook book;
	book.Took(0xA, 0x100, true);
	book.Took(0xA, 0x200, false);  // our own take says nothing of the other copy
	book.Took(0xA, 0x300, true);
	book.Put(0xA, 0x100, 2, 5);  // numbered after the sender's ledger: it had not seen it
	book.Put(0xA, 0x100, 4, 2);  // before: the sender's take took it
	book.Took(0xB, 0x100, true);
	const auto out = book.Emptied(0xA, 4, [](std::uint32_t a_item) { return a_item == 0x300 ? 3u : 0u; });
	REQUIRE(out.size() == 2);
	CHECK((out[0] == std::pair<std::uint32_t, std::uint32_t>{ 0x100, 2 }));
	CHECK((out[1] == std::pair<std::uint32_t, std::uint32_t>{ 0x300, 3 }));  // our put still out
	CHECK(book.Emptied(0xA, 4, [](std::uint32_t) { return 0u; }).empty());  // the holder starts again
	CHECK(book.Size() == 1);
	CHECK(book.Emptied(0xC, 1, [](std::uint32_t) { return 0u; }).empty());

	CHECK(EmptyHere(10, 2) == 8);
	CHECK(EmptyHere(2, 5) == 0);
	CHECK(EmptyHere(-1, 0) == 0);
	CHECK(TakeHere(5, 3) == 3);
	CHECK(TakeHere(2, 10) == 2);
	CHECK(TakeHere(5, 0) == 0);
	CHECK(TakeHere(5, -2) == 0);
}

TEST("loot marker: said once each time our take leaves the holder holding nothing shared, again only after it held something")
{
	EmptyWatch watch;
	CHECK(!watch.AfterTake(0xA, true));
	CHECK(watch.AfterTake(0xA, false));
	CHECK(!watch.AfterTake(0xA, false));
	CHECK(watch.AfterTake(0xB, false));
	watch.AfterPut(0xA);
	CHECK(watch.AfterTake(0xA, false));
	CHECK(!watch.AfterTake(0xA, true));
	CHECK(watch.AfterTake(0xA, false));
	watch.Clear();
	CHECK(watch.AfterTake(0xB, false));
}

TEST("loot again: a move answered busy goes again AGAIN_AFTER later, as it was with its tag, and the moves after it wait behind it")
{
	Ledger     ledger;
	const auto first = ledger.Sent(Take(0xA, 0xF, 3), T0);
	const auto second = ledger.Sent(Put(0xA, 0xF, 1), T0);
	CHECK(ledger.Unsent() == 0);
	CHECK(ledger.Due(T0 + 1h).empty());
	auto busy = first;
	busy.answer = LootEntry::kBusy;
	LootEntry sent;
	CHECK(ledger.Answered(busy, sent, T0) == Ledger::Mine::kNow);
	(void)ledger.Sent(Take(0xB, 0xF, 2), T0, true);  // read at a save meanwhile
	CHECK(ledger.Due(T0).empty());
	CHECK(ledger.Unsent() == 2);
	const auto due = ledger.Due(T0 + Ledger::AGAIN_AFTER);
	REQUIRE(due.size() == 2);
	CHECK(due[0] == first);
	CHECK(due[1].holderId == 0xB);
	CHECK(due[1].tag != 0);
	CHECK(ledger.Unsent() == 0);
	CHECK(ledger.Out() == 3);
	CHECK(ledger.Take(Numbered(second, 1, 1), 0, 1) == Ledger::Heard::kOwn);
}

TEST("loot: what is picked from a living person's pockets is the session's, and made while they live")
{
	const Item key{ .kind = ItemKind::kKey };
	CHECK(Of(LIVING, GOLD, false, true) == Scope::kShared);
	CHECK(Of(LIVING, key, false, true) == Scope::kKey);
	const auto now = LootRules::Judge(true, LIVING, GOLD, false, true);
	CHECK(now.verdict == LootRules::Verdict::kMake);
	const auto body = LootRules::Judge(true, LIVING, GOLD, false);
	CHECK(body.verdict == LootRules::Verdict::kDead);
	const auto away = LootRules::Judge(false, LIVING, GOLD, false, true);
	CHECK(away.verdict == LootRules::Verdict::kWait);
	auto standIn = LIVING;
	standIn.runtime = true;
	CHECK(Of(standIn, GOLD, false, true) == Scope::kRuntimeHolder);
}

TEST("loot: a pocket move goes over the wire as it is")
{
	LootEntry pick = Take(0x1A66E, 0xF, 12);
	pick.kind = LootEntry::kPick;
	LootEntry plant = pick;
	plant.kind = LootEntry::kPlant;
	Protocol::LootBatch batch;
	batch.entries = { pick, plant };
	const auto read = Protocol::DecodeLootBatch(Protocol::Encode(batch));
	REQUIRE(read.has_value());
	CHECK(*read == batch);
	CHECK(pick.Pocket());
	CHECK(!pick.Puts());
	CHECK(plant.Puts());
	pick.kind = LootEntry::KIND_MAX + 1;
	CHECK(!Protocol::LootMoveReadable(pick));
}

TEST("loot: a spawn's body is the session's, named by its spawner: over the wire as it is, untranslated, numbered by the log")
{
	using FormTranslate::Result;
	using FormTranslate::Way;
	// The body of an NPC a game made as it ran (a spawn: NpcSync shares it) is shared, dead; any other runtime holder not.
	const Holder spawnBody{ .kind = HolderKind::kActor, .dead = true, .runtime = true, .spawn = true };
	CHECK(Of(spawnBody, GOLD, false) == Scope::kShared);
	CHECK(Of(Holder{ .kind = HolderKind::kActor, .dead = true, .runtime = true }, GOLD, false) == Scope::kRuntimeHolder);
	auto living = spawnBody;
	living.dead = false;
	CHECK(Of(living, GOLD, false) == Scope::kLiving);  // a living spawn's pockets stay its own

	// Player 2's spawn FF000DC4: its game's own id, carried as it is both ways.
	auto take = Take(0xFF000DC4, 0x0000000F, 12);
	take.spawner = 2;
	const auto back = Protocol::DecodeLootBatch(Report({ take }));
	REQUIRE(back);
	CHECK(back->entries[0] == take);
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm" }, {});
	Names       session;
	FormIds::Extend(session, host);
	const FormIds::Mapper edge(host, session);
	const auto out = FormTranslate::Translate(edge, Way::kToSession, Report({ take }));
	CHECK(out.kind == Result::Kind::kSame);
	auto numbered = Numbered(take, 1, 2);
	const auto in = FormTranslate::Translate(edge, Way::kToLocal, Protocol::Encode(LootBatch{ 0, { numbered } }, MT::kRemoteLoot));
	CHECK(in.kind == Result::Kind::kSame);  // kept, not left out as a runtime holder with no ID

	// The log numbers it; the same holder with no spawner is a runtime form, refused.
	LootLog   book;
	LootEntry out2;
	CHECK(book.Report(take, 1, out2) == LootLog::Take::kNews);
	CHECK(out2.spawner == 2);
	CHECK(book.Report(Take(0xFF000DC4, 0x0000000F, 12), 1, out2) == LootLog::Take::kRefused);
	auto runtimeItem = take;
	runtimeItem.itemId = 0xFF000801;
	CHECK(book.Report(runtimeItem, 1, out2) == LootLog::Take::kRefused);  // a runtime item still is
}

TEST("loot: a friend's spawn's copy placed again is given every move at it again, once")
{
	using Protocol::LootEntry;
	LootRules::SpawnBook book;
	const LootRules::SpawnBook::Key key{ 0xFF000D80u, 1u };
	const auto at = [&](std::uint32_t a_number, std::uint8_t a_kind, std::uint32_t a_count) {
		return LootEntry{ .number = a_number, .playerId = 1, .holderId = key.first, .itemId = 0x0F, .count = a_count, .spawner = key.second, .kind = a_kind };
	};
	// none shown: noted, made on the copy placed next
	CHECK(book.Add(at(1, LootEntry::kPut, 6), {}));
	CHECK(book.Sync(key, {}).empty());
	CHECK(book.Sync(key, { 0xFF000D7Au, 1 }).size() == 1u);
	CHECK(book.Sync(key, { 0xFF000D7Au, 1 }).empty());
	// heard again (a catch-up): not noted twice
	CHECK(!book.Add(at(1, LootEntry::kPut, 6), {}));
	// our own take, made on the copy shown: not given again to it
	auto own = at(0, LootEntry::kTake, 1);
	CHECK(book.Add(own, { 0xFF000D7Au, 1 }));
	CHECK(book.Sync(key, { 0xFF000D7Au, 1 }).empty());
	// a friend's put, then the save places the copy again: all of it, in order
	CHECK(book.Add(at(2, LootEntry::kPut, 3), {}));
	CHECK(book.Sync(key, { 0xFF000D7Au, 1 }).size() == 1u);
	const auto again = book.Sync(key, { 0xFF000D90u, 1 });
	REQUIRE(again.size() == 3u);
	CHECK(again[0].number == 1u && again[1].kind == LootEntry::kTake && again[2].number == 2u);
	CHECK(book.placedAgain == 1u);
	CHECK(book.Sync(key, { 0xFF000D90u, 1 }).empty());
}

TEST("loot: our own first move at a friend's spawn's copy is not given to it again")
{
	using Protocol::LootEntry;
	LootRules::SpawnBook book;
	const LootRules::SpawnBook::Key key{ 0xFF000D80u, 1u };
	CHECK(book.Add(LootEntry{ .holderId = key.first, .itemId = 0x0F, .count = 1, .spawner = key.second, .kind = LootEntry::kTake }, { 0xFF000D7Au, 1 }));
	CHECK(book.Sync(key, { 0xFF000D7Au, 1 }).empty());
	CHECK(book.Sync(key, { 0xFF000D91u, 1 }).size() == 1u);
}

TEST("loot spawn book: a new copy that got the old one's id is a new copy: told by its handle, and given all of the moves again")
{
	using Protocol::LootEntry;
	LootRules::SpawnBook             book;
	const LootRules::SpawnBook::Key  key{ 0xFF000D80u, 1u };
	const LootRules::SpawnBook::Copy first{ 0xFF000D7Au, 0x100u };
	const LootRules::SpawnBook::Copy sameId{ 0xFF000D7Au, 0x200u };
	CHECK(book.Add(LootEntry{ .holderId = key.first, .itemId = 0x0F, .count = 1, .spawner = key.second, .kind = LootEntry::kTake }, first));
	CHECK(book.Sync(key, first).empty());
	CHECK(book.Sync(key, {}).empty());  // out of sight for a moment
	CHECK(book.Sync(key, first).empty());  // the same one: nothing twice
	CHECK(book.On(key) == first);
	CHECK(book.Sync(key, sameId).size() == 1u);
	CHECK(book.Sync(key, sameId).empty());
	CHECK(book.On(key) == sameId);
	CHECK(book.placedAgain == 1u);
}

TEST("loot spawn book: a spawn some move of which is not held is known, till it is gone")
{
	using Book = LootRules::SpawnBook;
	const auto at = [](std::uint32_t a_id, std::uint32_t a_number) {
		return Protocol::LootEntry{ .number = a_number, .holderId = a_id, .itemId = 0x0F, .count = 1, .spawner = 1, .kind = Protocol::LootEntry::kTake };
	};
	Book deep;
	for (std::uint32_t i = 1; i <= Book::MAX_MOVES; ++i) {
		REQUIRE(deep.Add(at(0xFF000001, i), {}));
	}
	CHECK(!deep.Add(at(0xFF000001, 1), {}));  // heard again: held
	CHECK(!deep.CutShort().Has({ 0xFF000001, 1 }));
	CHECK(!deep.Add(at(0xFF000001, Book::MAX_MOVES + 1), {}));
	CHECK(deep.CutShort().Has({ 0xFF000001, 1 }));
	CHECK(!deep.CutShort().Has({ 0xFF000002, 1 }));
	deep.Gone({ 0xFF000001, 1 });
	CHECK(!deep.CutShort().Has({ 0xFF000001, 1 }));

	Book wide;
	for (std::uint32_t i = 0; i < Book::MAX_SPAWNS; ++i) {
		REQUIRE(wide.Add(at(0xFF000001 + i, 1 + i), {}));
	}
	CHECK(!wide.CutShort().Has({ 0xFF000001, 1 }));
	for (std::uint32_t i = 0; i < Book::MAX_CUT; ++i) {
		CHECK(!wide.Add(at(0xFF010000 + i, 5000 + i), {}));
	}
	CHECK(wide.CutShort().Has({ 0xFF010000, 1 }));
	CHECK(!wide.CutShort().Has({ 0xFF000001, 1 }));
	CHECK(!wide.Add(at(0xFF020000, 9000), {}));  // more than can be told apart: every one counts as short
	CHECK(wide.CutShort().Has({ 0xFF000001, 1 }));
	wide.Clear();
	CHECK(!wide.CutShort().Has({ 0xFF000001, 1 }));
}

TEST("loot waiting: what waited for a copy that is no more is forgotten, another holder's not")
{
	Waiting waiting;
	const std::pair<std::uint32_t, std::uint32_t> spawn{ 0xFF000D80u, 1u };
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 1, 2), T0, { spawn, 0x100, false });
	waiting.Add(Numbered(Take(0xA, 0xF, 1), 2, 2), T0, { { 0xFF000D81u, 1u }, 0x200, false });  // another spawn's copy, under the same id
	waiting.Add(Numbered(Take(0xB, 0xF, 1), 3, 2), T0);
	waiting.Forget(spawn);
	std::vector<std::uint32_t> left;
	waiting.Retry(T0, [&](const LootEntry& a_move) { left.push_back(a_move.number); return Verdict::kSkip; });
	CHECK((left == std::vector<std::uint32_t>{ 2, 3 }));
}

TEST("loot waiting: a save has what waits for our own NPC that shows a friend's, which is in it, and not what waits for a copy taken out")
{
	constexpr std::uint32_t COPY = 0xFF000E01, TWIN = 0xFF000E02, KEPT = 0xFF000E03;
	const auto              whose = [](std::uint32_t a_spawn, std::uint32_t a_handle, bool a_placed, bool a_kept) {
        return Waiting::For{ .spawn = { a_spawn, 1u }, .handle = a_handle, .saved = Waiting::StaysInSave(a_placed, a_kept) };
	};
	Waiting waiting;
	waiting.Add(Numbered(Take(COPY, 0xF, 1), 1, 2), T0, whose(0xFF000A01, 0x10, true, false));
	waiting.Add(Numbered(Take(TWIN, 0xF, 1), 2, 2), T0, whose(0xFF000A02, 0x20, false, false));
	waiting.Add(Numbered(Take(KEPT, 0xF, 1), 3, 2), T0, whose(0xFF000A03, 0x30, false, true));
	std::vector<LootEntry> saved;
	waiting.ForEach([&](const LootEntry& a_move) { saved.push_back(a_move); });
	REQUIRE(saved.size() == 1u);
	CHECK(saved[0].number == 2u);
	// Loaded, as LootSync::AfterLoad adds them: made on it once it is there, under whatever handle it has in the new world.
	Waiting after;
	for (const auto& move : saved) {
		after.Add(move, T0);
	}
	std::vector<std::uint32_t> made;
	after.Retry(
		T0, [&](const LootEntry& a_move) { made.push_back(a_move.number); return Verdict::kMake; }, [](std::uint32_t) { return 0x99u; });
	CHECK((made == std::vector<std::uint32_t>{ 2 }));
	CHECK(after.Size() == 0u);
	CHECK(after.OthersId() == 0u);
	// In the world saved: the copy's and the kept one's ids are other references' now, and what waited for them is dropped, counted.
	waiting.Retry(
		T0, [](const LootEntry&) { return Verdict::kDead; }, [](std::uint32_t a_id) { return a_id == TWIN ? 0x20u : 0x77u; });
	CHECK(waiting.Size() == 1u);
	CHECK(waiting.OthersId() == 2u);
}

TEST("loot waiting: two friends' spawns whose copies swap ids while their moves wait: each body gets its own, once, whichever is placed first")
{
	using Key = LootRules::SpawnBook::Key;
	using Copy = LootRules::SpawnBook::Copy;
	constexpr std::uint32_t X = 0xFF000D01, Z = 0xFF000D02;
	const Key               a{ 0xFF000A00u, 1u };
	const Key               b{ 0xFF000B00u, 1u };
	for (const bool aFirst : { false, true }) {
		LootRules::SpawnBook                              book;
		Waiting                                           waiting;
		std::map<std::uint32_t, std::uint32_t>            handles;  // id -> handle, of the copies there are
		std::map<std::uint32_t, std::vector<std::uint32_t>> made;  // handle -> the moves made on it
		bool                                              dead = false;
		const auto                                        shown = [&](const Key& a_key, const Copy& a_copy) {
			const auto before = book.placedAgain;
			const auto moves = book.Sync(a_key, a_copy);
			if (book.placedAgain != before) {
				waiting.Forget(a_key);
			}
			for (auto move : moves) {
				move.holderId = a_copy.id;
				waiting.Add(move, T0, { a_key, a_copy.handle });
			}
		};
		const auto retry = [&] {
			waiting.Retry(
				T0, [&](const LootEntry& a_move) {
					if (!handles.contains(a_move.holderId)) {
						return Verdict::kSkip;  // (as the game's side: no such reference)
					}
					if (!dead) {
						return Verdict::kDead;
					}
					made[handles[a_move.holderId]].push_back(a_move.number);
					return Verdict::kMake; },
				[&](std::uint32_t a_id) { return handles.contains(a_id) ? handles[a_id] : 0u; });
		};
		const auto move = [](const Key& a_key, std::uint32_t a_number) {
			return LootEntry{ .number = a_number, .playerId = 2, .holderId = a_key.first, .itemId = 0xF, .count = 1, .spawner = a_key.second, .kind = LootEntry::kTake };
		};
		handles = { { X, 0x10 }, { Z, 0x20 } };
		REQUIRE(book.Add(move(a, 1), {}));
		REQUIRE(book.Add(move(a, 2), {}));
		REQUIRE(book.Add(move(b, 3), {}));
		shown(a, { X, 0x10 });
		shown(b, { Z, 0x20 });
		retry();
		CHECK(waiting.Size() == 3u);
		// The save took both out. One is placed, under the other's old id; a few ticks later the other.
		handles.clear();
		if (aFirst) {
			handles[Z] = 0x30;
			shown(a, { Z, 0x30 });
			retry();
			handles[X] = 0x40;
			shown(b, { X, 0x40 });
		} else {
			handles[X] = 0x40;
			shown(b, { X, 0x40 });
			retry();
			handles[Z] = 0x30;
			shown(a, { Z, 0x30 });
		}
		retry();
		CHECK(made.empty());
		dead = true;
		retry();
		CHECK((made[0x30] == std::vector<std::uint32_t>{ 1, 2 }));
		CHECK((made[0x40] == std::vector<std::uint32_t>{ 3 }));
		CHECK(made.size() == 2u);
		CHECK(waiting.Size() == 0u);
	}
}

// ---- our moves on their way, in the save itself ----

TEST("loot and saves: put into a chest a friend had just emptied, saved before we heard of it: still there once loaded, in the same run and in a new one")
{
	for (const int way : { 0, 1, 2, 3 }) {
		const bool arrived = (way & 1) == 0;
		const bool anew = (way & 2) != 0;
		Looting s{ 3, 5 };
		auto&   us = s.us;
		// They take all of it and say so; nobody has heard yet.
		s.lostOnTheWay = true;
		s.Takes(s.them, 3);
		REQUIRE(s.SaysEmpty(s.them));
		s.busy = !arrived;
		s.Puts(us, 5);  // goes out before we hear, or not at all
		const auto save = s.Saves(us);
		CHECK(save.mark.next == 1);
		s.lostOnTheWay = s.busy = false;
		if (anew) {
			Looting::Restarts(us);
		}
		us.ledger.Disconnected();
		s.Joins(s.them);  // their echoes reach them before anything of ours does
		s.Loads(us, save);
		CHECK(us.world.chest == 5);
		CHECK(us.world.bags == 0);
		CHECK(us.told.empty());
		CHECK(s.Same());
		CHECK(s.All() == 13);  // 3, and 5 in each one's bags as it began
	}
}

TEST("loot and saves: emptied twice before our put in the log, and once after it by one who had not heard of it: the put stays")
{
	Looting s{ 3, 5 };
	s.lostOnTheWay = true;
	s.Takes(s.them, 3);
	REQUIRE(s.SaysEmpty(s.them));
	s.them.world.chest = 2;  // some they put there and took out again, and said so once more
	s.Takes(s.them, 2);
	s.them.empty.Clear();
	REQUIRE(s.SaysEmpty(s.them));
	s.Puts(s.us, 5);
	s.them.world.chest = 1;
	s.Takes(s.them, 1);
	s.them.empty.Clear();
	REQUIRE(s.SaysEmpty(s.them));
	const auto save = s.Saves(s.us);
	s.lostOnTheWay = false;
	Looting::Restarts(s.us);
	s.Loads(s.us, save);
	CHECK(s.us.world.chest >= 2);  // the three they took beyond what was there came out of it, never the marker
	CHECK(s.us.world.bags == 0);
	CHECK(s.us.ledger.PutsOut(Looting::CHEST, Looting::ITEM) == 0);  // all reached
}

TEST("loot and saves: moves on their way at the save are the save's after a new start, as they are in the same run: there once")
{
	for (const bool arrived : { true, false }) {
		for (const bool put : { true, false }) {
			Looting s{ 10, 5 };
			s.lostOnTheWay = true;
			s.busy = !arrived;
			put ? s.Puts(s.us, 5) : s.Takes(s.us, 4);
			const auto save = s.Saves(s.us);
			s.lostOnTheWay = s.busy = false;
			for (int i = 0; i < 2; ++i) {
				Looting::Restarts(s.us);
				s.Loads(s.us, save);
				CHECK(s.us.told.empty());
				CHECK(s.us.world.chest == (put ? 15 : 6));
				CHECK(s.us.world.bags == (put ? 0 : 9));
			}
			s.Joins(s.them);
			CHECK(s.Same());
			CHECK(s.All() == 20);
		}
	}
}

TEST("loot and saves: saved right after a load, before the others were told what it undid, and the game started anew: they are told")
{
	Looting    s{ 10, 0 };
	const auto older = s.Saves(s.us);
	s.Takes(s.us, 4);
	s.Reads(s.us, older);
	s.us.ledger.Begin();
	s.Answers(s.us, s.Asks(s.us));
	const auto save = s.Saves(s.us);  // what is to be told is tagged, and did not go out
	CHECK(s.them.world.chest == 6);
	Looting::Restarts(s.us);
	s.Loads(s.us, save);
	CHECK(s.us.world.chest == 10);
	CHECK(s.us.world.bags == 0);
	CHECK(s.Same());
	CHECK(s.All() == 10);
}

TEST("loot and saves: a record of moves on their way in a session that is over changes nothing in the next")
{
	Looting s{ 10, 5 };
	s.busy = true;
	s.Puts(s.us, 5);
	const auto save = s.Saves(s.us);
	s.busy = false;
	s.log.Restart(78);
	Looting::Restarts(s.us);
	s.Reads(s.us, save);
	s.Joins(s.us);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.chest == 15);
	CHECK(s.us.world.bags == 0);
	CHECK(s.us.ledger.Out() == 0);
	CHECK(s.log.Next() == 1);  // nothing of it was sent there
}

TEST("loot save record: written and read; none at all from one cut short, longer, of another version or with nonsense in it")
{
	auto put = Put(0x1A332, 0xF, 5);
	put.tag = 7;
	put.stolenFrom = 0x13479;
	put.house = 0x165A3;
	put.undo = true;
	auto body = Take(0xFF000812, 0x1397E, 1);
	body.tag = 8;
	body.spawner = 2;
	const LootEntry              emptied{ .tag = 9, .holderId = 0x1A332, .count = 4, .kind = LootEntry::kEmptied };
	const LootSaveRecord::Record record{ 0x1122334455667788, 9, 0xA1B2C3D4, { put, body, emptied } };
	const auto                   bytes = LootSaveRecord::Write(record);
	const auto                   read = [](std::vector<std::uint8_t> a_bytes) { return LootSaveRecord::Read(LootSaveRecord::VERSION, a_bytes); };
	CHECK(bytes.size() == LootSaveRecord::HEAD_BYTES + 3 * LootSaveRecord::MOVE_BYTES);
	REQUIRE(read(bytes));
	CHECK((*read(bytes) == record));
	const LootSaveRecord::Record none{ 5, 1, 3, {} };  // known that there were none
	REQUIRE(read(LootSaveRecord::Write(none)));
	CHECK((*read(LootSaveRecord::Write(none)) == none));

	for (std::size_t n = 0; n < bytes.size(); ++n) {
		CHECK(!read({ bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n) }));
	}
	auto longer = bytes;
	longer.push_back(0);
	CHECK(!read(longer));
	CHECK(!LootSaveRecord::Read(LootSaveRecord::VERSION + 1, bytes));
	// A save of a build before the houses: the same, without the two fields at each move's end.
	std::vector<std::uint8_t> old{ bytes.begin(), bytes.begin() + LootSaveRecord::HEAD_BYTES };
	for (std::size_t at = LootSaveRecord::HEAD_BYTES; at < bytes.size(); at += LootSaveRecord::MOVE_BYTES) {
		old.insert(old.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin() + static_cast<std::ptrdiff_t>(at + LootSaveRecord::MOVE_BYTES_1));
	}
	auto before = record;
	for (auto& move : before.moves) {
		move.house = 0;
		move.undo = false;
	}
	REQUIRE(LootSaveRecord::Read(1, old));
	CHECK((*LootSaveRecord::Read(1, old) == before));
	CHECK(!LootSaveRecord::Read(1, bytes));
	CHECK(!LootSaveRecord::Read(0, bytes));
	const auto with = [&](std::size_t a_at, std::uint8_t a_value) {
		auto changed = bytes;
		changed[a_at] = a_value;
		return read(changed);
	};
	CHECK(!with(16, 0xFF));                                                                   // more moves than there are bytes
	CHECK(!with(19, 0xFF));                                                                   // ... than any record holds
	CHECK(!with(LootSaveRecord::HEAD_BYTES, 0));                                              // a move without a tag
	CHECK(!with(LootSaveRecord::HEAD_BYTES + LootSaveRecord::MOVE_BYTES - 1, 9));             // of no kind
	CHECK(!with(LootSaveRecord::HEAD_BYTES + 16, 0));                                         // of nothing
	CHECK(!with(LootSaveRecord::HEAD_BYTES + 19, 0xFF));                                      // of too many

	// The most a ledger can hold fits.
	LootSaveRecord::Record full{ 1, 1, 0, std::vector<LootEntry>(Ledger::MAX_OUT, put) };
	const auto             most = LootSaveRecord::Write(full);
	CHECK(most.size() == LootSaveRecord::MAX_BYTES);
	REQUIRE(read(most));
	CHECK(read(most)->moves.size() == Ledger::MAX_OUT);
}

TEST("loot save record: it speaks for the ledger it was written beside, to the player who saved, and for no other")
{
	const LootSaveRecord::Record record{ 77, 9, LootSaveRecord::Owner(0x1234, 77), { Put(0x1A332, 0xF, 5) } };
	using From = OutAtSave::From;
	const Ledger::Mark                          mark{ .logId = 77, .next = 9 };
	const std::optional<std::vector<LootEntry>> page{ std::vector<LootEntry>(2, Take(0xA, 0xF, 1)) };
	const auto                                  own = JudgeOut(true, record, mark, page, 0x1234);
	CHECK(own.from == From::kRecord);
	CHECK(own.moves.size() == 1);
	CHECK(own.Known());
	for (const Ledger::Mark other : { Ledger::Mark{ .logId = 78, .next = 9 }, Ledger::Mark{ .logId = 77, .next = 10 } }) {
		CHECK(JudgeOut(true, record, other, std::nullopt, 0x1234).from == From::kIgnored);
		CHECK(!JudgeOut(true, record, other, std::nullopt, 0x1234).Known());
		CHECK(JudgeOut(true, record, other, page, 0x1234).from == From::kPage);  // this run knows it all the same
	}
	CHECK(JudgeOut(true, std::nullopt, mark, std::nullopt, 0x1234).from == From::kIgnored);  // there, and not to be read
	CHECK(JudgeOut(false, std::nullopt, mark, page, 0x1234).moves.size() == 2);
	CHECK(JudgeOut(false, std::nullopt, mark, std::nullopt, 0x1234).from == From::kNowhere);
	CHECK(JudgeOut(false, std::nullopt, mark, std::nullopt, 0x1234).Known());
	// A friend's copy of the save, or a copy of a friend's: what was on its way is its player's to send. What this run remembers
	// by the name is of another save then.
	for (const auto& known : { std::optional<std::vector<LootEntry>>{}, page }) {
		const auto theirs = JudgeOut(true, record, mark, known, 0x5678);
		CHECK(theirs.from == From::kAnothers);
		CHECK(theirs.moves.empty());
		CHECK(theirs.Known());  // none of ours were on their way in it
	}
	// ... but one of another ledger says nothing, whoever wrote it.
	CHECK(JudgeOut(true, record, { .logId = 78, .next = 9 }, std::nullopt, 0x5678).from == From::kIgnored);
	// No identity to tell by, in the save or here.
	auto nobodys = record;
	nobodys.owner = LootSaveRecord::Owner(0, 77);
	CHECK(nobodys.owner == 0);
	CHECK(JudgeOut(true, nobodys, mark, std::nullopt, 0x1234).from == From::kIgnored);
	CHECK(JudgeOut(true, nobodys, mark, std::nullopt, 0).from == From::kIgnored);
	CHECK(JudgeOut(true, record, mark, page, 0).from == From::kPage);
	// The number says who only beside its own log: the same player's is another in the next session's saves.
	CHECK(LootSaveRecord::Owner(0x1234, 77) != LootSaveRecord::Owner(0x1234, 78));
	CHECK(LootSaveRecord::Owner(0x1234, 77) != 0x1234);
}

TEST("loot and saves: a record that can't be used, of another ledger or cut short: a thing may be there twice, and none is lost")
{
	for (const bool cut : { true, false }) {
		for (const bool arrived : { true, false }) {
			const auto spoil = [&](Looting::World a_save) {
				cut ? a_save.record.pop_back() : void(a_save.record[0] ^= 1);
				return a_save;
			};
			Looting s{ 3, 5 };  // a put into the chest a friend had just emptied
			s.lostOnTheWay = true;
			s.Takes(s.them, 3);
			REQUIRE(s.SaysEmpty(s.them));
			s.busy = !arrived;
			s.Puts(s.us, 5);
			auto save = spoil(s.Saves(s.us));
			s.lostOnTheWay = s.busy = false;
			Looting::Restarts(s.us);
			s.Loads(s.us, save);
			s.Joins(s.them);
			CHECK(s.us.world.chest == 5);
			CHECK(s.All() >= 13);
			CHECK(s.them.world.chest == (arrived ? 5 : 0));
			// A take after the save: the save's chest has it still.
			Looting t{ 4, 0 };
			save = spoil(t.Saves(t.us));
			t.Takes(t.us, 4);
			Looting::Restarts(t.us);
			t.Loads(t.us, save);
			CHECK(t.us.world.chest == 4);
			CHECK(t.All() >= 4);
		}
	}
}

TEST("loot and saves: a ledger that can't be read, and a put of ours the session never got: a friend's emptied marker leaves it")
{
	Looting s{ 3, 5 };
	s.lostOnTheWay = true;
	s.Takes(s.them, 3);
	REQUIRE(s.SaysEmpty(s.them));
	s.busy = true;
	s.Puts(s.us, 5);
	auto save = s.Saves(s.us);
	s.lostOnTheWay = s.busy = false;
	save.mark = {};
	s.Joins(s.them);
	Looting::Restarts(s.us);
	s.Reads(s.us, save, false);
	s.us.ledger.Begin();
	s.CatchesUp(s.us);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.chest == 5);
	CHECK(s.All() == 13);
}

TEST("loot and saves: a friend and we robbed the same living person of the last of it: a load from before gives it back to nobody twice")
{
	Looting s{ 1, 0 };
	s.us.world.alive = s.them.world.alive = true;
	const auto save = s.Saves(s.us);
	s.lostOnTheWay = true;
	s.Takes(s.us, 1, LootEntry::kPick);
	s.Takes(s.them, 1, LootEntry::kPick);
	s.lostOnTheWay = false;
	s.Joins(s.them);
	s.Loads(s.us, save);
	CHECK(s.us.told.empty());
	CHECK(s.us.world.chest == 0);
	CHECK(s.us.world.bags == 0);
	CHECK(s.them.world.bags == 1);
	CHECK(s.Same());
	CHECK(s.All() == 1);
}

TEST("loot and saves: robbed by us, then killed and looted by a friend, and alive again in our save: their take waits whole for the death")
{
	Looting s{ 3, 0 };
	s.us.world.alive = s.them.world.alive = true;
	const auto save = s.Saves(s.us);
	s.Takes(s.us, 1, LootEntry::kPick);
	CHECK(s.them.world.chest == 2);
	Looting::Dies(s.them, 5);  // what the death adds
	s.Takes(s.them, 7);
	s.Loads(s.us, save);
	REQUIRE(s.us.world.waiting.size() == 1);
	CHECK(s.us.world.waiting[0].count == 7);
	CHECK(s.us.world.chest == 3);
	REQUIRE(s.us.told.size() == 1);  // our one is back with them there too
	CHECK(s.them.world.chest == 1);
	Looting::Dies(s.us, 5);
	CHECK(s.us.world.chest == 1);
	CHECK(s.Same());
}

TEST("loot and saves: saved with a put on its way, and a new session since: what was there is counted with the put, at every load")
{
	for (const bool friends : { false, true }) {
		Looting s{ 0, 5 };
		s.lostOnTheWay = true;
		s.Puts(s.us, 5);
		const auto save = s.Saves(s.us);
		s.lostOnTheWay = false;
		s.log.Restart(78);
		s.them.world.chest = 5;  // the friend's world has it: they heard it before the end
		s.Joins(s.them);
		s.Loads(s.us, save);
		REQUIRE(s.us.world.chest == 5);
		s.Takes(friends ? s.them : s.us, 3);
		REQUIRE(s.Same());
		s.Loads(s.us, save);
		CHECK(s.us.told.size() == (friends ? 0u : 1u));
		CHECK(s.us.world.chest == (friends ? 2 : 5));
		CHECK(s.Same());
		CHECK(s.All() == 10);
	}
}

TEST("loot and saves: put into a chest a friend had just emptied, and the connection lost before we heard of either: still there after the return")
{
	Looting s{ 3, 5 };
	s.lostOnTheWay = true;
	s.Takes(s.them, 3);
	REQUIRE(s.SaysEmpty(s.them));
	s.Puts(s.us, 5);
	s.lostOnTheWay = false;
	s.Joins(s.them);
	s.Joins(s.us);
	CHECK(s.us.world.chest == 5);
	CHECK(s.us.world.bags == 0);
	CHECK(s.Same());
	CHECK(s.All() == 13);
}

TEST("loot and saves: a friend given a copy of a save puts something in a chest, dies and loads the copy again: they have it, and no chest does")
{
	Looting    s{ 0, 5 };
	const auto save = s.Saves(s.us);  // nothing on its way: the record says so
	s.Loads(s.them, save);
	for (int times = 0; times < 2; ++times) {
		s.Puts(s.them, 5);
		REQUIRE(s.us.world.chest == 5);
		s.Loads(s.them, save);
		CHECK(s.them.told.size() == 1);
		CHECK(s.them.world.bags == 5);
		CHECK(s.them.world.chest == 0);
		CHECK(s.us.world.chest == 0);
	}
}

TEST("loot and saves: a copy of our save, our put still on its way, loaded by a friend: it is ours to send, never theirs")
{
	for (const bool friends : { false, true }) {
		Looting s{ 0, 5 };
		s.busy = true;
		s.Puts(s.us, 5);
		const auto save = s.Saves(s.us);
		s.busy = false;
		auto& loader = friends ? s.them : s.us;
		Looting::Restarts(loader);
		s.Loads(loader, save);
		s.now += Ledger::AGAIN_AFTER;
		s.Flushes(loader);
		CHECK(loader.world.chest == 5);
		CHECK(loader.told.empty());
		CHECK(s.log.From(1).size() == (friends ? 0u : 1u));
	}
}

TEST("loot log: a spawn's end takes all its moves and no other's, the numbers go on, and one under way is refused until a new spawn has the key")
{
	LootLog                book;
	LootEntry              out;
	const Protocol::NpcKey spawn{ 0xFF000D80, 1 };
	auto                   atSpawn = Take(0xFF000D80, 0xF, 5);
	atSpawn.spawner = 1;
	auto atTheirs = atSpawn;
	atTheirs.spawner = 2;  // the same id in another player's game
	REQUIRE(book.Report(atSpawn, 2, out) == LootLog::Take::kNews);
	REQUIRE(book.Report(Take(0x1A332, 0xF, 1), 2, out) == LootLog::Take::kNews);
	REQUIRE(book.Report(atTheirs, 1, out) == LootLog::Take::kNews);
	REQUIRE(book.Report(atSpawn, 2, out) == LootLog::Take::kNews);
	book.Ended(spawn);
	const auto left = book.From(1);
	REQUIRE(left.size() == 2u);
	CHECK(left[0].number == 2u);
	CHECK(left[1].number == 3u);
	CHECK(book.From(3).size() == 1u);
	CHECK(book.Next() == 5u);
	CHECK(book.StartFor(book.Id(), 5) == 5u);
	CHECK(book.Report(atSpawn, 2, out) == LootLog::Take::kRefused);
	CHECK(book.Report(atTheirs, 1, out) == LootLog::Take::kNews);
	CHECK(out.number == 5u);
	book.Born(spawn);
	CHECK(book.Report(atSpawn, 2, out) == LootLog::Take::kNews);
	CHECK(out.number == 6u);
}

TEST("server: moves at a spawn's body go with the spawn: a joiner hears none of them for the next one under its id, only its own")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	const Protocol::NpcKey spawn{ 0xFF000D80, 1 };
	const auto             claim = [&](Protocol::ClaimWhy a_why) { return Protocol::Encode(Protocol::NpcClaims{ .claims = { { spawn, a_why } } }); };
	const auto             loot = [&](std::uint32_t a_item) {
		auto move = Take(0xFF000D80, a_item, 1);
		move.spawner = 1;
		Protocol::LootBatch batch;
		batch.entries = { move };
		return Protocol::Encode(batch);
	};
	f.fake->Deliver(1, claim(Protocol::ClaimWhy::kHave));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(2, loot(0xF));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, claim(Protocol::ClaimWhy::kGone));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, claim(Protocol::ClaimWhy::kHave));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(2, loot(0x1397E));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(3);
	f.fake->Deliver(3, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
	REQUIRE(f.fake->Settle());
	std::vector<std::uint32_t> items;
	for (const auto& packet : f.fake->Take(3)) {
		if (const auto batch = Protocol::PeekType(packet) == Protocol::MessageType::kRemoteLoot ? Protocol::DecodeLootBatch(packet) : std::nullopt) {
			for (const auto& move : batch->entries) {
				items.push_back(move.itemId);
			}
		}
	}
	CHECK(items == std::vector<std::uint32_t>({ 0x1397E }));
}

TEST("loot spawn book: a spawn gone takes its moves with it: the next one under its key is given none of them, and its place is free")
{
	LootRules::SpawnBook                 book;
	const LootRules::SpawnBook::Key key{ 0xFF000D80u, 1u };
	auto                                 move = Take(0xFF000D80, 0xF, 5);
	move.spawner = 1;
	move.number = 1;
	REQUIRE(book.Add(move, {}));
	REQUIRE(book.Sync(key, { 0xFF000AAA, 1 }).size() == 1u);
	REQUIRE(book.Sync(key, { 0xFF000BBB, 1 }).size() == 1u);  // a copy placed again is given them again
	book.Gone(key);
	CHECK(book.Sync(key, { 0xFF000CCC, 1 }).empty());
	// As many spawns as the book holds, one after another: every one of them has its place.
	for (std::uint32_t i = 0; i < 3 * LootRules::SpawnBook::MAX_SPAWNS; ++i) {
		move.number = 2 + i;
		move.holderId = 0xFF001000 + i;
		CHECK(book.Add(move, {}));
		book.Gone({ move.holderId, 1u });
	}
	CHECK(book.Size() == 0u);
	CHECK(book.overflow == 0u);
}

TEST("loot holders: another body under a known run-time id owes nothing of the old one: its emptied marker goes, and none of its own is taken")
{
	LootRules::HolderWatch watch;
	LootRules::TakenBook   taken;
	LootRules::EmptyWatch  empty;
	constexpr std::uint32_t BODY = 0xFF000D80;
	const auto             meet = [&](std::uint32_t a_id, std::uint32_t a_handle) {
		if (watch.Another(a_id, a_handle)) {
			taken.Forget(a_id);
			empty.Forget(a_id);
		}
	};
	meet(BODY, 0x100);
	taken.Took(BODY, 0xF, true);
	REQUIRE(empty.AfterTake(BODY, false));
	meet(BODY, 0x100);  // the same body: said once
	CHECK(!empty.AfterTake(BODY, false));
	meet(BODY, 0x200);  // another
	CHECK(empty.AfterTake(BODY, false));
	CHECK(taken.Emptied(BODY, 1, [](std::uint32_t) { return 0u; }).empty());
	// A chest of the load order is itself, whatever its handle.
	CHECK(!watch.Another(0x1A332, 0x100));
	CHECK(!watch.Another(0x1A332, 0x200));
	CHECK(!watch.Another(BODY, 0));  // no handle: nothing known
}

// ---- a levelled NPC's lives ------------------------------------------------------------------------------------------

TEST("loot: a move says the life its holder was in, and is made on that one's body alone")
{
	auto of1 = Take(0x1A332, 0xF, 5);
	of1.life = 1;
	const LootBatch sent{ 0, { of1, Take(0x1A332, 0xF, 5) } };
	for (const auto type : { MT::kLoot, MT::kLootAnswer }) {
		CHECK(Protocol::DecodeLootBatch(Protocol::Encode(sent, type)) == sent);
	}
	LootLog   log;
	LootEntry kept;
	REQUIRE(log.Report(of1, 2, kept) == LootLog::Take::kNews);
	CHECK(kept.life == 1);  // for one who joins later

	CHECK(!OfAnotherLife(1, 1));
	CHECK(OfAnotherLife(0, 1) == Verdict::kSkip);  // taken from the last body: this one has all its things
	CHECK(OfAnotherLife(1, 0) == Verdict::kWait);  // the old body here keeps what it has
	CHECK(!OfAnotherLife(LootEntry::ANY_LIFE, 3));
}

TEST("loot: what a load undid at the body of one life is taken back at that one's, not at the next one's")
{
	Ledger     ledger;
	const auto of = [](LootEntry a_move, std::uint32_t a_life, std::uint32_t a_number) {
		a_move.life = a_life;
		return Numbered(a_move, a_number, 1);
	};
	ledger.Loaded({ 9, 1 });
	ledger.Begin();
	const auto ask = ledger.AskDue();
	REQUIRE(ask);
	// Ours of both lives, made after the save this game loaded.
	const std::vector<LootEntry> moves{ of(Take(0x1A332, 0xF, 5), 0, 1), of(Put(0x1A332, 0xF, 3), 1, 2) };
	REQUIRE(ledger.CatchUp(moves, { .ask = ask->ask, .logId = 9, .from = 1, .next = 3 }, 1, [](const LootEntry&) { return std::optional<std::int64_t>{}; }));
	CHECK(ledger.TakesUndone(0x1A332, 0, 0xF, 0) == 5);
	CHECK(ledger.TakesUndone(0x1A332, 0, 0xF, 1) == 0);
	const auto back = ledger.TakeBack();
	REQUIRE(back.size() == 2);
	auto first = Put(0x1A332, 0xF, 5);
	auto next = Take(0x1A332, 0xF, 3);
	next.life = 1;
	first.undo = next.undo = true;  // a load undid them, no hand of a player's
	CHECK(std::ranges::find(back, first) != back.end());
	CHECK(std::ranges::find(back, next) != back.end());
}

TEST("loot: a move of ours still out as a save was made counts at the life the log has it under, as the save's record says none")
{
	Ledger ledger;
	auto   out = Take(0x1A332, 0xF, 5);
	out.tag = 70;
	out.life = LootEntry::ANY_LIFE;  // read from the save
	ledger.Loaded({ 9, 1 }, { out });
	ledger.Begin();
	const auto ask = ledger.AskDue();
	REQUIRE(ask);
	auto undone = Take(0x1A332, 0xF, 8);  // made after the save, and in the log before the 5
	undone.tag = 71;
	undone.life = 1;
	out.life = 1;
	const std::vector<LootEntry> moves{ Numbered(undone, 1, 1), Numbered(out, 2, 1) };
	const auto                   steps = ledger.CatchUp(moves, { .ask = ask->ask, .logId = 9, .from = 1, .next = 3 }, 1, [](const LootEntry&) { return std::optional<std::int64_t>{ 5 }; });
	REQUIRE(steps);
	CHECK((*steps)[0].what == Ledger::Heard::kUndone);
	CHECK((*steps)[1].what == Ledger::Heard::kOwn);
	CHECK(ledger.TakesUndone(0x1A332, 0, 0xF, 1) == 5);  // of the 10 there they gave 8 and the last 2, and here 5 are left
}

// ---- a take of plain ones beside a marked one of the same kind ----

namespace
{
	// Takes as LootSync::TakeOut does: read anew for each. How many were not to be had.
	std::uint32_t TakePlain(std::vector<LootRules::Stack>& a_stacks, std::int64_t& a_unlisted, std::uint32_t a_count, std::uint32_t a_from = 0)
	{
		for (int tries = 0; a_count != 0 && tries < 64; ++tries) {
			auto pick = LootRules::NextStack(a_stacks, a_count, a_from);
			if (!pick) {
				pick = LootRules::NextPlain(a_stacks, a_unlisted, a_count);
			}
			if (!pick) {
				break;
			}
			a_count -= pick->count;
			if (pick->stack == LootRules::UNLISTED) {
				a_unlisted -= pick->count;
				continue;
			}
			a_stacks[pick->stack].count -= pick->count;
			if (a_stacks[pick->stack].count == 0) {
				a_stacks.erase(a_stacks.begin() + static_cast<std::ptrdiff_t>(pick->stack));
			}
		}
		return a_count;
	}
}

TEST("loot: a used one is taken, never the tempered one beside it, in either order and however many are asked for")
{
	using LootRules::Stack;
	const Stack used{ 0, 1, false }, tempered{ 0, 1, true };
	for (const bool first : { true, false }) {
		for (const std::uint32_t asked : { 1u, 2u, 5u }) {
			std::vector<Stack> stacks = first ? std::vector<Stack>{ tempered, used } : std::vector<Stack>{ used, tempered };
			std::int64_t       unlisted = 0;
			CHECK(TakePlain(stacks, unlisted, asked) == asked - 1);  // the rest is not there: nothing more is taken
			REQUIRE(stacks.size() == 1u);
			CHECK(stacks[0].kept);
			CHECK(stacks[0].count == 1u);
		}
	}
	// With unlisted ones there: those go first, then the used one.
	std::vector<Stack> stacks{ tempered, used };
	std::int64_t       unlisted = 2;
	CHECK(TakePlain(stacks, unlisted, 2) == 0u);
	CHECK(unlisted == 0);
	CHECK(stacks.size() == 2u);
	CHECK(TakePlain(stacks, unlisted, 3) == 2u);
	REQUIRE(stacks.size() == 1u);
	CHECK(stacks[0].kept);
	// Clean ones before stolen ones; and of stolen ones asked for, those first.
	std::vector<Stack> mixed{ { 0x13BA1, 2 }, { 0, 2 }, { 0, 1, true } };
	std::int64_t       none = 0;
	CHECK(TakePlain(mixed, none, 2) == 0u);
	REQUIRE(mixed.size() == 2u);
	CHECK(mixed[0].stolenFrom == 0x13BA1u);
	CHECK(TakePlain(mixed, none, 4, 0x13BA1) == 2u);
	REQUIRE(mixed.size() == 1u);
	CHECK(mixed[0].kept);
}

TEST("loot save: the waiting list goes in as one piece, byte for byte as it did a value at a time")
{
	std::vector<LootEntry> moves{ Numbered(Take(0x000C9293, 0xF, 25), 2, 2), Numbered(Take(0x000C9293, 0x5ACE4, 3), 3, 4) };
	moves[1].stolenFrom = 0x1A332;
	moves[1].kind = LootEntry::kPut;
	std::vector<std::uint8_t> before;
	const auto                put = [&](const auto& a_value) {
        const auto at = before.size();
        before.resize(at + sizeof(a_value));
        std::memcpy(before.data() + at, &a_value, sizeof(a_value));
	};
	put(std::uint64_t{ 0x1122334455667788 });
	put(std::uint32_t{ 4 });
	put(static_cast<std::uint32_t>(moves.size()));
	for (const auto& move : moves) {
		put(move.number);
		put(move.playerId);
		put(move.holderId);
		put(move.itemId);
		put(move.count);
		put(move.kind);
		put(move.stolenFrom);
	}
	const auto bytes = LootWaitRecord::Write({ 0x1122334455667788, 4, moves });
	CHECK(bytes == before);
	auto read = LootWaitRecord::Read(LootWaitRecord::VERSION, bytes);
	REQUIRE(read);
	CHECK(read->logId == 0x1122334455667788u);
	CHECK(read->next == 4u);
	REQUIRE(read->moves.size() == 2u);
	CHECK(read->moves[1].stolenFrom == 0x1A332u);
	CHECK(read->moves[1].kind == LootEntry::kPut);
	CHECK(read->moves[0].life == LootEntry::ANY_LIFE);
	for (std::size_t n = 0; n < bytes.size(); ++n) {
		CHECK(!LootWaitRecord::Read(LootWaitRecord::VERSION, std::span{ bytes }.first(n)));
	}
	CHECK(!LootWaitRecord::Read(LootWaitRecord::VERSION + 1, bytes));
	CHECK(LootWaitRecord::MAX_MOVES == Waiting::MAX_WAITING);
}

TEST("loot save: a record 0.8.7 wrote in a game, two moves waiting, is read")
{
	const std::vector<std::uint8_t> bytes{ 0x22, 0x9f, 0x0d, 0x5d, 0x5a, 0x64, 0x04, 0x02, 0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x93, 0x92, 0x0c,
		0x00, 0x0f, 0x00, 0x00, 0x00, 0x19, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x93, 0x92, 0x0c, 0x00, 0xe4, 0xac, 0x05, 0x00, 0x03, 0x00, 0x00,
		0x00, 0x01, 0x00, 0x00, 0x00, 0x00 };
	const auto read = LootWaitRecord::Read(2, bytes);
	REQUIRE(read);
	CHECK(read->next == 4u);
	REQUIRE(read->moves.size() == 2u);
	CHECK(read->moves[0].holderId == 0x000C9293u);
	CHECK(read->moves[0].itemId == 0xFu);
	CHECK(read->moves[0].count == 25u);
	CHECK(read->moves[1].itemId == 0x5ACE4u);
	CHECK(read->moves[1].count == 3u);
	CHECK(read->moves[1].kind == LootEntry::kPut);
	CHECK(LootWaitRecord::Write(*read) == bytes);
}

TEST("loot save: a waiting move keeps the life of the body it is of, so it is not made at the next one's")
{
	auto old = Numbered(Take(0xA, 0xF, 1), 7, 2);
	old.life = 0;
	auto unknown = Numbered(Take(0xB, 0xF, 1), 7, 2);  // of another session's log, the same number
	unknown.life = LootEntry::ANY_LIFE;
	auto later = Numbered(Take(0xC, 0xF, 1), 8, 2);
	later.life = 2;
	const std::vector<LootEntry> saved{ old, unknown, later };
	const auto                   lives = LootWaitRecord::WriteLives(saved);
	auto                         read = LootWaitRecord::Read(LootWaitRecord::VERSION, LootWaitRecord::Write({ 1, 9, saved }))->moves;
	CHECK(!OfAnotherLife(read[0].life, 1));  // as it was: made at the body of the life after
	REQUIRE(LootWaitRecord::NameLives(LootWaitRecord::LIVES_VERSION, lives, read, { 0, 1, 2 }));
	CHECK(OfAnotherLife(read[0].life, 1) == Verdict::kSkip);
	CHECK(!OfAnotherLife(read[0].life, 0));
	CHECK(read[1].life == LootEntry::ANY_LIFE);
	CHECK(read[2].life == 2u);
	// The first one's plugin is gone: the others keep their own.
	std::vector<LootEntry> fewer{ unknown, later };
	fewer[1].life = LootEntry::ANY_LIFE;
	REQUIRE(LootWaitRecord::NameLives(LootWaitRecord::LIVES_VERSION, lives, fewer, { 1, 2 }));
	CHECK(fewer[0].life == LootEntry::ANY_LIFE);
	CHECK(fewer[1].life == 2u);
	CHECK(!LootWaitRecord::NameLives(LootWaitRecord::LIVES_VERSION + 1, lives, fewer, { 1, 2 }));
	CHECK(!LootWaitRecord::NameLives(LootWaitRecord::LIVES_VERSION, std::span{ lives }.first(5), fewer, { 1, 2 }));

	// Lives are a session's own: nothing is left out before it is known to be the same one, and in another none is known.
	CHECK(OfAnotherLife(0, 1, true) == Verdict::kWait);
	Waiting waiting;
	waiting.Add(old, T0);
	waiting.ForgetLives();
	waiting.ForEach([](const LootEntry& a_move) { CHECK(a_move.life == LootEntry::ANY_LIFE); });
}

// ---- what a player made, in a shared chest (protocol 54) ------------------------------------------------------------

namespace
{
	// A dagger tempered, with an enchantment and a brewed poison of its player's making, and a name.
	Protocol::ItemMarks Smithed()
	{
		Protocol::ItemMarks marks;
		marks.health = 1.6f;
		marks.made = { { .effect = 0x0004605A, .magnitude = 12.5f, .area = 0, .duration = 1 } };
		marks.enchantmentMax = 900;
		marks.charge = 450.0f;
		marks.name = "Frostbite";
		marks.poisonMade = { { .effect = 0x0003EB42, .magnitude = 40.0f, .area = 0, .duration = 5 } };
		marks.poisonCount = 2;
		return marks;
	}

	LootEntry Marked(LootEntry a_move, Protocol::ItemMarks a_marks = Smithed())
	{
		a_move.marks = std::move(a_marks);
		return a_move;
	}
}

TEST("loot marks: a move says what makes its item that one, there and back; one no game could make is no move")
{
	const auto sword = Marked(Put(0x1A332, 0x12EB7, 1));
	auto       back = Protocol::DecodeLootBatch(Report({ sword, Take(0x1A332, 0xF, 5) }));
	REQUIRE(back);
	REQUIRE(back->entries.size() == 2);
	CHECK(back->entries[0] == sword);
	CHECK(back->entries[1].marks.Plain());

	const auto none = [](const LootEntry& a_move) { return !Protocol::DecodeLootBatch(Report({ a_move })); };
	auto       marks = Smithed();
	marks.enchantment = 0x0010FB96;  // two enchantments
	CHECK(none(Marked(sword, marks)));
	marks = Smithed();
	marks.poison = 0x00065A64;  // two poisons
	CHECK(none(Marked(sword, marks)));
	marks = Smithed();
	marks.poisonCount = 0;  // a poison with no hits
	CHECK(none(Marked(sword, marks)));
	marks = Smithed();
	marks.health = std::numeric_limits<float>::quiet_NaN();
	CHECK(none(Marked(sword, marks)));
	marks = Smithed();
	marks.soul = Protocol::MAX_SOUL + 1;
	CHECK(none(Marked(sword, marks)));
	marks = Smithed();
	marks.made[0].magnitude = Protocol::MAX_MADE_MAGNITUDE * 2;
	CHECK(none(Marked(sword, marks)));
	// Not in pockets, not on a spawn's body, not in an emptied marker.
	auto move = sword;
	move.kind = LootEntry::kPlant;
	CHECK(none(move));
	move = sword;
	move.spawner = 2;
	CHECK(none(move));
	CHECK(none(Marked(Emptied(0x1A332, 3))));
}

TEST("loot marks: batches stay small, a few marked moves in each, in order")
{
	std::vector<LootEntry> moves;
	for (std::uint32_t i = 0; i < 20; ++i) {
		moves.push_back(Numbered(i % 2 == 0 ? Marked(Put(0x1A332, 0x100 + i, 1)) : Put(0x1A332, 0x100 + i, 1), i + 1, 2));
	}
	const auto packets = Protocol::LootBatches(moves, MT::kRemoteLoot, 5);
	CHECK(packets.size() == 2);
	CHECK(MovesIn(packets) == moves);
}

TEST("loot marks: the same thing has the same key, whatever its charge and its poison's hits; anything else another")
{
	const auto key = Protocol::MarkKey(Smithed());
	CHECK(key != 0);
	CHECK(Protocol::MarkKey({}) == 0);
	auto used = Smithed();
	used.charge = 3.0f;
	used.poisonCount = 1;
	CHECK(Protocol::MarkKey(used) == key);
	auto other = Smithed();
	other.health = 1.7f;
	CHECK(Protocol::MarkKey(other) != key);
	other = Smithed();
	other.name = "Frostbitten";
	CHECK(Protocol::MarkKey(other) != key);
	other = Smithed();
	other.made[0].magnitude = 13.0f;
	CHECK(Protocol::MarkKey(other) != key);
	other = Smithed();
	std::swap(other.made, other.poisonMade);
	CHECK(Protocol::MarkKey(other) != key);
}

TEST("loot marks: their forms are named by plugin; where a game lacks one the move is left out, never made of a plain thing")
{
	using FormTranslate::Result;
	using FormTranslate::Way;
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp" }, {});
	const Names guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Extra.esp", "A.esp" }, {});
	Names       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper hostEdge(host, session);
	const FormIds::Mapper guestEdge(guest, session);

	auto ofA = Smithed();
	ofA.made[0].effect = 0x02000800;  // A.esp, the guest's 02, the host's and the session's 01
	auto ofExtra = Smithed();
	ofExtra.poisonMade[0].effect = 0x01000800;  // Extra.esp, which the host lacks
	const auto out = FormTranslate::Translate(guestEdge, Way::kToSession, Report({ Marked(Put(0x1A332, 0x12EB7, 1), ofA), Marked(Put(0x1A332, 0x12EB7, 1), ofExtra) }));
	REQUIRE(out.kind == Result::Kind::kChanged);
	auto batch = Protocol::DecodeLootBatch(out.packet);
	REQUIRE(batch);
	REQUIRE(batch->entries.size() == 2);
	CHECK(batch->entries[0].marks.made[0].effect == 0x01000800u);
	CHECK(batch->entries[1].itemId == 0x12EB7u);

	batch->entries[0] = Numbered(batch->entries[0], 1, 2);
	batch->entries[1] = Numbered(batch->entries[1], 2, 2);
	const auto in = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(*batch, MT::kRemoteLoot));
	CHECK(in.entries == 1);
	const auto heard = in.kind == Result::Kind::kChanged ? Protocol::DecodeLootBatch(in.packet) : std::nullopt;
	REQUIRE(heard);
	REQUIRE(heard->entries.size() == 1);
	CHECK(heard->entries[0].number == 1u);
	CHECK(!heard->entries[0].marks.Plain());

	// An effect made as the game ran has no name: the server hears of no item, and answers it.
	auto made = Smithed();
	made.made[0].effect = 0xFF000900;
	const auto runtime = FormTranslate::Translate(guestEdge, Way::kToSession, Report({ Marked(Put(0x1A332, 0x12EB7, 1), made) }));
	const auto refused = Protocol::DecodeLootBatch(runtime.packet);
	REQUIRE(refused);
	CHECK(refused->entries[0].itemId == 0u);
	CHECK(refused->entries[0].marks.Plain());
}

TEST("loot marks: the session's log takes them, never by a runtime form, and undoes each thing by itself")
{
	LootLog log;
	log.Restart(9);
	LootEntry out;
	CHECK(log.Report(Marked(Take(0x1A332, 0x12EB7, 1)), 1, out) == LootLog::Take::kNews);
	CHECK(out.marks == Smithed());
	CHECK(log.Report(Take(0x1A332, 0x12EB7, 3), 1, out) == LootLog::Take::kNews);
	auto runtime = Smithed();
	runtime.made[0].effect = 0xFF000900;
	CHECK(log.Report(Marked(Take(0x1A332, 0x12EB7, 1), runtime), 1, out) == LootLog::Take::kRefused);

	auto undo = Put(0x1A332, 0x12EB7, 1);
	undo.undo = true;
	CHECK(log.UndoneBy(1, undo).all == 3);          // the plain ones
	CHECK(log.UndoneBy(1, Marked(undo)).all == 1);  // the dagger
}

TEST("loot marks: after a load, a put undone is told back as the very thing, and plain ones of its base by themselves")
{
	Ledger ledger;
	ledger.Loaded({ .logId = 5, .next = 1 });
	ledger.Begin();
	const auto ask = ledger.AskDue();
	REQUIRE(ask);
	const std::vector<LootEntry> log{ Numbered(Marked(Put(0x1A332, 0x12EB7, 1)), 1, 1), Numbered(Put(0x1A332, 0x12EB7, 2), 2, 1) };
	REQUIRE(ledger.CatchUp(log, LootCaughtUp{ .ask = ask->ask, .logId = 5, .from = 1, .next = 3 }, 1, [](const LootEntry&) { return std::optional<std::int64_t>{ 0 }; }));
	const auto back = ledger.TakeBack();
	REQUIRE(back.size() == 2);
	for (const auto& move : back) {
		CHECK(move.kind == LootEntry::kTake);
		CHECK(move.undo);
		CHECK(move.count == (move.marks.Plain() ? 2u : 1u));
		CHECK((move.marks.Plain() || move.marks == Smithed()));
	}
	CHECK(back[0].marks != back[1].marks);
}

TEST("loot marks: an emptied marker, which is of plain things, is not kept from them by a marked one on its way")
{
	Ledger ledger;
	ledger.Loaded({ .logId = 5, .next = 1 });
	(void)ledger.Sent(Marked(Put(0x1A332, 0x12EB7, 1)), T0);
	CHECK(ledger.PutsOut(0x1A332, 0x12EB7) == 0);
	(void)ledger.Sent(Put(0x1A332, 0x12EB7, 2), T0);
	CHECK(ledger.PutsOut(0x1A332, 0x12EB7) == 2);
}

TEST("loot marks: what can be said is the session's in a chest and on a body, but not in pockets or on a spawn's body, nor a key or a quest's")
{
	const Item own{ .kind = ItemKind::kWeapon, .instance = true, .told = true };
	const Item brew{ .kind = ItemKind::kPotion, .runtime = true, .told = true };
	CHECK(Of(CHEST, own, false) == Scope::kShared);
	CHECK(Of(BODY, own, false) == Scope::kShared);
	CHECK(Of(CHEST, brew, false) == Scope::kShared);
	CHECK(Of(LIVING, own, false, true) == Scope::kInstance);
	CHECK(Of(Holder{ .kind = HolderKind::kActor, .dead = true, .runtime = true, .spawn = true }, own, false) == Scope::kInstance);
	CHECK(Of(CHEST, Item{ .kind = ItemKind::kKey, .instance = true, .told = true }, false) == Scope::kKey);
	CHECK(Of(CHEST, Item{ .kind = ItemKind::kWeapon, .quest = true, .instance = true, .told = true }, false) == Scope::kQuest);
	CHECK(Of(CHEST, Item{ .kind = ItemKind::kWeapon, .instance = true }, false) == Scope::kInstance);  // one that can't be said stays its player's
}

TEST("loot marks: a save keeps them in a record of their own, so an older build never makes plain things of them")
{
	const auto                   plain = Numbered(Put(0xA, 0xF, 1), 1, 2);
	const auto                   plainToo = Numbered(Put(0xB, 0xF, 1), 3, 2);
	auto                         sword = Numbered(Marked(Put(0xA, 0x12EB7, 1)), 2, 2);
	sword.house = 0x77;
	sword.life = LootEntry::ANY_LIFE;
	const std::vector<LootEntry> moves{ plain, sword, plainToo };
	const auto                   lists = LootMarksRecord::Split(moves);
	CHECK((lists.plain == std::vector<LootEntry>{ plain, plainToo }));
	const auto bytes = LootMarksRecord::Write(lists.marked);
	const auto read = LootMarksRecord::Read(LootMarksRecord::VERSION, bytes);
	REQUIRE(read);
	CHECK(*read == lists.marked);
	CHECK(LootMarksRecord::Join(lists.plain, { 0, 1 }, *read) == moves);
	// The first plain one's plugin is gone: the order of the rest stands.
	CHECK((LootMarksRecord::Join({ plainToo }, { 1 }, *read) == std::vector<LootEntry>{ sword, plainToo }));

	CHECK(!LootMarksRecord::Read(LootMarksRecord::VERSION + 1, bytes));
	CHECK(!LootMarksRecord::Read(LootMarksRecord::VERSION, std::span{ bytes }.first(bytes.size() - 1)));
	auto longer = bytes;
	longer.push_back(0);
	CHECK(!LootMarksRecord::Read(LootMarksRecord::VERSION, longer));
	const auto none = LootMarksRecord::Read(LootMarksRecord::VERSION, LootMarksRecord::Write({}));
	REQUIRE(none);
	CHECK(none->empty());
}
