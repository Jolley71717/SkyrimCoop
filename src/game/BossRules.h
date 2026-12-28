#pragma once

#include "game/PexRead.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Bosses whose script jumps them about or makes doubles of them (docs/DESIGN.md, "A boss who jumps and has doubles"), free of the
// game (src/game/Bosses.h is the game's side; tests/BossTests.cpp).
//
// Such a script runs in every game, and goes on doing so: its clock, his end, his quest's stage. What it does to his body is done in
// the game that runs him alone. Which scripts those are is read from their own compiled code, never from a list of names:
//   a jump: a script that answers blows has one function that takes the script's own NPC out of the world, moves it, and has it back.
//   a retreat: a script that answers blows, and never takes its NPC out of the world, has one function that makes it a ghost and moves it.
//   doubles: a script that answers blows places actors and keeps them in variables of its own.
//   helpers: see CallsHelp. There a friend's blow is given to the script as the player's.
// A script with a part of that alone is left as it is, and said once.
namespace BossRules
{
	using Lookup = std::function<const PexRead::Script*(std::string_view)>;
	inline constexpr int MAX_PARENTS = 16;

	// A loop that ends only by what the script's doubles answer: with none placed it would wait for ever.
	struct Wait
	{
		std::string              function;
		std::vector<std::string> placed;  // the variables asked
		bool                     operator==(const Wait&) const = default;
	};

	struct Shape
	{
		bool                     jumps = false;
		bool                     hides = false;  // a retreat
		bool                     places = false;
		bool                     partly = false;
		bool                     calls = false;  // calls his helpers at the player's blow alone, as his health falls
		std::vector<std::string> bases{};  // the variables that say what its doubles are made of
		std::vector<Wait>        waits{};
		// The variables that name where he waits out of the fight: he is moved there out of the world or as a ghost, and the same script
		// moves him back in plain sight. A place he only jumps to and fights at is none.
		std::vector<std::string> refuges{};
		[[nodiscard]] bool       Any() const { return jumps || hides || places || calls; }
	};

	namespace detail
	{
		using PexRead::Instruction;
		using PexRead::Lowered;
		using PexRead::Same;

		inline constexpr std::string_view NONE{};

		// The variable an instruction writes.
		[[nodiscard]] inline std::string_view Written(const Instruction& a_i)
		{
			const auto at = [&](std::size_t a_n) { return a_n < a_i.args.size() ? std::string_view{ a_i.args[a_n] } : NONE; };
			switch (a_i.op) {
			case PexRead::kCallMethod:
			case PexRead::kCallStatic:
			case PexRead::kPropGet:
				return at(2);
			case PexRead::kCallParent:
				return at(1);
			case PexRead::kNop:
			case PexRead::kJump:
			case PexRead::kJumpIf:
			case PexRead::kJumpUnless:
			case PexRead::kReturn:
			case PexRead::kPropSet:
			case PexRead::kArraySet:
				return NONE;
			case PexRead::kArrayFind:
			case PexRead::kArrayFindLast:
				return at(1);
			default:
				return at(0);
			}
		}
		[[nodiscard]] inline bool IsCopy(const Instruction& a_i) { return (a_i.op == PexRead::kAssign || a_i.op == PexRead::kCast) && a_i.args.size() >= 2; }
		[[nodiscard]] inline bool Calls(const Instruction& a_i, std::string_view a_name) { return a_i.op == PexRead::kCallMethod && a_i.args.size() >= 3 && Same(a_i.args[0], a_name); }
		[[nodiscard]] inline bool CallsAny(const Instruction& a_i, std::initializer_list<std::string_view> a_names)
		{
			return std::ranges::any_of(a_names, [&](std::string_view a_n) { return Calls(a_i, a_n); });
		}

		// What is done to the script's own NPC in one function, by the order of the code.
		struct Moves
		{
			int out = -1, moved = -1, back = -1;
			// moved after it was out, and back after that
			bool jump = false;
			// moved while a ghost
			bool hide = false;
			bool plain = false;             // moved in plain sight
			std::set<std::string> hidden{};  // the variables that name where he was moved to otherwise
		};
		[[nodiscard]] inline Moves MovesOf(const PexRead::Function& a_function, bool a_alias)
		{
			Moves                 out;
			std::set<std::string> own;
			std::map<std::string, std::string> held;  // a variable of the function's, and the one it was copied from
			if (!a_alias) {
				own.insert("self");
			}
			bool gone = false, elsewhere = false, ghost = false;
			for (int n = 0; n < static_cast<int>(a_function.code.size()); ++n) {
				const auto& i = a_function.code[n];
				const bool  onOwn = i.op == PexRead::kCallMethod && i.args.size() >= 3 && own.contains(Lowered(i.args[1]));
				if (onOwn && CallsAny(i, { "Disable", "DisableNoWait" })) {
					out.out = n;
					gone = true;
					elsewhere = false;
				} else if (onOwn && Calls(i, "MoveTo")) {
					out.moved = n;
					elsewhere = gone;
					out.hide = out.hide || ghost;
					if (!ghost && !gone) {
						out.plain = true;
					} else if (i.args.size() > 3) {
						const auto to = Lowered(i.args[3]);
						const auto from = held.find(to);
						out.hidden.insert(from == held.end() ? to : from->second);
					}
				} else if (onOwn && Calls(i, "SetGhost")) {
					ghost = i.truths.size() <= 3 || i.truths[3] != 0;
				} else if (onOwn && CallsAny(i, { "Enable", "EnableNoWait" })) {
					out.back = n;
					out.jump = out.jump || (gone && elsewhere);
					gone = false;
				}
				if (const auto to = Written(i); !to.empty() && !Same(to, "self")) {
					held.erase(Lowered(to));
					if (IsCopy(i)) {
						const auto from = held.find(Lowered(i.args[1]));
						const auto source = from == held.end() ? Lowered(i.args[1]) : from->second;
						held[Lowered(to)] = source;
					}
					const bool gets = a_alias && CallsAny(i, { "GetActorRef", "GetActorReference", "GetReference", "GetRef" }) && Same(i.args[1], "self");
					if (gets || (IsCopy(i) && own.contains(Lowered(i.args[1])))) {
						own.insert(Lowered(to));
					} else {
						own.erase(Lowered(to));
					}
				}
			}
			return out;
		}

		// The variables of the script a placed actor is kept in, and what each was made of.
		inline void PlacedBy(const PexRead::Function& a_function, std::set<std::string>& a_placed, std::set<std::string>& a_bases, bool& a_any)
		{
			std::map<std::string, std::string> fresh;  // a variable that holds one placed just now, and its base
			const auto                         local = [&](std::string_view a_name) {
				const auto named = [&](const PexRead::Named& a_v) { return Same(a_v.name, a_name); };
				return std::ranges::any_of(a_function.params, named) || std::ranges::any_of(a_function.locals, named);
			};
			for (const auto& i : a_function.code) {
				const auto to = Lowered(Written(i));
				if (to.empty()) {
					continue;
				}
				if (Calls(i, "PlaceActorAtMe")) {
					a_any = true;
					fresh[to] = i.args.size() > 3 ? i.args[3] : std::string{};
				} else if (const auto from = IsCopy(i) ? fresh.find(Lowered(i.args[1])) : fresh.end(); from != fresh.end()) {
					const auto base = from->second;
					if (!local(to)) {
						a_placed.insert(to);
						if (!base.empty() && !local(base)) {
							a_bases.insert(Lowered(base));
						}
					}
					fresh[to] = base;
				} else {
					fresh.erase(to);
				}
			}
		}

		// The loops of a function that wait, and end only by what a placed one answers.
		inline void WaitsOf(const PexRead::Function& a_function, const std::set<std::string>& a_placed, std::vector<Wait>& a_out)
		{
			const int size = static_cast<int>(a_function.code.size());
			const auto target = [&](int a_n) {
				const auto& i = a_function.code[a_n];
				const auto  place = i.op == PexRead::kJump ? 0u : 1u;
				return a_n + (place < i.numbers.size() ? i.numbers[place] : 0);
			};
			for (int end = 0; end < size; ++end) {
				const int start = a_function.code[end].op == PexRead::kJump ? target(end) : end;
				if (start < 0 || start >= end) {
					continue;
				}
				std::set<std::string> answers;  // what comes from a placed one's answer
				std::set<std::string> asked;
				bool                  waits = false, only = true, leaves = false;
				for (int n = start; n < end && only; ++n) {
					const auto& i = a_function.code[n];
					waits = waits || (i.op == PexRead::kCallStatic && i.args.size() >= 2 && Same(i.args[0], "Utility") && Same(i.args[1], "Wait"));
					if (i.op == PexRead::kReturn) {
						only = false;
					} else if (i.op == PexRead::kJump || i.op == PexRead::kJumpIf || i.op == PexRead::kJumpUnless) {
						if (const int to = target(n); to < start || to > end) {
							only = i.op != PexRead::kJump && !i.args.empty() && answers.contains(Lowered(i.args[0]));
							leaves = true;
						}
					}
					const auto to = Lowered(Written(i));
					if (to.empty()) {
						continue;
					}
					bool from = false;
					if (i.op == PexRead::kCallMethod) {
						from = a_placed.contains(Lowered(i.args[1]));
						if (from) {
							asked.insert(Lowered(i.args[1]));
						}
					} else if (i.op < PexRead::kJump) {  // copied, turned about or compared
						from = std::any_of(i.args.begin() + 1, i.args.end(), [&](const std::string& a_a) { return answers.contains(Lowered(a_a)); });
					}
					if (from) {
						answers.insert(to);
					} else {
						answers.erase(to);
					}
				}
				if (waits && only && leaves && !asked.empty()) {
					a_out.push_back({ Lowered(a_function.name), { asked.begin(), asked.end() } });
				}
			}
		}
	}

	namespace detail
	{
		// Whether a script calls helpers at the player's blow, as its NPC's health falls: what it does at a blow asks for the player and for
		// a share of a value, starts a scene, and does nothing else itself (a property read or set may run anything), and a function of its own
		// casts a spell. So a friend's blow given to it as the player's does no more than start that scene. What the scene's own scripts do
		// is not read: of the game's, Karstaag's alone, it counts the wave and calls the wraiths.
		[[nodiscard]] inline bool CallsHelp(const std::vector<const PexRead::Script*>& a_chain)
		{
			std::vector<const PexRead::Function*> reached;
			const auto reach = [&](std::string_view a_name) {
				bool any = false;
				for (const auto script : a_chain) {
					for (const auto& function : script->functions) {
						if (Same(function.name, a_name)) {
							any = true;
							if (std::ranges::find(reached, &function) == reached.end()) {
								reached.push_back(&function);
							}
						}
					}
				}
				return any;
			};
			const auto isScene = [&](std::string_view a_name) {
				return std::ranges::any_of(a_chain, [&](const PexRead::Script* a_s) {
					return std::ranges::any_of(a_s->variables, [&](const PexRead::Named& a_v) { return Same(a_v.name, a_name) && Same(a_v.type, "Scene"); });
				});
			};
			if (!reach("OnHit")) {
				return false;
			}
			bool asks = false, share = false, starts = false;
			for (std::size_t n = 0; n < reached.size(); ++n) {
				for (const auto& i : reached[n]->code) {
					if (i.op == PexRead::kCallStatic) {
						if (i.args.size() < 2 || !Same(i.args[0], "Game") || !Same(i.args[1], "GetPlayer")) {
							return false;
						}
						asks = true;
					} else if (i.op == PexRead::kCallMethod) {
						if (i.args.size() < 3) {
							return false;
						}
						if (CallsAny(i, { "GetAVPercentage", "GetActorValuePercentage" })) {
							share = true;
						} else if (Calls(i, "Start") && isScene(i.args[1])) {
							starts = true;
						} else if (Calls(i, "GotoState") && Same(i.args[1], "self")) {
							reach("OnBeginState");  // the game runs these with it
							reach("OnEndState");
						} else if (!Calls(i, "IsPlaying") && !(Same(i.args[1], "self") && reach(i.args[0]))) {
							return false;
						}
					} else if (i.op == PexRead::kCallParent || i.op == PexRead::kPropGet || i.op == PexRead::kPropSet) {
						return false;
					}
				}
			}
			return asks && share && starts && std::ranges::any_of(a_chain, [](const PexRead::Script* a_s) {
				return std::ranges::any_of(a_s->functions, [](const PexRead::Function& a_f) { return std::ranges::any_of(a_f.code, [](const Instruction& a_i) { return Calls(a_i, "Cast"); }); });
			});
		}
	}

	// What a script and those it extends do. a_type: one bound to an actor, or to a quest's alias.
	[[nodiscard]] inline Shape ShapeOf(std::string_view a_type, const Lookup& a_lookup)
	{
		std::vector<const PexRead::Script*> chain;
		bool                                alias = false, actor = false;
		for (auto script = a_lookup(a_type); script && static_cast<int>(chain.size()) < MAX_PARENTS;) {
			if (PexRead::Same(script->name, "Actor") || PexRead::Same(script->name, "ReferenceAlias")) {
				alias = PexRead::Same(script->name, "ReferenceAlias");
				actor = !alias;
				break;  // the engine's own type
			}
			chain.push_back(script);
			script = script->parent.empty() ? nullptr : a_lookup(script->parent);
		}
		Shape out;
		if (!alias && !actor) {
			return out;
		}
		std::set<std::string> placed, bases, hidden;
		bool                  jump = false, any = false, hit = false, hide = false, plain = false, away = false, moved = false, back = false;
		for (const auto script : chain) {
			for (const auto& function : script->functions) {
				hit = hit || (PexRead::Same(function.name, "OnHit") && !function.code.empty());
				const auto moves = detail::MovesOf(function, alias);
				jump = jump || moves.jump;
				hide = hide || moves.hide;
				plain = plain || moves.plain;
				hidden.insert(moves.hidden.begin(), moves.hidden.end());
				away = away || moves.out >= 0;
				moved = moved || moves.moved >= 0;
				back = back || moves.back >= 0;
				detail::PlacedBy(function, placed, bases, any);
			}
		}
		out.jumps = hit && jump;
		out.hides = hit && hide && !away;
		if ((out.jumps || out.hides) && plain) {
			for (const auto& name : hidden) {
				if (std::ranges::any_of(chain, [&](const PexRead::Script* a_s) { return std::ranges::any_of(a_s->variables, [&](const PexRead::Named& a_v) { return PexRead::Same(a_v.name, name); }); })) {
					out.refuges.push_back(name);
				}
			}
		}
		out.calls = hit && detail::CallsHelp(chain);
		out.places = hit && !placed.empty() && !bases.empty();
		out.partly = (!jump && away && moved && back) || (!out.places && hit && any);
		if (out.places) {
			out.bases.assign(bases.begin(), bases.end());
			for (const auto script : chain) {
				for (const auto& function : script->functions) {
					detail::WaitsOf(function, placed, out.waits);
				}
			}
		}
		return out;
	}

	enum class Call : std::uint8_t
	{
		kOut,    // Disable, DisableNoWait
		kMove,   // MoveTo
		kGhost,  // SetGhost(True)
		kPlace,  // PlaceActorAtMe
	};
	enum class Answer : std::uint8_t
	{
		kMake,
		kLeaveOut,
		kTell,  // made, and the others are told that he is gone for the moment
	};

	struct Asked
	{
		bool onOwn = false;   // the call is on the script's own NPC
		bool copy = false;    // that NPC is a copy here: another game runs it
		bool ending = false;  // its script's word of his death began this
	};

	// A call such a script makes itself. What brings him back (Enable, SetGhost(False)) is not asked about at all: it is made
	// whoever runs him by then, so a runner that changes in the middle of a jump leaves him out of no game's world. His end is
	// played in each game: it only brings him to where he lies.
	[[nodiscard]] constexpr Answer Judge(const Shape& a_shape, Call a_call, const Asked& a_asked)
	{
		if (a_call == Call::kPlace) {
			return a_shape.places && a_asked.copy ? Answer::kLeaveOut : Answer::kMake;
		}
		if (!(a_shape.jumps || (a_shape.hides && a_call != Call::kOut)) || !a_asked.onOwn || a_asked.ending) {
			return Answer::kMake;
		}
		return a_asked.copy ? Answer::kLeaveOut : a_call == Call::kOut ? Answer::kTell : Answer::kMake;
	}

	// One who stands at his refuge in the game that runs him, looked at steadily, in a session or not. His script moves him back once,
	// and which game's script that is may be gone, or an older session may have left him there.
	inline constexpr float AT_PLACE = 256.0f;
	enum class Last : std::uint8_t
	{
		kUnknown,    // where our script last moved him was not seen since the world was loaded
		kAtRefuge,
		kElsewhere,
	};
	struct Waiting
	{
		Last last = Last::kUnknown;  // made or left out
		bool ghost = false;          // as his script makes him while it has him wait
		bool hides = false;          // his script is one that has him wait so (Shape::hides), whether he is a ghost at the moment or not
		bool fight = false;          // another fights there: his crew, whom he waits out. Not he himself, who may see a player he can't reach
		bool toCome = false;         // an area not walked into yet has a script that knows him: it can call him back
	};
	inline constexpr auto MOVED_ON = std::chrono::seconds(5);
	inline constexpr auto UNCALLED = std::chrono::seconds(30);
	inline constexpr auto TOO_LONG = std::chrono::seconds(180);
	// How long this has to last until he is brought out (none: as long as it likes).
	[[nodiscard]] constexpr std::optional<std::chrono::seconds> Patience(const Waiting& a_one)
	{
		if (a_one.last == Last::kElsewhere) {
			return MOVED_ON;  // our script has had him back, and will not again
		}
		if (a_one.fight || a_one.toCome) {
			return std::nullopt;
		}
		return a_one.last == Last::kAtRefuge || a_one.ghost || a_one.hides ? TOO_LONG : UNCALLED;
	}

	// Where scripts nobody has read yet moved their own NPC. One whom his script has step forward is out of the world until then, so the
	// script is read only after it has moved him, and that move is the one that says where he belongs (Last). Kept by the script, as another
	// on him may move him too; past MOST the oldest goes.
	template <class Place>
	class EarlyMoves
	{
	public:
		static constexpr std::size_t MOST = 64;
		void Note(std::uint32_t a_who, std::string_view a_script, Place a_place)
		{
			(void)Take(a_who, a_script);
			if (moves.size() >= MOST) {
				moves.pop_front();
			}
			moves.push_back({ a_who, std::string(a_script), std::move(a_place) });
		}
		// Now that the script is known: where it moved him last, which is asked for once.
		[[nodiscard]] std::optional<Place> Take(std::uint32_t a_who, std::string_view a_script)
		{
			const auto it = std::ranges::find_if(moves, [&](const Move& a_m) { return a_m.who == a_who && a_m.script == a_script; });
			if (it == moves.end()) {
				return std::nullopt;
			}
			std::optional<Place> place{ std::move(it->place) };
			moves.erase(it);
			return place;
		}
		void Clear() { moves.clear(); }

	private:
		struct Move
		{
			std::uint32_t who = 0;
			std::string   script;  // its type, lowered
			Place         place;
		};
		std::deque<Move> moves;
	};

	// What is done to him as he is brought out. No ghost, wherever he goes: a runner's word can have made him one here (Guards) while our
	// script, which had him elsewhere last, never did and so never ends it, and nobody could hit him again. In sight only where our own
	// script hid him: one that moved him on has shown him itself.
	struct Back
	{
		bool unghost = false;
		bool show = false;
		bool operator==(const Back&) const = default;
	};
	[[nodiscard]] constexpr Back BroughtOut(const Waiting& a_one) { return { .unghost = a_one.ghost, .show = a_one.last != Last::kElsewhere }; }

	// The clock of one: true once he is to be brought out.
	class Patient
	{
	public:
		using Clock = std::chrono::steady_clock;
		[[nodiscard]] bool Over(std::optional<std::chrono::seconds> a_patience, Clock::time_point a_now)
		{
			if (a_patience != patience) {
				patience = a_patience;
				since = a_now;
			}
			return patience && a_now - since >= *patience;
		}

	private:
		std::optional<std::chrono::seconds> patience;
		Clock::time_point                   since{};
	};

	[[nodiscard]] inline bool IsEnding(std::string_view a_event) { return PexRead::Same(a_event, "OnDying") || PexRead::Same(a_event, "OnDeath"); }

	// The wait of a_function that can't end, as one of the doubles it asks is none (a_none: whether a variable holds none).
	[[nodiscard]] inline const Wait* StuckIn(const Shape& a_shape, std::string_view a_function, const std::function<bool(const std::string&)>& a_none)
	{
		const auto it = std::ranges::find_if(a_shape.waits, [&](const Wait& a_w) { return PexRead::Same(a_w.function, a_function) && std::ranges::any_of(a_w.placed, a_none); });
		return it == a_shape.waits.end() ? nullptr : &*it;
	}

	// How long a spare double has stood, of play: the script that waits for it stands still while the game is paused, and one freed by then
	// would never tell it that it is gone. A long step is a load or a stall, and counts a second.
	[[nodiscard]] constexpr std::chrono::steady_clock::duration Aged(std::chrono::steady_clock::duration a_age, std::chrono::steady_clock::duration a_step, bool a_paused)
	{
		return a_paused ? a_age : a_age + std::min<std::chrono::steady_clock::duration>(a_step, std::chrono::seconds{ 1 });
	}
}
