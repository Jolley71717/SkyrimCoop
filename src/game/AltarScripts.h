#pragma once

#include "game/PexRead.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Which things an altar's script takes from whoever uses it, read from its own compiled code (docs/DESIGN.md, "Altars that take
// armor or weapons"), so a mod's altar is found as the game's own are and no list of names is kept. Free of the game
// (tests/AltarScriptTests.cpp); src/game/WorldObjects.cpp hands it the files.
//
// The walk starts at OnActivate, in every state's version of it, and follows the calls into the script's own functions and the
// types it extends, with its timers and its states' begins. It looks for one thing: RemoveItem on the one who used it, or on the
// player, of what a property of the script names. The properties' names are the answer; what they hold is the reference's own, read
// from the live script. What the code finds as it runs (the weapon in a hand, as a rack takes) is no property, and names nothing.
// One that only asks (GetItemCount: an ore vein's pickaxe) takes nothing, and is no altar.
namespace AltarScripts
{
	// A script by its type's name, or null when there is none to read. What it hands out must live as long as the walk.
	using Lookup = std::function<const PexRead::Script*(std::string_view)>;

	inline constexpr int MAX_PARENTS = 16;
	inline constexpr int MAX_ROUNDS = 32;  // of the walk, until it learns no more

	namespace detail
	{
		using PexRead::Lowered;
		using PexRead::Same;

		// The user or the player, among what a variable may hold.
		inline constexpr std::string_view THEM = "<them>";
		// Something the code finds as it runs.
		inline constexpr std::string_view FOUND = "<found>";

		class Walk
		{
		public:
			Walk(std::string_view a_type, const Lookup& a_lookup)
			{
				auto script = a_type.empty() ? nullptr : a_lookup(a_type);
				for (int d = 0; script && d < MAX_PARENTS; ++d) {
					chain.push_back(script);
					script = script->parent.empty() ? nullptr : a_lookup(script->parent);
				}
			}

			std::set<std::string> Takes()
			{
				reached.insert("onactivate");
				for (int round = 0; round < MAX_ROUNDS; ++round) {
					grew = false;
					for (const auto* script : chain) {
						for (const auto& function : script->functions) {
							// one a use never reaches is read too: it may keep the player in a variable (as the script loads)
							live = reached.contains(Lowered(function.name));
							Run(function);
						}
					}
					if (!grew) {
						break;
					}
				}
				return takes;
			}

		private:
			using Holds = std::set<std::string>;

			[[nodiscard]] static bool Local(const PexRead::Function& a_in, std::string_view a_name)
			{
				const auto named = [&](const PexRead::Named& a_n) { return Same(a_n.name, a_name); };
				return std::ranges::any_of(a_in.params, named) || std::ranges::any_of(a_in.locals, named);
			}
			// The compiler's own, each set before it is read, and used again for another thing after.
			[[nodiscard]] static bool Temp(std::string_view a_name) { return PexRead::Starts(a_name, "::temp") && !Property(a_name); }
			// A property's own variable, as the compiler names it.
			[[nodiscard]] static bool Property(std::string_view a_name) { return a_name.size() > 6 && a_name.starts_with("::") && Same(a_name.substr(a_name.size() - 4), "_var"); }

			// Functions of one name share their variables' places: a state's version is told no more apart than it need be.
			[[nodiscard]] static std::string Place(const PexRead::Function& a_in, std::string_view a_name)
			{
				return Local(a_in, a_name) ? Lowered(a_in.name) + "|" + Lowered(a_name) : Lowered(a_name);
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
					const bool player = NamedForThem(a_name);
					if (player) {
						out.emplace(THEM);
					} else if (Property(a_name)) {
						out.insert(place);
					}
				}
				return out;
			}
			// A property a script's author named for the player is them.
			[[nodiscard]] static bool NamedForThem(std::string_view a_name)
			{
				for (const auto* one : { "::player_var", "::playerref_var", "::playeractor_var", "::playerreference_var" }) {
					if (Same(a_name, one)) {
						return true;
					}
				}
				return false;
			}
			void Put(const std::string& a_place, const Holds& a_holds)
			{
				auto&      at = holds[a_place];
				const auto before = at.size();
				at.insert(a_holds.begin(), a_holds.end());
				grew = grew || at.size() != before;
			}
			void Put(const PexRead::Function& a_in, std::string_view a_name, const Holds& a_holds)
			{
				if (Temp(a_name)) {
					temps[Lowered(a_name)] = a_holds;
				} else if (!a_name.empty() && !Same(a_name, "::nonevar")) {
					Put(Place(a_in, a_name), a_holds);
				}
			}
			void Reach(std::string_view a_name) { grew = (live && reached.insert(Lowered(a_name)).second) || grew; }

			// A call of one of the script's own functions: false when it has none of that name with code.
			bool Own(const PexRead::Function& a_in, std::string_view a_name, const std::vector<std::string>& a_args, std::size_t a_first, std::string_view a_result)
			{
				bool any = false;
				for (const auto* script : chain) {
					for (const auto& function : script->functions) {
						if (!Same(function.name, a_name) || function.code.empty()) {
							continue;
						}
						any = true;
						for (std::size_t i = 0; i < function.params.size() && a_first + i < a_args.size(); ++i) {
							Put(function, function.params[i].name, Of(a_in, a_args[a_first + i]));
						}
					}
				}
				if (any) {
					Reach(a_name);
					const auto it = holds.find(Lowered(a_name) + "|<back>");
					Put(a_in, a_result, it != holds.end() ? it->second : Holds{});
				}
				return any;
			}

			void Run(const PexRead::Function& a_function)
			{
				temps.clear();
				if (Same(a_function.name, "onactivate") && !a_function.params.empty()) {
					Put(a_function, a_function.params[0].name, { std::string{ THEM } });
				}
				for (const auto& i : a_function.code) {
					const auto& a = i.args;
					switch (i.op) {
					case PexRead::kAssign:
					case PexRead::kCast:
						Put(a_function, a[0], Of(a_function, a[1]));
						break;
					case PexRead::kPropGet:
						Put(a_function, a[2], Same(a[1], "self") ? Of(a_function, "::" + a[0] + "_var") : Holds{ std::string{ FOUND } });
						break;
					case PexRead::kPropSet:
						if (Same(a[1], "self")) {
							Put(a_function, "::" + a[0] + "_var", Of(a_function, a[2]));
						}
						break;
					case PexRead::kArrayGet:
						Put(a_function, a[0], Of(a_function, a[1]));
						break;
					case PexRead::kReturn:
						if (!a.empty()) {
							Put(Lowered(a_function.name) + "|<back>", Of(a_function, a[0]));
						}
						break;
					case PexRead::kCallMethod:
						Call(a_function, a);
						break;
					case PexRead::kCallParent:
						Own(a_function, a[0], a, 2, a[1]);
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
				const bool  self = Same(a_args[1], "self");
				if (live && Same(name, "removeitem") && a_args.size() > 3 && Of(a_in, a_args[1]).contains(std::string{ THEM })) {
					const auto what = Of(a_in, a_args[3]);
					if (!what.contains(std::string{ FOUND })) {
						for (const auto& one : what) {
							if (one != THEM) {
								takes.insert(one);
							}
						}
					}
					return;
				}
				if (self) {
					if (Same(name, "gotostate")) {
						Reach("onbeginstate");
						Reach("onendstate");
					} else if (Same(name, "registerforsingleupdate") || Same(name, "registerforupdate")) {
						Reach("onupdate");
					}
					if (Own(a_in, name, a_args, 3, a_args[2])) {
						return;
					}
				}
				// one of a list's forms is the list's; anything else a native hands back was found
				Put(a_in, a_args[2], Same(name, "getat") ? Of(a_in, a_args[1]) : Holds{ std::string{ FOUND } });
			}

			std::vector<const PexRead::Script*> chain;  // the type, then those it extends
			std::map<std::string, Holds>        holds;  // by a variable's place: the properties it may be, THEM, FOUND
			std::map<std::string, Holds>        temps;  // of the function read now
			std::set<std::string>               reached;
			std::set<std::string>               takes;
			bool                                live = false;  // the function read now is one a use reaches
			bool                                grew = false;
		};
	}

	// The properties' variables ("::name_var", in small letters) of what a type's OnActivate takes from its user or the player: none
	// for a script that takes nothing so, or can't be read. a_type's own chain only: what another script takes is that one's.
	[[nodiscard]] inline std::set<std::string> Takes(std::string_view a_type, const Lookup& a_lookup) { return detail::Walk{ a_type, a_lookup }.Takes(); }
}
