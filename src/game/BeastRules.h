#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

// Beast forms (docs/DESIGN.md, "Beast forms"): the rules, free of the game. The game's side is src/game/Beasts.cpp, a
// friend's own body StandInRules::BodyOf and RemotePlayers; tests/BeastTests.cpp.
namespace BeastRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// ---- a vampire lord in the air ----

	// It rises and lands by one toggle (LevitationToggle, by the game's sneak action), so an event lost, or one from before
	// its stand-in was placed, would leave it the wrong way round for good. Its own event is let do it first.
	inline constexpr auto HOVER_AFTER = 1s;
	inline constexpr auto HOVER_AGAIN = 3s;
	inline constexpr int  HOVER_TRIES = 5;

	class Hover
	{
	public:
		// Whether to toggle it now. a_wanted: as its own game has it; a_shown: as it is here.
		[[nodiscard]] bool Due(bool a_wanted, bool a_shown, Clock::time_point a_now)
		{
			if (a_wanted == a_shown || a_wanted != wanted) {
				wanted = a_wanted;
				tries = 0;
				next = a_now + HOVER_AFTER;
				return false;
			}
			if (a_now < next || tries >= HOVER_TRIES) {
				return false;
			}
			++tries;
			next = a_now + HOVER_AGAIN;
			return true;
		}

	private:
		bool              wanted = false;
		int               tries = 0;
		Clock::time_point next{};
	};

	// ---- an NPC that changes (Aela, Harkon, a mod's) ----

	// An NPC's race is changed by scripts (SetRace), and which game's run differs: the one that runs the NPC, the host's, or
	// each. So the last change any game's own scripts make is the session's, whoever runs the NPC; one made here on a
	// friend's word is never said again, and never stays in this player's save (Beasts.h).
	struct Form
	{
		std::uint32_t race = 0;  // at the last look (0: not looked at yet)
		std::uint32_t was = 0;   // its race before ours
		std::uint32_t ours = 0;  // the race we gave it on a friend's word (0: none)

		struct Step
		{
			std::optional<std::uint32_t> say;  // to the session: the race our scripts gave it, 0 its own again
			std::uint32_t                give = 0;  // the race to give it here
		};

		// a_now: its race; a_own: its record's own, which the engine keeps while another is on. a_word: the session's last (none:
		// never said; 0: its own). a_speaks: ours is the host's game, whose NPCs are the session's from the start.
		[[nodiscard]] Step Look(std::uint32_t a_now, std::uint32_t a_own, std::optional<std::uint32_t> a_word, bool a_speaks)
		{
			if (race == 0) {
				race = a_now;
				if (!a_word && a_speaks && a_now != a_own) {
					return { .say = a_now };
				}
			} else if (a_now != race) {
				race = a_now;
				ours = 0;
				return { .say = a_now == a_own ? 0 : a_now };
			}
			if (!a_word) {
				return {};
			}
			const auto wanted = *a_word != 0 ? *a_word : a_own;
			return wanted != a_now ? Step{ .give = wanted } : Step{};
		}

		// The engine gave it a_given.
		void Given(std::uint32_t a_given, std::uint32_t a_own)
		{
			if (a_given == a_own) {
				ours = 0;
			} else {
				if (ours == 0) {
					was = race;
				}
				ours = a_given;
			}
			race = a_given;
		}
	};
}
