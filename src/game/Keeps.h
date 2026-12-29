#pragma once

#include "game/KeepRules.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace RE
{
	class SpellItem;
	class TESForm;
	class TESObjectREFR;
	class TESQuest;
}

// What a friend's stage never takes from our player (docs/DESIGN.md, "Quests"; the rules, free of the game, are
// src/game/KeepRules.h). A stage the session's word makes here runs its fragment in the game's script engine. Every
// function that engine calls, one of the game's or one of a script, is called through the function object's own table
// (+14BA380 calls slot 0x0F, IFunction::Call, and takes the frame off again when that answers kCompleted), so the few
// functions that take from a player are given a table of their own whose Call asks the rules first: which fragment began
// the script on whose behalf the call comes (the stack's first frame), and whether it runs for the session's word. Which
// fragment that is, the game says as it runs it: SkyrimVM's own sink of a stage's event (+9DE4C0) looks up the stage's
// fragment and dispatches it by name on the quest (VirtualMachine::DispatchMethodCall2), at once, on that thread.
//
// The calls come on any thread the script engine runs on; everything here is behind one lock.
namespace Keeps
{
	// At kDataLoaded: the two hooks. False: friends' stages take what they take, as in single player.
	bool Install();

	// What was found when the functions asked about were last looked up (AfterLoad, BeforeStage, BeforeStart), as
	// KeepRules::GuardOf judges it. While it is not whole, no quest another plugin adds is shared here (ModRules::ApartHere).
	[[nodiscard]] KeepRules::Looked Looked();

	// After a load or a new game: the functions asked about, in a script engine that may have made them anew.
	void AfterLoad();

	// Main thread, each frame, in a session or not: the balcony's fight (KeepRules::BALCONY) ended here, and its hall opened, once its
	// story is past it. It looks every two seconds.
	void BalconyFrame();

	// Before a friend's stand-in uses an object here: the same, as what its script takes is asked about too.
	void BeforeUse();

	// Before a stage of the session's word is made here, or a quest started for it. a_past: a stage of a quest the session
	// had finished before our player came to it (KeepRules::PAST_GIFTS). a_near:
	// the player who set it is near ours, so it may take our player along (StageMoves.h). a_now: another player set it in this session,
	// and its word was heard at a_heard; else it is caught up with, done nobody knows when (KeepRules::StageRaises).
	// False: the functions asked about are not whole (Looked), so a mod's quest is not to be touched.
	[[nodiscard]] bool BeforeStage(const RE::TESQuest* a_quest, std::uint16_t a_stage, bool a_past, bool a_near, bool a_now, std::chrono::steady_clock::time_point a_heard);
	[[nodiscard]] bool BeforeStart(const RE::TESQuest* a_quest, bool a_near);

	// Whether a stage of such a quest started this one just now.
	[[nodiscard]] bool StartedByPast(std::uint32_t a_quest);

	// A reward of a quest given to our player by us (QuestRewards): the quest may take it back.
	void Given(std::uint32_t a_quest, std::uint32_t a_item, std::uint32_t a_count);

	// Gives our player a reference as an object's own script does: ObjectReference.Enable, when it is not there yet, and
	// AddItem, through the script engine. False: it took no call. Main thread.
	bool HandOver(RE::TESObjectREFR* a_thing);

	// ... one of a kind (or drawn from a list), and takes a_instead back for it; or only puts a disabled reference in the
	// world, or takes one out. False: it took no call. Main thread.
	bool Hand(RE::TESForm* a_thing, std::uint32_t a_count, RE::TESForm* a_instead);
	bool Enable(RE::TESObjectREFR* a_thing);
	bool Disable(RE::TESObjectREFR* a_thing);
	// Moved straight up or down to that height, at so many units a second, as a script does it (ObjectReference.TranslateTo). It must be loaded.
	bool Rise(RE::TESObjectREFR* a_thing, float a_height, float a_speed);
	// Used by a_by as a script uses it: its own scripts run, nothing else of it.
	bool Activate(RE::TESObjectREFR* a_thing, RE::TESObjectREFR* a_by);
	// A function of a script, with nothing told.
	bool Call(RE::BSTSmartPointer<RE::BSScript::Object>& a_script, const char* a_function);
	bool Call(RE::BSTSmartPointer<RE::BSScript::Object>& a_script, const char* a_function, bool a_value);
	bool EndScene(RE::BGSScene* a_scene);  // Scene.Stop, so too
	bool BeginScene(RE::BGSScene* a_scene);  // Scene.ForceStart
	// For BeastBlood, by the script engine as the story's own scripts do: a race for an actor; all a container holds and an outfit;
	// a global's value. Each true once asked, not once done.
	bool GiveRace(RE::Actor* a_actor, RE::TESRace* a_race);
	bool GiveBack(RE::TESObjectREFR* a_from, RE::Actor* a_to, RE::BGSOutfit* a_outfit);
	bool SetGlobal(RE::TESGlobal* a_global, float a_value);
	// For PutBy, so too: all a container holds but quest items, whoever owns it, to another one or our player.
	bool MoveAll(RE::TESObjectREFR* a_from, RE::TESObjectREFR* a_to);

	// Teaches our player a spell by the script engine's Actor.AddSpell. False: it took no call. Main thread.
	bool AddSpell(RE::SpellItem* a_spell);

	// The co-save: what each quest gave our player (KeepRules::Ledger).
	inline constexpr std::uint32_t COSAVE_KEEPS = 0x504B4B53;  // "SKKP"
	inline constexpr std::uint32_t COSAVE_KEEPS_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// Developer channel: `keeps` (our player's race and dragon souls, and the counts, in one line), `keeps spell <spell>` (whether they hold it), `keeps strip <container>` (a script's RemoveAllItems of all our player
	// carries into it, through the script engine as a quest's or a mod's own).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
