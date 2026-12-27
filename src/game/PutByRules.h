#pragma once

#include "game/StashRows.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

// What a player puts by in a holder a stage opens for them (docs/DESIGN.md, "What was put by for the embassy"). A later stage
// moves it on into a chest they come to, once. In a session that stage may be done here before the holder is filled: a friend was
// ahead, or the container opened as our player joined. Nothing empties it then, and nobody can reach it. So the same move is made
// again. Free of the game; the rows are the scan's (LootRules::LENT).
namespace PutByRules
{
	using namespace std::chrono_literals;

	// The way to the container at Delphine's: the door of her room under the inn, which only her key opens. The first quest at
	// the inn gives the key (MQ106 200), and the embassy's own stages put it into that container with all else the player carries.
	inline constexpr std::uint32_t HOMES_DOOR = 0x00093BCD;

	// Whether a stage opens a holder for our player: what the session says of any quest waits until they have shut it (BusyRules).
	[[nodiscard]] constexpr bool Opens(std::string_view a_quest, std::uint16_t a_stage)
	{
		return std::ranges::any_of(LootRules::LENT, [&](const LootRules::Lent& a_row) { return a_row.opens == a_stage && a_quest == a_row.quest; });
	}
	[[nodiscard]] constexpr bool IsHolder(std::uint32_t a_ref) { return a_ref != 0 && std::ranges::contains(LootRules::LENT, a_ref, &LootRules::Lent::holder); }

	// ... and the way back to the chest once the group has left: the trapdoor to the cave below, which only a guard's key opens. Whoever
	// walked out that way has opened it. The front door is locked for good then.
	inline constexpr std::uint32_t CHESTS_DOOR = 0x0003650E;
	inline constexpr std::uint32_t CHESTS_PLACE = 0x00018C92;  // the embassy, as a location

	// The stage that locks the party's side of the embassy off for good. Whoever is somewhere else after it, with nobody in the session
	// to end the embassy for them, comes to the chest as little as after the end.
	inline constexpr std::uint16_t SHUTS = 165;

	// Whether that is settled now: the group has left (a_left), and our player can get at the chest for good. Not while the key to its door
	// lies in it (a_key): the door may stand open and be locked again before they come.
	[[nodiscard]] constexpr bool Settles(bool a_left, bool a_barred, bool a_key) { return a_left && !a_barred && !a_key; }

	// A friend on a loading screen is none for a while: nobody else is in the session once none was seen for so long.
	inline constexpr auto NOBODY = 20s;

	// Whether the chest is behind our player: a_left, the group has left; a_shut, SHUTS is done; a_friends, somebody else is in the
	// session; a_there, our player is at the embassy itself.
	[[nodiscard]] constexpr bool Behind(bool a_left, bool a_shut, bool a_friends, bool a_there) { return !a_there && (a_left || (a_shut && !a_friends)); }

	// Whether what lies at Delphine's is still what the quest put there. Settled once in a world, for good (a_settled): as the group has
	// left and our player can get at it, or it was brought to them. From then on it is a chest of theirs like any other. In a save
	// from long after the quest (a_over), which has no word of that, only with the key to its own door in it (a_key).
	[[nodiscard]] constexpr bool Owed(bool a_settled, bool a_over, bool a_key) { return !a_settled && (!a_over || a_key); }

	enum class To
	{
		kNone,
		kChest,  // where the quest's own stage moves it
		kHome,   // our player has left there: with the rest of their things
		kBag,    // ... and cannot get at those
	};

	struct Facts
	{
		bool          emptied = false;  // the stage that empties the holder is done here
		bool          done = false;     // ... and the chest is behind our player (Behind)
		bool          container = false;  // a container is on screen: this one, or one of the others
		bool          barred = false;   // the door to the rest is locked, and our player has no key to it
		bool          cutOff = false;   // the way back to the chest is locked so too
		bool          owed = false;     // what lies with the rest of their things is still the quest's doing (Owed)
		std::uint32_t held = 0;         // things in the holder, without quest items
		std::uint32_t chest = 0;        // ... in the chest
		std::uint32_t home = 0;         // ... with the rest of their things
	};

	// What lies where our player can't get at it.
	[[nodiscard]] constexpr std::uint32_t Lost(const Facts& a_facts) { return a_facts.held + (a_facts.done && a_facts.cutOff ? a_facts.chest : 0); }

	[[nodiscard]] constexpr To Where(const Facts& a_facts)
	{
		const auto lost = Lost(a_facts);
		if (a_facts.container || (!a_facts.emptied && !a_facts.done)) {
			return To::kNone;
		}
		if (a_facts.done && a_facts.barred) {
			return lost != 0 || (a_facts.owed && a_facts.home != 0) ? To::kBag : To::kNone;
		}
		return lost == 0 ? To::kNone : a_facts.done ? To::kHome : To::kChest;
	}

	inline constexpr auto SETTLES = 5s;  // the stage's own fragment may be at it
	inline constexpr int  TRIES = 6;

	struct Look
	{
		To move = To::kNone;   // to be moved there now
		To moved = To::kNone;  // what was asked for before is done: say so, once
	};

	// Asked for once the same has been wanted for SETTLES, again after as long, TRIES times at most. A move empties the holder, so
	// nothing is moved twice.
	class Mover
	{
	public:
		[[nodiscard]] Look Next(const Facts& a_facts, std::chrono::steady_clock::time_point a_now)
		{
			Look       out;
			const auto now = Where(a_facts);
			if (asked != To::kNone && Lost(a_facts) == 0 && (asked != To::kBag || !a_facts.owed || a_facts.home == 0)) {
				out.moved = asked;
				asked = To::kNone;
			}
			if (now != want || !since) {
				want = now;
				since = a_now;
				tries = 0;
				return out;
			}
			if (want == To::kNone || GaveUp() || a_now - *since < SETTLES) {
				return out;
			}
			since = a_now;
			++tries;
			asked = want;
			out.move = want;
			return out;
		}
		[[nodiscard]] bool GaveUp() const { return tries >= TRIES; }
		void               Clear() { *this = {}; }

	private:
		To                                                   want = To::kNone;
		To                                                   asked = To::kNone;
		std::optional<std::chrono::steady_clock::time_point> since;
		int                                                  tries = 0;
	};
}
