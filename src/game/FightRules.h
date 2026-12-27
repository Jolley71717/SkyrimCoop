#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// What the scripts here hear of an NPC's fight, and which game's scripts lead a boss (docs/DESIGN.md, "Fights the scripts
// follow"): the rules, free of the game (src/game/Fights.h is the game's side; tests/FightTests.cpp).
//
// The engine tells scripts of a fight by OnCombatStateChanged, once, as it begins, with the first target. Two things of a
// session come between: the target may be a friend's stand-in, which no script takes for the player; and a copy of an NPC
// another game runs may be put in a fight here too (a quest's stage does it in every game), so the script of a boss would
// lead him twice.
namespace FightRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// Whom the scripts hear that an NPC fights: an enemy of the players this game runs, begun on a friend, fights "the player",
	// as it would for them alone. Not one who is no enemy of the players (PeaceRules::Foe: guards, followers, who is after
	// somebody for a crime), nor the end of a fight, which names nobody.
	enum class Target
	{
		kAsIs,
		kPlayer,
	};
	[[nodiscard]] constexpr Target TargetOf(bool a_begins, bool a_standIn, bool a_foe, bool a_othersCopy)
	{
		return a_begins && a_standIn && a_foe && !a_othersCopy ? Target::kPlayer : Target::kAsIs;
	}

	// What a script on one of a quest's aliases listens to, its parents' above the engine's own type counted, in any state.
	struct Listens
	{
		bool fight = false;   // OnCombatStateChanged
		bool hit = false;     // OnHit
		bool update = false;  // OnUpdate

		constexpr Listens& operator|=(const Listens& a_other)
		{
			fight |= a_other.fight;
			hit |= a_other.hit;
			update |= a_other.update;
			return *this;
		}
	};
	// A script that leads its NPC through a fight: it begins with the fight, goes on by its own clock and minds the blows. In the
	// game's own data Harkon, Miraak and one of the dragons of the main quest. No list: a mod's boss made so counts too.
	[[nodiscard]] constexpr bool Leads(const Listens& a_script)
	{
		return a_script.fight && a_script.hit && a_script.update;
	}

	// Our player's fight with an NPC another game runs asks for it, but not for one a script there leads through a fight: the
	// script's place in it (the phase, who was called, what was healed) is in that game alone.
	[[nodiscard]] constexpr bool StaysInFight(bool a_led, bool a_fightsThere)
	{
		return a_led && a_fightsThere;
	}

	// A blow on an NPC nothing may hurt here takes nothing, whatever it took of the friend's copy: a boss's shield is his script's,
	// up in the game that leads him alone. A script's kill is judged by its own rule.
	[[nodiscard]] constexpr bool BlowLands(bool a_invulnerable, bool a_script)
	{
		return !a_invulnerable || a_script;
	}

	enum class Whose
	{
		kUs,
		kOther,
		kNobody,
	};

	enum class Do
	{
		kPass,
		kHold,
	};

	// How long a fight nobody runs yet waits for a game to take it before the scripts hear it all the same.
	inline constexpr auto UNRUN_FOR = 10s;

	// The fights of NPCs a script leads: each beginning waits until this game is known to run the NPC, and is forgotten when the
	// fight ends first. So of two games whose quest puts him in the same fight, one's script begins.
	class Book
	{
	public:
		[[nodiscard]] Do Heard(std::uint32_t a_id, bool a_begins, bool a_leads, bool a_othersCopy, Clock::time_point a_now)
		{
			if (!a_leads) {
				return Do::kPass;
			}
			if (a_begins) {
				if (!a_othersCopy && told.contains(a_id)) {
					return Do::kPass;
				}
				owed.try_emplace(a_id, a_now);
				return Do::kHold;
			}
			// The end is for who heard the beginning.
			const bool heard = told.erase(a_id) != 0;
			const bool waited = owed.erase(a_id) != 0;
			return heard || (!waited && !a_othersCopy) ? Do::kPass : Do::kHold;
		}

		// Whose scripts are to hear of their fight now. a_whose: who runs it; a_fights: whether it is in a fight here still.
		template <class WhoseFn, class FightsFn>
		[[nodiscard]] std::vector<std::uint32_t> Due(WhoseFn a_whose, FightsFn a_fights, Clock::time_point a_now)
		{
			std::vector<std::uint32_t> out;
			for (auto it = owed.begin(); it != owed.end();) {
				if (!a_fights(it->first)) {
					it = owed.erase(it);
					continue;
				}
				const auto whose = a_whose(it->first);
				if (whose == Whose::kUs || (whose == Whose::kNobody && a_now - it->second >= UNRUN_FOR)) {
					out.push_back(it->first);
					told.insert(it->first);
					it = owed.erase(it);
					continue;
				}
				++it;
			}
			return out;
		}

		// Told of the fight of a_id, whom a script of the quest a_quest leads.
		void Leads(std::uint32_t a_id, std::uint32_t a_quest) { quests[a_id] = a_quest; }
		// Whether a script of a_quest leads somebody through a fight here now. Whom else it moves then (a boss's other body) is this
		// game's to run too: its script would move a copy otherwise.
		template <class FightsFn>
		[[nodiscard]] bool LeadsNow(std::uint32_t a_quest, FightsFn a_fights) const
		{
			return a_quest != 0 && std::ranges::any_of(quests, [&](const auto& a_one) { return a_one.second == a_quest && told.contains(a_one.first) && a_fights(a_one.first); });
		}

		[[nodiscard]] bool        LeadsAny() const { return !quests.empty(); }
		[[nodiscard]] bool        Owed(std::uint32_t a_id) const { return owed.contains(a_id); }
		[[nodiscard]] bool        Told(std::uint32_t a_id) const { return told.contains(a_id); }
		[[nodiscard]] std::size_t Count() const { return owed.size(); }
		void                      Clear()
		{
			owed.clear();
			told.clear();
			quests.clear();
		}

	private:
		std::unordered_map<std::uint32_t, Clock::time_point> owed;
		std::unordered_set<std::uint32_t>                    told;
		std::unordered_map<std::uint32_t, std::uint32_t>     quests;  // of whom was told, the quest whose script leads it
	};
}
