#pragma once

#include <cstdint>
#include <string>

// Whether the engine saves now, and why not (the dev command `cansave`, src/game/SaveCheck.cpp). The console's SaveGame
// (+375120) calls the save itself (BGSSaveLoadManager::Save, +6227F0, ID 35727; SE +586DE0, 34818), which first asks the
// engine's own "can save now" (+6231F0, ID 35734; SE +587960, 34824) and, when it says no, only shows "You cannot save
// right now." and returns: SKSE's save message never comes, no co-save is written, and the console still ran. That check
// refuses while (in its order):
//   - the player is dying or dead (its life state, actorState1 bits 21-24, 1 or 2);
//   - the player's no-saving flag is set (GameStateData::byCharGenFlag kDisableSaving: a quest's Game.SetInChargen);
//   - VATS (a kill cam) is on (VATS::mode, +0x20, not kNone);
//   - the player is getting on or off a mount (boolFlags kGettingOnOffMount);
//   - the player is in a paired animation (a kill move: the engine's registry of paired actors, its ask +5503F0, ID
//     32808; SE +4ED8E0, 32054, on the registry at ID 401100; SE 514960);
//   - the camera is the animated one, or the furniture one is current or on its stack (+8F9500), or the transition one;
//   - and one more the engine keeps to itself (two counters of a queue at +0x120 and +0x16C unequal: work still queued).
// No game here: tests/SaveCheckTests.cpp.
namespace SaveCheckRules
{
	// ACTOR_LIFE_STATE: kDying 1, kDead 2 (+6231F0's ((state - 1) & ~1) == 0).
	[[nodiscard]] constexpr bool RefusesLife(std::uint32_t a_lifeState)
	{
		return a_lifeState == 1 || a_lifeState == 2;
	}

	struct State
	{
		bool engineCan = true;           // the engine's own verdict
		std::uint32_t lifeState = 0;     // the player's
		bool savingDisabled = false;     // byCharGenFlag kDisableSaving
		bool vats = false;
		bool mounting = false;           // kGettingOnOffMount
		bool paired = false;             // in the engine's registry of paired actors
		bool animatedCamera = false;
		bool furnitureCamera = false;    // current or on the camera's stack
		bool transitionCamera = false;
	};

	// The reasons read, comma-separated; "none" when it may save. When the engine refuses and none of those read is the
	// reason, "queued" (its last check, work still queued) or something not read here.
	[[nodiscard]] inline std::string Why(const State& a_state)
	{
		std::string out;
		const auto add = [&](bool a_on, const char* a_word) {
			if (a_on) {
				out += out.empty() ? "" : ",";
				out += a_word;
			}
		};
		add(RefusesLife(a_state.lifeState), "dying");
		add(a_state.savingDisabled, "savingDisabled");
		add(a_state.vats, "vats");
		add(a_state.mounting, "mounting");
		add(a_state.paired, "paired");
		add(a_state.animatedCamera, "animatedCamera");
		add(a_state.furnitureCamera, "furnitureCamera");
		add(a_state.transitionCamera, "transitionCamera");
		if (out.empty() && !a_state.engineCan) {
			out = "queued";
		}
		return out.empty() ? std::string{ "none" } : out;
	}

	// The dev reply: "can=1 why=none", or "can=0 why=<reasons>". The engine's verdict is the one: a reason read while the
	// engine says yes is still told (can=1 why=mounting), a read gone stale.
	[[nodiscard]] inline std::string Reply(const State& a_state)
	{
		return std::string{ a_state.engineCan ? "can=1" : "can=0" } + " why=" + Why(a_state);
	}
}
