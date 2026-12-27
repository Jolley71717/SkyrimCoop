#include "Test.h"

#include "game/PexRead.h"
#include "game/PuzzleScripts.h"
#include "game/PuzzleShare.h"

#include <map>
#include <set>
#include <string>
#include <vector>

// Which of a script's variables say how a puzzle stands (src/game/PuzzleScripts.h), and when that is said and written
// (src/game/PuzzleShare.h; docs/DESIGN.md, "Puzzles"). The scripts here are made up, in the shapes the game's own have.

using namespace std::chrono_literals;
using PexRead::Function;
using PexRead::Instruction;
using PexRead::Script;
using Names = std::set<std::string>;
using Protocol::PuzzleGroup;
using Protocol::PuzzlePart;
using Protocol::PuzzleValue;
using PuzzleShare::Verdict;

namespace
{
	const PuzzleShare::Clock::time_point T0{ 100h };
	constexpr std::uint32_t PILLAR = 0x20, LEVER = 0x10, OTHER = 0x30;

	Instruction Set(std::string a_to, std::string a_from) { return { .op = PexRead::kAssign, .args = { std::move(a_to), std::move(a_from) } }; }
	Instruction Truth(std::string a_to, bool a_value) { return { .op = PexRead::kAssign, .args = { std::move(a_to), "" }, .numbers = { -1, -1 }, .truths = { -1, static_cast<std::int8_t>(a_value ? 1 : 0) } }; }
	Instruction Add(std::string a_to, std::string a_from) { return { .op = 1, .args = { std::move(a_to), std::move(a_from), "" } }; }
	Instruction If(std::string a_what) { return { .op = PexRead::kJumpUnless, .args = { std::move(a_what), "" } }; }
	Instruction Call(std::string a_name, std::string a_on, std::string a_result, std::string a_with = "") { return { .op = PexRead::kCallMethod, .args = { std::move(a_name), std::move(a_on), std::move(a_result), std::move(a_with) } }; }
	Instruction Static(std::string a_type, std::string a_name, std::string a_result) { return { .op = PexRead::kCallStatic, .args = { std::move(a_type), std::move(a_name), std::move(a_result) } }; }
	Instruction PropSet(std::string a_name, std::string a_on) { return { .op = PexRead::kPropSet, .args = { std::move(a_name), std::move(a_on), "::temp0" } }; }
	Function    Code(std::string a_name, std::vector<Instruction> a_code, std::string a_state = {})
	{
		return { .name = std::move(a_name), .state = std::move(a_state), .params = { { "akActionRef", "ObjectReference" } }, .locals = { { "::temp0", "Int" }, { "::temp1", "ObjectReference" } }, .code = std::move(a_code) };
	}

	PuzzleScripts::Shape Of(std::vector<Function> a_functions, std::string a_parent = "ObjectReference")
	{
		std::map<std::string, Script> scripts;
		scripts["objectreference"] = { .name = "ObjectReference", .functions = { Code("Activate", {}), Code("PlayAnimation", {}), Code("AddItem", {}), Code("RemoveItem", {}), Code("Helper", { Call("GoOn", "self", "::NoneVar") }) } };
		scripts["globalvariable"] = { .name = "GlobalVariable", .functions = { Code("SetValue", {}), Code("GetValue", {}) } };
		scripts["utility"] = { .name = "Utility", .functions = { Code("Wait", {}) } };
		scripts["game"] = { .name = "Game", .functions = { Code("GetPlayer", {}), Code("AddPerkPoints", {}) } };
		scripts["quest"] = { .name = "Quest", .functions = { Code("SetStage", {}) } };
		scripts["pillarlever"] = { .name = "PillarLever", .parent = "ObjectReference", .variables = { { "gift", "ObjectReference" }, { "back", "Pillar" } },
			.functions = { Code("Count", { Call("PlayAnimation", "self", "::temp1") }), Code("GiveACube", { Call("Hand", "self", "::NoneVar") }),
				Code("Hand", { Call("AddItem", "gift", "::NoneVar") }), Code("Round", { Call("Round", "back", "::NoneVar") }) } };
		scripts["base"] = { .name = "Base", .parent = "ObjectReference", .variables = { { "Turns", "Int" } }, .functions = { Code("Turn", { Add("Turns", "Turns") }) } };
		scripts["pillar"] = { .name = "Pillar", .parent = std::move(a_parent),
			.variables = { { "pillarSolved", "Bool" }, { "doOnce", "Bool" }, { "angle", "Float" }, { "::position_var", "Int" }, { "mine", "ObjectReference" }, { "said", "String" }, { "::Lever_var", "PillarLever" }, { "::Total_var", "GlobalVariable" }, { "::Stage_var", "Quest" }, { "gone", "NoSuchScript" } },
			.functions = std::move(a_functions) };
		return PuzzleScripts::Of("PILLAR", [&](std::string_view a_name) -> const Script* {
			const auto it = scripts.find(PexRead::Lowered(a_name));
			return it == scripts.end() ? nullptr : &it->second;
		});
	}

	PuzzlePart Part(std::uint32_t a_ref, std::string a_state, int a_count, bool a_started = true)
	{
		return { a_ref, 0x99, { { "thing", std::move(a_state), { PuzzleValue::Of("count", a_count), PuzzleValue::Of("doonce", a_started) } } } };
	}
	PuzzleShare::HerePart As(const PuzzlePart& a_part, Names a_states = { "ready", "done", "busy" }, Names a_shared = { "count", "doonce" }, Names a_starts = { "doonce" })
	{
		return { a_part.ref, { { a_part.scripts[0], std::move(a_states), std::move(a_shared), std::move(a_starts) } } };
	}
}

TEST("puzzle scripts: shared is what code changes, its own or a property another sets, and never what the plugin gave")
{
	const auto shape = Of({ Code("OnActivate", { Truth("PILLARSOLVED", true), Set("angle", "::temp0"), PropSet("numPillarsSolved", "::Lever_var"), Call("GotoState", "self", "::temp1") }) });
	CHECK(shape.readable);
	CHECK(!shape.keeps);
	CHECK(shape.states);
	CHECK((shape.changes == Names{ "pillarsolved", "angle" }));
	CHECK((shape.sets == Names{ "numpillarssolved" }));
	CHECK((shape.plain == Names{ "pillarsolved", "doonce", "angle", "::position_var" }));

	const auto sets = Of({ Code("OnActivate", { PropSet("Position", "::temp1"), PropSet("lever", "::temp1") }) });
	CHECK((PuzzleScripts::SharedOf(shape, { &sets, &shape }) == Names{ "pillarsolved", "angle", "::position_var" }));  // its lever is no plain one
	CHECK((Of({ Code("OnActivate", { PropSet("Position", "self") }) }).changes == Names{ "::position_var" }));
	CHECK((Of({}, "Base").changes == Names{ "turns" }));  // of what it extends
	CHECK(!Of({}, "Gone").readable);
	CHECK(PuzzleScripts::SharedOf(Of({ Code("OnActivate", { Truth("doOnce", true) }) }, "Gone"), {}).empty());
}

TEST("puzzle scripts: a local of the same name is not the script's")
{
	auto function = Code("OnActivate", { Truth("pillarSolved", true), Set("mine", "::temp1"), Call("Activate", "mine", "::temp1") });
	function.locals.push_back({ "pillarSolved", "Bool" });
	function.locals.push_back({ "mine", "ObjectReference" });
	const auto shape = Of({ function });
	CHECK(shape.changes.empty());
	CHECK(!shape.keeps);
}

TEST("puzzle scripts: its own start is a truth set as it loads")
{
	CHECK((Of({ Code("OnLoad", { If("doOnce"), Truth("doOnce", true) }), Code("OnReset", { Truth("doOnce", false) }) }).starts == Names{ "doonce" }));
	CHECK(Of({ Code("OnLoad", { Truth("doOnce", false) }) }).starts.empty());
	CHECK(Of({ Code("OnActivate", { Truth("doOnce", true) }) }).starts.empty());
	CHECK(Of({ Code("OnLoad", { Set("::position_var", "::temp0") }) }).starts.empty());
}

TEST("puzzle scripts: one that may go by a thing it kept is left out")
{
	const auto use = [](std::string a_what) { return Call("Activate", std::move(a_what), "::temp1"); };
	CHECK(Of({ Code("OnActivate", { Set("mine", "akActionRef") }), Code("OnReset", { use("mine") }) }).keeps);  // a gem's socket
	CHECK(Of({ Code("OnActivate", { Set("mine", "akActionRef") }), Code("OnReset", { Call("RemoveItem", "::temp1", "::temp1", "mine") }) }).keeps);
	CHECK(Of({ Code("OnActivate", { Set("said", "::temp0") }), Code("OnReset", { If("said") }) }).keeps);
	CHECK(!Of({ Code("OnActivate", { Set("mine", "akActionRef"), use("mine") }) }).keeps);  // set before each read
	CHECK(Of({ Code("OnActivate", { If("akActionRef"), Set("mine", "akActionRef"), use("mine") }) }).keeps);  // ... where no jump leads past it
	CHECK(!Of({ Code("OnLoad", { Set("mine", "self") }), Code("OnActivate", { use("mine") }) }).keeps);  // every game has its own
	CHECK(Of({ Code("OnLoad", { Set("mine", "self") }), Code("OnActivate", { use("mine"), Set("mine", "akActionRef") }) }).keeps);
	CHECK(!Of({ Code("OnActivate", { Set("mine", "akActionRef") }) }).keeps);  // never read
	CHECK(PuzzleScripts::SharedOf(Of({ Code("OnActivate", { Truth("pillarSolved", true), Set("mine", "akActionRef") }), Code("OnReset", { use("mine") }) }), {}).empty());
}

TEST("puzzle scripts: one whose use gives, takes or changes more than its puzzle is left out, by its own code or by what it calls")
{
	const auto use = [](Instruction a_what) { return Of({ Code("OnActivate", { Truth("pillarSolved", true), std::move(a_what) }) }); };
	CHECK(!use(Call("Activate", "::temp1", "::NoneVar")).acts);
	CHECK(!use(Call("Count", "::Lever_var", "::NoneVar")).acts);
	CHECK(!use(Call("GotoState", "self", "::NoneVar")).acts);
	CHECK(!use(Static("Utility", "Wait", "::NoneVar")).acts);
	CHECK(!use(Call("SetStage", "::Stage_var", "::NoneVar")).acts);
	CHECK(!use(Call("GetValue", "::Total_var", "::temp0")).acts);
	CHECK(!Of({ Code("Round", { Call("Round", "::Lever_var", "::NoneVar") }) }).acts);  // round and round, and nothing
	CHECK(use(Call("AddItem", "akActionRef", "::NoneVar")).acts);
	CHECK(use(Call("REMOVEITEM", "::temp1", "::NoneVar")).acts);
	CHECK(use(Call("SetValue", "::Total_var", "::NoneVar")).acts);
	CHECK(use(PropSet("Value", "::Total_var")).acts);
	CHECK(!use(PropSet("Value", "::Lever_var")).acts);
	CHECK(use(Static("Game", "AddPerkPoints", "::NoneVar")).acts);
	CHECK(use(Call("GiveACube", "::Lever_var", "::NoneVar")).acts);  // two calls on
	CHECK(use(Call("Anything", "gone", "::NoneVar")).acts);           // a script that is not to be read
	CHECK(use(Call("Anything", "::Lever_var", "::NoneVar")).acts);    // nor a function
	CHECK(use(Call("Anything", "nobody", "::NoneVar")).acts);
	CHECK(use(Static("Nowhere", "Anything", "::NoneVar")).acts);
	CHECK(Of({ Code("OnEndState", {}), Code("Give", { Call("AddItem", "akActionRef", "::NoneVar") }, "done") }).acts);  // in any state
	const auto gives = use(Call("AddItem", "akActionRef", "::NoneVar"));
	CHECK((gives.changes == Names{ "pillarsolved" }));
	CHECK(PuzzleScripts::SharedOf(gives, { &gives }).empty());
}

TEST("puzzle scripts: one sets itself back as it loads when a load event goes to a state or sets a shared value")
{
	CHECK(Of({ Code("OnLoad", { Call("GotoState", "self", "::NoneVar") }) }).resets);
	CHECK(Of({ Code("OnCellAttach", { Set("angle", "::temp0") }) }).resets);
	CHECK(Of({ Code("OnLoad", { PropSet("Position", "self") }) }).resets);
	CHECK(Of({ Code("OnCellLoad", { Call("Begin", "self", "::NoneVar") }), Code("Begin", { Truth("pillarSolved", false) }) }).resets);
	CHECK(!Of({ Code("OnInit", { Call("GotoState", "self", "::NoneVar") }) }).resets);  // once, as it is made
	CHECK(!Of({ Code("OnActivate", { Call("GotoState", "self", "::NoneVar") }) }).resets);
	CHECK(!Of({ Code("OnLoad", { If("doOnce"), Truth("doOnce", true), Call("Activate", "::temp1", "::NoneVar") }) }).resets);  // its own start alone
	CHECK(!Of({ Code("OnLoad", { Set("mine", "self"), Set("::temp0", "angle") }) }).resets);
}

TEST("puzzle share: a use's group is said once it is at rest and has read the same twice, a second apart")
{
	PuzzleShare::Settling settling;
	const PuzzleGroup     one{ { Part(LEVER, "ready", 1) } }, two{ { Part(LEVER, "ready", 2) } }, busy{ { Part(LEVER, "busy", 2) } };
	CHECK(!settling.Read(LEVER, one, T0));
	settling.Used(LEVER, T0);
	CHECK(settling.Due(T0).size() == 1);
	CHECK(!settling.Read(LEVER, std::nullopt, T0));  // at work
	CHECK(!settling.Read(LEVER, one, T0 + 1s));
	CHECK(settling.Due(T0 + 1900ms).empty());
	CHECK(!settling.Read(LEVER, one, T0 + 1900ms));
	CHECK(!settling.Read(LEVER, two, T0 + 2s));  // another: from the start
	CHECK(!settling.Read(LEVER, busy, T0 + 3s));
	CHECK(!settling.Read(LEVER, two, T0 + 4s));
	CHECK(!settling.Read(LEVER, std::nullopt, T0 + 5s));  // at work again between the two
	CHECK(!settling.Read(LEVER, two, T0 + 6s));
	const auto said = settling.Read(LEVER, two, T0 + 7s);
	REQUIRE(said);
	CHECK(*said == two);
	CHECK(!settling.Any());  // once

	settling.Used(LEVER, T0);
	CHECK(!settling.Read(LEVER, busy, T0));
	CHECK(!settling.Read(LEVER, busy, T0 + 2s));  // at work by its own word, however long
	CHECK(settling.Due(T0 + 29s).size() == 1);
	settling.Used(LEVER, T0 + 29s);  // a new use begins it again
	CHECK(settling.Due(T0 + 58s).size() == 1);
	CHECK(settling.Due(T0 + 59s).empty());
	CHECK(settling.GaveUp() == 1);
	for (std::uint32_t i = 1; i <= PuzzleShare::MAX_WATCHED + 5; ++i) {
		settling.Used(i, T0);
	}
	CHECK(settling.Due(T0).size() == PuzzleShare::MAX_WATCHED);
}

TEST("puzzle share: a group is written whole, where every script is there, started and not at work")
{
	using PuzzleShare::Judge;
	const PuzzleGroup word{ { Part(LEVER, "ready", 2), Part(PILLAR, "done", 1) } };
	const auto        lever = Part(LEVER, "Ready", 1);
	const auto        pillar = Part(PILLAR, "ready", 0);
	CHECK(Judge(word, { As(lever), As(pillar) }) == Verdict::kWrite);
	CHECK(Judge(word, { As(word.parts[0]), As(word.parts[1]) }) == Verdict::kSame);
	CHECK(Judge(word, { As(word.parts[0]), As(pillar) }) == Verdict::kWrite);
	CHECK(Judge(word, { As(lever) }) == Verdict::kNever);
	CHECK(Judge(word, { As(lever), As(Part(PILLAR, "busy", 0)) }) == Verdict::kNotYet);
	CHECK(Judge(word, { As(lever), As(Part(PILLAR, "ready", 0, false)) }) == Verdict::kNotYet);  // its own start comes first
	CHECK(Judge({ { Part(PILLAR, "done", 1, false) } }, { As(pillar) }) == Verdict::kNever);     // from a game where it had none
	CHECK(Judge({ { Part(PILLAR, "busy", 1) } }, { As(pillar) }) == Verdict::kNever);
	CHECK(Judge({ { Part(PILLAR, "open", 1) } }, { As(pillar) }) == Verdict::kNever);  // no such state
	CHECK(Judge({ { Part(PILLAR, "", 1) } }, { As(pillar) }) == Verdict::kWrite);      // the empty one every script has
	CHECK(Judge(word, { As(lever), As(pillar, { "ready", "done" }, { "doonce" }) }) == Verdict::kNever);  // not shared here
	auto other = pillar;
	other.scripts[0].type = "another";
	CHECK(Judge(word, { As(lever), As(other) }) == Verdict::kNever);
	other = pillar;
	other.scripts[0].values[0] = PuzzleValue::Of("count", 0.0f);
	CHECK(Judge(word, { As(lever), As(other) }) == Verdict::kNever);
	other.scripts[0].values.erase(other.scripts[0].values.begin());
	CHECK(Judge(word, { As(lever), As(other) }) == Verdict::kNever);
}

TEST("puzzle share: a word is looked at once its things are in, a second after, and again each time they load")
{
	PuzzleShare::Following following;
	std::set<std::uint32_t> loaded;
	const auto              see = [&](PuzzleShare::Clock::time_point a_at) { following.See([&](std::uint32_t a_ref) { return loaded.contains(a_ref); }, a_at); };
	const PuzzleGroup       word{ { Part(LEVER, "ready", 2), Part(PILLAR, "done", 1) } };
	following.Heard(word, false, T0);
	loaded = { LEVER };
	see(T0 + 5s);
	CHECK(following.Due(T0 + 10s).empty());  // one is not in
	loaded = { LEVER, PILLAR };
	see(T0 + 10s);
	CHECK(following.Due(T0 + 10500ms).empty());
	REQUIRE(following.Due(T0 + 11s).size() == 1);
	CHECK(following.Due(T0 + 11s)[0].word == word);
	CHECK(following.Due(T0 + 12s).size() == 1);  // till it is done
	following.Done(PILLAR, false);
	see(T0 + 12s);
	CHECK(following.Due(T0 + 13s).empty());
	loaded.clear();
	see(T0 + 20s);
	loaded = { LEVER, PILLAR };
	see(T0 + 30s);
	CHECK(following.Due(T0 + 31s).size() == 1);  // they may have set themselves back
	CHECK(following.Due(T0 + 60s).empty());
	CHECK(following.GaveUp() == 1);

	// our own use's: this world stands so, till it loads again
	following.Heard({ { Part(LEVER, "ready", 3) } }, true, T0 + 70s);
	see(T0 + 71s);
	CHECK(following.Due(T0 + 72s).empty());
	// a friend's while they are in
	following.Heard({ { Part(LEVER, "ready", 4), Part(OTHER, "done", 1) } }, false, T0 + 80s);
	loaded.insert(OTHER);
	see(T0 + 80s);
	REQUIRE(following.Due(T0 + 81s).size() == 1);
	CHECK(following.Due(T0 + 81s)[0].word.parts.size() == 3);
	following.Used(OTHER);
	CHECK(following.Due(T0 + 82s).empty());
	following.Forget(LEVER);
	CHECK(following.Size() == 0);
	loaded.clear();
	see(T0 + 90s);
	loaded = { LEVER, PILLAR, OTHER };
	see(T0 + 91s);
	CHECK(following.Due(T0 + 93s).empty());
}

TEST("puzzle share: once a word stood here, a later load looks again only for the scripts that set themselves back")
{
	PuzzleShare::Following  following;
	std::set<std::uint32_t> loaded{ LEVER, PILLAR };
	const auto              see = [&](PuzzleShare::Clock::time_point a_at) { following.See([&](std::uint32_t a_ref) { return loaded.contains(a_ref); }, a_at); };
	const auto              again = [&](PuzzleShare::Clock::time_point a_at) {
		loaded.clear();
		see(a_at);
		loaded = { LEVER, PILLAR };
		see(a_at);
		return following.Due(a_at + 1s);
	};
	const PuzzleGroup word{ { Part(LEVER, "ready", 2), Part(PILLAR, "done", 1) } };
	following.Heard(word, false, T0);
	see(T0);
	REQUIRE(following.Due(T0 + 1s).size() == 1);
	CHECK(!following.Due(T0 + 1s)[0].again);
	following.Done(LEVER, false);
	REQUIRE(again(T0 + 10s).size() == 1);
	CHECK(!again(T0 + 10s)[0].again);  // it could not be made, or was not written
	following.Done(LEVER, true);
	REQUIRE(again(T0 + 20s).size() == 1);
	CHECK(again(T0 + 20s)[0].again);
	following.Done(LEVER, true);
	following.Heard(word, false, T0 + 30s);  // told again, nothing new: what the scripts did since stays
	CHECK(following.Due(T0 + 32s).empty());
	following.Heard({ { Part(PILLAR, "ready", 0) } }, false, T0 + 40s);
	REQUIRE(following.Due(T0 + 41s).size() == 1);
	CHECK(!following.Due(T0 + 41s)[0].again);
	following.Heard({ { Part(PILLAR, "done", 1) } }, true, T0 + 50s);  // our own
	CHECK(following.Due(T0 + 52s).empty());
	CHECK(again(T0 + 60s)[0].again);

	auto two = word;
	two.parts[1].scripts[0].type = "karthpillar";
	const auto only = PuzzleShare::OnlyResets(two, [](const std::string& a_type) { return a_type == "karthpillar"; });
	CHECK((only == PuzzleGroup{ { two.parts[1] } }));
	CHECK(PuzzleShare::OnlyResets(two, [](const std::string&) { return false; }).parts.empty());
}

TEST("puzzle share: after any use the word before it is no longer made, however long the one that follows takes")
{
	PuzzleShare::Following following;
	const auto             see = [&](PuzzleShare::Clock::time_point a_at) { following.See([](std::uint32_t) { return true; }, a_at); };
	following.Heard({ { Part(LEVER, "ready", 2), Part(PILLAR, "done", 1) } }, false, T0);
	see(T0);
	following.Used(PILLAR);
	see(T0 + 1s);
	CHECK(following.Due(T0 + 2s).empty());
	CHECK(following.Find(LEVER) == nullptr);
	CHECK(following.Waiting() == 0);
	see(T0 + 100s);  // never said: nothing is made of it later either
	CHECK(following.Due(T0 + 102s).empty());
	following.Heard({ { Part(LEVER, "ready", 3) } }, false, T0 + 110s);  // of another of its things
	see(T0 + 110s);
	CHECK(following.Due(T0 + 111s).empty());
	following.Heard({ { Part(PILLAR, "ready", 0) } }, false, T0 + 120s);
	see(T0 + 120s);
	REQUIRE(following.Due(T0 + 121s).size() == 1);
	CHECK((following.Due(T0 + 121s)[0].word == PuzzleGroup{ { Part(LEVER, "ready", 3), Part(PILLAR, "ready", 0) } }));
}

TEST("puzzle share: a thing with scripts that is not loaded makes its group one for later")
{
	using PuzzleShare::Member;
	using PuzzleShare::MemberOf;
	CHECK(MemberOf({ .may = true, .loaded = true, .scripted = true }) == Member::kIn);
	CHECK(MemberOf({ .may = true, .loaded = true }) == Member::kIn);
	CHECK(MemberOf({ .may = true, .scripted = true }) == Member::kNotNow);
	CHECK(MemberOf({ .may = true }) == Member::kOut);
	CHECK(MemberOf({ .loaded = true, .scripted = true }) == Member::kOut);  // a door has its own word
	CHECK(MemberOf({ .scripted = true }) == Member::kOut);
}

TEST("puzzle share: what is due is looked at four times a second at most")
{
	PuzzleShare::Pace pace;
	int               looks = 0;
	for (int ms = 0; ms < 1000; ++ms) {
		looks += pace.Go(T0 + std::chrono::milliseconds{ ms }) ? 1 : 0;
	}
	CHECK(looks == 4);
}
