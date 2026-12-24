#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

// The host's game goes on hosting when another character's save is loaded or a new game is started, and the friends' games
// still hold what the session said of the last world's doors and traps (docs/DESIGN.md, "Another character while hosting").
// None of that may be made in the new world, whose save would keep it: which words are the old world's is worked out here.
// Free of the game: tests/OldWordsTests.cpp.
namespace OldWords
{
	using Protocol::RefState;

	// The character a save is of, by its file's name: the game names a save of its own Save1_<id>_<...>, nine parts, and reads
	// the id there and nowhere else. 0: not known (a save with a name of its own, or a character that never had an id).
	[[nodiscard]] constexpr std::uint32_t CharacterOf(std::string_view a_save)
	{
		constexpr std::size_t PARTS = 9;
		if (a_save.size() > 4 && a_save[a_save.size() - 4] == '.') {
			a_save.remove_suffix(4);  // the file's ending, when it is said too
		}
		if (static_cast<std::size_t>(std::ranges::count(a_save, '_')) != PARTS - 1) {
			return 0;
		}
		const auto       start = a_save.find('_') + 1;
		const auto       id = a_save.substr(start, a_save.find('_', start) - start);
		std::uint32_t    out = 0;
		if (id.empty() || id.size() > 8) {
			return 0;
		}
		for (const char c : id) {
			const auto digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
			if (digit < 0) {
				return 0;
			}
			out = out * 16 + static_cast<std::uint32_t>(digit);
		}
		return out;
	}

	// Whose world our game is in: the character's id (0: not known).
	class Character
	{
	public:
		// Each frame in a world, what the game says: a character that gets its id while it is played is the same one still.
		void Playing(std::uint32_t a_id)
		{
			if (!last || a_id != *last) {
				ours = a_id;
				last.reset();
			}
		}

		// A new game: nobody's yet. a_id: what the game still says, the last character's until it gives this one its own.
		void New(std::uint32_t a_id)
		{
			ours = 0;
			last = a_id;
		}

		// A save of a_id was loaded, and the load worked: whether that is another character's world. Only when both are known:
		// one that isn't is taken for the same, or a character whose saves carry no id would lose the session's words at every
		// load, a death's too.
		bool Loaded(std::uint32_t a_id)
		{
			const bool other = a_id != 0 && ours != 0 && a_id != ours;
			ours = a_id;
			last.reset();
			return other;
		}

		[[nodiscard]] std::uint32_t Ours() const { return ours; }

	private:
		std::uint32_t                ours = 0;
		std::optional<std::uint32_t> last;
	};

	// The session's words on doors, part by part. A friend's game says a door as it stands there, so what is said of a friend's change now
	// can hold the old world's parts too: a part is this world's once it is said otherwise than the old world had it.
	class Doors
	{
	public:
		// The part of a word that is of the world our game is in, and may be made. a_late: the server has not come to our new
		// world yet (it passed this on before): a word of the world before, but for one of our own of this world.
		RefState Heard(const RefState& a_word, std::uint32_t a_ourId, bool a_late)
		{
			auto&      known = said.try_emplace(a_word.refId).first->second;
			if (a_word.playerId != 0 && a_word.playerId != a_ourId && !a_late) {
				friends.insert(a_word.refId);
			}
			const bool own = a_word.playerId == a_ourId && mine.contains(a_word.refId);
			auto       out = a_word;
			Part(a_word.open, known.word.open, RefState::kUnknown, kOpen, known.old, own, a_late, out.open);
			const bool locks = a_word.locked == RefState::kYes && known.word.locked != RefState::kYes;
			Part(a_word.locked, known.word.locked, RefState::kUnknown, kLocked, known.old, own, a_late, out.locked);
			if (locks && (known.old & kLocked) == 0) {
				known.old &= ~kLevel;  // locked in this world: at the level it is said with, the old one's or not
			}
			Part(a_word.lockLevel, known.word.lockLevel, RefState::LEVEL_UNKNOWN, kLevel, known.old, own, a_late, out.lockLevel);
			return out;
		}

		// Our player or our world changed it now, and we say so: this world's, and no friend's any more.
		void Sent(const RefState& a_word)
		{
			friends.erase(a_word.refId);
			Told(a_word);
		}

		// We say it as our record has it: this world's. A friend's word on it may be newer than that.
		void Told(const RefState& a_word)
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
			friends.clear();
			for (auto& [ref, known] : said) {
				known.old = kOpen | kLocked | kLevel;
			}
		}

		void Clear()
		{
			mine.clear();
			friends.clear();
			said.clear();
		}

		// Whether a friend was the last to change that door in this world, this session: our loads don't undo it.
		[[nodiscard]] bool Friends(std::uint32_t a_ref) const { return friends.contains(a_ref); }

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
		std::unordered_set<std::uint32_t>        friends;  // those a friend said something of since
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
