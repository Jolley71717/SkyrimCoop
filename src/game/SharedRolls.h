#pragma once

#include "Protocol.h"
#include "game/RollRules.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// The same enemies for everyone in a session (docs/DESIGN.md, "Shared enemy rolls"): a levelled NPC of a plugin is
// rolled by the game's own list code with the session's dice, at the session's level, so every game gives it the same
// record, whoever loads its cell first and whatever level its player is; and what a session rolled above our own player's
// level is put back after it.
//
// How the engine rolls one (1.7.104; the ids of both lines are in SharedRolls.cpp): the resolver +1DCBA0 asks the list
// for a reference (+1E9530), which reads the level (+300B90: the encounter zone's, or the player's) and rolls (+1E90F0,
// +1E8D20) with the game's dice (+CE44E0); the first NPC of the answer becomes the reference's template, kept in the save
// (ExtraLeveledCreature). It runs on loader threads and before the reference has 3D. Hooked: that one call of the list, the
// level it reads, its dice, and the level of an NPC whose record says "the player's level times this" (+1DD3B0).
// How the sister project does it: its RollHook.cpp picks from the lists with code of its own and writes the result over
// the engine's; Fallout's resolver fills 13 slots, Skyrim's one, so here the engine's own code does the picking.
//
// An NPC a save already holds is said to the session, and turned into the session's where that is another as its
// cell comes in, never while it is drawn, with bTurnEnemies on (off until tested in a game).
// Not covered: NPCs made as the game runs (no two games name them alike; MadeRules.h), what they carry, and containers: each game's own as before.
namespace SharedRolls
{
	// Once, when the game's data is loaded, before any world. False: levelled NPCs stay this game's own (the log says why).
	bool Install();

	// The session (main thread). Busy: this game is in one or on its way into one; nothing is put back meanwhile.
	void Busy(bool a_busy);
	void Started(std::uint32_t a_ourId, std::uint32_t a_hostId, std::uint64_t a_sessionId);
	void Clear();
	void Level(const Protocol::SessionLevelIs& a_msg);
	void Zones(const Protocol::ZoneLevels& a_msg);
	void Rolls(const Protocol::Rolls& a_msg);
	using Send = std::function<void(std::vector<std::uint8_t>)>;
	void Frame(const Send& a_send);

	// Which life of a levelled NPC (RollRules::Book, "which life"; main thread). TakeBegun: those that came back with their cell, here
	// or in a friend's game, since it was last asked. AliveHere: it is seen alive here; the life it is in. LifeHere: of what stands
	// or lies here. Back: the session has it alive in a life after a death.
	[[nodiscard]] std::vector<RollRules::Book::Begun> TakeBegun();
	std::uint32_t                                     AliveHere(std::uint32_t a_ref);
	[[nodiscard]] std::uint32_t                       LifeHere(std::uint32_t a_ref, bool a_dead);
	[[nodiscard]] std::uint32_t                       SessionLife(std::uint32_t a_ref);
	[[nodiscard]] bool                                Back(std::uint32_t a_ref);

	// The session has a levelled NPC dead of that life since a_hoursAgo (a_ours: this game said it), or alive again by a raise:
	// what its next life waits for (RollRules::Book, "how long it has been dead"; main thread).
	void Died(std::uint32_t a_ref, std::uint32_t a_life, std::uint32_t a_hoursAgo, bool a_ours);
	void Lives(std::uint32_t a_ref);

	// Once a frame, in a session or not (main thread): where our player is, and who on the list has come to follow it.
	void Tend();

	// Loads and new games (main thread): a load's own rolls are the game's.
	void BeforeLoad();
	void AfterLoad();

	inline constexpr std::uint32_t COSAVE_HARDER = 0x4C524B53;  // "SKRL"
	inline constexpr std::uint32_t COSAVE_GIFTS = 0x56474B53;   // "SKGV": who our player gave to or took from
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void ReadGiftsCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// The developer channel's `rolls`: a line of key=value; `rolls list`: the levelled NPCs of our player's cell; `rolls ref
	// <id>`: what that NPC is here.
	std::string Command(std::string_view a_args);
}
