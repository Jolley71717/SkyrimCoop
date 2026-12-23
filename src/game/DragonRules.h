#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

// Dragon attacks that happen for the whole group (docs/DESIGN.md, "Dragon attacks"): the rules, free of the game. The game's
// side is src/game/Dragons.cpp, the server's common/DragonBook.h; tests/DragonTests.cpp.
namespace DragonRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// ---- the wait between two attacks ----

	// The game keeps the day the next dragon may come at the earliest (its global WINextDragon): WIFunctionsScript's
	// updateWIDragonTimer puts it off as an attack starts and as a dragon turns on the player, and every Story Manager node
	// and quest of a random dragon asks it. Only the game the dragon came in puts it off, so the next friend's game sent
	// another at once. What is left of the wait goes to the others instead of the day: their calendars differ.

	// A change below this (in days: half a minute of play at the game's own timescale) is the numbers' rounding.
	inline constexpr float SLACK = 0.01f;

	// The days left, as a word; none: over, or past what a session believes.
	[[nodiscard]] inline std::optional<float> DaysLeft(float a_next, float a_today)
	{
		const float left = a_next - a_today;
		return left > SLACK && left <= Protocol::MAX_DRAGON_WAIT ? std::optional{ left } : std::nullopt;
	}

	// How long our own game's scripts would make the wait now: its global WIWaitDragon, three days more once the main quest is
	// over (updateWIDragonTimer adds them after MQ305).
	[[nodiscard]] constexpr float OwnDays(float a_waitDragon, bool a_mainQuestOver) { return (a_waitDragon > 0.0f ? a_waitDragon : 0.0f) + (a_mainQuestOver ? 3.0f : 0.0f); }

	// Whether a change that left a_left days was that timer's, an attack: another script's shorter peace is its own player's
	// (Meridia's, DA09Script: one day).
	[[nodiscard]] constexpr bool OfAttack(float a_left, float a_waitDragon) { return a_left >= a_waitDragon - 0.05f; }

	// What our game's day becomes for a friend's a_left days; none: ours is as late already. Never brought nearer: a wait of
	// our own is our game's to end. Never past a_own days from today: this is written into the player's own save.
	[[nodiscard]] inline std::optional<float> PutOff(float a_next, float a_today, float a_left, float a_own)
	{
		const float day = a_today + (std::min)(a_left, a_own);
		return day > a_next + SLACK ? std::optional{ day } : std::nullopt;
	}

	// The session's last word on the wait, put to our game again for a while: as a session is joined its clock is still to be
	// lined up (days may go by at once), and a save loaded in it may be from before the attack.
	inline constexpr auto SETTLES_FOR = 60s;
	// More days than this between two looks while the clock is lined up are that, no time gone by.
	inline constexpr float LINED_UP = 0.02f;

	// Its time is the game's calendar: a wait slept through is over, and a load does not bring it back.
	class Word
	{
	public:
		void Set(float a_days, float a_own, float a_today, Clock::time_point a_now)
		{
			days = (std::min)(a_days, a_own);
			last = a_today;
			since = a_now;
		}
		// The session was joined, or a save loaded in it: the calendar is another.
		void Loaded(Clock::time_point a_now)
		{
			since = lining = a_now;
			last.reset();
		}
		void Forget()
		{
			days = 0.0f;
			put.reset();
		}
		// Once a look, before Due. a_character: the one playing (0: not known); another's save owes nothing.
		void Look(float a_today, std::uint32_t a_character, Clock::time_point a_now)
		{
			if (a_character != 0) {
				if (character != 0 && character != a_character) {
					Forget();
				}
				character = a_character;
			}
			const float gone = last ? a_today - *last : 0.0f;
			last = a_today;
			if (gone > 0.0f && !(gone > LINED_UP && a_now - lining <= SETTLES_FOR)) {
				days = (std::max)(0.0f, days - gone);
			}
		}
		// What our game's day becomes for it, taken as written; none: nothing to do. The clock may be set back once the day is
		// written (half a day, as it is lined up: ClockRules::LineUp): a day that is ours and by then further off than our own
		// scripts would put it comes back to that. One those scripts wrote is left alone.
		[[nodiscard]] std::optional<float> Due(float a_next, float a_today, float a_own, Clock::time_point a_now)
		{
			std::optional<float> due;
			if (put && a_next == *put && a_next > a_today + a_own + SLACK) {
				due = a_today + a_own;
			} else if (days > SLACK && a_now - since <= SETTLES_FOR) {
				due = PutOff(a_next, a_today, days, a_own);
			}
			if (due) {
				put = due;
			}
			return due;
		}

	private:
		float                days = 0.0f;
		std::optional<float> last;  // the day at the last look
		std::optional<float> put;   // the day we wrote last
		std::uint32_t        character = 0;
		Clock::time_point    since{};
		Clock::time_point    lining{};
	};

	// Watches our game's day. A load, or a friend's word made here, is no news (Seen).
	class Wait
	{
	public:
		void Seen(float a_next) { last = a_next; }
		void Forget() { last.reset(); }
		// Whether our game's scripts put the next dragon off since the last look.
		[[nodiscard]] bool Moved(float a_next)
		{
			const bool moved = last && a_next > *last + SLACK;
			last = a_next;
			return moved;
		}

	private:
		std::optional<float> last;
	};

	// ---- an attack of ours that another player's stands in the place of ----

	// Ended only this soon after it began, and only while its dragon fights nobody: never a dragon someone sees and fights.
	inline constexpr auto STAND_DOWN_WITHIN = 15s;

	[[nodiscard]] constexpr bool MayStandDown(Clock::duration a_age, bool a_fighting, bool a_dead)
	{
		return a_age >= 0s && a_age <= STAND_DOWN_WITHIN && !a_fighting && !a_dead;
	}

	// ---- a dragon that rose ----

	// A quest holds a dragon until its moment: a ghost, restrained, kept from flying (a burial mound's, FXDragonMoundSCRIPT).
	// What lets it go is a scene of actors, played by the game that runs them; in a friend's game they are copies and the
	// scene stands still, so the friend's dragon stayed a ghost no blow of theirs could touch.
	struct Held
	{
		bool ghost = false;
		bool restrained = false;

		[[nodiscard]] constexpr bool Any() const { return ghost || restrained; }
	};

	// Its runner says a dragon is up while its mound's script raises it (so every game shows it break out together), and
	// while it fights, held by nothing that keeps it from it.
	[[nodiscard]] constexpr bool SaysUp(bool a_fighting, bool a_dead, const Held& a_held, bool a_rising) { return !a_dead && (a_rising || (a_fighting && !a_held.Any())); }
	inline constexpr auto SAY_EVERY = 5s;
	// A word this old is no reason any more.
	inline constexpr auto UP_FOR = 15s;
	// The mound's own script is given this long to let it go (its explosions and the skin take 11 s), then we do; while it is
	// seen at work, longer.
	inline constexpr auto RISING = 15s;
	inline constexpr auto RISING_AT_MOST = 60s;
	// What was heard of a dragon is remembered this long.
	inline constexpr auto        UP_KEPT = 30min;
	inline constexpr std::size_t MAX_UPS = 256;

	// What a runner said last of one of its dragons.
	struct Told
	{
		Clock::time_point at{};
		bool              up = false;
		bool              held = false;
		bool              mayFly = true;

		// The word that is due now, if any: that it is up, again every SAY_EVERY and at once when that is new or whether it may
		// fly changed; and once, of one that was said up, that a quest holds it.
		[[nodiscard]] std::optional<Protocol::DragonUp> Due(const Protocol::NpcKey& a_key, bool a_up, bool a_held, bool a_mayFly, Clock::time_point a_now)
		{
			if (a_up ? up && mayFly == a_mayFly && a_now - at < SAY_EVERY : !(up && a_held)) {
				return std::nullopt;
			}
			*this = { .at = a_now, .up = a_up, .held = !a_up, .mayFly = a_mayFly };
			return Protocol::DragonUp{ .key = a_key, .mayFly = a_mayFly, .held = !a_up };
		}
	};

	enum class Wake
	{
		kNothing,
		kRise,   // by its mound's script, which shows it break out
		kLetGo,  // by the engine's own calls
	};

	// What the others said of a dragon that is not ours to run. Only a hold that was on it here when its runner first said it
	// up is let go of: one that begins later is this game's own quest at work (the trap at Dragonsreach, a dragon whose will is
	// bent), and stays till that quest or, once the runner said its own held too, the runner's next "up" ends it.
	class Up
	{
	public:
		// Its runner's word.
		void Heard(const Protocol::DragonUp& a_word, Clock::time_point a_now)
		{
			heard = a_now;
			up = !a_word.held;
			if (a_word.held) {
				judged = open = false;
				rising.reset();
			}
			if (!mayFly || *mayFly != a_word.mayFly) {
				mayFly = a_word.mayFly;
				flight = a_word.mayFly;
			}
		}

		// A game that does not run it: its mound there lets it out.
		void Raised(Clock::time_point a_now) { raised = a_now; }

		// Our game runs it now: what holds it here is ours to end.
		void Ours()
		{
			up = judged = open = false;
			mayFly.reset();
			flight.reset();
		}

		// Whether a mound may still raise it, which is worth looking for one.
		[[nodiscard]] bool Asked(Clock::time_point a_now) const { return Fresh(raised, a_now) || (up && Fresh(heard, a_now)); }

		// a_mound: a mound here holds this dragon, its script waiting; a_raising: that script is letting it out.
		[[nodiscard]] Wake Next(const Held& a_held, bool a_mound, bool a_raising, Clock::time_point a_now)
		{
			if (up && !judged) {
				judged = true;
				open = a_held.Any();
			}
			if (!a_held.Any()) {
				rising.reset();
				raised.reset();
				open = false;
				return Wake::kNothing;
			}
			const bool theirs = open && Fresh(heard, a_now);
			if (rising) {
				const auto age = a_now - *rising;
				return age < RISING || (a_raising && age < RISING_AT_MOST) ? Wake::kNothing : open ? Wake::kLetGo : Wake::kNothing;
			}
			if (a_raising) {
				return Wake::kNothing;  // our own game's scene lets it out
			}
			if (a_mound && (theirs || Fresh(raised, a_now))) {
				rising = a_now;
				return Wake::kRise;
			}
			return theirs ? Wake::kLetGo : Wake::kNothing;
		}

		// Whether it may fly, to be made so here once: our own quests may change it after.
		[[nodiscard]] std::optional<bool> Flight(const Held& a_held, Clock::time_point a_now)
		{
			return a_held.Any() || !Fresh(heard, a_now) ? std::nullopt : std::exchange(flight, std::nullopt);
		}

		[[nodiscard]] bool Over(Clock::time_point a_now) const { return a_now - (std::max)(heard, raised.value_or(heard)) > UP_KEPT; }

	private:
		[[nodiscard]] static bool Fresh(const std::optional<Clock::time_point>& a_at, Clock::time_point a_now) { return a_at && a_now - *a_at <= UP_FOR; }

		Clock::time_point                heard{};
		std::optional<Clock::time_point> raised;
		std::optional<Clock::time_point> rising;
		std::optional<bool>              mayFly;  // its runner's last word
		std::optional<bool>              flight;  // ... not made so here yet
		bool                             up = false;
		bool                             judged = false;  // looked at here since it was first said up
		bool                             open = false;    // it was held then, and is to be let go
	};
}
