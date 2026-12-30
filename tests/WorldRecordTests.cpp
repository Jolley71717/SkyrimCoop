#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/OpeningRules.h"
#include "game/TriggerRules.h"
#include "game/WorldRecordRules.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

// The world's record (docs/DESIGN.md): what a world remembers of its doors and traps (src/game/WorldRecordRules.h), the
// messages the host's game says it with (common/Protocol.h, FormTranslate.h) and what the server makes of them
// (common/RefBook.h, TrapBook.h, Server.cpp). What reads the game itself (src/game/WorldRecord.cpp) is tested in a game only.

using namespace WorldRecordRules;

namespace
{
	using MT = Protocol::MessageType;

	constexpr std::uint8_t  Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }
	constexpr std::uint32_t CELL = 0x00013A7C;
	constexpr std::uint32_t OTHER_CELL = 0x00013A7D;
	constexpr std::uint32_t WIRE = 0x0006A4F5;
	constexpr std::uint64_t HOST = 0x4057;

	RefState Door(std::uint32_t a_ref, std::uint8_t a_open, std::uint32_t a_cell = CELL, std::uint8_t a_locked = RefState::kUnknown)
	{
		return RefState{ .refId = a_ref, .open = a_open, .locked = a_locked, .cell = a_cell };
	}
	Trap Wire(std::uint32_t a_ref, std::uint32_t a_cell = CELL)
	{
		return Trap{ .ref = a_ref, .base = WIRE, .kind = TrapKind::kTripwire, .phase = Trap::kFired, .cell = a_cell };
	}
	ResetQueue::Reset Reset(std::uint32_t a_cell, std::uint32_t a_hour)
	{
		return { .cell = a_cell, .hour = a_hour };
	}
	std::optional<std::uint32_t> Same(std::uint32_t a_id) { return a_id; }
	bool                         All(std::uint32_t) { return true; }

	std::vector<RefState> Doors(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<RefState> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kRemoteRefState) {
				out.push_back(MUST(Protocol::DecodeRefState(packet)));
			}
		}
		return out;
	}
	std::vector<Protocol::TrapBatch> TrapsIn(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<Protocol::TrapBatch> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kRemoteTraps) {
				out.push_back(MUST(Protocol::DecodeTrapBatch(packet)));
			}
		}
		return out;
	}
	std::vector<std::uint8_t> HostTraps(std::vector<Trap> a_traps)
	{
		return Protocol::Encode(Protocol::TrapBatch{ .entries = std::move(a_traps) }, MT::kHostTraps);
	}
	Server::Options Hosted()
	{
		Server::Options options;
		options.hostIdentity = HOST;
		return options;
	}
}

// ---- the record ---------------------------------------------------------------------------------------------------

TEST("world record: the last word on each door and trap stands, its parts merged, and is said oldest first")
{
	Record record;
	record.Note(Door(0x10, RefState::kYes));
	record.Note(Door(0x11, RefState::kNo));
	record.Note(Door(0x10, RefState::kUnknown, 0, RefState::kNo));  // unlocked: still open, still in its cell
	record.Note(Wire(0x20));
	const auto said = record.Tell(All);
	REQUIRE(said.doors.size() == 2);
	CHECK(said.doors[0].refId == 0x11);
	CHECK(said.doors[1].refId == 0x10);
	CHECK(said.doors[1].open == RefState::kYes);
	CHECK(said.doors[1].locked == RefState::kNo);
	CHECK(said.doors[1].cell == CELL);
	REQUIRE(said.traps.size() == 1);
	CHECK(said.traps[0] == Wire(0x20));
	CHECK(said.owedDoors.empty());
	CHECK(said.owedTraps.empty());
}

TEST("world record: nothing is kept of a runtime reference, none at all, or a word that says nothing; no player is kept")
{
	Record record;
	record.Note(Door(0, RefState::kYes));
	record.Note(Door(0xFF000812, RefState::kYes));
	record.Note(Door(0x10, RefState::kUnknown));
	record.Note(Wire(0xFF000813));
	auto noBase = Wire(0x21);
	noBase.base = 0;
	record.Note(noBase);
	CHECK(record.Empty());
	auto door = Door(0x10, RefState::kYes);
	door.playerId = 7;
	auto wire = Wire(0x20);
	wire.playerId = 7;
	record.Note(door);
	record.Note(wire);
	CHECK(MUST(record.FindDoor(0x10)).state.playerId == 0);
	CHECK(MUST(record.FindTrap(0x20)).trap.playerId == 0);
}

TEST("world record: a word this world does not have yet is owed until it is made here")
{
	Record record;
	record.Note(Door(0x10, RefState::kYes), true);
	record.Note(Wire(0x20), true);
	record.Note(Wire(0x21), true);
	CHECK(record.Owed() == 3);
	auto said = record.Tell(All);
	CHECK(said.doors.size() == 1);
	CHECK(said.owedDoors.size() == 1);
	CHECK(said.owedTraps.size() == 2);
	record.Note(Door(0x10, RefState::kYes, 0));
	record.Note(Wire(0x20, 0));  // made, its cell not said again
	record.DropOwedTrap(0x20);   // made: stays
	record.DropOwedTrap(0x21);
	CHECK(record.Owed() == 0);
	REQUIRE(record.Traps() == 1);
	CHECK(MUST(record.FindTrap(0x20)).trap.cell == CELL);
}

TEST("world record: what this world has already is not owed when the session says it again: it stands alone, and goes with a reset")
{
	// The server says the host's own doors back to it as it begins to host, wherever they are.
	Record record;
	record.world = 7;
	record.Note(Door(0x10, RefState::kYes, CELL, RefState::kNo));
	record.Note(Wire(0x20));
	CHECK(!record.Note(Door(0x10, RefState::kYes, CELL, RefState::kNo), true));  // nothing to bring this world to
	CHECK(!record.Note(Door(0x10, RefState::kYes, 0), true));                    // a part of it, its cell not named
	CHECK(!record.Note(Wire(0x20), true));
	CHECK(record.Owed() == 0u);
	// Our player comes there alone: both still stand, for the next one who joins.
	auto alone = record;
	CHECK(alone.ForgetOwed(CELL) == 0u);
	CHECK(alone.Tell(All).doors.size() == 1u);
	CHECK(alone.Tell(All).traps.size() == 1u);
	// The game puts the cell back: neither is made again.
	auto reset = record;
	CHECK((reset.ForgetMade(CELL) == std::vector<std::uint32_t>{ 0x10, 0x20 }));
	CHECK(reset.Empty());
	// A word that changes something is owed as before, and said again it still is.
	for (int i = 0; i < 2; ++i) {
		CHECK(record.Note(Door(0x10, RefState::kNo), true));
		CHECK(record.Note(Trap{ .ref = 0x20, .base = WIRE, .kind = TrapKind::kTripwire, .phase = Trap::kDisarmed, .cell = CELL }, true));
		CHECK(record.Owed() == 2u);
	}
	// One kept with no cell learns it from the session's word.
	Record bare;
	bare.Note(Door(0x11, RefState::kYes, 0));
	bare.Note(Door(0x11, RefState::kYes, CELL), true);
	CHECK(bare.Owed() == 0u);
	CHECK((bare.ForgetMade(CELL) == std::vector<std::uint32_t>{ 0x11 }));
}

TEST("world record: a friend's word of a moment ago outlives the reset its cell is due, though this world had it so already")
{
	// The door stands open and the trap spent in this world, in a cell that will be put back as it is next entered.
	const auto run = [](bool a_newer) {
		Record record;
		record.world = 7;
		record.Note(Door(0x10, RefState::kYes));
		record.Note(Wire(0x20));
		CHECK(record.Note(Door(0x10, RefState::kYes), true, a_newer) == a_newer);
		CHECK(record.Note(Wire(0x20), true, a_newer) == a_newer);
		CHECK(record.Owed() == (a_newer ? 2u : 0u));
		const auto gone = record.ForgetMade(CELL);  // what the server is told to forget too
		return std::pair{ gone.size(), record.Doors() + record.Traps() };
	};
	CHECK((run(true) == std::pair{ std::size_t{ 0 }, std::size_t{ 2 } }));
	CHECK((run(false) == std::pair{ std::size_t{ 2 }, std::size_t{ 0 } }));
}

TEST("world record: our own world's word back does not wait to be made; one that changes something, or a friend's, does")
{
	CHECK(Waits(true, false, false, true) == Wait::kYes);
	CHECK(Waits(false, true, false, true) == Wait::kYes);        // said just now
	CHECK(Waits(false, false, false, false) == Wait::kYes);      // no world yet: the record is not this one's
	CHECK(Waits(false, false, false, true) == Wait::kNo);
	CHECK(Waits(false, false, true, true) == Wait::kWhileKept);  // a friend opened what a quest had locked, and we loaded
}

TEST("world record: what a loaded save owes this world only opens and unlocks; what this world has itself stays whole")
{
	Record record;
	record.world = 7;
	record.Note(Door(0x10, RefState::kNo, CELL, RefState::kYes), true);
	record.Note(Door(0x11, RefState::kNo, CELL, RefState::kNo), true);
	record.Note(Door(0x12, RefState::kNo, CELL, RefState::kYes));
	record.OnlyOpens();
	CHECK(!record.FindDoor(0x10));
	const auto& unlocked = MUST(record.FindDoor(0x11));
	CHECK(unlocked.owed);
	CHECK(unlocked.state.open == RefState::kUnknown);
	CHECK(unlocked.state.locked == RefState::kNo);
	const auto& ours = MUST(record.FindDoor(0x12));
	CHECK(ours.state.open == RefState::kNo);
	CHECK(ours.state.locked == RefState::kYes);
}

TEST("world record: past its most the entry said longest ago is forgotten, never the new one")
{
	Record record;
	for (std::uint32_t i = 0; i < Record::MAX; ++i) {
		record.Note(Door(0x1000 + i, RefState::kYes));
	}
	record.Note(Door(0x1000, RefState::kNo));  // said again: no longer the oldest
	record.Note(Door(0x9000, RefState::kYes));
	CHECK(record.Doors() == Record::MAX);
	CHECK(record.FindDoor(0x9000));
	CHECK(record.FindDoor(0x1000));
	CHECK(!record.FindDoor(0x1001));
}

TEST("world record: only what stands in a cell still as it was left is said, and nothing of an unknown cell")
{
	Record record;
	record.Note(Door(0x10, RefState::kYes));
	record.Note(Door(0x11, RefState::kYes, OTHER_CELL));
	record.Note(Door(0x12, RefState::kYes, 0));
	record.Note(Wire(0x20, OTHER_CELL));
	record.Note(Wire(0x21, 0));
	const auto said = record.Tell([](std::uint32_t a_cell) { return a_cell == CELL; });
	REQUIRE(said.doors.size() == 1);
	CHECK(said.doors[0].refId == 0x10);
	CHECK(said.traps.empty());
	CHECK(said.kept == 4);
	CHECK(record.Tell(All).doors.size() == 2);  // never one of no known cell
	CHECK(record.Tell(All).traps.size() == 1);
	auto cells = record.CellsNamed();
	std::ranges::sort(cells);
	CHECK((cells == std::vector<std::uint32_t>{ CELL, OTHER_CELL }));
	CHECK(record.ForgetMade(OTHER_CELL).size() == 2);
	CHECK(!record.FindDoor(0x11));
	CHECK(record.FindDoor(0x10));
}

TEST("world record: saved and loaded it is the same, by the load order as it is now")
{
	Record record;
	record.world = 0x1122334455667788;
	record.Note(Door(0x01000010, RefState::kYes, CELL, RefState::kNo));
	record.Note(Door(0x02000011, RefState::kNo));                      // its plugin is gone
	record.Note(Door(0x00000012, RefState::kNo, 0x02000099), true);    // its cell's is
	record.Note(Wire(0x01000020), true);
	record.Note(Wire(0x02000021));
	const auto bytes = record.Save();
	CHECK(bytes.size() == 28 + 3 * Record::DOOR_BYTES + 2 * Record::TRAP_BYTES);
	const auto moved = Record::Load(bytes, [](std::uint32_t a_id) -> std::optional<std::uint32_t> {
		switch (a_id >> 24) {
		case 0:
			return a_id;
		case 1:
			return a_id + 0x04000000;
		default:
			return std::nullopt;
		}
	});
	REQUIRE(moved);
	CHECK(moved->world == 0x1122334455667788);
	CHECK(moved->Doors() == 2);
	CHECK(moved->Traps() == 1);
	REQUIRE(moved->FindDoor(0x05000010));
	CHECK(moved->FindDoor(0x05000010)->state.locked == RefState::kNo);
	CHECK(!moved->FindDoor(0x05000010)->owed);
	REQUIRE(moved->FindDoor(0x12));
	CHECK(moved->FindDoor(0x12)->state.cell == 0);
	CHECK(moved->FindDoor(0x12)->owed);
	REQUIRE(moved->FindTrap(0x05000020));
	CHECK(moved->FindTrap(0x05000020)->owed);
	const auto same = Record::Load(bytes, Same);
	REQUIRE(same);
	CHECK(same->Save() == bytes);
}

TEST("world record: one cut short, too long, too many or with a word no game says is not read at all")
{
	Record record;
	record.world = 7;
	record.Note(Door(0x10, RefState::kYes));
	record.Note(Wire(0x20));
	const auto bytes = record.Save();
	for (std::size_t length = 0; length < bytes.size(); ++length) {
		CHECK(!Record::Load(std::span{ bytes }.first(length), Same));
	}
	auto longer = bytes;
	longer.push_back(0);
	CHECK(!Record::Load(longer, Same));
	const auto with = [&](std::size_t a_at, std::uint8_t a_value) {
		auto bad = bytes;
		bad[a_at] = a_value;
		return Record::Load(bad, Same).has_value();
	};
	CHECK(!with(10, 1));    // 65537 doors
	CHECK(!with(20, 3));   // an open state past unknown
	CHECK(!with(22, 9));   // a lock level there is not
	CHECK(!with(23, 2));   // owed or not, nothing else
	CHECK(!with(40, 99));  // a trap kind there is not
	CHECK(!with(42, 2));
	CHECK(with(23, 1));
	CHECK(!with(0, 0));  // no world at all
	Record none;
	none.world = 7;
	CHECK(Record::Load(none.Save(), Same));
}

// ---- the trigger areas the group set off -------------------------------------------------------------------------------

TEST("world record: the areas set off are saved, by the load order as it is now, and one a game lacks is left out")
{
	Record record;
	record.world = 7;
	record.Note(Door(0x10, RefState::kYes));
	CHECK(record.NoteArea(0x01000030, CELL) == Record::Noted::kNew);
	CHECK(record.NoteArea(0x02000031, CELL) == Record::Noted::kNew);        // its plugin is gone
	CHECK(record.NoteArea(0x00000032, 0) == Record::Noted::kNew);           // not started here yet
	CHECK(record.NoteArea(0x00000033, 0x02000099) == Record::Noted::kNew);  // its cell's plugin is
	CHECK(record.NoteArea(0, CELL) == Record::Noted::kRefused);
	CHECK(record.NoteArea(0xFF000812, CELL) == Record::Noted::kRefused);
	const auto bytes = record.Save();
	CHECK(bytes.size() == 28 + Record::DOOR_BYTES + 4 * Record::AREA_BYTES);
	const auto same = Record::Load(bytes, Same);
	REQUIRE(same);
	CHECK(same->Save() == bytes);
	CHECK(same->Areas() == 4);
	const auto moved = Record::Load(bytes, [](std::uint32_t a_id) -> std::optional<std::uint32_t> {
		switch (a_id >> 24) {
		case 0:
			return a_id;
		case 1:
			return a_id + 0x04000000;
		default:
			return std::nullopt;
		}
	});
	REQUIRE(moved);
	const auto known = [](std::uint32_t) { return Fate::kStands; };
	CHECK((moved->TellAreas(known) == std::vector<std::uint32_t>{ 0x05000030, 0x32, 0x33 }));  // the oldest first
	CHECK(!moved->FindArea(0x01000030));  // the number another plugin's area may have now
	CHECK(MUST(moved->FindArea(0x05000030)).cell == CELL);
	CHECK((moved->AreasNotHere() == std::vector<std::uint32_t>{ 0x32, 0x33 }));
}

TEST("world record: a save from before the areas were kept knows of none, and its doors and traps are read all the same")
{
	Record record;
	record.world = 7;
	record.Note(Door(0x10, RefState::kYes));
	record.Note(Wire(0x20));
	auto old = record.Save();
	old.resize(old.size() - 12);  // version 1 ended with its traps
	const auto loaded = Record::Load(old, Same, 1);
	REQUIRE(loaded);
	CHECK(loaded->Doors() == 1);
	CHECK(loaded->Traps() == 1);
	CHECK(loaded->Areas() == 0);
	CHECK(!Record::Load(old, Same));                      // read as today's it is cut short
	CHECK(!Record::Load(record.Save(), Same, 1));         // and today's is no version 1
	CHECK(!Record::Load(record.Save(), Same, 0));
	CHECK(!Record::Load(record.Save(), Same, Record::VERSION + 1));
}

TEST("world record: an older save's list is shorter; what the session has besides is kept as not had here yet")
{
	Kept kept;
	kept.With([](Record& a_record) {
		a_record.world = 7;
		a_record.NoteArea(0x30, CELL);
	});
	const auto older = kept.With([](Record& a_record) { return a_record.Save(); });
	kept.With([](Record& a_record) { a_record.NoteArea(0x31, CELL); });
	kept.NewWorld(MUST(Record::Load(older, Same)));  // loaded again
	const auto stands = [](std::uint32_t) { return Fate::kStands; };
	CHECK((kept.With([&](Record& a_record) { return a_record.TellAreas(stands); }) == std::vector<std::uint32_t>{ 0x30 }));
	CHECK((kept.HeardAreas(true, { 0x30, 0x31 }).notHere == std::vector<std::uint32_t>{ 0x31 }));  // the session's list
	CHECK(kept.With([](Record& a_record) { return MUST(a_record.FindArea(0x30)).cell; }) == CELL);
	CHECK((kept.AreasNotHere(true) == std::vector<std::uint32_t>{ 0x31 }));  // and the next save says it
	CHECK(kept.SetOff(true, 0x31, CELL) == Record::Noted::kKnown);           // our player walked in
	CHECK(kept.HeardAreas(true, { 0x30, 0x31 }).notHere.empty());
	// The gate such an area opened after the save: the save knows nothing of it, or has it shut, so the session's word waits
	// to be made here, both times it is said.
	for (const bool shut : { false, true }) {
		Record behind;
		if (shut) {
			behind.Note(Door(0x10, RefState::kNo));
		}
		CHECK(behind.Note(Door(0x10, RefState::kYes), true));
		CHECK(behind.Note(Door(0x10, RefState::kYes), true));
		CHECK(behind.Owed() == 1u);
	}
	kept.NewWorld();  // another character, or a new game
	CHECK(kept.With([](Record& a_record) { return a_record.Areas(); }) == 0);
}

TEST("world record: a save opened outside a session, or in a friend's game, is never changed by the session's areas")
{
	Kept kept;
	Record saved;
	saved.world = 7;
	saved.NoteArea(0x30, CELL);
	saved.NoteArea(0x31, 0);
	const auto bytes = saved.Save();
	kept.NewWorld(MUST(Record::Load(bytes, Same)));
	const auto now = [&] { return kept.With([](Record& a_record) { return a_record.Save(); }); };
	CHECK(kept.SetOff(false, 0x32, CELL) == Record::Noted::kRefused);
	CHECK(kept.SetOff(false, 0x31, CELL) == Record::Noted::kRefused);
	CHECK(kept.AreasNotHere(false).empty());  // our player's walk alone is one as in any game
	CHECK((kept.HeardAreas(false, { 0x30, 0x33 }).notHere == std::vector<std::uint32_t>{ 0x30, 0x33 }));  // a friend's save says nothing of them
	kept.resets.Push({ .cell = CELL, .hour = 500, .reset = false, .alone = true }, kept.resets.World());  // the cell came in, no session
	CHECK(now() == bytes);
	CHECK((kept.AreasNotHere(true) == std::vector<std::uint32_t>{ 0x31 }));
	CHECK(kept.SetOff(true, 0x31, CELL) == Record::Noted::kKnown);
	CHECK(kept.AreasNotHere(true).empty());
	CHECK(now() != bytes);
}

TEST("world record: past their most no area is added, which is said once, and a list too long is not read")
{
	Record record;
	record.world = 7;
	for (std::uint32_t i = 0; i < Record::MAX_AREAS; ++i) {
		REQUIRE(record.NoteArea(0x1000 + i, CELL) == Record::Noted::kNew);
	}
	CHECK(record.NoteArea(0x9000, CELL) == Record::Noted::kFull);  // the one the log names
	CHECK(record.NoteArea(0x9001, CELL) == Record::Noted::kStillFull);
	CHECK(record.NoteArea(0x1000, OTHER_CELL) == Record::Noted::kKnown);
	CHECK(record.Areas() == Record::MAX_AREAS);
	CHECK(!record.FindArea(0x9000));
	Kept full;
	full.With([&](Record& a_record) {
		for (std::uint32_t i = 0; i < Record::MAX_AREAS; ++i) {
			a_record.NoteArea(0x1000 + i, CELL);
		}
	});
	const auto heard = full.HeardAreas(true, { 0x1000, 0x9000, 0x9001 });
	CHECK((heard.notHere == std::vector<std::uint32_t>{ 0x9000, 0x9001 }));  // waited for all the same
	CHECK(heard.full == 0x9000);
	CHECK(full.HeardAreas(true, { 0x9000 }).full == 0);  // said once
	const auto bytes = record.Save();
	CHECK(bytes.size() <= Record::MAX_BYTES);
	REQUIRE(Record::Load(bytes, Same));
	Record none;
	none.world = 7;
	auto tooMany = none.Save();
	tooMany[tooMany.size() - 7] = 0x21;  // 8448 of them, ahead of the count of pieces
	tooMany.insert(tooMany.end() - 4, 0x2100 * Record::AREA_BYTES, 1);
	CHECK(!Record::Load(tooMany, Same));
}

TEST("world record: an area started here goes with its cell's reset, one owed to this world stays until it has started")
{
	Record record;
	record.NoteArea(0x30, CELL);
	record.NoteArea(0x31, OTHER_CELL);
	record.NoteArea(0x32, 0);
	record.NoteArea(0x31, 0);  // a friend walked in again with the host away: it had started here all the same
	CHECK(MUST(record.FindArea(0x31)).cell == OTHER_CELL);
	// Walked into again where the cell is to be put back: newer than that reset, which leaves it.
	Record again;
	again.NoteArea(0x30, CELL);
	again.NoteArea(0x31, CELL);
	CHECK(again.NoteArea(0x30, 0, CELL) == Record::Noted::kKnown);
	CHECK(again.NoteArea(0x31, 0, OTHER_CELL) == Record::Noted::kKnown);  // another cell's reset is none of its
	CHECK((again.AreasNotHere() == std::vector<std::uint32_t>{ 0x30 }));
	CHECK((again.ForgetMade(CELL) == std::vector<std::uint32_t>{ 0x31 }));
	CHECK(again.FindArea(0x30));
	// One in a cell the game will put back is not told: it may start again there, for everyone.
	CHECK((record.TellAreas([](std::uint32_t a_cell) { return a_cell == CELL ? Fate::kResets : Fate::kUnknown; }) == std::vector<std::uint32_t>{ 0x31, 0x32 }));
	CHECK((record.ForgetMade(CELL) == std::vector<std::uint32_t>{ 0x30 }));
	CHECK(record.ForgetMade(0).empty());
	CHECK(record.ForgetOwed(OTHER_CELL) == 0);  // our player alone in a cell changes none of them
	CHECK(record.Areas() == 2);
	record.NoteArea(0x32, CELL);  // our player walked in later
	CHECK(record.AreasNotHere().empty());
	CHECK(!record.Empty());
	record.Clear();
	CHECK(record.Empty());
}

TEST("server: a friend's walk into an area the host's save has done shuts no gate that save opened")
{
	// The host's group opened a gate by an area in an earlier session, and saved. A friend with a save of their own, where
	// nobody walked in, joins now and walks into it: said, it would run the host's own script, which flips the gate shut.
	const auto run = [](bool a_remembered) {
		Record record;
		record.world = 7;
		if (a_remembered) {
			record.NoteArea(0x30, CELL);
		}
		const auto loaded = Record::Load(record.Save(), Same);
		REQUIRE(loaded);
		Fixture f{ Hosted() };
		f.fake->SetLocal(1);
		REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
		f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
		for (auto& packet : Protocol::TriggerBatches(loaded->TellAreas([](std::uint32_t) { return Fate::kStands; }), MT::kHostTriggers)) {
			f.fake->Deliver(1, std::move(packet));
		}
		REQUIRE(!f.fake->TakeThrough(1, Type(MT::kQuestReset)).empty());
		REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
		f.fake->Deliver(2, Protocol::Writer{ MT::kAskTriggers }.Data());
		f.fake->Deliver(1, Protocol::Encode(Door(0x99, RefState::kYes)));  // a word after it, to know the list was sent
		TriggerRules::Walks bo;
		for (const auto& packet : f.fake->TakeThrough(2, Type(MT::kRemoteRefState))) {
			if (const auto done = Protocol::DecodeTriggersDone(packet)) {
				for (const auto ref : done->refs) {
					bo.Missed(ref);
				}
			}
		}
		bool open = true;  // in the host's world
		if (bo.Ours(0x30, TriggerRules::Clock::now()) == TriggerRules::Walk::kSay) {
			f.fake->Deliver(2, Protocol::Encode(Protocol::Activation{ .refId = 0x30, .seq = 1, .kind = Protocol::Activation::kTrigger }));
			REQUIRE(f.fake->WaitFor(1, Type(MT::kRemoteActivate)));
			open = !open;  // the host's script, run by the friend's word
		}
		return open;
	};
	CHECK(run(true));
	CHECK(!run(false));  // what the list is for
}

TEST("server: the host's remembered areas go to the friends here, only the host's are taken, and one put back is forgotten")
{
	auto options = Hosted();
	options.maxPlayers = 5;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto say = [](std::vector<std::uint32_t> a_refs) { return Protocol::Encode(Protocol::TriggersDone{ .refs = std::move(a_refs) }, MT::kHostTriggers); };
	f.fake->Deliver(2, say({ 0x77 }));  // a friend's world is not the session's
	f.fake->Deliver(1, say({ 0x30, 0x31 }));
	const auto heard = f.fake->WaitFor(2, Type(MT::kTriggersDone));
	REQUIRE(heard);
	CHECK((MUST(Protocol::DecodeTriggersDone(*heard)).refs == std::vector<std::uint32_t>{ 0x30, 0x31 }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostForgot{ { 0x30 } }));
	f.fake->Deliver(1, say({ 0x31, 0x32 }));  // only what is new goes on
	const auto more = f.fake->WaitFor(2, Type(MT::kTriggersDone));
	REQUIRE(more);
	CHECK((MUST(Protocol::DecodeTriggersDone(*more)).refs == std::vector<std::uint32_t>{ 0x32 }));
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	const auto late = f.fake->WaitFor(3, Type(MT::kTriggersDone));
	REQUIRE(late);
	CHECK((MUST(Protocol::DecodeTriggersDone(*late)).refs == std::vector<std::uint32_t>{ 0x31, 0x32 }));
	const auto load = [&](std::uint64_t a_world) {
		f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ a_world }));
		f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
		f.fake->Deliver(1, say({ 0x31 }));
		REQUIRE(f.fake->Settle());
	};
	const auto told = [&](PeerId a_peer) {
		std::vector<std::uint32_t> out;
		for (const auto& packet : f.fake->Take(a_peer)) {
			if (Protocol::PeekType(packet) == MT::kTriggersDone) {
				const auto refs = MUST(Protocol::DecodeTriggersDone(packet)).refs;
				out.insert(out.end(), refs.begin(), refs.end());
			}
		}
		return out;
	};
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	REQUIRE(f.fake->Settle());
	told(1);
	// The host loads an older save of this world: the session keeps its areas as it keeps its doors, and the host hears them.
	load(7);
	CHECK((told(1) == std::vector<std::uint32_t>{ 0x31, 0x32 }));
	// A walk said before the friend's game heard of that load is of the same world, and kept.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Activation{ .refId = 0x33, .seq = 1, .kind = Protocol::Activation::kTrigger }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	CHECK((told(4) == std::vector<std::uint32_t>{ 0x31, 0x32, 0x33 }));
	// Another character: the list is what that one's save says, and a walk said before the friend's game heard of it is none.
	load(8);
	CHECK(told(1).empty());
	f.fake->Deliver(2, Protocol::Encode(Protocol::Activation{ .refId = 0x34, .seq = 2, .kind = Protocol::Activation::kTrigger }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(5, Fixture::MakeHello("Ed")));
	REQUIRE(f.fake->Settle());
	CHECK((told(5) == std::vector<std::uint32_t>{ 0x31 }));
	// Heard twice, both loads, that friend's walks count again.
	f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(2, Protocol::Encode(Protocol::Activation{ .refId = 0x35, .seq = 3, .kind = Protocol::Activation::kTrigger }));
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskTriggers }.Data());
	REQUIRE(f.fake->Settle());
	CHECK((told(1) == std::vector<std::uint32_t>{ 0x31, 0x35 }));
}

namespace
{
	constexpr std::uint32_t AREA = 0x30;  // its script flips GATE
	constexpr std::uint32_t GATE = 0x10;

	// One player's game, as WorldObjects and WorldRecord drive the rules: an area whose script flips a gate, once in a world.
	struct GateGame
	{
		bool                hosts = false;
		Kept                kept;
		TriggerRules::Walks walks;
		RefRules::Settle    settle;
		RefRules::Book      book;
		bool                open = false;
		bool                ran = false;

		// The area's script, and what this game makes of the gate it moved. True: said to the session.
		bool Script(TriggerRules::Clock::time_point a_now)
		{
			if (std::exchange(ran, true)) {
				return false;
			}
			open = !open;
			if (!settle.Active(a_now)) {
				return true;
			}
			if (const auto back = RefRules::BackTo(settle, book, GATE, a_now)) {
				open = back->open == RefState::kYes;
			}
			return false;
		}

		// The session's words, in their order.
		void Hear(const std::vector<std::vector<std::uint8_t>>& a_packets, TriggerRules::Clock::time_point a_now)
		{
			for (const auto& packet : a_packets) {
				if (Protocol::PeekType(packet) == MT::kRemoteRefState) {
					const auto word = MUST(Protocol::DecodeRefState(packet));
					(void)book.Heard(word, hosts ? 1 : 2);
					open = word.open == RefState::kYes;
				} else if (Protocol::PeekType(packet) == MT::kQuestReset) {
					if (hosts) {
						walks.HostReset(kept.AreasNotHere(true));
					}
				} else if (Protocol::PeekType(packet) == MT::kHostWorld) {
					if (!hosts) {
						walks.NewWorld();
					}
				} else if (Protocol::PeekType(packet) == MT::kTriggersDone) {
					for (const auto ref : kept.HeardAreas(hosts, MUST(Protocol::DecodeTriggersDone(packet)).refs).notHere) {
						walks.Missed(ref);
					}
				} else if (Protocol::PeekType(packet) == MT::kRemoteActivate) {
					const bool late = walks.Made(AREA, a_now);
					TriggerRules::Sent(walks, settle, AREA, a_now, true, late);
					kept.SetOff(hosts, AREA, CELL);
					CHECK(!Script(a_now));
				}
			}
		}
	};

	// The host saves, a friend's walk into an area opens a gate, the host loads that save, and someone walks in again: the
	// friend, who has done it, or the host. Whether the gate is open then, in the host's game and in the friend's.
	std::pair<bool, bool> GateAfterOlderSave(bool a_hostWalks)
	{
		Fixture f{ Hosted() };
		f.fake->SetLocal(1);
		REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
		GateGame host{ .hosts = true };
		GateGame friendly;
		auto     now = TriggerRules::Clock::now();
		const auto pass = [&] {
			REQUIRE(f.fake->Settle());
			host.Hear(f.fake->Take(1), now);
			const auto toFriend = f.fake->Take(2);
			friendly.Hear(toFriend, now);
			for (const auto& packet : toFriend) {
				if (Protocol::PeekType(packet) == MT::kQuestReset) {
					f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
				}
			}
		};
		// As the host's game says its world: its number, its ask for the doors, its reset, then what its save remembers.
		const auto say = [&] {
			f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
			f.fake->Deliver(1, Protocol::Writer{ MT::kAskRefStates }.Data());
			f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
			const auto areas = host.kept.With([](Record& a_record) { return a_record.TellAreas([](std::uint32_t) { return Fate::kStands; }); });
			for (auto& packet : Protocol::TriggerBatches(areas, MT::kHostTriggers)) {
				f.fake->Deliver(1, std::move(packet));
			}
		};
		// A walk by a_who, as WorldObjects says it: the walk, then what its script moved.
		const auto walk = [&](GateGame& a_who, PeerId a_peer, std::uint32_t a_seq) {
			const auto how = a_who.walks.Ours(AREA, now);
			if (how == TriggerRules::Walk::kLate) {
				a_who.settle.Late(now);
			}
			a_who.kept.SetOff(a_who.hosts, AREA, CELL);
			if (how == TriggerRules::Walk::kSay) {
				f.fake->Deliver(a_peer, Protocol::Encode(Protocol::Activation{ .refId = AREA, .seq = a_seq, .kind = Protocol::Activation::kTrigger }));
			}
			if (a_who.Script(now)) {
				f.fake->Deliver(a_peer, Protocol::Encode(Door(GATE, a_who.open ? RefState::kYes : RefState::kNo)));
			}
			pass();
		};
		host.kept.With([](Record& a_record) { a_record.world = 7; });
		say();
		REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
		pass();
		const auto older = host.kept.With([](Record& a_record) { return a_record.Save(); });  // the gate shut, nobody walked in
		walk(friendly, 2, 1);
		REQUIRE((host.open && friendly.open));
		// The load: that save's record, gate and script; the game's own notes of walks and words start afresh.
		now += std::chrono::seconds(60);
		host.kept.NewWorld(MUST(Record::Load(older, Same)));
		host.walks.Clear();
		host.settle.Clear();
		host.book = {};
		host.open = host.ran = false;
		say();
		pass();
		REQUIRE((host.open && friendly.open));  // the session's word on the gate, made in the host's world
		now += std::chrono::seconds(60);
		if (a_hostWalks) {
			walk(host, 1, 1);
		} else {
			walk(friendly, 2, 2);
		}
		CHECK(host.ran);  // the host's own script did run
		return { host.open, friendly.open };
	}
}

TEST("server: the host loads an older save of the same world, a friend walks in again: the gate the area opened stays open")
{
	CHECK((GateAfterOlderSave(false) == std::pair{ true, true }));
}

TEST("server: the host loads an older save of the same world and walks in: the gate the area opened stays open")
{
	CHECK((GateAfterOlderSave(true) == std::pair{ true, true }));
}

// ---- a cell's reset -----------------------------------------------------------------------------------------------

TEST("world record: a cell away resets once left for more than its hours, by its location cleared or not, or when forced")
{
	CellFacts facts{ .here = true, .now = 1000, .detach = 760, .hours = 240, .hoursCleared = 720 };
	CHECK(Judge(facts) == Fate::kStands);  // 240 exactly: not more
	facts.now = 1001;
	CHECK(Judge(facts) == Fate::kResets);
	facts.cleared = true;
	CHECK(Judge(facts) == Fate::kStands);
	facts.now = 1481;
	CHECK(Judge(facts) == Fate::kResets);
	facts.attached = true;
	CHECK(Judge(facts) == Fate::kStands);  // round our player: decided already
	CHECK(Judge({ .here = true, .now = 1, .detach = FORCED, .hours = 240 }) == Fate::kResets);
	CHECK(Judge({ .here = true, .now = 1000, .detach = 0, .hours = 240 }) == Fate::kUnknown);
	CHECK(Judge({ .here = false, .now = 1000, .detach = 900, .hours = 240 }) == Fate::kUnknown);  // no form of it in memory
	CHECK(Judge({ .here = true, .now = 1000, .detach = 1001, .hours = 240 }) == Fate::kStands);   // the clock turned back
}

TEST("world record: an encounter zone decides for its cells: never, by its own time, or by a reset since the cell was left")
{
	CellFacts facts{ .here = true, .now = 5000, .detach = 100, .hours = 240, .hoursCleared = 720, .zone = Zone{ .neverResets = true, .reset = 4000 } };
	CHECK(Judge(facts) == Fate::kStands);
	facts.zone = Zone{ .detach = 4900 };
	CHECK(Judge(facts) == Fate::kStands);  // the cell's own time is long up: the zone's is not
	facts.zone = Zone{ .detach = 4900, .reset = 101 };
	CHECK(Judge(facts) == Fate::kResets);
	facts.zone = Zone{ .detach = 4900, .reset = 100 };
	CHECK(Judge(facts) == Fate::kStands);
	facts.zone = Zone{ .detach = 4000 };
	CHECK(Judge(facts) == Fate::kResets);
	facts.zone = Zone{ .detach = FORCED };
	CHECK(Judge(facts) == Fate::kResets);
}

TEST("world record: a room left behind in the zone our player is still in stands, however old the zone's own time is")
{
	CellFacts facts{ .here = true, .now = 5000, .detach = 4990, .hours = 240, .hoursCleared = 720, .zone = Zone{ .detach = 100 } };
	CHECK(Judge(facts) == Fate::kResets);  // outside: the zone was left long ago
	facts.inZone = true;
	CHECK(Judge(facts) == Fate::kStands);
	facts.zone->detach = FORCED;
	CHECK(Judge(facts) == Fate::kStands);  // looked at only as our player comes in
	facts.zone->reset = 4990;
	CHECK(Judge(facts) == Fate::kStands);
	facts.zone->reset = 4991;  // the zone was reset since the room was left
	CHECK(Judge(facts) == Fate::kResets);
}

TEST("world record: the game reset a cell when it said so of one left before; a first fill puts nothing back")
{
	CHECK(WasReset(760, true));
	CHECK(WasReset(FORCED, true));
	CHECK(!WasReset(0, true));
	CHECK(!WasReset(760, false));
}

TEST("world record: a reset just seen goes before anything is noted, said or saved")
{
	Kept kept;
	kept.With([](Record& a_record) {
		a_record.Note(Door(0x10, RefState::kYes));
		a_record.Note(Wire(0x20));
		a_record.Note(Door(0x11, RefState::kYes, OTHER_CELL));
	});
	kept.resets.Push(Reset(CELL, 500), kept.resets.World());
	const auto said = kept.With([](Record& a_record) { return a_record.Tell(All); });  // no tick in between
	REQUIRE(said.doors.size() == 1);
	CHECK(said.doors[0].refId == 0x11);
	CHECK(said.traps.empty());
	kept.resets.Push(Reset(OTHER_CELL, 501), kept.resets.World());
	CHECK(kept.With([](Record& a_record) { return a_record.Save(); }) == Record{}.Save());
	// The door opened again after the reset stays: the reset was before it.
	kept.resets.Push(Reset(CELL, 502), kept.resets.World());
	kept.With([](Record& a_record) { a_record.Note(Door(0x10, RefState::kYes)); });
	CHECK(kept.With([](Record& a_record) { return a_record.Doors(); }) == 1);
	const auto gone = kept.Forgotten();
	REQUIRE(gone.size() == 2);
	CHECK(gone[0].reset.cell == CELL);
	CHECK(gone[0].reset.hour == 500);
	CHECK(gone[0].made.size() == 2);
	CHECK((gone[1].made == std::vector<std::uint32_t>{ 0x11 }));
	CHECK(gone[0].owed == 0);
	CHECK(kept.Forgotten().empty());
	CHECK(kept.Seen() == 3);
}

TEST("world record: a reset waiting as a save is loaded is the old world's, and drops nothing of the new one")
{
	Kept kept;
	kept.resets.Push(Reset(CELL, 500), kept.resets.World());
	Record loaded;
	loaded.Note(Door(0x10, RefState::kYes));
	kept.NewWorld(loaded);
	CHECK(kept.With([](Record& a_record) { return a_record.Doors(); }) == 1);
	kept.NewWorld();
	CHECK(kept.With([](Record& a_record) { return a_record.Empty(); }));
}

TEST("world record: a decision begun in the old world and ended in the new one drops nothing of it; one of the new does")
{
	Kept       kept;
	const auto before = kept.resets.World();  // the hook, as the game begins to decide
	Record     loaded;
	loaded.Note(Door(0x10, RefState::kYes));
	kept.NewWorld(loaded);
	kept.resets.Push(Reset(CELL, 500), before);
	CHECK(kept.With([](Record& a_record) { return a_record.Doors(); }) == 1);
	kept.resets.Push(Reset(CELL, 500), kept.resets.World());
	CHECK(kept.With([](Record& a_record) { return a_record.Doors(); }) == 0);
}

TEST("world record: resets seen on several threads at once are all taken, each once")
{
	Kept                     kept;
	std::vector<std::thread> threads;
	for (std::uint32_t t = 0; t < 4; ++t) {
		threads.emplace_back([&, t] {
			for (std::uint32_t i = 0; i < 500; ++i) {
				kept.resets.Push(Reset(1 + t * 1000 + i, i), kept.resets.World());
			}
		});
	}
	for (int i = 0; i < 100; ++i) {
		kept.With([](Record&) {});
	}
	for (auto& thread : threads) {
		thread.join();
	}
	kept.With([](Record&) {});
	CHECK(kept.Seen() == 2000);
}

TEST("world record: what a session said and this world never got goes once its cell comes in with no session, a first fill too")
{
	Kept kept;
	kept.With([](Record& a_record) {
		a_record.Note(Door(0x10, RefState::kYes), true);
		a_record.Note(Wire(0x20), true);
		a_record.Note(Door(0x11, RefState::kYes));
		a_record.Note(Door(0x12, RefState::kYes, OTHER_CELL), true);
		a_record.Note(Door(0x13, RefState::kYes, 0), true);
	});
	auto owed = kept.With([](Record& a_record) { return a_record.CellsOwed(); });
	std::ranges::sort(owed);
	CHECK((owed == std::vector<std::uint32_t>{ CELL, OTHER_CELL }));
	// Hosting: the cell comes in for the first time, then is put back; the session's words are made there after.
	kept.resets.Push({ .cell = CELL, .hour = 500, .reset = true }, kept.resets.World());
	CHECK(kept.With([](Record& a_record) { return a_record.Owed(); }) == 4);
	CHECK(kept.With([](Record& a_record) { return !a_record.FindDoor(0x11); }));  // this world's own is gone with the reset
	// With no session, a first fill: nothing was put back, but our player sees the cell as it is.
	kept.resets.Push({ .cell = CELL, .hour = 600, .reset = false, .alone = true }, kept.resets.World());
	CHECK(kept.With([](Record& a_record) { return a_record.Owed(); }) == 2);
	const auto gone = kept.Forgotten();
	REQUIRE(gone.size() == 2);
	CHECK((gone[0].made == std::vector<std::uint32_t>{ 0x11 }));
	CHECK(gone[0].owed == 0);
	CHECK(gone[1].made.empty());
	CHECK(gone[1].owed == 2);
	CHECK(kept.Seen() == 1);  // one reset; the other only came in
}

TEST("world record: a cell that comes in with no session keeps what this world made there")
{
	Kept kept;
	kept.With([](Record& a_record) { a_record.Note(Door(0x10, RefState::kYes)); });
	kept.resets.Push({ .cell = CELL, .hour = 600, .reset = false, .alone = true }, kept.resets.World());
	CHECK(kept.With([](Record& a_record) { return a_record.Doors(); }) == 1);
	CHECK(kept.Forgotten().empty());
}

// ---- the messages -------------------------------------------------------------------------------------------------

TEST("world record: the host's doors and traps go in batches and are read back; a malformed one is none")
{
	std::vector<RefState> many;
	for (std::uint32_t i = 1; i <= Protocol::MAX_HOST_REFS + 1; ++i) {
		many.push_back(Door(i, RefState::kYes));
	}
	const auto packets = Protocol::HostRefBatches(many);
	REQUIRE(packets.size() == 2);
	CHECK(MUST(Protocol::DecodeHostRefs(packets[0])).states.size() == Protocol::MAX_HOST_REFS);
	CHECK(MUST(Protocol::DecodeHostRefs(packets[1])).states == std::vector{ many.back() });
	CHECK(Protocol::HostRefBatches({}).empty());
	auto bad = packets[1];
	bad.pop_back();
	CHECK(!Protocol::DecodeHostRefs(bad));
	bad = packets[1];
	bad.push_back(0);
	CHECK(!Protocol::DecodeHostRefs(bad));
	CHECK(!Protocol::DecodeHostRefs(Protocol::Encode(Protocol::HostRefs{})));
	CHECK(!Protocol::DecodeHostRefs(Protocol::Encode(Protocol::HostRefs{ { Door(0x10, RefState::kUnknown) } })));
	CHECK(!Protocol::DecodeHostRefs(Protocol::Encode(Protocol::HostRefs{ { Door(0, RefState::kYes) } })));
	const auto traps = Protocol::DecodeTrapBatch(HostTraps({ Wire(0x20) }));
	REQUIRE(traps);
	CHECK(traps->entries == std::vector{ Wire(0x20) });
}

TEST("world record: a cell goes by its plugin; one the other side lacks is none, and the word stands")
{
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "A.esp" }, {});
	const Names guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp" }, {});
	Names       session;
	FormIds::Extend(session, guest);
	FormIds::Extend(session, host);
	const FormIds::Mapper hostEdge(host, session);
	const FormIds::Mapper guestEdge(guest, session);
	using FormTranslate::Way;
	const auto out = FormTranslate::Translate(hostEdge, Way::kToSession, Protocol::Encode(Protocol::HostRefs{ { Door(0x02000010, RefState::kYes, 0x02000099) } }));
	const auto onWire = Protocol::DecodeHostRefs(out.packet);
	REQUIRE(onWire);
	REQUIRE(onWire->states.size() == 1);
	CHECK(onWire->states[0].refId == 0x01000010);
	CHECK(onWire->states[0].cell == 0x01000099);
	// A door of the game in a cell of B.esp's (session 02), which the guest lacks.
	const auto door = FormTranslate::Translate(guestEdge, Way::kToLocal, Protocol::Encode(Door(0x10, RefState::kYes, 0x02000099), MT::kRemoteRefState));
	const auto atGuest = Protocol::DecodeRefState(door.packet);
	REQUIRE(atGuest);
	CHECK(atGuest->refId == 0x10);
	CHECK(atGuest->cell == 0);
	const auto wire = FormTranslate::Translate(guestEdge, Way::kToLocal, Protocol::Encode(Protocol::TrapBatch{ .entries = { Wire(0x20, 0x02000099) } }, MT::kRemoteTraps));
	const auto wireAt = Protocol::DecodeTrapBatch(wire.packet);
	REQUIRE(wireAt);
	REQUIRE(wireAt->entries.size() == 1);
	CHECK(wireAt->entries[0].ref == 0x20);
	CHECK(wireAt->entries[0].cell == 0);
	// A runtime reference is no other game's: left out, and a batch of nothing else is not sent.
	CHECK(FormTranslate::Translate(hostEdge, Way::kToSession, Protocol::Encode(Protocol::HostRefs{ { Door(0xFF000010, RefState::kYes) } })).kind ==
		  FormTranslate::Result::Kind::kDrop);
	const auto forgot = FormTranslate::Translate(hostEdge, Way::kToSession, Protocol::Encode(Protocol::HostForgot{ { 0x02000010, 0xFF000010 } }));
	const auto put = Protocol::DecodeHostForgot(forgot.packet);
	REQUIRE(put);
	CHECK((put->refs == std::vector<std::uint32_t>{ onWire->states[0].refId }));  // as the door above; a runtime one is left out
	CHECK(FormTranslate::Translate(hostEdge, Way::kToSession, Protocol::Encode(Protocol::HostForgot{ { 0xFF000010 } })).kind == FormTranslate::Result::Kind::kDrop);
	CHECK(FormTranslate::CarriesForms(MT::kHostRefs));
	CHECK(FormTranslate::CarriesForms(MT::kHostTraps));
}

// ---- the server ---------------------------------------------------------------------------------------------------

TEST("world record: which world, and what was put back, are read back; a malformed one is none")
{
	const Protocol::HostWorld world{ 0x1122334455667788 };
	CHECK(Protocol::DecodeHostWorld(Protocol::Encode(world)) == world);
	CHECK(!Protocol::DecodeHostWorld(Protocol::Encode(Protocol::HostWorld{})));
	auto bad = Protocol::Encode(world);
	bad.push_back(0);
	CHECK(!Protocol::DecodeHostWorld(bad));
	bad.resize(5);
	CHECK(!Protocol::DecodeHostWorld(bad));
	const Protocol::HostForgot forgot{ { 0x10, 0x20 } };
	CHECK(Protocol::DecodeHostForgot(Protocol::Encode(forgot)) == forgot);
	CHECK(!Protocol::DecodeHostForgot(Protocol::Encode(Protocol::HostForgot{})));
	bad = Protocol::Encode(forgot);
	bad.pop_back();
	CHECK(!Protocol::DecodeHostForgot(bad));
	bad = Protocol::Encode(forgot);
	bad.push_back(0);
	CHECK(!Protocol::DecodeHostForgot(bad));
	bad = Protocol::Encode(Protocol::HostForgot{ std::vector<std::uint32_t>(Protocol::MAX_HOST_FORGOT, 0x10) });
	REQUIRE(Protocol::DecodeHostForgot(bad));
	++bad[1];
	bad.insert(bad.end(), 4, 0);
	CHECK(!Protocol::DecodeHostForgot(bad));
	CHECK(FormTranslate::CarriesForms(MT::kHostForgot));
	CHECK(!FormTranslate::CarriesForms(MT::kHostWorld));
}

TEST("server: a friend who joins a session hosted again finds the host's doors and traps from before")
{
	Fixture    f{ Hosted() };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Ada", HOST));
	REQUIRE(host);
	REQUIRE(host->hostId == host->playerId);
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostRefs{ { Door(0x10, RefState::kYes) } }));
	f.fake->Deliver(1, HostTraps({ Wire(0x20) }));
	REQUIRE(f.fake->Settle());
	const auto back = f.fake->Take(1);
	CHECK(Doors(back).empty());  // its own world: not said back
	CHECK(TrapsIn(back).empty());
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	const auto packets = f.fake->Take(2);
	const auto doors = Doors(packets);
	REQUIRE(doors.size() == 1);
	CHECK(doors[0] == Door(0x10, RefState::kYes));  // the session's word: nobody's
	const auto traps = TrapsIn(packets);
	REQUIRE(traps.size() == 1);
	CHECK(traps[0].catchUp);
	REQUIRE(traps[0].entries.size() == 1);
	CHECK(traps[0].entries[0].ref == 0x20);
}

TEST("server: the host's record fills in only what the session has no word on, and the friends in it hear just that")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(2, Protocol::Encode(Door(0x10, RefState::kNo)));
	auto bear = Wire(0x21);
	bear.kind = TrapKind::kBearTrap;
	bear.phase = Trap::kArmed;
	f.fake->Deliver(2, Protocol::Encode(Protocol::TrapBatch{ .entries = { bear } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	bear.phase = Trap::kFired;
	// The host loaded an older save: its world remembers 10 open and unlocked, 11 open, the bear trap snapped, a wire cut.
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostRefs{ { Door(0x10, RefState::kYes, CELL, RefState::kNo), Door(0x11, RefState::kYes) } }));
	f.fake->Deliver(1, HostTraps({ bear, Wire(0x20) }));
	REQUIRE(f.fake->Settle());
	const auto packets = f.fake->Take(2);
	const auto doors = Doors(packets);
	REQUIRE(doors.size() == 2);
	CHECK(doors[0].refId == 0x10);
	CHECK(doors[0].open == RefState::kNo);
	CHECK(doors[0].locked == RefState::kNo);
	CHECK(doors[0].playerId == 0);
	CHECK(doors[1].refId == 0x11);
	const auto traps = TrapsIn(packets);
	REQUIRE(traps.size() == 1);
	CHECK(traps[0].catchUp);
	REQUIRE(traps[0].entries.size() == 1);
	CHECK(traps[0].entries[0].ref == 0x20);
}

TEST("server: only the host's game says what the world was; a friend's record is ignored, said in the log once")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	for (int i = 0; i < 3; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::HostRefs{ { Door(0x10, RefState::kYes) } }));
		f.fake->Deliver(2, HostTraps({ Wire(0x20) }));
	}
	REQUIRE(f.fake->Settle());
	CHECK(f.LoggedSoon("its world's record is ignored"));
	const auto lines = f.LogLines();
	CHECK(std::ranges::count_if(lines, [](const std::string& a_l) { return a_l.find("its world's record is ignored") != std::string::npos; }) == 1);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto packets = f.fake->Take(3);
	CHECK(Doors(packets).empty());
	CHECK(TrapsIn(packets).empty());
}

TEST("server: a door's cell is kept with its word and goes to every game")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	f.fake->Deliver(1, Protocol::Encode(Door(0x10, RefState::kYes)));
	f.fake->Deliver(1, Protocol::Encode(Door(0x10, RefState::kUnknown, 0, RefState::kNo)));
	f.fake->Deliver(1, Protocol::Encode(Protocol::TrapBatch{ .entries = { Wire(0x20) } }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	const auto packets = f.fake->Take(2);
	const auto doors = Doors(packets);
	REQUIRE(doors.size() == 1);
	CHECK(doors[0].cell == CELL);
	const auto traps = TrapsIn(packets);
	REQUIRE(traps.size() == 1);
	REQUIRE(traps[0].entries.size() == 1);
	CHECK(traps[0].entries[0].cell == CELL);
}

TEST("record: a save's own number says which world it is, whoever's save it is")
{
	WorldRecordRules::WorldNumber number;
	CHECK(!number.Loaded(true, 7, false, true, 100));  // the first load: no world before
	CHECK(number.Running(101) == 7);
	CHECK(!number.Loaded(true, 7, true, true, 102));  // a character renamed since: the same world
	CHECK(number.Loaded(true, 8, false, true, 103));  // another world, though nobody knows whose
	CHECK(number.Running(104) == 8);
	CHECK(number.Loaded(true, 7, false, true, 105));  // and back
}

TEST("record: a save with no number goes on with the one running in a session, but for another character's or a new game")
{
	WorldRecordRules::WorldNumber number;
	CHECK(!number.Loaded(true, 0, false, true, 100));  // the first load
	CHECK(number.Running(101) == 100);
	CHECK(!number.Loaded(true, 0, false, true, 102));  // from before there was a number, or not read: a reload after a death
	CHECK(number.Running(103) == 100);
	CHECK(number.Loaded(true, 7, false, true, 104));
	CHECK(!number.Loaded(true, 0, false, true, 105));
	CHECK(number.Running(106) == 7);
	CHECK(number.Loaded(true, 0, true, true, 107));  // known to be another character's
	CHECK(number.Running(108) == 107);
	number.New(109);
	CHECK(number.Running(110) == 109);
	CHECK(!number.Loaded(true, 0, false, true, 111));
	CHECK(number.Running(112) == 109);
	// With no session: its own number from now on, or two characters played one after the other would share a world for good.
	CHECK(number.Loaded(true, 0, false, false, 113));
	CHECK(number.Running(114) == 113);
	CHECK(number.Loaded(true, 7, false, false, 115));
	CHECK(!number.Loaded(true, 7, true, false, 116));  // a save's own number stands, session or not
	CHECK(number.Running(117) == 7);
	WorldRecordRules::WorldNumber none;
	CHECK(none.Running(5) == 5);
	CHECK(none.Running(6) == 5);
}

TEST("record: a load that failed leaves the number as it was, session or not, whatever the save said")
{
	WorldRecordRules::WorldNumber number;
	number.New(7);
	CHECK(!number.Loaded(false, 0, false, false, 100));  // no session: our player may be in the old world still
	CHECK(number.Running(101) == 7);
	CHECK(!number.Loaded(false, 8, false, false, 102));  // its record was read before it failed
	CHECK(number.Running(103) == 7);
	CHECK(!number.Loaded(false, 8, true, true, 104));
	CHECK(number.Running(105) == 7);
	CHECK(number.Loaded(true, 0, false, false, 106));  // the next one that works is another world as ever
	CHECK(number.Running(107) == 106);
	WorldRecordRules::WorldNumber none;
	CHECK(!none.Loaded(false, 0, false, false, 108));  // the first load failed: none yet
	CHECK(none.Running(109) == 109);

	const auto root = SourceTree::Root();
	REQUIRE(root);
	CHECK(SourceTree::Read(*root / "src" / "main.cpp").contains("WorldRecord::AfterLoad(a_worked, character, Session::Active())"));
	CHECK(SourceTree::Read(*root / "src" / "main.cpp").contains("character = HostWorld::Loaded(a_worked);"));
}

TEST("record: a load that failed leaves the world's own doors, traps, areas and pieces, and none of the save's")
{
	const auto make = [](std::uint64_t a_world, std::uint32_t a_first) {
		Record record;
		record.world = a_world;
		record.Note(Door(a_first, RefState::kYes));
		record.NoteArea(a_first + 0x100, CELL);
		return record;
	};
	const auto old = make(7, 0x10).Save();
	const auto save = make(8, 0x20).Save();
	const auto now = [](Kept& a_kept) { return a_kept.With([](Record& a_record) { return a_record.Save(); }); };
	{
		Kept kept;  // it failed after the save's record was read
		kept.NewWorld(MUST(Record::Load(old, Same)));
		kept.BeforeLoad();
		kept.NewWorld();
		kept.NewWorld(MUST(Record::Load(save, Same)));
		kept.resets.Push({ .cell = CELL, .hour = 500 }, kept.resets.World());  // decided on for the save's world
		CHECK(kept.AfterLoad(false));
		CHECK(now(kept) == old);
		CHECK(!kept.AfterLoad(false));  // once
	}
	{
		Kept kept;  // after the revert alone
		kept.NewWorld(MUST(Record::Load(old, Same)));
		kept.BeforeLoad();
		kept.NewWorld();
		CHECK(kept.AfterLoad(false));
		CHECK(now(kept) == old);
	}
	{
		Kept kept;  // before anything was read: what was noted since stays
		kept.NewWorld(MUST(Record::Load(old, Same)));
		kept.BeforeLoad();
		kept.With([](Record& a_record) { a_record.NoteArea(0x200, CELL); });
		CHECK(!kept.AfterLoad(false));
		CHECK(kept.With([](Record& a_record) { return a_record.Areas(); }) == 2);
	}
	{
		Kept kept;  // it worked: the save's
		kept.NewWorld(MUST(Record::Load(old, Same)));
		kept.BeforeLoad();
		kept.NewWorld();
		kept.NewWorld(MUST(Record::Load(save, Same)));
		CHECK(!kept.AfterLoad(true));
		CHECK(now(kept) == save);
		kept.NewWorld();  // and a new game or the main menu, with no load, still empties it
		CHECK(!kept.AfterLoad(false));
		CHECK(kept.With([](Record& a_record) { return a_record.Empty(); }));
	}

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::Read(*root / "src" / "main.cpp");
	const auto begins = main.find("\tvoid LeaveWorld()\n");  // run as the game empties the world for a save (tests/LoadTests.cpp)
	const auto aside = main.find("WorldRecord::BeforeLoad();");
	CHECK(begins != std::string::npos);
	CHECK((aside != std::string::npos && aside > begins && aside < main.find("\n\t}\n", begins)));
	CHECK(SourceTree::Read(*root / "src" / "game" / "WorldRecord.cpp").contains("kept.AfterLoad(a_worked)"));
}

TEST("record: a save with no number goes on with the one running, but is not known to be the world begun together")
{
	WorldRecordRules::WorldNumber number;
	OpeningRules::Together        together;
	// NewGame::Loaded comes after the record's own AfterLoad and asks what the save says, not what the world goes on with.
	const auto load = [&](std::uint64_t a_said, bool a_worked = true) {
		number.Loaded(a_worked, a_said, false, true, 102);  // in a session, and nobody knows whose save it is
		return together.Loaded(a_worked, a_worked ? a_said : number.Running(103));
	};
	const auto begin = [&] {
		number.New(7);
		together.Set(true);
		together.World(number.Running(100));
	};
	begin();
	CHECK(!load(7));         // the same game's own save
	CHECK(!load(0, false));  // a load that failed with the world still there
	CHECK(together.On());
	CHECK(load(0));  // another character's from before 0.4.0, made in its opening
	CHECK(!together.On());
	CHECK(number.Running(103) == 7);  // the number says nothing of it
	begin();
	CHECK(load(8));
	CHECK(number.Running(103) == 8);
	CHECK(!together.On());
}

TEST("record: a cell put back forgets its trigger areas and its pieces, and neither is left when the world is another")
{
	Record record;
	record.world = 7;
	CHECK(record.Empty());
	CHECK(record.NoteArea(0x30, CELL) == Record::Noted::kNew);
	CHECK(!record.Empty());
	record.Note(Protocol::UseMark{ .ref = 0x40, .cell = CELL, .on = Protocol::UseMark::kDisabled });
	record.Note(Protocol::UseMark{ .ref = 0x41, .cell = OTHER_CELL, .on = Protocol::UseMark::kDisabled });
	const auto back = Record::Load(record.Save(), Same);
	REQUIRE(back);
	CHECK(back->Areas() == 1u);
	CHECK(back->Marks() == 2u);
	auto gone = record.ForgetMade(CELL);
	std::ranges::sort(gone);
	CHECK((gone == std::vector<std::uint32_t>{ 0x30, 0x40 }));
	CHECK(record.Areas() == 0u);
	CHECK(record.Marks() == 1u);
	CHECK(!record.Empty());
	CHECK(record.NoteArea(0x31, CELL) == Record::Noted::kNew);
	record.Clear();
	CHECK(record.Empty());
}

TEST("record: the session's words are held back until every number the host said has come back")
{
	WorldRecordRules::WorldHold hold;
	CHECK(!hold.Old());
	hold.Changed(true);  // no session, or a friend's game
	CHECK(!hold.Old());
	CHECK(!hold.Another());
	CHECK(!hold.Say());
	hold.Welcomed(true);
	CHECK(hold.Old());
	CHECK(hold.Say());
	CHECK(!hold.Say());
	CHECK(hold.Old());
	hold.Back();
	CHECK(!hold.Old());
	hold.Changed(false);  // the same world loaded again
	CHECK(hold.Old());
	CHECK(!hold.Another());
	CHECK(hold.Say());
	hold.Changed(true);  // another before that came back
	CHECK(hold.Say());
	hold.Changed(false);  // and that one loaded again
	hold.Back();
	CHECK(hold.Another());
	CHECK(hold.Say());
	hold.Back();
	CHECK(hold.Old());
	CHECK(hold.Another());
	hold.Back();
	CHECK(!hold.Old());
	CHECK(!hold.Another());
	hold.Back();  // one too many counts for nothing
	hold.Changed(true);
	CHECK(hold.Say());
	CHECK(hold.Old());
	hold.Welcomed(false);
	CHECK(!hold.Old());
	CHECK(!hold.Another());
}

TEST("server: another character loaded while hosting: the last world's doors and traps are the session's no more")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostRefs{ { Door(0x10, RefState::kYes) } }));
	f.fake->Deliver(2, Protocol::Encode(Door(0x11, RefState::kYes)));
	f.fake->Deliver(2, Protocol::Encode(Protocol::TrapBatch{ .entries = { Wire(0x20) } }));
	REQUIRE(f.fake->Settle());
	const auto heard = [](const std::vector<std::vector<std::uint8_t>>& a_packets) {
		return std::ranges::count_if(a_packets, [](const auto& a_p) { return Protocol::PeekType(a_p) == MT::kHostWorld; });
	};
	CHECK(heard(f.fake->Take(1)) == 1);  // the host hears it back; the first is no change
	CHECK(heard(f.fake->Take(2)) == 0);
	// An older save of the same character: the session's words stand.
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskRefStates }.Data());
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskTraps }.Data());
	REQUIRE(f.fake->Settle());
	auto packets = f.fake->Take(1);
	CHECK(Doors(packets).size() == 2);
	CHECK(TrapsIn(packets).size() == 1);
	REQUIRE(!packets.empty());
	CHECK(Protocol::PeekType(packets.front()) == MT::kHostWorld);  // heard back before what it asked for
	CHECK(heard(f.fake->Take(2)) == 0);
	// Another character: none of it is said to them, nor to who joins later; the friend in it is told so.
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 8 }));
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskRefStates }.Data());
	f.fake->Deliver(1, Protocol::Writer{ MT::kAskTraps }.Data());
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostRefs{ { Door(0x11, RefState::kNo) } }));
	REQUIRE(f.fake->Settle());
	packets = f.fake->Take(1);
	CHECK(heard(packets) == 1);
	CHECK(Doors(packets).empty());
	CHECK(TrapsIn(packets).empty());
	CHECK(heard(f.fake->Take(2)) == 1);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	packets = f.fake->Take(3);
	const auto doors = Doors(packets);
	REQUIRE(doors.size() == 1);
	CHECK(doors[0] == Door(0x11, RefState::kNo));  // the new world's own word, not the old one's
	CHECK(TrapsIn(packets).empty());
}

TEST("server: only the host says which world it is and what was put back; what was put back goes to nobody who joins later")
{
	Fixture f{ Hosted() };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", HOST)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostRefs{ { Door(0x10, RefState::kYes), Door(0x11, RefState::kYes) } }));
	f.fake->Deliver(1, HostTraps({ Wire(0x20), Wire(0x21) }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::HostWorld{ 9 }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::HostForgot{ { 0x11, 0x21 } }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostForgot{ { 0x10, 0x20 } }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto packets = f.fake->Take(3);
	const auto doors = Doors(packets);
	REQUIRE(doors.size() == 1);
	CHECK(doors[0].refId == 0x11);
	const auto traps = TrapsIn(packets);
	REQUIRE(traps.size() == 1);
	REQUIRE(traps[0].entries.size() == 1);
	CHECK(traps[0].entries[0].ref == 0x21);
	// Said again it is news: the friends hear it.
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Door(0x10, RefState::kYes)));
	REQUIRE(f.fake->Settle());
	CHECK(Doors(f.fake->Take(2)).size() == 1);
}
