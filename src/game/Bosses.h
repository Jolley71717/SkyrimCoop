#pragma once

#include "game/BossRules.h"

#include <cstdint>
#include <string>

namespace RE::BSScript
{
	class Stack;
	class StackFrame;
}

// A boss whose script jumps him about or makes doubles of him (docs/DESIGN.md; the rules are BossRules.h): the game's side. Keeps
// hands over the calls.
namespace Bosses
{
	void Started();
	void Clear();
	void ForgetWorld();
	// SKSE's kSaveGame, before the game writes the save.
	void BeforeSave();
	void Frame();

	// A script is about to make this call (a_stack's first frame is the call's own). True: it is not made here. Any thread.
	[[nodiscard]] bool LeavesOut(const RE::BSScript::Stack& a_stack, BossRules::Call a_call);
	// ... to wait (Utility.Wait): one that waits for doubles there never were here is given one that is gone already, so that it goes on.
	void Waits(const RE::BSScript::Stack& a_stack);

	// Whether such a script is on a_actor or on an alias it is in. The first time a script is met it is read on another thread: not yet
	// known is no. Main thread.
	[[nodiscard]] bool Shaped(RE::Actor* a_actor);
	// A friend's hit took effect on an NPC this game runs: a script on it that calls its helpers at the player's blow alone is told of it as
	// one of the player's, that script and no other. Main thread.
	void Struck(RE::Actor* a_actor);
	// Each frame, in a session or not: one with a refuge who stands there in the game that runs him, our player in his place, and whom
	// nothing here will have back, is brought out (BossRules::Patience). Main thread.
	void Tend();
	// Whether a_actor waits at his refuge, out of combat maybe, and in his fight all the same. Main thread.
	[[nodiscard]] bool AtRefuge(RE::Actor* a_actor);
	// Whether a boss here makes his doubles of a_base: one left behind by the game that made it goes with it. Main thread.
	[[nodiscard]] bool IsDouble(RE::FormID a_base);

	// Developer channel `bosses [<form id>]`: out= (calls left out), placed= (doubles not made here), jumps= (told of), freed= (waits), caughtup= (brought back from a refuge his runner
	// left him at), and
	// of an actor its script's shape.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
