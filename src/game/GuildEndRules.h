#pragma once

#include "game/QuestMendRules.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

// The end of the Thieves Guild's story (TG08A, TG08B) in a game that hears of its stages alone (docs/DESIGN.md, "The end of the
// Thieves Guild"): the flooded hall that does not open, the armour of a stone used too late, the two walks that are counted
// only where they end, and the gate that opens only where Karliah pulls its bar. No game here: tests/GuildEndTests.cpp.
namespace GuildEndRules
{
	using QuestMendRules::Own;
	using QuestMendRules::Shape;

	inline constexpr std::string_view OATH = "TG08A";    // "Trinity Restored"
	inline constexpr std::string_view BLIND = "TG08B";   // "Blindsighted"

	// Every look is one a second of play.

	// ---- the flooded hall (Irkngthand04) ----
	//
	// Whoever drops into the hall gets out by water alone: it rises from Mercer's death on, and as it stands high enough a script takes
	// the rocks off the way out, but only while the quest is at 50 and no further. In a game that hears of the stages
	// both can fail: the water is moved once, and not at all while the hall is not loaded; and the friend who is out (60) ends
	// the stage the rocks wait for. Both are then made here as that script makes them. Nobody is moved.
	inline constexpr std::uint32_t                HALL = 0x000466CB;
	inline constexpr std::uint32_t                WATER = 0x00052BCE;      // the water's plane
	inline constexpr std::uint32_t                WATER_TOP = 0x00052BD1;  // how high it rises
	inline constexpr std::uint32_t                WATER_OUT = 0x000FDBBC;  // ... and how high it must stand for the rocks
	inline constexpr std::uint32_t                ROCKS = 0x00000EB1;      // what stops a swimmer; the others follow it
	inline constexpr std::uint32_t                ROCKS_FALL = 0x000C2277;
	inline constexpr std::uint32_t                SUNLIGHT = 0x000C225D;
	inline constexpr std::uint32_t                NPC_BARRIER = 0x000FDBB9;
	inline constexpr std::uint32_t                WAY_OUT = 0x00054254;    // what is put in the cave behind the way out
	inline constexpr std::uint32_t                WATER_MAKER = 0x00052BD2;
	inline constexpr const char*                  WATER_SCRIPT = "TG08RisingWaterScript";
	inline constexpr const char*                  WATER_SPEED = "afSpeed2";
	inline constexpr const char*                  ROCKS_DONE = "ExitRocksFinished";
	inline constexpr std::array<std::uint16_t, 5> FLOODS{ 45, 47, 50, 60, 200 };  // Mercer is dead: any of them done here
	inline constexpr std::array<std::uint16_t, 3> OPENS{ 50, 60, 200 };           // the Key is taken
	inline constexpr Own                          FLOOD{ "the flooded hall", "Skyrim.esm", { WATER, WATER_TOP, WATER_OUT, ROCKS, ROCKS_FALL, WATER_MAKER },
        { Shape{ WATER_SCRIPT, "startWaterRisePhase2", 9, { "TriggerWaterRiseMatch", "WaterRise2" } }, Shape{ WATER_SCRIPT, "CauseEarthquake2", 6, { "getPlayer", "play", "ShakeController", "ShakeCamera", "Activate", "Enable" } } } };

	inline constexpr float         NEAR_TOP = 5.0f;     // the script's own: so near the top it has risen
	inline constexpr float         MOVES = 0.5f;        // in one look; it rises by about 15 a second
	inline constexpr std::uint32_t STANDS_STILL = 12;   // looks. The script itself waits 6 s and a half after Mercer's death
	inline constexpr std::uint32_t STILL_SHUT = 5;      // ... it looks at the water every third of a second

	struct Flood
	{
		bool  here = false;   // our player is in the hall, and it is loaded
		bool  due = false;    // FLOODS
		bool  taken = false;  // OPENS
		bool  shut = false;   // the rocks are there
		float at = 0.0f;      // the water
		float out = 0.0f;
		float top = 0.0f;
	};

	enum class Does
	{
		kNothing,
		kRaise,  // the water, to the top
		kOpen,   // the rocks
	};

	class FloodWatch
	{
	public:
		[[nodiscard]] constexpr Does Look(const Flood& a_flood)
		{
			if (!a_flood.here || !a_flood.due) {
				*this = {};
				return Does::kNothing;
			}
			const float moved = last ? a_flood.at - *last : 0.0f;
			const bool stands = still.Look(last && moved < MOVES && moved > -MOVES, STANDS_STILL);
			last = a_flood.at;
			if (shut.Look(a_flood.taken && a_flood.shut && a_flood.at >= a_flood.out, STILL_SHUT)) {
				shut.Clear();
				return Does::kOpen;
			}
			if (stands && a_flood.at < a_flood.top - NEAR_TOP) {
				still.Clear();
				return Does::kRaise;
			}
			return Does::kNothing;
		}

	private:
		std::optional<float> last;
		LookRules::InARow    still;
		LookRules::InARow    shut;
	};

	// ---- the armour of the Nightingales ----
	//
	// The stone gives its four pieces once, and only while the quest is at 40 to 44: whoever hears of 45 first gets nothing from
	// it any more. That the stone gave them is kept in the quest's own script, which stays in the save after the quest too. So one it
	// never gave them to is told from one who sold, stored or lost them, and has them once, also as a late joiner.
	inline constexpr const char*                   OATH_SCRIPT = "TG08AQuestScript";
	inline constexpr const char*                   STONE_DONE = "pTG08AStoneDone";
	inline constexpr std::array<std::uint16_t, 8>  STONE_SHUT{ 45, 47, 50, 52, 55, 57, 60, 200 };  // any of them done here
	struct Piece
	{
		std::uint32_t alias;  // the quest's own piece, while it runs
		std::uint32_t base;
	};
	inline constexpr std::array<Piece, 4> PIECES{ Piece{ 7, 0x000FCC0B }, Piece{ 5, 0x000FCC16 }, Piece{ 6, 0x000FCC14 }, Piece{ 4, 0x000FCC15 } };
	inline constexpr Own                  STONE{ "the stone with the Nightingales' armour", "Skyrim.esm", { 0x00057F99, 0x000FCC0B, 0x000FCC16, 0x000FCC14, 0x000FCC15 },
        { Shape{ "TG08AArmorStoneScript", "OnActivate", 17, { "GetPlayer", "GetStage", "GetRef", "AddItem", "SetObjectiveCompleted", "SetObjectiveDisplayed" } } } };

	inline constexpr std::uint32_t SETTLES = 5;  // looks: the stone's own run, begun just before 45, may not be over

	class StoneWatch
	{
	public:
		// a_done: what the script says; none: it can't be asked. a_free: in no menu, talk or fight.
		[[nodiscard]] constexpr bool Gives(bool a_past, std::optional<bool> a_done, bool a_free)
		{
			return looks.Look(a_past && a_done && !*a_done && a_free, SETTLES);
		}

	private:
		LookRules::InARow looks;
	};

	// ---- the walks of Karliah and Brynjolf ----
	//
	// Three times the quest waits until both have walked to their places. Each walk's end is counted by a package's fragment, in every game
	// in which that package ends. A friend's copy that its runner has right on the marker ends it here too (seen), but one held 110 or
	// more beside it does not, and then the count stops short. So whoever sees both stand at their places counts both, whoever
	// runs them: nobody has to be handed over, and a player who leaves takes nothing along.
	// Not covered: a copy on its marker can end the same walk twice, seconds apart (seen once, at 40), and each end is counted.
	struct Walk
	{
		std::uint16_t    at;        // the quest's stage they walk at
		const char*      counts;    // the script's number
		std::uint32_t    karliah;   // the marker each walks to
		std::uint32_t    brynjolf;
		const char*      calls = nullptr;  // the script's own function that counts one and sets the stage; none: the number is read by a box
	};
	inline constexpr std::uint32_t KARLIAH = 0;  // aliases
	inline constexpr std::uint32_t BRYNJOLF = 1;
	inline constexpr std::array    WALKS{
        Walk{ .at = 10, .counts = "pTG08AReady", .karliah = 0x000587E2, .brynjolf = 0x000587E3 },
        Walk{ .at = 40, .counts = "pTG08AInPlace", .karliah = 0x0005A140, .brynjolf = 0x0005A0DA, .calls = "TG08ASuitUp" },
        Walk{ .at = 52, .counts = "pTG08ANPCCircle", .karliah = 0x000FA719, .brynjolf = 0x00039E4C },
	};
	inline constexpr Own OATH_OWN{ "the walks to the Nightingales' oath", "Skyrim.esm", { 0x00057F99 },
        { Shape{ OATH_SCRIPT, "TG08ASuitUp", 2, { "GetStageDone", "setstage" } } } };

	inline constexpr float         AT_PLACE = 160.0f;  // a walk ends at its marker; somebody may have been in the way
	inline constexpr std::uint32_t STOOD = 4;          // looks: the end of a walk here is counted by then
	inline constexpr std::uint32_t NONE_HERE = 30;     // looks, for a walk whose function sets the stage: a friend's game with a walk ended in it goes on long before

	// The packages whose end counts a walk, for the log: which walk ended here, and whether by an NPC of ours or by a friend's copy.
	inline constexpr std::array<std::uint32_t, 7> WALK_PACKAGES{ 0x000BA043, 0x000BA044, 0x0005A147, 0x0005A143, 0x00058EEA, 0x000FA71A, 0x00058EEC };

	[[nodiscard]] constexpr const Walk* WalkAt(std::uint16_t a_stage)
	{
		for (const auto& walk : WALKS) {
			if (walk.at == a_stage) {
				return &walk;
			}
		}
		return nullptr;
	}

	class WalkWatch
	{
	public:
		// a_there: both stand at their places. a_counted: what this game has; none: the script can't be asked.
		// A walk whose function sets the stage: with none counted here the other games have both, and one of them goes on. But the
		// friends whose games counted them may have left before. Nobody goes on then, so after a long stand they are counted here too,
		// one at a time; the function itself does nothing once the stage is done.
		[[nodiscard]] constexpr bool Counts(const Walk* a_walk, bool a_there, std::optional<std::int32_t> a_counted)
		{
			const bool stand = a_walk && a_walk == walk && a_there && a_counted && *a_counted < 2;
			walk = a_walk;
			if (!looks.Look(stand, stand && a_walk->calls && *a_counted < 1 ? NONE_HERE : STOOD)) {
				return false;
			}
			looks.Clear();
			return true;
		}

	private:
		const Walk*       walk = nullptr;
		LookRules::InARow looks;
	};

	// ---- the gate on the way to the oath ----
	//
	// Karliah opens it on her walk, by a bar that answers nobody else, and then sets 52. The bar is pulled in the game that runs her
	// alone, and the gate's state is its script's own, so in every other game it stayed shut, before our player and before a Brynjolf run
	// there. The gate's script is asked to open: that call never shuts one.
	inline constexpr std::uint32_t                OATH_HALL = 0x00039850;
	inline constexpr std::uint32_t                GATE = 0x000C698A;
	inline constexpr std::uint16_t                GATE_OPENS = 52;
	inline constexpr const char*                  GATE_SCRIPT = "default2StateActivator";
	inline constexpr const char*                  GATE_OPEN = "isOpen";
	inline constexpr const char*                  GATE_CALL = "SetOpen";
	inline constexpr Own                          GATE_OWN{ "the gate to the Nightingales' oath", "Skyrim.esm", { GATE, 0x000C6996, 0x000DCAE5 },
        { Shape{ "TG08ACustomPullBarScript", "onActivate", 4, { "setStage", "Activate", "GetPlayer", "Show" } } } };
	inline constexpr std::uint32_t                GATE_SHUT = 8;  // looks: it takes a few seconds to rise

	class GateWatch
	{
	public:
		// a_due: 52 is done and the quest runs. a_here: our player is in that hall. a_open: what the gate's script says; none: it can't be asked.
		[[nodiscard]] constexpr bool Opens(bool a_due, bool a_here, std::optional<bool> a_open)
		{
			if (!looks.Look(a_due && a_here && a_open && !*a_open, GATE_SHUT)) {
				return false;
			}
			looks.Clear();
			return true;
		}

	private:
		LookRules::InARow looks;
	};

	// ---- the shakes of the hall ----
	//
	// The fight with Mercer shakes the ground at random, and the water again: by scripts that run in every game, at whoever plays there,
	// however far away. Neither the pad, the view nor the sound is touched for a player who is not in the hall.
	inline constexpr std::uint32_t FIGHT_MAKER = 0x000FCEE0;
	inline constexpr std::uint32_t QUAKE_SOUND = 0x001038C3;

	[[nodiscard]] constexpr bool Shakes(std::uint32_t a_by, std::uint32_t a_cell) { return (a_by != FIGHT_MAKER && a_by != WATER_MAKER) || a_cell == HALL; }
}
