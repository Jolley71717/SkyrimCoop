#pragma once

#include "game/CellRules.h"
#include "game/DeleteRules.h"

#include <cstddef>
#include <string>

namespace RE
{
	class TESObjectREFR;
}

// The one way this mod deletes a reference it placed as the game ran: a stand-in, a copy of another game's NPC, a dropped
// item shown here, a walk's marker (docs/DESIGN.md, "Nothing of the session in a save"). Main thread.
//
// It does what the script Delete does (+A45360, ID 56154, and what that queues, +A42DA0; SE +993860), in that order
// (DeleteRules.h). Each part is needed:
// - SetDelete (+2E3DE0, an actor's +690E50; SE +289D50, +5EC020) sets the flag and takes its record out of the changes a
//   save holds. It frees nothing. An actor is also listed for ProcessLists to free (+7812E0; SE +6D9720), but only while it
//   has its process, and the disable we run first (+2F2D70; SE +2986B0) has destroyed that. A detaching cell leaves a
//   deleted reference alone (+1A5D30), so each stayed until its whole cell was unloaded or a save loaded: one more for
//   every friend who left, went through a door or came back (up to 53 at once in the scripted soak).
// - The "wants delete" mark (+1E6B60; SE +1955A0) has the engine say the form's end (TESFormDeleteEvent). Without it scripts
//   keep what they registered for its id, in the save too, and the next form made with that id inherits it.
// - GarbageCollector::Add (+64DAB0; SE +5AA050) says that end, once, takes the reference out of its cell, takes its id and
//   its handle away, and lists it for the collector, which frees it a little at a time (+64E8A0, +64F7D0).
//
// The script Delete only queues that last step (+9DAE10), and the queue is run on the main thread a little before our tick
// (+9D8520, called in Main::Update at +6593F7), the next frame. Ours is called from the tick and not through the queue:
// it is the same thread at the same point of the frame, after the frame's jobs were waited for (+60EB80), so the queue
// would only put it off. It would also be worse: a queued one is held while the scripts are, asks nothing but whether the
// reference is there and not persistent (+A42DA0), and so could run once its cell is being taken away. What the
// queue's delay gives is had by asking again at a later tick, with every condition looked at in the tick it is done in.
//
// Add takes a reference out of its parent cell's list and no other, so the cells' lists are looked at first (CellRules.h):
// an actor not listed once, in its parent alone, is not given to the collector; nor is an item, but for one in no cell.
//
// It may still be held by someone when that is called. Whoever has its handle (a combat target, a projectile's shooter, a
// package's location) finds nothing from then on: Add clears the handle's entry, and the next reference to use the entry
// has another age in it (+17E640). Whoever holds the object itself keeps it alive: the collector frees only what nobody
// else holds. No job of the game's still has work on it either: ours come here disabled (at once, nothing queued) and, but
// for a marker, with their 3D gone, a second and 30 ticks later (Retire.h).
namespace EngineDelete
{
	using DeleteRules::Kind;

	enum class Done
	{
		kWait,       // nothing was done: a save, a load, the temporary bit or the cells' lists; ask again at a later tick
		kMarked,     // deleted and marked, and left to its cell's unload to free
		kCollected,  // given to the collector: its id is gone and may be the next placed one's (+1BD9F0), so forget it now
	};

	// How the cells list a_ref, as Delete looks at it (CellRules::MayCollect).
	[[nodiscard]] CellRules::Listing ListingOf(const RE::TESObjectREFR* a_ref);

	// Whether Delete would do anything now (not kWait), for a caller with something to put right first.
	[[nodiscard]] bool MayNow(RE::TESObjectREFR* a_ref, Kind a_kind, bool a_saving);

	// a_ref (disabled, its 3D gone where it had any) deleted; the caller holds it. a_saving: from a save being written.
	// a_mayWait: false for a caller that will not ask again (never kWait).
	Done Delete(RE::TESObjectREFR* a_ref, Kind a_kind, bool a_saving, bool a_mayWait = true);

	// Each tick: those the engine has freed since are counted. (The engine's list itself has a lock of its own, which Add and
	// the collector's turn in the frame, +64E8A0, both take.)
	void Tick();
	// A load: the world and all in it is let go of.
	void Forget();

	// Given to the collector and not freed yet.
	[[nodiscard]] std::size_t Waiting(Kind a_kind);
	// `collect`: given, freed and waiting, for each kind.
	[[nodiscard]] std::string Describe();
}
