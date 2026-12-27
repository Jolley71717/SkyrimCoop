#pragma once

#include "FormIds.h"
#include "Protocol.h"
#include "PuzzleBook.h"
#include "game/RefRules.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// What a world remembers of its own doors, locks, traps, claw doors and trigger areas set off (docs/DESIGN.md, "The world's record"): kept in
// SKSE's co-save, in a session or alone, and told to the server by the host's game when it hosts and after it loads, so a
// friend who joins later finds them as the host left them. Free of the game: tests/WorldRecordTests.cpp; the game side is
// src/game/WorldRecord.cpp.
//
// - The last word on each reference stands, merged as the server's book merges it. Past MAX of a kind the one said longest
//   ago is forgotten.
// - An entry is made (this world has it) or owed (the session said it while its reference was not loaded in the host's
//   game): an owed one is brought to this world when it hosts again.
// - The trigger areas the group set off while this world hosted (Area): past MAX_AREAS none is added.
// - An entry holds only as long as its cell does: the game puts a cell back as it was made once it has been left long
//   enough, and what is recorded there goes with it (WasReset). Judge says so beforehand, for one that is away.
namespace WorldRecordRules
{
	using Protocol::RefState;
	using Protocol::Trap;
	using Protocol::TrapKind;
	using Protocol::UseMark;

	// ---- whether a cell still is as it was left ----

	enum class Fate
	{
		kStands,   // as it was left, or as it is round our player now
		kResets,   // to be put back as it is next entered (a guess where its encounter zone decides)
		kUnknown,  // not known here: never left, or no form of it in memory (an outdoor cell far off)
	};

	// What the game keeps of a cell. Hours are the calendar's days passed times 24, rounded down.
	inline constexpr std::uint32_t FORCED = 0xFFFFFFFF;  // a detach time that says "reset it, whenever"

	struct Zone
	{
		bool          neverResets = false;
		std::uint32_t detach = 0;  // when it was last left
		std::uint32_t reset = 0;   // when it last reset, 0 never
	};

	struct CellFacts
	{
		bool                here = false;      // a form of it is in memory
		bool                attached = false;  // loaded round our player: the game has decided on it already
		std::uint32_t       now = 0;
		std::uint32_t       detach = 0;        // when it was last left, 0 not since it last came in
		std::uint32_t       hours = 0;         // iHoursToRespawnCell
		std::uint32_t       hoursCleared = 0;  // iHoursToRespawnCellCleared
		bool                cleared = false;   // its location was cleared
		std::optional<Zone> zone;              // its encounter zone decides when it has one
		bool                inZone = false;    // our player is in that zone now
	};

	// What the game will decide when the cell next comes in (its decision: AE +2C3DC0, SE +269630): left for strictly more
	// than its limit, or forced. An encounter zone's cell resets when the zone has reset since the cell was left; a zone whose
	// own time is up is taken to reset as it is entered. It only says what is told of a cell that is away; what the record
	// forgets is what the game really reset (WasReset).
	[[nodiscard]] constexpr Fate Judge(const CellFacts& a_facts)
	{
		if (!a_facts.here) {
			return Fate::kUnknown;
		}
		if (a_facts.attached) {
			return Fate::kStands;
		}
		if (a_facts.detach == 0) {
			return Fate::kUnknown;
		}
		if (a_facts.detach == FORCED) {
			return Fate::kResets;
		}
		const auto limit = a_facts.cleared ? a_facts.hoursCleared : a_facts.hours;
		const auto over = [&](std::uint32_t a_since) { return a_facts.now > a_since && a_facts.now - a_since > limit; };
		if (a_facts.zone) {
			if (a_facts.zone->neverResets) {
				return Fate::kStands;
			}
			if (a_facts.inZone) {
				// Its own time runs from when our player last left it, and is looked at only as they enter: a room behind us in
				// the zone we are in resets only if the zone did since that room was left.
				return a_facts.zone->reset > a_facts.detach ? Fate::kResets : Fate::kStands;
			}
			return a_facts.zone->reset > a_facts.detach || a_facts.zone->detach == FORCED || over(a_facts.zone->detach) ? Fate::kResets : Fate::kStands;
		}
		return over(a_facts.detach) ? Fate::kResets : Fate::kStands;
	}

	// The game decided on a cell as it came in: a_detachBefore its detach time before (cleared by the decision), a_result its
	// answer. It answers yes for a cell never left too, its first fill, which puts nothing back.
	[[nodiscard]] constexpr bool WasReset(std::uint32_t a_detachBefore, bool a_result) { return a_result && a_detachBefore != 0; }

	// The decisions seen that the record goes by, from the threads cells load on to the tick. A decision belongs to the world it began in (World, read
	// before the game decides): one begun before a load or a new game says nothing of the world after it.
	class ResetQueue
	{
	public:
		struct Reset
		{
			std::uint32_t cell = 0;
			std::uint32_t hour = 0;  // the game's, whole
			bool          reset = true;   // put back as it was made (WasReset); else it only came in
			bool          alone = false;  // while this game hosted no session
		};

		ResetQueue() { waiting.reserve(256); }

		[[nodiscard]] std::uint32_t World() const
		{
			std::lock_guard guard{ lock };
			return world;
		}

		void Push(const Reset& a_reset, std::uint32_t a_world)
		{
			std::lock_guard guard{ lock };
			if (a_world == world) {
				waiting.push_back(a_reset);
			}
		}

		[[nodiscard]] std::vector<Reset> Take()
		{
			std::lock_guard    guard{ lock };
			std::vector<Reset> out{ waiting.begin(), waiting.end() };
			waiting.clear();  // its room kept
			return out;
		}

		// Another world: what waits, and what the old one still decides, is not its.
		void NewWorld()
		{
			std::lock_guard guard{ lock };
			++world;
			waiting.clear();
		}

	private:
		mutable std::mutex lock;
		std::vector<Reset> waiting;
		std::uint32_t      world = 0;
	};

	// ---- which world ----

	// The number of the world our game is in, across loads. A save's own number says which world it is. One without (from
	// before there was one, or whose record can't be read) goes on with the number running now in a session, unless it is known
	// to be another character's: a new number would take the session's words from it, a death's reload too. With no session
	// it gets a new one: the number running may be another world's, and once saved the two would be one for good.
	class WorldNumber
	{
	public:
		// A load is over. a_worked: a save is in; else our player may be in the world before still, whose number stays, whatever
		// was read of the save. a_saved: its number (0: none); a_otherCharacter: both known, and different (OldWords::Character);
		// a_session: one is on; a_fresh: one for a world with none. Whether this is another world than the one before.
		bool Loaded(bool a_worked, std::uint64_t a_saved, bool a_otherCharacter, bool a_session, std::uint64_t a_fresh)
		{
			if (!a_worked) {
				return false;
			}
			const auto before = now;
			now = a_saved != 0 ? a_saved : before != 0 && a_session && !a_otherCharacter ? before : a_fresh;
			return before != 0 ? now != before : a_otherCharacter;
		}
		void New(std::uint64_t a_fresh) { now = a_fresh; }
		// The number running, a_fresh from now on if there was none.
		std::uint64_t Running(std::uint64_t a_fresh) { return now = now != 0 ? now : a_fresh; }

	private:
		std::uint64_t now = 0;
	};

	// The one hold on late words: the host's game says its world's number (kHostWorld) as it is let in and after each load, and
	// until every one it said has come back the session's words on doors and traps are of the world before.
	class WorldHold
	{
	public:
		void Welcomed(bool a_host) { *this = {}, host = say = a_host; }
		// A load or a new game. a_another: another world than the one before.
		void Changed(bool a_another)
		{
			say = host;
			another = host && (another || a_another);
		}
		// Whether the number is to be said now: then it is on its way.
		bool Say()
		{
			const bool now = std::exchange(say, false);
			out += now ? 1 : 0;
			return now;
		}
		// One of ours is back.
		void Back()
		{
			out -= out > 0 ? 1 : 0;
			another = another && Old();
		}
		[[nodiscard]] bool Host() const { return host; }
		[[nodiscard]] bool Old() const { return host && (say || out > 0); }
		// ... and that world before was another one, not an older or later save of this.
		[[nodiscard]] bool Another() const { return another; }

	private:
		bool host = false;
		bool say = false;
		bool another = false;
		int  out = 0;
	};

	// ---- the record ----

	// The record itself holds no lock; Kept does, and is what the game side uses.
	class Record
	{
	public:
		// Which world this is: a number made at a new game (or for a save from before there was one) and kept in every save of
		// it since, so the server can tell an older save of one character from another character. 0: none given yet.
		std::uint64_t world = 0;

		static constexpr std::size_t MAX = 4096;  // of each kind: what a game holds of words that wait (RefRules::MAX_PENDING)

		struct Door
		{
			RefState      state;  // playerId 0
			bool          owed = false;
			std::uint64_t order = 0;
		};
		struct Spent
		{
			Trap          trap;  // playerId 0
			bool          owed = false;
			std::uint64_t order = 0;
		};
		struct Moved
		{
			static constexpr std::uint8_t OWES_ON = 1;
			static constexpr std::uint8_t OWES_EVENT = 2;

			UseMark       mark;
			std::uint8_t  owed = 0;  // which of its parts
			std::uint64_t order = 0;

			[[nodiscard]] static std::uint8_t Parts(const UseMark& a_mark)
			{
				return static_cast<std::uint8_t>((a_mark.on != UseMark::kUnknown ? OWES_ON : 0) | (!a_mark.event.empty() ? OWES_EVENT : 0));
			}
			// Its parts that are owed (true), or this world's (false).
			[[nodiscard]] UseMark Of(bool a_owed) const
			{
				auto       out = mark;
				const auto parts = a_owed ? owed : static_cast<std::uint8_t>(~owed);
				out.on = (parts & OWES_ON) != 0 ? out.on : static_cast<std::uint8_t>(UseMark::kUnknown);
				if ((parts & OWES_EVENT) == 0) {
					out.event.clear();
				}
				return out;
			}
		};

		// A trigger area the group set off while this world was the session's (docs/DESIGN.md, "Trigger areas").
		struct Area
		{
			std::uint32_t ref = 0;
			std::uint32_t cell = 0;  // where it started here; 0: the group set it off and this world has not had it yet
			std::uint64_t order = 0;
		};
		static constexpr std::size_t MAX_AREAS = Protocol::MAX_TRIGGERS;

		enum class Noted : std::uint8_t
		{
			kNew,
			kKnown,
			kRefused,    // no area of the load order
			kFull,       // the first there was no room for: said in the log
			kStillFull,  // ... and any after it
		};

		// The group set a_ref off: it started here too, in a_cell, or (0) not yet. One that had started here before keeps its
		// cell then, unless that is a_resets, a cell the game will put back as it is next entered: this walk is newer than the
		// reset to come, which must not forget it, and this world has not had it since.
		Noted NoteArea(std::uint32_t a_ref, std::uint32_t a_cell, std::uint32_t a_resets = 0)
		{
			if (a_ref == 0 || FormIds::IsRuntime(a_ref)) {
				return Noted::kRefused;
			}
			if (const auto it = areas.find(a_ref); it != areas.end()) {
				if (a_cell != 0 || it->second.cell == a_resets) {
					it->second.cell = a_cell;
				}
				return Noted::kKnown;
			}
			if (areas.size() >= MAX_AREAS) {
				return std::exchange(areasFullSaid, true) ? Noted::kStillFull : Noted::kFull;
			}
			areas.emplace(a_ref, Area{ .ref = a_ref, .cell = a_cell, .order = ++last });
			return Noted::kNew;
		}

		// Those set off, the oldest first.
		[[nodiscard]] std::vector<Area> AreasSetOff() const
		{
			std::vector<Area> out;
			for (const auto* area : InOrder(areas)) {
				out.push_back(*area);
			}
			return out;
		}

		// What is told to a session of them, the oldest first: not one whose cell the game will put back as it is next entered
		// (a_fate), for it may start again there.
		template <class FateOf>
		[[nodiscard]] std::vector<std::uint32_t> TellAreas(FateOf a_fate) const
		{
			std::vector<std::uint32_t> out;
			for (const auto* area : InOrder(areas)) {
				if (area->cell == 0 || a_fate(area->cell) != Fate::kResets) {
					out.push_back(area->ref);
				}
			}
			return out;
		}

		// Those this world has not had yet: its player's own walk starts them here, and is not the group's first.
		[[nodiscard]] std::vector<std::uint32_t> AreasNotHere() const
		{
			std::vector<std::uint32_t> out;
			for (const auto* area : InOrder(areas)) {
				if (area->cell == 0) {
					out.push_back(area->ref);
				}
			}
			return out;
		}

		[[nodiscard]] const Area* FindArea(std::uint32_t a_ref) const
		{
			const auto it = areas.find(a_ref);
			return it != areas.end() ? &it->second : nullptr;
		}
		[[nodiscard]] std::size_t Areas() const { return areas.size(); }

		// A door's state in this world now, or (a_owed) one the session said that this world does not have yet. An owed word
		// that changes nothing here (the server says the host's own back to it) leaves the entry this world's: false then,
		// there is nothing to bring this world to. Not when a friend said it just now (a_newer) of a cell the game will put back
		// as it is next entered: their word is newer than that reset, so it is owed, and outlives it.
		bool Note(const RefState& a_state, bool a_owed = false, bool a_newer = false)
		{
			if (a_state.refId == 0 || FormIds::IsRuntime(a_state.refId) || !a_state.Says()) {
				return true;
			}
			if (const auto it = doors.find(a_state.refId); a_owed && !a_newer && it != doors.end() && !it->second.owed) {
				if (auto& here = it->second.state; Protocol::MergeRefState(here, a_state).SameState(here)) {
					here.cell = here.cell != 0 ? here.cell : a_state.cell;
					return false;
				}
			}
			auto& door = Take(doors, a_state.refId);
			door.state = Protocol::MergeRefState(door.state, a_state);
			door.state.playerId = 0;
			door.owed = a_owed;
			door.order = ++last;
			return true;
		}

		bool Note(const Trap& a_trap, bool a_owed = false, bool a_newer = false)
		{
			if (a_trap.ref == 0 || FormIds::IsRuntime(a_trap.ref) || a_trap.base == 0 || !Protocol::TrapWordFits(a_trap.kind, a_trap.phase)) {
				return true;
			}
			if (const auto it = traps.find(a_trap.ref); a_owed && !a_newer && it != traps.end() && !it->second.owed) {
				if (auto& here = it->second.trap; here.base == a_trap.base && here.kind == a_trap.kind && here.phase == a_trap.phase) {
					here.cell = here.cell != 0 ? here.cell : a_trap.cell;
					return false;
				}
			}
			auto&      spent = Take(traps, a_trap.ref);
			const auto cell = a_trap.cell != 0 ? a_trap.cell : spent.trap.cell;
			spent.trap = a_trap;
			spent.trap.cell = cell;
			spent.trap.playerId = 0;
			spent.owed = a_owed;
			spent.order = ++last;
			return true;
		}

		// A piece a use switched or moved ("What a use did"), its parts merged, each owed or not on its own. What this world has
		// already is not owed.
		void Note(UseMark a_mark, bool a_owed = false)
		{
			if (a_mark.ref == 0 || FormIds::IsRuntime(a_mark.ref)) {
				return;
			}
			if (a_owed) {
				a_mark = Protocol::WithoutUseMark(a_mark, Has(a_mark));
			}
			if (!a_mark.Says()) {
				return;
			}
			const auto parts = Moved::Parts(a_mark);
			auto&      moved = Take(marks, a_mark.ref);
			moved.mark = Protocol::MergeUseMark(std::move(moved.mark), a_mark);
			moved.owed = static_cast<std::uint8_t>(a_owed ? moved.owed | parts : moved.owed & ~parts);
			moved.order = ++last;
		}

		// The parts a_parts says of a piece are not this world's to remember (a quest's), or can't be made here.
		void DropMark(const UseMark& a_parts)
		{
			if (const auto it = marks.find(a_parts.ref); it != marks.end()) {
				it->second.mark = Protocol::WithoutUseMark(it->second.mark, a_parts);
				it->second.owed &= Moved::Parts(it->second.mark);
				if (!it->second.mark.Says()) {
					marks.erase(it);
				}
			}
		}

		// How a puzzle's things stand in this world now ("Puzzles"), or (a_owed) as the session said they do and this world's do not
		// yet. Each group is whole: this world's newest word ends what was owed to any of its things. False: this world has all of
		// an owed group so already, or it is none to keep.
		bool Note(const Protocol::PuzzleGroup& a_group, bool a_owed = false)
		{
			if (!a_owed) {
				for (const auto& part : a_group.parts) {
					owedPuzzles.Forget(part.ref);
				}
			} else if (HasPuzzle(a_group)) {
				for (const auto& part : a_group.parts) {
					owedPuzzles.Forget(part.ref);
				}
				return false;
			}
			Protocol::PuzzleGroup whole;
			const auto            took = (a_owed ? owedPuzzles : puzzles).Add(a_group, whole);
			return took == PuzzleBook::Take::kNews || took == PuzzleBook::Take::kSame;
		}

		// Whether this world has all of a group so.
		[[nodiscard]] bool HasPuzzle(const Protocol::PuzzleGroup& a_group) const
		{
			return std::ranges::all_of(a_group.parts, [&](const Protocol::PuzzlePart& a_part) {
				const auto here = puzzles.Find(a_part.ref);
				const auto part = here ? here->Find(a_part.ref) : nullptr;
				return part && PuzzleHas(*part, a_part);
			});
		}

		// This one thing was brought to stand as a_part here, whatever has moved it since but a use.
		[[nodiscard]] bool PuzzleStood(const Protocol::PuzzlePart& a_part) const { return puzzles.Stands(a_part); }

		// A thing that stood as a_part says has moved on with no use: that is remembered no more, nor owed here.
		void PuzzleMoved(const Protocol::PuzzlePart& a_part)
		{
			puzzles.Moved(a_part);
			if (owedPuzzles.Stands(a_part)) {
				owedPuzzles.Forget(a_part.ref);
			}
		}

		// a_ref is used: how its group stands is not known until a word on it comes, and what was owed to it is no longer to be made.
		void PuzzleUsed(std::uint32_t a_ref)
		{
			puzzles.Unsay(a_ref);
			owedPuzzles.Forget(a_ref);
		}
		void DropPuzzles()
		{
			puzzles.Clear();
			owedPuzzles.Clear();
		}

		// How the thing a_ref stands can't be made here: its group is no longer owed.
		void DropOwedPuzzle(std::uint32_t a_ref) { owedPuzzles.Forget(a_ref); }

		// The parts of a_mark this world's piece has already: a word that says no more of them is not made again.
		[[nodiscard]] UseMark Has(UseMark a_mark) const
		{
			const auto it = marks.find(a_mark.ref);
			const auto here = it != marks.end() ? it->second.Of(false) : UseMark{};
			if (a_mark.on != here.on) {
				a_mark.on = UseMark::kUnknown;
			}
			if (a_mark.event != here.event) {
				a_mark.event.clear();
			}
			return a_mark;
		}

		// A save was loaded: what it owes this world was said in a session before, and only opens and unlocks from here on
		// (RefRules::OnlyOpens). A door it says no more of is forgotten.
		void OnlyOpens()
		{
			std::erase_if(doors, [](auto& a_e) {
				if (a_e.second.owed) {
					a_e.second.state = RefRules::OnlyOpens(a_e.second.state);
				}
				return !a_e.second.state.Says();
			});
		}

		// An owed trap this world can't have (another base here, tried and never took): forgotten. One made stays.
		void DropOwedTrap(std::uint32_t a_ref)
		{
			if (const auto it = traps.find(a_ref); it != traps.end() && it->second.owed) {
				traps.erase(it);
			}
		}

		// What this world had in a_cell, forgotten: the game put it back. The references. What is owed there stays: the session
		// said it, and it is made here once the cell is in.
		std::vector<std::uint32_t> ForgetMade(std::uint32_t a_cell)
		{
			std::vector<std::uint32_t> gone;
			std::erase_if(doors, [&](const auto& a_e) { return !a_e.second.owed && a_e.second.state.cell == a_cell && (gone.push_back(a_e.first), true); });
			std::erase_if(traps, [&](const auto& a_e) { return !a_e.second.owed && a_e.second.trap.cell == a_cell && (gone.push_back(a_e.first), true); });
			std::erase_if(areas, [&](const auto& a_e) { return a_e.second.cell == a_cell && a_cell != 0 && (gone.push_back(a_e.first), true); });
			for (const auto& mark : MarksOf(a_cell, false)) {
				gone.push_back(mark.ref);
				DropMark(mark);
			}
			const auto things = puzzles.ForgetEach([&](const Protocol::PuzzleGroup& a_group) { return In(a_group, a_cell); });
			gone.insert(gone.end(), things.begin(), things.end());
			return gone;
		}

		// The owed parts of those pieces: a reset forgets what this world had of a piece, not what the session said of it.
		[[nodiscard]] std::vector<UseMark> OwedOf(std::span<const std::uint32_t> a_refs) const
		{
			std::vector<UseMark> out;
			for (const auto ref : a_refs) {
				if (const auto it = marks.find(ref); it != marks.end() && it->second.owed != 0) {
					out.push_back(it->second.Of(true));
				}
			}
			return out;
		}

		// ... and the groups still owed that have any of those things: the server forgets a group whole.
		[[nodiscard]] std::vector<Protocol::PuzzleGroup> OwedPuzzlesOf(std::span<const std::uint32_t> a_refs) const
		{
			std::vector<Protocol::PuzzleGroup> out;
			for (auto& group : owedPuzzles.All()) {
				if (std::ranges::any_of(a_refs, [&](std::uint32_t a_ref) { return group.Find(a_ref) != nullptr; })) {
					out.push_back(std::move(group));
				}
			}
			return out;
		}

		// The pieces of the cells a_here says, with the parts this world has (none, for one that is owed whole).
		template <class Here>
		[[nodiscard]] std::vector<UseMark> MarksHere(Here a_here) const
		{
			std::unordered_map<std::uint32_t, bool> cells;
			std::vector<UseMark>                    out;
			for (const auto& [id, moved] : marks) {
				const auto [it, added] = cells.try_emplace(moved.mark.cell, false);
				if (added) {
					it->second = moved.mark.cell != 0 && a_here(moved.mark.cell);
				}
				if (it->second) {
					out.push_back(moved.Of(false));
				}
			}
			return out;
		}

		// What is owed in a_cell, forgotten: our player has the cell loaded with no session, so what they see there is what
		// this world is. How many.
		std::size_t ForgetOwed(std::uint32_t a_cell)
		{
			const auto owedMarks = MarksOf(a_cell, true);
			for (const auto& mark : owedMarks) {
				DropMark(mark);
			}
			std::size_t owedGroups = 0;
			for (const auto& group : owedPuzzles.All()) {
				if (In(group, a_cell)) {
					owedPuzzles.Forget(group.parts.front().ref);
					++owedGroups;
				}
			}
			return owedGroups + owedMarks.size() + std::erase_if(doors, [&](const auto& a_e) { return a_e.second.owed && a_e.second.state.cell == a_cell; }) +
			       std::erase_if(traps, [&](const auto& a_e) { return a_e.second.owed && a_e.second.trap.cell == a_cell; });
		}

		[[nodiscard]] std::vector<std::uint32_t> CellsOwed() const
		{
			std::unordered_set<std::uint32_t> cells;
			for (const auto& [id, door] : doors) {
				if (door.owed) {
					cells.insert(door.state.cell);
				}
			}
			for (const auto& [id, spent] : traps) {
				if (spent.owed) {
					cells.insert(spent.trap.cell);
				}
			}
			for (const auto& [id, moved] : marks) {
				if (moved.owed) {
					cells.insert(moved.mark.cell);
				}
			}
			AddCells(cells, owedPuzzles);
			cells.erase(0);
			return { cells.begin(), cells.end() };
		}

		[[nodiscard]] std::vector<std::uint32_t> CellsNamed() const
		{
			std::unordered_set<std::uint32_t> cells;
			for (const auto& [id, door] : doors) {
				cells.insert(door.state.cell);
			}
			for (const auto& [id, spent] : traps) {
				cells.insert(spent.trap.cell);
			}
			for (const auto& [id, moved] : marks) {
				cells.insert(moved.mark.cell);
			}
			AddCells(cells, puzzles);
			AddCells(cells, owedPuzzles);
			cells.erase(0);
			return { cells.begin(), cells.end() };
		}

		// What is said of this world, the oldest first: the entries whose cell a_holds says is still as it was left. One of
		// no known cell is not said (nothing would ever tell that it was reset).
		struct Said
		{
			std::vector<RefState> doors;
			std::vector<Trap>     traps;
			std::vector<RefState> owedDoors;  // of them, those this world is still to be brought to
			std::vector<Trap>     owedTraps;
			std::vector<UseMark>  marks;
			std::vector<UseMark>  owedMarks;  // the owed parts of them alone
			std::vector<Protocol::PuzzleGroup> puzzles;      // each with all its things: one in a cell not as it was left keeps back the rest
			std::vector<Protocol::PuzzleGroup> owedPuzzles;  // of them, those this world is still to be brought to
			std::size_t           kept = 0;   // not said
		};
		template <class Holds>
		[[nodiscard]] Said Tell(Holds a_holds) const
		{
			Said out;
			for (const auto* door : InOrder(doors)) {
				if (door->state.cell == 0 || !a_holds(door->state.cell)) {
					++out.kept;
					continue;
				}
				out.doors.push_back(door->state);
				if (door->owed) {
					out.owedDoors.push_back(door->state);
				}
			}
			for (const auto* spent : InOrder(traps)) {
				if (spent->trap.cell == 0 || !a_holds(spent->trap.cell)) {
					++out.kept;
					continue;
				}
				out.traps.push_back(spent->trap);
				if (spent->owed) {
					out.owedTraps.push_back(spent->trap);
				}
			}
			for (const auto* moved : InOrder(marks)) {
				if (moved->mark.cell == 0 || !a_holds(moved->mark.cell)) {
					++out.kept;
					continue;
				}
				out.marks.push_back(moved->mark);
				if (moved->owed != 0) {
					out.owedMarks.push_back(moved->Of(true));
				}
			}
			const auto holds = [&](const Protocol::PuzzleGroup& a_group) {
				return std::ranges::all_of(a_group.parts, [&](const Protocol::PuzzlePart& a_part) { return a_part.cell != 0 && a_holds(a_part.cell); });
			};
			// Those owed first: the session's word is newer than what this world has of the same things, and the server keeps the
			// first it hears.
			for (const auto& group : owedPuzzles.All()) {
				if (holds(group)) {
					out.puzzles.push_back(group);
					out.owedPuzzles.push_back(group);
				} else {
					++out.kept;
				}
			}
			for (const auto& group : puzzles.All()) {
				if (std::ranges::any_of(group.parts, [&](const Protocol::PuzzlePart& a_part) { return owedPuzzles.Find(a_part.ref) != nullptr; })) {
					continue;
				}
				if (holds(group)) {
					out.puzzles.push_back(group);
				} else {
					++out.kept;
				}
			}
			return out;
		}

		[[nodiscard]] const Door* FindDoor(std::uint32_t a_ref) const
		{
			const auto it = doors.find(a_ref);
			return it != doors.end() ? &it->second : nullptr;
		}
		[[nodiscard]] const Spent* FindTrap(std::uint32_t a_ref) const
		{
			const auto it = traps.find(a_ref);
			return it != traps.end() ? &it->second : nullptr;
		}
		[[nodiscard]] const Moved* FindMark(std::uint32_t a_ref) const
		{
			const auto it = marks.find(a_ref);
			return it != marks.end() ? &it->second : nullptr;
		}
		[[nodiscard]] const Protocol::PuzzleGroup* FindPuzzle(std::uint32_t a_ref, bool a_owed = false) const { return (a_owed ? owedPuzzles : puzzles).Find(a_ref); }
		[[nodiscard]] std::size_t Marks() const { return marks.size(); }
		[[nodiscard]] std::size_t Puzzles() const { return puzzles.Size() + owedPuzzles.Size(); }
		[[nodiscard]] std::size_t Doors() const { return doors.size(); }
		[[nodiscard]] std::size_t Traps() const { return traps.size(); }
		[[nodiscard]] std::size_t Owed() const
		{
			return static_cast<std::size_t>(std::ranges::count_if(doors, [](const auto& a_e) { return a_e.second.owed; }) +
											std::ranges::count_if(traps, [](const auto& a_e) { return a_e.second.owed; }) +
											std::ranges::count_if(marks, [](const auto& a_e) { return a_e.second.owed != 0; })) +
			       owedPuzzles.Size();
		}
		[[nodiscard]] bool Empty() const { return doors.empty() && traps.empty() && areas.empty() && marks.empty() && Puzzles() == 0; }

		void Clear()
		{
			doors.clear();
			traps.clear();
			areas.clear();
			areasFullSaid = false;
			marks.clear();
			puzzles.Clear();
			owedPuzzles.Clear();
			last = 0;
		}

		// ---- in the co-save (version 4; version 1 ends with the traps, version 2 with the trigger areas, version 3 with the pieces) ----
		// The world's number, then a count and the doors (ref, cell, open, locked, lock level, owed), then a count and the traps (ref, base, cell, kind,
		// phase, owed), then (since version 2) a count and the trigger areas set off (ref, cell), then (since version 3) a count and the pieces
		// uses switched or moved (ref, cell, on, which parts are owed, the event's length and its bytes), then (since
		// version 4) a count and how puzzles stand (owed, the group's length and its bytes as a message has them, Protocol::WriteGroup), each
		// oldest first; whole numbers of 4 bytes and bytes, little-endian. One of version 1 knows of no area, none before 3 of a piece, and none
		// before 4 of a puzzle. It is one of version 3 while there is no puzzle (SaveVersion): an older mod skips the whole record of a version
		// it doesn't know.
		static constexpr std::size_t DOOR_BYTES = 12;
		static constexpr std::size_t TRAP_BYTES = 15;
		static constexpr std::size_t MARK_BYTES = 11;  // and the event's
		static constexpr std::size_t AREA_BYTES = 8;
		static constexpr std::size_t PUZZLE_BYTES = 5;  // and the group's
		static constexpr std::size_t MAX_BYTES = 24 + MAX * (DOOR_BYTES + TRAP_BYTES + MARK_BYTES + Protocol::MAX_ANIM_EVENT) + MAX_AREAS * AREA_BYTES +
		                                         4 + 2 * Protocol::MAX_PUZZLES * (PUZZLE_BYTES + Protocol::MAX_PUZZLE_BYTES);
		static constexpr std::uint32_t VERSION = 4;

		[[nodiscard]] std::uint32_t SaveVersion() const { return Puzzles() != 0 ? VERSION : 3; }

		[[nodiscard]] std::vector<std::uint8_t> Save(std::uint32_t a_version = VERSION) const
		{
			std::vector<std::uint8_t> out;
			out.reserve(24 + doors.size() * DOOR_BYTES + traps.size() * TRAP_BYTES + areas.size() * AREA_BYTES + marks.size() * (MARK_BYTES + 16));
			Put(out, static_cast<std::uint32_t>(world));
			Put(out, static_cast<std::uint32_t>(world >> 32));
			Put(out, static_cast<std::uint32_t>(doors.size()));
			for (const auto* door : InOrder(doors)) {
				Put(out, door->state.refId);
				Put(out, door->state.cell);
				out.insert(out.end(), { door->state.open, door->state.locked, door->state.lockLevel, static_cast<std::uint8_t>(door->owed ? 1 : 0) });
			}
			Put(out, static_cast<std::uint32_t>(traps.size()));
			for (const auto* spent : InOrder(traps)) {
				Put(out, spent->trap.ref);
				Put(out, spent->trap.base);
				Put(out, spent->trap.cell);
				out.insert(out.end(), { static_cast<std::uint8_t>(spent->trap.kind), spent->trap.phase, static_cast<std::uint8_t>(spent->owed ? 1 : 0) });
			}
			Put(out, static_cast<std::uint32_t>(areas.size()));
			for (const auto* area : InOrder(areas)) {
				Put(out, area->ref);
				Put(out, area->cell);
			}
			Put(out, static_cast<std::uint32_t>(marks.size()));
			for (const auto* moved : InOrder(marks)) {
				const auto length = (std::min)(moved->mark.event.size(), Protocol::MAX_ANIM_EVENT);
				Put(out, moved->mark.ref);
				Put(out, moved->mark.cell);
				out.insert(out.end(), { moved->mark.on, moved->owed, static_cast<std::uint8_t>(length) });
				out.insert(out.end(), moved->mark.event.begin(), moved->mark.event.begin() + static_cast<std::ptrdiff_t>(length));
			}
			if (a_version < 4) {
				return out;
			}
			Put(out, static_cast<std::uint32_t>(Puzzles()));
			for (const bool owed : { false, true }) {
				for (const auto& group : (owed ? owedPuzzles : puzzles).All()) {
					Protocol::Writer w;
					Protocol::WriteGroup(w, group);
					out.push_back(owed ? 1 : 0);
					Put(out, static_cast<std::uint32_t>(w.Data().size()));
					out.insert(out.end(), w.Data().begin(), w.Data().end());
				}
			}
			return out;
		}

		// A saved record, each form id put through a_resolve (the load order may have changed since: none for one whose plugin
		// is gone, and its entry is left out; an entry whose cell alone is gone keeps no cell). Nothing when it can't be read
		// whole: a record is never guessed at.
		template <class Resolve>
		[[nodiscard]] static std::optional<Record> Load(std::span<const std::uint8_t> a_bytes, Resolve a_resolve, std::uint32_t a_version = VERSION)
		{
			if (a_version == 0 || a_version > VERSION) {
				return std::nullopt;
			}
			Record      out;
			std::size_t at = 0;
			bool        ok = true;
			const auto  byte = [&]() -> std::uint8_t {
				if (at >= a_bytes.size()) {
					ok = false;
					return 0;
				}
				return a_bytes[at++];
			};
			const auto number = [&]() {
				std::uint32_t value = 0;
				for (int shift = 0; shift < 32; shift += 8) {
					value |= std::uint32_t{ byte() } << shift;
				}
				return value;
			};
			const auto form = [&](std::uint32_t a_id) -> std::uint32_t {
				const std::optional<std::uint32_t> resolved = a_id != 0 ? a_resolve(a_id) : std::nullopt;
				return resolved.value_or(0);
			};
			const auto low = number();
			out.world = std::uint64_t{ number() } << 32 | low;
			const auto doorCount = number();
			if (!ok || out.world == 0 || doorCount > MAX) {
				return std::nullopt;
			}
			for (std::uint32_t i = 0; i < doorCount; ++i) {
				RefState state;
				state.refId = form(number());
				state.cell = form(number());
				state.open = byte();
				state.locked = byte();
				state.lockLevel = byte();
				const auto owed = byte();
				if (!ok || !Protocol::RefStateFits(state) || owed > 1) {
					return std::nullopt;
				}
				out.Note(state, owed == 1);
			}
			const auto trapCount = number();
			if (!ok || trapCount > MAX) {
				return std::nullopt;
			}
			for (std::uint32_t i = 0; i < trapCount; ++i) {
				Trap trap;
				trap.ref = form(number());
				trap.base = form(number());
				trap.cell = form(number());
				trap.kind = static_cast<TrapKind>(byte());
				trap.phase = byte();
				const auto owed = byte();
				if (!ok || !Protocol::TrapWordFits(trap.kind, trap.phase) || owed > 1) {
					return std::nullopt;
				}
				out.Note(trap, owed == 1);
			}
			if (a_version >= 2) {
				const auto areaCount = number();
				if (!ok || areaCount > MAX_AREAS) {
					return std::nullopt;
				}
				for (std::uint32_t i = 0; i < areaCount; ++i) {
					const auto ref = form(number());
					const auto cell = form(number());
					if (!ok) {
						return std::nullopt;
					}
					out.NoteArea(ref, cell);  // none for one whose plugin is gone
				}
			}
			const auto markCount = a_version >= 3 ? number() : 0;
			if (!ok || markCount > MAX) {
				return std::nullopt;
			}
			for (std::uint32_t i = 0; i < markCount; ++i) {
				UseMark mark;
				mark.ref = form(number());
				mark.cell = form(number());
				mark.on = byte();
				const auto owed = byte();
				const auto length = byte();
				if (!ok || mark.on > UseMark::kDisabled || length > Protocol::MAX_ANIM_EVENT) {
					return std::nullopt;
				}
				for (std::uint8_t c = 0; c < length; ++c) {
					mark.event += static_cast<char>(byte());
				}
				const auto parts = Moved::Parts(mark);
				if (!ok || !mark.Says() || (owed & ~parts) != 0) {
					return std::nullopt;
				}
				const Moved moved{ .mark = mark, .owed = owed };
				out.Note(moved.Of(false));
				out.Note(moved.Of(true), true);
			}
			const auto puzzleCount = a_version >= 4 ? number() : 0;
			if (!ok || puzzleCount > 2 * Protocol::MAX_PUZZLES) {
				return std::nullopt;
			}
			for (std::uint32_t i = 0; i < puzzleCount; ++i) {
				const auto owed = byte();
				const auto length = number();
				if (!ok || owed > 1 || length == 0 || length > Protocol::MAX_PUZZLE_BYTES || length > a_bytes.size() - at) {
					return std::nullopt;
				}
				Protocol::Reader r{ a_bytes.subspan(at, length) };
				auto             group = Protocol::ReadGroup(r);
				at += length;
				if (!group || !r.AtEnd()) {
					return std::nullopt;
				}
				for (auto& part : group->parts) {
					part.ref = form(part.ref);  // one whose plugin is gone takes its group with it: a part of one is wrong
					part.cell = form(part.cell);
				}
				static_cast<void>((owed == 1 ? out.owedPuzzles : out.puzzles).Fill(*group));
			}
			return at == a_bytes.size() ? std::optional{ std::move(out) } : std::nullopt;
		}

	private:
		[[nodiscard]] static bool In(const Protocol::PuzzleGroup& a_group, std::uint32_t a_cell)
		{
			return a_cell != 0 && std::ranges::any_of(a_group.parts, [&](const Protocol::PuzzlePart& a_part) { return a_part.cell == a_cell; });
		}
		static void AddCells(std::unordered_set<std::uint32_t>& a_cells, const PuzzleBook& a_book)
		{
			for (const auto& group : a_book.All()) {
				for (const auto& part : group.parts) {
					a_cells.insert(part.cell);
				}
			}
		}

		// The pieces of a_cell with parts owed (or this world's), those parts alone.
		[[nodiscard]] std::vector<UseMark> MarksOf(std::uint32_t a_cell, bool a_owed) const
		{
			std::vector<UseMark> out;
			for (const auto& [id, moved] : marks) {
				if (auto mark = moved.Of(a_owed); moved.mark.cell == a_cell && mark.Says()) {
					out.push_back(std::move(mark));
				}
			}
			return out;
		}

		static void Put(std::vector<std::uint8_t>& a_out, std::uint32_t a_value)
		{
			for (int shift = 0; shift < 32; shift += 8) {
				a_out.push_back(static_cast<std::uint8_t>(a_value >> shift));
			}
		}

		// a_ref's entry, made when there is none: past MAX in the place of the one said longest ago.
		template <class Map>
		static typename Map::mapped_type& Take(Map& a_map, std::uint32_t a_ref)
		{
			if (const auto it = a_map.find(a_ref); it != a_map.end()) {
				return it->second;
			}
			if (a_map.size() >= MAX) {
				a_map.erase(std::ranges::min_element(a_map, {}, [](const auto& a_e) { return a_e.second.order; }));
			}
			return a_map[a_ref];
		}

		template <class Map>
		[[nodiscard]] static std::vector<const typename Map::mapped_type*> InOrder(const Map& a_map)
		{
			std::vector<const typename Map::mapped_type*> out;
			out.reserve(a_map.size());
			for (const auto& [id, entry] : a_map) {
				out.push_back(&entry);
			}
			std::ranges::sort(out, {}, [](const auto* a_e) { return a_e->order; });
			return out;
		}

		std::unordered_map<std::uint32_t, Door>  doors;
		std::unordered_map<std::uint32_t, Spent> traps;
		std::unordered_map<std::uint32_t, Area>  areas;
		bool                                     areasFullSaid = false;
		std::unordered_map<std::uint32_t, Moved> marks;
		PuzzleBook                               puzzles;      // this world's
		PuzzleBook                               owedPuzzles;  // the session's, not made here yet
		std::uint64_t                            last = 0;
	};

	// What becomes of a session's word on a door or trap that could not be made here now, in the host's game.
	enum class Wait : std::uint8_t
	{
		kYes,
		kWhileKept,  // until it is made, or the record has lost it to a reset of its cell
		kNo,         // our own world's word back: this world has it
	};
	// a_owed: it changes something here (Record::Note). a_live: said just now, not again. a_friends: a friend said it in this
	// session, and it is said again after our load: the door may have been locked by a quest since it was as the record has it,
	// and only the friend's word opens it. a_inWorld: our player is in the world, so the record is this world's.
	[[nodiscard]] constexpr Wait Waits(bool a_owed, bool a_live, bool a_friends, bool a_inWorld)
	{
		return a_owed || a_live || !a_inWorld ? Wait::kYes : a_friends ? Wait::kWhileKept : Wait::kNo;
	}

	// The record and the decisions seen, kept in order: every one seen is taken before anything is noted, said or saved, so one
	// just seen is never overtaken, and none reaches the record of another world. Any thread.
	class Kept
	{
	public:
		struct Gone
		{
			ResetQueue::Reset          reset;
			std::vector<std::uint32_t> made;      // the references this world had words on
			std::size_t                owed = 0;  // words of a session this world never got
		};

		ResetQueue resets;

		// a_do with the record, up to date.
		template <class Do>
		auto With(Do a_do)
		{
			std::lock_guard guard{ lock };
			for (const auto& reset : resets.Take()) {
				Gone gone{ .reset = reset };
				if (reset.reset) {
					++seen;
					gone.made = record.ForgetMade(reset.cell);
				}
				if (reset.alone) {
					gone.owed = record.ForgetOwed(reset.cell);
				}
				if (!gone.made.empty() || gone.owed != 0) {
					forgotten.push_back(std::move(gone));
				}
			}
			return a_do(record);
		}

		// The group set a trigger area off (Record::NoteArea): kept by the game that hosts alone. A save opened outside a
		// session, or a friend's, is never changed by the session's areas.
		Record::Noted SetOff(bool a_hosting, std::uint32_t a_area, std::uint32_t a_cell, std::uint32_t a_resets = 0)
		{
			return a_hosting ? With([&](Record& a_record) { return a_record.NoteArea(a_area, a_cell, a_resets); }) : Record::Noted::kRefused;
		}
		// ... and those it is to wait for in its own world (Record::AreasNotHere): none in a game that does not host.
		[[nodiscard]] std::vector<std::uint32_t> AreasNotHere(bool a_hosting)
		{
			return a_hosting ? With([](Record& a_record) { return a_record.AreasNotHere(); }) : std::vector<std::uint32_t>{};
		}

		// The session's list of areas set off, heard in this game (Protocol::kTriggersDone).
		struct AreasHeard
		{
			std::vector<std::uint32_t> notHere;   // this world has not had them: its player's own walk starts each here alone
			std::uint32_t              full = 0;  // the first not kept, the first time there is no room (Noted::kFull)
		};
		// The host's game knows from its record which have started in its world; one that is not in it (the host loaded an older
		// save of the world) is kept as not had yet, for this world's gates are brought to the session's word too.
		[[nodiscard]] AreasHeard HeardAreas(bool a_hosting, const std::vector<std::uint32_t>& a_areas)
		{
			if (!a_hosting) {
				return { .notHere = a_areas };
			}
			return With([&](Record& a_record) {
				AreasHeard out;
				for (const auto ref : a_areas) {
					if (a_record.NoteArea(ref, 0) == Record::Noted::kFull) {
						out.full = ref;
					}
					if (const auto area = a_record.FindArea(ref); !area || area->cell == 0) {
						out.notHere.push_back(ref);
					}
				}
				return out;
			});
		}

		// Another world's record (a load), or none (a revert, a new game).
		void NewWorld(Record a_record = {})
		{
			std::lock_guard guard{ lock };
			resets.NewWorld();
			record = std::move(a_record);
			forgotten.clear();
			replaced = true;
		}

		// A load begins: the record of the world there is stays at hand, up to date, for the save's comes in its place (a revert,
		// then NewWorld) before it is known whether the load works.
		void BeforeLoad()
		{
			auto now = With([](Record& a_record) { return a_record; });
			std::lock_guard guard{ lock };
			before = std::move(now);
			replaced = false;
		}
		// It is over. One that failed leaves our player in the world before, if in any: its record is back, and nothing of the
		// save's stays. Whether it was put back.
		bool AfterLoad(bool a_worked)
		{
			std::lock_guard guard{ lock };
			auto            old = std::exchange(before, std::nullopt);
			if (a_worked || !old || !replaced) {
				return false;
			}
			resets.NewWorld();
			record = std::move(*old);
			forgotten.clear();
			return true;
		}

		// Those that took something with them since last asked, for the log.
		[[nodiscard]] std::vector<Gone> Forgotten()
		{
			std::lock_guard guard{ lock };
			return std::exchange(forgotten, {});
		}
		[[nodiscard]] std::uint64_t Seen()
		{
			std::lock_guard guard{ lock };
			return seen;
		}

	private:
		std::mutex        lock;
		Record            record;
		std::vector<Gone> forgotten;
		std::uint64_t     seen = 0;
		std::optional<Record> before;            // the world's before, while a load is on
		bool                  replaced = false;  // ... and its record was replaced meanwhile
	};
}
