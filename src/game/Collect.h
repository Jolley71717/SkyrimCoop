#pragma once

#include "game/CollectRules.h"

#include <cstddef>
#include <string>

namespace RE
{
	class TESObjectREFR;
}

// How a reference this game placed is given back to the engine for good (main thread).
//
// Marking one deleted does not free it. TESObjectREFR::SetDelete (+2E3DE0; SE +289D50) only sets the flag. A Character's
// (+690E50; SE +5EC020) also lists it for ProcessLists to take (+7812E0; SE +6D9720), but only while it has its process,
// and the disable we run first (+2F2D70; SE +2986B0) has destroyed that. A cell being detached then leaves a deleted
// reference alone (+1A5D30), so each one stayed until its whole cell was unloaded or a save loaded: one more for every
// friend who left, went through a door or came back (up to 53 at once in the scripted soak).
//
// The engine's own end for a reference made at run time is GarbageCollector::Add (+64DAB0; SE +5AA050), which it calls
// for actors (ProcessLists' list, +77ABD0) and plain references alike (an item picked up, Actor::PickUpObject +68B0E0;
// any reference of a cell that unloads, +2C5890). Add marks it deleted, takes it out of its cell, takes its form id and
// its handle away, and lists it under a new handle; the collector lets go of it a little at a time (+64E8A0, +64F7D0) once
// nothing else holds it. So whoever still has the old handle (a combat target, a projectile's shooter, a package's
// location) finds nothing through it, and whoever holds the object itself keeps it alive until they let go.
//
// Its form id may be given to the next reference made (+1BD9F0): whoever calls Give forgets the id in the same tick.
namespace Collect
{
	using CollectRules::Answer;
	using CollectRules::Kind;

	// What may be done with it now; nothing is changed. a_saving: from a save being written.
	[[nodiscard]] Answer Ask(const RE::TESObjectREFR* a_ref, bool a_saving);

	// Gives it (Ask said kGive). Its id and handle are gone on return; the caller still holds it while its NiPointer lives.
	void Give(RE::TESObjectREFR* a_ref, Kind a_kind);

	// Each tick: those the engine has freed since are counted.
	void Tick();
	// A load: the world and all in it is let go of.
	void Forget();

	// Given, and not freed yet.
	[[nodiscard]] std::size_t Waiting(Kind a_kind);
	// `collect`: given, freed and waiting, for each kind.
	[[nodiscard]] std::string Describe();
}
