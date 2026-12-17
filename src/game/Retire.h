#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// How a stand-in leaves the world: in two steps, never both in one frame (RemotePlayers' graveyard).
//
// First it is disabled, so the game takes its 3D, collision and movement out at a point of its own (the disable queues
// a task, run later in the game's task pool). Only once that is done (its 3D gone, a second and some ticks later) is it
// marked for deletion, which takes it out of its cell. Both at once crashed both games of the first two-player test
// (2026-11-22), at the same address: the disable's own task ran on an actor the deletion had already taken out of its
// cell, and read the cell it no longer had (a null read under MovementControllerNPC, in the task pool). On one game a
// save had taken its stand-in out, on the other a player had left. The sister project learned the same in Fallout 4 (its
// DeferredDelete.h, carried in idea).
//
// And a stand-in whose 3D is still being loaded is not disabled until it is in, or a long while has passed: the loader
// builds the graph of the actor it loads.
//
// No game here, so it is unit-tested.
namespace Retire
{
	using Duration = std::chrono::steady_clock::duration;

	// Longest wait for a stand-in's 3D to come in before it is disabled anyway (one whose cell is not loaded never has
	// any). Also how long a disabled one may keep its 3D before the log says so.
	inline constexpr auto LOAD_WAIT = std::chrono::seconds(15);
	// Marked for deletion no sooner than this after it was disabled, and only once this many ticks have run since: the
	// disable's task runs in the same task pool as the tick, so a tick that ran is one the pool ran.
	inline constexpr auto          DELETE_AFTER = std::chrono::seconds(1);
	inline constexpr std::uint64_t DELETE_AFTER_TICKS = 30;

	enum class Step
	{
		kWait,
		kDisable,
		kDelete,
	};

	struct Facts
	{
		bool                    has3D = false;
		Duration                sincePlaced{};
		std::optional<Duration> sinceDisabled;  // since it was disabled on its way out (none: not yet)
		std::uint64_t           ticksSinceDisabled = 0;
	};

	// What to do with a stand-in on its way out, now.
	[[nodiscard]] constexpr Step Next(const Facts& a_facts)
	{
		if (!a_facts.sinceDisabled) {
			return a_facts.has3D || a_facts.sincePlaced >= LOAD_WAIT ? Step::kDisable : Step::kWait;
		}
		const bool settled = !a_facts.has3D && *a_facts.sinceDisabled >= DELETE_AFTER && a_facts.ticksSinceDisabled >= DELETE_AFTER_TICKS;
		return settled ? Step::kDelete : Step::kWait;
	}

	// Disabled long since and its 3D still there: the game has not run the disable. It is left disabled (never deleted
	// with its 3D in); the log says so once.
	[[nodiscard]] constexpr bool Stuck(const Facts& a_facts)
	{
		return a_facts.sinceDisabled && a_facts.has3D && *a_facts.sinceDisabled >= LOAD_WAIT;
	}

	// The bodies the game took back before they were deleted, by form id. When a cell unloads (our player travelled far
	// away) the game takes its actors' handles away and puts them by with the cell's changes, and it makes them again,
	// ids and all, when the cell next loads: a second body of a friend, which nobody held (seen on the rig: the host went
	// to Whiterun and back, and its friend's old stand-in stood in Riverwood again). So each is remembered, and sent out
	// as soon as it is back. A save made meanwhile keeps it with the cell: the co-save names these too.
	class Lost
	{
	public:
		static constexpr std::size_t MOST = 256;  // the oldest is forgotten past it (the co-save takes 1024 ids)

		void Add(std::uint32_t a_id)
		{
			if (a_id == 0 || std::ranges::find(ids, a_id) != ids.end()) {
				return;
			}
			if (ids.size() >= MOST) {
				ids.erase(ids.begin());
			}
			ids.push_back(a_id);
		}

		enum class Look
		{
			kAway,    // not in the world: kept
			kBack,    // back, and nobody's: send it out
			kNotOurs  // the id is another thing's now, or a stand-in that is held: forgotten
		};

		// a_look: what each id is now. Those back are taken off the list and given.
		template <class Fn>
		[[nodiscard]] std::vector<std::uint32_t> Returned(Fn&& a_look)
		{
			std::vector<std::uint32_t> back;
			std::erase_if(ids, [&](std::uint32_t a_id) {
				const Look look = a_look(a_id);
				if (look == Look::kBack) {
					back.push_back(a_id);
				}
				return look != Look::kAway;
			});
			return back;
		}

		[[nodiscard]] const std::vector<std::uint32_t>& Ids() const { return ids; }
		void Clear() { ids.clear(); }

	private:
		std::vector<std::uint32_t> ids;
	};
}
