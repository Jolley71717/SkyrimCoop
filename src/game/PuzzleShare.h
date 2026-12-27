#pragma once

#include "Protocol.h"
#include "PuzzleBook.h"
#include "game/PexRead.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// When how a puzzle stands is said, and when it is written (docs/DESIGN.md, "Puzzles"). Free of the game
// (tests/PuzzleShareTests.cpp); src/game/PuzzleStates.cpp reads the script machine and writes what these decide.
//
// Said: after a use, once the scripts are at rest and read the same twice, a second apart. Written: the whole group in one
// frame or nothing, and only where every script is there, at rest, has the state, and has had its own start here.
namespace PuzzleShare
{
	using Clock = std::chrono::steady_clock;
	using Protocol::PuzzleGroup;
	using Protocol::PuzzlePart;
	using Protocol::PuzzleScript;
	using Protocol::PuzzleValue;

	inline constexpr auto        SETTLE = std::chrono::seconds{ 1 };  // between the two readings that are the same
	inline constexpr auto        GIVE_UP = std::chrono::seconds{ 30 };
	inline constexpr auto        EVERY = std::chrono::milliseconds{ 250 };  // between two looks at what is due, for each takes the scripts' locks
	inline constexpr std::size_t MAX_WATCHED = 32;

	class Pace
	{
	public:
		[[nodiscard]] bool Go(Clock::time_point a_now)
		{
			if (a_now < next) {
				return false;
			}
			next = a_now + EVERY;
			return true;
		}

	private:
		Clock::time_point next{};
	};

	// Whether a thing one step from the one used is of its group.
	enum class Member : std::uint8_t
	{
		kIn,
		kOut,
		kNotNow,  // it is, and it isn't loaded: the group would be read without it (a pillar without the lever that counts it)
	};
	struct Facts
	{
		bool may = false;     // it is a thing whose scripts nothing else speaks for (PuzzleStates::May)
		bool loaded = false;
		bool scripted = false;
	};
	[[nodiscard]] constexpr Member MemberOf(const Facts& a_facts)
	{
		return !a_facts.may ? Member::kOut : a_facts.loaded ? Member::kIn : a_facts.scripted ? Member::kNotNow : Member::kOut;
	}

	// A script at work names its state so, in the game's own puzzles: a word made of it would leave the thing busy for good.
	[[nodiscard]] inline bool Busy(std::string_view a_state) { return PexRead::Same(a_state, "busy"); }

	// The uses of ours whose things are to be read, by the thing used.
	class Settling
	{
	public:
		void Used(std::uint32_t a_ref, Clock::time_point a_now)
		{
			if (watched.contains(a_ref) || watched.size() < MAX_WATCHED) {
				watched[a_ref] = { .since = a_now };
			}
		}

		// Those to be read now.
		[[nodiscard]] std::vector<std::uint32_t> Due(Clock::time_point a_now)
		{
			gaveUp += std::erase_if(watched, [&](const auto& a_e) { return a_now - a_e.second.since >= GIVE_UP; });
			std::vector<std::uint32_t> out;
			for (const auto& [ref, one] : watched) {
				if (!one.read || a_now - one.readAt >= SETTLE) {
					out.push_back(ref);
				}
			}
			return out;
		}

		// Its group as it reads, none while a script of it is at work: the group to say, once it has read the same twice.
		[[nodiscard]] std::optional<PuzzleGroup> Read(std::uint32_t a_ref, std::optional<PuzzleGroup> a_group, Clock::time_point a_now)
		{
			const auto it = watched.find(a_ref);
			if (it == watched.end()) {
				return std::nullopt;
			}
			auto& one = it->second;
			if (!a_group || std::ranges::any_of(a_group->parts, [](const PuzzlePart& a_part) {
					return std::ranges::any_of(a_part.scripts, [](const PuzzleScript& a_script) { return Busy(a_script.state); });
				})) {
				one.read.reset();
				return std::nullopt;
			}
			if (one.read && *one.read == *a_group && a_now - one.readAt >= SETTLE) {
				watched.erase(it);
				return a_group;
			}
			if (!one.read || *one.read != *a_group) {
				one.read = std::move(a_group);
				one.readAt = a_now;
			}
			return std::nullopt;
		}

		void                        Forget(std::uint32_t a_ref) { watched.erase(a_ref); }
		[[nodiscard]] bool          Watches(std::uint32_t a_ref) const { return watched.contains(a_ref); }
		[[nodiscard]] bool          Any() const { return !watched.empty(); }
		[[nodiscard]] std::uint64_t GaveUp() const { return gaveUp; }
		void                        Clear() { watched.clear(); }

	private:
		struct One
		{
			Clock::time_point          since;
			std::optional<PuzzleGroup> read;
			Clock::time_point          readAt;
		};
		std::unordered_map<std::uint32_t, One> watched;
		std::uint64_t                          gaveUp = 0;
	};

	// A script as it is in this game now.
	struct Here
	{
		PuzzleScript          now;     // its state, and its plain variables by name
		std::set<std::string> states;  // it can be in, its own and those of what it extends, in small letters
		std::set<std::string> shared;  // the variables that are shared (PuzzleScripts::SharedOf), in small letters
		std::set<std::string> starts;  // PuzzleScripts::Shape::starts
	};
	struct HerePart
	{
		std::uint32_t     ref = 0;
		std::vector<Here> scripts;
	};

	enum class Verdict : std::uint8_t
	{
		kSame,    // this world has it so
		kWrite,
		kNotYet,  // one is at work, or has not had its own start here
		kNever,   // a script, a state or a value of the word is not to be had here
	};
	[[nodiscard]] constexpr const char* VerdictName(Verdict a_verdict)
	{
		constexpr const char* NAMES[] = { "same", "write", "notyet", "never" };
		return static_cast<std::size_t>(a_verdict) < std::size(NAMES) ? NAMES[static_cast<std::size_t>(a_verdict)] : "?";
	}

	[[nodiscard]] inline const PuzzleValue* ValueOf(const PuzzleScript& a_script, std::string_view a_name)
	{
		const auto it = std::ranges::find_if(a_script.values, [&](const PuzzleValue& a_v) { return PexRead::Same(a_v.name, a_name); });
		return it != a_script.values.end() ? &*it : nullptr;
	}

	// What becomes of a word on a group, all of whose things are loaded here and at rest.
	[[nodiscard]] inline Verdict Judge(const PuzzleGroup& a_word, const std::vector<HerePart>& a_here)
	{
		bool same = true;
		bool notYet = false;
		for (const auto& part : a_word.parts) {
			const auto here = std::ranges::find(a_here, part.ref, &HerePart::ref);
			if (here == a_here.end()) {
				return Verdict::kNever;
			}
			for (const auto& script : part.scripts) {
				const auto mine = std::ranges::find_if(here->scripts, [&](const Here& a_s) { return PexRead::Same(a_s.now.type, script.type); });
				if (mine == here->scripts.end() || Busy(script.state)) {
					return Verdict::kNever;
				}
				const bool otherState = !PexRead::Same(mine->now.state, script.state);
				if (otherState && !script.state.empty() && !mine->states.contains(PexRead::Lowered(script.state))) {
					return Verdict::kNever;
				}
				bool other = otherState;
				for (const auto& value : script.values) {
					const auto now = ValueOf(mine->now, value.name);
					if (!now || now->kind != value.kind || !mine->shared.contains(PexRead::Lowered(value.name))) {
						return Verdict::kNever;
					}
					other = other || now->whole != value.whole || now->real != value.real;
				}
				notYet = notYet || Busy(mine->now.state);
				// Its own start sets it as it was made, and only until it has run: a word made before it would keep it from ever
				// running here, and one from a game where it had not run says nothing of the puzzle.
				for (const auto& start : mine->starts) {
					const auto now = ValueOf(mine->now, start);
					const auto then = ValueOf(script, start);
					notYet = notYet || !now || now->whole == 0;
					if (!then || then->whole == 0) {
						return Verdict::kNever;
					}
				}
				same = same && !other;
			}
		}
		return same ? Verdict::kSame : notYet ? Verdict::kNotYet : Verdict::kWrite;
	}

	// What of a word is written again as its things load, once it was made here: only the scripts a_resets says set themselves back
	// as they load (PuzzleScripts::Shape::resets). The others may have gone on since with no use at all, and that would be undone.
	template <class Resets>
	[[nodiscard]] PuzzleGroup OnlyResets(PuzzleGroup a_word, Resets a_resets)
	{
		for (auto& part : a_word.parts) {
			std::erase_if(part.scripts, [&](const PuzzleScript& a_script) { return !a_resets(a_script.type); });
		}
		std::erase_if(a_word.parts, [](const PuzzlePart& a_part) { return a_part.scripts.empty(); });
		return a_word;
	}

	// The session's words, and which of them are to be looked at here: one just heard, and every one again as its things load, for
	// some set themselves back each time they do (Karthspire's pillars, a lever from its place).
	class Following
	{
	public:
		struct Look
		{
			PuzzleGroup word;
			bool        again = false;  // it was made here before: OnlyResets
		};

		// a_ours: this world stands so already, as our player's use left it.
		void Heard(const PuzzleGroup& a_group, bool a_ours, Clock::time_point a_now)
		{
			PuzzleGroup whole;
			const auto  took = book.Add(a_group, whole);
			if (took != PuzzleBook::Take::kNews && took != PuzzleBook::Take::kSame) {
				return;
			}
			const auto& kept = *book.Find(a_group.parts.front().ref);
			for (const auto& part : kept.parts) {
				looks.erase(part.ref);
			}
			if (a_ours) {
				for (const auto& part : a_group.parts) {
					made.insert(part.ref);
				}
				return;
			}
			if (took == PuzzleBook::Take::kNews) {
				for (const auto& part : a_group.parts) {
					made.erase(part.ref);
				}
			}
			if (!IsMade(kept)) {
				looks[kept.parts.front().ref] = { a_now, false };
			}
		}

		// a_loaded: whether a thing is loaded here now. A group whose things have all come in is looked at from a second after.
		template <class Loaded>
		void See(Loaded a_loaded, Clock::time_point a_now)
		{
			book.Each([&](const PuzzleGroup& group) {
				const auto key = group.parts.front().ref;
				const bool here = std::ranges::all_of(group.parts, [&](const PuzzlePart& a_part) { return a_loaded(a_part.ref); });
				if (!here) {
					in.erase(key);
				} else if (in.insert(key).second) {
					looks[key] = { a_now, IsMade(group) };
				}
			});
			std::erase_if(looks, [&](const auto& a_e) { return !book.Find(a_e.first); });
			std::erase_if(in, [&](std::uint32_t a_key) { return !book.Find(a_key); });
		}

		// The groups to be looked at now: all of their things in, a second ago or more.
		[[nodiscard]] std::vector<Look> Due(Clock::time_point a_now)
		{
			std::vector<Look> out;
			for (auto it = looks.begin(); it != looks.end();) {
				const auto word = in.contains(it->first) ? book.Find(it->first) : nullptr;
				if (!word || a_now - it->second.since < SETTLE) {
					++it;
				} else if (a_now - it->second.since >= GIVE_UP) {
					++gaveUp;
					it = looks.erase(it);  // looked at again as its things next load
				} else {
					out.push_back({ *word, it->second.again });
					++it;
				}
			}
			return out;
		}

		// It has been looked at. a_stands: it stands so here, and else it can't, or isn't written.
		void Done(std::uint32_t a_ref, bool a_stands)
		{
			if (const auto group = book.Find(a_ref)) {
				looks.erase(group->parts.front().ref);
				if (a_stands) {
					for (const auto& part : group->parts) {
						made.insert(part.ref);
					}
				}
			}
		}
		// Anyone uses one of its things: what the session said before is no longer to be made, now or as they load, until the word that
		// follows the use.
		void Used(std::uint32_t a_ref) { book.Unsay(a_ref); }

		void Forget(std::uint32_t a_ref)
		{
			for (const auto ref : book.ForgetEach([&](const PuzzleGroup& a_group) { return a_group.Find(a_ref) != nullptr; })) {
				made.erase(ref);
			}
		}
		void Clear()
		{
			book.Clear();
			looks.clear();
			in.clear();
			made.clear();
		}
		[[nodiscard]] const PuzzleGroup* Find(std::uint32_t a_ref) const { return book.Find(a_ref); }
		[[nodiscard]] std::size_t        Size() const { return book.Size(); }
		[[nodiscard]] std::size_t        Waiting() const { return looks.size(); }
		[[nodiscard]] std::uint64_t      GaveUp() const { return gaveUp; }

	private:
		struct Waits
		{
			Clock::time_point since;
			bool              again = false;
		};

		[[nodiscard]] bool IsMade(const PuzzleGroup& a_group) const
		{
			return std::ranges::all_of(a_group.parts, [&](const PuzzlePart& a_part) { return made.contains(a_part.ref); });
		}

		// By a group's first thing, by id: it changes as the group grows, and the looks of the old one go with it (Heard).
		PuzzleBook                               book;
		std::unordered_map<std::uint32_t, Waits> looks;
		std::set<std::uint32_t>                  in;    // all loaded
		std::set<std::uint32_t>                  made;  // the things that have stood here as the session's word has them
		std::uint64_t                            gaveUp = 0;
	};
}
