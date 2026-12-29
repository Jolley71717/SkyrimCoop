#include "Test.h"

#include "game/KeepRules.h"
#include "game/StageMoves.h"

#include <initializer_list>
#include <vector>

// What a far friend's stage does not do to our player (docs/DESIGN.md, "A far friend's stage leaves our player where they
// are"): the rules of src/game/StageMoves.h. The hook that asks them (src/game/Keeps.cpp) runs in a game only.

using namespace StageMoves;

namespace
{
	const HoldCall* Row(std::string_view a_script, std::string_view a_function)
	{
		const auto it = std::ranges::find_if(HOLD_CALLS, [&](const HoldCall& a_row) { return a_row.script == a_script && a_row.function == a_function; });
		return it == HOLD_CALLS.end() ? nullptr : &*it;
	}

	bool Asked(std::string_view a_script, std::string_view a_function, std::initializer_list<float> a_args = {}, Call a_call = {})
	{
		const std::vector<float> args{ a_args };
		a_call.args = args;
		const auto row = Row(a_script, a_function);
		return row && Takes(*row, a_call);
	}

	constexpr Call ON_PLAYER{ .onPlayer = true };
}

TEST("stage moves: what puts the player somewhere is asked about, on the player alone")
{
	for (const auto name : { "MoveTo", "MoveToNode", "MoveToMyEditorLocation", "MoveToInteractionLocation", "SetPosition", "TranslateTo", "SplineTranslateTo", "SplineTranslateToRefNode" }) {
		CHECK(Asked("ObjectReference", name, { 0, 0, 0 }, ON_PLAYER));
		CHECK(!Asked("ObjectReference", name, { 0, 0, 0 }));  // a chest, a guard
	}
	CHECK(Asked("Actor", "MoveToPackageLocation", {}, ON_PLAYER));
	for (const auto name : { "CenterOnCell", "CenterOnCellAndWait", "PlayerMoveToAndWait" }) {
		CHECK(Asked("Debug", name, { 0 }));  // always the player: they are called on nothing
	}
	CHECK(Asked("Game", "FastTravel", { 0 }));
	CHECK(Asked("Faction", "SendPlayerToJail", { 1, 0 }));
	CHECK(Asked("Faction", "PlayerPayCrimeGold", { 1, 1 }));
	CHECK(Asked("Game", "ServeTime"));
	CHECK(Asked("ObjectReference", "Activate", { 0, 0 }, { .playerActs = true, .door = true }));
	CHECK(!Asked("ObjectReference", "Activate", { 0, 0 }, { .playerActs = true }));  // a lever, a chair
	CHECK(!Asked("ObjectReference", "Activate", { 0, 0 }, { .door = true }));       // a guard goes through it
	CHECK(Asked("ObjectReference", "Activate", { 0, 0 }, { .playerActs = true, .speaks = true }));  // the voice of a book, wherever they are
	CHECK(!Asked("ObjectReference", "Activate", { 0, 0 }, { .speaks = true }));                     // a bard and his foe
}

TEST("stage moves: an object that speaks opens a talk, a person who is woken does not")
{
	CHECK(Speaks(0x19));   // the voice of a book (a talking activator)
	CHECK(!Speaks(0x2B));  // the Pale Lady, a draugr: their script has the player activate them, and they rise
	CHECK(!Speaks(0x18));  // a lever
	CHECK(!Speaks(0x1D));  // a door
	CHECK(!Speaks(0x28));  // a chair
}

TEST("stage moves: what holds the player is asked about, what lets them go is not")
{
	CHECK(Asked("Game", "DisablePlayerControls", { 1, 1, 0, 0, 1, 1, 1, 0 }));
	CHECK(Asked("Game", "DisablePlayerControls", { 0, 0, 0, 0, 0, 0, 1, 0 }));
	CHECK(!Asked("Game", "DisablePlayerControls", { 0, 0, 0, 0, 0, 0, 0, 0 }));
	CHECK(!Row("Game", "EnablePlayerControls"));
	CHECK(!Row("ImageSpaceModifier", "Remove"));
	CHECK(Asked("Game", "SetPlayerAIDriven", { 1 }));
	CHECK(!Asked("Game", "SetPlayerAIDriven", { 0 }));
	CHECK(Asked("Actor", "SetRestrained", { 1 }, ON_PLAYER));
	CHECK(!Asked("Actor", "SetRestrained", { 0 }, ON_PLAYER));
	CHECK(!Asked("Actor", "SetRestrained", { 1 }));
	CHECK(Asked("Actor", "EnableAI", { 0 }, ON_PLAYER));
	CHECK(!Asked("Actor", "EnableAI", { 1 }, ON_PLAYER));
	CHECK(Asked("Game", "SetInChargen", { 1, 0, 0 }));
	CHECK(Asked("Game", "SetInChargen", { 0, 1, 0 }));
	CHECK(!Asked("Game", "SetInChargen", { 0, 0, 1 }));  // only whether it shows a message
	CHECK(Asked("Game", "FadeOutGame", { 1, 1, 0, 2 }));
	CHECK(!Asked("Game", "FadeOutGame", { 0, 1, 2, 3 }));  // back in
	CHECK(Asked("Game", "FadeOutGame", { 0, 1, 50, 1 }));  // back in after 50 s of black
}

TEST("stage moves: an image space kept off keeps off what follows it, and one that is on goes on as asked")
{
	constexpr std::uint32_t OUT = 1, DARK = 2, BACK = 3;
	Screens                 far;
	CHECK(!far.Apply(OUT, true));
	CHECK(!far.PopTo(OUT, DARK, true));  // the dark would stay on: nothing takes it off here
	CHECK(!far.PopTo(DARK, BACK, true));
	Screens moved;  // put on while the friend was near, who then went on
	CHECK(moved.Apply(OUT, false));
	CHECK(moved.PopTo(OUT, DARK, true));
	CHECK(moved.PopTo(DARK, BACK, true));
	Screens back;  // kept off, then the friend came near
	CHECK(!back.Apply(OUT, true));
	CHECK(back.PopTo(OUT, DARK, false));
	CHECK(back.PopTo(DARK, BACK, true));
}

TEST("keep marks: a far friend's stage is told as far through its fragment, the stages it sets and its scenes; ours never is")
{
	using KeepRules::By;
	using KeepRules::Marks;
	using KeepRules::Whose;
	constexpr std::uint32_t QUEST = 0x05000800, NEXT = 0x05000801, SCENE = 0x05000802;
	const auto              t0 = KeepRules::Clock::time_point{} + std::chrono::hours{ 1 };
	Marks                   marks;
	marks.Stage(QUEST, 40, t0, By{ Whose::kSession, true });
	const auto stage = marks.WhoseStage(QUEST, 40, false, t0);
	CHECK(stage.whose == Whose::kSession);
	CHECK(stage.away);
	marks.Fragment(QUEST, "Fragment_1", stage);
	const auto runs = marks.Runs(QUEST, "fragment_1");
	CHECK(runs.away);
	marks.Stage(QUEST, 50, t0, runs);
	CHECK(marks.WhoseStage(QUEST, 50, false, t0).away);
	marks.Start(NEXT, t0, runs);
	CHECK(marks.WhoseStage(NEXT, 0, true, t0).away);
	marks.Scene(SCENE, runs);
	CHECK(marks.PlaysScene(SCENE).away);
	marks.Stage(QUEST, 60, t0, Whose::kSession);  // a friend beside us
	CHECK(!marks.WhoseStage(QUEST, 60, false, t0).away);
	CHECK(!marks.WhoseStage(QUEST, 70, false, t0).away);
	CHECK(!By(Whose::kOurs, true).away);
	marks.Fragment(QUEST, "Fragment_1", Whose::kOurs);
	CHECK(!marks.Runs(QUEST, "Fragment_1").away);
}
