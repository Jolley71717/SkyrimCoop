#pragma once

#include "Protocol.h"
#include "game/LootRules.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace SKSE
{
	class SerializationInterface;
}

// Containers and loot in a session (docs/DESIGN.md, "Containers and loot"; the rules, free of the game, are
// src/game/LootRules.h). The game's own event says what our player moved (TESContainerChangedEvent: an item from a
// container or a body to our player, or from our player into one); each is read on the next frame, judged, and reported
// if it is the session's (kLoot). The server numbers every move it takes and passes it to every game; each game makes
// the others' moves in its own copy of the holder (at once when it is loaded, once it loads otherwise; a body's once it
// is dead here too), and keeps a ledger of the numbers its world holds, in its co-save, so a game that loads a save or
// joins again asks for the moves from there (kAskLoot) and makes the ones its world lacks. Its own made in a world a load
// has replaced are not made again: the save's chests and bags stand, and the others are told to take them back.
//
// From the tick (GameThread) and from SKSE's messages and co-save callbacks, all on the main thread: every entry point takes one lock over LootSync's state. The event sinks never take it:
// the container event's only queues, and the container menu's (on the UI's thread) only says which holder the menu
// shows, where no move is made until it shuts. The game writes made from the tick are counted when they are made off
// the main thread (`loot`: offmain=).
namespace LootSync
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// At kDataLoaded: the event sinks (our player's moves, the container menu's open and close) and the merchants'
	// chests. False when the game's event source is not there.
	bool Install();

	// The session let us in as a_playerId: what this world lacks of the session's moves is asked for (moves passed on
	// are held from now until that catch-up is done).
	void Welcomed(std::uint32_t a_playerId);

	// Once a tick while in a session and let in: reports our player's moves, sends a catch-up's ask, and makes the moves
	// that waited for their holder.
	void Frame(const SendFn& a_send);

	// From the session: its moves (kRemoteLoot), the end of a catch-up (kLootCaughtUp), and the answers to our moves it
	// did not take (kLootAnswer).
	void Heard(const Protocol::LootBatch& a_batch);
	void CaughtUp(const Protocol::LootCaughtUp& a_msg);

	// A friend's spawn is gone from its world (NpcSync heard it; its copyLock not held): the moves at its body are forgotten.
	void SpawnGone(const Protocol::NpcKey& a_spawn);
	// Its cell brought a levelled NPC back in this game, with its first things: what was noted of its last body is over.
	void NextLife(std::uint32_t a_ref);
	// Whether a_body, the copy of a_spawn that lies dead here, may be searched: it holds what the spawn's body held as a copy of it
	// lay here before, or none did (LootRules::SpawnBook). A lock of its own, so NpcSync may ask under copyLock.
	[[nodiscard]] bool BodyHolds(const Protocol::NpcKey& a_spawn, RE::Actor* a_body);
	// Friends' spawns more was moved at than is held for a copy placed again: a body of theirs is not placed again, as it would
	// hold what was taken (NpcSync's copyLock not held).
	[[nodiscard]] LootRules::SpawnBook::Cut BodiesCutShort();
	void Answered(const Protocol::LootBatch& a_batch);

	// A save was loaded (its co-save read first) or a new game started: the world's ledger is the save's (none for a new
	// game), and the moves it lacks are asked for again; in a session, moves passed on are held from now (the loading
	// screen still up), not from when the ask can go out. BeforeLoad names the save, as the game leaves the world for it.
	// a_worked false: the load failed, so there is no new world, and nothing changes.
	void BeforeLoad(std::string_view a_name);
	void AfterLoad(bool a_worked);

	// A save is about to be written (SKSE's kSaveGame, between frames), before NpcSync::BeforeSave takes the copies of
	// spawns out of it: our player's takes since the last frame are read now, so a take from a spawn's body is named by
	// the spawn while the copy is still here (the TLA+ spec KillLoot, finding F4). They go out with the next frame, and are
	// written into the save (COSAVE_OUT) and remembered by its name (LootRules::SaveBook), as the save holds them.
	void BeforeSave(std::string_view a_name);

	// Whether the session's moves this world lacks are asked for and not here yet.
	[[nodiscard]] bool CatchingUp();
	// Whether we are in a session and hold all it told of a_holder: nothing is asked for, or waits to be made there.
	[[nodiscard]] bool MayTell(RE::FormID a_holder);
	// What our player made came back to them out of a house's chest (LootEntry::back): the session is told.
	void HandedBack(const Protocol::LootEntry& a_move);
	// Whether our container menu shows a_holder now (its open event, or the UI asked): NpcSync keeps a spawn's body that
	// shows there (NpcRules::KeepsSpawnBody). Main thread.
	[[nodiscard]] bool MenuShows(RE::FormID a_holder);
	// Whether our container menu is open on a_holder now. Unlike MenuShows, not its last moves still to be read: those are read
	// in a session alone. Any lock may be held.
	[[nodiscard]] bool MenuOpenOn(RE::FormID a_holder);
	// a_holder goes from our world: the menu that shows it is locked and shut first. Main thread.
	void ShutMenuOn(RE::FormID a_holder);

	// The session ends, and friends' dead spawns go from our world next: what our player put into one and is theirs alone goes back
	// into their bag. Before NpcSync::Clear. Main thread.
	void BodiesGo();

	// The session ended. The ledger and the moves still waiting stay (they are this world's).
	void Clear();

	// Whether our player's put of a_item into a_holder would be the session's (reported, and made in every other game's
	// copy of the holder), as this game reads the two: WorldObjects asks it of a lent item a stand-in's run of a
	// mechanism's script put there, which the user's game reports as its own put (src/game/UseRules.h, LentWent).
	[[nodiscard]] bool SharesPut(std::uint32_t a_holder, std::uint32_t a_item);

	// A merchant's chest, a jail's: a holder whose things are never shared, wherever it is, known by its id alone. Any thread.
	[[nodiscard]] bool KeepsOwnThings(RE::FormID a_id);

	// The holder our player's container menu shows (0: none). Any thread but for the UI asked.
	[[nodiscard]] RE::FormID MenuHolder();
	// Whether moves of our player's wait to be read.
	[[nodiscard]] bool Unread();
	// Whether that menu came up since the last tick here: HouseChests::Opened is still to be told of it.
	[[nodiscard]] bool MenuUnread();
	// Each frame with no session: our player's moves are read all the same, for a house's chests alone (HouseChests).
	void Alone();
	// Whom a stack is marked as stolen from (0: nobody another game would know).
	[[nodiscard]] RE::FormID StolenFrom(RE::ExtraDataList* a_list);

	// The co-save: the ledger (the log's id and the first number this world lacks) and the moves still waiting for their
	// holder. Read before kPostLoadGame; a load whose save has none starts this world with no ledger.
	inline constexpr std::uint32_t COSAVE_LOOT = 0x544C4B53;  // "SKLT"; its layout and version: common/LootWaitRecord.h
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// A script puts everything our player carries in a_holder (Keeps hears the script engine's RemoveAllItems, before it
	// runs): a container is each player's own from then on (LootRules::KeptBook), kept in a co-save record of its own.
	// Any thread.
	void TookAll(RE::TESObjectREFR* a_holder);
	// The house each waiting move's chest is in (LootRules::MoveHouse), written right after COSAVE_LOOT and read after it.
	inline constexpr std::uint32_t COSAVE_HOUSES = 0x484C4B53;  // "SKLH"
	inline constexpr std::uint32_t COSAVE_HOUSES_VERSION = 1;
	void ReadCoSaveHouses(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// Which life of its holder each waiting move is of, after it too: an older version passes over it.
	inline constexpr std::uint32_t COSAVE_LIVES = 0x4C4C4B53;  // "SKLL"
	void ReadCoSaveLives(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	inline constexpr std::uint32_t COSAVE_OUT = 0x4F4C4B53;  // "SKLO"; its layout and version: common/LootSaveRecord.h
	void ReadCoSaveOut(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);

	// The moves of what players made, out of the lists above so an older version never makes plain things of them: of what waits, and
	// of ours on their way. Their layout and version: common/LootMarksRecord.h
	inline constexpr std::uint32_t COSAVE_MARKED = 0x4D4C4B53;      // "SKLM"
	inline constexpr std::uint32_t COSAVE_OUT_MARKED = 0x4E4C4B53;  // "SKLN"
	void ReadCoSaveMarked(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void ReadCoSaveOutMarked(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);

	inline constexpr std::uint32_t COSAVE_KEPT = 0x434B4B53;  // "SKKC"
	inline constexpr std::uint32_t COSAVE_KEPT_VERSION = 1;
	void WriteKept(SKSE::SerializationInterface* a_intf);
	void ReadKept(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);

	// The kind of an item as the loot rules judge it (kOther: nothing a player carries), and its name in the dev lines.
	// Quest rewards (QuestRewards.cpp) judge items by it too.
	[[nodiscard]] LootRules::ItemKind KindOf(const RE::TESForm* a_form);
	[[nodiscard]] const char*         KindName(LootRules::ItemKind a_kind);

	// Developer channel: `loot` (one line of counts), `loot near [radius]` (the holders near our player: containers and
	// bodies, and living actors as kind=npc), `loot inv <hex>` (what a reference holds, each item's plain count and
	// scope), `loot take <holder> <item> <n>` and `loot put <holder> <item> <n>` (our player takes or puts as the
	// container menu does), `loot find <book|key|weapon|misc>` (a playable item of that kind of the base game, for the
	// rig: both games find the same).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
