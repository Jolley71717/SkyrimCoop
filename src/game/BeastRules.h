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

	// An NPC's race is changed by scripts (SetRace), and the same script may run in each game, one after the other. The game
	// that runs the NPC says what its scripts made of it; the others show that. But a script asks for the race before it acts
	// ("a beast already?", "still a beast?") and skips the rest, gear and all, when the answer is not what it left. So a
	// friend's word never undoes what our own scripts did, and never touches an NPC a script here may still change (a_held):
	// one given before is put back at once. A race given on a friend's word is never said again, and never stays in this
	// player's save (Beasts.h).
	struct Form
	{
		std::uint32_t race = 0;      // at the last look (0: not looked at yet)
		std::uint32_t was = 0;       // its race before ours
		std::uint32_t ours = 0;      // the race we gave it on a friend's word (0: none)
		bool          scripted = false;  // as our own scripts, or our save, made it
		bool          fromSave = false;  // ... the save: said only where the session has no word
		std::uint32_t past = 0;      // the word as they did: spent

		struct Step
		{
			std::optional<std::uint32_t> say;  // to the session: the race our scripts gave it, 0 its own again
			std::uint32_t                give = 0;  // the race to give it here
		};

		// a_now: its race; a_own: its record's own, which the engine keeps while another is on. a_word: the session's (0: its own).
		// a_runs: this game runs the NPC. a_held: a script here may change it.
		[[nodiscard]] Step Look(std::uint32_t a_now, std::uint32_t a_own, std::uint32_t a_word, bool a_runs, bool a_held)
		{
			if (race == 0) {
				race = a_now;
				scripted = fromSave = a_now != a_own;
				past = a_word;
			} else if (a_now != race) {
				race = a_now;
				ours = 0;
				scripted = true;
				fromSave = false;
				past = a_word;
			}
			if (scripted) {
				const auto here = a_now == a_own ? 0 : a_now;
				// Its own again is said against the word as it was then: one that came after is a friend's news, not ours to end.
				if (a_runs && here != a_word && (!fromSave || a_word == 0) && (here != 0 || a_word == past)) {
					return { .say = here };
				}
				if (here != 0 || a_word == past) {
					return {};
				}
				scripted = false;  // its own again, and a word that came after
			}
			const auto wanted = a_word != 0 && !a_held ? a_word : a_own;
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
