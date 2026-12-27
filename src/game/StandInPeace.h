#pragma once

#include <string>
#include <string_view>

// The world leaves a friend's stand-in alone, the game's side (docs/DESIGN.md, "Players"; the rules are
// src/game/PeaceRules.h). A stand-in is a plain NPC to the engine, so every actor here (guards and townsfolk, creatures,
// dragons, horses, followers, summons: every Character) could fight it, talk to it, gather to watch it or flee from it,
// and our player's swing or spell on it would be an assault on a person of this game. None of that is the friend:
//   - the engine's asking an actor's AI about a stand-in is turned away where it asks, in the Character class's own
//     functions (CheckValidTarget: a combat target; InitiateDialogue: a conversation; InitiateSpectator: a crowd;
//     InitiateFlee: a threat) and in Actor::CanAttackActor (+68C060), which every combat group member is asked before an
//     actor joins the group's targets (+818870), the one list every actor's target selector picks from: a creature's
//     way to a fight, which never asks CheckValidTarget. A stand-in asks none of it itself;
//   - an actor seen with a stand-in as its combat target all the same (a console's startcombat, a path the hooks do not
//     see) is told to stop fighting, twice a second at most once per actor each 2 s (PeaceRules::CalmBook), and a
//     stand-in seen in a fight itself (its engine-run furniture update, a console's startcombat naming it) is taken out of
//     it by the same book: its AI never runs, so it would never leave it on its own;
//   - weapons and spells pass through a stand-in (the engine's ghost flag, kept on after each of its updates), and every
//     effect anyone puts on it is refused (RemotePlayers' magic target hooks, PeaceRules::JudgeMagic): no hit, no
//     assault, no crime, no fight. Whatever still takes health from it (a blade, an arrow, a trap, a fall, with an
//     attacker or none) is given back at once in RemotePlayers' health damage hook, before the engine handles the wound
//     and after: it never weakens, kneels or falls here (it is kept full each tick too);
//   - its own harmless blows already deal nothing (RemotePlayers); any fight they would start against it is one of the
//     above, turned away;
//   - but an enemy of the players this game runs (PeaceRules::Foe: hostile, alive, no guard, no follower) fights the friend
//     here as it fights our player: its asking whether a stand-in is a target or one it may attack is let through, the
//     sweep leaves its fight alone, and a friend's hit on it turns it on their stand-in (TurnOn). Its blows pass through
//     the stand-in here; the friend's game lands them on the friend (PlayerHitRules::CopyBlowLands), once.
//   - a friend's companion (a follower, a summon, a raised body, a mount) is judged as led by that friend, by the engine's own
//     rule for one that is led: its copy here has no leader (Actor::CanAttackActor and Actor::IsHostileToActor,
//     PeaceRules::JudgeCompanion). Nothing of the engine's is written.
// Not run in a game yet; the rig step `peace` (tools/rig/steps/peace.sh) is written for it.
//
// Main thread, but AfterUpdate (the actor update hook) and the hooks (the engine's AI and combat jobs).
namespace StandInPeace
{
	// At kDataLoaded, after RemotePlayers::Install: hooks the four Character functions and Actor::CanAttackActor's entry
	// (+68C060, the check a creature's fight asks: a stand-in joins no combat group's targets). Says in the log what it could not
	// (the sweep still runs then). And TESNPC's activation prompt: none over a stand-in (PeaceRules::ShowsPrompt).
	void Install();
	// In a stand-in's own update, after the engine's (RemotePlayers' update hook, on the thread that updates it): the
	// ghost flag kept on. Any thread.
	void AfterUpdate(RE::Actor* a_standIn);
	// Once a tick in a session, after RemotePlayers::Frame: the sweep of actors fighting a stand-in, and of stand-ins in a
	// fight (PeaceRules::SWEEP_EVERY).
	void Frame();
	// An NPC this game runs struck by a friend (NpcSync's hits, main thread): an enemy of the players (PeaceRules::Foe)
	// turns on the friend's stand-in (Actor::StartCombat, and the engine's fixed target selector, as for an ordered attack:
	// PeaceRules::TurnOf), as it would on our player; the sweep lets the selector go once it steers it no more (KeepTurn).
	// True when it was told to.
	bool TurnOn(RE::Actor* a_npc, RE::Actor* a_standIn);
	// a_attacker strikes a_target here, a blow, a shot or a harmful spell: noted when it is a friend's companion's on anyone but
	// us, before the engine has the struck one react, so that it and its comrades may fight back (PeaceRules::JudgeCompanion). Any thread, no lock.
	void Struck(RE::Actor* a_attacker, RE::Actor* a_target);
	// Whether a_id is an enemy of the players this game runs, who may fight a stand-in (PeaceRules::Foe), at the last sweep. Any thread, no lock.
	[[nodiscard]] bool IsFoeId(RE::FormID a_id);
	// The session ended: the book of actors told to stop is emptied.
	void Clear();
	// Developer channel `peace`: whether each hook is in and how often it was asked and turned away (by kind: target,
	// talk, watch, flee, attack), foes= (NPCs we run that may fight a stand-in, at the last sweep), foeAsksLet= (their
	// asks about a stand-in let through), turnedOn= and lastTurnedOn= (foes turned on a friend who struck them), the sweep's counts (calmed=: actors told to stop fighting a stand-in; givenUp=; targeting=: those
	// seen fighting one at the last sweep; standInsFighting=: stand-ins in a fight then; standInsStopped=: stand-ins taken
	// out of one; the book's size), the last actor turned away or told and about which stand-in, the ghost flag kept
	// (ghostSet=: times set again after an update; noProcess=), the prompt over a person (promptHooked=; promptsAsked=: of
	// anyone; promptsHidden=: of a stand-in, none given), our player's bounty in every crime faction together
	// (bounty=), our player's hits on anyone else (ourHitsElsewhere=, lastHitElsewhere=: a bystander a spell passing
	// through a stand-in hit), then each stand-in (RemotePlayers::Peace: its health now and at most, dead, kneeling, the
	// wounds given back). `peace targeting`: every actor in high process whose combat target is a stand-in, now.
	// `peace find <base> [radius]`: the nearest actor of that base to our player (never a stand-in), its distance, whether
	// it is dead or fighting, and its combat target (the rig finds the creature it placed). `peace line <stand-in> [beyond]
	// [width]`: the living actors on the line from our player through that stand-in (PeaceRules::OnLine; clear=1: none),
	// whom a spell passing through it would hit (the rig casts only on a clear line). `peace hostile <a> <b>`: whether the one
	// is the other's enemy by the engine's own question, and may attack it, and what answered (companionNo= and the like count these).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
