#pragma once

#include "Protocol.h"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

// Whom a script lets be hurt (docs/DESIGN.md): what each game says of the protection its scripts take off an NPC or put on it, and
// when it makes the session's word of it here. The server's side is common/GuardBook.h. No game here: tests/GuardTests.cpp.
namespace GuardRules
{
	using Of = std::pair<Protocol::NpcKey, Protocol::Guard>;

	// An NPC as this game has it.
	struct Here
	{
		bool shown = false;       // it stands in this world: the NPC itself, or the copy that shows it
		bool ofQuest = false;     // an alias of a quest the session shares, under way here, holds it: else its protection is each game's own
		bool dead = false;
		bool on = false;          // it has that protection
	};
	[[nodiscard]] constexpr bool Judged(const Here& a_here) { return a_here.shown && a_here.ofQuest && !a_here.dead; }

	// Whether a script of ours that did so is told to the session. The NPC need not stand here: its own script does it as it
	// loads, before the session's list has it, and a quest's script does it from anywhere, while a friend's game shows the NPC.
	[[nodiscard]] constexpr bool Tells(const Here& a_here) { return a_here.ofQuest && !a_here.dead; }

	class Words
	{
	public:
		// A script of ours made it so just now. True: the session does not know, and is told.
		bool Ours(const Of& a_of, bool a_on)
		{
			auto [it, fresh] = words.try_emplace(a_of, Word{ a_on, true });
			if (!fresh && it->second.on == a_on) {
				it->second.made = true;
				return false;
			}
			it->second = { a_on, true };
			owed.erase(a_of);
			return true;
		}

		void Heard(const Of& a_of, bool a_on)
		{
			words[a_of] = { a_on, false };
			owed.erase(a_of);
		}

		// The words not made here yet. An NPC that is not here, or no shared quest's yet, waits for it.
		[[nodiscard]] std::vector<Of> Waiting() const
		{
			std::vector<Of> out;
			for (const auto& [of, word] : words) {
				if (!word.made) {
					out.push_back(of);
				}
			}
			return out;
		}

		// What to make of a word that waits, once it can be judged: nothing when the NPC is so already.
		std::optional<bool> Make(const Of& a_of, const Here& a_here)
		{
			const auto it = words.find(a_of);
			if (it == words.end() || it->second.made || !Judged(a_here)) {
				return std::nullopt;
			}
			it->second.made = true;
			return a_here.on == it->second.on ? std::nullopt : std::optional{ it->second.on };
		}

		// A load, or the host's reset, which a load is not always behind (QuestSync::HeardSides). a_sessions: this world is the
		// host's and is said anew, so the server and the friends forget the words, and a script that took a protection off may not
		// have run in it, or have run already and not run again. The friends' worlds are as
		// those words made them, so the host owes how each stands in its own (Stands). A friend's own load makes the session's
		// words again in the older world.
		void NewWorld(bool a_sessions)
		{
			if (a_sessions) {
				for (const auto& [of, word] : words) {
					owed.insert(of);
				}
				words.clear();
				return;
			}
			for (auto& [of, word] : words) {
				word.made = false;
			}
		}

		// The host's: whose protection it has yet to say, and what to say of one it can find. Safe: at once. Not so: of one a
		// shared quest holds, whether it stands here or not, for a friend may be with it: the save's own word is on it already, and
		// a script that makes it safe as it loads is said after this. A body: nothing.
		[[nodiscard]] std::vector<Of> Owed() const { return { owed.begin(), owed.end() }; }
		std::optional<bool>           Stands(const Of& a_of, const Here& a_here)
		{
			if (!owed.contains(a_of) || (!a_here.dead && !a_here.on && !Tells(a_here))) {
				return std::nullopt;
			}
			owed.erase(a_of);
			if (a_here.dead) {
				return std::nullopt;
			}
			words[a_of] = { a_here.on, true };
			return a_here.on;
		}

		// Its next life: the server has forgotten what was said of the last one, so a script that does it again is news.
		void Gone(const Protocol::NpcKey& a_key)
		{
			std::erase_if(words, [&](const auto& a_word) { return a_word.first.first == a_key; });
			std::erase_if(owed, [&](const Of& a_of) { return a_of.first == a_key; });
		}

		// The session's words are over with the host's last world; what the host owes of its new one stays owed.
		void Reset() { words.clear(); }
		void Clear()
		{
			words.clear();
			owed.clear();
		}
		[[nodiscard]] std::size_t Size() const { return words.size(); }

	private:
		struct Word
		{
			bool on = false;
			bool made = false;
		};
		std::map<Of, Word> words;
		std::set<Of>       owed;
	};
}
