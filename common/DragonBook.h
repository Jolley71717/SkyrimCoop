#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

// The server's word on the dragon attacks the games start (kDragonAttacks, protocol 49; docs/DESIGN.md, "Dragon attacks").
// Each game's Story Manager rolls its own. Two players who walk into one encounter together can each roll a dragon, of two
// different quests: the first heard stands, and the game that said the later one ends its own (kDragonStandDown). Two of
// one quest are left alone: their dragons are one already, by the quest's alias (MadeBook's twins). No clock and no game
// here: tests/DragonTests.cpp.
namespace DragonBook
{
	// Two attacks this near each other are one place: four cells, the ground the game keeps loaded about a player and as far
	// as a dragon that hunts one of the two is seen by the other.
	inline constexpr float ONE_PLACE = 16384.0f;
	// Attacks kept a player: far more than the wait between two allows.
	inline constexpr std::size_t MAX_EACH = 8;

	enum class Verdict
	{
		kStands,     // the session's: passed on
		kStandDown,  // another player's is on in that place: the sender ends its own
		kRefused,    // not the sender's to say
		kKnown,      // said before
	};

	[[nodiscard]] inline bool OnePlace(const Protocol::DragonAttack& a_l, const Protocol::DragonAttack& a_r)
	{
		const auto x = a_l.x - a_r.x;
		const auto y = a_l.y - a_r.y;
		return a_l.world != 0 && a_l.world == a_r.world && x * x + y * y <= ONE_PLACE * ONE_PLACE;
	}

	class Book
	{
	public:
		// a_attack: begun in a_player's game. a_by: with kStandDown, whose attack stands there.
		Verdict Began(std::uint32_t a_player, Protocol::DragonAttack a_attack, std::uint32_t& a_by)
		{
			a_attack.player = a_player;
			a_by = 0;
			// Only a dragon that game made: a placed one (a called friend, a lair's) is somebody's by itself and no attack.
			if (a_attack.over || !a_attack.key.IsSpawn() || a_attack.key.spawner != a_player) {
				return Verdict::kRefused;
			}
			// One dragon is one attack, whatever quests hold it: never ended for its own sake.
			if (std::ranges::any_of(attacks, [&](const auto& a_on) { return a_on.key == a_attack.key; })) {
				return Verdict::kKnown;
			}
			std::size_t theirs = 0;
			for (const auto& on : attacks) {
				if (on.player == a_player) {
					++theirs;
				} else if (OnePlace(on, a_attack) && (on.quest != a_attack.quest || a_attack.quest == 0)) {
					a_by = on.player;
				}
			}
			if (a_by != 0) {
				return Verdict::kStandDown;
			}
			if (theirs >= MAX_EACH) {
				return Verdict::kRefused;
			}
			attacks.push_back(a_attack);
			return Verdict::kStands;
		}

		// a_player's attack is over (its quest ended).
		void Ended(std::uint32_t a_player, const Protocol::DragonAttack& a_attack)
		{
			std::erase_if(attacks, [&](const auto& a_on) { return a_on.player == a_player && a_on.quest == a_attack.quest && a_on.key == a_attack.key; });
		}

		// The dragon died, or is gone from its game: its attack holds the place no longer.
		void Gone(const Protocol::NpcKey& a_key)
		{
			std::erase_if(attacks, [&](const auto& a_on) { return a_on.key == a_key; });
		}

		void Leave(std::uint32_t a_player)
		{
			std::erase_if(attacks, [&](const auto& a_on) { return a_on.player == a_player; });
		}

		// Those that go on, for a joiner.
		[[nodiscard]] const std::vector<Protocol::DragonAttack>& All() const { return attacks; }

	private:
		std::vector<Protocol::DragonAttack> attacks;
	};

	// The group's wait for the next dragon (kDragonWait), kept for whoever joins a dedicated server: with a host in, its game
	// says it. It runs by the calendar of whose clock is the session's; another owner's calendar is another, so only the days
	// that go by between two reports of one owner count.
	class Wait
	{
	public:
		// The games only ever put theirs off, so a shorter word than what is left changes nothing.
		void Said(const Protocol::DragonWait& a_word)
		{
			if (a_word.days > word.days) {
				word = a_word;
			}
		}
		void Clock(std::uint32_t a_owner, float a_daysPassed)
		{
			if (a_owner == owner && a_daysPassed > today) {
				word.days = (std::max)(0.0f, word.days - (a_daysPassed - today));
			}
			owner = a_owner;
			today = a_daysPassed;
		}
		// What is left; none: over (under a quarter of an hour of the game is the numbers' rounding), or never said.
		[[nodiscard]] std::optional<Protocol::DragonWait> Left() const { return word.days > 0.01f ? std::optional{ word } : std::nullopt; }

	private:
		Protocol::DragonWait word;
		std::uint32_t        owner = 0;
		float                today = 0.0f;
	};
}
