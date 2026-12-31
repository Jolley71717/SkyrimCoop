#include "Test.h"

#include "FormTranslate.h"
#include "QuestBook.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/QuestRules.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Shared quests (docs/DESIGN.md, "Quests"): the messages (common/Protocol.h), their form IDs on the wire
// (common/FormTranslate.h), the server's book (common/QuestBook.h) and passing on (common/Server.cpp), and each game's
// rules (src/game/QuestRules.h). What reads and changes the game itself (src/game/QuestSync.cpp) is tested in a game
// only: tools/rig/steps/quests.sh.

using Protocol::QuestBatch;
using Protocol::QuestEntry;
using Protocol::QuestReset;

namespace
{
	using MT = Protocol::MessageType;
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	QuestEntry Stage(std::uint32_t a_quest, std::uint16_t a_stage) { return { a_quest, QuestEntry::kStage, a_stage, 0 }; }
	QuestEntry Objective(std::uint32_t a_quest, std::uint16_t a_index, std::uint8_t a_state, std::uint16_t a_at = 0) { return { a_quest, QuestEntry::kObjective, a_index, a_state, a_at }; }
	QuestEntry Completed(std::uint32_t a_quest) { return { a_quest, QuestEntry::kCompleted, 0, 0 }; }
	QuestEntry Failed(std::uint32_t a_quest) { return { a_quest, QuestEntry::kFailed, 0, 0 }; }

	std::vector<std::uint8_t> Report(std::vector<QuestEntry> a_entries) { return Protocol::Encode(QuestBatch{ 0, std::move(a_entries) }); }

	// The entries of every batch of a_type in a_packets, in order, with the player each batch named.
	std::vector<std::pair<std::uint32_t, QuestEntry>> EntriesIn(const std::vector<std::vector<std::uint8_t>>& a_packets, MT a_type = MT::kRemoteQuests)
	{
		std::vector<std::pair<std::uint32_t, QuestEntry>> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == a_type) {
				if (const auto batch = Protocol::DecodeQuestBatch(packet)) {
					for (const auto& e : batch->entries) {
						out.emplace_back(batch->playerId, e);
					}
				}
			}
		}
		return out;
	}

	std::size_t CountOf(const std::vector<std::vector<std::uint8_t>>& a_packets, MT a_type)
	{
		return static_cast<std::size_t>(std::ranges::count_if(a_packets, [&](const auto& a_packet) { return Protocol::PeekType(a_packet) == a_type; }));
	}

	const Clock::time_point T0 = Clock::time_point{} + 1h;
}

// ---- the messages -------------------------------------------------------------------------------------------------

TEST("quests: a batch goes to the server and back, its reporter named on the way back, and an answer carries why")
{
	const std::vector<QuestEntry> entries{ Stage(0x0001F0A1, 10), Objective(0x0001F0A1, 10, 1, 0x1234), Completed(0x0001F0A1), Failed(0x0002B000) };
	const auto                    report = Protocol::Encode(QuestBatch{ 99, entries });  // a client's batch carries no player
	CHECK(Protocol::PeekType(report) == MT::kQuests);
	auto back = Protocol::DecodeQuestBatch(report);
	REQUIRE(back);
	CHECK(back->entries == entries);
	CHECK(back->playerId == 0);

	const auto world = Protocol::Encode(QuestBatch{ 99, entries }, MT::kQuestWorld);  // the host's world: no player either
	CHECK(Protocol::PeekType(world) == MT::kQuestWorld);
	back = Protocol::DecodeQuestBatch(world);
	REQUIRE(back);
	CHECK(back->entries == entries);
	CHECK(back->playerId == 0);
	CHECK(FormTranslate::CarriesForms(MT::kQuestWorld));

	const auto remote = Protocol::Encode(QuestBatch{ 3, entries }, MT::kRemoteQuests);
	back = Protocol::DecodeQuestBatch(remote);
	REQUIRE(back);
	CHECK(back->playerId == 3);
	CHECK(back->entries == entries);

	auto answered = entries;
	answered[0].value = QuestEntry::kBusy;
	answered[1].value = QuestEntry::kRefused;  // an answer's value is why, not an objective's state
	const auto answer = Protocol::Encode(QuestBatch{ 0, answered }, MT::kQuestAnswer);
	back = Protocol::DecodeQuestBatch(answer);
	REQUIRE(back);
	CHECK(back->entries[0].value == QuestEntry::kBusy);
	CHECK(FormTranslate::CarriesForms(MT::kQuests));
	CHECK(FormTranslate::CarriesForms(MT::kRemoteQuests));
	CHECK(FormTranslate::CarriesForms(MT::kQuestAnswer));
	CHECK(!FormTranslate::CarriesForms(MT::kAskQuests));
	CHECK(!FormTranslate::CarriesForms(MT::kQuestReset));
	CHECK(!FormTranslate::CarriesForms(MT::kQuestResetSeen));
}

TEST("quests: a batch that can't be read is none: empty, a kind not known, a state or an answer out of range, short or long")
{
	CHECK(!Protocol::DecodeQuestBatch(Report({})));  // empty
	auto packet = Report({ Stage(0x10, 5) });
	auto bad = packet;
	bad[1 + 1 + 4] = static_cast<std::uint8_t>(QuestEntry::KIND_MAX + 1);  // type, count, questId, then the kind
	CHECK(!Protocol::DecodeQuestBatch(bad));
	bad = Report({ Objective(0x10, 1, static_cast<std::uint8_t>(QuestEntry::OBJECTIVE_STATE_MAX + 1)) });
	CHECK(!Protocol::DecodeQuestBatch(bad));
	CHECK(Protocol::DecodeQuestBatch(Report({ Objective(0x10, 1, QuestEntry::OBJECTIVE_STATE_MAX) })));
	bad = Protocol::Encode(QuestBatch{ 0, { Stage(0x10, 5) } }, MT::kQuestAnswer);
	bad[bad.size() - 3] = static_cast<std::uint8_t>(QuestEntry::ANSWER_MAX + 1);  // its value: then the stage's two bytes
	CHECK(!Protocol::DecodeQuestBatch(bad));
	bad = packet;
	bad.pop_back();
	CHECK(!Protocol::DecodeQuestBatch(bad));
	bad = packet;
	bad.push_back(0);
	CHECK(!Protocol::DecodeQuestBatch(bad));
	bad = packet;
	bad[1] = 2;  // says two entries, holds one
	CHECK(!Protocol::DecodeQuestBatch(bad));
	bad = packet;
	bad[1] = static_cast<std::uint8_t>(Protocol::MAX_QUEST_BATCH + 1);
	CHECK(!Protocol::DecodeQuestBatch(bad));
	CHECK(!Protocol::DecodeQuestBatch(Protocol::Encode(QuestReset{ 1 }, true)));
}

TEST("quests: a long list goes in batches of MAX_QUEST_BATCH, in order, and nothing for none")
{
	std::vector<QuestEntry> entries;
	for (std::uint16_t i = 0; i < 150; ++i) {
		entries.push_back(Stage(static_cast<std::uint32_t>(0x100 + i / 10), i));
	}
	const auto packets = Protocol::Batches(entries, MT::kRemoteQuests, 4);
	REQUIRE(packets.size() == 3);
	const auto back = EntriesIn(packets);
	REQUIRE(back.size() == entries.size());
	for (std::size_t i = 0; i < entries.size(); ++i) {
		CHECK(back[i].second == entries[i]);
		CHECK(back[i].first == 4);
	}
	CHECK(Protocol::DecodeQuestBatch(packets[0])->entries.size() == Protocol::MAX_QUEST_BATCH);
	CHECK(Protocol::Batches({}, MT::kQuests).empty());
	// Encode itself never writes more than a batch holds
	const auto one = Protocol::DecodeQuestBatch(Protocol::Encode(QuestBatch{ 0, entries }));
	REQUIRE(one);
	CHECK(one->entries.size() == Protocol::MAX_QUEST_BATCH);
}

TEST("quests: the host's reset is empty from the host and names it from the server")
{
	const auto fromHost = Protocol::Encode(QuestReset{}, false);
	CHECK(fromHost.size() == 1);
	CHECK(Protocol::DecodeQuestReset(fromHost, false));
	CHECK(!Protocol::DecodeQuestReset(fromHost, true));
	const auto fromServer = Protocol::Encode(QuestReset{ 7 }, true);
	const auto back = Protocol::DecodeQuestReset(fromServer, true);
	REQUIRE(back);
	CHECK(back->playerId == 7);
	CHECK(!Protocol::DecodeQuestReset(fromServer, false));
}

// ---- form IDs on the wire -----------------------------------------------------------------------------------------

TEST("quests: a quest is named by its plugin on the wire, and a quest the other game lacks is left out of the batch")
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

	// The guest's quest of B.esp (its slot 01) and one of Extra.esp, which the host lacks.
	const auto out = FormTranslate::Translate(guestEdge, Way::kToSession, Report({ Stage(0x01000D62, 10), Stage(0x04000800, 5), Stage(0x0001F0A1, 20) }));
	REQUIRE(out.kind == Result::Kind::kChanged);
	auto batch = Protocol::DecodeQuestBatch(out.packet);
	REQUIRE(batch);
	REQUIRE(batch->entries.size() == 3);
	CHECK(batch->entries[0].questId == 0x03000D62);  // B.esp is the session's 03
	CHECK(batch->entries[1].questId == 0x04000800);  // Extra.esp is the session's 04, after the host's plugins
	CHECK(batch->entries[2].questId == 0x0001F0A1);

	// Coming in to the host: Extra.esp's quest is left out, the rest named in the host's numbering.
	const auto remote = Protocol::Encode(*batch, MT::kRemoteQuests);
	const auto in = FormTranslate::Translate(hostEdge, Way::kToLocal, remote);
	REQUIRE(in.kind == Result::Kind::kChanged);
	CHECK(in.entries == 1);
	batch = Protocol::DecodeQuestBatch(in.packet);
	REQUIRE(batch);
	REQUIRE(batch->entries.size() == 2);
	CHECK(batch->entries[0].questId == 0x03000D62);
	CHECK(batch->entries[1].questId == 0x0001F0A1);

	// A batch of only a quest the host lacks is not read at all; a runtime quest is never sent.
	CHECK(FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::Encode(QuestBatch{ 2, { Stage(0x04000800, 5) } }, MT::kRemoteQuests)).kind == Result::Kind::kDrop);
	CHECK(FormTranslate::Translate(guestEdge, Way::kToSession, Report({ Stage(0xFF000123, 5) })).kind == Result::Kind::kDrop);
	CHECK(FormTranslate::Translate(FormIds::Mapper(), Way::kToSession, Report({ Stage(0xFF000123, 5) })).kind == Result::Kind::kDrop);
	CHECK(FormTranslate::Translate(FormIds::Mapper(), Way::kToSession, Report({ Stage(0x0001F0A1, 5) })).kind == Result::Kind::kSame);
}

// ---- the server's book --------------------------------------------------------------------------------------------

TEST("quest book: a stage once done stays done, and the same stage again is not news")
{
	QuestBook  book;
	QuestEntry out;
	CHECK(book.Report(Stage(0x10, 10), out) == QuestBook::Take::kNews);
	CHECK(out == Stage(0x10, 10));
	CHECK(book.Report(Stage(0x10, 10), out) == QuestBook::Take::kSame);
	CHECK(book.Report(Stage(0x10, 5), out) == QuestBook::Take::kNews);  // a lower stage is a stage too
	CHECK(book.Report({ 0x10, QuestEntry::kStage, 20, 9 }, out) == QuestBook::Take::kNews);
	CHECK(out.value == 0);  // a stage's value means nothing: kept as 0
	CHECK(book.Quests() == 1);
	CHECK(book.Entries() == 3);
}

TEST("quest book: an objective goes forward only: shown stays shown, the first end stays")
{
	using B = QuestBook;
	CHECK(B::MergeObjective(0, 1) == 1);
	CHECK(B::MergeObjective(1, 0) == 1);
	CHECK(B::MergeObjective(1, 2) == 3);  // shown, then completed: completed and shown
	CHECK(B::MergeObjective(3, 1) == 3);
	CHECK(B::MergeObjective(3, 5) == 3);  // completed first: failed later does not undo it
	CHECK(B::MergeObjective(4, 3) == 5);  // failed first stays failed, and is shown
	CHECK(B::Ahead(Objective(1, 1, 3), Objective(1, 1, 1)));
	CHECK(!B::Ahead(Objective(1, 1, 1), Objective(1, 1, 3)));
	CHECK(!B::Ahead(Objective(1, 1, 0), Objective(1, 1, 0)));
	CHECK(!B::Ahead(Stage(1, 10), Stage(1, 10)));

	QuestBook  book;
	QuestEntry out;
	CHECK(book.Report(Objective(0x10, 10, 0), out) == QuestBook::Take::kRefused);  // dormant says nothing
	CHECK(book.Report(Objective(0x10, 10, 1), out) == QuestBook::Take::kNews);
	CHECK(book.Report(Objective(0x10, 10, 1), out) == QuestBook::Take::kSame);
	CHECK(book.Report(Objective(0x10, 10, 2), out) == QuestBook::Take::kNews);  // completed, not shown: news
	CHECK(out.value == 3);  // ... merged: completed and shown
	CHECK(book.Report(Objective(0x10, 10, 1), out) == QuestBook::Take::kSame);  // behind: the session's word is ahead
	CHECK(out.value == 3);
	CHECK(book.Entries() == 1);
	CHECK(book.Report(Objective(0x10, 10, 6), out) == QuestBook::Take::kRefused);
}

TEST("quest book: an objective's shown part holds at the stage it was read at; read shown at a later stage is news, at an earlier one is not")
{
	using B = QuestBook;
	CHECK(B::Ahead(Objective(1, 1, 1, 20), Objective(1, 1, 1, 10)));   // the quest moved on, the objective still shown
	CHECK(!B::Ahead(Objective(1, 1, 1, 10), Objective(1, 1, 1, 20)));  // an older word
	CHECK(!B::Ahead(Objective(1, 1, 2, 30), Objective(1, 1, 3, 10)));  // completed, not shown, later: nothing new
	CHECK(B::Merge(Objective(1, 1, 1, 10), Objective(1, 1, 2, 30)) == Objective(1, 1, 3, 10));  // the end joins; shown stays at 10
	CHECK(B::Merge(Objective(1, 1, 1, 10), Objective(1, 1, 1, 20)) == Objective(1, 1, 1, 20));
	CHECK(B::Merge(Objective(1, 1, 2, 10), Objective(1, 1, 1, 5)) == Objective(1, 1, 3, 5));   // first read shown at 5

	QuestBook  book;
	QuestEntry out;
	CHECK(book.Report(Objective(0x10, 10, 1, 10), out) == QuestBook::Take::kNews);
	CHECK(book.Report(Objective(0x10, 10, 1, 10), out) == QuestBook::Take::kSame);
	CHECK(book.Report(Objective(0x10, 10, 1, 5), out) == QuestBook::Take::kSame);
	CHECK(out == Objective(0x10, 10, 1, 10));
	CHECK(book.Report(Objective(0x10, 10, 1, 20), out) == QuestBook::Take::kNews);
	CHECK(out == Objective(0x10, 10, 1, 20));
	CHECK(book.Report(Stage(0x10, 20), out) == QuestBook::Take::kNews);
	CHECK(out.stage == 0);  // a stage's and an end's stage mean nothing: kept as 0
	CHECK(book.Report({ 0x10, QuestEntry::kCompleted, 0, 0, 7 }, out) == QuestBook::Take::kNews);
	CHECK(out == Completed(0x10));
}

TEST("quest book: the session has reached a stage when it holds it, a later one, or the quest's end")
{
	QuestBook  book;
	QuestEntry out;
	CHECK(!book.Reached(0x10, 20));
	book.Report(Stage(0x10, 10), out);
	CHECK(!book.Reached(0x10, 20));
	CHECK(book.Reached(0x10, 10));
	book.Report(Objective(0x10, 30, 1, 30), out);
	CHECK(!book.Reached(0x10, 20));  // an objective is no stage
	book.Report(Stage(0x10, 25), out);
	CHECK(book.Reached(0x10, 20));
	book.Report(Failed(0x11), out);
	CHECK(book.Reached(0x11, 500));
}

TEST("quest book: a quest ends once, the first way said")
{
	QuestBook  book;
	QuestEntry out;
	CHECK(book.Report(Completed(0x10), out) == QuestBook::Take::kNews);
	CHECK(book.Report(Completed(0x10), out) == QuestBook::Take::kSame);
	CHECK(book.Report(Failed(0x10), out) == QuestBook::Take::kRefused);
	CHECK(book.Report(Failed(0x11), out) == QuestBook::Take::kNews);
	CHECK(book.Report(Completed(0x11), out) == QuestBook::Take::kRefused);
	CHECK(book.Report({ 0x12, QuestEntry::kCompleted, 7, 3 }, out) == QuestBook::Take::kNews);
	CHECK(out == Completed(0x12));  // an end's index and value are 0
}

TEST("quest book: no quest and a runtime quest are refused; past its limits a new quest or entry is full, never the oldest dropped")
{
	QuestBook  book{ 2, 3 };
	QuestEntry out;
	CHECK(book.Report(Stage(0, 10), out) == QuestBook::Take::kRefused);
	CHECK(book.Report(Stage(0xFF000010, 10), out) == QuestBook::Take::kRefused);
	CHECK(book.Report(Stage(0x10, 1), out) == QuestBook::Take::kNews);
	CHECK(book.Report(Stage(0x11, 1), out) == QuestBook::Take::kNews);
	CHECK(book.Report(Stage(0x12, 1), out) == QuestBook::Take::kFull);
	CHECK(book.Report(Stage(0x10, 2), out) == QuestBook::Take::kNews);
	CHECK(book.Report(Stage(0x10, 3), out) == QuestBook::Take::kNews);
	CHECK(book.Report(Stage(0x10, 4), out) == QuestBook::Take::kFull);
	CHECK(book.Report(Stage(0x10, 3), out) == QuestBook::Take::kSame);  // one it holds is still answered so
	CHECK(book.Quests() == 2);
	CHECK(book.Entries() == 4);
}

TEST("quest book: everything kept comes back quest by quest in the order first reported, each one's entries in order")
{
	QuestBook  book;
	QuestEntry out;
	book.Report(Stage(0x20, 10), out);
	book.Report(Stage(0x10, 0), out);
	book.Report(Stage(0x20, 20), out);
	book.Report(Objective(0x20, 1, 1), out);
	book.Report(Stage(0x10, 5), out);
	book.Report(Objective(0x20, 1, 3), out);  // merged in place
	const auto all = book.All();
	REQUIRE(all.size() == 5);
	CHECK(all[0] == Stage(0x20, 10));
	CHECK(all[1] == Stage(0x20, 20));
	CHECK(all[2] == Objective(0x20, 1, 3));
	CHECK(all[3] == Stage(0x10, 0));
	CHECK(all[4] == Stage(0x10, 5));
	REQUIRE(book.Find(Objective(0x20, 1, 0)));
	CHECK(book.Find(Objective(0x20, 1, 0))->value == 3);
	CHECK(!book.Find(Stage(0x20, 30)));
	book.Clear();
	CHECK(book.All().empty());
	CHECK(book.Quests() == 0);
	CHECK(book.Report(Stage(0x20, 10), out) == QuestBook::Take::kNews);
}

// ---- which quests are shared --------------------------------------------------------------------------------------

TEST("quest rules: a quest is shared by its record's type; machinery, in the misc tab or with no tab, is each game's own")
{
	using QuestRules::Class;
	using QuestRules::Classify;
	const auto typed = [](std::uint8_t a_type) { return Classify({ .type = a_type, .editorId = "SomeQuest" }); };
	for (const int type : { 1, 2, 3, 4, 5, 7, 8, 9, 10, 11 }) {
		CHECK(typed(static_cast<std::uint8_t>(type)) == Class::kShared);
	}
	CHECK(typed(6) == Class::kMisc);
	CHECK(typed(0) == Class::kUntyped);
	CHECK(typed(12) == Class::kUntyped);
	CHECK(Classify({ .type = 1, .editorId = "" }) == Class::kNoName);
	CHECK(QuestRules::ClassName(Class::kShared) == "shared");
	CHECK(QuestRules::ClassName(Class::kRadiant) == "radiant");
}

TEST("quest rules: the Story Manager's repeating jobs are radiant; one it starts once only is shared")
{
	using QuestRules::Class;
	using QuestRules::Classify;
	CHECK(Classify({ .type = 5, .event = 3, .flags = 0, .editorId = "CR01" }) == Class::kRadiant);  // a script event, again and again
	CHECK(Classify({ .type = 8, .event = 2, .flags = QuestRules::FLAG_RUN_ONCE, .editorId = "Side01" }) == Class::kShared);
	CHECK(Classify({ .type = 8, .event = -1, .flags = 0, .editorId = "Side02" }) == Class::kShared);
	CHECK(Classify({ .type = 6, .event = 3, .flags = 0, .editorId = "Favor01" }) == Class::kMisc);  // no objective
}

TEST("quest rules: a story with no journal tab is shared by what it does, as the base game's and the Creations' are")
{
	using QuestRules::Class;
	using QuestRules::Classify;
	const auto untyped = [](std::int32_t a_event, std::uint16_t a_flags, bool a_objective, bool a_told) {
		return QuestRules::Facts{ .type = 0, .event = a_event, .flags = a_flags, .editorId = "SomeStory", .objective = a_objective, .told = a_told };
	};
	CHECK(Classify(untyped(-1, 0x0011, true, true)) == Class::kShared);   // The Heart of Dibella: starts with the game, once
	CHECK(Classify(untyped(-1, 0x0100, true, true)) == Class::kShared);   // Ghosts of the Tribunal
	CHECK(Classify(untyped(0, 0x0100, true, true)) == Class::kShared);    // Ancestral Worship: once, for an event
	CHECK(Classify(untyped(-1, 0x0000, true, true)) == Class::kShared);   // Forbidden Legend, the Fishing Creation: not marked once
	CHECK(Classify(untyped(0, 0x0000, true, true)) == Class::kRadiant);   // A Scroll For Anska: for an event, again and again
	CHECK(Classify(untyped(-1, 0x0100, true, false)) == Class::kUntyped);  // Yngol's Barrow: an objective, nothing told
	CHECK(Classify(untyped(-1, 0x0100, false, true)) == Class::kUntyped);  // dialogue
	CHECK(Classify(untyped(-1, 0x0019, true, true)) == Class::kUntyped);   // runs from the start and sets its stages again: a tracker
	auto job = untyped(-1, 0x0000, true, true);  // the Fishing Creation's jobs: a script starts them, for another innkeeper each time
	job.named = true;
	CHECK(Classify(job) == Class::kRadiant);
	job.flags = 0x0100;
	CHECK(Classify(job) == Class::kShared);  // once: whoever it picked, it is the same everywhere from then on
	CHECK(QuestRules::NamesAlias("Obtain a pygmy sunfish for <Alias=Alchemist> in <Alias=Town>"));
	CHECK(QuestRules::NamesAlias("Talk to <alias.ShortName=Innkeeper>"));
	CHECK(!QuestRules::NamesAlias("Obtain <Global=Total> pieces of firewood"));
	CHECK(!QuestRules::NamesAlias(nullptr));
	auto nameless = untyped(-1, 0x0100, true, true);
	nameless.editorId.clear();
	CHECK(Classify(nameless) == Class::kNoName);
}

TEST("quest rules: a quest's flags are its record's, not whether it runs now: its class is the same before, while and after")
{
	using namespace QuestRules;
	constexpr std::uint16_t RUNS_NOW = 1 << 0;      // in the game, bit 0 (QuestFlag::kEnabled)
	constexpr std::uint16_t STARTS = 1 << 4;        // and what the record's bit 0 says is bit 4
	CHECK(RecordFlags(RUNS_NOW) == 0);
	CHECK(RecordFlags(STARTS) == FLAG_STARTS_WITH_GAME);
	CHECK(RecordFlags(STARTS | RUNS_NOW | FLAG_REPEATS_STAGES) == (FLAG_STARTS_WITH_GAME | FLAG_REPEATS_STAGES));
	CHECK(RecordFlags(FLAG_RUN_ONCE | RUNS_NOW) == FLAG_RUN_ONCE);

	const auto classOf = [](std::uint16_t a_live, bool a_named) {
		return Classify({ .type = 0, .event = -1, .flags = RecordFlags(a_live), .editorId = "aModsQuest", .objective = true, .told = true, .named = a_named });
	};
	// one that keeps track of something: from the start of the game, its stages set again
	CHECK(classOf(STARTS | FLAG_REPEATS_STAGES, false) == Class::kUntyped);
	CHECK(classOf(STARTS | FLAG_REPEATS_STAGES | RUNS_NOW, false) == Class::kUntyped);
	// a story that repeats its stages, run by a script
	CHECK(classOf(FLAG_REPEATS_STAGES, false) == Class::kShared);
	CHECK(classOf(FLAG_REPEATS_STAGES | RUNS_NOW, false) == Class::kShared);
	// a job a script starts anew
	CHECK(classOf(0, true) == Class::kRadiant);
	CHECK(classOf(RUNS_NOW, true) == Class::kRadiant);
}

TEST("quest rules: a misc quest is shared by what it does; trackers and chance encounters are not")
{
	using QuestRules::Class;
	using QuestRules::Classify;
	const auto misc = [](std::int32_t a_event, std::uint16_t a_flags, bool a_told) {
		return QuestRules::Facts{ .type = 6, .event = a_event, .flags = a_flags, .editorId = "SomeErrand", .objective = true, .told = a_told };
	};
	CHECK(Classify(misc(-1, 0x0100, false)) == Class::kShared);  // an errand, once
	CHECK(Classify(misc(-1, 0x0000, false)) == Class::kShared);  // most of them are not marked to run once
	CHECK(Classify(misc(3, 0x0100, false)) == Class::kShared);   // started once for an event
	CHECK(Classify(misc(3, 0x0000, true)) == Class::kRadiant);   // a favour of the Story Manager's: the host's run
	CHECK(Classify(misc(3, 0x0000, false)) == Class::kMisc);     // a chance encounter
	CHECK(Classify(misc(-1, 0x0019, true)) == Class::kMisc);     // a tracker: who follows the player
	auto errand = misc(-1, 0x0000, false);
	errand.named = true;
	CHECK(Classify(errand) == Class::kRadiant);  // it picks someone each time
	errand.objective = false;
	CHECK(Classify(errand) == Class::kMisc);
	for (const auto name : { "DialogueFollower", "HousePurchase", "JailQuest", "byohhousebuilding" }) {
		auto own = misc(-1, 0x0100, true);
		own.editorId = name;
		CHECK(Classify(own) == Class::kOwn);
	}
}

TEST("quest rules: a quest that is not shared has a reason for the log, and one that is has none")
{
	using QuestRules::Facts;
	using QuestRules::WhyNotShared;
	CHECK(WhyNotShared(Facts{ .type = 0, .flags = 0x100, .editorId = "A", .objective = true, .told = true }).empty());
	CHECK(WhyNotShared(Facts{ .type = 8, .editorId = "A" }).empty());
	std::set<std::string_view> whys;
	for (const auto& facts : { Facts{ .type = 0, .editorId = "A" }, Facts{ .type = 0, .editorId = "A", .objective = true },
			 Facts{ .type = 0, .flags = 0x19, .editorId = "A", .objective = true, .told = true }, Facts{ .type = 6, .editorId = "A" }, Facts{ .type = 12, .editorId = "A" },
			 Facts{ .type = 8 }, Facts{ .type = 1, .editorId = "MQ101" } }) {
		CHECK(!WhyNotShared(facts).empty());
		whys.insert(WhyNotShared(facts));
	}
	CHECK(whys.size() == std::size_t{ 7 });  // each its own
}

TEST("quest rules: the Helgen opening and a character's own life are each player's own, by editor ID in any case")
{
	using QuestRules::Class;
	CHECK(QuestRules::Classify({ .type = 1, .editorId = "MQ101" }) == Class::kOwn);
	CHECK(QuestRules::Classify({ .type = 1, .editorId = "mq101" }) == Class::kOwn);
	CHECK(QuestRules::Classify({ .type = 1, .editorId = "MQ102" }) == Class::kShared);
	CHECK(QuestRules::Classify({ .type = 1, .editorId = "MQ1010" }) == Class::kShared);
	REQUIRE(QuestRules::OwnQuestOf("relationshipmarriage"));
	CHECK(!QuestRules::OwnQuestOf("MQ"));
	for (const auto& own : QuestRules::OWN_QUESTS) {
		CHECK(!own.why.empty());
	}
}

TEST("quest rules: A Dying Wish is each player's own: the host's world never makes its stages here one on another")
{
	// as QuestSync reads it from the Creation: the side quests' tab, run once, no event
	const QuestRules::Facts dyingWish{ .type = 8, .event = -1, .flags = QuestRules::FLAG_RUN_ONCE, .editorId = "ccKRTSSE001_zQuest" };
	CHECK(QuestRules::Classify({ .type = 8, .event = -1, .flags = QuestRules::FLAG_RUN_ONCE, .editorId = "SomeSideQuest" }) == QuestRules::Class::kShared);
	const auto cls = QuestRules::Classify(dyingWish);
	CHECK(cls == QuestRules::Class::kOwn);

	// the host's world, past the jail, said to a friend whose quest has begun (at a join, a load): in order, none is made
	QuestRules::Maker maker;
	const auto        start = QuestRules::Clock::now();
	const std::array  stages{ std::uint16_t{ 3 }, std::uint16_t{ 6 }, std::uint16_t{ 7 }, std::uint16_t{ 10 }, std::uint16_t{ 40 } };
	for (const auto stage : stages) {
		CHECK(maker.Add({ 0xFE012D63, QuestBook::Entry::kStage, stage, 0 }, 0, start));
	}
	const auto look = [&](const QuestBook::Entry&, std::uint32_t) {
		QuestRules::Here here;
		here.exists = true;
		here.cls = cls;
		here.started = true;
		return here;
	};
	std::size_t dropped = 0;
	std::size_t made = 0;
	for (int k = 0; k < 40; ++k) {
		const auto now = start + std::chrono::seconds{ 10 } + k * QuestRules::MAKE_EVERY;
		if (const auto step = maker.Next(now, look)) {
			(step->verdict == QuestRules::Verdict::kNotHere ? dropped : made) += 1;
			maker.Done(step->want.entry.questId, step->want.entry.index, now);
		}
	}
	CHECK(made == std::size_t{ 0 });
	CHECK(dropped == stages.size());
}

TEST("quest rules: a friend's cure for vampirism and the dragon's attack in their Helgen are never made here")
{
	const std::array<std::tuple<std::uint32_t, std::uint8_t, std::string_view>, 2> quests{ { { 0x0005C625, std::uint8_t{ 8 }, "VC01" }, { 0x000D0593, std::uint8_t{ 1 }, "MQ101DragonAttack" } } };
	for (const auto& [form, type, name] : quests) {
		CHECK(QuestRules::Classify({ .type = type, .editorId = std::string{ name } }) == QuestRules::Class::kOwn);
		const auto row = QuestRules::AuditOf(form);
		REQUIRE(row);
		CHECK(QuestRules::SameName(row->editorId, name));
		CHECK(row->verdict == QuestRules::AuditVerdict::kNotShared);
		CHECK(row->why == QuestRules::AuditWhy::kOwnList);
	}
}

TEST("quest rules: a stage's row is found by editor ID in any case and stage")
{
	using QuestRules::StageRule;
	using QuestRules::StageVerdict;
	const std::array rows{ StageRule{ "DA01", 5, StageVerdict::kOwn }, StageRule{ "MQ305", 100, StageVerdict::kMoves } };
	CHECK(QuestRules::StageRuleOf(rows, "mq305", 100) == StageVerdict::kMoves);
	CHECK(!QuestRules::StageRuleOf(rows, "MQ305", 90));
	CHECK(!QuestRules::StageRuleOf(rows, "MQ30", 100));
	CHECK(QuestRules::StageRuleOf(rows, "DA01", 5) == StageVerdict::kOwn);
	CHECK(!QuestRules::StageRuleOf(rows, "DA02", 5));
	CHECK(!QuestRules::StageRuleOf(std::span<const StageRule>{}, "DA01", 5));
}

TEST("quest rules: the scan's stage rows are sorted as the lookup needs, each once, and name the stages that move the player")
{
	using QuestRules::StageVerdict;
	const auto& rows = QuestRules::STAGE_RULES;
	REQUIRE(rows.size() > 50);
	for (std::size_t i = 1; i < rows.size(); ++i) {
		CHECK(QuestRules::RuleLess(rows[i - 1], rows[i]));  // sorted and no row twice: the binary search finds each
	}
	for (const auto& row : rows) {
		CHECK(!row.editorId.empty());
		CHECK(QuestRules::StageRuleOf(rows, row.editorId, row.stage) == row.verdict);
	}
	// the ones the scan found by their own fragment's MoveTo of the player, through the quest's script, and by the
	// controls taken away; Sovngarde's return
	CHECK(QuestRules::StageRuleOf(rows, "TG05", 50) == StageVerdict::kMoves);  // by a stage of another quest, TG05SP: Mercer's scene in the ruin
	CHECK(QuestRules::StageRuleOf(rows, "TG05", 60) == StageVerdict::kMoves);
	CHECK(QuestRules::StageRuleOf(rows, "DA09", 200) == StageVerdict::kMoves);
	CHECK(QuestRules::StageRuleOf(rows, "MQ302", 60) == StageVerdict::kMoves);
	CHECK(QuestRules::StageRuleOf(rows, "mq305", 260) == StageVerdict::kMoves);
	// not rows: a stage that ends another quest that runs (MQ102 10 sets MQ101 900, never MQ101's start again), and one
	// that moves the player's housecarl (Alias_PlayerHousecarl is not the player)
	CHECK(!QuestRules::StageRuleOf(rows, "MQ102", 10));
	CHECK(!QuestRules::StageRuleOf(rows, "MQ104", 160));
	CHECK(QuestRules::CompareName("mg06", "MG07") < 0);
	CHECK(QuestRules::CompareName("MQ_A", "MQZ") > 0);  // as the scan sorts: upper-cased, '_' after the letters
}

TEST("quest rules: the scan's rows cover the class: the screen held, controls, the player frozen, chargen; the worst effect is said")
{
	using QuestRules::StageEffect;
	const auto effect = [](std::string_view a_edid, std::uint16_t a_stage) {
		const auto row = QuestRules::StageRowOf(QuestRules::STAGE_RULES, a_edid, a_stage);
		return row ? std::optional<StageEffect>{ row->effect } : std::nullopt;
	};
	CHECK(effect("MQ206", 42) == StageEffect::kScreen);      // an image space cross-faded and held (time travel, till stage 5)
	CHECK(effect("MG04MonkSceneQuest", 0) == StageEffect::kScreen);  // ... popped to and held (time stopped, till 200)
	CHECK(effect("DA10HauntingController", 0) == StageEffect::kScreen);  // ... cross-faded in a loop that waits on the player
	CHECK(effect("DLC1VQ06", 61) == StageEffect::kControls);  // its fade to white is a flash; the controls it takes are not
	// not rows: an image space that plays a few seconds and ends (a blur, a flash), one taken off again in straight code
	// (the Greybeards' word fade, the vampire stage's), and a stage that takes a held one off (MG02 50, MG04MonkSceneQuest
	// 200 pop the time freeze to its short outro)
	CHECK(!effect("DA10", 110));
	CHECK(!effect("MQ206", 5));
	CHECK(!effect("MQ105", 70));
	CHECK(!effect("DLC1VQ03Vampire", 67));
	CHECK(!effect("MG02", 50));
	CHECK(!effect("MG04MonkSceneQuest", 200));
	CHECK(effect("MQ201", 95) == StageEffect::kControls);    // DisablePlayerControls
	CHECK(effect("MQ101", 98) == StageEffect::kFrozen);      // SetRestrained on the player
	CHECK(effect("DLC2MQ02", 50) == StageEffect::kChargen);  // SetInChargen
	CHECK(effect("MQ305", 260) == StageEffect::kMove);       // fades and moves: the move is said
	CHECK(effect("TG05", 60) == StageEffect::kMove);
	CHECK(QuestRules::EffectName(StageEffect::kScreen) == "fades or holds the screen black");
	CHECK(effect("DA15", 55) == StageEffect::kMove);         // takes all they carry and moves them: the move is said
}

TEST("quest rules: another player's stage never takes all our player carries; what gives it back is made as ever")
{
	const auto& rows = QuestRules::STAGE_RULES;
	// the Augur's trial takes it as each player walks in: never from the session's word, near or not
	const auto trial = QuestRules::StageRowOf(rows, "MGRitual04", 30);
	REQUIRE(trial);
	CHECK(trial->verdict == QuestRules::StageVerdict::kOwn);
	CHECK(trial->effect == QuestRules::StageEffect::kItems);
	CHECK(!QuestRules::StageRowOf(rows, "MGRitual04", 40));
	CHECK(!QuestRules::StageRowOf(rows, "MGRitual04", 200));  // theirs back, if they walked in
	// the cart to the embassy takes the whole party there: only with the friend who boarded near
	const auto cart = QuestRules::StageRowOf(rows, "MQ201", 98);
	REQUIRE(cart);
	CHECK(cart->verdict == QuestRules::StageVerdict::kMoves);
	CHECK(cart->effect == QuestRules::StageEffect::kItems);
	CHECK(QuestRules::StageRuleOf(rows, "MQ201", 100) == QuestRules::StageVerdict::kMoves);
	CHECK(QuestRules::StageRuleOf(rows, "DA15", 55) == QuestRules::StageVerdict::kMoves);
	CHECK(QuestRules::EffectName(QuestRules::StageEffect::kItems) == "takes all the player carries");
}

TEST("quest rules: a stage of a quest not started here is judged by the quest's start-up row too (setstage runs it)")
{
	using QuestRules::StageRule;
	using QuestRules::StageVerdict;
	using QuestRules::StageEffect;
	const std::array rows{ StageRule{ "MG08", 0, StageVerdict::kMoves, StageEffect::kMove, true }, StageRule{ "MG08", 30, StageVerdict::kMoves, StageEffect::kScreen },
		StageRule{ "MQ305", 260, StageVerdict::kMoves } };
	REQUIRE(QuestRules::StartUpRowOf(rows, "mg08"));
	CHECK(QuestRules::StartUpRowOf(rows, "mg08")->stage == 0);
	CHECK(!QuestRules::StartUpRowOf(rows, "MQ305"));
	CHECK(!QuestRules::StartUpRowOf(rows, "MG07"));
	// MG08 10 has no row of its own: while MG08 is not started here, making it would run stage 0 (a move)
	const auto* row = QuestRules::StageRowHere(rows, "MG08", 10, false);
	REQUIRE(row);
	CHECK(row->stage == 0);
	CHECK(!QuestRules::StageRowHere(rows, "MG08", 10, true));
	// a stage's own row comes first
	REQUIRE(QuestRules::StageRowHere(rows, "MG08", 30, false));
	CHECK(QuestRules::StageRowHere(rows, "MG08", 30, false)->effect == StageEffect::kScreen);
	CHECK(!QuestRules::StageRowHere(rows, "MQ305", 250, false));
	// and the scan's own rows say MG08's start-up stage
	REQUIRE(QuestRules::StartUpRowOf(QuestRules::STAGE_RULES, "MG08"));
	CHECK(QuestRules::StartUpRowOf(QuestRules::STAGE_RULES, "MG08")->stage == 0);
	CHECK(!QuestRules::StartUpRowOf(QuestRules::STAGE_RULES, "MQ305"));
}

TEST("quest rules: a row whose effect cannot happen here is not a row here: the scan's condition on it")
{
	using QuestRules::StageRule;
	using QuestRules::StageVerdict;
	using QuestRules::StageEffect;
	std::map<std::string, std::uint16_t, std::less<>> at;
	const auto stageOf = [&](std::string_view a_quest) { const auto it = at.find(a_quest); return it == at.end() ? std::uint16_t{ 0 } : it->second; };
	const StageRule byStage{ "NEXT", 0, StageVerdict::kMoves, StageEffect::kMove, true, { "BEFORE", 50 } };
	CHECK(!QuestRules::ClearHere(byStage, stageOf, 0x10));
	at["BEFORE"] = 49;
	CHECK(!QuestRules::ClearHere(byStage, stageOf, 0x10));
	at["BEFORE"] = 50;
	CHECK(QuestRules::ClearHere(byStage, stageOf, 0));  // the cell says nothing of it
	at["BEFORE"] = 200;
	CHECK(QuestRules::ClearHere(byStage, stageOf, 0x10));
	const StageRule byCell{ "FIRE", 1, StageVerdict::kMoves, StageEffect::kScreen, false, { {}, 0, 0x25A } };
	CHECK(!QuestRules::ClearHere(byCell, stageOf, 0x25A));
	CHECK(!QuestRules::ClearHere(byCell, stageOf, 0));  // our player's cell not known (a load): not taken as clear
	CHECK(QuestRules::ClearHere(byCell, stageOf, 0x25B));
	const StageRule never{ "NEVER", 1 };
	CHECK(!QuestRules::ClearHere(never, stageOf, 0x25B));
}

TEST("quest rules: the College's next quest starts for a friend who was away as MG07 ended")
{
	const auto& rows = QuestRules::STAGE_RULES;
	// MG07 200 starts MG08, whose start-up stage moves the player only while MG07 is below 50: as MG07 ends it never does,
	// so its end is no row, and the friend's own game runs it (its objectives, MG08's start and all)
	CHECK(!QuestRules::StageRuleOf(rows, "MG07", 200));
	// MG08's start-up stage stays one (a session's word ahead of a friend whose MG07 is not there), but for that friend only
	const auto start = QuestRules::StartUpRowOf(rows, "MG08");
	REQUIRE(start);
	const auto mg07 = [](std::uint16_t a_stage) { return [a_stage](std::string_view a_quest) { return QuestRules::SameName(a_quest, "MG07") ? a_stage : std::uint16_t{ 0 }; }; };
	CHECK(!QuestRules::ClearHere(*start, mg07(0), 0x3C));
	CHECK(!QuestRules::ClearHere(*start, mg07(40), 0x3C));
	CHECK(QuestRules::ClearHere(*start, mg07(50), 0x3C));
	CHECK(QuestRules::ClearHere(*start, mg07(200), 0x3C));
}

TEST("quest rules: a stage whose own row is clear here is still judged by its quest's start-up row, until that is clear too")
{
	const auto& rows = QuestRules::STAGE_RULES;
	const auto  row = [&](std::uint16_t a_stage, bool a_started, std::uint16_t a_mg07) {
		return QuestRules::StageRowHere(rows, "MG08", a_stage, a_started, [a_mg07](const QuestRules::StageRule& a_row) {
			return QuestRules::ClearHere(a_row, [a_mg07](std::string_view) { return a_mg07; }, 0x3C);
		});
	};
	REQUIRE(row(10, false, 0));  // MG08 10 would start MG08 with MG07 not begun: the start-up stage moves the player
	CHECK(row(10, false, 0)->stage == 0);
	CHECK(!row(10, false, 200));  // the friend whose MG07 is ended: made at once, wherever the doer is
	CHECK(!row(0, false, 200));
	REQUIRE(row(1, true, 60));  // MG08 1 moves the player while MG07 is not ended
	CHECK(row(1, true, 60)->stage == 1);
	CHECK(!row(1, true, 200));
	CHECK(!row(1, false, 200));
}

TEST("quest rules: the Sanctuary burns for a friend who is not in it, and the next Brotherhood quest starts; in it, the screen is left alone")
{
	const auto& rows = QuestRules::STAGE_RULES;
	const auto  none = [](std::string_view) { return std::uint16_t{ 0 }; };
	const auto  last = QuestRules::StageRowOf(rows, "DB09", 75);
	REQUIRE(last);  // its fire is put on the screen of a player in the Sanctuary: held there
	REQUIRE(last->clear.cell != 0);
	CHECK(QuestRules::ClearHere(*last, none, 0x3C));
	CHECK(!QuestRules::ClearHere(*last, none, last->clear.cell));
	for (const std::uint16_t s : { std::uint16_t{ 1 }, std::uint16_t{ 10 } }) {
		const auto row = QuestRules::StageRowOf(rows, "DB10", s);
		REQUIRE(row);
		CHECK(row->clear.cell == last->clear.cell);
	}
	CHECK(!QuestRules::StageRuleOf(rows, "DB10", 55));  // it takes the fire off the screen: never a hold
	// dropped all the same (our player stayed in the Sanctuary, far from who did it): it owes DB10's start
	const auto owed = QuestRules::OwedOf(QuestRules::STAGE_OWED, "db09", 75);
	REQUIRE(owed.size() == 1);
	CHECK(owed[0].kind == QuestRules::OwedKind::kQuest);
	CHECK(owed[0].what == "DB10");
}

TEST("quest rules: a dropped vision still owes Dragonrend's three words, and nothing else of it")
{
	REQUIRE(QuestRules::StageRuleOf(QuestRules::STAGE_RULES, "MQ206", 70));  // its screen effect is still held
	const auto owed = QuestRules::OwedOf(QuestRules::STAGE_OWED, "MQ206", 70);
	REQUIRE(owed.size() == 3);
	std::set<std::uint32_t> words;
	for (const auto& o : owed) {
		CHECK(o.kind == QuestRules::OwedKind::kWord);
		words.insert(o.form);
	}
	CHECK((words == std::set<std::uint32_t>{ 0x00044251, 0x00044252, 0x00044253 }));  // Joor, Zah, Frul
	CHECK(QuestRules::OwedOf(QuestRules::STAGE_OWED, "MQ206", 60).empty());
	CHECK(QuestRules::OwedOf(QuestRules::STAGE_OWED, "MQ20", 70).empty());
	CHECK(QuestRules::OwedOf(QuestRules::STAGE_OWED, "MQ305", 1).empty());  // a jump ahead for testing, no player's step
	for (const auto& o : QuestRules::STAGE_OWED) {
		CHECK(QuestRules::StageRuleOf(QuestRules::STAGE_RULES, o.editorId, o.stage) == QuestRules::StageVerdict::kMoves);  // only what can be dropped owes
	}
}

TEST("quest rules: a story made here to its end gives what only its object gave, when a later quest needs it, once and to who has none")
{
	const auto blood = QuestRules::HandedBy(QuestRules::HANDED_THINGS, "dlc1vq05", Stage(1, 200));
	REQUIRE(blood.size() == 1);
	CHECK(blood[0].alias == 11);
	CHECK(blood[0].needs == "DLC1VQ06");
	CHECK(blood[0].until == 70);
	CHECK(QuestRules::HandedBy(QuestRules::HANDED_THINGS, "DLC1VQ05", Stage(1, 140)).empty());  // its object still gives it
	CHECK(QuestRules::HandedBy(QuestRules::HANDED_THINGS, "DLC1VQ05", Objective(1, 200, 3)).empty());
	CHECK(QuestRules::HandedBy(QuestRules::HANDED_THINGS, "DLC1VQ05", Completed(1)).size() == 1);  // ended without its stage
	CHECK(QuestRules::HandedBy(QuestRules::HANDED_THINGS, "DLC1VQ05", Failed(1)).size() == 1);
	CHECK(QuestRules::HandedBy(QuestRules::HANDED_THINGS, "DLC1VQ07", Stage(1, 200)).empty());  // the bow: Harkon falls without it
	const auto dragon = QuestRules::HandedBy(QuestRules::HANDED_THINGS, "DA04", Stage(1, 105));  // Septimus dead
	REQUIRE(dragon.size() == 1);
	CHECK(dragon[0].needs == "MQ206");
	CHECK(dragon[0].until == 20);

	CHECK(QuestRules::HandsOver({ .past = true }));
	CHECK(!QuestRules::HandsOver({ .past = false }));                       // a friend ends it now
	CHECK(!QuestRules::HandsOver({ .past = true, .needDone = true }));      // read here already
	CHECK(!QuestRules::HandsOver({ .past = true, .sessionPast = true }));   // the session's word brings them past it
	CHECK(!QuestRules::HandsOver({ .past = true, .has = true }));
	CHECK(!QuestRules::HandsOver({ .past = true, .given = true }));         // DA04 105, then its 200
}

TEST("quest rules: a stand-in the game holds while a quest starts is never handed over, one of its kind is")
{
	using QuestRules::Hand;
	using QuestRules::HandOf;
	CHECK(HandOf(false, false) == Hand::kNothing);
	CHECK(HandOf(true, false) == Hand::kThing);
	CHECK(HandOf(true, true) == Hand::kKind);
}

TEST("quest rules: what is owed is paid for a stage never run here, dropped or passed, and for no other verdict")
{
	using QuestRules::Verdict;
	CHECK(QuestRules::LeavesOwed(Verdict::kFarPast));
	CHECK(QuestRules::LeavesOwed(Verdict::kPassed));  // a save the old rule left without its words
	for (const auto v : { Verdict::kMake, Verdict::kHas, Verdict::kFar, Verdict::kHold, Verdict::kParked, Verdict::kStopped, Verdict::kOwn, Verdict::kNotHere, Verdict::kMissing,
			 Verdict::kNotStarted }) {
		CHECK(!QuestRules::LeavesOwed(v));  // held, it may still be made: paid then, it would be twice
	}
}

TEST("quest rules: an owed word is taught, then unlocked, each asked once, and never one the player has")
{
	using QuestRules::NextWordStep;
	using QuestRules::WordStep;
	CHECK(NextWordStep(false, false, false, false) == WordStep::kTeach);
	CHECK(NextWordStep(false, false, true, false) == WordStep::kWait);
	CHECK(NextWordStep(true, false, true, false) == WordStep::kUnlock);
	CHECK(NextWordStep(true, false, false, false) == WordStep::kUnlock);  // known before, never unlocked
	CHECK(NextWordStep(true, false, true, true) == WordStep::kWait);
	CHECK(NextWordStep(true, true, true, true) == WordStep::kDone);
	CHECK(NextWordStep(true, true, false, false) == WordStep::kDone);
}

TEST("quest rules: an owed next quest is started once: never one that runs, ran, stopped, waits for the host's run or would move our player")
{
	const QuestRules::Here fresh{ .exists = true, .cls = QuestRules::Class::kShared };
	CHECK(QuestRules::StartsOwed(fresh));
	auto here = fresh;
	here.started = true;
	CHECK(!QuestRules::StartsOwed(here));
	here = fresh;
	here.current = 10;  // stopped part way here
	CHECK(!QuestRules::StartsOwed(here));
	here = fresh;
	here.hold = true;
	CHECK(!QuestRules::StartsOwed(here));
	here = fresh;
	here.rule = QuestRules::StageVerdict::kMoves;
	CHECK(!QuestRules::StartsOwed(here));
	here = fresh;
	here.cls = QuestRules::Class::kUntyped;
	CHECK(!QuestRules::StartsOwed(here));
	CHECK(!QuestRules::StartsOwed({}));
	here = fresh;
	here.sessionEnded = true;  // the host's world finished it since: this friend's next step all the same
	CHECK(QuestRules::StartsOwed(here));
}

TEST("quest rules: a stage that moves the player waits for the friend who did it, and is not made from the session's past")
{
	using QuestRules::Verdict;
	QuestRules::Here here{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = 250 };
	here.rule = QuestRules::StageRuleOf(QuestRules::STAGE_RULES, "MQ305", 260);
	REQUIRE(here.rule);
	CHECK(QuestRules::Judge(Stage(0x46EF2, 260), 7, here) == Verdict::kFar);
	CHECK(QuestRules::Judge(Stage(0x46EF2, 260), 0, here) == Verdict::kFarPast);
	here.reporterNear = true;
	CHECK(QuestRules::Judge(Stage(0x46EF2, 260), 7, here) == Verdict::kMake);
	here.rule = QuestRules::StageRuleOf(QuestRules::STAGE_RULES, "MQ305", 200);
	here.reporterNear = false;
	CHECK(QuestRules::Judge(Stage(0x46EF2, 200), 0, here) == Verdict::kPassed);
}

TEST("quest rules: the done bit is trusted only when no quest never run reads a stage done and running quests read their current stage done")
{
	using QuestRules::BitSample;
	std::vector<BitSample> good;
	for (int i = 0; i < 20; ++i) {
		good.push_back({ .running = true, .current = 10, .currentDone = true, .doneCount = 2 });
		good.push_back({ .neverRun = true, .doneCount = 0 });
	}
	good.push_back({ .running = true, .current = 20, .currentDone = false, .doneCount = 1 });  // one just set, not done yet
	CHECK(QuestRules::JudgeBit(good).trusted);
	CHECK(QuestRules::JudgeBit(good).currentChecked == 21);

	auto neverRun = good;
	neverRun.push_back({ .neverRun = true, .doneCount = 1 });
	const auto v = QuestRules::JudgeBit(neverRun);
	CHECK(!v.trusted);
	CHECK(v.neverRunWithDone == 1);

	std::vector<BitSample> notDone;
	for (int i = 0; i < 10; ++i) {
		notDone.push_back({ .running = true, .current = 10, .currentDone = i < 5, .doneCount = 1 });
	}
	CHECK(!QuestRules::JudgeBit(notDone).trusted);
	CHECK(QuestRules::JudgeBit({}).trusted);  // a new game: nothing against it
}

// ---- what a game reports ------------------------------------------------------------------------------------------

TEST("quest view: a change is reported once, not with every poll, and not at all once the session has it")
{
	QuestRules::View view;
	CHECK(view.Offer(Stage(0x10, 10)));
	CHECK(!view.Offer(Stage(0x10, 10)));  // out, not answered yet
	CHECK(view.Outstanding() == 1);
	CHECK(view.Heard(Stage(0x10, 10), true));  // the session's word, from our report: answers it
	CHECK(view.Outstanding() == 0);
	CHECK(!view.Offer(Stage(0x10, 10)));
	CHECK(!view.Heard(Stage(0x10, 10), false));  // nothing new

	CHECK(!view.Offer(Objective(0x10, 1, 0)));  // dormant says nothing
	CHECK(view.Offer(Objective(0x10, 1, 1, 10)));
	CHECK(!view.Offer(Objective(0x10, 1, 1, 10)));
	CHECK(view.Offer(Objective(0x10, 1, 3, 10)));  // further on than the one out
	CHECK(view.Outstanding() == 2);
	CHECK(view.Heard(Objective(0x10, 1, 3, 10), true));  // answers the oldest only: the other is answered on its own
	CHECK(view.Outstanding() == 1);
	CHECK(view.Answered({ 0x10, QuestEntry::kObjective, 1, QuestEntry::kSame }));
	CHECK(view.Outstanding() == 0);
	CHECK(!view.Offer(Objective(0x10, 1, 1, 10)));  // behind the session's word
	CHECK(!view.Offer(Objective(0x10, 1, 3, 10)));
	CHECK(view.Offer(Objective(0x10, 1, 3, 20)));  // the quest moved on, the objective still shown: said again

	CHECK(view.Offer(Stage(0x11, 5)));
	CHECK(!view.Heard(Stage(0x10, 10), false));  // another player's word does not answer ours
	CHECK(view.Heard(Stage(0x11, 5), false));
	CHECK(view.Outstanding() == 2);
	view.Clear();  // a load: the session's word forgotten, ours still out
	CHECK(view.Quests() == 0);
	CHECK(view.Outstanding() == 2);
	CHECK(view.Offer(Stage(0x10, 10)));  // the session's word is asked for again; ours may go meanwhile
	view.ClearAll();
	CHECK(view.Outstanding() == 0);
}

TEST("quest view: what the session would not take stays this game's own and is not offered again; what it had is learnt; busy goes again")
{
	QuestRules::View view;
	// Game A failed the quest first; this game completed it its own way: refused once, never again every poll.
	REQUIRE(view.Offer(Completed(0x10)));
	const auto refused = view.Answered({ 0x10, QuestEntry::kCompleted, 0, QuestEntry::kRefused });
	REQUIRE(refused);
	CHECK(*refused == Completed(0x10));
	CHECK(view.Outstanding() == 0);
	CHECK(view.Kept() == 1);
	for (int poll = 0; poll < 5; ++poll) {
		CHECK(!view.Offer(Completed(0x10)));
	}
	// The book full: an objective kept as ours; one further on is offered once more.
	REQUIRE(view.Offer(Objective(0x20, 1, 1, 10)));
	view.Answered({ 0x20, QuestEntry::kObjective, 1, QuestEntry::kFull });
	CHECK(!view.Offer(Objective(0x20, 1, 1, 10)));
	CHECK(view.Offer(Objective(0x20, 1, 3, 10)));
	// The session had it already: learnt as the session's, not offered again.
	REQUIRE(view.Offer(Stage(0x30, 5)));
	view.Answered({ 0x30, QuestEntry::kStage, 5, QuestEntry::kSame });
	CHECK(view.Known(Stage(0x30, 5)));
	CHECK(!view.Offer(Stage(0x30, 5)));
	// Busy: the report comes back to the caller to send again, and is no longer out.
	REQUIRE(view.Offer(Stage(0x31, 5)));
	const auto busy = view.Answered({ 0x31, QuestEntry::kStage, 5, QuestEntry::kBusy });
	REQUIRE(busy);
	CHECK(view.Offer(Stage(0x31, 5)));
	// An answer to nothing out (the host's snapshot) is nothing of ours; MarkOut makes a resend of it out.
	CHECK(!view.Answered({ 0x40, QuestEntry::kStage, 5, QuestEntry::kBusy }));
	view.MarkOut(Stage(0x40, 5));
	CHECK(!view.Offer(Stage(0x40, 5)));
	// A new session's book (the host's reset): what it refused may be taken now.
	view.Clear();
	CHECK(view.Kept() == 0);
	CHECK(view.Offer(Completed(0x10)));
}

TEST("quest view: at the host's reset a friend's reports out are dropped, so none takes the answer to a report of the new world")
{
	// A friend reported objective 1 and stage 20 of 0x10; the host loaded a save before the server took them, so the
	// server drops both unanswered (heard before the friend said it heard the reset).
	QuestRules::View view;
	REQUIRE(view.Offer(Objective(0x10, 1, 1, 10)));
	REQUIRE(view.Offer(Stage(0x10, 20)));
	CHECK(view.Outstanding() == 2);

	// Kept out (what the reset did before): the same objective in the new world is never offered, a completed one never
	// moves on, so it is lost.
	auto kept = view;
	kept.Clear();
	CHECK(!kept.Offer(Objective(0x10, 1, 1, 10)));

	// Dropped at the reset: the new world's reports go, and each answer is its own report's.
	view.Clear();
	CHECK(view.DropOut() == 2);
	CHECK(view.Outstanding() == 0);
	REQUIRE(view.Offer(Objective(0x10, 1, 1, 10)));
	REQUIRE(view.Offer(Stage(0x10, 20)));
	const auto busy = view.Answered({ 0x10, QuestEntry::kObjective, 1, QuestEntry::kBusy });
	REQUIRE(busy);
	CHECK(*busy == Objective(0x10, 1, 1, 10));
	CHECK(view.Offer(Objective(0x10, 1, 1, 10)));  // busy: sent again, not refused as still out
	const auto same = view.Answered({ 0x10, QuestEntry::kStage, 20, QuestEntry::kSame });
	REQUIRE(same);
	CHECK(*same == Stage(0x10, 20));
	CHECK(view.Outstanding() == 1);
	CHECK(view.DropOut() == 1);
	CHECK(view.DropOut() == 0);
}

TEST("quest view: what this game held when the session's word was new to it (a welcome, the host's reset, a load) is its base, never reported")
{
	// Both players reached stage 20 of 0x10: objective 10 completed, 20 shown, and this friend finished quest 0x11. The
	// host loads a save from before stage 20: the friend's view is cleared and takes its base.
	QuestRules::View view;
	const std::vector<QuestEntry> held{ Objective(0x10, 10, 3, 20), Objective(0x10, 20, 1, 20), Completed(0x11) };
	view.Rebase(held);
	CHECK(view.Based() == 3);
	for (const auto& e : held) {
		CHECK(!view.Offer(e));  // its own past: the host's world never gets it from a poll
	}
	CHECK(!view.Offer(Objective(0x10, 10, 1, 10)));  // behind its base
	// What moves on from it is reported.
	CHECK(view.Offer(Objective(0x10, 20, 3, 20)));
	CHECK(view.Offer(Objective(0x10, 30, 1, 20)));
	CHECK(view.Offer(Stage(0x10, 30)));
	// A new base replaces the old one; ClearAll forgets it.
	view.Rebase(std::vector<QuestEntry>{});
	CHECK(view.Based() == 0);
	view.Rebase(held);
	view.ClearAll();
	CHECK(view.Based() == 0);
}

TEST("quest apart: a friend's quest further on than the session's stays its own until the session gets there; the host's never does")
{
	using QuestRules::Apart;
	QuestRules::View view;
	Apart            apart;
	const std::vector<std::pair<std::uint32_t, std::uint16_t>> at{ { 0x10, 20 }, { 0x11, 5 }, { 0x12, 0 } };
	apart.Rebase(at, T0);
	CHECK(apart.StageOf(0x10) == 20);
	CHECK(apart.StageOf(0x12) == 0);  // at stage 0: not started as far as stages go
	CHECK(apart.Judge(0x13, view, T0) == Apart::Say::kReport);  // a quest not started here at the base
	CHECK(apart.Judge(0x10, view, T0 + 1s) == Apart::Say::kWait);  // the session's word may still be coming
	// The host's world comes in: 0x11 at stage 5 (as here), 0x10 only at stage 10 (the host loaded an older save).
	view.Heard(Stage(0x11, 5), false);
	view.Heard(Stage(0x10, 10), false);
	CHECK(apart.Judge(0x11, view, T0 + 1s) == Apart::Say::kReport);
	CHECK(apart.StageOf(0x11) == 0);  // with the session from now on
	CHECK(apart.Judge(0x10, view, T0 + QuestRules::APART_WAIT - 1ms) == Apart::Say::kWait);
	CHECK(apart.Judge(0x10, view, T0 + QuestRules::APART_WAIT) == Apart::Say::kOwn);
	CHECK(apart.Judge(0x10, view, T0 + QuestRules::APART_WAIT + 1s) == Apart::Say::kOwn);
	CHECK(apart.Quests() == 1);  // said once
	CHECK(apart.LastQuest() == 0x10);
	// The host plays on to stage 20 (or past it): the friend's quest is with the session again.
	view.Heard(Stage(0x10, 25), false);
	CHECK(apart.Judge(0x10, view, T0 + 1min) == Apart::Say::kReport);
	// The host's game takes no quest as apart (its base is empty).
	apart.Rebase({}, T0);
	CHECK(apart.Judge(0x10, QuestRules::View{}, T0 + 1min) == Apart::Say::kReport);
}

// ---- making the session's word here -------------------------------------------------------------------------------

TEST("quest judge: made only where this game shares the quest and is behind; a moving stage waits for its friend near")
{
	using QuestRules::Here;
	using QuestRules::Judge;
	using QuestRules::StageVerdict;
	using QuestRules::Verdict;
	const Here shared{ .exists = true, .cls = QuestRules::Class::kShared };
	CHECK(Judge(Stage(1, 10), 2, shared) == Verdict::kMake);
	CHECK(Judge(Stage(1, 10), 2, Here{}) == Verdict::kMissing);
	CHECK(Judge(Stage(1, 10), 2, Here{ .exists = true, .cls = QuestRules::Class::kRadiant }) == Verdict::kNotHere);
	CHECK(Judge(Stage(1, 10), 2, Here{ .exists = true, .cls = QuestRules::Class::kShared, .has = true }) == Verdict::kHas);
	auto moving = shared;
	moving.rule = StageVerdict::kMoves;
	CHECK(Judge(Stage(1, 10), 2, moving) == Verdict::kFar);
	CHECK(Judge(Stage(1, 10), 0, moving) == Verdict::kFarPast);  // the session's past, no friend doing it now
	moving.reporterNear = true;
	CHECK(Judge(Stage(1, 10), 2, moving) == Verdict::kMake);
	auto own = shared;
	own.rule = StageVerdict::kOwn;
	CHECK(Judge(Stage(1, 10), 2, own) == Verdict::kOwn);
	CHECK(Judge(Objective(1, 10, 1), 2, moving) == Verdict::kNotStarted);  // rows are stages'; an objective needs its quest started
	auto running = moving;
	running.started = true;
	CHECK(Judge(Objective(1, 10, 1), 2, running) == Verdict::kMake);
	CHECK(Judge(Completed(1), 2, shared) == Verdict::kNotStarted);
	CHECK(Judge(Completed(1), 2, running) == Verdict::kMake);
	// A stage below the current one of a quest started here: passed, never set again (its fragment would run twice).
	const Here at30{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = 30 };
	CHECK(Judge(Stage(1, 10), 2, at30) == Verdict::kPassed);
	CHECK(Judge(Stage(1, 40), 2, at30) == Verdict::kMake);
	CHECK(Judge(Stage(1, 10), 0, at30) == Verdict::kPassed);
	CHECK(QuestRules::VerdictName(Verdict::kPassed) == "passed");
}

namespace
{
	// A game for the Maker: which stages are done here, which quests it has and shares, the stage rules, who is near.
	// A quest's current stage is the highest done (or `at`), and it is started once it has one (or is in `started`).
	struct FakeGame
	{
		std::set<std::pair<std::uint32_t, std::uint16_t>> done;
		std::map<std::uint32_t, std::uint8_t>             objectives;  // index -> state, for quest 0x10
		std::set<std::uint32_t>                           missing;
		std::set<std::uint32_t>                           radiant;
		std::set<std::pair<std::uint32_t, std::uint16_t>> moves;
		std::set<std::uint32_t>                           near;
		std::map<std::uint32_t, std::uint16_t>            at;
		std::set<std::uint32_t>                           started;
		std::set<std::uint32_t>                           ended;  // quests the session's word has ended
		bool                                              completed = false;
		std::map<std::uint32_t, QuestRules::StageEnding>  endings;  // by quest
		bool                                              canMove = true;
		std::set<std::pair<std::uint32_t, std::uint16_t>> begins;

		std::uint16_t Current(std::uint32_t a_quest) const
		{
			if (const auto it = at.find(a_quest); it != at.end()) {
				return it->second;
			}
			std::uint16_t current = 0;
			for (const auto& [quest, stage] : done) {
				if (quest == a_quest) {
					current = (std::max)(current, stage);
				}
			}
			return current;
		}

		QuestRules::Here Look(const QuestEntry& a_e, std::uint32_t a_reporter) const
		{
			QuestRules::Here here;
			here.exists = !missing.contains(a_e.questId);
			here.cls = radiant.contains(a_e.questId) ? QuestRules::Class::kRadiant : QuestRules::Class::kShared;
			here.current = Current(a_e.questId);
			here.started = here.current != 0 || started.contains(a_e.questId);
			here.sessionEnded = ended.contains(a_e.questId);
			if (a_e.kind == QuestEntry::kStage) {
				here.has = done.contains({ a_e.questId, a_e.index }) || (a_e.index == here.current && here.current != 0);
				if (moves.contains({ a_e.questId, a_e.index })) {
					here.rule = QuestRules::StageVerdict::kMoves;
				}
				here.begins = begins.contains({ a_e.questId, a_e.index });
				if (const auto it = endings.find(a_e.questId); it != endings.end() && a_e.index > it->second.end &&
																 done.contains({ a_e.questId, it->second.begin }) && !done.contains({ a_e.questId, it->second.end })) {
					here.scene = &it->second;
					here.canMove = canMove;
				}
				if (const auto it = endings.find(a_e.questId); it != endings.end() && it->second.end == a_e.index && !here.has) {
					if (done.contains({ a_e.questId, it->second.begin })) {
						here.ending = &it->second;
						here.canMove = canMove;
					} else {
						here.notBegun = it->second.onlyBegun;
					}
				}
			} else if (a_e.kind == QuestEntry::kObjective) {
				const auto it = objectives.find(a_e.index);
				here.has = !QuestRules::ObjectiveToMake(a_e, it == objectives.end() ? 0 : it->second, here.current, completed).Any();
			} else {
				here.has = completed;
			}
			here.reporterNear = near.contains(a_reporter);
			return here;
		}
		QuestRules::Maker::Look Looker() const
		{
			return [this](const QuestEntry& a_e, std::uint32_t a_r) { return Look(a_e, a_r); };
		}

		// Makes what the maker says, as the game would: a stage done (and current), an objective's state, the end.
		void Made(const QuestEntry& a_e)
		{
			if (a_e.kind == QuestEntry::kStage) {
				done.insert({ a_e.questId, a_e.index });
				at.erase(a_e.questId);
			} else if (a_e.kind == QuestEntry::kObjective) {
				const auto make = QuestRules::ObjectiveToMake(a_e, objectives[a_e.index], Current(a_e.questId), completed);
				auto&      state = objectives[a_e.index];
				if (make.show) {
					state = QuestBook::State(true, 0);  // as the game does: an ended one is open again
				}
				if (make.end != 0 && QuestBook::End(state) == 0) {
					state = QuestBook::State(QuestBook::Shown(state), make.end);
				}
			} else if (a_e.kind == QuestEntry::kCompleted) {
				completed = true;
			}
		}
	};
}

TEST("quest maker: an objective ended here and shown by the session's word is shown and stays ended")
{
	// The game opens an ended objective to show it (+361D40): its end is made again after that.
	const auto done = QuestRules::ObjectiveToMake(Objective(0x10, 20, 3, 150), 2, 150, false);
	CHECK(done.show);
	CHECK(done.end == 1);
	const auto failed = QuestRules::ObjectiveToMake(Objective(0x10, 20, 1, 150), 4, 150, false);  // said shown only
	CHECK(failed.show);
	CHECK(failed.end == 2);
	CHECK(!QuestRules::ObjectiveToMake(Objective(0x10, 20, 3, 150), 3, 150, false).Any());
	CHECK(!QuestRules::ObjectiveToMake(Objective(0x10, 20, 3, 150), 2, 150, true).Any());  // a completed quest takes no command

	FakeGame game;
	game.objectives[20] = 2;
	game.Made(Objective(0x10, 20, 3));
	CHECK(game.objectives[20] == 3);
}

TEST("quest maker: one stage of a quest at a time, in order, the next once the last reads done; other quests go between")
{
	QuestRules::Maker maker;
	FakeGame          game;
	auto              now = T0;
	maker.Add(Stage(0x10, 10), 2, now);
	maker.Add(Stage(0x10, 20), 2, now);
	maker.Add(Stage(0x20, 5), 2, now);
	auto step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kMake);
	CHECK(step->want.entry == Stage(0x10, 10));
	CHECK(!maker.Next(now, game.Looker()));  // the pace: one thing at a time
	now += QuestRules::MAKE_EVERY;
	step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x20, 5));  // 0x10's next waits for its 10 to read done
	now += QuestRules::MAKE_EVERY;
	CHECK(!maker.Next(now, game.Looker()));
	CHECK(maker.InFlight() == 2);
	maker.Done(0x10, 10, now);
	game.done.insert({ 0x10, 10 });
	step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x10, 20));
	CHECK(maker.Size() == 0);
}

TEST("quest maker: a stage this game has already, or a quest it lacks or does not share, is taken out and said, without the pace")
{
	QuestRules::Maker maker;
	FakeGame          game;
	game.done.insert({ 0x10, 10 });
	game.missing.insert(0x30);
	game.radiant.insert(0x40);
	maker.Add(Stage(0x10, 10), 2, T0);
	maker.Add(Stage(0x30, 1), 2, T0);
	maker.Add(Stage(0x40, 1), 2, T0);
	maker.Add(Stage(0x10, 20), 2, T0);
	std::vector<QuestRules::Verdict> verdicts;
	while (const auto step = maker.Next(T0, game.Looker())) {
		verdicts.push_back(step->verdict);
	}
	using V = QuestRules::Verdict;
	CHECK((verdicts == std::vector<V>{ V::kHas, V::kMissing, V::kNotHere, V::kMake }));
}

TEST("quest maker: a stage never read done is given up after STAGE_WAIT and the quest goes on, counted stuck")
{
	QuestRules::Maker maker;
	FakeGame          game;
	maker.Add(Stage(0x10, 10), 2, T0);
	maker.Add(Stage(0x10, 20), 2, T0);
	REQUIRE(maker.Next(T0, game.Looker()));
	CHECK(!maker.Next(T0 + QuestRules::STAGE_WAIT - 1ms, game.Looker()));
	const auto step = maker.Next(T0 + QuestRules::STAGE_WAIT, game.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x10, 20));
	CHECK(maker.Stuck() == 1);
	REQUIRE(maker.LastStuck());
	CHECK(*maker.LastStuck() == Stage(0x10, 10));
}

TEST("quest maker: a quest's objectives and end wait for its stages and SETTLE, then are made if still behind")
{
	QuestRules::Maker maker;
	FakeGame          game;
	auto              now = T0;
	maker.Add(Stage(0x10, 10), 2, now);
	maker.Add(Objective(0x10, 1, 1, 10), 2, now);
	maker.Add(Objective(0x10, 2, 1, 10), 2, now);
	maker.Add(Completed(0x10), 2, now);
	REQUIRE(maker.Next(now, game.Looker())->want.entry == Stage(0x10, 10));
	now += 1s;
	maker.Done(0x10, 10, now);
	game.done.insert({ 0x10, 10 });
	game.objectives[1] = 1;  // the stage's own fragment showed objective 1
	CHECK(!maker.Next(now + QuestRules::SETTLE - 1ms, game.Looker()));
	now += QuestRules::SETTLE;
	auto step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kHas);  // objective 1: the fragment did it
	step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kMake);
	CHECK(step->want.entry == Objective(0x10, 2, 1, 10));
	now += QuestRules::MAKE_EVERY;
	step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Completed(0x10));
}

TEST("quest maker: a moving stage waits for the friend who did it to be near, holding its quest's later stages, not other quests")
{
	QuestRules::Maker maker;
	FakeGame          game;
	game.moves.insert({ 0x10, 50 });
	auto now = T0;
	maker.Add(Stage(0x10, 50), 2, now);
	maker.Add(Stage(0x10, 60), 2, now);
	maker.Add(Stage(0x20, 1), 2, now);
	auto step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x20, 1));
	now += QuestRules::MAKE_EVERY;
	CHECK(!maker.Next(now, game.Looker()));
	CHECK(maker.Held(game.Looker(), now) == 1);
	game.near.insert(2);
	step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x10, 50));

	// The same stage from the session's past (a join, a load: nobody did it now) is not made at all.
	QuestRules::Maker past;
	FakeGame          far;
	far.moves.insert({ 0x10, 50 });
	past.Add(Stage(0x10, 50), 0, T0);
	past.Add(Stage(0x10, 60), 0, T0);
	step = past.Next(T0, far.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kFarPast);
	CHECK(!past.Next(T0, far.Looker()));  // 60 would start the quest: the past may still say it ended (PAST_SETTLE)
	step = past.Next(T0 + QuestRules::PAST_SETTLE, far.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x10, 60));
}

TEST("quest maker: a moving stage's nearness is the friend's as its word came, not where the stage has since taken them")
{
	// The friend was beside ours when they set 50 (near at the step); by the time it is judged here the stage has moved
	// their stand-in to its destination (not near now). It is made: the friends who were with them go with them.
	QuestRules::Maker maker;
	FakeGame          game;
	game.moves.insert({ 0x10, 50 });
	maker.Add(Stage(0x10, 50), 2, T0, true);
	maker.Add(Stage(0x10, 60), 2, T0, true);
	auto step = maker.Next(T0 + 1s, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kMake);
	CHECK(step->want.entry == Stage(0x10, 50));
	CHECK(maker.TakeHeld().empty());

	// Not near at the step, near now (the friend walked over): made too.
	QuestRules::Maker later;
	FakeGame          walked;
	walked.moves.insert({ 0x10, 50 });
	later.Add(Stage(0x10, 50), 2, T0, false);
	CHECK(!later.Next(T0, walked.Looker()));
	walked.near.insert(2);
	step = later.Next(T0 + 10s, walked.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kMake);

	// A newer word on the same stage from another friend takes that friend's nearness.
	QuestRules::Maker other;
	FakeGame          none;
	none.moves.insert({ 0x10, 50 });
	other.Add(Stage(0x10, 50), 2, T0, true);
	other.Add(Stage(0x10, 50), 3, T0, false);
	CHECK(!other.Next(T0, none.Looker()));
	CHECK(other.Held(none.Looker(), T0) == 1);
}

TEST("quest endings: each ends a scene the player is held in, both its stages rows of their own")
{
	for (const auto& e : QuestRules::ENDINGS) {
		CHECK(e.begin < e.end);
		CHECK(QuestRules::StageRuleOf(QuestRules::STAGE_RULES, e.editorId, e.begin) == QuestRules::StageVerdict::kMoves);
		CHECK(QuestRules::StageRuleOf(QuestRules::STAGE_RULES, e.editorId, e.end) == QuestRules::StageVerdict::kMoves);
		CHECK(QuestRules::EndingOf(e.editorId, e.end) == &e);
		CHECK(QuestRules::EndingOf(e.editorId, e.begin) == nullptr);
		CHECK(QuestRules::BeginsScene(e.editorId, e.begin, QuestRules::StageEffect::kMove, false));
		CHECK(!QuestRules::BeginsScene(e.editorId, e.end, QuestRules::StageEffect::kMove, false));
	}
	CHECK(QuestRules::EndingOf("TG05", 60)->quiet > std::chrono::seconds{ 165 });  // its scene has no stage of TG05
	CHECK(QuestRules::BeginsScene("TG08A", 55, QuestRules::StageEffect::kControls, false));
	CHECK(!QuestRules::BeginsScene("DA14", 200, QuestRules::StageEffect::kMove, false));  // "come with me": a late friend is brought along
	CHECK(QuestRules::EndingOf("TG05", 60)->onlyBegun);  // the box in the ruin sets 50 whatever stage the quest is at
	CHECK(!QuestRules::BeginsScene("MQ301", 10, QuestRules::StageEffect::kScreen, true));  // a later stage would start the quest and run it
	CHECK(QuestRules::EndingOf("mq305", 260) != nullptr);
	CHECK(QuestRules::EndingOf("MQ201", 100) == nullptr);  // takes all the player carries
}

TEST("quest maker: what ends a scene our player was put in here is made at last, a far friend's, a friend's who left, the session's past")
{
	constexpr auto ENDING_QUIET = QuestRules::StageEnding{}.quiet;
	using QuestRules::Verdict;
	const auto held = [] {
		FakeGame game;
		game.moves = { { 0x10, 50 }, { 0x10, 60 } };
		game.endings[0x10] = { "", 50, 60 };
		game.done.insert({ 0x10, 50 });
		game.canMove = false;
		return game;
	};
	for (const std::uint32_t reporter : { 2u, 3u, 0u }) {
		QuestRules::Maker maker;
		auto              game = held();
		maker.Add(Stage(0x10, 60), reporter, T0);
		maker.Add(Stage(0x10, 70), reporter, T0);
		CHECK(!maker.Next(T0, game.Looker()));
		if (reporter == 3) {
			maker.Left(3);
		}
		CHECK(!maker.Next(T0 + ENDING_QUIET - 1ms, game.Looker()));  // their own scene may be on yet
		CHECK(maker.Held(game.Looker(), T0 + ENDING_QUIET - 1ms) == 1);
		auto step = maker.Next(T0 + ENDING_QUIET, game.Looker());
		REQUIRE(step);
		CHECK(step->verdict == Verdict::kMake);
		CHECK(step->release == QuestRules::Maker::Release::kEnds);
		CHECK(step->want.entry == Stage(0x10, 60));
	}

	// A friend near, our player free to move: once our own scene had the time to take the controls.
	QuestRules::Maker near;
	auto              with = held();
	with.near.insert(2);
	with.canMove = true;
	near.Add(Stage(0x10, 60), 2, T0);
	CHECK(!near.Next(T0, with.Looker()));
	CHECK(!near.Next(T0 + QuestRules::ENDING_SETTLE - 1ms, with.Looker()));
	auto step = near.Next(T0 + QuestRules::ENDING_SETTLE, with.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);

	// ... and it takes them in that time: not in the middle of it.
	QuestRules::Maker just;
	just.Add(Stage(0x10, 60), 2, T0);
	CHECK(!just.Next(T0, with.Looker()));
	with.canMove = false;
	CHECK(!just.Next(T0 + QuestRules::ENDING_SETTLE, with.Looker()));
	CHECK(!just.Next(T0 + ENDING_QUIET - 1ms, with.Looker()));
	// ... and never gives them back: made at last, the friend near too.
	step = just.Next(T0 + ENDING_QUIET, with.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);
	CHECK(step->release == QuestRules::Maker::Release::kEnds);

	// A friend near whose scene began before ours: not in the middle of ours, which ends itself; its later stages wait.
	QuestRules::Maker behind;
	with.canMove = false;
	behind.Add(Stage(0x10, 60), 2, T0, true);
	behind.Add(Stage(0x10, 70), 2, T0, true);
	CHECK(!behind.Next(T0, with.Looker()));
	CHECK(!behind.Next(T0 + 20s, with.Looker()));
	with.done.insert({ 0x10, 60 });  // our own scene's end
	step = behind.Next(T0 + 21s, with.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kHas);
	step = behind.Next(T0 + 22s, with.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);
	CHECK(step->want.entry == Stage(0x10, 70));

	// Never begun here: given up as ever, the past at once.
	auto never = held();
	never.done.clear();
	never.started.insert(0x10);
	QuestRules::Maker far;
	far.Add(Stage(0x10, 60), 2, T0);
	CHECK(!far.Next(T0, never.Looker()));
	step = far.Next(T0 + QuestRules::FAR_WAIT, never.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kFarPast);
	QuestRules::Maker past;
	past.Add(Stage(0x10, 60), 0, T0);
	step = past.Next(T0, never.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kFarPast);
}

TEST("quest maker: a scene still on here is not cut short by the stage that ends it, and a player who can move is not moved")
{
	constexpr auto ENDING_QUIET = QuestRules::StageEnding{}.quiet;
	using QuestRules::Verdict;
	FakeGame game;
	game.moves = { { 0x10, 50 }, { 0x10, 60 } };
	game.endings[0x10] = { "", 50, 60 };
	game.done.insert({ 0x10, 50 });
	game.canMove = false;

	// its own quest moves on: the wait begins again
	QuestRules::Maker maker;
	maker.Add(Stage(0x10, 60), 2, T0);
	CHECK(!maker.Next(T0, game.Looker()));
	game.done.insert({ 0x10, 55 });
	CHECK(!maker.Next(T0 + ENDING_QUIET, game.Looker()));
	CHECK(!maker.Next(T0 + 2 * ENDING_QUIET - 1ms, game.Looker()));
	// a pause is no time of the scene's
	maker.NotPlayed(300s, T0 + 2 * ENDING_QUIET + 300s - 1ms);
	CHECK(!maker.Next(T0 + 2 * ENDING_QUIET + 300s - 1ms, game.Looker()));
	auto step = maker.Next(T0 + 2 * ENDING_QUIET + 300s, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);

	// its own scene ended it meanwhile: nothing to make
	QuestRules::Maker own;
	own.Add(Stage(0x10, 60), 2, T0);
	CHECK(!own.Next(T0, game.Looker()));
	game.done.insert({ 0x10, 60 });
	step = own.Next(T0 + 1s, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kHas);
	game.done.erase({ 0x10, 60 });

	// they can move again: given up, not moved
	game.canMove = true;
	QuestRules::Maker free;
	free.Add(Stage(0x10, 60), 2, T0);
	CHECK(!free.Next(T0, game.Looker()));
	step = free.Next(T0 + ENDING_QUIET, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kFarPast);
	CHECK(step->release == QuestRules::Maker::Release::kWaited);
}

TEST("quest maker: a scene's own quiet counts, and one that may still begin here is not ended for a player who never began it")
{
	using QuestRules::Verdict;
	FakeGame game;
	game.moves = { { 0x10, 50 }, { 0x10, 60 } };
	game.endings[0x10] = { "", 50, 60, 240s, true };
	game.done.insert({ 0x10, 50 });
	game.canMove = false;
	QuestRules::Maker slow;
	slow.Add(Stage(0x10, 60), 2, T0);
	CHECK(!slow.Next(T0, game.Looker()));
	CHECK(!slow.Next(T0 + 240s - 1ms, game.Looker()));
	auto step = slow.Next(T0 + 240s, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);

	game.done.clear();
	game.started.insert(0x10);
	game.canMove = true;
	game.near.insert(2);
	QuestRules::Maker with;
	with.Add(Stage(0x10, 60), 2, T0, true);
	with.Add(Stage(0x10, 70), 2, T0, true);
	step = with.Next(T0, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kFarPast);
	CHECK(step->release == QuestRules::Maker::Release::kNotBegun);
	step = with.Next(T0 + 1s, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);
	CHECK(step->want.entry == Stage(0x10, 70));
	// one that never begins again is made for who is near, begun here or not
	game.endings[0x10].onlyBegun = false;
	QuestRules::Maker other;
	other.Add(Stage(0x10, 60), 2, T0, true);
	step = other.Next(T0, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);
}

TEST("quest maker: a stage that begins a scene is made with the friend near as they do it, or not at all")
{
	using QuestRules::Verdict;
	FakeGame game;
	game.started.insert(0x10);
	game.moves = { { 0x10, 50 } };
	game.begins = game.moves;
	QuestRules::Maker far;
	far.Add(Stage(0x10, 50), 2, T0);
	far.Add(Stage(0x10, 70), 2, T0);
	auto step = far.Next(T0, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kFarPast);
	CHECK(step->release == QuestRules::Maker::Release::kBegins);
	game.near.insert(2);  // they come up a moment later: not made any more
	step = far.Next(T0 + 1s, game.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x10, 70));

	// near as they did it
	game.near.clear();
	QuestRules::Maker with;
	with.Add(Stage(0x10, 50), 2, T0, true);
	step = with.Next(T0, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);
}

TEST("quest play time: a pause, a load and a window put aside are none of it, a slow frame is")
{
	QuestRules::PlayTime play;
	CHECK(play.Frame(T0, false) == 0s);
	CHECK(play.Frame(T0 + 16ms, false) == 0s);
	CHECK(play.Frame(T0 + 1016ms, false) == 0s);         // a slow frame
	CHECK(play.Frame(T0 + 1116ms, true) == 100ms);       // a menu that pauses
	CHECK(play.Frame(T0 + 61116ms, true) == 60s);        // ... and a load begun in it
	CHECK(play.Frame(T0 + 91116ms, false) == 28s);       // no frames for 30 s, two of them counted
	CHECK(play.Frame(T0 + 91132ms, false) == 0s);
}

TEST("quest near friends: a word that comes in a load, or after it, finds who was near before it")
{
	const auto near = [](std::uint32_t a_id) { return a_id == 2; };
	const auto with = [&] {
		QuestRules::NearFriends friends;
		friends.Join(2);
		friends.Join(3);
		friends.Count(T0, false);
		friends.See(near);
		return friends;
	};
	// read near, a load, their word 6 s into it, our first frame after 8 s
	auto friends = with();
	CHECK(friends.Lately(2));
	CHECK(!friends.Lately(3));                                   // never near
	CHECK(friends.Count(T0 + 6s, true) == 6s);                   // the word
	CHECK(friends.Lately(2));
	CHECK(friends.Count(T0 + 8s, true) == 2s);                   // the last of the load
	CHECK(friends.Count(T0 + 8016ms, false) == 0s);              // the first frame
	CHECK(friends.Lately(2));
	CHECK(friends.Count(T0 + 10s, false) == 0s);
	CHECK(friends.Count(T0 + 12s, false) == 0s);
	CHECK(friends.Lately(2));                                    // 4 s of play
	friends.Count(T0 + 13900ms, false);
	CHECK(!friends.Lately(2));                                   // more than 5
	// no frame at all for a while, and the word in the first one after
	friends = with();
	CHECK(friends.Count(T0 + 30s, false) == 28s);
	CHECK(friends.Lately(2));
	// the word judged with the load not counted
	friends = with();
	CHECK(friends.Lately(2));
	friends.Leave(2);
	CHECK(!friends.Lately(2));
	// another session: the time between is no play of it
	friends.Clear();
	CHECK(friends.Count(T0 + 600s, false) == 0s);
	CHECK(!friends.Lately(2));
}

TEST("quest maker: a word heard in a load is not moved on past now")
{
	FakeGame game;
	game.moves = { { 0x10, 50 } };
	QuestRules::Maker maker;
	maker.Add(Stage(0x10, 50), 2, T0 + 6s);
	maker.NotPlayed(8s, T0 + 8s);  // the whole load, heard near its end
	CHECK(!maker.Next(T0 + 8s, game.Looker()));
	CHECK(!maker.Next(T0 + 8s + QuestRules::FAR_WAIT - 1ms, game.Looker()));
	const auto step = maker.Next(T0 + 8s + QuestRules::FAR_WAIT, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kFarPast);
	CHECK(step->want.came == T0 + 6s);  // when it was heard, for what else was heard since
}

TEST("quest maker: a quest's later stages wait for our player's own scene in it to end, as long as the scene's end would")
{
	using QuestRules::Verdict;
	FakeGame game;
	game.moves = { { 0x10, 50 }, { 0x10, 60 } };
	game.endings[0x10] = { "", 50, 60, 240s, true };
	game.done.insert({ 0x10, 50 });
	game.canMove = false;
	game.near.insert(2);
	QuestRules::Maker maker;
	maker.Add(Stage(0x10, 200), 2, T0, true);
	maker.Add(Stage(0x20, 10), 2, T0, true);  // another quest goes on
	auto step = maker.Next(T0, game.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x20, 10));
	const auto held = maker.TakeHeld();
	REQUIRE(held.size() == 1);
	CHECK(held[0].behind);
	CHECK(!maker.Next(T0 + 100s, game.Looker()));
	game.done.insert({ 0x10, 60 });  // the scene's own end
	game.canMove = true;
	step = maker.Next(T0 + 165s, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);
	CHECK(step->want.entry == Stage(0x10, 200));

	// a scene that never ends holds it no longer than that; one our player can move in does not
	game.done.erase({ 0x10, 60 });
	game.canMove = false;
	QuestRules::Maker stuck;
	stuck.Add(Stage(0x10, 200), 2, T0);
	CHECK(!stuck.Next(T0, game.Looker()));
	CHECK(!stuck.Next(T0 + 240s - 1ms, game.Looker()));
	step = stuck.Next(T0 + 240s, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);
	game.canMove = true;
	QuestRules::Maker free;
	free.Add(Stage(0x10, 200), 2, T0);
	step = free.Next(T0, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kMake);
}

TEST("quests: a script does not set off again a quest that is over here, for the stage that was left out")
{
	// "Speaking With Silence", brought to its end by a friend's word without the scene in the ruin (50): the box there sets it yet
	const auto over = [](std::string_view a_name, std::uint16_t a_stage, const QuestRules::EndedQuest& a_quest) { return QuestRules::SetsOffAgain(QuestRules::STAGE_RULES, a_name, a_stage, a_quest); };
	const QuestRules::EndedQuest ended{ .shared = true, .runs = false, .ended = true, .current = 200, .stageDone = false };
	CHECK(over("TG05", 50, ended));
	CHECK(over("tg05", 60, ended));
	auto other = ended;
	other.runs = true;  // still on: its own scene is the player's
	CHECK(!over("TG05", 50, other));
	other = ended;
	other.ended = false;  // never begun, or stopped part way: a script may start it
	CHECK(!over("TG05", 50, other));
	other = ended;
	other.stageDone = true;  // played here: the game's own business
	CHECK(!over("TG05", 50, other));
	other = ended;
	other.shared = false;  // a job that comes again
	CHECK(!over("TG05", 50, other));
	other = ended;
	other.current = 50;  // ended at that very stage or before it: not left out below the end
	CHECK(!over("TG05", 50, other));
	CHECK(!over("TG05", 45, ended));  // no row: it was made here, or is of a branch not taken
}

TEST("quest endings: the scene a player may be in is the one begun and not ended here")
{
	const auto on = [](std::set<std::uint16_t> a_done) { return QuestRules::SceneOn("tg05", [&](std::uint16_t a_s) { return a_done.contains(a_s); }); };
	CHECK(on({}) == nullptr);
	CHECK(on({ 45 }) == nullptr);
	CHECK(on({ 45, 50 }) == QuestRules::EndingOf("TG05", 60));
	CHECK(on({ 50, 60 }) == nullptr);
	CHECK(QuestRules::SceneOn("MQ101", [](std::uint16_t) { return true; }) == nullptr);
}

TEST("quest maker: a minute in a menu does not give up a stage held for a far friend")
{
	FakeGame game;
	game.moves = { { 0x10, 50 } };
	QuestRules::Maker maker;
	maker.Add(Stage(0x10, 50), 2, T0);
	CHECK(!maker.Next(T0, game.Looker()));
	maker.NotPlayed(90s, T0 + 90s);
	CHECK(!maker.Next(T0 + 90s, game.Looker()));  // they had no time to come near
	CHECK(!maker.Next(T0 + 90s + QuestRules::FAR_WAIT - 1ms, game.Looker()));
	const auto step = maker.Next(T0 + 90s + QuestRules::FAR_WAIT, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kFarPast);
	CHECK(step->release == QuestRules::Maker::Release::kWaited);
}

TEST("quest maker: a stage held for a far friend is given up after FAR_WAIT, or when they leave, and its quest goes on")
{
	QuestRules::Maker maker;
	FakeGame          game;
	game.moves.insert({ 0x10, 50 });
	game.moves.insert({ 0x20, 7 });
	auto now = T0;
	maker.Add(Stage(0x10, 50), 2, now);
	maker.Add(Stage(0x10, 60), 2, now);
	maker.Add(Stage(0x20, 7), 3, now);
	maker.Add(Stage(0x20, 8), 3, now);
	CHECK(!maker.Next(now, game.Looker()));
	const auto held = maker.TakeHeld();
	REQUIRE(held.size() == 2);  // each said once
	CHECK(held[0].entry == Stage(0x10, 50));
	CHECK(held[1].entry == Stage(0x20, 7));
	CHECK(!maker.Next(now + 1s, game.Looker()));
	CHECK(maker.TakeHeld().empty());

	// player 3 leaves: 0x20's 7 is given up (not made), its 8 goes on
	maker.Left(3);
	now += 1s;
	auto step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kFarPast);
	CHECK(step->release == QuestRules::Maker::Release::kLeft);
	CHECK(step->want.entry == Stage(0x20, 7));
	step = maker.Next(now, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kMake);
	CHECK(step->want.entry == Stage(0x20, 8));
	maker.Done(0x20, 8, now);

	// player 2 stays far: 0x10's 50 is held until FAR_WAIT, then given up, and its 60 is made
	CHECK(!maker.Next(T0 + QuestRules::FAR_WAIT - 1ms, game.Looker()));
	step = maker.Next(T0 + QuestRules::FAR_WAIT, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kFarPast);
	CHECK(step->release == QuestRules::Maker::Release::kWaited);
	CHECK(step->want.entry == Stage(0x10, 50));
	step = maker.Next(T0 + QuestRules::FAR_WAIT, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kMake);
	CHECK(step->want.entry == Stage(0x10, 60));
	CHECK(maker.Size() == 0);

	// Left for a friend with nothing held, or for player 0, changes nothing.
	QuestRules::Maker quiet;
	quiet.Add(Stage(0x30, 1), 2, T0);
	quiet.Left(0);
	quiet.Left(9);
	step = quiet.Next(T0, game.Looker());
	REQUIRE(step);
	CHECK(step->verdict == QuestRules::Verdict::kMake);
}

namespace
{
	// Runs the maker until it has nothing more due, a stage's fragment run by a_fragment as the game would; returns
	// every step's verdict with its entry, in order.
	std::vector<std::pair<QuestRules::Verdict, QuestEntry>> RunMaker(QuestRules::Maker& a_maker, FakeGame& a_game, Clock::time_point& a_now,
		const std::function<void(const QuestEntry&, FakeGame&)>& a_fragment = {})
	{
		std::vector<std::pair<QuestRules::Verdict, QuestEntry>> out;
		for (int tick = 0; tick < 400 && a_maker.Size() != 0; ++tick) {
			a_now += 100ms;
			while (const auto step = a_maker.Next(a_now, a_game.Looker())) {
				out.emplace_back(step->verdict, step->want.entry);
				if (step->verdict != QuestRules::Verdict::kMake) {
					continue;
				}
				a_game.Made(step->want.entry);
				if (step->want.entry.kind == QuestEntry::kStage) {
					if (a_fragment) {
						a_fragment(step->want.entry, a_game);
					}
					a_maker.Done(step->want.entry.questId, step->want.entry.index, a_now);
				}
			}
		}
		return out;
	}
}

TEST("quest maker: an objective a later stage's own script withdrew is not shown again, catching up or after a load")
{
	// Stage 10 shows objective 10; stage 15's fragment withdraws it (SetObjectiveDisplayed(10, false)) and shows 15. The
	// session's book keeps 10 as shown at stage 10, and 15 as shown at 15.
	const auto fragments = [](const QuestEntry& a_stage, FakeGame& a_game) {
		if (a_stage.index == 10) {
			a_game.objectives[10] = 1;
		} else if (a_stage.index == 15) {
			a_game.objectives[10] = 0;
			a_game.objectives[15] = 1;
		}
	};
	const std::vector<QuestEntry> book{ Stage(0x10, 10), Stage(0x10, 15), Objective(0x10, 10, 1, 10), Objective(0x10, 15, 1, 15) };
	using V = QuestRules::Verdict;

	// A game catching up makes both stages; their fragments do the objectives; objective 10 stays withdrawn.
	QuestRules::Maker maker;
	FakeGame          game;
	auto              now = T0;
	for (const auto& e : book) {
		maker.Add(e, 0, now);
	}
	auto steps = RunMaker(maker, game, now, fragments);
	for (const auto& [verdict, entry] : steps) {
		CHECK(!(verdict == V::kMake && entry.kind == QuestEntry::kObjective));
	}
	CHECK(game.objectives[10] == 0);
	CHECK(game.objectives[15] == 1);

	// The same game loads (or rejoins) and hears the whole book again: nothing is made, objective 10 stays withdrawn.
	for (const auto& e : book) {
		maker.Add(e, 0, now);
	}
	steps = RunMaker(maker, game, now, fragments);
	REQUIRE(steps.size() == 4);
	for (const auto& [verdict, entry] : steps) {
		CHECK(verdict != V::kMake);
	}
	CHECK(game.objectives[10] == 0);

	// An objective a script (not a stage) showed at the stage this game is at is still made: the class is withdrawn ones.
	maker.Add(Objective(0x10, 16, 1, 15), 2, now);
	steps = RunMaker(maker, game, now);
	REQUIRE(steps.size() == 1);
	CHECK(steps[0].first == V::kMake);
	CHECK(game.objectives[16] == 1);
	// ... and its end, whatever stage it was read at.
	maker.Add(Objective(0x10, 15, 2, 12), 2, now);
	steps = RunMaker(maker, game, now);
	REQUIRE(steps.size() == 1);
	CHECK(steps[0].first == V::kMake);
	CHECK(game.objectives[15] == 3);
}

TEST("quest maker: after a load, stages below the game's current one are never set again, whatever the done bit reads")
{
	// The game loaded a save at stage 30 of 0x10 (the done bit not trusted, no stage seen set since the load) and an
	// allow-repeat quest 0x11 at 5. The session's book holds 10, 20, 30 and 40 of 0x10 and 1, 5 of 0x11.
	QuestRules::Maker maker;
	FakeGame          game;
	game.at[0x10] = 30;
	game.at[0x11] = 5;
	auto now = T0;
	for (const auto stage : { 10, 20, 30, 40 }) {
		maker.Add(Stage(0x10, static_cast<std::uint16_t>(stage)), 0, now);
	}
	maker.Add(Stage(0x11, 1), 0, now);
	maker.Add(Stage(0x11, 5), 0, now);
	const auto steps = RunMaker(maker, game, now);
	using V = QuestRules::Verdict;
	const std::vector<std::pair<V, QuestEntry>> want{ { V::kPassed, Stage(0x10, 10) }, { V::kPassed, Stage(0x10, 20) }, { V::kHas, Stage(0x10, 30) },
		{ V::kMake, Stage(0x10, 40) }, { V::kPassed, Stage(0x11, 1) }, { V::kHas, Stage(0x11, 5) } };
	CHECK(steps == want);
}

TEST("quest maker: a newer word on a waiting objective joins it; past MAX_WANTS a new one is dropped; Clear forgets all")
{
	QuestRules::Maker maker;
	maker.Add(Objective(0x10, 1, 1), 2, T0);
	maker.Add(Objective(0x10, 1, 2), 3, T0);
	REQUIRE(maker.Size() == 1);
	CHECK(maker.Wants().front().entry.value == 3);
	CHECK(maker.Wants().front().reporter == 3);
	for (std::size_t i = 1; i < QuestRules::MAX_WANTS; ++i) {
		REQUIRE(maker.Add(Stage(0x20, static_cast<std::uint16_t>(i)), 2, T0));
	}
	CHECK(!maker.Add(Stage(0x30, 1), 2, T0));
	CHECK(maker.Dropped() == 1);
	maker.Clear();
	CHECK(maker.Size() == 0);
	CHECK(maker.InFlight() == 0);
}

TEST("quest guard: a stage made here that moved our player is said once; a still player, or a jump after the watch, is not")
{
	QuestRules::MoveGuard guard;
	const QuestRules::Place riverwood{ 0x3C, 1000, 2000, 0 };
	guard.Made(Stage(0x10, 30), riverwood, T0);
	CHECK(!guard.Check({ 0x3C, 1500, 2100, 0 }, T0 + 1s));  // walked a little
	const auto moved = guard.Check({ 0x3C, 9000, 2000, 0 }, T0 + 2s);
	REQUIRE(moved);
	CHECK(*moved == Stage(0x10, 30));
	CHECK(!guard.Check({ 0x1A26F, 0, 0, 0 }, T0 + 2s));  // said once
	CHECK(guard.Moves() == 1);

	guard.Made(Stage(0x10, 40), riverwood, T0);
	CHECK(guard.Check({ 0x1A26F, 1000, 2000, 0 }, T0 + 1s));  // another space, however near
	guard.Made(Stage(0x10, 50), riverwood, T0);
	CHECK(!guard.Check(riverwood, T0 + QuestRules::MOVE_WATCH));
	CHECK(!guard.Check({ 0x1A26F, 0, 0, 0 }, T0 + QuestRules::MOVE_WATCH + 1s));  // the watch was over
	CHECK(guard.Moves() == 2);
}

TEST("quest snapshot: quest by quest, stages ascending and once each, then the objectives shown, then the end")
{
	std::vector<QuestRules::QuestRead> reads;
	reads.push_back({ .questId = 0x20, .current = 30, .done = { 30, 10, 10, 20 }, .objectives = { { 2, 0 }, { 1, 3 } }, .completed = true });
	reads.push_back({ .questId = 0x10, .done = { 5 }, .objectives = {}, .failed = true });
	reads.push_back({ .questId = 0xFF000001, .done = { 5 } });  // runtime: never said
	const auto out = QuestRules::Snapshot(reads);
	const std::vector<QuestEntry> want{ Stage(0x10, 5), Failed(0x10), Stage(0x20, 10), Stage(0x20, 20), Stage(0x20, 30), Objective(0x20, 1, 3, 30), Completed(0x20) };
	CHECK(out == want);
}

TEST("quest end: the engine marks a failed quest completed too, and it is said as failed, never as completed")
{
	using QuestRules::QuestRead;
	CHECK(QuestRules::ObjectivesAndEnd(QuestRead{ .questId = 0x10, .completed = true, .failed = true }) == std::vector<QuestEntry>{ Failed(0x10) });
	CHECK(QuestRules::ObjectivesAndEnd(QuestRead{ .questId = 0x10, .failed = true }) == std::vector<QuestEntry>{ Failed(0x10) });
	CHECK(QuestRules::ObjectivesAndEnd(QuestRead{ .questId = 0x10, .completed = true }) == std::vector<QuestEntry>{ Completed(0x10) });
	CHECK(QuestRules::ObjectivesAndEnd(QuestRead{ .questId = 0x10 }).empty());

	// One failed here from the session's word is not said back: the end the poll reads is the one the word holds.
	QuestRules::View view;
	view.Heard(Failed(0x10), false);
	for (const auto& entry : QuestRules::ObjectivesAndEnd(QuestRead{ .questId = 0x10, .completed = true, .failed = true })) {
		CHECK(!view.Offer(entry));
	}
}

TEST("quest failed: a friend's failing now shows the game's notice; the session's past does not; one ended here is kept")
{
	using QuestRules::FailWay;
	CHECK(QuestRules::HowToFail(false, false, 2) == FailWay::kTold);
	CHECK(QuestRules::HowToFail(false, false, 0) == FailWay::kQuiet);
	CHECK(QuestRules::HowToFail(true, false, 2) == FailWay::kKept);
	CHECK(QuestRules::HowToFail(true, true, 0) == FailWay::kKept);
	CHECK(QuestRules::HowToFail(false, true, 2) == FailWay::kKept);
}

// ---- the server ---------------------------------------------------------------------------------------------------

TEST("server: a quest's news goes to every game, its reporter's too; what it had goes back to the reporter alone, answered")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(2, Report({ Stage(0x0001F0A1, 10), Objective(0x0001F0A1, 10, 1) }));
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 } }) {
		const auto heard = EntriesIn(f.fake->TakeThrough(peer, Type(MT::kRemoteQuests)));
		REQUIRE(heard.size() == 2);
		CHECK(heard[0].first == 2);
		CHECK(heard[0].second == Stage(0x0001F0A1, 10));
		CHECK(heard[1].second == Objective(0x0001F0A1, 10, 1));
	}
	// Ada's game did the same stage at the same moment, and one new: the same is answered to Ada alone.
	f.fake->Deliver(1, Report({ Stage(0x0001F0A1, 10), Stage(0x0001F0A1, 20), Stage(0xFF000001, 1) }));
	REQUIRE(f.fake->Settle());
	const auto toA = f.fake->Take(1);
	const auto newsA = EntriesIn(toA);
	REQUIRE(newsA.size() == 1);
	CHECK(newsA[0].second == Stage(0x0001F0A1, 20));
	CHECK(newsA[0].first == 1);
	const auto answers = EntriesIn(toA, MT::kQuestAnswer);
	REQUIRE(answers.size() == 2);
	CHECK(answers[0].second.questId == 0x0001F0A1);
	CHECK(answers[0].second.value == QuestEntry::kSame);
	CHECK(answers[1].second.value == QuestEntry::kRefused);
	const auto toB = f.fake->Take(2);
	CHECK(EntriesIn(toB).size() == 1);
	CHECK(CountOf(toB, MT::kQuestAnswer) == 0);
}

TEST("server: a joiner hears the session's quests after the welcome, from nobody; a load's ask hears them again")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	f.fake->Deliver(1, Report({ Stage(0x30, 10), Stage(0x30, 20), Objective(0x30, 1, 3, 20) }));
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteQuests)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto packets = f.fake->TakeThrough(2, Type(MT::kRemoteQuests));
	const auto heard = EntriesIn(packets);
	REQUIRE(heard.size() == 3);
	CHECK(heard[0].first == 0);
	CHECK(heard[0].second == Stage(0x30, 10));
	CHECK(heard[2].second == Objective(0x30, 1, 3, 20));
	CHECK(CountOf(packets, MT::kPlayerJoined) == 1);  // after the welcome and who is there

	f.fake->Deliver(2, Protocol::Writer{ MT::kAskQuests }.Data());
	const auto again = EntriesIn(f.fake->TakeThrough(2, Type(MT::kRemoteQuests)));
	CHECK(again.size() == 3);
	REQUIRE(f.fake->Settle());
	CHECK(EntriesIn(f.fake->Take(1)).empty());  // Ada heard nothing of Bo's ask
}

TEST("server: the host's reset clears the session's quests and tells the others; a friend's is ignored")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
	REQUIRE(host);
	REQUIRE(host->hostId == host->playerId);
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	f.fake->Deliver(2, Report({ Stage(0x40, 10) }));
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteQuests)));
	REQUIRE(f.fake->WaitFor(2, Type(MT::kRemoteQuests)));

	// The friend says its world is new: nothing happens.
	f.fake->Deliver(2, Protocol::Encode(QuestReset{}, false));
	REQUIRE(f.LoggedSoon("is not the host: its quest reset is ignored"));
	REQUIRE(f.fake->Settle());
	CHECK(CountOf(f.fake->Take(1), MT::kQuestReset) == 0);

	// The host loaded a save: the book is its world from now on, and the friend hears the reset, then the host's quests.
	f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
	f.fake->Deliver(1, Report({ Stage(0x40, 5) }));
	const auto toFriend = f.fake->TakeThrough(2, Type(MT::kRemoteQuests));
	REQUIRE(CountOf(toFriend, MT::kQuestReset) == 1);
	const auto reset = std::ranges::find_if(toFriend, [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kQuestReset; });
	REQUIRE(Protocol::DecodeQuestReset(*reset, true));
	CHECK(Protocol::DecodeQuestReset(*reset, true)->playerId == host->playerId);
	CHECK(Protocol::PeekType(toFriend.back()) == MT::kRemoteQuests);  // the reset first, then the host's quests
	// ... and the host hears its reset back, with its own id, before its quests
	const auto toHost = f.fake->TakeThrough(1, Type(MT::kRemoteQuests));
	REQUIRE(CountOf(toHost, MT::kQuestReset) == 1);
	const auto echo = std::ranges::find_if(toHost, [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kQuestReset; });
	REQUIRE(Protocol::DecodeQuestReset(*echo, true));
	CHECK(Protocol::DecodeQuestReset(*echo, true)->playerId == host->playerId);
	CHECK(Protocol::PeekType(toHost.back()) == MT::kRemoteQuests);
	f.fake->Deliver(2, Protocol::Writer{ MT::kAskQuests }.Data());
	const auto book = EntriesIn(f.fake->TakeThrough(2, Type(MT::kRemoteQuests)));
	REQUIRE(book.size() == 1);
	CHECK(book[0].second == Stage(0x40, 5));  // the friend's 10 went with the old world
}

TEST("server: every quest entry is answered: past the budget the reporter hears busy, and the others nothing")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	constexpr int BATCHES = 200;  // the budget holds 64 at once, and 8 more a second
	for (int i = 0; i < BATCHES; ++i) {
		f.fake->Deliver(1, Report({ Stage(0x50 + static_cast<std::uint32_t>(i), 1), Stage(0x50 + static_cast<std::uint32_t>(i), 2) }));
	}
	REQUIRE(f.fake->Settle());
	const auto toA = f.fake->Take(1);
	const auto news = EntriesIn(toA);
	const auto answers = EntriesIn(toA, MT::kQuestAnswer);
	CHECK(news.size() + answers.size() == BATCHES * 2);
	REQUIRE(!answers.empty());
	for (const auto& [player, answer] : answers) {
		CHECK(answer.value == QuestEntry::kBusy);
	}
	CHECK(EntriesIn(f.fake->Take(2)).size() == news.size());
	CHECK(f.LoggedSoon("reports quests faster than the server passes them on"));
}

TEST("server: a new session forgets the last one's quests")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	f.fake->Deliver(1, Report({ Stage(0x60, 10) }));
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteQuests)));
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));  // the first player in again: a new session
	f.fake->Deliver(2, Protocol::Writer{ MT::kAskQuests }.Data());
	f.fake->Deliver(2, Report({ Stage(0x61, 1) }));
	const auto heard = EntriesIn(f.fake->TakeThrough(2, Type(MT::kRemoteQuests)));
	REQUIRE(heard.size() == 1);
	CHECK(heard[0].second == Stage(0x61, 1));
}

// ---- two games through the server ---------------------------------------------------------------------------------

TEST("quests, two games: the host's world reaches a friend who joins, and the friend's step reaches the host, each made in order")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
	REQUIRE(host);

	// The host's game says its world: MQ102 at stage 20 (10 and 20 done, objective 10 completed, 20 shown).
	std::vector<QuestRules::QuestRead> world;
	world.push_back({ .questId = 0x0003372B, .current = 20, .done = { 20, 10 }, .objectives = { { 10, 3 }, { 20, 1 } } });
	f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
	for (const auto& packet : Protocol::Batches(QuestRules::Snapshot(world), MT::kQuestWorld)) {
		f.fake->Deliver(1, packet);
	}
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteQuests)));

	// A friend joins, with a fresh character: hears it all and makes it, stage 10 before 20, the objectives after.
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	QuestRules::View  view;
	QuestRules::Maker maker;
	FakeGame          game;
	auto              now = T0;
	for (const auto& [player, entry] : EntriesIn(f.fake->TakeThrough(2, Type(MT::kRemoteQuests)))) {
		if (view.Heard(entry, false)) {
			maker.Add(entry, player, now);
		}
	}
	std::vector<QuestEntry> made;
	for (int tick = 0; tick < 200 && maker.Size() != 0; ++tick) {
		now += 100ms;
		while (const auto step = maker.Next(now, game.Looker())) {
			if (step->verdict != QuestRules::Verdict::kMake) {
				continue;
			}
			const auto& e = step->want.entry;
			made.push_back(e);
			if (e.kind == QuestEntry::kStage) {
				game.done.insert({ e.questId, e.index });
				maker.Done(e.questId, e.index, now);
			} else if (e.kind == QuestEntry::kObjective) {
				game.objectives[e.index] = QuestBook::MergeObjective(game.objectives[e.index], e.value);
			}
		}
	}
	const std::vector<QuestEntry> want{ Stage(0x0003372B, 10), Stage(0x0003372B, 20), Objective(0x0003372B, 10, 3, 20), Objective(0x0003372B, 20, 1, 20) };
	CHECK(made == want);

	// The friend does the next step: its view reports it once, the host hears it from the friend.
	REQUIRE(view.Offer(Stage(0x0003372B, 30)));
	CHECK(!view.Offer(Stage(0x0003372B, 30)));
	f.fake->Deliver(2, Report({ Stage(0x0003372B, 30) }));
	const auto atHost = EntriesIn(f.fake->TakeThrough(1, Type(MT::kRemoteQuests)));
	REQUIRE(!atHost.empty());
	CHECK(atHost.back().first == 2);
	CHECK(atHost.back().second == Stage(0x0003372B, 30));
}

TEST("quests, two games: after the host loads an older save, the friend's own past is not made in the host's world")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
	REQUIRE(host);
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	auto now = T0;

	// Both reached stage 20 of 0x40: objective 10 completed, 20 shown; the friend also finished 0x41. The host loads a
	// save from before stage 20: its reset, then its world (stage 10, objective 10 shown at 10).
	f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
	f.fake->Deliver(1, Report({ Stage(0x40, 10), Objective(0x40, 10, 1, 10) }));

	// The friend: its view cleared, its base taken (what it holds), its quests started at their stages.
	QuestRules::View  view;
	QuestRules::Apart apart;
	const std::vector<QuestEntry> held{ Objective(0x40, 10, 3, 20), Objective(0x40, 20, 1, 20), Completed(0x41) };
	view.Rebase(held);
	const std::vector<std::pair<std::uint32_t, std::uint16_t>> at{ { 0x40, 20 }, { 0x41, 50 } };
	apart.Rebase(at, now);
	for (const auto& [player, entry] : EntriesIn(f.fake->TakeThrough(2, Type(MT::kRemoteQuests)))) {
		view.Heard(entry, false);
	}
	// Its poll a second later, and every second after, says nothing of its past...
	std::vector<QuestEntry> sent;
	for (int poll = 1; poll <= 10; ++poll) {
		now += 1s;
		for (const auto& e : held) {
			if (apart.Judge(e.questId, view, now) == QuestRules::Apart::Say::kReport && view.Offer(e)) {
				sent.push_back(e);
			}
		}
	}
	CHECK(sent.empty());
	// ... and its next stage of 0x40 (it is at 20, the session at 10) is its own, not the host's.
	CHECK(apart.Judge(0x40, view, now) == QuestRules::Apart::Say::kOwn);

	// The server's book is the host's world alone, for any later joiner.
	f.fake->Deliver(2, Protocol::Writer{ MT::kAskQuests }.Data());
	const auto book = EntriesIn(f.fake->TakeThrough(2, Type(MT::kRemoteQuests)));
	const std::vector<std::pair<std::uint32_t, QuestEntry>> want{ { 0, Stage(0x40, 10) }, { 0, Objective(0x40, 10, 1, 10) } };
	CHECK(book == want);
}

TEST("quests, two games: an end the session refused is not reported again every second")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	// Ada's game failed quest 0x50; Bo's completed it its own way.
	f.fake->Deliver(1, Report({ Failed(0x50) }));
	REQUIRE(f.fake->WaitFor(2, Type(MT::kRemoteQuests)));
	f.fake->Take(2);
	QuestRules::View bo;
	int              reports = 0;
	for (int poll = 0; poll < 10; ++poll) {
		if (!bo.Offer(Completed(0x50))) {
			continue;
		}
		++reports;
		f.fake->Deliver(2, Report({ Completed(0x50) }));
		for (const auto& [player, answer] : EntriesIn(f.fake->TakeThrough(2, Type(MT::kQuestAnswer)), MT::kQuestAnswer)) {
			CHECK(answer.value == QuestEntry::kRefused);
			bo.Answered(answer);
		}
	}
	CHECK(reports == 1);
	CHECK(bo.Kept() == 1);
}

// ---- quests the host's world ended ----------------------------------------------------------------------------------

TEST("quest judge: the session's past on a quest it ended that this game never started is put aside; a live word or a started quest is made")
{
	using V = QuestRules::Verdict;
	QuestRules::Here here;
	here.exists = true;
	here.cls = QuestRules::Class::kShared;
	here.sessionEnded = true;
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) == V::kParked);
	CHECK(QuestRules::Judge(Objective(0x10, 1, 3, 10), 0, here) == V::kParked);
	CHECK(QuestRules::Judge(Completed(0x10), 0, here) == V::kParked);
	CHECK(QuestRules::Judge(Failed(0x10), 0, here) == V::kParked);
	CHECK(QuestRules::Judge(Stage(0x10, 10), 2, here) == V::kMake);  // said live: a friend did it just now
	CHECK(QuestRules::Judge(Completed(0x10), 2, here) == V::kNotStarted);

	// Stopped here part way (not running, not ended, a current stage): it ran here, so it is not put aside as never
	// started (Here::Ran, the one notion the rules use).
	here.current = 5;
	CHECK(here.Ran());
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) != V::kParked);
	CHECK(QuestRules::Judge(Stage(0x10, 1), 0, here) == V::kPassed);
	here.current = 0;
	CHECK(!here.Ran());

	// Started here (its own play, or a stage made here): caught up to the session's end as ever.
	here.started = true;
	here.current = 5;
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) == V::kMake);
	CHECK(QuestRules::Judge(Stage(0x10, 1), 0, here) == V::kPassed);
	CHECK(QuestRules::Judge(Completed(0x10), 0, here) == V::kMake);
	here.has = true;
	CHECK(QuestRules::Judge(Completed(0x10), 0, here) == V::kHas);

	// A quest the session has not ended is begun from its past as ever; what is not here stays not here.
	here = {};
	here.exists = true;
	here.cls = QuestRules::Class::kShared;
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) == V::kMake);
	here.sessionEnded = true;
	here.cls = QuestRules::Class::kMisc;
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) == V::kNotHere);
	here.exists = false;
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) == V::kMissing);
	CHECK(QuestRules::VerdictName(V::kParked) == "parked");
}

TEST("quest maker: the past on an ended quest never started here waits aside, and is made in order once the quest starts here")
{
	using V = QuestRules::Verdict;
	QuestRules::Maker maker;
	FakeGame          game;
	game.ended.insert(0x10);
	auto now = T0;
	// The host finished 0x10 before the session (two stages, an objective, its end); 0x20 runs there.
	for (const auto& e : { Stage(0x10, 10), Stage(0x10, 20), Objective(0x10, 1, 3, 20), Completed(0x10), Stage(0x20, 5) }) {
		maker.Add(e, 0, now);
	}
	auto steps = RunMaker(maker, game, now);
	std::vector<std::pair<V, QuestEntry>> want{ { V::kParked, Stage(0x10, 10) }, { V::kParked, Stage(0x10, 20) }, { V::kParked, Objective(0x10, 1, 3, 20) },
		{ V::kParked, Completed(0x10) }, { V::kMake, Stage(0x20, 5) } };
	CHECK(steps == want);
	CHECK(maker.Parked() == 4);
	CHECK(maker.ParkedQuests() == 1);
	CHECK(!game.done.contains({ 0x10, 10 }));
	CHECK(!game.completed);
	CHECK(maker.Unpark(0x20, now) == 0);  // nothing aside for it

	// A newer word on a thing put aside takes its place (an objective read shown at a later stage).
	maker.Add(Objective(0x10, 1, 3, 30), 0, now);
	steps = RunMaker(maker, game, now);
	REQUIRE(steps.size() == 1);
	CHECK(steps[0].first == V::kParked);
	CHECK(maker.Parked() == 4);

	// The friend starts 0x10 by its own play, and a friend's live word on it is heard after: the past goes first, in the
	// order heard, the stages one at a time, then the objective and the end.
	game.started.insert(0x10);
	maker.Add(Stage(0x10, 30), 2, now);
	CHECK(maker.Unpark(0x10, now) == 4);
	CHECK(maker.Parked() == 0);
	CHECK(maker.ParkedQuests() == 0);
	CHECK(maker.Unparked() == 4);
	CHECK(maker.Unpark(0x10, now) == 0);
	steps = RunMaker(maker, game, now);
	want = { { V::kMake, Stage(0x10, 10) }, { V::kMake, Stage(0x10, 20) }, { V::kMake, Stage(0x10, 30) }, { V::kMake, Objective(0x10, 1, 3, 30) },
		{ V::kMake, Completed(0x10) } };
	CHECK(steps == want);
	CHECK(game.completed);

	// A quest forgotten (a radiant run over) or a new world (the host's reset) leaves nothing aside.
	game.ended.insert(0x30);
	game.ended.insert(0x40);
	maker.Add(Stage(0x30, 1), 0, now);
	maker.Add(Stage(0x40, 1), 0, now);
	RunMaker(maker, game, now);
	CHECK(maker.Parked() == 2);
	maker.Forget(0x30);
	CHECK(maker.Parked() == 1);
	CHECK(maker.Unpark(0x30, now) == 0);
	maker.Clear();
	CHECK(maker.Parked() == 0);
	CHECK(maker.Unpark(0x40, now) == 0);
}

TEST("quest maker: a quest not started here is not begun from the past until it has come whole, so an end in a later batch is known")
{
	using V = QuestRules::Verdict;
	QuestRules::Maker maker;
	FakeGame          game;
	// 0x70's stages came in one batch; its end comes in the next, a second later.
	auto now = T0;
	maker.Add(Stage(0x70, 10), 0, now);
	maker.Add(Stage(0x70, 20), 0, now);
	now += 1s;
	CHECK(!maker.Next(now, game.Looker()));
	game.ended.insert(0x70);
	maker.Add(Completed(0x70), 0, now);
	const auto steps = RunMaker(maker, game, now);
	const std::vector<std::pair<V, QuestEntry>> want{ { V::kParked, Stage(0x70, 10) }, { V::kParked, Stage(0x70, 20) }, { V::kParked, Completed(0x70) } };
	CHECK(steps == want);
	CHECK(game.done.empty());

	// A quest started here, and a live word, do not wait for the past to settle.
	QuestRules::Maker other;
	FakeGame          started;
	started.started.insert(0x71);
	other.Add(Stage(0x71, 10), 0, T0);
	auto step = other.Next(T0, started.Looker());
	REQUIRE(step);
	CHECK(step->verdict == V::kMake);
	other.Add(Stage(0x72, 10), 2, T0);
	step = other.Next(T0 + QuestRules::MAKE_EVERY, started.Looker());
	REQUIRE(step);
	CHECK(step->want.entry == Stage(0x72, 10));
	CHECK(step->verdict == V::kMake);
}

TEST("server: the host's world goes to the others as the session's word (player 0) and back to the host as its own; a friend's is ignored")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
	REQUIRE(host);
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));

	// A friend's game cannot say the world.
	f.fake->Deliver(2, Protocol::Encode(QuestBatch{ 0, { Stage(0x40, 10) } }, MT::kQuestWorld));
	REQUIRE(f.LoggedSoon("is not the host: its quest world is ignored"));
	// ... and its reset after it is said too (each has its own line)
	f.fake->Deliver(2, Protocol::Encode(QuestReset{}, false));
	REQUIRE(f.LoggedSoon("is not the host: its quest reset is ignored"));
	REQUIRE(f.fake->Settle());
	CHECK(CountOf(f.fake->Take(1), MT::kRemoteQuests) == 0);
	CHECK(CountOf(f.fake->Take(2), MT::kRemoteQuests) == 0);

	// The host's world after a load, a long game's: 100 batches, past play's burst of 64, and none of it answered busy.
	std::vector<QuestEntry> world;
	for (std::uint32_t q = 0; q < 100; ++q) {
		for (std::uint16_t s = 1; s <= Protocol::MAX_QUEST_BATCH; ++s) {
			world.push_back(Stage(0x1000 + q, s));
		}
	}
	f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
	for (const auto& packet : Protocol::Batches(world, MT::kQuestWorld)) {
		f.fake->Deliver(1, packet);
	}
	REQUIRE(f.fake->Settle());
	const auto toHost = f.fake->Take(1);
	const auto toFriend = f.fake->Take(2);
	const auto atHost = EntriesIn(toHost);
	const auto atFriend = EntriesIn(toFriend);
	REQUIRE(atHost.size() == world.size());
	REQUIRE(atFriend.size() == world.size());
	CHECK(std::ranges::all_of(atHost, [&](const auto& a_e) { return a_e.first == host->playerId; }));
	CHECK(std::ranges::all_of(atFriend, [](const auto& a_e) { return a_e.first == 0; }));
	CHECK(atFriend.front().second == world.front());
	CHECK(atFriend.back().second == world.back());
	CHECK(EntriesIn(toHost, MT::kQuestAnswer).empty());

	// Play after it is news as ever, with who did it.
	f.fake->Deliver(1, Report({ Stage(0x40, 10) }));
	const auto live = EntriesIn(f.fake->TakeThrough(2, Type(MT::kRemoteQuests)));
	REQUIRE(live.size() == 1);
	CHECK(live[0].first == host->playerId);
}

TEST("quests, two games: a quest the host finished before the session waits aside in a friend's game until it starts there; one behind catches up")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));

	// The host's world: 0x50 completed (stages 10 and 20, objective 1 completed), 0x60 running at stage 5.
	std::vector<QuestRules::QuestRead> reads;
	reads.push_back({ .questId = 0x50, .current = 20, .done = { 10, 20 }, .objectives = { { 1, 3 } }, .completed = true });
	reads.push_back({ .questId = 0x60, .current = 5, .done = { 5 } });
	f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
	for (const auto& packet : Protocol::Batches(QuestRules::Snapshot(reads), MT::kQuestWorld)) {
		f.fake->Deliver(1, packet);
	}
	REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteQuests)));
	REQUIRE(f.fake->Settle());

	// Two friends join: one never started 0x50, one is at its stage 10.
	REQUIRE(f.Join(2, Fixture::MakeHello("New", 0x2222)));
	REQUIRE(f.Join(3, Fixture::MakeHello("Behind", 0x3333)));
	using V = QuestRules::Verdict;
	using Steps = std::vector<std::pair<V, QuestEntry>>;
	const auto play = [&](PeerId a_peer, FakeGame& a_game) {
		QuestRules::View  view;
		QuestRules::Maker maker;
		auto              now = T0;
		for (const auto& [player, entry] : EntriesIn(f.fake->TakeThrough(a_peer, Type(MT::kRemoteQuests)))) {
			CHECK(player == 0);
			if (view.Heard(entry, false)) {
				maker.Add(entry, player, now);
			}
			if (view.Known(Completed(entry.questId)) || view.Known(Failed(entry.questId))) {
				a_game.ended.insert(entry.questId);
			}
		}
		Steps steps = RunMaker(maker, a_game, now);
		if (a_game.started.contains(0x50) || a_game.Current(0x50) != 0) {
			return steps;
		}
		// it starts 0x50 by its own play: the session's word on it is made then
		a_game.started.insert(0x50);
		CHECK(maker.Unpark(0x50, now) == 4);
		const auto more = RunMaker(maker, a_game, now);
		steps.insert(steps.end(), more.begin(), more.end());
		return steps;
	};
	const auto madeOf = [](const Steps& a_steps) {
		std::vector<QuestEntry> made;
		for (const auto& [verdict, entry] : a_steps) {
			if (verdict == V::kMake) {
				made.push_back(entry);
			}
		}
		return made;
	};

	// The new friend: nothing of 0x50 before it starts there (0x60 is begun); then 0x50 caught up to its end.
	FakeGame   fresh;
	const auto first = play(2, fresh);
	const std::vector<QuestEntry> wantFresh{ Stage(0x60, 5), Stage(0x50, 10), Stage(0x50, 20), Objective(0x50, 1, 3, 20), Completed(0x50) };
	CHECK(madeOf(first) == wantFresh);
	CHECK(fresh.completed);

	// The friend behind in it: caught up as ever, nothing put aside.
	FakeGame behind;
	behind.done.insert({ 0x50, 10 });
	const auto second = play(3, behind);
	CHECK(std::ranges::none_of(second, [](const auto& a_s) { return a_s.first == V::kParked; }));
	const std::vector<QuestEntry> wantBehind{ Stage(0x50, 20), Stage(0x60, 5), Objective(0x50, 1, 3, 20), Completed(0x50) };
	CHECK(madeOf(second) == wantBehind);
	CHECK(behind.completed);
}

// ---- the host's reset: a line no quest word crosses -------------------------------------------------------------------

TEST("server: a game's quest report sent before it heard the host's reset is dropped; once it says it heard it, its reports are taken")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
	REQUIRE(host);
	const auto friendOne = f.Join(2, Fixture::MakeHello("Friend", 0x2222));
	REQUIRE(friendOne);
	REQUIRE(f.Join(3, Fixture::MakeHello("Third", 0x3333)));
	REQUIRE(f.fake->Settle());
	f.fake->Take(1);
	f.fake->Take(2);
	f.fake->Take(3);

	// The host loads a save; the friend's report of the old world was in flight and reaches the server after the reset.
	f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
	f.fake->Deliver(2, Report({ Stage(0x40, 30) }));
	REQUIRE(f.LoggedSoon("reported quests of the world before the host's reset"));
	REQUIRE(f.fake->Settle());
	const auto toHost = f.fake->Take(1);
	CHECK(CountOf(toHost, MT::kQuestReset) == 1);  // its own reset back
	CHECK(EntriesIn(toHost).empty());              // the old world's stage is not made in the new one
	const auto toFriend = f.fake->Take(2);
	CHECK(CountOf(toFriend, MT::kQuestReset) == 1);
	CHECK(CountOf(toFriend, MT::kQuestAnswer) == 0);  // nothing waits for an answer: its view went with the reset
	CHECK(EntriesIn(f.fake->Take(3)).empty());

	// The friend's game heard the reset and says so: its next report is of the new world, and taken.
	f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(2, Report({ Stage(0x40, 10) }));
	auto news = EntriesIn(f.fake->TakeThrough(1, Type(MT::kRemoteQuests)));
	REQUIRE(news.size() == 1);
	CHECK(news[0].first == friendOne->playerId);
	CHECK(news[0].second == Stage(0x40, 10));

	// The third game owes one reset, then two: each must be said heard before its reports are taken again.
	f.fake->Deliver(3, Report({ Stage(0x41, 1) }));
	f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
	f.fake->Deliver(3, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(3, Report({ Stage(0x41, 2) }));  // one reset still not heard there
	f.fake->Deliver(3, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(3, Report({ Stage(0x41, 3) }));
	news = EntriesIn(f.fake->TakeThrough(1, Type(MT::kRemoteQuests)));
	REQUIRE(news.size() == 1);
	CHECK(news[0].second == Stage(0x41, 3));

	// A word that it heard a reset it does not owe is nothing; the host's own reports are never held.
	f.fake->Deliver(3, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(3, Report({ Stage(0x41, 4) }));
	news = EntriesIn(f.fake->TakeThrough(1, Type(MT::kRemoteQuests)));
	REQUIRE(news.size() == 1);
	CHECK(news[0].second == Stage(0x41, 4));
	REQUIRE(f.fake->Settle());
	f.fake->Take(3);  // its own reports' news, heard back
	f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
	f.fake->Deliver(1, Report({ Stage(0x42, 1) }));
	news = EntriesIn(f.fake->TakeThrough(3, Type(MT::kRemoteQuests)));
	REQUIRE(news.size() == 1);
	CHECK(news[0].first == host->playerId);
}

TEST("quest judge: a quest stopped here without ending is not started again: its stages below the stop are passed, the rest stopped")
{
	using V = QuestRules::Verdict;
	QuestRules::Here here;
	here.exists = true;
	here.cls = QuestRules::Class::kShared;
	here.current = 30;  // stopped at 30: not running, not ended
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) == V::kPassed);
	CHECK(QuestRules::Judge(Stage(0x10, 10), 2, here) == V::kPassed);
	CHECK(QuestRules::Judge(Stage(0x10, 40), 2, here) == V::kStopped);  // setstage would start it again (another branch)
	CHECK(QuestRules::Judge(Stage(0x10, 30), 0, here) == V::kStopped);
	CHECK(QuestRules::Judge(Completed(0x10), 2, here) == V::kStopped);
	here.sessionEnded = true;  // ran here: not put aside as never started
	CHECK(QuestRules::Judge(Stage(0x10, 40), 0, here) == V::kStopped);
	CHECK(QuestRules::Judge(Completed(0x10), 0, here) == V::kStopped);
	here.sessionEnded = false;
	CHECK(QuestRules::Judge(Objective(0x10, 1, 1, 10), 2, here) == V::kStopped);
	CHECK(QuestRules::VerdictName(V::kStopped) == "stopped");
	here.started = true;  // running at 30: made as ever
	CHECK(QuestRules::Judge(Stage(0x10, 40), 2, here) == V::kMake);
	CHECK(QuestRules::Judge(Stage(0x10, 10), 2, here) == V::kPassed);
	here.started = false;
	here.current = 0;  // never run here
	CHECK(QuestRules::Judge(Stage(0x10, 10), 2, here) == V::kMake);
}

// ---- the audit: every quest of the base game, shared or not, with the reason -----------------------------------------

TEST("quest audit: every row says what the rules say of its record, its stage rows are counted right, and none is unknown")
{
	const auto& audit = QuestRules::QUEST_AUDIT;
	REQUIRE(audit.size() > 2000);  // Skyrim.esm, Update.esm and the three add-ons: every quest, typed or not
	std::size_t typed = 0;
	for (const auto& row : audit) {
		const auto cls = QuestRules::Classify(QuestRules::FactsOf(row));
		const auto nearRows = QuestRules::NearStagesOf(QuestRules::STAGE_RULES, row.editorId);
		const auto judged = QuestRules::AuditOfClass(cls, nearRows);
		if (judged.verdict != row.verdict || judged.why != row.why || nearRows != row.nearStages) {
			Test::Fail(__FILE__, __LINE__, std::format("{} ({:08X}): the rules say {}/{} with {} stage rows, the audit {}/{} with {}", row.editorId, row.formId,
				QuestRules::AuditVerdictName(judged.verdict), QuestRules::AuditWhyName(judged.why), nearRows, QuestRules::AuditVerdictName(row.verdict),
				QuestRules::AuditWhyName(row.why), row.nearStages));
		}
		CHECK(QuestRules::ClassOfAudit(row) == cls);
		CHECK(QuestRules::OfAuditedMaster(row.formId));
		typed += row.type != 0 ? 1 : 0;
	}
	CHECK(typed > 600);
	CHECK(std::ranges::is_sorted(audit, [](const auto& a_a, const auto& a_b) { return a_a.formId < a_b.formId; }));
	CHECK(std::ranges::adjacent_find(audit, [](const auto& a_a, const auto& a_b) { return a_a.formId == a_b.formId; }) == audit.end());
}

TEST("quest audit: the hand list of each player's own quests and the stage rows name quests the audit has")
{
	const auto& audit = QuestRules::QUEST_AUDIT;
	const auto  byName = [&](std::string_view a_edid) {
		return std::ranges::find_if(audit, [&](const QuestRules::AuditRow& a_row) { return QuestRules::SameName(a_row.editorId, a_edid); });
	};
	for (const auto& own : QuestRules::OWN_QUESTS) {
		if (own.extra) {
			CHECK(byName(own.editorId) == audit.end());  // a Creation's: the audit is of the base game
			continue;
		}
		const auto it = byName(own.editorId);
		REQUIRE(it != audit.end());
		CHECK(it->verdict == QuestRules::AuditVerdict::kNotShared);
		CHECK(it->why == QuestRules::AuditWhy::kOwnList);
	}
	for (const auto& row : audit) {
		if (row.why == QuestRules::AuditWhy::kOwnList) {
			CHECK(QuestRules::OwnQuestOf(row.editorId));
		}
	}
	for (const auto& rule : QuestRules::STAGE_RULES) {
		if (byName(rule.editorId) == audit.end()) {
			Test::Fail(__FILE__, __LINE__, std::format("stage row {} {}: no such quest in the audit", rule.editorId, rule.stage));
		}
	}
	// A few known: the main quest's first steps whole, Helgen each player's own, the Civil War's siege the host's run.
	const auto mq102 = byName("MQ102");
	REQUIRE(mq102 != audit.end());
	CHECK(mq102->verdict == QuestRules::AuditVerdict::kShared);
	CHECK(QuestRules::AuditOf(mq102->formId) == &*mq102);
	const auto mq101 = byName("MQ101");
	REQUIRE(mq101 != audit.end());
	CHECK(mq101->why == QuestRules::AuditWhy::kOwnList);
	const auto siege = byName("CWSiege");
	REQUIRE(siege != audit.end());
	CHECK(siege->why == QuestRules::AuditWhy::kHostRun);
	// Whole stories filed under no tab: the temples of Dibella, Mara and Kynareth, and Forbidden Legend.
	for (const auto name : { "T01", "t02", "T03", "dunGauldursonQST" }) {
		const auto story = byName(name);
		REQUIRE(story != audit.end());
		CHECK(story->type == 0);
		CHECK(story->verdict == QuestRules::AuditVerdict::kShared);
	}
	const auto mq206 = byName("MQ206");
	REQUIRE(mq206 != audit.end());
	CHECK(mq206->why == QuestRules::AuditWhy::kNearStages);
	CHECK(mq206->nearStages > 0);
}

TEST("quests: one that ends and goes off between two polls is read for its end, one off before the base is not")
{
	const std::vector<std::uint32_t> none;
	QuestRules::WentOff              off;
	CHECK(off.Poll({ 0x300, 0x100 }).empty());
	// it ran at the last poll and does not now: read, for as long as its report may be held
	static_assert(std::chrono::seconds{ QuestRules::ENDED_POLLS } > QuestRules::APART_WAIT);
	for (int poll = 0; poll < QuestRules::ENDED_POLLS; ++poll) {
		CHECK((off.Poll({ 0x300 }) == std::vector<std::uint32_t>{ 0x100 }));
	}
	CHECK(off.Poll({ 0x300 }).empty());
	// it started, ended and went off with no poll between: its stage says so (however long a loading screen comes first)
	off.Touched(0x200);
	CHECK((off.Poll({ 0x300 }) == std::vector<std::uint32_t>{ 0x200 }));
	// it runs again: the poll of the running ones reads it
	CHECK(off.Poll({ 0x200, 0x300 }).empty());
	// it is touched, still runs at many polls, then goes off: looked at anew from there
	off.Touched(0x300);
	for (int poll = 1; poll < QuestRules::ENDED_POLLS; ++poll) {
		CHECK(off.Poll({ 0x200, 0x300 }).empty());
	}
	for (int poll = 0; poll < QuestRules::ENDED_POLLS; ++poll) {
		CHECK((off.Poll({ 0x200 }) == std::vector<std::uint32_t>{ 0x300 }));
	}
	// a new base: what went off before it is no news
	off.Touched(0x400);
	off.Clear();
	CHECK(off.Poll(none).empty());
}

TEST("quests: the end of a quest that went off is said once, and a base's own end never")
{
	const auto ended = QuestRules::ObjectivesAndEnd({ .questId = 0x100, .current = 255, .completed = true, .failed = true });
	REQUIRE(ended.size() == 1);
	QuestRules::View view;
	CHECK(view.Offer(ended[0]));
	CHECK(!view.Offer(ended[0]));
	QuestRules::View based;
	based.Rebase(ended);
	CHECK(!based.Offer(ended[0]));
}

TEST("quest audit: a game's own judgement against the audit is the same, apart, missing, or not the base game's")
{
	using QuestRules::AuditCheck;
	using QuestRules::AuditTold;
	using QuestRules::AuditVerdict;
	using QuestRules::AuditWhy;
	using QuestRules::Class;
	const std::array<QuestRules::AuditRow, 3> audit{ {
		{ 0x00000100, "A", 8, false, 0, AuditTold::kTold, false, 0, AuditVerdict::kShared, AuditWhy::kWhole },
		{ 0x00000200, "B", 8, false, 0, AuditTold::kTold, false, 2, AuditVerdict::kLimited, AuditWhy::kNearStages },
		{ 0x02000300, "C", 6, false, 0, AuditTold::kObjective, false, 0, AuditVerdict::kNotShared, AuditWhy::kMisc },
	} };
	CHECK(QuestRules::AuditOf(audit, 0x00000200) == &audit[1]);
	CHECK(!QuestRules::AuditOf(audit, 0x00000201));
	CHECK(!QuestRules::AuditOf(audit, 0x03000000));
	CHECK(QuestRules::CheckAudit(audit, 0x00000100, Class::kShared, 0) == AuditCheck::kSame);
	CHECK(QuestRules::CheckAudit(audit, 0x00000100, Class::kShared, 1) == AuditCheck::kApart);  // the rows changed, not the audit
	CHECK(QuestRules::CheckAudit(audit, 0x00000200, Class::kShared, 2) == AuditCheck::kSame);
	CHECK(QuestRules::CheckAudit(audit, 0x02000300, Class::kShared, 0) == AuditCheck::kApart);  // a mod gave the misc quest a tab
	CHECK(QuestRules::CheckAudit(audit, 0x04000999, Class::kShared, 0) == AuditCheck::kMissing);
	CHECK(QuestRules::CheckAudit(audit, 0x05000100, Class::kShared, 0) == AuditCheck::kNotAudited);  // a mod's or the Creation Club's
	CHECK(QuestRules::CheckAudit(audit, 0xFE000100, Class::kShared, 0) == AuditCheck::kNotAudited);
}

TEST("quest story: the stories' own quests, by tab and name; never a side quest filed under them")
{
	CHECK(QuestRules::StoryQuest(1, "MQ102"));
	CHECK(QuestRules::StoryQuest(1, "mq105Ustengrav"));
	CHECK(QuestRules::StoryQuest(10, "DLC1VQ05"));
	CHECK(QuestRules::StoryQuest(11, "DLC2MQ02"));
	CHECK(!QuestRules::StoryQuest(1, "MQPaarthurnax"));
	CHECK(!QuestRules::StoryQuest(1, "dunPinewatchQST"));
	CHECK(!QuestRules::StoryQuest(1, "MQ"));
	CHECK(!QuestRules::StoryQuest(8, "MQ102"));
	CHECK(!QuestRules::StoryQuest(10, "DLC1VampireBaseIntro"));
	CHECK(!QuestRules::StoryQuest(11, "DLC1VQ05"));
}

TEST("quest maker: a quest our player had begun is caught up by the stages they lack alone, so nothing is given twice")
{
	FakeGame game;
	game.done = { { 0x10, 10 }, { 0x10, 30 } };  // begun and played here by themselves, 20 passed by
	std::map<std::uint16_t, int> given;          // how often each stage's fragment ran for the session here
	auto                         now = T0;
	const auto join = [&] {
		QuestRules::Maker maker;  // a join, a rejoin and a load begin with an empty one, and hear the past anew
		for (const std::uint16_t stage : { 10, 20, 30, 40, 50 }) {
			maker.Add(Stage(0x10, stage), 0, now);
		}
		maker.Add({ 0x10, QuestEntry::kCompleted, 0, 0 }, 0, now);
		for (int i = 0; i < 200; ++i) {
			now += 1s;
			if (const auto step = maker.Next(now, game.Looker()); step && step->verdict == QuestRules::Verdict::kMake) {
				if (step->want.entry.kind == QuestEntry::kStage) {
					++given[step->want.entry.index];
				}
				game.Made(step->want.entry);
				if (step->want.entry.kind == QuestEntry::kStage) {
					maker.Done(0x10, step->want.entry.index, now);
				}
			}
		}
		CHECK(maker.Idle());
	};
	const auto before = game;
	join();
	CHECK(game.completed);
	CHECK(given == (std::map<std::uint16_t, int>{ { 40, 1 }, { 50, 1 } }));
	join();  // the same world again
	CHECK(given == (std::map<std::uint16_t, int>{ { 40, 1 }, { 50, 1 } }));

	// A save from before the join: what 40 and 50 gave is not in it, and they are made in it once.
	game = before;
	given.clear();
	join();
	CHECK(given == (std::map<std::uint16_t, int>{ { 40, 1 }, { 50, 1 } }));

	// A save from half way: 40 is done in it, with what it gave.
	game = before;
	game.done.insert({ 0x10, 40 });
	given.clear();
	join();
	CHECK(given == (std::map<std::uint16_t, int>{ { 50, 1 } }));
}

TEST("quest story: a quest caught up that our player never began keeps its gifts out after a second join and a load too")
{
	QuestRules::CaughtUp caught;
	CHECK(!caught.Withholds(0x10, 0));  // begun by themselves: its gifts are theirs
	caught.Started(0x10, 9, "MG05", false);  // a guild's quest they joined themselves, its past put aside until then
	caught.Started(0x10, 8, "DA01", false);
	caught.Started(0x10, 1, "MQPaarthurnax", false);
	CHECK(!caught.Withholds(0x10, 0));
	caught.Started(0x10, 1, "MQ104", false);
	CHECK(caught.Withholds(0x10, 0));
	CHECK(!caught.Withholds(0x10, 2));  // done with a friend now: as for everyone
	CHECK(!caught.Withholds(0x20, 0));
	caught.Started(0x30, 10, "DLC1VQElder", true);  // begun by the story itself: the scrolls are no more given than its own items
	CHECK(caught.Withholds(0x30, 0));
	QuestRules::CaughtUp loaded;
	loaded.Load(caught.Rows());
	CHECK(loaded.Withholds(0x10, 0));
	CHECK(loaded.Withholds(0x30, 0));
	loaded.Load({});  // a save from before it
	CHECK(!loaded.Withholds(0x10, 0));
}

TEST("quest story: what the session has finished is begun one quest at a time, in the stories' order, once all is quiet")
{
	using Starter = QuestRules::StoryStarter;
	Starter                    starter;
	std::vector<Starter::Aside> aside{ { 5, 10, "DLC1VQ01" }, { 1, 1, "MQ104" }, { 2, 1, "MQ103" }, { 3, 8, "MS11" }, { 4, 1, "MQPaarthurnax" } };
	CHECK(!starter.Next(false, aside, T0));
	CHECK(!starter.Next(true, aside, T0 + 1s));
	CHECK(!starter.Next(true, aside, T0 + 5s));
	CHECK(!starter.Next(false, aside, T0 + 6s));  // something came: quiet anew
	CHECK(!starter.Next(true, aside, T0 + 12s));
	CHECK(starter.Next(true, aside, T0 + 22s) == std::optional{ 2u });
	CHECK(starter.Begun(2));
	CHECK(!starter.Begun(1));
	aside.erase(aside.begin() + 2);
	CHECK(!starter.Next(true, aside, T0 + 23s));  // one at a time
	CHECK(starter.Next(true, aside, T0 + 33s) == std::optional{ 1u });
	aside.erase(aside.begin() + 1);
	CHECK(!starter.Next(true, aside, T0 + 34s));
	CHECK(starter.Next(true, aside, T0 + 44s) == std::optional{ 5u });
	CHECK(!starter.Next(true, aside, T0 + 55s));
	CHECK(!starter.Next(true, aside, T0 + 5min));  // the rest are not of a story, or begun once
	CHECK(starter.Count() == 3);

	// Put aside no more once begun: its past is made.
	QuestRules::Here here{ .exists = true, .cls = QuestRules::Class::kShared, .sessionEnded = true };
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) == QuestRules::Verdict::kParked);
	here.caughtUp = true;
	CHECK(QuestRules::Judge(Stage(0x10, 10), 0, here) == QuestRules::Verdict::kMake);
}

TEST("quest opening: held from the first look in it, out only after five seconds without a break, and never held outside it")
{
	using Gate = QuestRules::OpeningGate;
	const auto at = [](int a_ms) { return std::chrono::steady_clock::time_point{} + std::chrono::hours{ 1 } + std::chrono::milliseconds{ a_ms }; };
	Gate gate;
	CHECK(gate.See(false, at(0)) == Gate::Step::kNone);
	CHECK(!gate.Holds());  // a character long out of Helgen waits for nothing
	CHECK(gate.See(true, at(100)) == Gate::Step::kIn);
	CHECK(gate.See(true, at(200)) == Gate::Step::kNone);
	CHECK(gate.Holds());
	CHECK(gate.See(false, at(1000)) == Gate::Step::kNone);  // between two scenes
	CHECK(gate.Holds());
	CHECK(gate.See(true, at(4000)) == Gate::Step::kNone);
	CHECK(gate.See(false, at(8900)) == Gate::Step::kNone);  // counted from the last time in it
	CHECK(gate.Holds());
	CHECK(gate.See(false, at(9000)) == Gate::Step::kOut);  // said once
	CHECK(!gate.Holds());
	CHECK(gate.See(false, at(9100)) == Gate::Step::kNone);
	CHECK(gate.See(true, at(9200)) == Gate::Step::kIn);  // a save of the opening loaded after
	gate.Clear();
	CHECK(!gate.Holds());
}

TEST("quests: a quest that becomes the session's while it is on has its own past, and the others keep theirs")
{
	QuestRules::View  view;
	QuestRules::Apart apart;
	const auto        old = Objective(0x40, 10, 3, 20);
	const auto        late = Objective(0x50, 10, 1, 5);
	view.Rebase(std::vector<QuestEntry>{ old });
	apart.Rebase(std::vector<std::pair<std::uint32_t, std::uint16_t>>{ { 0x40, 20 } }, T0);
	view.AddBase(std::vector<QuestEntry>{ late });
	apart.Add(std::vector<std::pair<std::uint32_t, std::uint16_t>>{ { 0x50, 5 }, { 0x51, 0 } }, T0 + 1min);
	CHECK(!view.Offer(late));
	CHECK(!view.Offer(old));
	CHECK(view.Offer(Objective(0x50, 10, 3, 6)));  // what moves on from it
	CHECK(apart.StageOf(0x40) == 20);
	CHECK(apart.StageOf(0x50) == 5);
	CHECK(apart.StageOf(0x51) == 0);
	CHECK(apart.Judge(0x50, view, T0 + 1min + 1s) == QuestRules::Apart::Say::kWait);  // the session's word on it comes yet
	view.Heard(Stage(0x50, 5), false);
	CHECK(apart.Judge(0x50, view, T0 + 1min + 1s) == QuestRules::Apart::Say::kReport);
}

TEST("quests: the host makes nothing of the others' until its reset is back, but after a new game started together it has none to wait for")
{
	using QuestRules::AwaitsReset;
	using QuestRules::ResetDue;
	CHECK(ResetDue(true, true, false));
	CHECK(AwaitsReset(true, true, false, 0));
	CHECK(!ResetDue(true, false, false));       // sent...
	CHECK(AwaitsReset(true, false, false, 1));  // ... and not back
	CHECK(!AwaitsReset(true, false, false, 0));
	CHECK(!ResetDue(true, true, true));  // the session's list and quests come with the answer that lets it in: they are of this world
	CHECK(!AwaitsReset(true, true, true, 0));
	CHECK(AwaitsReset(true, true, true, 1));
	CHECK(!ResetDue(false, true, false));  // a friend's game
	CHECK(!AwaitsReset(false, true, false, 1));
}

// The rule above where the game's side asks it (src/game/QuestSync.cpp, src/net/Session.cpp). That code runs only in the game,
// so this reads it; it does not run it.
TEST("quests: a host out of the opening last makes nothing of the others' until its own reset is back, then does; out into the new game started together, at once")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](std::string_view a_file) {
		auto code = SourceTree::WithoutComments(SourceTree::Read(*root / a_file));
		std::erase_if(code, [](char a_c) { return std::isspace(static_cast<unsigned char>(a_c)) != 0; });
		return code;
	};
	// What stands between a_from and the first a_to after it; a_from stands there once.
	const auto part = [](const std::string& a_code, std::string_view a_from, std::string_view a_to) {
		const auto from = a_code.find(a_from);
		REQUIRE(from != std::string::npos);
		REQUIRE(a_code.find(a_from, from + 1) == std::string::npos);
		const auto to = a_code.find(a_to, from);
		REQUIRE(to != std::string::npos);
		return a_code.substr(from, to - from);
	};
	const auto sync = read("src/game/QuestSync.cpp");
	const auto session = read("src/net/Session.cpp");

	// Out of its opening, the host comes in with its world to say; it adds it to the session's only when both began together.
	const auto out = part(session, "voidHeardApart(", "NamesApart()");
	CHECK(out.contains("constbooljoins=NewGame::PlayedTogether();"));
	CHECK(out.contains("EnterWorld(joins);"));
	CHECK(read("src/game/NewGame.cpp").contains("boolPlayedTogether(){returnOpeningRules::JoinsSession(watch,together);}"));
	CHECK(session.contains("QuestSync::Welcomed(playerId,playerId==hostId,a_joins,a_back);"));
	CHECK(session.contains("EnterWorld(false,leftSession!=0&&leftSession==sessionId);"));
	const auto welcomed = part(sync, "voidWelcomed(std::uint32_ta_playerId,boola_host,boola_joins,boola_back){", "rebase=true;");
	CHECK(welcomed.contains("host=a_host;"));
	CHECK(welcomed.contains("sayWorld=a_host;addsWorld=QuestRules::AddsWorld(a_host,a_joins,a_back,sessionWorld.Has());sessionWorld.Welcomed(addsWorld);"));
	CHECK(welcomed.contains("}else{keeper.Forsake();}resetsOut=0;"));  // the runs of a world the session does not know are not its

	// Until then a word of another player is dropped, before anything is made or noted of it.
	CHECK(sync.contains("boolAwaitsReset(){returnQuestRules::AwaitsReset(host,sayWorld,addsWorld,resetsOut);}"));
	const auto heard = part(sync, "voidHeard(constProtocol::QuestBatch&a_batch){", "voidPlayerJoined(");
	CHECK(heard.contains("constboolours=a_batch.playerId!=0&&a_batch.playerId==ourId;"));
	const auto waits = heard.find("if(!ours&&AwaitsReset()){");
	const auto drops = heard.find("counts.beforeReset+=a_batch.entries.size();return;}", waits);
	const auto notes = heard.find("view.Heard(entry,ours)");
	const auto makes = heard.find("maker.Add(entry,a_batch.playerId,now,nearAtStep);");
	REQUIRE((waits != std::string::npos && drops != std::string::npos && notes != std::string::npos && makes != std::string::npos));
	CHECK((waits < drops && drops < notes && notes < makes));

	// Its reset goes out and is counted, none for a new game started together, and the wait ends as it comes back.
	CHECK(sync.contains("if(std::exchange(sayWorld,false)){if(!addsWorld){a_send(Protocol::Encode(Protocol::QuestReset{},false));++resetsOut;Guards::ResetSent();sessionWorld.ResetSent();resetSentAt=now;}"));
	CHECK(sync.contains("voidResetEchoed(){sessionWorld.ResetBack();if(resetsOut!=0&&--resetsOut==0&&!sayWorld){worldChanged=false;}}"));
	const auto reset = part(session, "caseProtocol::MessageType::kQuestReset:", "break;");
	CHECK(reset.contains("if(msg->playerId!=playerId){QuestSync::HostReset(msg->playerId);"));
	CHECK(reset.contains("}else{WorldObjects::HostReset();QuestSync::ResetEchoed();}"));
}

// After a load the session's messages are read before the reset goes out (Session::Frame), so what others sent meanwhile is read
// while it is only due. Read in the source, as above.
TEST("quests: a friend's reward or quest start read before the host's reset has gone out is of the world before, as their stages are")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](std::string_view a_file) {
		auto code = SourceTree::WithoutComments(SourceTree::Read(*root / a_file));
		std::erase_if(code, [](char a_c) { return std::isspace(static_cast<unsigned char>(a_c)) != 0; });
		return code;
	};
	const auto sync = read("src/game/QuestSync.cpp");
	CHECK(sync.contains("boolHearsOthers(){return!QuestRules::OfAWorldGone(AwaitsReset(),worldChanged);}"));
	CHECK(sync.contains("voidHeardFriendRun(constProtocol::QuestRun&a_run){if(!host||!HearsOthers()){return;}"));
	// Only a load that worked or a new game changes the world: not a welcome, and one while the connection is lost counts too.
	const auto count = [&](std::string_view a_what) {
		std::size_t n = 0;
		for (auto at = sync.find(a_what); at != std::string::npos; at = sync.find(a_what, at + 1)) {
			++n;
		}
		return n;
	};
	CHECK(count("worldChanged=true;") == 1u);
	CHECK(sync.contains("voidAfterLoad(boola_worked){if(!a_worked){return;}worldChanged=true;"));
	CHECK(count("worldChanged=false;") == 4u);  // as declared, given up on, added to the session's, and back
	CHECK(sync.contains("resetsOut=0;if(!sayWorld){worldChanged=false;}"));
	CHECK(sync.contains("}else{worldChanged=false;sessionWorld.Added();}"));
	const auto rewards = read("src/game/QuestRewards.cpp");
	const auto heard = rewards.find("voidHeard(constProtocol::QuestReward&a_reward){");
	REQUIRE(heard != std::string::npos);
	const auto drops = rewards.find("if(!QuestSync::HearsOthers()){++counts.beforeReset;return;}", heard);
	const auto keeps = rewards.find("waiting.push_back(", heard);
	REQUIRE((drops != std::string::npos && keeps != std::string::npos));
	CHECK(drops < keeps);
	// The reset is sent in the frame that finds our player in the world, after that frame's messages.
	const auto session = read("src/net/Session.cpp");
	CHECK(session.contains("boolRead(){for(auto&event:client->Poll()){"));
	const auto polls = session.find("over=!Read();");
	const auto sends = session.find("QuestSync::Frame(SendSafe)", polls);
	CHECK((polls != std::string::npos && sends != std::string::npos));
}

namespace
{
	// The rewards a host's game keeps of what the server sends it, from its welcome or load to its reset's return and on, by the
	// rules QuestSync asks (the test above). a_changed: its world is another than the session knew.
	std::vector<std::uint32_t> KeptByHost(const std::vector<std::vector<std::uint8_t>>& a_packets, bool a_changed)
	{
		bool                       back = false;
		std::vector<std::uint32_t> kept;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kQuestReset) {
				back = true;
			} else if (Protocol::PeekType(packet) == MT::kRemoteQuestReward) {
				const auto reward = Protocol::DecodeQuestReward(packet);
				REQUIRE(reward);
				if (!QuestRules::OfAWorldGone(QuestRules::AwaitsReset(true, !back, false, 0), !back && a_changed)) {
					kept.push_back(reward->itemId);
				}
			}
		}
		return kept;
	}
}

TEST("quests: the host adds its world to the session's after a new game together, or back after a lost connection with no load since; else its reset goes first")
{
	using QuestRules::AddsWorld;
	CHECK(AddsWorld(true, true, false, false));
	CHECK(AddsWorld(true, false, true, true));
	CHECK(!AddsWorld(true, false, true, false));  // it loaded a save meanwhile
	CHECK(!AddsWorld(true, false, false, true));  // a session it was not in
	CHECK(!AddsWorld(false, false, true, true));  // a friend's game
	CHECK(!AddsWorld(false, true, false, true));
}

TEST("quests: the session has the host's world only once the server came back with its reset, however long ago that went")
{
	QuestRules::SessionWorld world;
	const auto               back = [&] { return QuestRules::AddsWorld(true, false, true, world.Has()); };
	world.Loaded();
	world.Welcomed(false);
	CHECK(!back());
	world.ResetSent();
	CHECK(!back());  // the line may be dead already: no answer, whatever the wait
	world.ResetBack();
	CHECK(back());
	world.Welcomed(true);
	CHECK(back());  // lost again before the world was added: the session has it still

	// A save loaded while the line is dead: its reset never comes back, and the host does.
	world.Loaded();
	CHECK(!back());
	world.ResetSent();
	CHECK(!back());
	world.Welcomed(back());
	world.ResetSent();
	world.ResetBack();
	CHECK(back());

	// Two loads: the first one's answer is not the second's.
	world.Loaded();
	world.ResetSent();
	world.Loaded();
	world.ResetBack();
	CHECK(!back());
	world.ResetSent();
	world.ResetBack();
	CHECK(back());
	world.Loaded();
	world.ResetSent();
	world.Loaded();
	world.ResetSent();
	world.ResetBack();
	CHECK(!back());
	world.ResetBack();
	CHECK(back());

	// Another session, or the same one joined again by hand, whose reset is lost with the line.
	world.Welcomed(false);
	world.ResetSent();
	CHECK(!back());
	world.Welcomed(false);
	world.ResetBack();  // of the session before
	CHECK(!back());
	// A new game started together is the session's world.
	world.Loaded();
	world.Welcomed(true);
	CHECK(!world.Has());
	world.Added();
	CHECK(back());
}

// The game's side of it (src/game/QuestSync.cpp), which runs only in the game: this reads it, it does not run it.
TEST("quests: a lost connection, the way back and a load reach the rules on whose world the session has and which runs went on")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	auto sync = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	std::erase_if(sync, [](char a_c) { return std::isspace(static_cast<unsigned char>(a_c)) != 0; });
	CHECK(sync.contains("voidClear(){if(host){keeper.Lost();"));
	CHECK(sync.contains("elseif(event.kind==StageEvent::kStop){seen.erase(event.quest);keeper.StoppedMeanwhile(event.quest);}"));
	CHECK(sync.contains("voidAlone(){if(!LocalPlayer::InWorld()){return;}if(!restartOpen.empty()){Reopen(false,Clock::now());}TakeAsPast();StepBranches(Clock::now());}"));
	CHECK(sync.contains("worldChanged=true;sessionWorld.Loaded();keeper.Forsake();"));
	CHECK(sync.contains("voidHeardRun(constProtocol::QuestRun&a_run){if(host&&a_run.playerId==0){keeper.SessionHas(a_run.questId,a_run.run);}"));
	CHECK(sync.contains("if(entry.questId==0||(host&&a_batch.playerId==0&&keeper.OfARunOver(entry.questId))){continue;}"));
	CHECK(sync.contains("for(constauto&over:keeper.Owed()){SendRun(a_send,over);}"));
	// In the snapshot: what is over, then the runs, then the stages.
	const auto over = sync.find("keeper.OverMeanwhile(");
	const auto says = sync.find("ForgetQuest(over.questId);SendRun(a_send,over);", over);
	const auto runs = sync.find("BeginRun(a_send,known.quest,known.cls,false,now,none);", says);
	const auto said = sync.find("keeper.Said();constautoworld=World();", runs);
	CHECK((over != std::string::npos && says != std::string::npos && runs != std::string::npos && said != std::string::npos));
}

namespace
{
	// What a joined game hears of one quest: its stages, by who the server says did them.
	std::vector<std::uint16_t> StagesOf(const std::vector<std::vector<std::uint8_t>>& a_packets, std::uint32_t a_quest)
	{
		std::vector<std::uint16_t> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) != MT::kRemoteQuests) {
				continue;
			}
			const auto batch = Protocol::DecodeQuestBatch(packet);
			REQUIRE(batch);
			for (const auto& e : batch->entries) {
				if (e.questId == a_quest && e.kind == QuestEntry::kStage) {
					out.push_back(e.index);
				}
			}
		}
		return out;
	}
}

TEST("quests, two games: what a friend did while the host's connection was lost reaches the host and who joins later, unless the host loaded a save meanwhile")
{
	constexpr std::uint32_t QUEST = 0x40;
	for (const bool loads : { false, true }) {
		Server::Options options;
		options.hostIdentity = 0x4057;
		Fixture f{ options };
		f.fake->SetLocal(1);
		const auto host = [&](bool a_adds, std::uint16_t a_stage) {
			if (QuestRules::ResetDue(true, true, a_adds)) {
				f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
			}
			f.fake->Deliver(1, Protocol::Batches(std::vector<QuestEntry>{ Stage(QUEST, a_stage) }, MT::kQuestWorld).front());
			REQUIRE(f.fake->Settle());
		};
		REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
		REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
		host(QuestRules::AddsWorld(true, false, false, false), 10);
		f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
		REQUIRE(f.fake->Settle());
		f.fake->Drop(1);
		REQUIRE(f.fake->Settle());
		f.fake->Deliver(2, Protocol::Batches(std::vector<QuestEntry>{ Stage(QUEST, 20) }, MT::kQuests).front());
		REQUIRE(f.fake->Settle());
		(void)f.fake->Take(1);
		REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
		host(QuestRules::AddsWorld(true, false, true, !loads), 30);  // its own, done alone meanwhile
		REQUIRE(f.Join(3, Fixture::MakeHello("Later", 0x3333)));
		REQUIRE(f.fake->Settle());
		CHECK(StagesOf(f.fake->Take(3), QUEST) == (loads ? std::vector<std::uint16_t>{ 30 } : std::vector<std::uint16_t>{ 10, 20, 30 }));
		// The friend's next stage is taken at once: no reset stands between.
		f.fake->Deliver(2, Protocol::Batches(std::vector<QuestEntry>{ Stage(QUEST, 40) }, MT::kQuests).front());
		REQUIRE(f.fake->Settle());
		CHECK(StagesOf(f.fake->Take(3), QUEST) == (loads ? std::vector<std::uint16_t>{} : std::vector<std::uint16_t>{ 40 }));
	}
}

TEST("quests, two games: a friend's reward heard before the host's reset is back is dropped after a load, and kept when the host only lost its connection")
{
	// true: the host loads a save in the session; false: its connection is lost and it comes back, its world as it was
	for (const bool loads : { true, false }) {
		Server::Options options;
		options.hostIdentity = 0x4057;
		Fixture    f{ options };
		f.fake->SetLocal(1);  // the host's place is for a game on the server's own PC
		const auto says = [&](std::uint32_t a_item) {
			f.fake->Deliver(2, Protocol::Encode(Protocol::QuestReward{ .questId = 0x40, .itemId = a_item, .count = 1 }, MT::kQuestReward));
		};
		REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
		const auto first = f.Join(1, Fixture::MakeHello("Host", 0x4057));
		REQUIRE(first);
		REQUIRE(first->hostId == first->playerId);
		if (!loads) {
			f.fake->Drop(1);
			REQUIRE(f.fake->Settle());
			const auto again = f.Join(1, Fixture::MakeHello("Host", 0x4057));
			REQUIRE(again);
			REQUIRE(again->hostId == again->playerId);
			CHECK(again->sessionId == first->sessionId);  // the session its friends stayed in
		}
		(void)f.fake->Take(2);
		says(0x10);  // before the host's reset is out
		REQUIRE(f.fake->Settle());
		f.fake->Deliver(1, Protocol::Encode(QuestReset{}, false));
		REQUIRE(f.fake->WaitFor(2, Type(MT::kQuestReset)));
		says(0x11);  // on its way as the reset came: the server passes none on, whatever the reset was for
		REQUIRE(f.fake->Settle());
		f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
		says(0x12);  // after it
		REQUIRE(f.fake->Settle());
		const auto kept = KeptByHost(f.fake->Take(1), loads);
		CHECK(kept == (loads ? std::vector<std::uint32_t>({ 0x12 }) : std::vector<std::uint32_t>({ 0x10, 0x12 })));
	}
}

namespace
{
	std::vector<std::pair<std::uint32_t, bool>> Switched(std::string_view a_quest, std::uint16_t a_stage, std::vector<std::uint16_t> a_known, std::string_view a_ran = {})
	{
		std::vector<std::pair<std::uint32_t, bool>> out;
		for (const auto& one : QuestRules::SwitchesOf(QuestRules::STAGE_SWITCHES, a_quest, a_stage, [&](std::uint16_t a_s) { return std::ranges::find(a_known, a_s) != a_known.end(); }, [&](std::string_view a_q) { return a_q == a_ran; })) {
			out.emplace_back(one.ref, one.on);
		}
		return out;
	}
}

TEST("quest rules: a stage left out opens Kilkreath Temple and Knifepoint Ridge here, whenever its word comes")
{
	const std::pair blocker{ 0x000AF38Cu, false }, beam{ 0x00075369u, true };
	const auto      now = Switched("DA09", 200, {});
	CHECK(now.size() == 5);
	CHECK(std::ranges::find(now, blocker) != now.end());
	CHECK(std::ranges::find(now, beam) != now.end());
	CHECK((Switched("da02", 20, { 30, 40, 100 }) == std::vector<std::pair<std::uint32_t, bool>>{ { 0x000A2751, false }, { 0x000834FF, true } }));
	CHECK(Switched("DA02", 30, {}).empty());
}

TEST("quest rules: of the stages that switch one thing the last has its word, for who joins or loads late too")
{
	// The whole quest is over: of 200 only what no later stage touches.
	CHECK((Switched("DA09", 200, { 200, 300, 450, 500 }) == std::vector<std::pair<std::uint32_t, bool>>{ { 0x000AF38C, false } }));
	CHECK(Switched("DA09", 200, { 500 }).size() == 1);
	CHECK(Switched("DA09", 200, { 200, 300 }).size() == 1);
	CHECK(Switched("MQ206", 20, { 90 }).size() == 4);  // the two that 100 switches, and the two that nothing does
	CHECK((Switched("MQ201", 100, { 160 }) == std::vector<std::pair<std::uint32_t, bool>>{ { 0x000A0D63, true }, { 0x0003A1D6, true } }));  // the second till 150
	CHECK(Switched("DA01", 70, { 75 }).empty());

	// Babette comes back with the next quest: a join after it does not take her away
	const std::pair babette{ 0x0001D4BCu, false };
	const auto      before = Switched("DB10", 10, {});
	const auto      after = Switched("DB10", 10, {}, "DB11");
	CHECK(std::ranges::find(before, babette) != before.end());
	CHECK(std::ranges::find(after, babette) == after.end());
	CHECK(after.size() + 1 == before.size());

	// Every stage heard in any order, all left out: each thing ends as the last stage has it.
	std::map<std::uint32_t, bool> world;
	for (const std::uint16_t stage : { 500, 200, 450, 300 }) {
		for (const auto& [ref, on] : Switched("DA09", stage, { 200, 300, 450, 500 })) {
			world[ref] = on;
		}
	}
	for (const std::uint32_t ref : { 0x4E4D7u, 0x4E4E0u, 0x75369u, 0xFA21Du, 0x851FEu, 0xAF38Cu, 0x7F829u }) {
		CHECK((world.contains(ref) && !world[ref]));
	}
}

TEST("quest rules: a stage left out brings the NPC its alias always holds, and takes them away again")
{
	const std::pair alduin{ 0x0004424Bu, true }, karliah{ 0x00058F1Au, true }, sam{ 0x000A96A0u, false }, etienne{ 0x0003A1D6u, true };
	const auto      has = [](const auto& a_list, const auto& a_one) { return std::ranges::find(a_list, a_one) != a_list.end(); };
	CHECK(has(Switched("MQ206", 100, {}), alduin));
	CHECK(!has(Switched("MQ206", 100, { 240 }), alduin));  // beaten and gone: a late joiner gets none
	CHECK(has(Switched("MQ206", 100, { 240 }), std::pair{ 0x0003C57Du, true }));
	CHECK(has(Switched("TG05", 60, {}), karliah));
	CHECK(!has(Switched("TG05", 60, {}, "TG06"), karliah));
	CHECK(has(Switched("TG09", 50, {}), karliah));
	CHECK(has(Switched("MQ201", 100, {}), etienne));
	CHECK(!has(Switched("MQ201", 100, { 150 }), etienne));  // made here, it switches him itself
	CHECK(has(Switched("DA14", 5, {}), sam));
	CHECK(!has(Switched("DA14", 5, { 135 }), sam));
	for (const std::uint32_t ref : { 0x0007A0E9u, 0x0007A0EAu, 0x0001CB38u }) {
		CHECK(has(Switched("DA14", 5, { 135, 175 }), std::pair{ ref, true }));
	}
}

TEST("quest rules: the switches are of stages that are left out, of the base game's references, and name every later one")
{
	const auto& rows = QuestRules::STAGE_SWITCHES;
	const auto  prisoner = std::ranges::find(rows, 0x0003A1D6u, &QuestRules::StageSwitch::ref);
	REQUIRE(prisoner != rows.end());
	CHECK(prisoner->to == 0x000362D6);  // the embassy's cells: where he is placed is another cell
	CHECK(rows.size() > 40);
	for (std::size_t i = 0; i < rows.size(); ++i) {
		const auto& row = rows[i];
		CHECK(QuestRules::StageRuleOf(QuestRules::STAGE_RULES, row.editorId, row.stage) == QuestRules::StageVerdict::kMoves);
		CHECK((row.ref >> 24) == 0);
		CHECK(row.ref != 0);
		CHECK(std::ranges::count_if(rows, [&](const auto& a_o) { return a_o.ref == row.ref && a_o.stage == row.stage && QuestRules::CompareName(a_o.editorId, row.editorId) == 0; }) == 1);
		if (i != 0) {
			const auto order = QuestRules::CompareName(rows[i - 1].editorId, row.editorId);
			CHECK((order < 0 || (order == 0 && rows[i - 1].stage <= row.stage)));
		}
		const auto names = [&](std::uint16_t a_stage) { return std::ranges::find(row.until, a_stage) != row.until.end(); };
		for (const auto& other : rows) {
			if (&other != &row && other.ref == row.ref) {
				if (QuestRules::CompareName(other.editorId, row.editorId) != 0) {
					CHECK((other.on == row.on || !row.over.empty() || !other.over.empty()));  // two quests: both the same way, or it is said whose it is
					continue;
				}
				CHECK(other.stage != row.stage);
				CHECK((other.stage < row.stage || names(other.stage)));
			}
		}
		for (const auto stage : row.until) {
			CHECK((stage == 0 || stage > row.stage));
			// one that is left out too must say here how it leaves the thing, or nobody would
			if (stage != 0 && row.editorId != "DA01" && QuestRules::StageRuleOf(QuestRules::STAGE_RULES, row.editorId, stage)) {
				CHECK(std::ranges::any_of(rows, [&](const auto& a_o) { return a_o.ref == row.ref && a_o.stage == stage; }));
			}
		}
	}
}

TEST("quests: the stage that takes everyone home from Sovngarde is made for whoever is still there, a friend near or not")
{
	constexpr std::uint32_t SOVNGARDE = 0x0002EE41, VALOR = 0x00095C44, TAMRIEL = 0x0000003C;
	CHECK(QuestRules::TakesHome("MQ305", 260, SOVNGARDE));
	CHECK(QuestRules::TakesHome("mq305", 260, VALOR));
	CHECK(!QuestRules::TakesHome("MQ305", 260, TAMRIEL));
	CHECK(!QuestRules::TakesHome("MQ305", 260, 0));
	CHECK(!QuestRules::TakesHome("MQ305", 250, SOVNGARDE));  // its scene is not played late
	CHECK(!QuestRules::TakesHome("MQ304", 260, SOVNGARDE));
	// judged so: as the friend's word and as the session's past; without it, it was left out and the quest stopped (300)
	for (const std::uint32_t reporter : { 0u, 2u }) {
		QuestRules::Here here{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = 200 };
		here.rule = QuestRules::StageRuleOf(QuestRules::STAGE_RULES, "MQ305", 260);
		REQUIRE(here.rule);
		const QuestRules::Entry home{ 0x00046EF2, QuestRules::Entry::kStage, 260, 0 };
		CHECK(QuestRules::Judge(home, reporter, here) != QuestRules::Verdict::kMake);
		here.reporterNear = QuestRules::TakesHome("MQ305", 260, VALOR);
		CHECK(QuestRules::Judge(home, reporter, here) == QuestRules::Verdict::kMake);
	}
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	CHECK(code.contains("here.reporterNear = here.rule && (Near(a_reporter) || TakesHome(quest, a_entry.index));"));
	CHECK(code.contains("a_nearAtStep || Near(a_reporter) || TakesHome(quest, a_entry.index) ||"));  // and its move is not kept off them
}

TEST("quests: the ride to Miraak is made for every friend, and only its rider is held by it")
{
	const auto rule = QuestRules::StageRuleOf(QuestRules::STAGE_RULES, "DLC2MQ06", 330);
	REQUIRE(rule);
	const QuestRules::Entry ride{ 0x040179D7, QuestRules::Entry::kStage, 330, 0 };
	for (const std::uint32_t reporter : { 0u, 2u }) {
		for (const bool near : { false, true }) {
			QuestRules::Here here{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = 300 };
			here.rule = rule;
			here.reporterNear = near;
			here.begins = true;
			here.holdsDoerOnly = QuestRules::HoldsItsDoerOnly("dlc2mq06", 330);
			CHECK(QuestRules::Judge(ride, reporter, here) == QuestRules::Verdict::kMake);
			here.has = true;
			CHECK(QuestRules::Judge(ride, reporter, here) == QuestRules::Verdict::kHas);
		}
	}
	CHECK(!QuestRules::HoldsItsDoerOnly("DLC2MQ06", 335));
	CHECK(!QuestRules::HoldsItsDoerOnly("MQ303", 55));
	for (const auto& row : QuestRules::FREES) {  // a row of the scan's that takes the controls, and nothing that moves
		const auto at = QuestRules::StageRowOf(QuestRules::STAGE_RULES, row.editorId, row.stage);
		REQUIRE(at);
		CHECK(at->effect == QuestRules::StageEffect::kControls);
	}
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	CHECK(code.contains("here.holdsDoerOnly = here.rule && row && QuestRules::HoldsItsDoerOnly(EditorId(quest), a_entry.index);"));
	CHECK(code.contains("!QuestRules::HoldsItsDoerOnly(name, a_entry.index) &&"));  // the calls that hold are left out, the friend near or not
}

TEST("quests: Quaranir's coming waits until our player is in the hall, and is passed over once the quest has ended")
{
	using QuestRules::Verdict;
	using QuestRules::WaitNow;
	CHECK(QuestRules::WaitIn(true, false) == WaitNow::kMake);
	CHECK(QuestRules::WaitIn(false, false) == WaitNow::kWait);
	CHECK(QuestRules::WaitIn(false, true) == WaitNow::kPass);
	CHECK(QuestRules::WaitIn(true, true) == WaitNow::kPass);  // walked in after it all: he has gone
	const auto row = QuestRules::RoomWaitOf("mg08", 50);
	REQUIRE(row);
	CHECK(row->at.cell == 0x01380E && row->at.plugin == "Skyrim.esm" && row->until == 200);
	CHECK(!QuestRules::RoomWaitOf("MG08", 40) && !QuestRules::RoomWaitOf("MG07", 50));

	// far away for as long as they like: nothing of the quest is made behind it. Then the friend ends it.
	constexpr std::uint32_t MG08 = 0x0001F258;
	QuestRules::Maker       maker;
	const auto              start = T0;
	bool                    over = false;
	bool                    inRoom = false;
	maker.Add({ MG08, QuestRules::Entry::kStage, 50, 0 }, 2, start, false);
	const auto look = [&](const QuestRules::Entry& a_entry, std::uint32_t) {
		QuestRules::Here one{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = 40 };
		if (a_entry.index == 50) {
			const auto now = QuestRules::WaitIn(inRoom, over);
			one.hold = now == WaitNow::kWait;
			one.waitOver = now == WaitNow::kPass;
		}
		return one;
	};
	CHECK(!maker.Next(start, look));
	CHECK(!maker.Next(start + std::chrono::hours{ 1 }, look));
	auto walked = maker;
	inRoom = true;
	auto step = walked.Next(start + std::chrono::hours{ 2 }, look);
	REQUIRE(step);
	CHECK(step->want.entry.index == 50 && step->verdict == Verdict::kMake);
	inRoom = false;
	over = true;
	maker.Add({ MG08, QuestRules::Entry::kStage, 200, 0 }, 2, start + std::chrono::hours{ 2 }, false);
	step = maker.Next(start + std::chrono::hours{ 2 }, look);
	REQUIRE(step);
	CHECK(step->want.entry.index == 50 && step->verdict == Verdict::kPassed);
	step = maker.Next(start + std::chrono::hours{ 2 } + std::chrono::seconds{ 1 }, look);
	REQUIRE(step);
	CHECK(step->want.entry.index == 200 && step->verdict == Verdict::kMake);

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	CHECK(code.contains("here.hold = here.hold || now == QuestRules::WaitNow::kWait;"));
	CHECK(code.contains("here.waitOver = now == QuestRules::WaitNow::kPass;"));
}

TEST("quests: the stage that shuts Harkon's hall is left to the own walk of whoever is not in it yet")
{
	using QuestRules::Verdict;
	const auto rule = QuestRules::StageRuleOf(QuestRules::STAGE_RULES, "DLC1VQ02", 8);
	REQUIRE(rule);
	const QuestRules::Entry shuts{ 0x02002F65, QuestRules::Entry::kStage, 8, 0 };
	QuestRules::Here here{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = 5 };
	here.rule = rule;
	here.begins = true;
	here.reporterNear = true;
	CHECK(QuestRules::Judge(shuts, 2, here) == Verdict::kMake);  // both in the hall
	here.outOfRoom = true;                                       // a few steps behind, at its door
	for (const std::uint32_t reporter : { 0u, 2u }) {
		CHECK(QuestRules::Judge(shuts, reporter, here) == Verdict::kFarPast);
	}
	here.has = true;  // by their own walk
	CHECK(QuestRules::Judge(shuts, 2, here) == Verdict::kHas);

	// near at its step too, and what comes after it is made at once
	QuestRules::Maker maker;
	const auto start = T0;
	maker.Add(shuts, 2, start, true);
	maker.Add({ 0x02002F65, QuestRules::Entry::kStage, 9, 0 }, 2, start, true);
	const auto look = [&](const QuestRules::Entry& a_entry, std::uint32_t) {
		QuestRules::Here one{ .exists = true, .cls = QuestRules::Class::kShared, .started = true, .current = 5 };
		if (a_entry.index == 8) {
			one.rule = rule;
			one.begins = true;
			one.reporterNear = true;
			one.outOfRoom = true;
		}
		return one;
	};
	auto step = maker.Next(start, look);
	REQUIRE(step);
	CHECK(step->verdict == Verdict::kFarPast);
	CHECK(step->release == QuestRules::Maker::Release::kOutOfRoom);
	step = maker.Next(start + std::chrono::seconds{ 1 }, look);
	REQUIRE(step);
	CHECK(step->want.entry.index == 9 && step->verdict == Verdict::kMake);

	REQUIRE(QuestRules::RoomOf("dlc1vq02", 8));
	CHECK(QuestRules::RoomOf("DLC1VQ02", 8)->cell == 0x000803 && QuestRules::RoomOf("DLC1VQ02", 8)->plugin == "Dawnguard.esm");
	CHECK(!QuestRules::RoomOf("DLC1VQ02", 9) && !QuestRules::RoomOf("MQ302", 60));
	for (const auto& row : QuestRules::ROOMS) {  // a row of the scan's, and none that moves the player: that one brings them along
		const auto at = QuestRules::StageRowOf(QuestRules::STAGE_RULES, row.editorId, row.stage);
		REQUIRE(at);
		CHECK(at->effect == QuestRules::StageEffect::kControls);
		CHECK((row.cell >> 24) == 0);
	}
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	CHECK(code.contains("here.outOfRoom = !InRoom(*room);"));
	CHECK(code.contains("cell->GetFormID() == data->LookupFormID(a_room.cell, a_room.plugin)"));
}

TEST("quests: only a player who comes from the embassy says that they have left it")
{
	constexpr std::uint32_t EMBASSY = 0x00018C92, WHITERUN = 0x00018A56;
	const auto              refused = [](std::uint32_t a_from, bool a_others = true, std::uint16_t a_stage = 230, std::string_view a_function = "OnLocationChange") {
		return QuestRules::LeftNothing("MQ201", a_stage, a_function, a_from, a_others);
	};
	CHECK(refused(WHITERUN));
	CHECK(refused(0));  // from the open country
	CHECK(!refused(EMBASSY));
	CHECK(!refused(WHITERUN, false));  // alone, nobody else would say it
	CHECK(!refused(WHITERUN, true, 35));  // the same script's word that they came to the inn
	CHECK(!refused(WHITERUN, true, 230, "Fragment_0"));  // the next quest's own fragment sets it too
	CHECK(!QuestRules::LeftNothing("MQ202", 230, "OnLocationChange", WHITERUN, true));
	CHECK(QuestRules::LeftNothing("mq201", 230, "onlocationchange", WHITERUN, true));  // the engine keeps a name as it was first written

	QuestRules::NearFriends friends;
	CHECK(!friends.Any());
	friends.Join(2);
	friends.Join(3);
	friends.Leave(2);
	CHECK(friends.Any());
	friends.Leave(3);
	CHECK(!friends.Any());
}
