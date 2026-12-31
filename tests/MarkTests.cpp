#include "Test.h"

#include "SourceTree.h"
#include "game/MarkRules.h"

#include <limits>

// An NPC who is unseen by a value a script sets is so in every game as their runner's has it (src/game/MarkRules.h).

using namespace MarkRules;

TEST("marks: an effect of invisibility that asks a value free for scripts, of whom it is on, and no other")
{
	const Asked mercers{ .effect = INVISIBILITY, .function = GET_ACTOR_VALUE, .value = 74 };
	CHECK(IsMark(mercers));
	auto other = mercers;
	other.effect = 34;  // a change of a value
	CHECK(!IsMark(other));
	other = mercers;
	other.function = 1;
	CHECK(!IsMark(other));
	other = mercers;
	other.ofItself = false;  // of our player
	CHECK(!IsMark(other));
	other = mercers;
	other.value = 24;  // their health
	CHECK(!IsMark(other));
	other.value = FIRST_VARIABLE;
	CHECK(IsMark(other));
	other.value = LAST_VARIABLE;
	CHECK(IsMark(other));
	other.value = LAST_VARIABLE + 1;
	CHECK(!IsMark(other));
}

TEST("marks: Mercer's own ability, a script's effect that is off while the value is 0, and not Harkon's mist, which is on then")
{
	// As the game's data has them: Mercer's asks Variable07 != 0, the mist Variable06 == 0.
	CHECK(IsMark({ .effect = SCRIPT, .function = GET_ACTOR_VALUE, .value = 74, .offAtNought = OffAtNought(1, 0.0f) }));
	CHECK(!IsMark({ .effect = SCRIPT, .function = GET_ACTOR_VALUE, .value = 73, .offAtNought = OffAtNought(0, 0.0f) }));
	CHECK(!IsMark({ .effect = 34, .function = GET_ACTOR_VALUE, .value = 72, .offAtNought = OffAtNought(2, 0.0f) }));
	CHECK(OffAtNought(0, 3.0f));
	CHECK(!OffAtNought(1, 3.0f));
	CHECK(OffAtNought(2, 0.0f));
	CHECK(!OffAtNought(2, -1.0f));
	CHECK(OffAtNought(3, 1.0f));
	CHECK(!OffAtNought(3, 0.0f));
	CHECK(OffAtNought(4, 0.0f));
	CHECK(!OffAtNought(4, 1.0f));
	CHECK(OffAtNought(5, -1.0f));
	CHECK(!OffAtNought(5, 0.0f));
	CHECK(!OffAtNought(6, 0.0f));
	CHECK(SourceTree::Read("src/game/Marks.cpp").find("MarkRules::OffAtNought(static_cast<std::int32_t>(data.flags.opCode), data.comparisonValue.f)") != std::string::npos);
}

TEST("marks: a whole small number is said, and nothing else")
{
	CHECK(Said(0.0f) == std::uint8_t{ 0 });
	CHECK(Said(6.0f) == std::uint8_t{ 6 });
	CHECK(Said(static_cast<float>(Protocol::MOST_MARK)) == Protocol::MOST_MARK);
	CHECK(!Said(static_cast<float>(Protocol::MOST_MARK) + 1.0f));
	CHECK(!Said(-1.0f));
	CHECK(!Said(0.5f));
	CHECK(!Said(std::numeric_limits<float>::quiet_NaN()));
}

TEST("marks: a copy has its runner's value, whatever a script here sets")
{
	Kept kept;
	CHECK(!kept.Follow(0.0f, 0));  // nothing to put
	CHECK(kept.Follow(4.0f, 0) == 0.0f);  // our script sends him off, his runner's does not
	CHECK(!kept.Follow(0.0f, 0));
	CHECK(kept.Follow(0.0f, 3) == 3.0f);  // and the other way round
}

TEST("marks: let go of, he has what the script here set last")
{
	Kept kept;
	CHECK(!kept.Back(5.0f));  // never given another's
	CHECK(kept.Follow(4.0f, 0) == 0.0f);
	CHECK(kept.Back(0.0f) == 4.0f);
	CHECK(kept.Follow(0.0f, 2) == 2.0f);  // his runner's own changes are no script's here
	CHECK(kept.Back(2.0f) == 4.0f);
	CHECK(kept.Follow(0.0f, 2) == 2.0f);  // our script has him back
	CHECK(kept.Back(2.0f) == 0.0f);
	CHECK(!kept.Back(6.0f));  // it set him just now
}

TEST("marks: said by the runner, put on the copy, and given back wherever a copy ends")
{
	const auto npcs = SourceTree::Read("src/game/NpcSync.cpp");
	CHECK(SourceTree::Read("src/game/NpcSyncOurs.cpp").find("graph.mark = Marks::Of(a_actor);") != std::string::npos);
	CHECK(npcs.find("Marks::Follow(actor.get(), mark);") != std::string::npos);
	// A runner that says none any longer: the copy is not kept at the last one.
	CHECK(npcs.find("if (there && (copy.graph.mark || Marks::Follows(copy.actorId))) {") != std::string::npos);
	CHECK(npcs.find("marks.emplace_back(actor, copy.graph.mark);") != std::string::npos);
	const auto side = SourceTree::Read("src/game/Marks.cpp");
	const auto follow = side.find("void Follow(");
	REQUIRE(follow != std::string::npos);
	const auto none = side.find("if (!a_runners) {\n\t\t\tLetGo(a_actor);\n\t\t\treturn;", follow);
	CHECK(none != std::string::npos && none < side.find("held.find", follow));
	const auto go = npcs.find("void LetCopyGo(");
	REQUIRE(go != std::string::npos);
	const auto given = npcs.find("Marks::LetGo(a_actor);", go);
	CHECK(given != std::string::npos && given < npcs.find("LET_GO_AGAIN", go));  // before it may return
	std::size_t all = 0;
	for (auto at = npcs.find("Marks::LetAllGo();"); at != std::string::npos; at = npcs.find("Marks::LetAllGo();", at + 1)) {
		++all;
	}
	CHECK(all == 3);  // the session's end, a load, and a save
	const auto save = npcs.find("void BeforeSave()");
	REQUIRE(save != std::string::npos);
	CHECK(npcs.find("Marks::LetAllGo();", save) < npcs.find("WakeForSave();", save));
}
