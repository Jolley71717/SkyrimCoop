#pragma once

#include "Protocol.h"
#include "game/Gait.h"
#include "game/GaitDrive.h"

namespace RE
{
	class Actor;
}

namespace SKSE
{
	class SerializationInterface;
}

// The other players as this game shows them: one stand-in character each, placed and moved by the states their games
// send (docs/DESIGN.md, "The other players").
//
// A stand-in is a plain NPC of the friend's race and sex, wearing the armor they wear, named as they are. Its base is
// one of the game's own character-creation presets (an NPC of the load order), or a copy of it made at run time with
// its friend's face on it (src/game/Face.h); one on a copy has the preset back as its base before any save, so no save
// holds an actor on a form made at run time. The game never runs its AI: the actor update of every Character goes through our hook, which for a stand-in places it
// where its friend is (StateBuffer), turns it, runs the engine's no-AI update and drives its animation graph (Gait; the
// graph's Speed and Direction through the engine's own channels for them, GaitDrive).
//
// A stand-in is never saved (docs/DESIGN.md, "Nothing of the session in a save"): before the game writes a save
// (BeforeSave, from SKSE's kSaveGame) one standing in a cell stays where it is, drawn, kept out of the save by the
// engine's temporary flag until the next frame (ThroughSave.h); one that can't stay (seated, riding, out of a cell) is
// taken out of the world (disabled then, deleted a second later, never both in one frame) and placed again after. The
// co-save lists them all, and after a load any of them, or any other
// placed actor of a preset base, is removed (AfterLoad; that
// sweep only runs when this game has a reason to look, so another mod's preset actors are left alone otherwise).
//
// Main thread only, except the hook.
namespace RemotePlayers
{
	// At kDataLoaded: hooks the Character class's actor update. False when it can't (the reason is in the log).
	bool Install();

	void Joined(std::uint32_t a_playerId, std::string_view a_name);
	// Their name is another now (nothing when they are not in our world).
	void Named(std::uint32_t a_playerId, std::string_view a_name);
	void Left(std::uint32_t a_playerId);

	// A state of a player who has joined, as it came; one of a player who has not is dropped.
	void Moved(std::uint32_t a_playerId, const Protocol::PlayerState& a_state);
	// What a player's character looks like: a stand-in already there is made again for another body (race, sex,
	// weight), or dressed again for other gear (what they wear, hold in each hand, shoot and have in their voice).
	void Looked(std::uint32_t a_playerId, const Protocol::PlayerLooks& a_looks);
	// What a player did (their graph's events: attacks, blocks, casts, shouts, draws), each played on their stand-in at
	// the moment it is drawn at. Those of a player with no stand-in here are counted and dropped.
	void Acted(std::uint32_t a_playerId, const std::vector<Protocol::PlayerAction>& a_actions);
	// A player's face (head parts, sliders, tint layers): their stand-in is placed again on a copy of its preset with it,
	// when it is for that preset's race and sex (src/game/FaceRules.h, Fits).
	void Faced(std::uint32_t a_playerId, const Protocol::PlayerFace& a_face);

	// A part of what looks mods add to a player's character (common/ModLooks.h): kept once it is whole, and put on their
	// stand-in when this game has the mod it is for (src/game/RaceMenu.h).
	void ModLooked(const Protocol::ModLookPart& a_part);

	// Once a tick: places, dresses and takes away stand-ins as the players and this game's world say.
	void Frame();

	// The session ended: every player and stand-in goes.
	void Clear();

	// Once a tick, in a session or not: each stand-in on its way out of the world goes a step further. It is disabled
	// first and deleted only once the game has taken it out (src/game/Retire.h); never both in one frame.
	void TendGraveyard();

	// The game ends: RaceMenu keeps nothing of a stand-in that stood on for its friend's next one (RaceMenu::AtQuit). Main thread.
	void ReplacedLooksGo();

	// Whether a stand-in or copy on its way out is disabled with its disable not run yet (Retire::DisableQueued).
	[[nodiscard]] bool DisableQueued();

	// A save is about to be loaded, or a new game started: the stand-ins go with the world (their players stay, and
	// come back once the new world is there).
	void ForgetStandIns();

	// SKSE's kSaveGame, before the game writes the save: every stand-in is kept out of it, staying in the world when it
	// can (ThroughSave.h), taken out of the world when not.
	void BeforeSave();
	// As the game's call that writes the world into the save returns (SaveCall): the temporary bit comes off what stayed, so no
	// unload in the save's own frame finds it with the bit (ThroughSave.h). The next frame's look stays, for where that call is not hooked.
	void AfterSave();
	// The co-save's record of the stand-ins taken out for this save, and its reading at a load.
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// After a load (kPostLoadGame): any stand-in that came back with the save is removed. The sweep of every placed
	// preset actor runs only when this game placed a stand-in, the co-save named some, or friends are in the session.
	void AfterLoad();

	[[nodiscard]] std::size_t Count();

	// For the copies of other games' NPCs (NpcSync), which go through the same hooks:
	// Whether an actor is one of this game's stand-ins, a figure in our opening, or an actor of ours on its way out of the world.
	[[nodiscard]] bool IsOurs(const RE::Actor* a_actor);
	// Whether a form id is a figure's in our opening, or was one's still on its way out. With no lock, any thread.
	[[nodiscard]] bool IsFigureId(RE::FormID a_id);
	// Whether an actor was made as a stand-in is (made as the game ran, of a preset base), this game's now or one a save
	// kept: what the rig's `shots strays` asks of a projectile's shooter after a load. Main thread.
	[[nodiscard]] bool MadeAsStandIn(const RE::Actor* a_actor);
	// The stand-in that shows a_playerId here (none: not placed), and the player a stand-in shows (0: it is none). Main
	// thread.
	[[nodiscard]] RE::NiPointer<RE::Actor> StandInOf(std::uint32_t a_playerId);
	// Whether a race can be shown: a skin, a skeleton and a graph for that sex in its record.
	[[nodiscard]] bool HasBody(const RE::TESRace* a_race, bool a_female);
	[[nodiscard]] std::uint32_t            PlayerOf(const RE::Actor* a_actor);
	// A friend's name as they last said it (empty: no such friend).
	[[nodiscard]] std::string NameOf(std::uint32_t a_playerId);
	// Whether a player is a vampire, by the race they are shown with (a vampire lord's too). None: not known. Main thread.
	[[nodiscard]] std::optional<bool> Vampire(std::uint32_t a_playerId);
	// Whether that friend's states still come, so that their stand-in goes on as they say: false while it is held where the
	// last one left it (StateBuffer), and for no such friend.
	[[nodiscard]] bool GoesOn(std::uint32_t a_playerId);
	// Every stand-in placed here, with the player it shows (knockdowns: src/game/Knocks.h). Main thread.
	[[nodiscard]] std::vector<std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>> StandIns();
	// Developer channel `faces rebuild [first]`: every stand-in's 3D built again now, or the next one's on the first frame
	// its head is there (when its face may still be waiting to be drawn).
	[[nodiscard]] std::string RebuildFace(bool a_first);
	// The moment on this game's clock a friend's a_sentMs was (none: not known yet), for their shots (src/game/Shots.h).
	[[nodiscard]] std::optional<std::chrono::steady_clock::time_point> SenderTime(std::uint32_t a_playerId, std::uint32_t a_sentMs);
	// Each friend's newest state, as it came (their place, for who is nearest an NPC).
	[[nodiscard]] std::vector<Protocol::PlayerState> FriendStates(bool a_awake = false);
	// Each friend who joined: their id, name, newest state (none yet: none came) and stand-in (none: not placed here),
	// for the compass, the maps and the name over their head (FriendMarkers). Main thread.
	struct Friend
	{
		std::uint32_t                        id = 0;
		std::string                          name;
		std::optional<Protocol::PlayerState> state;
		RE::ActorHandle                      standIn;
	};
	[[nodiscard]] std::vector<Friend> Friends();
	// A figure of a friend who plays their own opening while ours runs (OpeningGhosts.h, which places and draws it): an actor
	// made as a stand-in is, with a stand-in's peace, its way out of the world and out of every save, but never a body in the
	// physics: neither on its way in nor when its 3D is made anew. Main thread. None placed: null.
	[[nodiscard]] bool GhostsReady();
	[[nodiscard]] RE::Actor* PlaceGhost(RE::FormID a_race, bool a_female, const RE::NiPoint3& a_at, float a_heading);
	// One on its feet, as its friend is: what is said of them in their opening (Protocol::OpeningPart) is kept apart from what is
	// said of a player in the shared world, whose stand-in it never reaches. It is put on its friend's path in its own update.
	// Looked: false, the one that stands is to be placed anew (another race or sex). Main thread, all.
	void FigureMoved(std::uint32_t a_playerId, const Protocol::PlayerState& a_state);
	[[nodiscard]] bool FigureLooked(std::uint32_t a_playerId, const Protocol::PlayerLooks& a_looks);
	void FigureFaced(std::uint32_t a_playerId, const Protocol::PlayerFace& a_face);
	void FigureModLooked(std::uint32_t a_playerId, const Protocol::ModLookPart& a_part);
	void FigureActed(std::uint32_t a_playerId, const std::vector<Protocol::PlayerAction>& a_actions);
	// Whether one may walk here: besides GhostsReady, a swing of it is never a blow.
	[[nodiscard]] bool FiguresReady();
	[[nodiscard]] RE::Actor* PlaceFigure(std::uint32_t a_playerId, const Protocol::PlayerState& a_at);
	// Each frame: its clothes, face, weapon out or away. False: it is to be placed anew.
	[[nodiscard]] bool TendFigure(std::uint32_t a_playerId, RE::Actor* a_actor);
	// What is known of that friend for a figure. It stands no more.
	void ForgetFigure(std::uint32_t a_playerId);
	[[nodiscard]] std::string DescribeWalk(std::uint32_t a_playerId, RE::Actor* a_actor);
	// Seen through by so much: 1 as it is, 0 not at all.
	void Fade(RE::Actor* a_actor, float a_alpha);
	// Whether that friend's stand-in, in the shared world, is to be seen.
	[[nodiscard]] bool IsSeen(std::uint32_t a_playerId);
	// It goes. a_actor: none, the game has it no more.
	void GhostGoes(RE::FormID a_id, RE::Actor* a_actor, RE::FormID a_base, std::chrono::steady_clock::time_point a_placedAt);
	// How often the engine asked for a body for one and got none.
	[[nodiscard]] std::uint64_t PhysicsRefused();
	// Whether a form id is one of this game's stand-ins, or one of ours on its way out of the world, and whether there is
	// any: with no lock, for the engine hooks on any thread (StandInPeace.h, PeaceRules::IdSet).
	[[nodiscard]] bool IsStandInId(RE::FormID a_id);
	[[nodiscard]] bool AnyStandIn();
	// Developer channel `peace` (the stand-ins' part, StandInPeace::Command): per player, its stand-in, whether the engine
	// counts it a ghost (weapons and spells pass through it) and its process's flag, whether it is in combat and with
	// whom, its crime faction, the hits that landed on it here and the effects put on it refused (none and any), its own
	// blows and its effects refused.
	[[nodiscard]] std::string Peace();
	// The effect hook of Character's magic target (a stand-in's spells take hold on no one here; a copy's make nothing
	// here: SpellRules.h), put in from a_character (any Character but the player) if no stand-in put it in yet: NpcSync
	// asks with its first copy, which may come before any stand-in. Main thread.
	void HookMagic(RE::Actor* a_character);
	// How many copies NpcSync moves: while any, the actor update hook asks NpcSync::UpdateCopy about every Character
	// that is not a stand-in, and the leg channels look actors up.
	void SetCopies(std::size_t a_count);
	// What a copy's graph is given for Speed and Direction from now on (GaitDrive.h), and no more.
	void DriveLegs(RE::Actor* a_actor, GaitDrive::Values a_values);
	void StopLegs(RE::Actor* a_actor);
	// The actor state's movement bits of an actor this game moves for another (a stand-in or a copy), as Gait::Bits
	// worked them out: one place sets them for both.
	void ShowMoves(RE::Actor* a_actor, const Gait::MoveBits& a_bits);
	// Whether it goes into and out of swimming (its race walks; a fish's is always in water): Water::SwimPlaced runs for it.
	[[nodiscard]] bool SwimsAsMode(const RE::Actor* a_actor);
	// In water, after the engine's update: whether that moved it off the height it was placed at (Gait::Refloat). Not put
	// back: the controller's swim state (Water::SwimPlaced) carries the depth, and this counts where it did not (the
	// rig's refloats=). a_drift: how far up (down negative), when it is shown swimming.
	bool OffDepth(RE::Actor* a_actor, const Protocol::PlayerState& a_state, float* a_drift = nullptr);
	// What the game's own actor update does at its end and the no-AI update (a stand-in's, a copy's) does not: an actor
	// that still wants to draw or put away is told again: its friend's wish (a_friendDrawn, a stand-in) or the wish it
	// has (a copy; StandInRules::FinishWish). True when it was.
	bool FinishDraw(RE::Actor* a_actor, std::optional<bool> a_friendDrawn = std::nullopt);
	// Whether a stand-in's friend has the weapon, spells or fists out, as it is shown (any thread); none for any other actor.
	[[nodiscard]] std::optional<bool> FriendDrawn(RE::FormID a_id);
	// An actor this game placed (a copy of a spawn), or one a stand-in or a copy made here (NpcSync: a summon), goes out of
	// the world as a stand-in does: disabled, then deleted
	// (Retire.h), its AI off meanwhile, taken out before a save and named in the co-save until it is gone.
	// The rig's log of what moves a stand-in's weapon state: every graph event about weapons it is sent (by this plugin or the
	// game) and every change of its state, capped.
	void TraceEvent(RE::TESObjectREFR* a_ref, const char* a_event, bool a_taken);
	void TraceState(RE::Actor* a_actor);
	// True when the game's own event would put away the weapon, spells or fists of a stand-in whose friend has them out: the
	// notify hook turns it away (StandInRules::HoldsOffSheathe).
	bool HoldsOffSheathe(RE::TESObjectREFR* a_ref, const char* a_event);
	// True for StartIdleAnimationDriven (Gait::KeptFrom) when it is sent to a stand-in, or to a copy of an NPC its runner's
	// states move: the notify hook turns it away. Any thread.
	bool KeepsDriven(RE::TESObjectREFR* a_ref, const char* a_event);
	// a_bare: it was placed without its base's scripts (NpcRules::TakesScripts), and is not to get them should it go with its cell.
	void TakeOut(RE::Actor* a_actor, std::chrono::steady_clock::time_point a_placedAt, bool a_bare = false);
	// An actor this game placed from a_base is gone and was never taken out: the game put it by with its unloaded cell and
	// makes it again with that cell. Sent out when it is back (Retire::Lost). NotPutBy: the id is an actor's just placed.
	void PutBy(RE::FormID a_id, RE::FormID a_base, bool a_bare = false);
	// Whether an actor made now under that id is one put by that was placed without scripts. Any thread.
	[[nodiscard]] bool MadeAgainBare(RE::FormID a_id);
	void NotPutBy(RE::FormID a_id);
	// Whether that id is one put by that has not come back yet, whatever stands under it now: nothing of this game's own.
	[[nodiscard]] bool IsPutBy(RE::FormID a_id);
	// Those put by that are back in the world show their friend's spawn again when it still lives (NpcSync::TakeUp), or go on
	// their way out (each tick our player is in the world, session or not, before the session's frame: its scan would take a
	// copy that is back for an NPC of this game's own).
	void SendOutReturned();

	// Developer channel: `standins` (one line each), `strays` (placed actors of a preset base in the loaded game, less our
	// stand-ins (ours,) and those on their way out held for their detached cells (held=, held,):
	// 0 outside a session means nothing of a session was saved), `graph <player> [event <name> | vars | weapon | equip | active]`.
	[[nodiscard]] std::string Describe();
	// Developer channel `modlooks`: each stand-in's head against the shape its friend sent.
	[[nodiscard]] std::string DescribeHeads();
	// Developer channel `actions` (the stand-ins' part): per player, the actions that came and were played or turned
	// away by kind, the weapon drawn against its friend's, what each hand holds against the looks, and what it did here
	// (its spells' effects refused, blows, casts, health taken and given back).
	[[nodiscard]] std::string Actions();
	[[nodiscard]] std::string Strays();
	// Developer channel `faces` (the stand-ins' part): per player, the face that came (its hash, and a_sessionHash's: with
	// its forms in the session's numbering, the same in every game), whether it goes on (fit=), the base the stand-in
	// stands on, its preset and its copy, whether it has a head, its watch, what its built head shows (shown3d=: the
	// copy's head parts under its face node, none of the preset's left out, its hair's tint) and how much of the face the
	// copy holds (agree=1: all of it); and the faces given up, the presets put back and named for saves, and those put
	// back while still loading.
	[[nodiscard]] std::string Faces(const std::function<std::uint32_t(const Protocol::PlayerFace&)>& a_sessionHash);
	[[nodiscard]] std::string Graph(std::string_view a_args);
	// Developer channel `swim` (the stand-ins' part, after ours: Water::Command): per player, whether its friend swims and
	// is under water as the states say, what its graph was told (shown), what its actor state, the engine's flags and its
	// character controller say, its height against its friend's (depthErr), the water's height there, its pitch against
	// its friend's, its body as drawn (Water::BodyRise), the swim events its graph took and turned away and the changes
	// given up, how often the water moved it off the height it was shown at (refloats) and the engine's last move of it
	// (drift).
	[[nodiscard]] std::string Swim();
	// The swim starts and stops asked of the engine for a stand-in, and those it did not perform (describe). None for an
	// actor that is no friend's stand-in.
	struct SwimAnswers
	{
		std::uint64_t taken = 0;
		std::uint64_t refused = 0;
		std::uint64_t none = 0;  // the game's data has none for it (WaterRules::SwimAnswer::kNoSwim): wrong for a person
	};
	[[nodiscard]] std::optional<SwimAnswers> SwimAnswersOf(const RE::Actor* a_actor);

	// The co-save record's type: "SKST" (stand-ins).
	inline constexpr std::uint32_t COSAVE_STANDINS = 0x54534B53;
	inline constexpr std::uint32_t COSAVE_STANDINS_VERSION = 2;  // 2: each actor's base too (copies of spawns are in it)
}
