#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// When a reference this game placed may be given to the engine's garbage collector (Collect.h). No game here, so it is
// unit-tested.
namespace CollectRules
{
	enum class Kind : std::uint8_t
	{
		kActor,   // a friend's stand-in, a copy of another game's NPC
		kItem,    // a dropped item's copy
		kMarker,  // a walk's marker
	};
	inline constexpr std::size_t KINDS = 3;

	enum class Answer : std::uint8_t
	{
		kGive,
		kWait,      // not this tick: ask again
		kMarkOnly,  // never this way: marked deleted, as before, and left to its cell's unload
	};

	struct Facts
	{
		bool madeHere = true;     // its form id is a run-time one (0xFF......): 0 is one the engine has taken back already
		bool temporary = false;   // the temporary bit, 0x4000: ours while a save is written (ThroughSave.h)
		bool persistent = false;  // the persistent bit, 0x400
		bool inWorld = true;      // our player is in the world: no load under way
		bool saving = false;      // a save is being written in this very call
	};

	// - With the temporary bit on, the collector's Add leaves the form's id in the forms' map (+1E5D60 skips such a form,
	//   and the delete event with it), and frees the form: the map would name freed memory. The bit comes off at the
	//   next frame, so it waits.
	// - While a load is under way Add queues nothing (it asks BGSSaveLoadGame's loading bit), and during a save nothing
	//   more is taken out of the world than was asked: both wait.
	// - One of the load order keeps its id and its deleted mark in the save (Actor::PickUpObject, +68B0E0, tells the two
	//   apart by their source file, +1E5AE0): given, it would come back with its cell. It is only marked.
	// - A persistent one is taken off the collector's list without being let go of (+64EB80, +64F7D0), so giving it gains
	//   nothing. All of ours are placed non-persistent; should one be so, it is only marked.
	[[nodiscard]] constexpr Answer Judge(const Facts& a_facts)
	{
		if (!a_facts.madeHere || a_facts.persistent) {
			return Answer::kMarkOnly;
		}
		return a_facts.temporary || !a_facts.inWorld || a_facts.saving ? Answer::kWait : Answer::kGive;
	}

	struct Counts
	{
		std::array<std::uint64_t, KINDS> given{};
		std::array<std::uint64_t, KINDS> freed{};
	};
}
