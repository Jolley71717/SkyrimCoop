#pragma once

#include "game/WaterRules.h"

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

// Actors in water, the game's side (docs/DESIGN.md, "Players": "In water"; the rules are src/game/WaterRules.h, what a
// stand-in or a copy is shown doing src/game/Gait.h): whether a swimmer is under water, as our player's state and the
// states of the NPCs we run say it, and the developer channel's `swim`, which the rig reads. Main thread, but Heard.
namespace Water
{
	// A swimming actor with its head under water (the engine's flag, or enough of it under: WaterRules::Under). False for
	// one not swimming.
	[[nodiscard]] bool Under(RE::Actor* a_actor, bool a_swimming);

	// The water's height at a place, as the engine has it there (a river's or a lake's placed water, or the cell's own);
	// none where it has none or can't say (a cell not loaded).
	[[nodiscard]] std::optional<float> HeightAt(const RE::NiPoint3& a_at, RE::TESObjectCELL* a_cell);

	// How far an actor's body rises from its pelvis to its head as its 3D is drawn (WaterRules::BodyRise: about 90
	// standing, near 0 swimming level, below 0 diving), from its third-person skeleton's pelvis and head nodes; none
	// when its 3D or those nodes are not there (a creature's skeleton names them otherwise). What the engine drew, for
	// the rig.
	[[nodiscard]] std::optional<float> BodyRise(RE::Actor* a_actor);

	// The same in whole degrees for a reply; "none" without one, "unseen" while the body is out of view: soon after it was
	// last drawn the engine leaves the bones of one that does not fly as they were last posed (+6B6300, SE +60F3A0 ID
	// 37026, reads the root's "not visible" bit, +F4 bit 20), so a swimmer that dives out of view would still read upright, whatever its graph does.
	[[nodiscard]] std::string BodyRiseText(RE::Actor* a_actor);

	// Whether the water itself holds a ref as in it: each frame a water form's update (+525280, ID 32092) asks every ref
	// whose collision is in its volume (Actor::ProcessInWater, slot 0x9C, +696BC0: the character controller below the
	// water's height) and keeps a count in the ref's loaded data (+0x2A), read by TESObjectREFR::IsInWater (SE +29B260,
	// ID 19414; AE +2F5930, ID 19842). CommonLib's IsInWater only compares heights. A ref not loaded: false.
	[[nodiscard]] bool HeldByWater(RE::TESObjectREFR* a_ref);

	// What one update's swim did for a placed actor (SwimPlaced).
	struct SwimDone
	{
		bool started = false;  // SetSwimming(true) changed the bit: the swim start action asked
		bool stopped = false;  // SetSwimming(false) changed the bit: the swim stop action asked
		bool again = false;    // the action asked once more, one before not performed (WaterRules::SwimTold)
		bool refused = false;  // ... and the action was not performed (the bit is changed all the same)
		bool none = false;     // ... for the game's data has no swim for this creature (WaterRules::SwimAnswer::kNoSwim)
	};

	// The engine's swim for an actor placed where its owner has it, whose own update (Actor::Update, where the engine
	// does this) never runs: a stand-in or an NPC copy. Called in its update, before UpdateNoAI. Decides by the water
	// here (GetSubmergedLevel; WaterRules::SwimFor) and makes Actor::Update's own two writes: SetSwimming (SE +6083F0,
	// ID 36921; AE +6AE890, ID 37946: the actor state's swimming bit, and the swim start or stop action when it changed)
	// and the character controller's wanted state (+0x21C: 5, the swim; 0 or 2 out of it) and fall start (+0x240).
	// a_ownerSwims: its owner's state says it swims (only a way out of the swim below the line, never in).
	// Nothing is done before it has its 3D, an attached cell and an animation graph: Actor::Update does not reach its water
	// step without the first two (+67A7E0), and an action asked with no graph is not performed (+6DFBC0, ID 38949).
	// a_told: what its graph has taken, kept by the caller for this actor.
	SwimDone SwimPlaced(RE::Actor* a_actor, bool a_ownerSwims, WaterRules::SwimTold& a_told);

	// Each tick in a session: our player's swimming and being under water, for `swim` (when each last changed).
	void Sample();

	// An event our player's graph took (PlayerActions' hook, any thread): the last ones are kept for `swim`, which says
	// those heard as our player went into or out of the water or under it.
	void Heard(std::string_view a_event, std::chrono::steady_clock::time_point a_at);

	// Developer channel `swim`: ours (swimming as the actor state, the engine's flags and the character controller have
	// it, under water, how deep, how often each changed, and the graph events heard at each change), then each
	// stand-in's (RemotePlayers::Swim) and the copies' (NpcSync::Swim). `swim find [radius]`: the nearest point to our
	// player where the water is deep enough to swim in (WaterRules::FindSpot), for the rig to walk to.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
