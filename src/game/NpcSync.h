#pragma once

#include "Protocol.h"

#include <functional>
#include <optional>
#include <set>
#include <utility>
#include <vector>

// The NPCs of the session (docs/DESIGN.md, "NPCs"): each NPC near a player is run by one game, its AI included, and the
// others show a copy of it moved by that game's word.
//
// This game asks the server for the NPCs it has loaded (NpcRules::Decide: the nearest player's game first, a fight or
// a follower takes one over, the runner lets go of the ones its player left behind) and hears who runs each. Of the
// ones it runs it sends where each is and how it moves, 20 or 10 times a second (kNpcStates), the events its graph
// takes (kNpcActions: an attack, a block, a dragon's take-off) and what it wears and holds (kNpcGear). Every kind of
// actor is one: people, creatures, dragons, horses, followers, and what our player or an NPC this game runs summons (a
// spawn: a reference this game made as it ran, which the others place a copy of from its base).
//
// A copy of an NPC another game runs is that NPC in this game (a spawn's copy: one this game placed). While its
// runner's states are recent and in this player's space, its AI never runs: the actor update hook (RemotePlayers.cpp)
// places it where its runner has it a short delay ago (StateBuffer), its graph's Speed and Direction are its runner's
// (the stand-ins' leg channels, GaitDrive), its walk's events come from Gait as a stand-in's do, and the runner's other
// graph events are played at the same point of its walk (NpcRules::ActionQueue). Otherwise it is left to its own AI.
//
// Health and deaths (docs/DESIGN.md, "NPC health and deaths"): the runner's game is the truth of both. Our player's hit
// on a copy goes to the runner as a numbered request (kNpcHits) and ends in one answer (kNpcHitAnswers); the copy shows
// the runner's word (kNpcHealths) less our hits not answered yet, and anything else that changed it is set back
// (CopyHealth.h). The runner says each death once (kNpcDeaths); every copy dies with it, and an NPC the session has dead
// is killed as it loads in any game but the host's (whose save is the truth of its own dead).
//
// Main thread, except UpdateCopy (the actor update hook, on the game's job threads), the graph event hook and the hit event
// sink (whatever thread sends the event).
namespace NpcSync
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// At kDataLoaded, after RemotePlayers::Install: the hook that hears the graph events of the NPCs this game runs, and
	// the hit events that tell a fight. False when the hook could not go in (copies then show no actions).
	bool Install();

	// Welcomed into a session as a_ourId; a_hostId is the host's player (0: none in).
	void Started(std::uint32_t a_ourId, std::uint32_t a_hostId);
	// Once a tick in a session after the welcome: claims, states, actions and gear out; copies placed, moved and
	// dressed. a_send sends a packet (reliable or not) the way every packet goes (in the session's numbering of forms).
	void Frame(const SendFn& a_send);
	// The session ended: nothing is run or copied any more; copies of spawns go.
	void Clear();
	// Each frame while no session goes on: our own NPCs a friend's session had moved go back (PlaceRules::Homes), each once it is
	// in memory, its cell is settled and nothing holds it. Who is still owed is in the co-save.
	void TendHomes();
	// Our NPCs whose day stands still (PlaceRules::Word::Rests) are awake while a save is written: BeforeSave does it, and
	// SaveCall before it, should SKSE not tell of one. LetRest(false), as at first: none ever rests.
	void WakeForSave();
	void LetRest(bool a_may);
	// A quest's stage was made here (any thread): its script may move an NPC (PlaceRules::Word::StoryMoved).
	void NoteStage();
	inline constexpr std::uint32_t COSAVE_HOMES = 0x4D484B53;  // "SKHM"; its layout and version: PlaceRules.h
	// ... and those whose day we stopped, and still owe its going on: a record of its own, written and read beside it.
	inline constexpr std::uint32_t COSAVE_STOPS = 0x534E4B53;  // "SKNS"; its layout and version: PlaceRules.h
	void ReadStops(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	void Owners(const Protocol::NpcOwners& a_msg);
	void States(const Protocol::NpcStates& a_msg);
	void Actions(const Protocol::NpcActions& a_msg);
	void Gear(const Protocol::NpcGear& a_msg);
	// Health and deaths (docs/DESIGN.md, "NPC health and deaths"): a friend's hits on NPCs this game runs, the answers
	// to ours on copies, the runners' word of their NPCs' health, and their deaths.
	void Hits(const Protocol::NpcHits& a_msg);
	// Main thread: a friend's effect (their poison, enchantment, burn) took hold on an NPC we run (src/game/Effects.h): it
	// counts as theirs at its death as a hit of theirs does (KILLER_HOLD), so a burn that kills names them its killer.
	void FriendsEffect(const Protocol::NpcKey& a_key, std::uint32_t a_player);
	void HitAnswers(const Protocol::NpcHitAnswers& a_msg);
	void Healths(const Protocol::NpcHealths& a_msg);
	void Deaths(const Protocol::NpcDeaths& a_msg);
	// Levelled NPCs whose cell brought them back, here or in a friend's game (SharedRolls::TakeBegun): their death is over, and
	// what was kept of the old one is not the next one's. A body here whose cell has not come back stays as it lies.
	void NextLives();
	// Raised dead (docs/DESIGN.md, "Raised dead"): a body a friend's spell has up again, its health, that it fell; or what the
	// server says of one of ours.
	void Raised(const Protocol::NpcUp& a_msg);
	// Run-time NPCs (docs/DESIGN.md, "Run-time NPCs"): what made the NPCs a friend's game made as it ran (kept, so a
	// copy of one is kept as ours when its maker lets go of it here), and the server's answers to ours: shared as our
	// spawn, the twin of a friend's (ours shows theirs), or no room yet.
	void Mades(const Protocol::NpcMades& a_msg);
	void MadeAnswers(const Protocol::NpcMadeAnswers& a_msg);

	// From the Character update hook, for an actor that is no stand-in: true when it is a copy this game moves now (its
	// AI is not run); false: the game's own update runs.
	bool UpdateCopy(RE::Actor* a_actor, float a_delta);

	// A load or a new game takes the world: every NPC we ran is let go of (the next frame claims what the new world
	// has), and no actor of the old one is held.
	void ForgetWorld();
	// Before a save (SKSE's kSaveGame, before RemotePlayers::BeforeSave): copies of spawns go out of the world (the save
	// guard names them in the co-save).
	void BeforeSave();

	// Developer channel: `npcs` (counts), `npcs list` (each NPC: who runs it, its kind, where it is and where its copy
	// is), `npcs <form id>` (one NPC), `npcs spells [<form id>]` (the spells and voices of copies and of the NPCs this
	// game runs: SpellRules.h), and for the rig `npcs spells find <aimed|self|summon|power>`, `npcs spells arm <local id>
	// <right|left|voice> <spell id | 0>` (an NPC this game runs given a spell, the set-up of the step `npcspells`),
	// `npcs spells knows <local id> <spell id>` (whether an actor knows it: the step takes back only what it taught),
	// `npcs spells refuse <on|off>`, `npcs made` (the NPCs this game made as it ran and the friends' it heard of: what
	// made each, shared, twin or kept from a friend) and `npcs made quests [<from>]` (quests that create an NPC at an
	// alias, for the rig's step `made`).
	// `npcs deaths <form id>`: how often the engine told the scripts of its death (OnDeath) since that was last asked.
	[[nodiscard]] std::string Describe(std::string_view a_args);
	// Developer channel `swim` (the copies' part, after ours and the stand-ins': Water::Command): how many copies' runners
	// have them swimming and under water, how many are shown swimming, the swim events their graphs took and turned
	// away and the changes given up, how often the water moved one off its height; then each copy whose runner has it
	// swimming, and each copy of a race that does not walk (a fish), at most MAX_SWIM_LISTED: its base, whether its race
	// walks, what it is shown doing, what the engine says (its swimming flag, its character controller's state), its own
	// swim events and refloats, the engine's last move of it off its depth, and its height against its runner's.
	[[nodiscard]] std::string Swim();
	// For riding (src/game/Riding.h), main thread: the actor that shows an NPC here (its copy, or the NPC itself when this
	// game has it loaded; none: neither), the NPC an actor shows (none: no NPC this game shares or copies), who runs an
	// NPC as the server said (0: nobody), and the NPCs this game runs with their actors.
	[[nodiscard]] RE::NiPointer<RE::Actor>                                         ActorOf(const Protocol::NpcKey& a_key);
	// A copy that left with its cell and is back in the world: true when it shows its friend's spawn again (CopyBack::WhatThen).
	// False: the caller sends it out (main thread).
	[[nodiscard]] bool TakeUp(RE::Actor* a_actor);
	// Our copies of friends' spawns that lie dead here (main thread).
	[[nodiscard]] std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> SpawnBodies();
	// Whether a_actor, made as the game ran, is in a save of ours: BeforeSave leaves it there (main thread; LootRules::Waiting::StaysInSave).
	[[nodiscard]] bool                                                             StaysInSave(const RE::Actor* a_actor);
	[[nodiscard]] std::optional<Protocol::NpcKey>                                  KeyOf(RE::Actor* a_actor);
	// A friend's horse lent to our player (Horses), main thread. Borrow: the copy of a_key we placed is run and said by this game from now,
	// as a mount of ours made as the game ran; its form id (0: no copy of it stands here). EndBorrowed: it goes, our player off it first.
	[[nodiscard]] std::uint32_t                                                    Borrow(const Protocol::NpcKey& a_key);
	[[nodiscard]] RE::NiPointer<RE::Actor>                                         Borrowed();
	void                                                                           EndBorrowed();
	[[nodiscard]] std::uint32_t                                                    RunnerOf(const Protocol::NpcKey& a_key);
	// It stands in our world, in a place that is there now: not in a room our player left, which the engine keeps for a while with
	// all in it. Main thread.
	[[nodiscard]] bool DrawnHere(RE::Actor* a_actor);
	// One we run is not let go of while it is out of our world (Changes.h). Main thread.
	void Hold(const Protocol::NpcKey& a_key, bool a_on);
	// The cast of the scenes our game leads, all of them (Scenes): not let go of for our player's distance from them. Main thread.
	void HoldCast(std::set<Protocol::NpcKey> a_cast);
	// One another game runs stands where it is, its AI still, until told otherwise: it is something else in that game, which
	// sends no states of it (Changes). Main thread.
	void Stand(const Protocol::NpcKey& a_key, bool a_on);
	// Whether the session has it dead as a player's follower (Protocol::kDeathFollower), by reference.
	[[nodiscard]] bool                                                             DiedFollower(std::uint32_t a_id);
	[[nodiscard]] std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> RunActors();
	// Every actor that shows a shared NPC here, whoever runs it: the NPC itself, or a friend's spawn's copy. Main thread.
	[[nodiscard]] std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> ShownActors();
	// The copies this game moves by their runners' states now, with their actors (knockdowns: src/game/Knocks.h). Main
	// thread.
	[[nodiscard]] std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> CopyActors();
	// For the effect hook (RemotePlayersMagic.cpp; any thread, no lock): whether an effect of a_caster's is refused because
	// a_caster is a copy of an NPC another game runs and the effect makes or moves something here (SpellRules::
	// JudgeCopyMagic); counted by kind when it is.
	[[nodiscard]] bool                                                             RefusesCopyMagic(const RE::Actor* a_caster, std::int32_t a_archetype);
	// Whether this game really runs a_actor: alone, any; in a session, one it has been given, not one nobody runs. Main thread.
	[[nodiscard]] bool RunsHere(RE::Actor* a_actor);
	// For the effect hook (any thread, no lock): whether a_actor is a copy of an NPC another game runs (src/game/Effects.h:
	// our player's magic on it is dealt in its runner's game).
	[[nodiscard]] bool                                                             OthersCopy(const RE::Actor* a_actor);
	// For the movement step's hook (job threads): whether a_actor is a copy that follows its runner and nothing else moves:
	// no furniture, saddle, pair or knock.
	[[nodiscard]] bool                                                             Adrift(RE::Actor* a_actor);
	// For the choice of a kill move (Pairs; any thread, no lock): whether a_actor shows a body a spell in another game has up,
	// from the moment it stands here.
	[[nodiscard]] bool                                                             RaisedElsewhere(const RE::Actor* a_actor);
	// For the melee hit hook (PlayerHits; any thread): whether our player struck a_id in the last NpcRules::FIGHT_HOLD
	// (its blows on our player do not count).
	[[nodiscard]] bool                                                             StruckByUs(RE::FormID a_id);
	// For bodies (src/game/Bodies.h), main thread: the NPCs whose deaths this game said since the last call (every one:
	// one it ran as it died, and one that died here while nobody ran it, said once its claim was granted).
	[[nodiscard]] std::vector<Protocol::NpcKey>                                    TakeDeathsSaid();
	// A quest stage's fragment asks the script engine to raise a_id, now (Keeps; any thread). a_friends: a friend's stage,
	// whose word was heard at a_heard (none: now).
	void                                                                           StageRaised(RE::FormID a_id, RE::FormID a_quest, bool a_friends, std::chrono::steady_clock::time_point a_heard);
	// Whether the session has an NPC dead: its runner's word, until one that lives again is said (a raise, or its next life).
	[[nodiscard]] bool                                                             DeadInSession(const Protocol::NpcKey& a_key);
	// For projectiles (src/game/Shots.h): whether a_actor is a copy this game moves by its runner's states now (any
	// thread: the projectile hook asks), and the moment on this game's clock its runner's a_sentMs was (none: not known).
	[[nodiscard]] bool                                                             Mirrored(const RE::Actor* a_actor);
	[[nodiscard]] std::optional<std::chrono::steady_clock::time_point>             SenderTime(const Protocol::NpcKey& a_key, std::uint32_t a_sentMs);
	// When the newest state its runner sent of an NPC was sampled, on this game's clock (none: none held). A runner sends
	// none of a body, so it was alive there then (knockdowns: src/game/Knocks.h).
	[[nodiscard]] std::optional<std::chrono::steady_clock::time_point>             NewestStateAt(const Protocol::NpcKey& a_key);
}
