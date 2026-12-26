#include "Test.h"

#include "game/AltarScripts.h"
#include "game/PexRead.h"

#include <map>
#include <set>
#include <string>
#include <vector>

// Which things an altar's script takes from its user, read from its compiled code (src/game/AltarScripts.h; docs/DESIGN.md,
// "Altars that take armor or weapons"). The scripts here are made up, in the shapes the game's own have.

using PexRead::Function;
using PexRead::Instruction;
using PexRead::Script;
using Names = std::set<std::string>;

namespace
{
	Instruction Method(std::string a_name, std::string a_on, std::string a_result, std::vector<std::string> a_args = {})
	{
		Instruction i{ .op = PexRead::kCallMethod, .args = { std::move(a_name), std::move(a_on), std::move(a_result) } };
		i.args.insert(i.args.end(), a_args.begin(), a_args.end());
		return i;
	}
	Instruction Player(std::string a_result) { return { .op = PexRead::kCallStatic, .args = { "Game", "GetPlayer", std::move(a_result) } }; }
	Instruction Set(std::string a_to, std::string a_from) { return { .op = PexRead::kAssign, .args = { std::move(a_to), std::move(a_from) } }; }
	Function    Code(std::string a_name, std::vector<Instruction> a_code, std::string a_state = {})
	{
		return { .name = std::move(a_name), .state = std::move(a_state), .params = { { "akActionRef", "ObjectReference" } },
			.locals = { { "::temp0", "Actor" }, { "::temp1", "Form" }, { "::none", "None" } }, .code = std::move(a_code) };
	}
	Instruction Takes(std::string a_from, std::string a_what) { return Method("RemoveItem", std::move(a_from), "::none", { std::move(a_what), "1", "True", "None" }); }

	Names Of(std::vector<Function> a_functions, std::string a_parent = "ObjectReference", std::vector<Script> a_more = {})
	{
		std::map<std::string, Script> scripts;
		const auto                    add = [&](Script a_script) { scripts[PexRead::Lowered(a_script.name)] = std::move(a_script); };
		add({ .name = "Form" });
		add({ .name = "Game" });
		add({ .name = "ObjectReference", .parent = "Form", .functions = { { .name = "RemoveItem" }, { .name = "GetItemCount" }, { .name = "Activate" }, { .name = "OnActivate" } } });
		add({ .name = "Actor", .parent = "ObjectReference", .functions = { { .name = "GetEquippedWeapon" } } });
		for (auto& one : a_more) {
			add(std::move(one));
		}
		add({ .name = "ModAltar", .parent = std::move(a_parent), .variables = { { "::Mask_var", "Armor" }, { "::Sword_var", "Weapon" }, { "::Chest_var", "ObjectReference" }, { "who", "Actor" } },
			.functions = std::move(a_functions) });
		return AltarScripts::Takes("modALTAR", [&](std::string_view a_name) -> const Script* {
			const auto it = scripts.find(PexRead::Lowered(a_name));
			return it == scripts.end() ? nullptr : &it->second;
		});
	}
	const Names MASK{ "::mask_var" };
}

TEST("altar scripts: what a use takes from its user or from the player is found, by its property")
{
	CHECK(Of({ Code("OnActivate", { Takes("akActionRef", "::Mask_var") }) }) == MASK);
	CHECK(Of({ Code("onACTIVATE", { Player("::temp0"), Takes("::temp0", "::Mask_var") }, "waiting") }) == MASK);
	CHECK((Of({ Code("OnActivate", { Takes("akActionRef", "::Mask_var"), Takes("akActionRef", "::Sword_var") }) }) == Names{ "::mask_var", "::sword_var" }));
}

TEST("altar scripts: one that only asks, or takes from a chest, or what a hand holds, is none")
{
	CHECK(Of({ Code("OnActivate", { Method("GetItemCount", "akActionRef", "::temp1", { "::Mask_var" }) }) }).empty());  // an ore vein's pickaxe
	CHECK(Of({ Code("OnActivate", { Takes("::Chest_var", "::Mask_var") }) }).empty());
	CHECK(Of({ Code("OnActivate", { Method("GetEquippedWeapon", "akActionRef", "::temp1", { "False" }), Takes("akActionRef", "::temp1") }) }).empty());  // a rack
	CHECK(Of({ Code("OnLoad", { Player("::temp0"), Takes("::temp0", "::Mask_var") }) }).empty());  // no use's doing
	CHECK(Of({}).empty());
}

TEST("altar scripts: a use is followed into the script's own functions, its timer, its states and the type it extends")
{
	const auto takes = [](const char* a_in) { return Code(a_in, { Player("::temp0"), Takes("::temp0", "::Mask_var") }); };
	CHECK(Of({ Code("OnActivate", { Method("Lay", "self", "::none", { "akActionRef" }) }), Code("Lay", { Takes("akActionRef", "::Mask_var") }) }) == MASK);
	CHECK(Of({ Code("OnActivate", { Method("RegisterForSingleUpdate", "self", "::none", { "1.0" }) }), takes("OnUpdate") }) == MASK);
	CHECK(Of({ Code("OnActivate", { Method("GotoState", "self", "::none", { "\"laid\"" }) }), takes("OnBeginState") }) == MASK);
	CHECK(Of({ Code("OnActivate", {}), takes("OnUpdate") }).empty());
	const Script base{ .name = "AltarBase", .parent = "ObjectReference", .variables = { { "::Mask_var", "Armor" } }, .functions = { Code("OnActivate", { Takes("akActionRef", "::Mask_var") }) } };
	CHECK(Of({}, "AltarBase", { base }) == MASK);
}

TEST("altar scripts: the player kept in a variable as the script loads is known at the use")
{
	CHECK(Of({ Code("OnLoad", { Player("::temp0"), Set("who", "::temp0") }), Code("OnActivate", { Takes("who", "::Mask_var") }) }) == MASK);
}
