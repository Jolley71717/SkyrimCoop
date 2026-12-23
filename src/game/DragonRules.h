#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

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

	// What our game's day becomes for a friend's a_left days; none: ours is as late already. Never brought nearer: a wait of
	// our own is our game's to end.
	[[nodiscard]] inline std::optional<float> PutOff(float a_next, float a_today, float a_left)
	{
		return a_today + a_left > a_next + SLACK ? std::optional{ a_today + a_left } : std::nullopt;
	}

	// A friend's word a while on: what is left of it. For a game that loads a save from before it.
	[[nodiscard]] inline float Aged(float a_left, Clock::duration a_age, float a_timeScale)
	{
		return (std::max)(0.0f, a_left - std::chrono::duration<float>(a_age).count() * (std::max)(0.0f, a_timeScale) / 86400.0f);
	}

	// The session's last word on the wait, put to our game again for a while: as a session is joined its clock is still to be
	// lined up (days may go by at once), and a save loaded in it may be from before the attack. Not for good: a sleep passes
	// days too, and is no reason to put the dragon off.
	inline constexpr auto SETTLES_FOR = 60s;

	class Word
	{
	public:
		void Set(float a_days, Clock::time_point a_now)
		{
			days = a_days;
			at = since = a_now;
		}
		void Loaded(Clock::time_point a_now) { since = a_now; }
		void Forget() { days = 0.0f; }
		// What our game's day becomes for it; none: nothing to do.
		[[nodiscard]] std::optional<float> Due(float a_next, float a_today, float a_timeScale, Clock::time_point a_now) const
		{
			if (days <= 0.0f || a_now - since > SETTLES_FOR) {
				return std::nullopt;
			}
			const float left = Aged(days, a_now - at, a_timeScale);
			return left > SLACK ? PutOff(a_next, a_today, left) : std::nullopt;
		}

	private:
		float             days = 0.0f;
		Clock::time_point at{};
		Clock::time_point since{};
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
	// The mound's own script is given this long to let it go (its explosions and the skin take 11 s), then we do.
	inline constexpr auto RISING = 15s;

	enum class Wake
	{
		kNothing,
		kRise,   // by its mound's script, which shows it break out
		kLetGo,  // by the engine's own calls
	};

	struct Up
	{
		Clock::time_point                heard{};
		bool                             mayFly = true;  // its runner's game lets it fly
		std::optional<Clock::time_point> rising;

		// a_mound: a mound here holds this dragon, its script waiting.
		[[nodiscard]] Wake Next(const Held& a_held, bool a_mound, Clock::time_point a_now)
		{
			if (!a_held.Any()) {
				rising.reset();
				return Wake::kNothing;
			}
			if (rising) {
				return a_now - *rising < RISING ? Wake::kNothing : Wake::kLetGo;
			}
			if (a_mound) {
				rising = a_now;
				return Wake::kRise;
			}
			return Wake::kLetGo;
		}

		[[nodiscard]] bool Over(Clock::time_point a_now) const { return !rising && a_now - heard > UP_FOR; }
	};
}
