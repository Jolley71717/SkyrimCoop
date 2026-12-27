#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// What this world remembers of its doors, locks, traps, claw doors, the trigger areas a group set off and the pieces uses switched or moved (docs/DESIGN.md, "The world's record"; the rules,
// free of the game, are src/game/WorldRecordRules.h). Kept all the time, in a session or alone, and in SKSE's co-save.
// When this game hosts, and after it loads, it tells the server (kHostRefs, kHostTraps, kHostMarks), so a friend who joins later finds
// them as they are here, those changed before this session too. What stands in a cell the game puts back as it was made
// goes from the record as it does (the game's own decision, watched as a cell comes in).
//
// WorldObjects and Traps say what happens here. One lock of its own, never held while another module is called.
namespace WorldRecord
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// At kDataLoaded: the hook on the game's decision to reset a cell. Without it nothing is told to a session (said in the
	// log): a door closed again by a reset would be opened in every game.
	void Install();

	// The cell a reference stands in: 0 when none, or none another game or a later run could name (a runtime cell). An outdoor
	// reference the worldspace itself holds is given the cell its place is in, if that is in memory.
	[[nodiscard]] std::uint32_t CellOf(const RE::TESObjectREFR* a_ref);

	// A door or trap reads so in this world now (a change made here, or a word of the session made here).
	void Made(const Protocol::RefState& a_state);
	void Made(const Protocol::Trap& a_trap);
	void Made(const Protocol::UseMark& a_mark);
	// The session's word on one this world does not have yet (not loaded here): kept for the next time it hosts, when this
	// game is the host. A friend's world keeps only what was made in it. False: the host's world has it so already, and there
	// is nothing to bring it to.
	// a_live: a friend said it just now, not the session again.
	bool Owe(const Protocol::RefState& a_state, bool a_live);
	bool Owe(const Protocol::Trap& a_trap, bool a_live);
	// Whether the host's record has a word on that door still (a reset of its cell takes it). True in any other game.
	[[nodiscard]] bool Keeps(std::uint32_t a_door);
	void Owe(const Protocol::UseMark& a_mark);
	// How a puzzle's things stand (docs/DESIGN.md, "Puzzles"): here now; as the session said and this world doesn't yet (false: the
	// host's world has it so); and one that can't be made here.
	void Made(const Protocol::PuzzleGroup& a_group);
	void Owe(const Protocol::PuzzleGroup& a_group);
	bool PuzzleStood(const Protocol::PuzzlePart& a_part);  // one thing of it, whatever has moved it since but a use
	void DropPuzzle(std::uint32_t a_ref);
	void PuzzleUsed(std::uint32_t a_ref);  // by anyone: what was kept of its group waits for the word that follows
	void PuzzleMoved(const Protocol::PuzzlePart& a_part);  // with no use: how it stood is remembered no more
	void DropPuzzles();                    // every one, as they are no longer kept (PuzzleStates::Keeps)
	// A trap's word can't be made here: no longer owed.
	void CantMake(std::uint32_t a_trap);
	// ... or those parts of a piece a use moved: can't be made here, or are a quest's now.
	void Drop(const Protocol::UseMark& a_parts);
	// The parts of a session's word on a piece that are so in this world already, by its record: an animation played last is
	// not played again, and (the host's own world alone) one switched so is not switched again after a reset.
	[[nodiscard]] Protocol::UseMark Has(const Protocol::UseMark& a_mark);
	// The kept pieces of the cells loaded here, to be read again: their state in this world by its record. A friend's record
	// may be older than the session, so in a friend's game it says no `on`.
	[[nodiscard]] std::vector<Protocol::UseMark> PiecesHere();

	// A trigger area the group set off (docs/DESIGN.md, "Trigger areas"), kept when this game is the host: a_cell where it
	// started here too, 0 when it has not yet. A save opened outside a session, or a friend's, is never changed by it.
	void SetOff(std::uint32_t a_area, std::uint32_t a_cell);
	// The host's: those its save remembers that this world has not had yet. None in any other game.
	[[nodiscard]] std::vector<std::uint32_t> AreasNotHere();
	// The session's list, heard: those this world has not had. In the host's game its save's own are left out, and one it
	// lacks (an older save of this world) is kept from now on; any other game's save says nothing of them, so all.
	[[nodiscard]] std::vector<std::uint32_t> HeardAreas(const std::vector<std::uint32_t>& a_areas);

	// The host's game, from its welcome or a load until the server has heard which world it is in now: the session's words on
	// doors and traps are of the world before, and are not made (WorldRecordRules::WorldHold).
	[[nodiscard]] bool OldWorld();
	// Whether our game hosts the session.
	[[nodiscard]] bool Hosts();
	// ... and that was another world, not another save of this one: they are never made in it (OldWords.h).
	[[nodiscard]] bool AnotherWorld();
	// kHostWorld: the host's own come back, or (true) another player's game is told that the host is in another world.
	[[nodiscard]] bool Heard(const Protocol::HostWorld& a_msg);

	// The number of the world our game is in, kept in every save of it, given now if it had none.
	[[nodiscard]] std::uint64_t World();
	// ... and the one the save loaded last says itself: 0 when it says none, or its record can't be read.
	[[nodiscard]] std::uint64_t SaidNumber();
	// A save is about to load: none said yet, whether or not a revert comes or its co-save is there.
	void ForgetSaid();

	void Welcomed(bool a_host);
	void Clear();
	// Once a tick while in a session and let in, before WorldObjects and Traps: the host's record said, each cell of it once
	// it is known to be as it was left.
	void Frame(const SendFn& a_send);

	// Every tick, in a session or not, first of the world's: the resets seen on the loader's thread are taken.
	void Tick();

	// SKSE's kPreLoadGame: this world's record is kept at hand until the load has worked.
	void BeforeLoad();
	// A load is over: the record is told afresh. a_worked: a save is in, else the world's record and number stay as they were
	// before it. a_otherCharacter: it is known to be another character's (HostWorld.h), and a_session: a session is on; both
	// count only for a save that has no number. True: our game hosts and this is another world than the one before.
	[[nodiscard]] bool AfterLoad(bool a_worked, bool a_otherCharacter, bool a_session);
	// A new game with no save loaded: nothing is remembered. True: our game hosts.
	[[nodiscard]] bool NewGame();

	inline constexpr std::uint32_t COSAVE_WORLD = 0x44574B53;  // "SKWD"
	inline constexpr std::uint32_t COSAVE_WORLD_VERSION = 4;  // WorldRecordRules::Record::VERSION; versions 1 to 3 are read too, and 3 is written while there is no puzzle
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// Developer channel: `record` (counts), `record ref <ref hex>` (what is kept of one door, trap or piece a use moved, and its cell),
	// `record world [new | none]` (this world's number; a new one, for a lane's second world; none in the next save, as in one
	// from before there was a number).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
