#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// What is done to delete a reference this game placed, and in which order (EngineDelete.h). No game here, so it is
// unit-tested.
namespace DeleteRules
{
	enum class Kind : std::uint8_t
	{
		kActor,   // a friend's stand-in, a copy of another game's NPC
		kItem,    // a dropped item's copy
		kMarker,  // a walk's marker
	};
	inline constexpr std::size_t KINDS = 3;

	enum class Step : std::uint8_t
	{
		kFlagDeleted,   // SetDelete: the deleted flag, and its record out of the changes a save holds
		kClearForced,   // its "was persistent" mark off, as the script Delete does
		kWantsDelete,   // the mark without which the engine never says the form's end (TESFormDeleteEvent)
		kCollect,       // GarbageCollector::Add: says the end, takes its cell, id and handle away, and frees it
	};

	struct Facts
	{
		bool runtime = true;      // its form id is a run-time one (0xFF......)
		bool wasForced = false;   // the mark kRefOriginalPersistent
		bool persistent = false;  // the persistent bit, 0x400
		bool temporary = false;   // the temporary bit, 0x4000: ours while a save is written (ThroughSave.h)
		bool inWorld = true;      // our player is in the world: no load under way
		bool saving = false;      // a save is being written in this very call
		bool mayWait = true;      // the caller asks again at a later tick
		bool listed = true;       // the cells list it as they should (CellRules::MayCollect)
	};

	// The steps, in the engine's own order (the script Delete, +A45360, and what it queues, +A42DA0; SE +993860); none: not
	// this tick, nothing is done, ask again.
	//
	// - The mark comes before the collector: Add (+64DAB0; SE +5AA050) sends the event only for a form that has it, once,
	//   with the id, and only then takes the id away. After it nothing sends that id again.
	// - A reference of the load order keeps its id, and its record in the save says it is deleted: only the flag.
	// - A persistent one is only marked: the collector drops it from its list without freeing it (+64EB80, +64F7D0), and
	//   the engine does not give it one either.
	// - With the temporary bit on, Add would send no event and leave the id in the forms' map (+1E5D60) over freed memory.
	//   The bit comes off at the next frame. While a load is under way Add lists nothing, and during a save nothing more is
	//   taken out of the world than was asked. One the cells do not list right would stay in a list once it is freed
	//   (CellRules.h). All four wait; for a caller that cannot, it is only marked, and its cell's
	//   unload frees it.
	[[nodiscard]] inline std::vector<Step> Plan(const Facts& a_facts)
	{
		if (!a_facts.runtime) {
			return { Step::kFlagDeleted };
		}
		const bool collect = !a_facts.persistent;
		const bool notNow = a_facts.temporary || !a_facts.inWorld || a_facts.saving || !a_facts.listed;
		if (collect && notNow && a_facts.mayWait) {
			return {};
		}
		std::vector<Step> steps{ Step::kFlagDeleted };
		if (a_facts.wasForced) {
			steps.push_back(Step::kClearForced);
		}
		steps.push_back(Step::kWantsDelete);
		if (collect && !notNow) {
			steps.push_back(Step::kCollect);
		}
		return steps;
	}

	struct Counts
	{
		std::array<std::uint64_t, KINDS> given{};
		std::array<std::uint64_t, KINDS> freed{};
	};
}
