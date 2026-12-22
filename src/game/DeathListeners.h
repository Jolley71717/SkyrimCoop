#pragma once

#include <string>
#include <vector>

// The quests that listen for an NPC's death and may not listen yet, for an NPC the session has dead that this game loads
// alive (NpcRules::WaitsForQuest; docs/DESIGN.md, "NPC health and deaths").
//
// The engine sends OnDeath and OnDying once, as the actor dies (+9DBF40), to the scripts bound to the actor and, through
// its ExtraAliasInstanceArray, to those of the quest aliases that hold it then (+9E3580). A quest that the loading of a
// place starts (an NPC's OnLoad) fills its aliases a moment later: an NPC killed before that is dead to the quest with no
// one told, and a quest that waits for the death waits for ever.
//
// Main thread.
namespace DeathListeners
{
	// A quest's alias that names the NPC itself, by its record (a forced reference, or the unique actor it is), and that a
	// script hearing deaths is bound to. The records' scripts are bound as the game's data loads, before any quest runs.
	struct Listener
	{
		RE::TESQuest*          quest = nullptr;
		const RE::BGSRefAlias* alias = nullptr;
	};

	[[nodiscard]] std::vector<Listener> Of(RE::Actor* a_actor);

	// The first of them that does not hold it yet and still may (NpcRules::HearsOf); none: null.
	[[nodiscard]] RE::TESQuest* Unready(const std::vector<Listener>& a_listeners, RE::Actor* a_actor);

	// "MQ101 (0003372B)", for the log.
	[[nodiscard]] std::string EditorIdOf(RE::TESQuest* a_quest);

	// Kept still until it is killed: its AI off and a ghost, so it neither fights nor is hit. True: it was not yet.
	bool Hold(RE::Actor* a_actor);
	// Let go of: its AI and its ghost state as they were found. True: it was held.
	bool LetGo(RE::FormID a_id);
	// Those not named are let go of (unloaded, raised, or not the session's dead any more).
	void LetGoOthers(const std::vector<RE::FormID>& a_kept);
	// All of them: before a save (neither state goes into it), before a load, and as the session ends.
	void LetGoAll();
}
