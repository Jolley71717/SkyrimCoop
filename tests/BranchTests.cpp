#include "Test.h"

#include "SourceTree.h"
#include "game/BranchRules.h"
#include "game/QuestRules.h"

#include <set>

// A stage that asks each world a question, answered by one game (src/game/BranchRules.h; docs/DESIGN.md, "The peace talks").

namespace
{
	using namespace BranchRules;
	using namespace std::chrono_literals;

	const Clock::time_point T0{ 1000s };
	constexpr std::string_view TALKS = "MQ302";

	auto Done(std::set<std::uint16_t> a_stages)
	{
		return [a_stages](std::string_view, std::uint16_t a_stage) { return a_stages.contains(a_stage); };
	}
}

TEST("branches: whoever bargained answers at once, and says it")
{
	Branches b;
	b.Did(TALKS, 142);
	CHECK(b.MayStage("mq302", 152, true, T0));
	CHECK(b.MayScene(0x04BA03, true, T0));
	CHECK(b.Tells(TALKS, 152, true));
	CHECK(b.MayStage(TALKS, 181, true, T0));
	CHECK(b.Take(true, true, T0 + 60s, Done({})).empty());
}

TEST("branches: in a friend's game the fragment's answer is left out, and the session's scene begins")
{
	Branches b;
	b.Made(TALKS, 142);
	b.Did(TALKS, 142);  // the game says so of a stage made for the session too
	CHECK(!b.MayStage(TALKS, 152, true, T0));
	CHECK(!b.MayScene(0x04BA04, true, T0));  // Ulfric angry, for one of the Stormcloaks
	CHECK(!b.Tells(TALKS, 152, true));
	CHECK(b.Take(true, false, T0 + 5s, Done({})).empty());
	b.Said(TALKS, 151);
	CHECK(b.Take(true, false, T0 + 5s, Done({})).empty());  // the stage first
	const auto due = b.Take(true, false, T0 + 6s, Done({ 151 }));
	REQUIRE(due.size() == 1u);
	CHECK(due[0].stage == 0);
	CHECK(due[0].scene == 0x04BA01u);  // Tullius angry, for the same player
	CHECK(b.Take(true, false, T0 + 60s, Done({ 151 })).empty());  // once
	CHECK(!b.Tells(TALKS, 152, true));
	CHECK(b.Tells(TALKS, 151, true));
}

TEST("branches: the session's answer was there before the fragment ran")
{
	Branches b;
	b.Said(TALKS, 152);
	b.Said(TALKS, 151);  // the first stands
	CHECK(b.MayStage(TALKS, 152, true, T0));
	CHECK(b.MayScene(0x04BA03, true, T0));
	CHECK(!b.MayStage(TALKS, 151, true, T0));
	CHECK(!b.MayScene(0x04BA00, true, T0));
	CHECK(b.Take(true, false, T0 + 500ms, Done({ 152 })).empty());  // its scene may be asked for in a moment
	const auto due = b.Take(true, false, T0 + 1s, Done({ 152 }));
	REQUIRE(due.size() == 1u);
	CHECK(due[0].scene == 0x04BA03u);
}

TEST("branches: with nobody to answer the host's game does, then any other, by its own world")
{
	for (const bool host : { true, false }) {
		Branches b;
		CHECK(!b.MayStage(TALKS, 151, true, T0));
		CHECK(!b.MayScene(0x04BA00, true, T0));
		const auto after = host ? HOST_ANSWERS : ANYBODY_ANSWERS;
		CHECK(b.Take(true, host, T0 + after - 1s, Done({})).empty());
		const auto due = b.Take(true, host, T0 + after, Done({}));
		REQUIRE(due.size() == 1u);
		CHECK(due[0].editorId == TALKS);
		CHECK(due[0].stage == 151);
		CHECK(due[0].scene == 0x04BA00u);
		CHECK(b.Tells(TALKS, 151, true));  // and says it
	}
	CHECK(HOST_ANSWERS < ANYBODY_ANSWERS);
}

TEST("branches: alone everything is left to the game, and a friend who leaves in the middle holds nothing")
{
	Branches b;
	CHECK(b.MayStage(TALKS, 151, false, T0));
	CHECK(b.MayScene(0x04BA00, false, T0));
	CHECK(b.Tells(TALKS, 151, false));
	CHECK(!b.MayStage(TALKS, 182, true, T0));
	const auto due = b.Take(false, false, T0 + 2s, Done({}));
	REQUIRE(due.size() == 1u);
	CHECK(due[0].stage == 182);
	CHECK(due[0].scene == 0u);  // that stage starts its own
}

TEST("branches: a stage the session never made here holds its scene no longer than a while, and a load forgets")
{
	Branches b;
	CHECK(!b.MayScene(0x04BA00, true, T0));
	b.Said(TALKS, 152);
	CHECK(b.Take(true, false, T0 + STAGE_WITHIN - 1s, Done({})).empty());
	const auto due = b.Take(true, false, T0 + STAGE_WITHIN, Done({}));
	REQUIRE(due.size() == 1u);
	CHECK(due[0].scene == 0x04BA03u);
	b.Did(TALKS, 141);
	b.Clear();
	CHECK(!b.MayStage(TALKS, 152, true, T0));  // no word, and not ours
}

TEST("branches: other stages, scenes and quests are nobody's business")
{
	Branches b;
	CHECK(b.MayStage(TALKS, 160, true, T0));
	CHECK(b.MayStage("MQ301", 151, true, T0));
	CHECK(b.MayScene(0x04BA05, true, T0));
	CHECK(b.MayScene(0, true, T0));
	CHECK(b.Tells(TALKS, 150, true));
	for (const auto& row : ROWS) {
		CHECK(!QuestRules::StageRuleOf(QuestRules::STAGE_RULES, row.editorId, row.asks));  // made in every game
		CHECK(row.sides[0].stage != row.sides[1].stage);
		CHECK((row.sides[0].scenes[0] == 0) == (row.sides[1].scenes[0] == 0));
	}
}

TEST("branches: the game's side asks before the stage and the scene, and tells what it made and heard")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_name) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_name)); };
	const auto keeps = read("Keeps.cpp");
	const auto quests = read("QuestSync.cpp");
	CHECK(keeps.contains("!QuestSync::MayBranch(QuestName(origin.quest), stage)"));
	CHECK(keeps.contains("!QuestSync::MayBranchScene(scene->GetFormID())"));
	CHECK(quests.contains("branches.Made(name, a_entry.index);"));
	CHECK(quests.contains("branches.Did(EditorId(quest), a_entry.index);"));
	CHECK(quests.contains("branches.Said(EditorId(quest), entry.index);"));
	CHECK(quests.contains("StepBranches(now);"));
	std::size_t cleared = 0;
	for (auto at = quests.find("ClearBranches();"); at != std::string::npos; at = quests.find("ClearBranches();", at + 1)) {
		++cleared;
	}
	CHECK(cleared == 2);  // our load or the session's end, and the host's world anew
}
