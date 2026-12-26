#pragma once

#include "game/CellRules.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// How a stand-in leaves the world: in two steps, never both in one frame (RemotePlayers' graveyard).
//
// First it is disabled, so the game takes its 3D, collision and movement out at a point of its own (the disable queues
// a task, run later in the game's task pool). Only once that is done (its 3D gone, a second and some ticks later) is it
// given to the game to free (EngineDelete.h), which takes it out of its cell. Both at once crashed both games of the first two-player test
// (2026-11-22), at the same address: the disable's own task ran on an actor the deletion had already taken out of its
// cell, and read the cell it no longer had (a null read under MovementControllerNPC, in the task pool). On one game a
// save had taken its stand-in out, on the other a player had left. The sister project learned the same in Fallout 4 (its
// DeferredDelete.h, carried in idea).
//
// And a stand-in whose 3D is still being loaded is not disabled until it is in, or a long while has passed: the loader
// builds the graph of the actor it loads.
//
// Nor is one touched (disabled or deleted) while its cell is not attached, or while our player is not in the world (a
// load: a coc, a door, a save loading). An actor's Disable (+6754E0) only queues a task (+6693D0, kind 0x50), which the
// main thread runs at ProcessLists' next drain (+667270 -> +669920 -> the reference's own Disable, +2F2D70); that one
// takes the actor's process down and makes it a new movement controller from its form id (+6A5360 -> +6B6F30). A
// detached cell is the one a load unloads next, and the unload takes the run-time actors in it (id cleared, deleted, out
// of the cell) while the queued task still holds one. The task then made the controller of an actor of id 0 and read
// through its null actor (+7964D0, [rcx+0x1F8]): the host's crash of the full-8 rig run (2026-12-18), 16 ms after it
// disabled a stand-in its player had left behind in a cell our player had just left with a coc. One in a detached cell
// is left as it is: the game takes it with its cell (Lost, below), or it is disabled when its cell is attached again.
// The graveyard no longer queues that task: it runs the reference's own disable, +2F2D70, at once (RemotePlayers'
// DisableNow), so no load can come between the disable and its work.
//
// And neither is done while its cell is only just attached: a cell our player comes back to is attached over some frames,
// and its list is worked on as that goes on (+2D6F80). It waits until the cell has been attached for
// CellRules::SETTLE_TICKS. That is a mend of a risky order, not of a proven cause (CellRules.h). It is hidden meanwhile,
// so it is not seen beside its friend's next one.
//
// No game here, so it is unit-tested.
namespace Retire
{
	using Duration = std::chrono::steady_clock::duration;

	// Longest wait for a stand-in's 3D to come in, its cell attached, before it is disabled anyway (one may never get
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
		bool                    cellAttached = true;  // its parent cell is attached (no cell: not)
		bool                    inWorld = true;       // our player is in the world: no load under way
		std::uint64_t           cellTicks = CellRules::SETTLE_TICKS;  // for how many ticks its cell has been attached
		bool                    stands = false;       // the next body of its friend is not to be seen yet (Stands)
		bool                    inOurMenu = false;    // our container menu still shows it: its rows point into its things
	};

	// Whether its cell has been attached for long enough.
	[[nodiscard]] constexpr bool Settled(const Facts& a_facts)
	{
		return a_facts.cellAttached && a_facts.cellTicks >= CellRules::SETTLE_TICKS;
	}

	// Whether the world lets a stand-in be disabled or deleted now (see the top).
	[[nodiscard]] constexpr bool MayTouch(const Facts& a_facts)
	{
		return a_facts.inWorld && Settled(a_facts);
	}

	// Whether one that waits for its cell to settle is hidden: it would go now, and could be seen where it was left.
	[[nodiscard]] constexpr bool Hides(const Facts& a_facts)
	{
		return a_facts.inWorld && a_facts.cellAttached && !Settled(a_facts) && !a_facts.sinceDisabled && !a_facts.stands;
	}

	// A friend whose body or face changed gets another stand-in, and the old one stands until the new one is to be seen:
	// taken out first, the friend was gone for about 0.3 s at each change. No longer than SWAP_WAIT, should the next one
	// never get its 3D, and only while the friend is shown here at all.
	inline constexpr auto SWAP_WAIT = std::chrono::seconds(2);
	// And until the new one was so for this many ticks in a row: one picture of a change back showed bits of a head and no more
	// of the new one (seen in a game). Why is not known: its parts may come on a frame after its 3D, or it was the fade.
	inline constexpr std::uint32_t NEXT_TICKS = 2;

	struct Swap
	{
		bool          shown = false;   // its friend is still here and to be shown
		std::uint32_t nextTicks = 0;   // ticks in a row their next stand-in was to be seen (NextSeen), this one with them
		Duration      since{};         // since this one was replaced
	};

	struct NextBody
	{
		bool has3D = false;
		bool dressed = false;   // told its gear
		bool process = false;   // its high process is there: it is what fades it, and it begins at nothing (+71B5F0)
		bool fadingIn = false;  // see-through still
	};

	// Whether the next stand-in is to be seen, and stays so.
	[[nodiscard]] constexpr bool NextSeen(const NextBody& a_next)
	{
		return a_next.has3D && a_next.dressed && a_next.process && !a_next.fadingIn;
	}

	// Why one that stood goes, for the log.
	[[nodiscard]] constexpr std::string_view WhyGoes(const Swap& a_swap, bool a_save)
	{
		return a_save ? "a save" : !a_swap.shown ? "the friend is not shown here now" : a_swap.nextTicks >= NEXT_TICKS ? "the next one is to be seen" : "the wait ran out";
	}

	[[nodiscard]] constexpr bool Stands(const Swap& a_swap)
	{
		return a_swap.shown && a_swap.nextTicks < NEXT_TICKS && a_swap.since < SWAP_WAIT;
	}

	// What to do with a stand-in on its way out, now.
	[[nodiscard]] constexpr Step Next(const Facts& a_facts)
	{
		if (!MayTouch(a_facts)) {
			return Step::kWait;
		}
		if (!a_facts.sinceDisabled) {
			if (a_facts.stands) {
				return Step::kWait;
			}
			return a_facts.has3D || a_facts.sincePlaced >= LOAD_WAIT ? Step::kDisable : Step::kWait;
		}
		const bool settled = !a_facts.has3D && !a_facts.inOurMenu && *a_facts.sinceDisabled >= DELETE_AFTER && a_facts.ticksSinceDisabled >= DELETE_AFTER_TICKS;
		return settled ? Step::kDelete : Step::kWait;
	}

	// Disabled and its 3D still in: the disable's task (+6693D0) has not run yet. A load begun now (a coc, a player moved
	// far: the console runs it at once) unloads its cell first, takes the actor (id 0, deleted), and the task then runs on
	// it: the crash at +7964D0 under +6B6F30 (the gate run of 2026-12-20, a horse copy disabled in the tick a coc came).
	// The developer channel holds its console commands while one is (DevChannel's LATER).
	[[nodiscard]] constexpr bool DisableQueued(const Facts& a_facts)
	{
		return a_facts.sinceDisabled.has_value() && a_facts.has3D;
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
	//
	// The same holds for every actor this game placed: the unload (+2DC620) asks nothing about what an actor is, only
	// whether it is the player or persistent, and all are placed non-persistent. So the copies of other games' spawns and
	// made NPCs are remembered here as well, each with the base it was placed from.
	class Lost
	{
	public:
		static constexpr std::size_t MOST = 768;  // the oldest is forgotten past it, and that is said (the co-save takes SAVED_MOST)

		Lost() = default;
		explicit Lost(std::size_t a_most) :
			most(a_most)
		{}

		struct Body
		{
			std::uint32_t id = 0;
			std::uint32_t base = 0;  // the base of the actor as it was placed; 0: a stand-in (any preset)
			bool          bare = false;  // placed without its base's scripts, and to be made again without them (NpcRules::TakesScripts)

			bool operator==(const Body&) const = default;
		};

		// The one forgotten for it, when there was no room: nobody knows that one for ours any more.
		std::optional<Body> Add(std::uint32_t a_id, std::uint32_t a_base = 0, bool a_bare = false)
		{
			if (a_id == 0) {
				return std::nullopt;
			}
			if (const auto known = std::ranges::find(bodies, a_id, &Body::id); known != bodies.end()) {
				known->bare = known->bare || a_bare;
				return std::nullopt;
			}
			std::optional<Body> dropped;
			if (bodies.size() >= most) {
				dropped = bodies.front();
				bodies.erase(bodies.begin());
			}
			bodies.push_back({ a_id, a_base, a_bare });
			return dropped;
		}

		// The id is a new actor's now (this game just placed one with it): it is no lost body's.
		void Forget(std::uint32_t a_id)
		{
			std::erase_if(bodies, [&](const Body& a_body) { return a_body.id == a_id; });
		}

		// Whether that id is one of theirs still: nothing under it is taken for an NPC of this game's own.
		[[nodiscard]] bool Has(std::uint32_t a_id) const { return std::ranges::find(bodies, a_id, &Body::id) != bodies.end(); }

		enum class Look
		{
			kAway,    // not in the world: kept
			kBack,    // back, and nobody's: send it out
			kNotOurs  // the id is another thing's or nobody's now, or a stand-in that is held: forgotten
		};

		// What one is now, from what the game says of its id.
		struct Facts
		{
			bool form = false;     // the id names something in the game now
			bool idInUse = false;  // the game keeps the id for something in its changes (+618130)
			bool ours = false;     // it names an actor of the base ours had
			bool held = false;     // and it is one we hold, or one already on its way out
			bool here = false;     // with a handle and a cell: it stands in the world
			// That cell is not attached: the game may still be making it (its data read +2C5490, its 3D built +2BD4B0, attaching
			// +2BCEF0, until +1AB080), and goes through its list as it does. Nothing of ours is taken from that list meanwhile.
			bool cellLoading = false;
		};

		// A run-time id the game let go of altogether may be given to a new actor (+1BD9F0 lowers the next one to give), but
		// never while the changes hold it (+1BDA30 skips those). So each is waited for only while its id
		// is kept for it: an NPC the game makes later with a freed id is never taken for ours, and a stand-in whose record is
		// gone (ThroughSave drops it while its cell is detached) never comes back and takes no room here.
		[[nodiscard]] static constexpr Look Judge(const Facts& a_facts)
		{
			if (!a_facts.form) {
				return a_facts.idInUse ? Look::kAway : Look::kNotOurs;
			}
			if (!a_facts.ours || a_facts.held) {
				return Look::kNotOurs;
			}
			return a_facts.here && !a_facts.cellLoading ? Look::kBack : Look::kAway;
		}

		// a_look: what each one is now. Those back are taken off the list and given.
		template <class Fn>
		[[nodiscard]] std::vector<std::uint32_t> Returned(Fn&& a_look)
		{
			std::vector<std::uint32_t> back;
			std::erase_if(bodies, [&](const Body& a_body) {
				const Look look = a_look(a_body);
				if (look == Look::kBack) {
					back.push_back(a_body.id);
				}
				return look != Look::kAway;
			});
			return back;
		}

		[[nodiscard]] const std::vector<Body>& All() const { return bodies; }
		void Clear() { bodies.clear(); }

	private:
		std::size_t       most = MOST;
		std::vector<Body> bodies;
	};

	// The most ids the co-save's record may hold: one with more is refused whole as it is read.
	inline constexpr std::size_t SAVED_MOST = 1024;

	// a_named, the ids and bases of those standing or on their way out as a save is written, and with them those put by with
	// their cells, the newest first, no more in all than the record takes. How many found no room.
	template <class T>
	[[nodiscard]] std::size_t NameWithLost(std::vector<T>& a_named, const std::vector<Lost::Body>& a_lost)
	{
		std::size_t left = 0;
		if (a_named.size() > SAVED_MOST) {
			left = a_named.size() - SAVED_MOST;
			a_named.resize(SAVED_MOST);
		}
		for (auto it = a_lost.rbegin(); it != a_lost.rend(); ++it) {
			if (std::ranges::find(a_named, it->id, &T::id) != a_named.end()) {
				continue;
			}
			if (a_named.size() >= SAVED_MOST) {
				++left;
				continue;
			}
			a_named.push_back({ it->id, it->base });
		}
		return left;
	}
}
