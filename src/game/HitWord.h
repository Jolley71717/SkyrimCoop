#pragma once

#include <cstdint>
#include <string>

// A friend's blow is heard by the scripts of the game that runs the NPC (docs/DESIGN.md; the rules are HitWordRules.h): the
// game's side.
namespace HitWord
{
	// At kDataLoaded: listens for the hits the engine reports.
	void Install();
	void Started();
	// A friend's hit took effect on a_npc, which this game runs. a_attacker: their stand-in here (none: nobody to name, nothing is
	// told). a_flags: Protocol::NpcHitFlags. Main thread.
	void Landed(RE::Actor* a_npc, RE::Actor* a_attacker, std::uint8_t a_flags);
	// A friend's hit is about to kill a_npc, which this game runs: its scripts are told of it now, as the engine tells them of a killing blow.
	// Whether they were: the blow has not Landed as well then, should it leave him alive.
	bool Kills(RE::Actor* a_npc, RE::Actor* a_attacker, std::uint8_t a_flags);
	// Once a tick in a session: the blows the engine did not report are told.
	void Frame();
	// The session ended.
	void Clear();
	// A load or a new game took the world: the blows of the old one are nobody's.
	void ForgetWorld();

	// Developer channel `hitwords`: landed= (friends' blows on NPCs of ours), reported= (stand-ins' the engine told of), told= (by us), waiting=.
	[[nodiscard]] std::string Command();
}
