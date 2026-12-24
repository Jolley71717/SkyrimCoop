#include "Test.h"

#include "FormTranslate.h"
#include "PrintBook.h"
#include "ServerFixture.h"
#include "game/PlanRules.h"

#include <algorithm>
#include <vector>

// The same quest in every game (docs/DESIGN.md, "Quests"): the message (common/Protocol.h), its form IDs on the wire
// (common/FormTranslate.h), the server's book (common/PrintBook.h) and its handling, and each game's part
// (src/game/PlanRules.h). What reads the quests (src/game/QuestSync.cpp) is tested in a game only.

namespace
{
	using MT = Protocol::MessageType;
	using Protocol::QuestPlan;
	using Protocol::QuestPrint;

	constexpr std::uint8_t  Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }
	constexpr std::uint32_t STORY = 0xFE014800;
	constexpr std::uint32_t OTHER = 0x05000D62;

	PlanRules::Shape Story()
	{
		PlanRules::Shape s;
		s.editorId = "aModsStory";
		s.flags = 0x0100;
		s.stages = { { 0, true, false }, { 10, false, false }, { 100, false, true } };
		s.objectives = { 10, 20 };
		s.aliases = { { 0, false }, { 1, true } };
		return s;
	}

	std::vector<QuestPrint> Prints(std::initializer_list<QuestPrint> a_prints) { return a_prints; }

	std::vector<QuestPrint> PlansTo(Fixture& a_f, PeerId a_peer)
	{
		std::vector<QuestPrint> out;
		for (const auto& packet : a_f.fake->Take(a_peer)) {
			if (const auto plan = Protocol::DecodeQuestPlan(packet)) {
				out.insert(out.end(), plan->entries.begin(), plan->entries.end());
			}
		}
		return out;
	}
}

TEST("quest plan: a quest's number changes with its stages, objectives, aliases, type and kind, and with nothing else")
{
	const auto print = PlanRules::PrintOf(Story());
	CHECK(print != 0);
	CHECK(print == PlanRules::PrintOf(Story()));
	const auto changed = [&](auto&& a_change) {
		auto s = Story();
		a_change(s);
		return PlanRules::PrintOf(s) != print;
	};
	using S = PlanRules::Shape;
	CHECK(changed([](S& s) { s.stages[1].index = 15; }));
	CHECK(changed([](S& s) { s.stages.push_back({ 110, false, false }); }));
	CHECK(changed([](S& s) { s.stages[1].startUp = true; }));
	CHECK(changed([](S& s) { s.stages[2].shutDown = false; }));
	CHECK(changed([](S& s) { s.objectives[1] = 21; }));
	CHECK(changed([](S& s) { s.aliases[0].place = true; }));
	CHECK(changed([](S& s) { s.aliases.pop_back(); }));
	CHECK(changed([](S& s) { s.type = 8; }));
	CHECK(changed([](S& s) { s.flags = 0; }));
	CHECK(changed([](S& s) { s.editorId = "aModsOther"; }));
	// an entry moved from one list to the next is another quest
	CHECK(changed([](S& s) { s.stages.pop_back(); s.objectives.insert(s.objectives.begin(), 100); }));
	// what the game changes as it runs, and how a plugin writes the name's case, are not
	CHECK(!changed([](S& s) { s.flags |= 0x0002 | 0x0040; }));
	CHECK(!changed([](S& s) { s.editorId = "AMODSSTORY"; }));
}

TEST("quest plan: a quest that is another in the session is apart until the session ends; one it does not name is not")
{
	PlanRules::Plan plan;
	plan.SetOurs(STORY, 7);
	plan.SetOurs(OTHER, 9);
	CHECK(plan.Ours().size() == 2);
	CHECK(plan.Heard({ { OTHER, 9 } }).empty());
	CHECK(!plan.Apart(OTHER));
	CHECK(plan.Heard({ { STORY, 8 }, { 0x06000001, 3 } }) == std::vector<std::uint32_t>{ STORY });
	CHECK(plan.Apart(STORY));
	CHECK(!plan.Apart(0x06000001));
	CHECK(plan.Heard({ { STORY, 8 } }).empty());  // said once
	CHECK(plan.ApartCount() == 1);
	plan.EndSession();
	CHECK(!plan.Apart(STORY));
	CHECK(plan.Size() == 2);  // our own stay known
	CHECK(plan.Heard({ { STORY, 8 } }).size() == 1);
}

TEST("quest plan: a quest the server had no room for is apart, and known as that")
{
	PlanRules::Plan plan;
	plan.SetOurs(STORY, 7);
	plan.SetOurs(OTHER, 9);
	CHECK(plan.Heard({ { STORY, Protocol::NO_PRINT }, { OTHER, 8 } }).size() == 2);
	CHECK(plan.Apart(STORY));
	CHECK(plan.NoRoom(STORY));
	CHECK(plan.Apart(OTHER));
	CHECK(!plan.NoRoom(OTHER));
	plan.EndSession();
	CHECK(!plan.NoRoom(STORY));
}

TEST("quest plan: the message comes back as it went; an empty, short or long one is refused")
{
	static_assert(Type(MT::kQuestPlan) == 130);
	const QuestPlan plan{ { { STORY, 0x1122334455667788ull }, { OTHER, 1 } } };
	auto            packet = Protocol::Encode(plan);
	CHECK(Protocol::DecodeQuestPlan(packet) == plan);
	CHECK(!Protocol::DecodeQuestPlan(Protocol::Encode(QuestPlan{})));
	auto cut = packet;
	cut.pop_back();
	CHECK(!Protocol::DecodeQuestPlan(cut));
	packet.push_back(0);
	CHECK(!Protocol::DecodeQuestPlan(packet));

	std::vector<QuestPrint> many;
	for (std::uint32_t k = 1; k <= Protocol::MAX_QUEST_PLAN * 2 + 1; ++k) {
		many.push_back({ 0x05000000 | k, k });
	}
	const auto batches = Protocol::PlanBatches(many);
	CHECK(batches.size() == 3);
	std::vector<QuestPrint> back;
	for (const auto& one : batches) {
		const auto read = Protocol::DecodeQuestPlan(one);
		REQUIRE(read);
		back.insert(back.end(), read->entries.begin(), read->entries.end());
	}
	CHECK(back == many);
	CHECK(Protocol::PlanBatches({}).empty());
}

TEST("quest plan: the first word on a quest is the session's; another is told apart, the same is no news, no form is kept that no other game has")
{
	PrintBook book{ 2 };
	auto      took = book.Report({ { STORY, 7 }, { 0, 1 }, { 0xFF000801, 1 } });
	CHECK(took.news == Prints({ { STORY, 7 } }));
	took = book.Report({ { STORY, 7 } });
	CHECK(took.news.empty());
	CHECK(took.apart.empty());
	took = book.Report({ { STORY, 8 }, { OTHER, 9 } });
	CHECK(took.apart == Prints({ { STORY, 7 } }));
	CHECK(took.news == Prints({ { OTHER, 9 } }));
	CHECK(took.over == 0);
	took = book.Report({ { 0x06000001, 1 }, { STORY, 7 }, { 0x06000002, 1 } });  // no room: nobody can say whether it is the same
	CHECK(took.over == 2);
	CHECK(took.news.empty());
	CHECK(took.apart == Prints({ { 0x06000001, Protocol::NO_PRINT }, { 0x06000002, Protocol::NO_PRINT } }));
	took = book.Report({ { 0x06000001, 1 } });  // ... the next one who has it hears the same
	CHECK(took.apart == Prints({ { 0x06000001, Protocol::NO_PRINT } }));
	CHECK(book.All() == Prints({ { OTHER, 9 }, { STORY, 7 } }));
	book.Clear();
	CHECK(book.Size() == 0);
}

TEST("quest plan: the quest's ID goes from one load order to another's, and a quest the other side lacks is left out")
{
	CHECK(FormTranslate::CarriesForms(MT::kQuestPlan));
	const std::vector<std::string> ours{ "Skyrim.esm", "Mod.esp", "Only.esp" };
	const std::vector<std::string> session{ "Skyrim.esm", "Else.esp", "Mod.esp" };
	const FormIds::Mapper          mapper{ ours, session };
	const auto                     out = FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(QuestPlan{ { { 0x01000800, 5 }, { 0x02000800, 6 } } }));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	CHECK((Protocol::DecodeQuestPlan(out.packet) == QuestPlan{ { { 0x02000800, 5 } } }));
	CHECK(out.entries == 1);
	CHECK(FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(QuestPlan{ { { 0x02000800, 6 } } })).kind == FormTranslate::Result::Kind::kDrop);
}

TEST("quest plan: over the server, a joiner hears the session's ahead of its quests, the others hear what is new, and a game with another version hears the session's")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("ada")));
	f.fake->Deliver(1, Protocol::Encode(QuestPlan{ { { STORY, 7 } } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestBatch{ 0, { { STORY, Protocol::QuestEntry::kStage, 10, 0 } } }));
	REQUIRE(f.fake->Settle());

	REQUIRE(f.Join(2, Fixture::MakeHello("ben")));
	const auto toBen = f.fake->TakeThrough(2, Type(MT::kRemoteQuests));  // all that came ahead of the quests
	REQUIRE(!toBen.empty());
	std::vector<QuestPrint> ahead;
	for (const auto& packet : toBen) {
		if (const auto plan = Protocol::DecodeQuestPlan(packet)) {
			ahead.insert(ahead.end(), plan->entries.begin(), plan->entries.end());
		}
	}
	CHECK(ahead == Prints({ { STORY, 7 } }));

	(void)f.fake->Take(1);
	f.fake->Deliver(2, Protocol::Encode(QuestPlan{ { { STORY, 8 }, { OTHER, 9 } } }));
	REQUIRE(f.LoggedSoon("has another version of a mod than the session"));
	REQUIRE(f.fake->Settle());
	CHECK(PlansTo(f, 1) == Prints({ { OTHER, 9 } }));  // the new one alone
	CHECK(PlansTo(f, 2) == Prints({ { STORY, 7 } }));  // the session's, of the one that differs alone
}

TEST("quest plan: over the server, a quest past the book's room is told apart to everyone who says it, and the log counts them once")
{
	Fixture                 f;
	std::vector<QuestPrint> many;
	for (std::uint32_t k = 1; k <= Protocol::MAX_QUEST_PRINTS + 3; ++k) {
		many.push_back({ 0x05000000 | k, k });
	}
	REQUIRE(f.Join(1, Fixture::MakeHello("ada")));
	for (const auto& packet : Protocol::PlanBatches(many)) {
		f.fake->Deliver(1, packet);
	}
	REQUIRE(f.LoggedSoon("3 more"));
	REQUIRE(f.fake->Settle());
	const auto last = static_cast<std::uint32_t>(0x05000000 | (Protocol::MAX_QUEST_PRINTS + 3));
	const auto none = Prints({ { last - 2, Protocol::NO_PRINT }, { last - 1, Protocol::NO_PRINT }, { last, Protocol::NO_PRINT } });
	CHECK(PlansTo(f, 1) == none);

	REQUIRE(f.Join(2, Fixture::MakeHello("ben")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);  // the session's, all of it
	f.fake->Deliver(2, Protocol::Encode(QuestPlan{ { many.end() - 3, many.end() } }));
	REQUIRE(f.fake->Settle());
	CHECK(PlansTo(f, 2) == none);
}
