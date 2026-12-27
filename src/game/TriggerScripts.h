#pragma once

#include "game/PexRead.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// What a trigger area's script does to whoever walks in, read from its own compiled code (docs/DESIGN.md, "Trigger areas"),
// so a mod's trigger is judged as the game's own are and no list of names is kept. Free of the game
// (tests/TriggerScriptTests.cpp); src/game/WorldObjects.cpp hands it the files. tools/triggerscan.cs follows this step by step
// over the game's own data, to be read by a person: a change here is a change there.
//
// The walk starts at OnTriggerEnter with the one who walked in as its argument, in every state's version of it, and follows
// the calls into the script's own functions, the types it extends and other scripts it calls by type. A variable holds the
// player when it came from Game.GetPlayer(), from the argument, from a cast or a copy of one that does, or is named for them.
// A script's own variable that held them anywhere holds them everywhere (one function keeps who walked in, another moves them
// two seconds later), so the walk is made again until it learns no more. Who the code can't name (a quest alias's reference,
// another script's actor, a form by its number) may be the player: items, spells, moves and damage to such a one are the
// player's. Code that can't be read, or lies deeper than the walk goes, leaves the area to each game.
namespace TriggerScripts
{
	enum Does : std::uint32_t
	{
		kNothing = 0,
		kWorld = 1 << 0,    // changes the world: a door, an ambush, an NPC, a scene, another script's variable
		kPlayer = 1 << 1,   // acts on the one who walked in, or on the player's screen, controls, saves or words
		kLeave = 1 << 2,    // answers the walk out (or the standing in) too: half a visit would leave its count wrong
		kChance = 1 << 3,   // rolls a die: every game would roll its own
		kStory = 1 << 4,    // asks the story manager for a quest: every game would be given its own
		kWeather = 1 << 5,  // the weather, which the session's clock owner has
		kStage = 1 << 6,    // a quest's stage, objective, start or end: the quests' own sharing carries it
		kUnread = 1 << 7,   // its file, or one it calls, could not be read whole
		kMovesOn = 1 << 8,  // goes to another state of its own: it says by itself whether it has done its part (Judge does not ask)
	};

	enum class Verdict : std::uint8_t
	{
		kShared,   // set off in every game
		kPlayer,   // each player's own, by what it does to them
		kLeave,    // each game's own, by the walk out it answers
		kChance,
		kStory,
		kWeather,
		kQuest,    // each game's own walk; what it does goes to the others as the quest's stage
		kNothing,  // nothing another game would miss
		kUnread,
	};

	[[nodiscard]] constexpr Verdict Judge(std::uint32_t a_does)
	{
		return (a_does & kUnread) != 0  ? Verdict::kUnread :
		       (a_does & kPlayer) != 0  ? Verdict::kPlayer :
		       (a_does & kLeave) != 0   ? Verdict::kLeave :
		       (a_does & kStory) != 0   ? Verdict::kStory :
		       (a_does & kWeather) != 0 ? Verdict::kWeather :
		       (a_does & kChance) != 0  ? Verdict::kChance :
		       (a_does & kWorld) != 0   ? Verdict::kShared :
		       (a_does & kStage) != 0   ? Verdict::kQuest :
		                                  Verdict::kNothing;
	}

	[[nodiscard]] constexpr const char* VerdictName(Verdict a_verdict)
	{
		constexpr const char* NAMES[] = { "shared", "player", "leave", "chance", "story", "weather", "quest", "nothing", "unread" };
		return static_cast<std::size_t>(a_verdict) < std::size(NAMES) ? NAMES[static_cast<std::size_t>(a_verdict)] : "?";
	}

	// A script by its type's name, or null when there is none to read. What it hands out must live as long as the walk.
	using Lookup = std::function<const PexRead::Script*(std::string_view)>;

	inline constexpr std::string_view ENTER = "OnTriggerEnter";
	inline constexpr int              MAX_PARENTS = 16;
	inline constexpr int              MAX_DEPTH = 12;
	inline constexpr int              MAX_ROUNDS = 32;  // of the walk, until it learns no more

	// What a variable holds, as far as the code tells: the greater wins where two ways meet.
	enum class Holds : std::uint8_t
	{
		kOther,
		kUnknown,  // someone the code does not name: maybe the player
		kPlayer,
	};

	namespace detail
	{
		using PexRead::Same;
		using PexRead::Starts;

		template <std::size_t N>
		[[nodiscard]] bool Among(std::string_view a_name, const std::array<std::string_view, N>& a_names)
		{
			return std::ranges::any_of(a_names, [&](std::string_view a_n) { return Same(a_name, a_n); });
		}
		template <std::size_t N>
		[[nodiscard]] bool StartsAny(std::string_view a_name, const std::array<std::string_view, N>& a_names)
		{
			return std::ranges::any_of(a_names, [&](std::string_view a_n) { return Starts(a_name, a_n); });
		}

		inline constexpr auto READS = std::to_array<std::string_view>({ "get", "is", "has", "can", "would", "query", "count", "find", "wait", "registerfor", "unregisterfor" });
		// Heard or logged, and gone: nothing another game would miss, nothing done to the player.
		inline constexpr auto QUIET = std::to_array<std::string_view>({ "gotostate", "onbeginstate", "onendstate", "play", "playandwait", "stop", "stopinstance", "trace", "log",
			"startobjectprofiling", "stopobjectprofiling", "setinstancevolume", "openuserlog", "closeuserlog", "traceuser", "tracestack", "traceconditional", "ramprumble" });
		inline constexpr auto STAGES = std::to_array<std::string_view>({ "setcurrentstageid", "setstage", "start", "stop", "reset", "completequest", "setobjectivecompleted",
			"setobjectivedisplayed", "setobjectivefailed", "completeallobjectives", "failallobjectives", "setactive" });
		inline constexpr auto SCREEN = std::to_array<std::string_view>({ "imagespacemodifier", "musictype", "message" });
		inline constexpr auto ON_THEM = std::to_array<std::string_view>({ "spell", "scroll", "visualeffect", "effectshader", "topic" });
		// Given the player, done with them: they are moved to, moved from, blamed, held, or their standing changes.
		inline constexpr auto GIVEN = std::to_array<std::string_view>({ "activate", "setactorcause", "forcerefto", "forcerefifempty", "moveto", "translatetoref", "splinetranslatetoref",
			"pushactoraway", "setvehicle", "setenemy", "setally", "setreaction", "setrelationshiprank" });
		// A chest's: its things go to the one given.
		inline constexpr auto HANDS = std::to_array<std::string_view>({ "removeitem", "removeallitems" });
		inline constexpr auto ALIAS_GETS = std::to_array<std::string_view>({ "getreference", "getref", "getactorreference", "getactorref" });
		// Items, spells, moves and damage: the player's when done to someone who may be them.
		inline constexpr auto DEEDS = std::to_array<std::string_view>({ "additem", "removeitem", "removeallitems", "equipitem", "unequipitem", "unequipall", "dropobject", "addspell",
			"removespell", "equipspell", "unequipspell", "addshout", "removeshout", "equipshout", "unlockword", "addperk", "removeperk", "dispelspell", "dispelallspells", "moveto",
			"movetointeractionlocation", "movetomyeditorlocation", "setposition", "translateto", "translatetoref", "splinetranslateto", "splinetranslatetoref", "kill", "killessential",
			"killsilent", "damageactorvalue", "damageav", "setactorvalue", "setav", "modactorvalue", "modav", "forceactorvalue", "forceav", "restoreactorvalue", "restoreav" });
		inline constexpr auto SCALARS = std::to_array<std::string_view>({ "bool", "string", "int", "float" });

		class Walk
		{
		public:
			explicit Walk(const Lookup& a_lookup) : lookup(a_lookup) {}

			std::uint32_t does = kNothing;

			// The whole walk from a type's answer to a walk in.
			void Enter(std::string_view a_type)
			{
				for (int round = 0; round < MAX_ROUNDS; ++round) {
					grew = false;
					seen.clear();
					Call(a_type, a_type, ENTER, { Holds::kPlayer }, 0);
					if (!grew) {
						return;
					}
				}
				does |= kUnread;
			}

			// Whether a type and every type it extends could be read.
			[[nodiscard]] bool Readable(std::string_view a_type) const
			{
				auto script = a_type.empty() ? nullptr : lookup(a_type);
				for (int d = 0; script && d < MAX_PARENTS; ++d) {
					if (script->parent.empty()) {
						return true;
					}
					script = lookup(script->parent);
				}
				return false;
			}

			[[nodiscard]] bool Coded(std::string_view a_type, std::string_view a_name) const
			{
				return std::ranges::any_of(Find(a_type, a_name), [](const Version& a_v) { return !a_v.function->code.empty(); });
			}

			// Whether a type or one it extends has code for an event (the game's ObjectReference declares every one, empty).
			[[nodiscard]] bool Answers(std::string_view a_type, std::string_view a_event) const
			{
				auto script = lookup(a_type);
				for (int d = 0; script && d < MAX_PARENTS; ++d) {
					if (std::ranges::any_of(script->functions, [&](const PexRead::Function& a_f) { return Same(a_f.name, a_event) && !a_f.code.empty(); })) {
						return true;
					}
					script = script->parent.empty() ? nullptr : lookup(script->parent);
				}
				return false;
			}

		private:
			// A type's script (null: none, or no type).
			[[nodiscard]] const PexRead::Script* ScriptOf(std::string_view a_type) const { return a_type.empty() ? nullptr : lookup(a_type); }

			struct Version
			{
				const PexRead::Script*   in = nullptr;
				const PexRead::Function* function = nullptr;
			};

			// A type's versions of a function (one a state): its own, else the nearest type's it extends.
			[[nodiscard]] std::vector<Version> Find(std::string_view a_type, std::string_view a_name) const
			{
				std::vector<Version> out;
				auto                 script = a_type.empty() ? nullptr : lookup(a_type);
				for (int d = 0; script && d < MAX_PARENTS && out.empty(); ++d) {
					for (const auto& f : script->functions) {
						if (Same(f.name, a_name)) {
							out.push_back({ script, &f });
						}
					}
					script = script->parent.empty() ? nullptr : lookup(script->parent);
				}
				return out;
			}

			// The script of a type's chain that declares a variable (null: none), and its type.
			struct Declared
			{
				const PexRead::Script* owner = nullptr;
				std::string            type;
			};
			[[nodiscard]] Declared DeclaredIn(const PexRead::Script* a_script, std::string_view a_variable) const
			{
				for (int d = 0; a_script && d < MAX_PARENTS; ++d) {
					for (const auto& v : a_script->variables) {
						if (Same(v.name, a_variable)) {
							return { a_script, v.type };
						}
					}
					a_script = a_script->parent.empty() ? nullptr : lookup(a_script->parent);
				}
				return {};
			}

			[[nodiscard]] static const PexRead::Named* Local(const PexRead::Function& a_function, std::string_view a_variable)
			{
				for (const auto* list : { &a_function.params, &a_function.locals }) {
					for (const auto& v : *list) {
						if (Same(v.name, a_variable)) {
							return &v;
						}
					}
				}
				return nullptr;
			}

			[[nodiscard]] std::string TypeOf(const PexRead::Script& a_in, const PexRead::Function& a_function, std::string_view a_variable) const
			{
				if (Same(a_variable, "self")) {
					return a_in.name;
				}
				const auto local = Local(a_function, a_variable);
				return local ? local->type : DeclaredIn(&a_in, a_variable).type;
			}

			[[nodiscard]] bool Extends(std::string_view a_type, std::string_view a_of) const
			{
				std::string type{ a_type };
				for (int d = 0; !type.empty() && d < MAX_PARENTS; ++d) {
					if (Same(type, a_of)) {
						return true;
					}
					const auto script = lookup(type);
					type = script ? script->parent : std::string{};
				}
				return false;
			}

			// A variable named for the player holds them, whatever the record puts in it; an actor's, an alias's or a
			// faction's with the player in its name too.
			[[nodiscard]] static bool NamedForThem(std::string_view a_variable, std::string_view a_type)
			{
				if (a_variable.starts_with("::")) {
					a_variable.remove_prefix(2);
				}
				if (a_variable.size() > 4 && Same(a_variable.substr(a_variable.size() - 4), "_var")) {
					a_variable.remove_suffix(4);
				}
				if (Same(a_variable, "player") || Same(a_variable, "playerref") || Same(a_variable, "playeractor") || Same(a_variable, "playerreference")) {
					return true;
				}
				return (Same(a_type, "actor") || Same(a_type, "referencealias") || Same(a_type, "faction")) && PexRead::Lowered(a_variable).find("player") != std::string::npos;
			}

			[[nodiscard]] Holds Kept(const std::string& a_key) const
			{
				const auto it = kept.find(a_key);
				return it == kept.end() ? Holds::kOther : it->second;
			}
			void Join(const std::string& a_key, Holds a_holds)
			{
				if (a_holds > Kept(a_key)) {
					kept[a_key] = a_holds;
					grew = true;
				}
			}
			[[nodiscard]] static std::string KeyOf(const PexRead::Script& a_owner, std::string_view a_variable) { return PexRead::Lowered(a_owner.name) + "." + PexRead::Lowered(a_variable); }

			// A property read (a_own: the script's own): another script's reference may be anyone.
			[[nodiscard]] Holds Property(const PexRead::Script* a_of, std::string_view a_name, bool a_own, std::string_view a_into) const
			{
				if (Among(a_into, SCALARS)) {
					return Holds::kOther;
				}
				const auto variable = "::" + std::string{ a_name } + "_var";
				const auto declared = DeclaredIn(a_of, variable);
				if (NamedForThem(variable, declared.type)) {
					return Holds::kPlayer;
				}
				const auto holds = declared.owner ? Kept(KeyOf(*declared.owner, variable)) : Holds::kOther;
				return !a_own && holds == Holds::kOther && Extends(a_into, "objectreference") ? Holds::kUnknown : holds;
			}

			// What a call of this name on this type returns, all it does noted.
			Holds Call(std::string_view a_self, std::string_view a_type, std::string_view a_name, const std::vector<Holds>& a_args, int a_depth)
			{
				const auto versions = Find(a_type, a_name);
				if (versions.empty()) {
					if (!Readable(a_type)) {
						does |= kUnread;
					}
					return Holds::kOther;
				}
				auto key = PexRead::Lowered(a_type) + "." + PexRead::Lowered(a_name) + ":";
				for (const auto holds : a_args) {
					key += static_cast<char>('0' + static_cast<int>(holds));
				}
				if (!seen.insert(key).second) {
					return Kept(key);
				}
				if (a_depth > MAX_DEPTH) {
					does |= kUnread;
					return Holds::kUnknown;
				}
				for (const auto& version : versions) {
					Join(key, Run(a_self, *version.in, *version.function, a_args, a_depth, key));
				}
				return Kept(key);
			}

			Holds Run(std::string_view a_self, const PexRead::Script& a_in, const PexRead::Function& a_function, const std::vector<Holds>& a_args, int a_depth, const std::string& a_key)
			{
				std::map<std::string, Holds> temps;  // the compiler's own, each set before it is read
				Holds                        result = Holds::kOther;
				const auto place = [&](const std::string& a_v) {
					const auto declared = Local(a_function, a_v) ? Declared{} : DeclaredIn(&a_in, a_v);
					return declared.owner ? KeyOf(*declared.owner, a_v) : a_key + "|" + PexRead::Lowered(a_v);
				};
				const auto holds = [&](const std::string& a_v) {
					if (a_v.empty() || Same(a_v, "self") || Same(a_v, "::nonevar")) {
						return Holds::kOther;
					}
					if (NamedForThem(a_v, TypeOf(a_in, a_function, a_v))) {
						return Holds::kPlayer;
					}
					if (Starts(a_v, "::temp")) {
						const auto it = temps.find(PexRead::Lowered(a_v));
						return it == temps.end() ? Holds::kOther : it->second;
					}
					return Kept(place(a_v));
				};
				const auto set = [&](const std::string& a_v, Holds a_holds) {
					if (Starts(a_v, "::temp")) {
						temps[PexRead::Lowered(a_v)] = a_holds;
					} else if (!a_v.empty() && !Same(a_v, "::nonevar")) {
						Join(place(a_v), a_holds);  // a branch may have left it as it was: what it ever held, it holds
					}
				};
				const auto given = [&](const std::vector<std::string>& a_from, std::size_t a_at) {
					std::vector<Holds> out;
					for (std::size_t i = a_at; i < a_from.size(); ++i) {
						out.push_back(holds(a_from[i]));
					}
					return out;
				};
				for (std::size_t i = 0; i < a_function.params.size() && i < a_args.size(); ++i) {
					set(a_function.params[i].name, a_args[i]);
				}
				for (const auto& i : a_function.code) {
					const auto& a = i.args;
					switch (i.op) {
					case PexRead::kAssign:
						set(a[0], holds(a[1]));
						break;
					case PexRead::kCast:
						set(a[0], Among(TypeOf(a_in, a_function, a[0]), SCALARS) ? Holds::kOther : holds(a[1]));
						break;
					case PexRead::kPropGet:
						{
							const bool own = Same(a[1], "self");
							set(a[2], Property(own ? &a_in : ScriptOf(TypeOf(a_in, a_function, a[1])), a[0], own, TypeOf(a_in, a_function, a[2])));
						}
						break;
					case PexRead::kPropSet:
						{
							const bool own = Same(a[1], "self");
							const auto what = holds(a[2]);
							const auto variable = "::" + a[0] + "_var";
							const auto declared = DeclaredIn(own ? &a_in : ScriptOf(TypeOf(a_in, a_function, a[1])), variable);
							if (declared.owner) {
								Join(KeyOf(*declared.owner, variable), what);
							}
							if (!own) {  // its own is its own memory; another script's is the world's, or the player handed to it
								does |= what == Holds::kPlayer ? kPlayer : kWorld;
							}
						}
						break;
					case PexRead::kArrayGet:
						set(a[0], holds(a[1]));
						break;
					case PexRead::kArraySet:
						if (holds(a[2]) > holds(a[0])) {
							set(a[0], holds(a[2]));
						}
						break;
					case PexRead::kReturn:
						if (!a.empty()) {
							result = (std::max)(result, holds(a[0]));
						}
						break;
					case PexRead::kCallMethod:
					case PexRead::kCallParent:
						{
							const bool        method = i.op == PexRead::kCallMethod;
							const auto&       name = a[0];
							const std::string on = method ? a[1] : "self";
							const bool        self = Same(on, "self");
							const auto        args = given(a, method ? 3 : 2);
							const std::string type = !method ? a_in.parent : self ? std::string{ a_self } : TypeOf(a_in, a_function, on);
							const auto        whom = holds(on);
							Holds             back = Holds::kOther;
							if (self && Same(name, "gotostate")) {
								does |= kMovesOn;
							}
							if (Among(name, ALIAS_GETS) && (whom == Holds::kPlayer || Extends(type, "alias"))) {
								back = whom == Holds::kPlayer ? Holds::kPlayer : Holds::kUnknown;
							} else if (whom == Holds::kPlayer) {
								if (!StartsAny(name, READS) && !Among(name, QUIET)) {
									does |= kPlayer;
								}
							} else if (whom == Holds::kUnknown && Among(name, DEEDS)) {
								does |= kPlayer;
							} else if (Coded(type, name)) {
								back = Call(self ? a_self : std::string_view{ type }, type, name, args, a_depth + 1);
							} else if (!Readable(type)) {
								does |= kUnread;  // nobody knows what it does with them
							} else {
								Native(type, name, self, args);
								back = Same(name, "getcombattarget") ? Holds::kUnknown : Holds::kOther;
							}
							set(method ? a[2] : a[1], back);
							const auto timed = self ? a_self : std::string_view{ type };
							if (Same(name, "RegisterForSingleUpdate") || Same(name, "RegisterForUpdate")) {
								Call(timed, timed, "OnUpdate", {}, a_depth + 1);
							} else if (Same(name, "RegisterForSingleUpdateGameTime") || Same(name, "RegisterForUpdateGameTime")) {
								Call(timed, timed, "OnUpdateGameTime", {}, a_depth + 1);
							}
						}
						break;
					case PexRead::kCallStatic:
						{
							const auto& type = a[0];
							const auto& name = a[1];
							const auto  args = given(a, 3);
							Holds       back = Holds::kOther;
							if (Coded(type, name)) {
								back = Call(type, type, name, args, a_depth + 1);
							} else if (!Readable(type)) {
								does |= kUnread;
							} else {
								Static(type, name);
								if (Same(type, "game")) {
									back = Same(name, "getplayer") ? Holds::kPlayer : Starts(name, "getform") || Starts(name, "find") ? Holds::kUnknown : Holds::kOther;
								}
							}
							set(a[2], back);
						}
						break;
					case PexRead::kNop:
					case PexRead::kJump:
					case PexRead::kJumpIf:
					case PexRead::kJumpUnless:
						break;
					case PexRead::kArrayFind:
					case PexRead::kArrayFindLast:
						set(a[1], Holds::kOther);  // its place, a number
						break;
					default:  // a sum, a comparison, a length: its result is nobody
						if (!a.empty()) {
							set(a[0], Holds::kOther);
						}
						break;
					}
				}
				return result;
			}

			void Native(std::string_view a_type, std::string_view a_name, bool a_onSelf, const std::vector<Holds>& a_args)
			{
				const bool given = std::ranges::find(a_args, Holds::kPlayer) != a_args.end();
				const bool maybe = given || std::ranges::find(a_args, Holds::kUnknown) != a_args.end();
				if (Among(a_type, SCREEN)) {
					does |= kPlayer;
				} else if (Same(a_type, "weather")) {
					does |= kWeather;
				} else if (Starts(a_name, "sendstoryevent")) {
					does |= kStory;
				} else if ((given && Among(a_name, GIVEN)) || (maybe && (Among(a_type, ON_THEM) || Among(a_name, HANDS)))) {
					does |= kPlayer;
				} else if (StartsAny(a_name, READS) || Among(a_name, QUIET)) {
					return;
				} else if (Among(a_name, STAGES) && Extends(a_type, "quest")) {
					does |= kStage;
				} else if (!(a_onSelf && (Starts(a_name, "disable") || Same(a_name, "delete")))) {  // but its own end
					does |= kWorld;
				}
			}

			void Static(std::string_view a_type, std::string_view a_name)
			{
				if (Same(a_type, "utility")) {
					if (Starts(a_name, "random")) {
						does |= kChance;
					}
				} else if (Same(a_type, "math") || Among(a_name, QUIET) || StartsAny(a_name, std::to_array<std::string_view>({ "shake", "get", "is", "query", "find" }))) {
					return;
				} else if (Same(a_type, "weather")) {
					does |= kWeather;
				} else {
					does |= kPlayer;  // Game's and Debug's others: the player's screen, controls, saves, words, achievements
				}
			}

			const Lookup&                lookup;
			std::set<std::string>        seen;  // the calls of this round
			std::map<std::string, Holds> kept;  // what each script's variable, each function's own and each call's result ever held
			bool                         grew = false;
		};
	}

	// Whether a script type answers a walk in: it, or a type it extends, has code for it.
	[[nodiscard]] inline bool AnswersEnter(std::string_view a_type, const Lookup& a_lookup) { return detail::Walk{ a_lookup }.Answers(a_type, ENTER); }

	// ... or a hit.
	[[nodiscard]] inline bool AnswersHit(std::string_view a_type, const Lookup& a_lookup) { return detail::Walk{ a_lookup }.Answers(a_type, "OnHit"); }

	// What a script type's answer to a walk in does (Does).
	[[nodiscard]] inline std::uint32_t Of(std::string_view a_type, const Lookup& a_lookup)
	{
		detail::Walk walk{ a_lookup };
		if (!walk.Readable(a_type)) {
			return kUnread;
		}
		walk.Enter(a_type);
		if (walk.Answers(a_type, "OnTriggerLeave") || walk.Answers(a_type, "OnTrigger")) {
			walk.does |= kLeave;
		}
		return walk.does;
	}
}
