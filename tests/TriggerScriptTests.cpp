#include "Test.h"

#include "game/PexRead.h"
#include "game/TriggerRules.h"
#include "game/TriggerScripts.h"

#include <cstdint>
#include <initializer_list>
#include <map>
#include <span>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What a trigger area's script does, read from its compiled code (docs/DESIGN.md, "Trigger areas"): the file's reader
// (src/game/PexRead.h) and the rule over it (src/game/TriggerScripts.h). The scripts here are made up, in the shapes the
// game's own have; tools/triggerscan.ps1 reads the game's own with the same rule.

using PexRead::Function;
using PexRead::Instruction;
using PexRead::Script;
using TriggerScripts::Judge;
using TriggerScripts::Verdict;

namespace
{
	Instruction Method(std::string a_name, std::string a_on, std::string a_result, std::vector<std::string> a_args = {})
	{
		Instruction i{ .op = PexRead::kCallMethod, .args = { std::move(a_name), std::move(a_on), std::move(a_result) } };
		i.args.insert(i.args.end(), a_args.begin(), a_args.end());
		return i;
	}
	Instruction Static(std::string a_type, std::string a_name, std::string a_result, std::vector<std::string> a_args = {})
	{
		Instruction i{ .op = PexRead::kCallStatic, .args = { std::move(a_type), std::move(a_name), std::move(a_result) } };
		i.args.insert(i.args.end(), a_args.begin(), a_args.end());
		return i;
	}
	Function Enter(std::vector<Instruction> a_code, std::string a_state = {})
	{
		return { .name = "onTriggerENTER", .state = std::move(a_state), .params = { { "akActionRef", "ObjectReference" } },
			.locals = { { "::temp0", "Actor" }, { "::temp1", "ObjectReference" }, { "::temp2", "Bool" } }, .code = std::move(a_code) };
	}

	class World
	{
	public:
		World()
		{
			// The game's own types: natives, and events nobody wrote, have no code.
			for (const auto* name : { "Form", "Alias", "Game", "Utility", "Debug" }) {
				Add({ .name = name });
			}
			for (const auto* name : { "Scene", "Weather", "MusicType", "Spell", "Keyword", "Sound", "Faction" }) {
				Add({ .name = name, .parent = "Form" });
			}
			Add({ .name = "ReferenceAlias", .parent = "Alias", .functions = { { .name = "GetReference" },
																   { .name = "GetActorReference", .code = { Method("GetReference", "self", "::temp0"), { .op = PexRead::kReturn, .args = { "::temp0" } } } } } });
			Add({ .name = "ObjectReference", .parent = "Form", .functions = { { .name = "Activate" }, { .name = "Enable" }, { .name = "Disable" }, { .name = "GetLinkedRef" },
																	 { .name = "OnTriggerEnter" }, { .name = "OnTriggerLeave" }, { .name = "OnTrigger" } } });
			Add({ .name = "Actor", .parent = "ObjectReference", .functions = { { .name = "Kill" }, { .name = "IsInCombat" } } });
			Add({ .name = "Quest", .parent = "Form", .functions = { { .name = "SetCurrentStageID" },
															   { .name = "SetStage", .params = { { "aiStage", "Int" } }, .code = { Method("SetCurrentStageID", "self", "::t", { "aiStage" }) } } } });
			Add({ .name = "TG08BQuestScript", .parent = "Quest" });
		}
		void Add(Script a_script) { scripts[PexRead::Lowered(a_script.name)] = std::move(a_script); }

		[[nodiscard]] TriggerScripts::Lookup Lookup() const
		{
			return [this](std::string_view a_name) -> const Script* {
				const auto it = scripts.find(PexRead::Lowered(a_name));
				return it == scripts.end() ? nullptr : &it->second;
			};
		}
		[[nodiscard]] Verdict Of(std::string_view a_type) const { return Judge(TriggerScripts::Of(a_type, Lookup())); }

		// The verdict on a script of one OnTriggerEnter with this code.
		[[nodiscard]] Verdict Enters(std::vector<Instruction> a_code)
		{
			Add({ .name = "ModTrigger", .parent = "ObjectReference",
				.variables = { { "::Gate_var", "ObjectReference" }, { "::Boss_var", "Actor" }, { "::MyQuest_var", "TG08BQuestScript" }, { "::Talk_var", "Scene" }, { "::Fog_var", "Weather" },
					{ "::Ambient_var", "MusicType" }, { "::Hurt_var", "Spell" }, { "::PlayerRef_var", "Actor" }, { "::Event_var", "Keyword" }, { "::Thud_var", "Sound" },
					{ "::Somebody_var", "ReferenceAlias" }, { "::PlayerAlias_var", "ReferenceAlias" }, { "::Chest_var", "ObjectReference" }, { "::Guards_var", "Faction" },
					{ "::PlayerFaction_var", "Faction" }, { "::Gone_var", "LostScript" }, { "who", "Actor" } },
				.functions = { Enter(std::move(a_code)) } });
			return Of("ModTrigger");
		}

	private:
		std::map<std::string, Script> scripts;
	};

	// A compiled script's bytes, as the compiler writes them, for a script of one function.
	class Writer
	{
	public:
		std::vector<std::uint8_t> bytes;

		void Number(std::uint64_t a_value, int a_size)
		{
			for (int i = a_size - 1; i >= 0; --i) {
				bytes.push_back(static_cast<std::uint8_t>(a_value >> (8 * i)));
			}
		}
		void Text(std::string_view a_text)
		{
			Number(a_text.size(), 2);
			bytes.insert(bytes.end(), a_text.begin(), a_text.end());
		}
	};
	std::vector<std::uint8_t> Compiled(bool a_debug, std::uint8_t a_op = PexRead::kCallMethod)
	{
		const std::vector<std::string> names{ "", "ModGate", "ObjectReference", "::Gate_var", "Gate", "waiting", "OnTriggerEnter", "akActionRef", "::temp0", "Bool", "Activate", "hello" };
		Writer                         w;
		w.Number(0xFA57C0DE, 4);
		w.Number(3, 1);
		w.Number(2, 1);
		w.Number(1, 2);
		w.Number(0, 8);
		w.Text("ModGate.psc");
		w.Text("someone");
		w.Text("somewhere");
		w.Number(names.size(), 2);
		for (const auto& n : names) {
			w.Text(n);
		}
		w.Number(a_debug ? 1 : 0, 1);
		if (a_debug) {
			w.Number(0, 8);
			w.Number(1, 2);
			w.Number(1, 2);
			w.Number(5, 2);
			w.Number(6, 2);
			w.Number(0, 1);
			w.Number(2, 2);
			w.Number(10, 2);
			w.Number(11, 2);
		}
		w.Number(1, 2);  // one user flag
		w.Number(4, 2);
		w.Number(0, 1);
		w.Number(1, 2);  // one script
		w.Number(1, 2);
		w.Number(0, 4);
		w.Number(2, 2);
		w.Number(0, 2);
		w.Number(0, 4);
		w.Number(5, 2);
		w.Number(1, 2);  // one variable, None at first
		w.Number(3, 2);
		w.Number(2, 2);
		w.Number(0, 4);
		w.Number(0, 1);
		w.Number(1, 2);  // one automatic property
		w.Number(4, 2);
		w.Number(2, 2);
		w.Number(0, 2);
		w.Number(0, 4);
		w.Number(7, 1);
		w.Number(3, 2);
		w.Number(1, 2);  // one state, one function
		w.Number(5, 2);
		w.Number(1, 2);
		w.Number(6, 2);
		w.Number(0, 2);
		w.Number(0, 2);
		w.Number(0, 4);
		w.Number(0, 1);
		w.Number(1, 2);  // its parameter
		w.Number(7, 2);
		w.Number(2, 2);
		w.Number(1, 2);  // its local
		w.Number(8, 2);
		w.Number(9, 2);
		w.Number(1, 2);  // callmethod Activate, ::Gate_var, ::temp0, akActionRef, False
		w.Number(a_op, 1);
		for (const int name : { 10, 3, 8 }) {
			w.Number(1, 1);
			w.Number(static_cast<std::uint64_t>(name), 2);
		}
		w.Number(3, 1);
		w.Number(2, 4);
		w.Number(1, 1);
		w.Number(7, 2);
		w.Number(5, 1);
		w.Number(0, 1);
		return w.bytes;
	}
}

TEST("trigger scripts: a compiled script is read whole, with or without what a debugger reads")
{
	for (const bool debug : { false, true }) {
		const auto script = PexRead::Read(Compiled(debug));
		REQUIRE(script);
		CHECK(script->name == "ModGate");
		CHECK(script->parent == "ObjectReference");
		REQUIRE(script->variables.size() == 2);
		CHECK(script->variables[0].name == "::Gate_var");
		CHECK(script->variables[0].type == "ObjectReference");
		REQUIRE(script->functions.size() == 1);
		const auto& f = script->functions[0];
		CHECK(f.name == "OnTriggerEnter");
		CHECK(f.state == "waiting");
		REQUIRE(f.params.size() == 1);
		CHECK(f.params[0].name == "akActionRef");
		REQUIRE(f.code.size() == 1);
		CHECK(f.code[0].op == PexRead::kCallMethod);
		CHECK((f.code[0].args == std::vector<std::string>{ "Activate", "::Gate_var", "::temp0", "akActionRef", "" }));
	}
}

TEST("trigger scripts: a file cut short, or no script at all, is not read")
{
	const auto whole = Compiled(true);
	REQUIRE(PexRead::Read(whole));
	for (std::size_t size = 0; size < whole.size(); ++size) {
		CHECK(!PexRead::Read(std::span{ whole }.first(size)));
	}
	CHECK(!PexRead::Read(Compiled(true, PexRead::kLastOp + 1)));  // an instruction there is none of
	auto other = whole;
	other[0] = 0xDE;  // Fallout 4's byte order
	CHECK(!PexRead::Read(other));
}

TEST("trigger scripts: a script answers a walk in only with code for it, its own or a type's it extends")
{
	World w;
	w.Add({ .name = "PlainPot", .parent = "ObjectReference", .functions = { { .name = "OnActivate", .code = { Method("Activate", "self", "::t") } } } });
	w.Add({ .name = "BaseBox", .parent = "ObjectReference", .variables = { { "::Gate_var", "ObjectReference" } }, .functions = { Enter({ Method("Enable", "::Gate_var", "::t") }, "waiting") } });
	w.Add({ .name = "ModBox", .parent = "BaseBox" });
	// ObjectReference declares every event: every scripted thing in the world answered by that.
	CHECK(!TriggerScripts::AnswersEnter("PlainPot", w.Lookup()));
	CHECK(TriggerScripts::AnswersEnter("BaseBox", w.Lookup()));
	CHECK(TriggerScripts::AnswersEnter("modbox", w.Lookup()));
	CHECK(w.Of("ModBox") == Verdict::kShared);
	CHECK(w.Of("NotThere") == Verdict::kUnread);
}

TEST("trigger scripts: a script that answers a hit is told by its code, its own or a type's it extends")
{
	World w;
	w.Add({ .name = "PlainPot", .parent = "ObjectReference", .functions = { { .name = "OnActivate", .code = { Method("Activate", "self", "::t") } }, { .name = "OnHit" } } });
	w.Add({ .name = "Root", .parent = "ObjectReference", .functions = { { .name = "onhit", .state = "waiting", .code = { Method("PlayAnimation", "self", "::t") } } } });
	w.Add({ .name = "ModRoot", .parent = "Root" });
	CHECK(!TriggerScripts::AnswersHit("PlainPot", w.Lookup()));
	CHECK(TriggerScripts::AnswersHit("Root", w.Lookup()));
	CHECK(TriggerScripts::AnswersHit("modroot", w.Lookup()));
	CHECK(!TriggerScripts::AnswersHit("NotThere", w.Lookup()));
}

TEST("trigger scripts: a gate, an ambush, a scene, another script's variable are the world's: shared")
{
	World w;
	// the shape of most: if akActionRef == Game.GetPlayer()
	const auto asPlayer = [](Instruction a_then) {
		return std::vector<Instruction>{ Static("Game", "GetPlayer", "::temp0"), { .op = PexRead::kCast, .args = { "::temp1", "::temp0" } }, { .op = 15, .args = { "::temp2", "akActionRef", "::temp1" } },
			{ .op = PexRead::kJumpUnless, .args = { "::temp2", "" } }, std::move(a_then) };
	};
	CHECK(w.Enters(asPlayer(Method("Activate", "::Gate_var", "::t", { "self" }))) == Verdict::kShared);
	CHECK(w.Enters(asPlayer(Method("Activate", "self", "::t", { "self" }))) == Verdict::kShared);  // its children: an ambush
	CHECK(w.Enters(asPlayer(Method("Start", "::Talk_var", "::t"))) == Verdict::kShared);
	CHECK(w.Enters(asPlayer(Method("Kill", "::Boss_var", "::t"))) == Verdict::kShared);
	CHECK(w.Enters(asPlayer({ .op = PexRead::kPropSet, .args = { "MetTheKing", "::MyQuest_var", "" } })) == Verdict::kShared);
	// a stage and the world too: the quest's sharing carries only the stage
	CHECK(w.Enters({ Method("SetStage", "::MyQuest_var", "::t", { "" }), Method("Enable", "::Gate_var", "::t") }) == Verdict::kShared);
}

TEST("trigger scripts: what is done to the one who walked in stays theirs")
{
	World w;
	CHECK(w.Enters({ Method("Kill", "akActionRef", "::t") }) == Verdict::kPlayer);
	CHECK(w.Enters({ Static("Game", "GetPlayer", "::temp0"), Method("RemoveAllItems", "::temp0", "::t") }) == Verdict::kPlayer);
	CHECK(w.Enters({ Static("Game", "GetPlayer", "::temp0"), { .op = PexRead::kAssign, .args = { "who", "::temp0" } }, Method("AddItem", "who", "::t") }) == Verdict::kPlayer);
	CHECK(w.Enters({ Method("MoveTo", "::PlayerRef_var", "::t", { "::Gate_var" }) }) == Verdict::kPlayer);
	CHECK(w.Enters({ Method("Cast", "::Hurt_var", "::t", { "self", "akActionRef" }) }) == Verdict::kPlayer);
	CHECK(w.Enters({ Method("MoveTo", "::Boss_var", "::t", { "akActionRef" }) }) == Verdict::kPlayer);  // brought to them: where they stand
	CHECK(w.Enters({ Method("Add", "::Ambient_var", "::t") }) == Verdict::kPlayer);
	CHECK(w.Enters({ Static("Game", "DisablePlayerControls", "::t") }) == Verdict::kPlayer);
	// with a gate opened as well it is still theirs: nobody else is to be hurt by it
	CHECK(w.Enters({ Method("Activate", "::Gate_var", "::t"), Method("Kill", "akActionRef", "::t") }) == Verdict::kPlayer);
	// asked, not done to: no harm in it
	CHECK(w.Enters({ Method("IsInCombat", "akActionRef", "::temp2"), Method("Enable", "::Gate_var", "::t") }) == Verdict::kShared);
	// a variable that held the player and holds another now
	CHECK(w.Enters({ Static("Game", "GetPlayer", "::temp0"), Method("GetLinkedRef", "self", "::temp0"), Method("Kill", "::temp0", "::t") }) == Verdict::kShared);
}

TEST("trigger scripts: the calls are followed, into its own functions, its timer and another script's")
{
	World w;
	w.Add({ .name = "HurtBox", .parent = "ObjectReference",
		.functions = { Enter({ Method("Punish", "self", "::t", { "akActionRef" }) }), { .name = "Punish", .params = { { "whom", "ObjectReference" } }, .code = { Method("Kill", "whom", "::t") } } } });
	CHECK(w.Of("HurtBox") == Verdict::kPlayer);
	w.Add({ .name = "KindBox", .parent = "ObjectReference",
		.functions = { Enter({ Method("Open", "self", "::t", { "self" }) }), { .name = "Open", .params = { { "whom", "ObjectReference" } }, .code = { Method("Activate", "whom", "::t") } } } });
	CHECK(w.Of("KindBox") == Verdict::kShared);  // the same call, not given the player
	w.Add({ .name = "LateBox", .parent = "ObjectReference",
		.functions = { Enter({ Method("RegisterForSingleUpdate", "self", "::t", { "" }) }), { .name = "OnUpdate", .code = { Static("Utility", "RandomInt", "::t") } } } });
	CHECK(w.Of("LateBox") == Verdict::kChance);
	w.Add({ .name = "RestoringQuest", .parent = "Quest", .functions = { { .name = "Heal", .code = { Static("Game", "GetPlayer", "p"), Method("RestoreActorValue", "p", "::t") } } } });
	w.Add({ .name = "AskingBox", .parent = "ObjectReference", .variables = { { "::Owner_var", "RestoringQuest" } }, .functions = { Enter({ Method("Heal", "::Owner_var", "::t") }) } });
	CHECK(w.Of("AskingBox") == Verdict::kPlayer);
	w.Add({ .name = "Ring", .parent = "ObjectReference", .functions = { Enter({ Method("Around", "self", "::t") }), { .name = "Around", .code = { Method("Around", "self", "::t") } } } });
	CHECK(w.Of("Ring") == Verdict::kNothing);  // one that calls itself ends
}

TEST("trigger scripts: who walked in, kept in the script's own memory, is the player wherever it is used")
{
	World      w;
	const auto box = [&](std::vector<Instruction> a_enter, std::vector<Instruction> a_later, std::vector<PexRead::Named> a_memory) {
		a_enter.push_back(Method("RegisterForSingleUpdate", "self", "::t", { "" }));
		w.Add({ .name = "PatientBox", .parent = "ObjectReference", .variables = std::move(a_memory),
			.functions = { Enter(std::move(a_enter)), { .name = "OnUpdate", .locals = { { "::temp0", "Actor" } }, .code = std::move(a_later) } } });
		return w.Of("PatientBox");
	};
	const Instruction keep{ .op = PexRead::kAssign, .args = { "guest", "akActionRef" } };
	// moved two seconds after they walked in
	CHECK(box({ keep }, { Method("MoveTo", "guest", "::t", { "::Gate_var" }) }, { { "guest", "ObjectReference" }, { "::Gate_var", "ObjectReference" } }) == Verdict::kPlayer);
	// another variable of its is not them
	CHECK(box({ keep }, { Method("Activate", "::Gate_var", "::t") }, { { "guest", "ObjectReference" }, { "::Gate_var", "ObjectReference" } }) == Verdict::kShared);
	// kept as a property, read back as one
	CHECK(box({ { .op = PexRead::kPropSet, .args = { "Guest", "self", "akActionRef" } } },
			  { { .op = PexRead::kPropGet, .args = { "Guest", "self", "::temp0" } }, Method("Kill", "::temp0", "::t") }, { { "::Guest_var", "Actor" } }) == Verdict::kPlayer);
	// used by a function walked before the one that keeps them
	w.Add({ .name = "LoopBox", .parent = "ObjectReference", .variables = { { "guest", "ObjectReference" } },
		.functions = { Enter({ Method("Punish", "self", "::t"), keep }), { .name = "Punish", .code = { Method("Kill", "guest", "::t") } } } });
	CHECK(w.Of("LoopBox") == Verdict::kPlayer);
	// put there on one way through the code, another on the other
	CHECK(w.Enters({ Static("Game", "GetPlayer", "::temp0"), { .op = PexRead::kAssign, .args = { "who", "::temp0" } }, { .op = PexRead::kJumpIf, .args = { "::temp2", "" } },
			  { .op = PexRead::kAssign, .args = { "who", "::Boss_var" } }, Method("Kill", "who", "::t") }) == Verdict::kPlayer);
	// handed back by a function of its own
	w.Add({ .name = "AskBox", .parent = "ObjectReference",
		.functions = { Enter({ Method("Whom", "self", "::temp0"), Method("Kill", "::temp0", "::t") }),
			{ .name = "Whom", .locals = { { "::temp3", "Actor" } }, .code = { Static("Game", "GetPlayer", "::temp3"), { .op = PexRead::kReturn, .args = { "::temp3" } } } } } });
	CHECK(w.Of("AskBox") == Verdict::kPlayer);
}

TEST("trigger scripts: items, spells, moves and damage to someone the code can't name are the player's")
{
	World w;
	for (const auto* deed : { "AddItem", "AddSpell", "MoveTo", "DamageActorValue", "Kill" }) {
		CHECK(w.Enters({ Method("GetReference", "::Somebody_var", "::temp0"), Method(deed, "::temp0", "::t") }) == Verdict::kPlayer);
	}
	CHECK(w.Enters({ Method("GetActorReference", "::Somebody_var", "::temp0"), Method("AddItem", "::temp0", "::t") }) == Verdict::kPlayer);
	CHECK(w.Enters({ Static("Game", "GetForm", "::temp0", { "" }), { .op = PexRead::kCast, .args = { "::temp1", "::temp0" } }, Method("AddItem", "::temp1", "::t") }) == Verdict::kPlayer);
	CHECK(w.Enters({ { .op = PexRead::kPropGet, .args = { "Victim", "::MyQuest_var", "::temp0" } }, Method("AddItem", "::temp0", "::t") }) == Verdict::kPlayer);  // another script's
	CHECK(w.Enters({ Method("GetReference", "::Somebody_var", "::temp0"), Method("Cast", "::Hurt_var", "::t", { "self", "::temp0" }) }) == Verdict::kPlayer);
	// what is no harm to them stays shared: an alias's gate opened, its guard woken
	CHECK(w.Enters({ Method("GetReference", "::Somebody_var", "::temp0"), Method("Enable", "::temp0", "::t") }) == Verdict::kShared);
	// an alias, an actor or a faction named for the player is theirs, whatever is done
	CHECK(w.Enters({ Method("GetReference", "::PlayerAlias_var", "::temp0"), Method("EvaluatePackage", "::temp0", "::t") }) == Verdict::kPlayer);
	CHECK(w.Enters({ Method("SetEnemy", "::Guards_var", "::t", { "::PlayerFaction_var" }) }) == Verdict::kPlayer);
	// an actor the record names is the author's choice, no unknown one
	CHECK(w.Enters({ Method("MoveTo", "::Boss_var", "::t", { "::Gate_var" }) }) == Verdict::kShared);
}

TEST("trigger scripts: a chest that hands its things to the player is theirs")
{
	World w;
	CHECK(w.Enters({ Static("Game", "GetPlayer", "::temp0"), Method("RemoveAllItems", "::Chest_var", "::t", { "::temp0" }) }) == Verdict::kPlayer);
	CHECK(w.Enters({ Method("RemoveItem", "::Chest_var", "::t", { "", "", "", "akActionRef" }) }) == Verdict::kPlayer);
	CHECK(w.Enters({ Method("GetReference", "::Somebody_var", "::temp0"), Method("RemoveAllItems", "::Chest_var", "::t", { "::temp0" }) }) == Verdict::kPlayer);
	CHECK(w.Enters({ Method("RemoveAllItems", "::Chest_var", "::t", { "::Gate_var" }) }) == Verdict::kShared);  // into another chest
}

TEST("trigger scripts: a helper that can't be read, or lies too deep, leaves the area to each game")
{
	World w;
	CHECK(w.Enters({ Method("Punish", "::Gone_var", "::t", { "akActionRef" }) }) == Verdict::kUnread);
	CHECK(w.Enters({ Static("LostScript", "Punish", "::t"), Method("Enable", "::Gate_var", "::t") }) == Verdict::kUnread);
	w.Add({ .name = "Orphan", .parent = "LostScript", .functions = { Enter({ Method("Activate", "self", "::t") }) } });
	CHECK(w.Of("Orphan") == Verdict::kUnread);  // what it extends may answer more
	// a chain of calls: read to its end, unless it goes deeper than the walk
	const auto chain = [&](int a_length) {
		Script script{ .name = "Deep", .parent = "ObjectReference", .functions = { Enter({ Method("F1", "self", "::t") }) } };
		for (int i = 1; i <= a_length; ++i) {
			script.functions.push_back({ .name = "F" + std::to_string(i), .code = { Method(i < a_length ? "F" + std::to_string(i + 1) : "Activate", "self", "::t") } });
		}
		w.Add(std::move(script));
		return w.Of("Deep");
	};
	CHECK(chain(TriggerScripts::MAX_DEPTH) == Verdict::kShared);
	CHECK(chain(TriggerScripts::MAX_DEPTH + 1) == Verdict::kUnread);
}

TEST("trigger scripts: one that goes to another state of its own tells by it whether it has done its part")
{
	World w;
	CHECK(w.Enters({ Method("GotoState", "self", "::t", { "" }), Method("Enable", "::Gate_var", "::t") }) == Verdict::kShared);
	CHECK((TriggerScripts::Of("ModTrigger", w.Lookup()) & TriggerScripts::kMovesOn) != 0);
	CHECK(w.Enters({ Method("Enable", "::Gate_var", "::t") }) == Verdict::kShared);
	CHECK((TriggerScripts::Of("ModTrigger", w.Lookup()) & TriggerScripts::kMovesOn) == 0);
}

TEST("trigger scripts: a walk out answered, a die rolled, a story asked for, the weather: each game's own")
{
	World w;
	w.Add({ .name = "Plate", .parent = "ObjectReference", .functions = { Enter({ Method("Activate", "self", "::t") }), { .name = "OnTriggerLeave", .code = { Method("Activate", "self", "::t") } } } });
	CHECK(w.Of("Plate") == Verdict::kLeave);
	w.Add({ .name = "Pond", .parent = "ObjectReference", .functions = { Enter({ Method("Activate", "self", "::t") }), { .name = "ontrigger", .code = { Method("Activate", "self", "::t") } } } });
	CHECK(w.Of("Pond") == Verdict::kLeave);
	CHECK(w.Enters({ Static("Utility", "RandomFloat", "::t"), Method("Enable", "::Gate_var", "::t") }) == Verdict::kChance);
	CHECK(w.Enters({ Method("SendStoryEventAndWait", "::Event_var", "::t") }) == Verdict::kStory);
	CHECK(w.Enters({ Method("SetActive", "::Fog_var", "::t") }) == Verdict::kWeather);
}

TEST("trigger scripts: a quest's stage alone is left to the quests' sharing, a sound or its own end to each game")
{
	World w;
	CHECK(w.Enters({ Method("SetStage", "::MyQuest_var", "::t", { "" }), Method("Disable", "self", "::t") }) == Verdict::kQuest);
	CHECK(w.Enters({ Method("SetObjectiveCompleted", "::MyQuest_var", "::t") }) == Verdict::kQuest);
	CHECK(w.Enters({ Method("Play", "::Thud_var", "::t"), Method("Delete", "self", "::t") }) == Verdict::kNothing);
	CHECK(w.Enters({ { .op = PexRead::kPropSet, .args = { "Done", "self", "" } } }) == Verdict::kNothing);
	CHECK(w.Enters({ Method("Disable", "::Gate_var", "::t") }) == Verdict::kShared);  // another's end is the world's
}
