#pragma once

#include "game/CopyHealth.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Every loss of health the engine deals an actor, as it deals it: who dealt it, how, to whom, and how much after armor,
// resistances and difficulty (src/game/DamageRules.h; docs/DESIGN.md, "Combat").
//
// Two places of the game see all of it. Each change an effect makes to a value goes through one virtual function of its
// class (ValueModifierEffect::ModifyActorValue, its six subclasses' too): a burn's tick, a poison's, a cloak's, a
// hazard's. Each loss of health, an effect's or a blow's, ends in the actor's own (Actor::HandleHealthDamage, with the
// attacker and the final amount), on the same thread. So while an effect changes a value, this thread knows which one,
// and the loss that follows is known as that effect's, its caster known even where the engine names no attacker (an
// effect not flagged hostile, the bleeding of an axe perk, has its attacker left out).
namespace Damage
{
	// At kDataLoaded: the hooks (says in the log what it could not do). True: losses on copies are counted.
	bool Install();
	// The session ended: nothing kept.
	void Clear();

	// What our player took from a copy since the last call, in points of health (main thread). None: not counted in this
	// game (its hook was refused), so a drop is judged by its hit event (CopyHealth).
	[[nodiscard]] std::optional<CopyHealth::OurDamage> TakeOurs(RE::FormID a_copy);

	// What our player took from an NPC this game runs since the last call, in points of health (main thread; 0: none, or
	// not counted). The engine dealt it there and it shows in the NPC's health; NpcSync says it as our own blow too (an
	// applied answer of ours), so a takeover in that moment passes it on to the new runner (NpcFates::RouteAnswer).
	[[nodiscard]] float TakeOursOnRun(RE::FormID a_npc);

	// Whether this thread is in an effect's change of a value, and whether our player cast that effect: what a loss or a
	// kill now is of.
	[[nodiscard]] bool InEffect();
	[[nodiscard]] bool InOurEffect();

	// While one lives, this thread sets an actor's health on another game's word: no one's damage.
	// An actor whose effects another game counts the health of (a friend's stand-in, as Effects puts its friend's effect on
	// an NPC we run): held back for as long as they last, its stand-in taken away or made anew meanwhile too.
	void CountedElsewhere(const RE::Actor* a_caster);

	class OnWord
	{
	public:
		OnWord();
		~OnWord();
		OnWord(const OnWord&) = delete;
		OnWord& operator=(const OnWord&) = delete;

	private:
		bool before;
	};

	// Our player's last losses of health (at most 12) within a_within, oldest first: the points, the dealer's form id and
	// kind, a blow or an effect (its spell), how long ago, and the health left; "none". For the log when our player goes
	// down (Downed) and `damage ours`.
	[[nodiscard]] std::string OurLosses(std::chrono::milliseconds a_within);

	// Developer channel `damage [reset | on <form id> | ours]`: every kind of loss seen here, who by whom how, the times,
	// the points and what is counted; `on`: what was taken from one actor here, by dealer; `ours`: our player's last
	// losses one by one (OurLosses, the last 10 minutes); `reset`: from nothing.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
