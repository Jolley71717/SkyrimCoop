#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

// Raised dead (docs/DESIGN.md, "Raised dead"): when this game says that a body a spell of its own has up is up and that it
// fell, and what becomes of the copy of one a friend has up. No game here: tests/RaisedTests.cpp.
//
// The engine (SE 1.7.104 +5DA730, ID 34750; 1.5.97 +55B750, 33956): the effect takes a dead actor (life state 2), gives it its
// health back, and its get-up ends in life state 4 (+687C00, 37490; +5E3390, 36491). While it is 4, Actor::IsDead says no. Its
// kill then adds no death items (+6A9E50, 37896, asks for the state before; +603B30, 36872). An actor in it whose 3D is
// loaded anew, not from a save, is set to 2 (+69A5A0, 37652), and the effect, still on it, raises it again.
namespace RaisedRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr std::uint32_t LIFE_ALIVE = 0;
	inline constexpr std::uint32_t LIFE_DEAD = 2;
	inline constexpr std::uint32_t LIFE_RAISED = 4;

	// It lies a moment as it comes through a door or a journey with its caster, its effect on it: not its fall.
	inline constexpr auto LIES_ON_THE_WAY = 8s;
	// A friend's game that has no states of it for this long: it is elsewhere, and what lies here is not to be seen.
	inline constexpr auto GONE_AFTER = 1500ms;

	// One of ours, as this game has it now.
	struct Seen
	{
		bool there = false;    // its reference is still that one, not deleted
		std::uint32_t life = LIFE_DEAD;
		bool has3D = false;
		bool effect = false;   // the spell's effect is still on it
	};

	// A body our player's spell, or one of an NPC we run, has up: from the first look that found it so.
	class Ours
	{
	public:
		// Whether it is over, looked at each frame. a_seen of one up again is up.
		[[nodiscard]] bool Fell(const Seen& a_seen, Clock::time_point a_now)
		{
			if (!a_seen.there) {
				return true;
			}
			if (!a_seen.has3D) {
				awayAt = a_now;
			}
			if (a_seen.life == LIFE_RAISED) {
				return false;
			}
			// Its 3D went and came with a door: raised again there by the effect it still has.
			return !(a_seen.effect && a_seen.life == LIFE_DEAD && awayAt && a_now - *awayAt < LIES_ON_THE_WAY);
		}

	private:
		std::optional<Clock::time_point> awayAt;
	};

	// Whether a body here that died is a death to say: not one that was up by a spell, which died before it was raised.
	[[nodiscard]] constexpr bool SaysDeath(bool a_wasUp, bool a_saidBefore) { return !a_wasUp && !a_saidBefore; }

	// Whether an actor that shows a friend's raised body here is set to life state 4: the one this game raised for it, or a
	// copy placed for it. Never our own that lives: the friend's is dead in their world alone, ours goes on living.
	[[nodiscard]] constexpr bool StandsAsRaised(std::uint32_t a_life, bool a_raisedNow, bool a_placed) { return a_life == LIFE_ALIVE && (a_raisedNow || a_placed); }

	// Whether what shows a friend's raised body has the engine's mark that its death was told (Actor's bool bit 23) as it stands.
	// The engine's reanimate leaves the mark (+5DA730); its resurrect, by which this game raises, takes it off (+678560; SE
	// +5D5290), and a body without it whose 3D is made anew dies once more to every script and quest (+694850, then +6A1170;
	// SE +5FB640: no word where the mark is on). So it has the mark it had; a copy placed for it died in its own game's world.
	[[nodiscard]] constexpr bool DeathTold(bool a_before, bool a_placed) { return a_before || a_placed; }

	// Whether a body here may be raised now: not while our player looks into it. What they take of one that is up is said to
	// nobody (LootRules: it lives), so its raiser's game would keep it too.
	[[nodiscard]] constexpr bool MayRise(bool a_shownInMenu) { return !a_shownInMenu; }

	// Whether an actor here is another game's copy to the hooks, which hold its death and its magic for its runner's word. Not
	// one that is ours whatever that game says (a_keptOurs): no word on it is ever heard, and nothing could kill it.
	[[nodiscard]] constexpr bool OthersCopy(bool a_othersRun, bool a_placed, bool a_keptOurs) { return (a_othersRun || a_placed) && !a_keptOurs; }

	// The body of ours that showed it, its caster gone to another place with it: laid down unseen until it is back or falls.
	[[nodiscard]] constexpr bool LiesUnseen(bool a_placed, bool a_noStates, Clock::duration a_for) { return !a_placed && a_noStates && a_for >= GONE_AFTER; }

	// As it falls: whether this game keeps it dead from then on (it kills what shows it, should that live again). Not one of
	// the load order the session has no death of and that is not dead here either: that one lives in our world.
	[[nodiscard]] constexpr bool StaysDead(bool a_spawn, bool a_sessionDead, bool a_ownDead) { return a_spawn || a_sessionDead || a_ownDead; }
}
