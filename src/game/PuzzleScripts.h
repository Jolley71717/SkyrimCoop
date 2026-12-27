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
namespace PuzzleScripts
{
	// A script by its type's name, or null when there is none to read. What it hands out must live as long as the call.
	using Lookup = std::function<const PexRead::Script*(std::string_view)>;

	inline constexpr int MAX_PARENTS = 16;

	struct Shape
	{
		bool                  readable = false;  // it and all it extends
		std::set<std::string> changes;           // its plain variables its own code changes, in small letters
		std::set<std::string> plain;             // ... and every one it has
		std::set<std::string> sets;              // the properties its code sets on others, in small letters
		std::set<std::string> starts;            // true-or-false ones set true as it loads: false until its own start has run
		bool                  keeps = false;     // it may go by a thing kept in a variable: never shared
		bool                  states = false;    // it goes from state to state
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

	[[nodiscard]] inline Shape Of(std::string_view a_type, const Lookup& a_lookup)
	{
		using namespace detail;
		Shape                               out;
		std::vector<const PexRead::Script*> chain;
		auto                                script = a_type.empty() ? nullptr : a_lookup(a_type);
		for (int d = 0; script && d < MAX_PARENTS; ++d) {
			chain.push_back(script);
			if (script->parent.empty()) {
				out.readable = true;
				break;
			}
			script = a_lookup(script->parent);
		}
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
		return out;
	}

	// The variables shared of a script among a_others, those that are with it: what its own code changes, and what theirs sets on it.
	[[nodiscard]] inline std::set<std::string> SharedOf(const Shape& a_shape, const std::vector<const Shape*>& a_others)
	{
		if (!a_shape.readable || a_shape.keeps) {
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
