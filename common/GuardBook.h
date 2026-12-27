#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

// Whom a script lets be hurt, as the server keeps it (docs/DESIGN.md, "Whom a script lets be hurt"). A quest keeps an NPC safe (a
// ghost, invulnerable, essential) until a script of it takes that off, often in one game alone: the end of a scene one player
// was at. Another game may run the NPC, and there nothing could hurt it. So:
// - one taken off, in any game, is off in all of them;
// - put on again only by the game that took it off: another game's script does so as its player walks in late, and it would be
//   for good. Once that player left, by the game that runs the NPC. Any other hears the session's word;
// - one never taken off is put on by the game that runs it.
// No game and no network here: tests/GuardTests.cpp.
namespace GuardBook
{
	// The book's end, and one player's part of it: past either the oldest word (of all, or of theirs) goes for a new one.
	inline constexpr std::size_t MAX_WORDS = 256;
	inline constexpr std::size_t MAX_WORDS_EACH = 64;

	enum class Took
	{
		kNews,     // the session's word is another now: the others hear it
		kSame,     // it was so already, or nobody asked it
		kRefused,  // the session's word stands: the sayer hears it
	};

	class Book
	{
	public:
		Took Say(std::uint32_t a_player, const Protocol::NpcGuard& a_said, bool a_runs)
		{
			const auto it = words.find({ a_said.key, a_said.guard });
			const bool off = it != words.end() && !it->second.on;
			if (a_said.on && off && it->second.by != a_player && (it->second.by != 0 || !a_runs)) {
				return Took::kRefused;
			}
			if ((a_said.on && !off && !a_runs) || (it != words.end() && it->second.on == a_said.on)) {
				return Took::kSame;
			}
			if (it == words.end() || it->second.by != a_player) {
				const auto theirs = [&](const auto& a_word) { return a_word.second.by == a_player; };
				if (std::ranges::count_if(words, theirs) >= static_cast<std::ptrdiff_t>(MAX_WORDS_EACH)) {
					DropOldest(theirs);
				} else if (it == words.end() && words.size() >= MAX_WORDS) {
					DropOldest([](const auto&) { return true; });
				}
			}
			words[{ a_said.key, a_said.guard }] = { a_said.on, a_player, ++said };
			return Took::kNews;
		}

		// A player left: what their scripts took off stays off, and is whoever runs the NPC's to put on.
		void Left(std::uint32_t a_player)
		{
			for (auto& [of, word] : words) {
				word.by = word.by == a_player ? 0 : word.by;
			}
		}

		// The NPC's next life, or it is gone for good.
		void Gone(const Protocol::NpcKey& a_key)
		{
			std::erase_if(words, [&](const auto& a_word) { return a_word.first.first == a_key; });
		}

		// Every word, for a joiner.
		[[nodiscard]] std::vector<Protocol::NpcGuard> All() const
		{
			std::vector<Protocol::NpcGuard> out;
			for (const auto& [of, word] : words) {
				out.push_back({ .key = of.first, .guard = of.second, .on = word.on });
			}
			return out;
		}

		void Clear() { words.clear(); }

	private:
		struct Word
		{
			bool          on = false;
			std::uint32_t by = 0;
			std::uint64_t at = 0;  // which one it was, of all that were said
		};

		template <class Which>
		void DropOldest(Which a_which)
		{
			auto oldest = words.end();
			for (auto it = words.begin(); it != words.end(); ++it) {
				if (a_which(*it) && (oldest == words.end() || it->second.at < oldest->second.at)) {
					oldest = it;
				}
			}
			if (oldest != words.end()) {
				words.erase(oldest);
			}
		}

		std::uint64_t said = 0;
		std::map<std::pair<Protocol::NpcKey, Protocol::Guard>, Word> words;
	};
}
