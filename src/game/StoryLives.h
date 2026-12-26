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

	// What is known of an NPC the stories may hold.
	struct Hold
	{
		Whose whose = Whose::kSession;
		bool  together = true;   // our player stands apart in none of the stories that hold it, and is on the group's side of each
		bool  guarded = false;   // essential here at some time of this session: one our world's story needed, and did not only name

		// One quest that holds it, of a story or not.
		constexpr void By(Whose a_whose, bool a_together)
		{
			whose = (std::max)(whose, a_whose);
			together = together && (a_whose == Whose::kSession || a_together);
		}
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

		// a_ref, a_base: the NPC's own id and its base's. a_by(quest) for each that names it.
		template <class By>
		void Each(std::uint32_t a_ref, std::uint32_t a_base, By&& a_by) const
		{
			for (const auto id : { a_ref, a_base }) {
				if (const auto it = quests.find(id); it != quests.end()) {
					for (const auto quest : it->second) {
						a_by(quest);
					}
				}
			}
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

	// Those left alive here. One left stays so for who stands apart, also when the story's own script here takes its protection off
	// a moment before it kills it: our world's own story is what ends it. For who is on the group's side the story that took the
	// protection off is the session's too, so its word counts again. That is told by the base record alone: one protected only
	// through a quest's alias is so no more when that quest merely ends.
	class Left
	{
	public:
		// a_essential: now, by its base or an alias; a_byBase: by its base.
		[[nodiscard]] Word Judge(std::uint32_t a_ref, const Hold& a_hold, bool a_essential, bool a_byBase)
		{
			if (const auto it = left.find(a_ref); it != left.end()) {
				const bool ended = it->second && !a_byBase;
				if (a_essential || !a_hold.together || !ended) {
					return Word::kLeaves;
				}
				left.erase(it);
			}
			if (!a_essential || a_hold.whose == Whose::kSession) {
				return Word::kKills;
			}
			if (a_hold.whose == Whose::kUnknown) {
				return Word::kWaits;
			}
			left.emplace(a_ref, a_byBase);
			return Word::kLeaves;
		}
		[[nodiscard]] bool        Has(std::uint32_t a_ref) const { return left.contains(a_ref); }
		void                      Forget(std::uint32_t a_ref) { left.erase(a_ref); }  // it lives in the session again, or in another life
		void                      Clear() { left.clear(); }
		[[nodiscard]] std::size_t Size() const { return left.size(); }

	private:
		std::map<std::uint32_t, bool> left;  // whether its base record had it essential then
	};

	// A script's kill of a friend's game, of one this game runs, essential here: refused though that script took the protection
	// off (their story's end is not ours), or not answered for now, so that it is sent again.
	[[nodiscard]] constexpr Word OnScriptKill(Whose a_whose, bool a_essential)
	{
		return !a_essential || a_whose == Whose::kSession ? Word::kKills : a_whose == Whose::kUnknown ? Word::kWaits : Word::kLeaves;
	}

	// Whether a kill in our world of the copy of one another game runs is dealt at once, not held for its runner's word: its
	// runner may be on the other side and never let it die, and our story waits for that death. Only once our world's story took the
	// protection off; and no kill move of a friend's, which their own game deals. A blow a stand-in or another game's copy deals here may
	// have missed in its own game: it kills only one who was guarded (a story may have an NPC do the killing), and any other a
	// quest merely names is its runner's to kill.
	[[nodiscard]] constexpr bool DiesInOurs(bool a_worlds, bool a_guarded, bool a_essential, bool a_friendsMove, bool a_friendsBlow)
	{
		return a_worlds && !a_essential && !a_friendsMove && (a_guarded || !a_friendsBlow);
	}

	// Whether one dead here may be raised, as its runner's word has it alive: not one of these our
	// world needed and let die, nor one that was dead here from the first look (a_seenAlive: not): our save's story may have
	// ended it. Any other is raised as ever.
	[[nodiscard]] constexpr bool MayRise(const Hold& a_hold, bool a_seenAlive)
	{
		return a_hold.whose == Whose::kSession || (!a_hold.guarded && a_seenAlive);
	}
}
