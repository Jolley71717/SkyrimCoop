#pragma once

#include "Protocol.h"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>

// The host's game goes on hosting when another character's save is loaded or a new game is started, and the server still
// holds what the session said of the last world's doors and traps (docs/DESIGN.md, "Another character while hosting").
// None of that may be made in the new world, whose save would keep it: which words are the old world's is worked out here.
// Free of the game: tests/OldWordsTests.cpp.
namespace OldWords
{
	using Protocol::RefState;

	// Whose world our game is in: the character id the game gives a character as it is named and writes in its saves (0: none).
	class Character
	{
	public:
		// Each frame in a world: a character that gets its id while it is played is the same one still.
		void Playing(std::uint32_t a_id)
		{
			if (!last || a_id != *last) {
				ours = a_id;
				last.reset();
			}
		}

		// A new game: nobody's yet. a_id: what the game still says, the last character's until this one is named.
		void New(std::uint32_t a_id)
		{
			ours = 0;
			last = a_id;
		}

		// A save of a_id was loaded: whether that is another world. One without an id, on either side, counts as another: it
		// can't be told.
		bool Loaded(std::uint32_t a_id)
		{
			const bool other = a_id == 0 || a_id != ours;
			ours = a_id;
			last.reset();
			return other;
		}

		[[nodiscard]] std::uint32_t Ours() const { return ours; }

	private:
		std::uint32_t                ours = 0;
		std::optional<std::uint32_t> last;
	};

	// The session's words on doors, part by part. The server says a door whole, so what it says of a friend's change now
	// holds the old world's parts too: a part is this world's once it is said otherwise than the old world had it.
	class Doors
	{
	public:
		// The part of a word that is of the world our game is in, and may be made. a_late: the server has not come to our new
		// world yet (it passed this on before): a word of the world before, but for one of our own of this world.
		RefState Heard(const RefState& a_word, std::uint32_t a_ourId, bool a_late)
		{
			auto&      known = said.try_emplace(a_word.refId).first->second;
			const bool own = a_word.playerId == a_ourId && mine.contains(a_word.refId);
			auto       out = a_word;
			Part(a_word.open, known.word.open, RefState::kUnknown, kOpen, known.old, own, a_late, out.open);
			Part(a_word.locked, known.word.locked, RefState::kUnknown, kLocked, known.old, own, a_late, out.locked);
			Part(a_word.lockLevel, known.word.lockLevel, RefState::LEVEL_UNKNOWN, kLevel, known.old, own, a_late, out.lockLevel);
			return out;
		}

		// We say it: this world's.
		void Sent(const RefState& a_word)
		{
			mine.insert(a_word.refId);
			auto& known = said[a_word.refId];
			if (a_word.open != RefState::kUnknown) {
				known.word.open = a_word.open;
				known.old &= ~kOpen;
			}
			if (a_word.locked != RefState::kUnknown) {
				known.word.locked = a_word.locked;
				known.old &= ~kLocked;
			}
			if (a_word.lockLevel != RefState::LEVEL_UNKNOWN) {
				known.word.lockLevel = a_word.lockLevel;
				known.old &= ~kLevel;
			}
		}

		// Our game is in another world now: everything said so far is the last one's.
		void NewWorld()
		{
			mine.clear();
			for (auto& [ref, known] : said) {
				known.old = kOpen | kLocked | kLevel;
			}
		}

		void Clear()
		{
			mine.clear();
			said.clear();
		}

	private:
		enum : std::uint32_t
		{
			kOpen = 1,
			kLocked = 2,
			kLevel = 4,
		};
		struct Known
		{
			RefState      word;
			std::uint32_t old = 0;  // the parts that are a last world's
		};

		static void Part(std::uint8_t a_said, std::uint8_t& a_known, std::uint8_t a_none, std::uint32_t a_part, std::uint32_t& a_old, bool a_own, bool a_late, std::uint8_t& a_out)
		{
			if (a_said == a_none) {
				return;
			}
			if (a_said != a_known) {
				a_known = a_said;
				a_old = a_late && !a_own ? a_old | a_part : a_old & ~a_part;
			}
			if ((a_old & a_part) != 0) {
				a_out = a_none;
			}
		}

		std::unordered_map<std::uint32_t, Known> said;  // every door the session said something of
		std::unordered_set<std::uint32_t>        mine;  // those our game said something of in this world
	};

	// The same for the traps: one word each.
	class Traps
	{
	public:
		// Whether a word is of the world our game is in, and may be made.
		bool Heard(std::uint32_t a_ref, std::uint8_t a_phase, bool a_late)
		{
			const auto [it, added] = said.try_emplace(a_ref, Known{ a_phase, a_late });
			if (!added && it->second.phase != a_phase) {
				it->second = { a_phase, a_late };
			}
			return !it->second.old;
		}

		void Sent(std::uint32_t a_ref, std::uint8_t a_phase) { said[a_ref] = { a_phase, false }; }

		void NewWorld()
		{
			for (auto& [ref, known] : said) {
				known.old = true;
			}
		}

		void Clear() { said.clear(); }

	private:
		struct Known
		{
			std::uint8_t phase = 0;
			bool         old = false;
		};
		std::unordered_map<std::uint32_t, Known> said;
	};
}
