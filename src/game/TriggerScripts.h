#pragma once

#include "game/PexRead.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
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
		kUnread = 1 << 7,   // its file could not be read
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
	inline constexpr int              MAX_DEPTH = 6;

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
		inline constexpr auto GIVEN = std::to_array<std::string_view>({ "activate", "setactorcause", "forcerefto", "moveto" });

		class Walk
		{
		public:
			explicit Walk(const Lookup& a_lookup) : lookup(a_lookup) {}

			std::uint32_t does = kNothing;

			void Call(std::string_view a_self, std::string_view a_type, std::string_view a_name, const std::vector<bool>& a_player, int a_depth)
			{
				const auto versions = Find(a_type, a_name);
				if (versions.empty() || a_depth > MAX_DEPTH) {
					return;
				}
				auto key = PexRead::Lowered(a_type) + "." + PexRead::Lowered(a_name) + ":";
				for (const bool p : a_player) {
					key += p ? '1' : '0';
				}
				if (!seen.insert(std::move(key)).second) {
					return;
				}
				for (const auto& version : versions) {
					Run(a_self, *version.in, *version.function, a_player, a_depth);
				}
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

			[[nodiscard]] std::string TypeOf(const PexRead::Script& a_in, const PexRead::Function& a_function, std::string_view a_variable) const
			{
				if (Same(a_variable, "self")) {
					return a_in.name;
				}
				for (const auto* list : { &a_function.params, &a_function.locals }) {
					for (const auto& v : *list) {
						if (Same(v.name, a_variable)) {
							return v.type;
						}
					}
				}
				auto script = &a_in;
				for (int d = 0; script && d < MAX_PARENTS; ++d) {
					for (const auto& v : script->variables) {
						if (Same(v.name, a_variable)) {
							return v.type;
						}
					}
					script = script->parent.empty() ? nullptr : lookup(script->parent);
				}
				return {};
			}

			[[nodiscard]] bool IsQuest(std::string_view a_type) const
			{
				std::string type{ a_type };
				for (int d = 0; !type.empty() && d < MAX_PARENTS; ++d) {
					if (Same(type, "quest")) {
						return true;
					}
					const auto script = lookup(type);
					type = script ? script->parent : std::string{};
				}
				return false;
			}

			// A variable named for the player holds them, whatever the record puts in it.
			[[nodiscard]] static bool NamedForThem(std::string_view a_variable)
			{
				if (a_variable.starts_with("::")) {
					a_variable.remove_prefix(2);
				}
				if (a_variable.size() > 4 && Same(a_variable.substr(a_variable.size() - 4), "_var")) {
					a_variable.remove_suffix(4);
				}
				return Same(a_variable, "player") || Same(a_variable, "playerref") || Same(a_variable, "playeractor") || Same(a_variable, "playerreference");
			}

			void Run(std::string_view a_self, const PexRead::Script& a_in, const PexRead::Function& a_function, const std::vector<bool>& a_player, int a_depth)
			{
				std::set<std::string> theirs;
				for (std::size_t i = 0; i < a_function.params.size() && i < a_player.size(); ++i) {
					if (a_player[i]) {
						theirs.insert(PexRead::Lowered(a_function.params[i].name));
					}
				}
				const auto holds = [&](const std::string& a_v) { return theirs.contains(PexRead::Lowered(a_v)) || NamedForThem(a_v); };
				const auto set = [&](const std::string& a_v, bool a_on) {
					if (a_on) {
						theirs.insert(PexRead::Lowered(a_v));
					} else {
						theirs.erase(PexRead::Lowered(a_v));
					}
				};
				const auto flagsFrom = [&](const std::vector<std::string>& a_args, std::size_t a_from) {
					std::vector<bool> out;
					for (std::size_t i = a_from; i < a_args.size(); ++i) {
						out.push_back(holds(a_args[i]));
					}
					return out;
				};
				for (const auto& i : a_function.code) {
					const auto& a = i.args;
					switch (i.op) {
					case PexRead::kAssign:
						set(a[0], holds(a[1]));
						break;
					case PexRead::kCast:
						{
							const auto to = TypeOf(a_in, a_function, a[0]);
							set(a[0], holds(a[1]) && !Same(to, "bool") && !Same(to, "string"));
						}
						break;
					case PexRead::kPropGet:
						set(a[2], false);
						break;
					case PexRead::kPropSet:
						if (!Same(a[1], "self")) {  // its own is its own memory; another script's is the world's
							does |= kWorld;
						}
						break;
					case PexRead::kCallMethod:
					case PexRead::kCallParent:
						{
							const bool        method = i.op == PexRead::kCallMethod;
							const auto&       name = a[0];
							const std::string on = method ? a[1] : "self";
							const bool        self = Same(on, "self");
							const auto        flags = flagsFrom(a, method ? 3 : 2);
							const auto        type = !method ? a_in.parent : self ? std::string{ a_self } : TypeOf(a_in, a_function, on);
							const bool        theirsOn = holds(on);
							set(method ? a[2] : a[1], false);
							if (theirsOn) {
								if (!StartsAny(name, READS) && !Among(name, QUIET)) {
									does |= kPlayer;
								}
							} else if (Coded(type, name)) {
								Call(self ? a_self : std::string_view{ type }, type, name, flags, a_depth + 1);
							} else {
								Native(type, name, self, flags);
							}
							if (Same(name, "RegisterForSingleUpdate") || Same(name, "RegisterForUpdate")) {
								Call(a_self, a_self, "OnUpdate", {}, a_depth + 1);
							}
						}
						break;
					case PexRead::kCallStatic:
						{
							const auto& type = a[0];
							const auto& name = a[1];
							const auto  flags = flagsFrom(a, 3);
							set(a[2], Same(type, "game") && Same(name, "getplayer"));
							if (Coded(type, name)) {
								Call(type, type, name, flags, a_depth + 1);
							} else {
								Static(type, name);
							}
						}
						break;
					case 0:
					case PexRead::kJump:
					case PexRead::kJumpIf:
					case PexRead::kJumpUnless:
					case PexRead::kReturn:
					case PexRead::kArraySet:
						break;
					default:  // a sum, a comparison, an array's: its result is not the player
						if (!a.empty()) {
							set(a[0], false);
						}
						break;
					}
				}
			}

			void Native(std::string_view a_type, std::string_view a_name, bool a_onSelf, const std::vector<bool>& a_flags)
			{
				const bool given = std::ranges::find(a_flags, true) != a_flags.end();
				if (Among(a_type, SCREEN)) {
					does |= kPlayer;
				} else if (Same(a_type, "weather")) {
					does |= kWeather;
				} else if (Starts(a_name, "sendstoryevent")) {
					does |= kStory;
				} else if (given && (Among(a_type, ON_THEM) || Among(a_name, GIVEN))) {
					does |= kPlayer;
				} else if (StartsAny(a_name, READS) || Among(a_name, QUIET)) {
					return;
				} else if (Among(a_name, STAGES) && IsQuest(a_type)) {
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

			const Lookup&         lookup;
			std::set<std::string> seen;
		};
	}

	// Whether a script type answers a walk in: it, or a type it extends, has code for it.
	[[nodiscard]] inline bool AnswersEnter(std::string_view a_type, const Lookup& a_lookup) { return detail::Walk{ a_lookup }.Answers(a_type, ENTER); }

	// What a script type's answer to a walk in does (Does).
	[[nodiscard]] inline std::uint32_t Of(std::string_view a_type, const Lookup& a_lookup)
	{
		if (!a_lookup(a_type)) {
			return kUnread;
		}
		detail::Walk walk{ a_lookup };
		walk.Call(a_type, a_type, ENTER, { true }, 0);
		if (walk.Answers(a_type, "OnTriggerLeave") || walk.Answers(a_type, "OnTrigger")) {
			walk.does |= kLeave;
		}
		return walk.does;
	}
}
