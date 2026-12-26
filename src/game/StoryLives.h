#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>

// The leaders of a story with two sides somebody in the session stands apart in (docs/DESIGN.md, "One side for the group"):
// the one side's end is the death of the other's. A world on the other side, or one that has not got there, still needs them,
// and their game keeps them alive (essential) until its own story lets them die. So such an NPC lives and dies by each world
// itself, and the session's word on that death kills nobody. No game here: tests/SideTests.cpp.
namespace StoryLives
{
	// Whose a quest's story is, and so an NPC's it holds.
	enum class Whose : std::uint8_t
	{
		kSession,  // everybody is on one side of it, or it has none: as any other
		kUnknown,  // how the players stand in it is not known yet (our own word has no answer): nothing of it is made meanwhile
		kWorlds,   // somebody stands apart in it, or did in this session: each world's own
	};

	// The NPCs the records of the stories' quests name, by the quest: the one a quest forces into an alias, or the actor an alias is of.
	// A quest names its leaders before it starts and after it ends, when no alias of it holds them.
	class Named
	{
	public:
		void Add(std::uint32_t a_id, std::uint32_t a_quest)
		{
			if (a_id != 0) {
				quests[a_id].insert(a_quest);
			}
		}
		void                      Clear() { quests.clear(); }
		[[nodiscard]] std::size_t Size() const { return quests.size(); }

		// a_ref, a_base: the NPC's own id and its base's. a_whose(quest).
		template <class Of>
		[[nodiscard]] Whose WhoseIs(std::uint32_t a_ref, std::uint32_t a_base, Of&& a_whose) const
		{
			auto out = Whose::kSession;
			for (const auto id : { a_ref, a_base }) {
				if (const auto it = quests.find(id); it != quests.end()) {
					for (const auto quest : it->second) {
						out = (std::max)(out, a_whose(quest));
					}
				}
			}
			return out;
		}

	private:
		std::map<std::uint32_t, std::set<std::uint32_t>> quests;
	};

	// What this game does with one that lives here and that the session has dead.
	enum class Word : std::uint8_t
	{
		kKills,   // as any other
		kWaits,   // not now: looked at again
		kLeaves,  // left alive, and not run by this game (nobody runs one the session has dead)
	};

	// Those left alive here. One left stays so, also when the story's own script here takes its protection off a moment before
	// it kills it, or the players come to one side again: our world's own story is what ends it.
	class Left
	{
	public:
		[[nodiscard]] Word Judge(std::uint32_t a_ref, Whose a_whose, bool a_essential)
		{
			if (left.contains(a_ref)) {
				return Word::kLeaves;
			}
			if (!a_essential || a_whose == Whose::kSession) {
				return Word::kKills;
			}
			if (a_whose == Whose::kUnknown) {
				return Word::kWaits;
			}
			left.insert(a_ref);
			return Word::kLeaves;
		}
		[[nodiscard]] bool        Has(std::uint32_t a_ref) const { return left.contains(a_ref); }
		void                      Forget(std::uint32_t a_ref) { left.erase(a_ref); }  // it lives in the session again, or in another life
		void                      Clear() { left.clear(); }
		[[nodiscard]] std::size_t Size() const { return left.size(); }

	private:
		std::set<std::uint32_t> left;
	};

	// A script's kill of a friend's game, of one this game runs, essential here: refused though that script took the protection
	// off (their story's end is not ours), or not answered for now, so that it is sent again.
	[[nodiscard]] constexpr Word OnScriptKill(Whose a_whose, bool a_essential)
	{
		return !a_essential || a_whose == Whose::kSession ? Word::kKills : a_whose == Whose::kUnknown ? Word::kWaits : Word::kLeaves;
	}

	// Whether a kill in our world of the copy of one another game runs is dealt at once, not held for its runner's word: its
	// runner may be on the other side and never let it die, and our story waits for that death. Only once our world's story took the
	// protection off; and no kill move of a friend's, which their own game deals.
	[[nodiscard]] constexpr bool DiesInOurs(bool a_worlds, bool a_essential, bool a_friendsMove)
	{
		return a_worlds && !a_essential && !a_friendsMove;
	}

	// Whether one dead here may be raised, as its runner's word has it alive: never one of these.
	[[nodiscard]] constexpr bool MayRise(Whose a_whose) { return a_whose == Whose::kSession; }
}
