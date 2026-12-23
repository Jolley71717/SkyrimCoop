#pragma once

#include "game/ClockRules.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

// When our player plays the game's opening, the ride to Helgen up to the way out of the keep's cave: our game is apart
// from the session's world then (common/ApartRules.h; docs/DESIGN.md, "Start new with friends"). Told by our own game's
// state alone, never by a session's word: a game started with friends, one started alone by a friend who joined late,
// and a save loaded from inside the opening after a crash or a death are all the same to it.
//
// The opening is quest MQ101 (Skyrim.esm 0003372B). The main menu's New starts it (StartNewGame, +959160 ID 52118; SE
// +8A20E0 ID 51246). Its stage 900 (the way out of the cave, or MQ102's stage 10 or 12) completes it and sets stage 1000,
// whose fragment puts Helgen as it stands afterwards: it is over then (END_WITHIN). Whether it
// has begun in a game that runs it untouched (the console's coc, an alternate start) is ClockRules::OpeningHolds. No game
// here: tests/ApartTests.cpp.
namespace OpeningRules
{
	using Clock = std::chrono::steady_clock;

	// A new game's world is up a moment before its opening has begun (its quest's scripts set the first stage): this long
	// after the player is first in it, it counts as in the opening. One begun another way (an alternate start) is in the
	// session's world after it, and never while its character is being made: counted from the race menu's close.
	inline constexpr auto BEGIN_WITHIN = std::chrono::seconds{ 20 };
	// Completed, MQ101 runs on through its last stages (900, 500, 1000). Seen in the game with stage 900 set by the console:
	// 3 s from 900 to 1000, and then still running over 80 s later. So it is over once it has stopped, or this long after it
	// completed, whichever comes first.
	inline constexpr auto END_WITHIN = std::chrono::seconds{ 10 };
	// A new game asked for that never came (the main menu still up): given up after this long.
	inline constexpr auto START_WITHIN = std::chrono::seconds{ 120 };

	struct Facts
	{
		bool          inWorld = false;   // our player is in a world, no loading screen up
		bool          mainMenu = false;  // the main menu is up, and no loading screen
		bool          running = false;   // MQ101 ...
		bool          completed = false;
		std::uint16_t stage = 0;
		bool          canMove = true;
		bool          making = false;  // the race menu is up: the character is being made
	};

	class Watch
	{
	public:
		// A new game begins (SKSE's word, or our own start of one from the waiting room): in the opening from now, through
		// its load, before a frame of its world is shared.
		void NewGame(Clock::time_point a_now)
		{
			*this = Watch{};
			in = fresh = true;
			startedAt = a_now;
		}

		// A save is about to load: what its world says decides, once it is up. Until then as before the load.
		void Loading()
		{
			startedAt.reset();
			completedAt.reset();
			firstIn.reset();
			seenFree = begun = fresh = alone = sameWorld = false;
		}

		// Whether our player is in the opening, from what the game shows now.
		bool Step(const Facts& a_facts, Clock::time_point a_now)
		{
			if (!a_facts.inWorld) {
				if (a_facts.mainMenu && (!startedAt || a_now - *startedAt >= START_WITHIN)) {
					*this = Watch{};  // back at the main menu, or the new game never came
				}
				return in;
			}
			// Begun once in this world, it goes on until its quest is done: a moment's movement in the cart is no end of it. A
			// new game's first moments, the player free before the ride takes them, are not one seen free outside of it.
			const bool runs = a_facts.running && !a_facts.completed;
			if (!startedAt && !begun && ClockRules::OpeningSeenFree(a_facts.running, a_facts.completed, a_facts.stage, a_facts.canMove)) {
				seenFree = true;
			}
			// The character being made (an alternate start's race menu, showracemenu, a mod's). The game is paused under that menu
			// (RaceSexMenu's constructor, +967950, gives it the flags 0x709: kPausesGame is the first), so its player could only
			// stand and be hit: they are met again once it is closed. A new game's own counts with its first moments below;
			// Helgen's is in the opening already.
			if (a_facts.making && !startedAt && !(begun && runs)) {
				alone = alone || !in;
				return in = true;
			}
			if (std::exchange(alone, false)) {
				sameWorld = true;  // the world they stood in, with nothing loaded since
				return in = false;
			}
			if ((begun && runs) || (!a_facts.making && ClockRules::OpeningHolds(a_facts.running, a_facts.completed, a_facts.stage, a_facts.canMove, seenFree))) {
				startedAt.reset();
				completedAt.reset();
				begun = true;
				sameWorld = false;
				return in = true;
			}
			if (startedAt) {  // a new game, its opening not begun yet
				firstIn = a_facts.making ? a_now : firstIn.value_or(a_now);
				if (a_now - *firstIn < BEGIN_WITHIN) {
					return in;
				}
				startedAt.reset();
				return in = false;
			}
			if (in && a_facts.running && a_facts.completed) {
				completedAt = completedAt.value_or(a_now);
				if (a_now - *completedAt < END_WITHIN) {
					return in;  // its last stages run
				}
			}
			return in = false;
		}

		[[nodiscard]] bool In() const { return in; }
		// Our player came out of it in the world they are in now: played it to its end, or began a new game that has none (an
		// alternate start). Not a save loaded over it.
		[[nodiscard]] bool PlayedOut() const { return (begun || fresh) && !in; }

		// Back from the race menu alone, in the world they were in before it: what is of it is theirs and the others' still.
		[[nodiscard]] bool SameWorld() const { return sameWorld && !in; }

	private:
		bool                             in = false;
		bool                             seenFree = false;
		bool                             alone = false;      // in for the race menu alone
		bool                             sameWorld = false;  // ... and out of it again
		bool                             fresh = false;  // the world we are in began as a new game, no save loaded since
		bool                             begun = false;  // it was seen to play in this world
		std::optional<Clock::time_point> startedAt;    // a new game asked for, its opening not begun yet
		std::optional<Clock::time_point> firstIn;      // ... and its world first seen
		std::optional<Clock::time_point> completedAt;  // MQ101 completed, its last stages running
	};

	// Whether the new game we are in was started from the waiting room: its world is the others' too, so what the session
	// knows stands when our player comes out of the opening. Of that world alone, told by its number (WorldRecord::Number): a
	// load of the same (a death in the opening) keeps it. In another world it doesn't count, and is over for good once our
	// player is out in that one, for the session is told of it anew then; loaded back before that, it counts again.
	class Together
	{
	public:
		// A new game began, from the room or not; or the session is left.
		void Set(bool a_together)
		{
			on = a_together;
			away = false;
			began.reset();
		}
		// Whether its world's number is still to be taken, from the first look at our player in it.
		[[nodiscard]] bool WantsWorld() const { return on && !away && !began; }
		void               World(std::uint64_t a_world) { began = WantsWorld() ? a_world : began; }
		// A load is over. a_worked: a save is in; a_world: the number that save itself says, or, when the load
		// failed, the one our game is in still. A save that says none ends it: every save of the game begun together says its
		// own, and what number it goes on with is no word on whose world it is. Whether it counted before and no more.
		bool Loaded(bool a_worked, std::uint64_t a_world)
		{
			const bool was = On();
			on = on && (!a_worked || a_world != 0);
			away = on && a_world != began;
			return was && !On();
		}
		// Our player is out of the opening and in a world (never at the main menu): another one ends it for good.
		void Out()
		{
			on = On();
			away = false;
		}
		[[nodiscard]] bool On() const { return on && !away; }

	private:
		bool                         on = false;
		bool                         away = false;  // another world is loaded over it
		std::optional<std::uint64_t> began;         // the number of the world it began
	};

	// Whether the world our player came into out of an opening is the others' too. Only asked, and it changes nothing: the
	// main menu ends an opening as well, with no world to be out in (Together::Out).
	[[nodiscard]] inline bool JoinsSession(const Watch& a_watch, const Together& a_together)
	{
		return a_watch.SameWorld() || (a_together.On() && a_watch.PlayedOut());
	}
}
