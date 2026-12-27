#pragma once

#include "game/PexRead.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Which things hold an item for whoever uses them (docs/DESIGN.md, "Things that hold an item"), read from their scripts' own
// compiled code, so a mod's is found as the game's own are and no list of names is kept. Free of the game
// (tests/HeldTests.cpp); src/game/WorldObjects.cpp hands it the files.
//
// The rule: what a use takes from the player, by one property, a use gives them back by the same one. A socket takes a gem and
// gives that gem; a coin purse takes a purse and gives gold, so it holds nothing. The walk starts at OnActivate, in every
// state's version of it, and follows the calls into the script's own functions, the types it extends, and the scripts it calls
// by a property (a pedestal has another script count its cubes). What it can't name (what a hand holds) counts for nothing.
namespace HeldScripts
{
	// A script by its type's name, or null when there is none to read. What it hands out must live as long as the walk.
	using Lookup = std::function<const PexRead::Script*(std::string_view)>;

	// The variables that lead to what is held, in small letters: one of the script's own, and from there one of the script it names.
	// One the code casts to another script than it is declared of says so after AS (a quest's variable, and the script on that quest).
	using Path = std::vector<std::string>;
	inline constexpr char AS = '#';

	// Whether an object stands full, by the state its script is in: a state in which a use only gives is a full one's, and then one in which
	// a use takes is an empty one's. None of the two: the state says nothing (it is busy, or its script has no such states).
	using States = std::map<std::string, bool>;  // in small letters

	// A step of a path: the variable, and the script the code takes it for (empty: as declared).
	[[nodiscard]] inline std::pair<std::string, std::string> StepOf(const std::string& a_step)
	{
		const auto as = a_step.find(AS);
		return as == std::string::npos ? std::pair{ a_step, std::string{} } : std::pair{ a_step.substr(0, as), a_step.substr(as + 1) };
	}

	inline constexpr int         MAX_PARENTS = 16;
	inline constexpr int         MAX_ROUNDS = 32;   // of the walk, until it learns no more
	inline constexpr std::size_t MAX_STEPS = 2;     // scripts away from the thing's own
	inline constexpr std::size_t MAX_OBJECTS = 32;  // scripts looked into, for one thing

	namespace detail
	{
		using PexRead::Lowered;
		using PexRead::Same;

		inline constexpr std::string_view THEM = "<them>";    // the user or the player
		inline constexpr std::string_view FOUND = "<found>";  // something the code finds as it runs
		inline constexpr char             STEP = '>';         // from a variable to one of the script it names

		class Walk
		{
		public:
			// a_state: only what a use does in that state; none: in any.
			Walk(std::string_view a_type, const Lookup& a_lookup, const std::string* a_state = nullptr) :
				lookup(a_lookup), only(a_state)
			{
				Into({}, a_type);
			}

			std::set<std::string> Held()
			{
				Go();
				std::set<std::string> out;
				std::ranges::set_intersection(takes, gives, std::inserter(out, out.end()));
				return out;
			}
			[[nodiscard]] bool Takes(const std::set<std::string>& a_of) const { return std::ranges::any_of(a_of, [&](const auto& a_one) { return takes.contains(a_one); }); }
			[[nodiscard]] bool Gives(const std::set<std::string>& a_of) const { return std::ranges::any_of(a_of, [&](const auto& a_one) { return gives.contains(a_one); }); }

			// The states the thing's own script answers a use in.
			[[nodiscard]] std::set<std::string> AnswersIn() const
			{
				std::set<std::string> out;
				for (const auto* script : objects.at({})) {
					for (const auto& function : script->functions) {
						if (Same(function.name, "onactivate")) {
							out.insert(Lowered(function.state));
						}
					}
				}
				return out;
			}

			void Go()
			{
				reached.insert(Key({}, "onactivate"));
				for (int round = 0; round < MAX_ROUNDS; ++round) {
					grew = false;
					std::vector<std::string> now;  // one found on the way is walked in the next round
					for (const auto& [prefix, chain] : objects) {
						now.push_back(prefix);
					}
					for (const auto& prefix : now) {
						for (const auto* script : objects.at(prefix)) {
							for (const auto& function : script->functions) {
								// one a use never reaches is read too: it may keep the player in a variable (as the script loads)
								at = prefix;
								live = reached.contains(Key(prefix, function.name)) && !(only && prefix.empty() && Same(function.name, "onactivate") && !Same(function.state, *only));
								Run(function);
							}
						}
					}
					if (!grew) {
						break;
					}
				}
			}

		private:
			using Holds = std::set<std::string>;
			using Chain = std::vector<const PexRead::Script*>;

			[[nodiscard]] static std::string Key(std::string_view a_prefix, std::string_view a_name) { return std::string{ a_prefix } + "|" + Lowered(a_name); }
			[[nodiscard]] static bool        Special(std::string_view a_place) { return a_place == THEM || a_place == FOUND; }

			// The script an object's variable names, with those it extends; none when it is not to be read.
			void Into(const std::string& a_prefix, std::string_view a_type)
			{
				if (objects.contains(a_prefix) || objects.size() >= MAX_OBJECTS || a_type.empty()) {
					return;
				}
				Chain chain;
				auto  script = lookup(a_type);
				for (int d = 0; script && d < MAX_PARENTS; ++d) {
					chain.push_back(script);
					script = script->parent.empty() ? nullptr : lookup(script->parent);
				}
				objects.emplace(a_prefix, std::move(chain));
				grew = true;
			}

			[[nodiscard]] static const PexRead::Named* Among(const std::vector<PexRead::Named>& a_list, std::string_view a_name)
			{
				const auto it = std::ranges::find_if(a_list, [&](const PexRead::Named& a_n) { return Same(a_n.name, a_name); });
				return it != a_list.end() ? &*it : nullptr;
			}
			[[nodiscard]] static bool Local(const PexRead::Function& a_in, std::string_view a_name) { return Among(a_in.params, a_name) || Among(a_in.locals, a_name); }
			// A property's own variable, as the compiler names it.
			[[nodiscard]] static bool Property(std::string_view a_name) { return a_name.size() > 6 && a_name.starts_with("::") && Same(a_name.substr(a_name.size() - 4), "_var"); }
			// The compiler's own, each set before it is read, and used again for another thing after.
			[[nodiscard]] static bool Temp(std::string_view a_name) { return PexRead::Starts(a_name, "::temp") && !Property(a_name); }
			[[nodiscard]] static bool NamedForThem(std::string_view a_name)
			{
				return std::ranges::any_of(std::initializer_list<std::string_view>{ "::player_var", "::playerref_var", "::playeractor_var", "::playerreference_var" },
					[&](std::string_view a_one) { return Same(a_name, a_one); });
			}

			[[nodiscard]] std::string Place(const PexRead::Function& a_in, std::string_view a_name) const
			{
				return Local(a_in, a_name) ? Key(at, a_in.name) + "|" + Lowered(a_name) : at + Lowered(a_name);
			}
			[[nodiscard]] Holds Of(const PexRead::Function& a_in, std::string_view a_name) const
			{
				if (Temp(a_name)) {
					const auto it = temps.find(Lowered(a_name));
					return it != temps.end() ? it->second : Holds{};
				}
				const auto place = Place(a_in, a_name);
				const auto it = holds.find(place);
				Holds      out = it != holds.end() ? it->second : Holds{};
				if (!Local(a_in, a_name)) {
					if (NamedForThem(a_name)) {
						out.emplace(THEM);
					} else if (Property(a_name)) {
						out.insert(place);
					}
				}
				return out;
			}
			void Put(const std::string& a_place, const Holds& a_holds)
			{
				auto&      to = holds[a_place];
				const auto before = to.size();
				to.insert(a_holds.begin(), a_holds.end());
				grew = grew || to.size() != before;
			}
			void Put(const PexRead::Function& a_in, std::string_view a_name, const Holds& a_holds)
			{
				if (Temp(a_name)) {
					temps[Lowered(a_name)] = a_holds;
				} else if (!a_name.empty() && !Same(a_name, "::nonevar")) {
					Put(Place(a_in, a_name), a_holds);
				}
			}

			// A call of a function a script of ours has code for, on the object at a_prefix. False: it has none.
			bool Own(const PexRead::Function& a_in, const std::string& a_prefix, std::string_view a_name, const std::vector<std::string>& a_args, std::size_t a_first, std::string_view a_result)
			{
				const auto it = objects.find(a_prefix);
				bool       any = false;
				if (it != objects.end()) {
					for (const auto* script : it->second) {
						for (const auto& function : script->functions) {
							if (!Same(function.name, a_name) || function.code.empty()) {
								continue;
							}
							any = true;
							for (std::size_t i = 0; i < function.params.size() && a_first + i < a_args.size(); ++i) {
								Put(Key(a_prefix, a_name) + "|" + Lowered(function.params[i].name), Of(a_in, a_args[a_first + i]));
							}
						}
					}
				}
				if (any) {
					grew = (live && reached.insert(Key(a_prefix, a_name)).second) || grew;
					const auto back = holds.find(Key(a_prefix, a_name) + "|<back>");
					Put(a_in, a_result, back != holds.end() ? back->second : Holds{});
				}
				return any;
			}

			// What the code read now has a variable for: by the declaration of the variable itself, which a cast gives another than the
			// property it came from has.
			[[nodiscard]] std::string_view Declared(const PexRead::Function& a_in, std::string_view a_name) const
			{
				for (const auto* list : { &a_in.params, &a_in.locals }) {
					if (const auto one = Among(*list, a_name)) {
						return one->type;
					}
				}
				for (const auto* script : objects.at(at)) {
					if (const auto one = Among(script->variables, a_name)) {
						return one->type;
					}
				}
				return {};
			}
			[[nodiscard]] bool Extends(std::string_view a_type, std::string_view a_of) const
			{
				for (int d = 0; d < MAX_PARENTS && !a_type.empty(); ++d) {
					if (Same(a_type, a_of)) {
						return true;
					}
					const auto script = lookup(a_type);
					a_type = script ? std::string_view{ script->parent } : std::string_view{};
				}
				return false;
			}

			// The object a property of a script holds: where its own variables are, once its script is known. Empty: none to follow.
			// a_as: what the code has it for there. One it casts to is another script on the same thing, with variables of its own.
			[[nodiscard]] std::string Object(const std::string& a_place, std::string_view a_as)
			{
				if (Special(a_place) || static_cast<std::size_t>(std::ranges::count(a_place, STEP)) >= MAX_STEPS) {
					return {};
				}
				const auto step = a_place.rfind(STEP);
				const auto prefix = step == std::string::npos ? std::string{} : a_place.substr(0, step + 1);
				const auto name = a_place.substr(prefix.size());
				const auto it = objects.find(prefix);
				if (it == objects.end()) {
					return {};
				}
				for (const auto* script : it->second) {
					if (const auto variable = Among(script->variables, name)) {
						const bool cast = !a_as.empty() && !Extends(variable->type, a_as) && lookup(a_as);
						const auto out = cast ? a_place + AS + Lowered(a_as) + STEP : a_place + STEP;
						Into(out, cast ? a_as : std::string_view{ variable->type });
						return out;
					}
				}
				return {};
			}

			void Run(const PexRead::Function& a_function)
			{
				temps.clear();
				if (at.empty() && Same(a_function.name, "onactivate") && !a_function.params.empty()) {
					Put(a_function, a_function.params[0].name, { std::string{ THEM } });
				}
				for (const auto& i : a_function.code) {
					const auto& a = i.args;
					switch (i.op) {
					case PexRead::kAssign:
					case PexRead::kCast:
					case PexRead::kArrayGet:
						Put(a_function, a[0], Of(a_function, a[1]));
						break;
					case PexRead::kPropGet:
						if (Same(a[1], "self")) {
							Put(a_function, a[2], Of(a_function, "::" + a[0] + "_var"));
						} else {
							Holds out;
							for (const auto& one : Of(a_function, a[1])) {
								const auto object = Object(one, Declared(a_function, a[1]));
								out.insert(object.empty() ? std::string{ FOUND } : object + Lowered("::" + a[0] + "_var"));
							}
							Put(a_function, a[2], out.empty() ? Holds{ std::string{ FOUND } } : out);
						}
						break;
					case PexRead::kPropSet:
						if (Same(a[1], "self")) {
							Put(a_function, "::" + a[0] + "_var", Of(a_function, a[2]));
						}
						break;
					case PexRead::kReturn:
						if (!a.empty()) {
							Put(Key(at, a_function.name) + "|<back>", Of(a_function, a[0]));
						}
						break;
					case PexRead::kCallMethod:
						Call(a_function, a);
						break;
					case PexRead::kCallParent:
						Own(a_function, at, a[0], a, 2, a[1]);
						break;
					case PexRead::kCallStatic:
						Put(a_function, a[2], { std::string{ Same(a[0], "game") && Same(a[1], "getplayer") ? THEM : FOUND } });
						break;
					default:
						break;
					}
				}
			}

			void Call(const PexRead::Function& a_in, const std::vector<std::string>& a_args)
			{
				const auto& name = a_args[0];
				const auto  on = Of(a_in, a_args[1]);
				const bool  take = Same(name, "removeitem");
				if ((take || Same(name, "additem")) && a_args.size() > 3 && on.contains(std::string{ THEM })) {
					const auto what = Of(a_in, a_args[3]);
					if (live && std::ranges::none_of(what, [](const auto& a_one) { return Special(a_one); })) {
						(take ? takes : gives).insert(what.begin(), what.end());
					}
					return;
				}
				if (Same(a_args[1], "self")) {
					if (Same(name, "gotostate") && live) {
						grew = reached.insert(Key(at, "onbeginstate")).second || grew;
						grew = reached.insert(Key(at, "onendstate")).second || grew;
					}
					if (Own(a_in, at, name, a_args, 3, a_args[2])) {
						return;
					}
				} else {
					bool any = false;
					for (const auto& one : on) {
						if (const auto object = Object(one, Declared(a_in, a_args[1])); !object.empty()) {
							any = Own(a_in, object, name, a_args, 3, a_args[2]) || any;
						}
					}
					if (any) {
						return;
					}
				}
				// What an alias or a reference is of, and one of a list's forms, are what that is; anything else a native hands back was found.
				static const std::set<std::string, std::less<>> SAME_THING{ "getat", "getbaseobject", "getref", "getreference", "getactorref", "getactorreference" };
				Put(a_in, a_args[2], SAME_THING.contains(Lowered(name)) ? on : Holds{ std::string{ FOUND } });
			}

			const Lookup&                lookup;
			const std::string*           only;     // the state whose uses alone are read
			std::map<std::string, Chain> objects;  // by where their variables are: the thing's own at "", then each a variable names
			std::string                  at;       // ... of the function read now
			std::map<std::string, Holds> holds;    // by a variable's place: the properties it may be, THEM, FOUND
			std::map<std::string, Holds> temps;    // of the function read now
			std::set<std::string>        reached;
			std::set<std::string>        takes;
			std::set<std::string>        gives;
			bool                         live = false;  // the function read now is one a use reaches
			bool                         grew = false;
		};
	}

	// What a thing with a script of this type may hold for the player: none for one that holds nothing, or can't be read.
	[[nodiscard]] inline std::vector<Path> Of(std::string_view a_type, const Lookup& a_lookup)
	{
		std::vector<Path> out;
		for (const auto& place : detail::Walk{ a_type, a_lookup }.Held()) {
			Path        path;
			std::size_t from = 0;
			for (auto step = place.find(detail::STEP); step != std::string::npos; step = place.find(detail::STEP, from)) {
				path.push_back(place.substr(from, step - from));
				from = step + 1;
			}
			path.push_back(place.substr(from));
			out.push_back(std::move(path));
		}
		return out;
	}

	// How a script of this type stands by its state (States), for one that holds something.
	[[nodiscard]] inline States StandsOf(std::string_view a_type, const Lookup& a_lookup)
	{
		detail::Walk whole{ a_type, a_lookup };
		const auto   held = whole.Held();
		States       out;
		if (held.empty()) {
			return out;
		}
		std::vector<std::string> takes;
		for (const auto& state : whole.AnswersIn()) {
			detail::Walk one{ a_type, a_lookup, &state };
			one.Go();
			if (one.Takes(held)) {
				takes.push_back(state);
			} else if (one.Gives(held)) {
				out[state] = true;
			}
		}
		if (!out.empty()) {
			for (auto& state : takes) {
				out[std::move(state)] = false;
			}
		}
		return out;
	}
}
