#pragma once

#include "game/PexRead.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What of a script says how a puzzle stands, read from its own compiled code (docs/DESIGN.md, "Puzzles"), so a mod's puzzle is
// found as the game's own are and no list of names is kept. Free of the game (tests/PuzzleShareTests.cpp); src/game/PuzzleStates.cpp
// hands it the files.
//
// Shared are the plain variables (true or false, whole numbers, numbers) that some code changes: its own, or as a property another
// script sets (the pillar counts itself in on its lever). One nobody changes is as the plugin made it in every game.
//
// A script that keeps something else in a variable (a reference, a form, a text) is left out whole when its code may go by what
// was kept: the state alone, without the thing it was reached with, would have it work on nothing. Harmless is one set only as
// the thing loads or is made (every game that has it loaded has set its own), and one that no function reads before setting it.
//
// One whose use does more than change its own puzzle is left out whole too: it gives or takes items, spells, perks or shouts, or
// changes a global. Its state goes with what it did to one player or one world, and that is not said with it. Its calls into other
// scripts are followed, by the type of what they are made on; one that leads nowhere to be read counts as such a one.
namespace PuzzleScripts
{
	// A script by its type's name, or null when there is none to read. What it hands out must live as long as the call.
	using Lookup = std::function<const PexRead::Script*(std::string_view)>;

	inline constexpr int         MAX_PARENTS = 16;
	inline constexpr std::size_t MAX_FOLLOWED = 256;  // functions of other scripts looked into, for one script

	struct Shape
	{
		bool                  readable = false;  // it and all it extends
		std::set<std::string> changes;           // its plain variables its own code changes, in small letters
		std::set<std::string> plain;             // ... and every one it has
		std::set<std::string> sets;              // the properties its code sets on others, in small letters
		std::set<std::string> starts;            // true-or-false ones set true as it loads: false until its own start has run
		bool                  keeps = false;     // it may go by a thing kept in a variable: never shared
		bool                  states = false;    // it goes from state to state
		bool                  acts = false;      // it changes more than its puzzle: never shared
		bool                  resets = false;    // it goes to a state, or sets a plain variable but its own start's, each time it loads
	};

	namespace detail
	{
		using PexRead::Lowered;
		using PexRead::Same;

		[[nodiscard]] inline bool Plain(std::string_view a_type) { return Same(a_type, "bool") || Same(a_type, "int") || Same(a_type, "float"); }

		// The events every game with the thing loaded has had.
		[[nodiscard]] inline bool AsItLoads(std::string_view a_event)
		{
			return Same(a_event, "OnInit") || Same(a_event, "OnLoad") || Same(a_event, "OnCellLoad") || Same(a_event, "OnCellAttach") || Same(a_event, "OnAttachedToCell");
		}

		// Which argument of an instruction is written, -1 for none.
		[[nodiscard]] constexpr int Target(std::uint8_t a_op)
		{
			if (a_op >= 1 && a_op <= 19) {
				return 0;  // sums, assign, cast, compare
			}
			switch (a_op) {
			case PexRead::kCallMethod:
			case PexRead::kCallStatic:
			case PexRead::kPropGet:
				return 2;
			case PexRead::kCallParent:
			case PexRead::kArrayFind:
			case PexRead::kArrayFindLast:
				return 1;
			case 27:  // texts joined
			case 30:  // an array made
			case 31:  // its length
			case PexRead::kArrayGet:
				return 0;
			default:
				return -1;
			}
		}

		[[nodiscard]] inline std::string Automatic(std::string_view a_property) { return "::" + Lowered(a_property) + "_var"; }

		[[nodiscard]] inline bool Local(const PexRead::Function& a_in, std::string_view a_name)
		{
			const auto named = [&](const PexRead::Named& a_v) { return Same(a_v.name, a_name); };
			return std::ranges::any_of(a_in.params, named) || std::ranges::any_of(a_in.locals, named);
		}

		[[nodiscard]] inline bool Reads(const PexRead::Instruction& a_i, std::string_view a_variable)
		{
			const int target = Target(a_i.op);
			for (std::size_t k = 0; k < a_i.args.size(); ++k) {
				const bool name = (a_i.op == PexRead::kCallMethod || a_i.op == PexRead::kCallParent || a_i.op == PexRead::kPropGet || a_i.op == PexRead::kPropSet) && k == 0;
				if (static_cast<int>(k) != target && !name && Same(a_i.args[k], a_variable)) {
					return true;
				}
			}
			return false;
		}
		[[nodiscard]] inline bool Writes(const PexRead::Instruction& a_i, std::string_view a_variable)
		{
			const int target = Target(a_i.op);
			return target >= 0 && static_cast<std::size_t>(target) < a_i.args.size() && Same(a_i.args[static_cast<std::size_t>(target)], a_variable);
		}

		// Whether a function may read what a variable held before it: a read that no writing surely comes before. One surely does
		// when no jump leads past it.
		[[nodiscard]] inline bool ReadsOld(const PexRead::Function& a_in, std::string_view a_variable)
		{
			if (Local(a_in, a_variable)) {
				return false;
			}
			for (std::size_t i = 0; i < a_in.code.size(); ++i) {
				if (Reads(a_in.code[i], a_variable)) {
					return true;
				}
				if (Writes(a_in.code[i], a_variable) && std::ranges::none_of(a_in.code.begin(), a_in.code.begin() + static_cast<std::ptrdiff_t>(i), [](const PexRead::Instruction& a_i) {
						return a_i.op == PexRead::kJump || a_i.op == PexRead::kJumpIf || a_i.op == PexRead::kJumpUnless || a_i.op == PexRead::kReturn;
					})) {
					return false;
				}
			}
			return false;
		}
	}

	namespace detail
	{
		// The loads that come again: a thing is made (OnInit) once.
		[[nodiscard]] inline bool EachLoad(std::string_view a_event) { return AsItLoads(a_event) && !Same(a_event, "OnInit"); }

		// The game's own functions that give, take or change what is no puzzle's.
		[[nodiscard]] inline bool ActsByName(std::string_view a_function)
		{
			static const std::set<std::string, std::less<>> NAMES{
				"additem", "removeitem", "removeallitems", "dropobject", "equipitem", "equipitembyid",           // items
				"addspell", "removespell", "addperk", "removeperk", "addshout", "removeshout",                   // what a player has learned
				"teachword", "unlockword", "learneffect", "learnnexteffect", "learnalleffects", "setplayerknows",
				"modactorvalue", "modav", "setactorvalue", "setav", "forceactorvalue", "forceav",                // what they are: souls, health, a skill
				"advanceskill", "incrementskill", "incrementskillby", "addperkpoints", "modperkpoints", "setperkpoints",
				"addtofaction", "removefromfaction", "setfactionrank", "modfactionrank", "setcrimegold", "modcrimegold", "setcrimegoldviolent",
				"modobjectiveglobal", "setvalue", "setvalueint", "mod",                                          // globals
			};
			return NAMES.contains(Lowered(a_function));
		}
		// What the compiler gives every script to go from state to state.
		[[nodiscard]] inline bool OfStates(std::string_view a_function)
		{
			return Same(a_function, "GotoState") || Same(a_function, "GetState") || Same(a_function, "onBeginState") || Same(a_function, "onEndState");
		}
		// The two the game's things extend: what they have is only looked into where it is called.
		[[nodiscard]] inline bool OfTheGame(std::string_view a_type) { return Same(a_type, "ObjectReference") || Same(a_type, "Form"); }

		using Chain = std::vector<const PexRead::Script*>;

		// A script and all it extends, itself first; empty when one of them is not to be read.
		[[nodiscard]] inline Chain ChainOf(std::string_view a_type, const Lookup& a_lookup)
		{
			Chain out;
			auto  script = a_type.empty() ? nullptr : a_lookup(a_type);
			for (int d = 0; script && d < MAX_PARENTS; ++d) {
				out.push_back(script);
				if (script->parent.empty()) {
					return out;
				}
				script = a_lookup(script->parent);
			}
			return {};
		}

		// The type of what a function names: its own parameter or local, else its script's variable. Empty: not to be told.
		[[nodiscard]] inline std::string TypeOf(std::string_view a_name, const PexRead::Function& a_in, const Chain& a_chain)
		{
			const auto among = [&](const std::vector<PexRead::Named>& a_list) -> const PexRead::Named* {
				const auto it = std::ranges::find_if(a_list, [&](const PexRead::Named& a_v) { return Same(a_v.name, a_name); });
				return it != a_list.end() ? &*it : nullptr;
			};
			auto found = among(a_in.locals);
			found = found ? found : among(a_in.params);
			for (auto it = a_chain.begin(); !found && it != a_chain.end(); ++it) {
				found = among((*it)->variables);
			}
			return found ? found->type : std::string{};
		}

		// Whether what a script does, followed into every script it calls, is more than its puzzle's.
		class Acting
		{
		public:
			explicit Acting(const Lookup& a_lookup) : lookup(a_lookup) {}

			[[nodiscard]] bool Of(const Chain& a_chain)
			{
				return std::ranges::any_of(a_chain, [&](const PexRead::Script* a_script) {
					return !OfTheGame(a_script->name) &&
					       std::ranges::any_of(a_script->functions, [&](const PexRead::Function& a_f) { return !OfStates(a_f.name) && Does(a_f, *a_script, a_chain); });
				});
			}

		private:
			[[nodiscard]] bool Does(const PexRead::Function& a_f, const PexRead::Script& a_script, const Chain& a_chain)
			{
				if (!seen.insert(&a_f).second) {
					return false;
				}
				return seen.size() > MAX_FOLLOWED || std::ranges::any_of(a_f.code, [&](const PexRead::Instruction& a_i) {
					const auto arg = [&](std::size_t a_k) { return a_k < a_i.args.size() ? std::string_view{ a_i.args[a_k] } : std::string_view{}; };
					switch (a_i.op) {
					case PexRead::kPropSet:
						// A global's value set the short way.
						return Same(arg(0), "Value") && !Same(arg(1), "self") && (TypeOf(arg(1), a_f, a_chain).empty() || Same(TypeOf(arg(1), a_f, a_chain), "GlobalVariable"));
					case PexRead::kCallMethod:
						return ActsByName(arg(0)) || (!OfStates(arg(0)) && (Same(arg(1), "self") ? Calls(arg(0), a_chain) : Calls(arg(0), ChainOf(TypeOf(arg(1), a_f, a_chain), lookup))));
					case PexRead::kCallParent:
						return ActsByName(arg(0)) || (!OfStates(arg(0)) && Calls(arg(0), ChainOf(a_script.parent, lookup)));
					case PexRead::kCallStatic:
						return ActsByName(arg(1)) || Calls(arg(1), ChainOf(arg(0), lookup));
					default:
						return false;
					}
				});
			}

			// Whether the function of that name does, in any state, of the first in a_chain that has it. None has: who knows.
			[[nodiscard]] bool Calls(std::string_view a_function, const Chain& a_chain)
			{
				for (const auto* script : a_chain) {
					bool found = false;
					for (const auto& function : script->functions) {
						if (Same(function.name, a_function)) {
							found = true;
							if (Does(function, *script, a_chain)) {
								return true;
							}
						}
					}
					if (found) {
						return false;
					}
				}
				return true;
			}

			const Lookup&                      lookup;
			std::set<const PexRead::Function*> seen;
		};

		// Whether it sets itself each time it loads: from its load events, through the functions of its own they call.
		[[nodiscard]] inline bool Resets(const Chain& a_chain, const std::set<std::string>& a_plain, const std::set<std::string>& a_starts)
		{
			std::set<std::string>                                    seen;
			const std::function<bool(const PexRead::Function&)>      does = [&](const PexRead::Function& a_f) {
				return std::ranges::any_of(a_f.code, [&](const PexRead::Instruction& a_i) {
					const bool parent = a_i.op == PexRead::kCallParent;
					if (parent || (a_i.op == PexRead::kCallMethod && a_i.args.size() > 1 && Same(a_i.args[1], "self"))) {
						if (Same(a_i.args[0], "GotoState")) {
							return true;
						}
						// Every one of that name: which of them runs goes by the state it is in.
						return seen.insert(Lowered(a_i.args[0])).second && std::ranges::any_of(a_chain, [&](const PexRead::Script* a_s) {
							return !OfTheGame(a_s->name) && std::ranges::any_of(a_s->functions, [&](const PexRead::Function& a_other) { return Same(a_other.name, a_i.args[0]) && does(a_other); });
						});
					}
					if (a_i.op == PexRead::kPropSet && a_i.args.size() > 1 && Same(a_i.args[1], "self")) {
						return a_plain.contains(Automatic(a_i.args[0]));
					}
					const int target = Target(a_i.op);
					if (target < 0 || static_cast<std::size_t>(target) >= a_i.args.size()) {
						return false;
					}
					const auto name = Lowered(a_i.args[static_cast<std::size_t>(target)]);
					const bool start = a_starts.contains(name) && a_i.op == PexRead::kAssign && a_i.truths.size() > 1 && a_i.truths[1] == 1;
					return !start && a_plain.contains(name) && !Local(a_f, name);
				});
			};
			return std::ranges::any_of(a_chain, [&](const PexRead::Script* a_s) {
				return !OfTheGame(a_s->name) && std::ranges::any_of(a_s->functions, [&](const PexRead::Function& a_f) { return EachLoad(a_f.name) && does(a_f); });
			});
		}
	}

	[[nodiscard]] inline Shape Of(std::string_view a_type, const Lookup& a_lookup)
	{
		using namespace detail;
		Shape      out;
		const auto chain = ChainOf(a_type, a_lookup);
		out.readable = !chain.empty();
		if (!out.readable) {
			return out;
		}
		const auto each = [&](auto a_do) {
			for (const auto* one : chain) {
				for (const auto& function : one->functions) {
					a_do(function);
				}
			}
		};
		each([&](const PexRead::Function& a_f) {
			for (const auto& i : a_f.code) {
				if (i.op == PexRead::kPropSet && i.args.size() > 1) {
					(Same(i.args[1], "self") ? out.changes : out.sets).insert(Same(i.args[1], "self") ? Automatic(i.args[0]) : Lowered(i.args[0]));
				}
				if (i.op == PexRead::kCallMethod && i.args.size() > 1 && Same(i.args[0], "GotoState") && Same(i.args[1], "self")) {
					out.states = true;
				}
			}
		});
		const auto onSelf = std::exchange(out.changes, {});
		for (const auto* one : chain) {
			for (const auto& variable : one->variables) {
				const auto name = Lowered(variable.name);
				bool       changed = onSelf.contains(name);
				bool       later = changed;  // changed by more than its loading
				bool       started = false;
				each([&](const PexRead::Function& a_f) {
					if (Local(a_f, name)) {
						return;
					}
					for (const auto& i : a_f.code) {
						if (!Writes(i, name)) {
							continue;
						}
						changed = true;
						later = later || !AsItLoads(a_f.name);
						started = started || (AsItLoads(a_f.name) && i.op == PexRead::kAssign && i.truths.size() > 1 && i.truths[1] == 1);
					}
				});
				if (Plain(variable.type)) {
					out.plain.insert(name);
					if (changed) {
						out.changes.insert(name);
					}
					if (started && Same(variable.type, "bool")) {
						out.starts.insert(name);
					}
				} else if (later) {
					each([&](const PexRead::Function& a_f) { out.keeps = out.keeps || ReadsOld(a_f, name); });
				}
			}
		}
		out.acts = Acting{ a_lookup }.Of(chain);
		out.resets = Resets(chain, out.plain, out.starts);
		return out;
	}

	// The variables shared of a script among a_others, those that are with it: what its own code changes, and what theirs sets on it.
	[[nodiscard]] inline std::set<std::string> SharedOf(const Shape& a_shape, const std::vector<const Shape*>& a_others)
	{
		if (!a_shape.readable || a_shape.keeps || a_shape.acts) {
			return {};
		}
		auto out = a_shape.changes;
		for (const auto* other : a_others) {
			for (const auto& property : other->sets) {
				if (const auto name = detail::Automatic(property); a_shape.plain.contains(name)) {
					out.insert(name);
				}
			}
		}
		return out;
	}
}
