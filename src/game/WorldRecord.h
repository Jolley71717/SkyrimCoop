#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// What this world remembers of its doors, locks, traps, claw doors and the trigger areas a group set off (docs/DESIGN.md, "The world's record"; the rules,
// free of the game, are src/game/WorldRecordRules.h). Kept all the time, in a session or alone, and in SKSE's co-save.
// When this game hosts, and after it loads, it tells the server (kHostRefs, kHostTraps), so a friend who joins later finds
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
	// The session's word on one this world does not have yet (not loaded here): kept for the next time it hosts, when this
	// game is the host. A friend's world keeps only what was made in it. False: the host's world has it so already, and there
	// is nothing to bring it to.
	bool Owe(const Protocol::RefState& a_state);
	bool Owe(const Protocol::Trap& a_trap);
	// A trap's word can't be made here: no longer owed.
	void CantMake(std::uint32_t a_trap);

	// A trigger area the group set off (docs/DESIGN.md, "Trigger areas"), kept when this game is the host: a_cell where it
	// started here too, 0 when it has not yet. A save opened outside a session, or a friend's, is never changed by it.
	void SetOff(std::uint32_t a_area, std::uint32_t a_cell);
	// The host's: those its save remembers that this world has not had yet. None in any other game.
	[[nodiscard]] std::vector<std::uint32_t> AreasNotHere();
	// The session's list, heard: those this world has not had. In the host's game its save's own are left out, and one it
	// lacks (an older save of this world) is kept from now on; any other game's save says nothing of them, so all.
	[[nodiscard]] std::vector<std::uint32_t> HeardAreas(const std::vector<std::uint32_t>& a_areas);

	// The host's game, from its welcome or a load until the server has heard which world it is in now: the session's words on
	// doors and traps are of the world before, and are not made.
	[[nodiscard]] bool OldWorld();
	// kHostWorld: the host's own come back, or (true) another player's game is told that the host is in another world.
	[[nodiscard]] bool Heard(const Protocol::HostWorld& a_msg);

	// The number of the world our game is in, kept in every save of it.
	[[nodiscard]] std::uint64_t Number();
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

	// A save was loaded: its record is told afresh.
	void AfterLoad();
	// A new game with no save loaded: nothing is remembered.
	void NewGame();

	inline constexpr std::uint32_t COSAVE_WORLD = 0x44574B53;  // "SKWD"
	inline constexpr std::uint32_t COSAVE_WORLD_VERSION = 2;  // WorldRecordRules::Record::VERSION; 1 is still read
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// Developer channel: `record` (counts), `record ref <ref hex>` (what is kept of one door or trap and its cell).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
