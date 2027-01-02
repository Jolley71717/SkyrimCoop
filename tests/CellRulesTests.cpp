#include "Test.h"

#include "SourceTree.h"
#include "game/CellRules.h"
#include "game/DeleteRules.h"
#include "game/Retire.h"

#include <array>
#include <filesystem>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

// When what this game placed may be taken out of its cell, and what the cells must list then (src/game/CellRules.h).

using namespace std::chrono_literals;
using CellRules::Listing;

namespace
{
	constexpr std::array<std::uint32_t, 2> INN_AND_ROAD{ 0x16204, 0x96F3 };
	constexpr std::array<std::uint32_t, 1> INN{ 0x16204 };
	constexpr std::array<std::uint32_t, 1> ROAD{ 0x96F3 };

	// A stand-in left in a cell: placed long ago, its 3D gone with the cell.
	Retire::Facts Left(std::uint64_t a_cellTicks)
	{
		return { .has3D = false, .sincePlaced = 10min, .cellTicks = a_cellTicks };
	}
}

TEST("cells: a cell counts from the tick it was attached, and begins again when it was away")
{
	CellRules::Attached cells;
	CHECK(cells.Ticks(0x96F3, 100) == 0);
	cells.Look(ROAD, 100);
	CHECK(cells.Ticks(0x96F3, 100) == 0);
	cells.Look(INN_AND_ROAD, 140);
	CHECK(cells.Ticks(0x96F3, 140) == 40);  // seen again: it goes on
	CHECK(cells.Ticks(0x16204, 140) == 0);
	cells.Look(INN, 150);
	CHECK(cells.Ticks(0x96F3, 150) == 0);
	cells.Look(ROAD, 151);
	CHECK(cells.Ticks(0x96F3, 160) == 9);  // from its return, not from the first time
	cells.Clear();
	CHECK(cells.Ticks(0x96F3, 500) == 0);
}

TEST("retire: a stand-in is neither disabled nor deleted in the ticks after its cell is attached (our player back out of the inn)")
{
	CHECK(Retire::Next(Left(0)) == Retire::Step::kWait);
	CHECK(Retire::Next(Left(CellRules::SETTLE_TICKS - 1)) == Retire::Step::kWait);
	CHECK(Retire::Next(Left(CellRules::SETTLE_TICKS)) == Retire::Step::kDisable);
	auto disabled = Left(0);
	disabled.sinceDisabled = 5s;
	disabled.ticksSinceDisabled = 500;
	CHECK(Retire::Next(disabled) == Retire::Step::kWait);
	disabled.cellTicks = CellRules::SETTLE_TICKS;
	CHECK(Retire::Next(disabled) == Retire::Step::kDelete);
}

TEST("retire: a friend who leaves where our player has been for a while goes in the same tick as before")
{
	CellRules::Attached cells;
	for (std::uint64_t tick = 1; tick <= 200; ++tick) {
		cells.Look(ROAD, tick);  // told all the time, not from the moment somebody leaves
	}
	const Retire::Facts leaves{ .has3D = true, .sincePlaced = 1min, .cellTicks = cells.Ticks(0x96F3, 200) };
	CHECK(Retire::Next(leaves) == Retire::Step::kDisable);
	CHECK(!Retire::Hides(leaves));
}

TEST("retire: one that waits for its cell to settle is hidden, so a friend is never seen twice; one that stands for the next is not")
{
	auto waits = Left(3);
	waits.has3D = true;
	CHECK(Retire::Hides(waits));
	waits.cellTicks = CellRules::SETTLE_TICKS;
	CHECK(!Retire::Hides(waits));  // it is disabled in this tick
	auto stands = Left(3);
	stands.has3D = true;
	stands.stands = true;  // its friend's next one is not to be seen yet: hidden, the friend would be gone
	CHECK(!Retire::Hides(stands));
	auto away = Left(0);
	away.cellAttached = false;
	CHECK(!Retire::Hides(away));
}

TEST("cells: only a reference its own cell lists once, and no other cell does, is listed right")
{
	CHECK(CellRules::Judge({ .parent = true, .inParent = 1 }) == Listing::kRight);
	CHECK(CellRules::Judge({ .parent = true, .inParent = 0 }) == Listing::kNotListed);
	CHECK(CellRules::Judge({ .parent = true, .inParent = 2 }) == Listing::kTwice);
	CHECK(CellRules::Judge({ .parent = true, .inParent = 1, .elsewhere = 1 }) == Listing::kElsewhere);
	CHECK(CellRules::Judge({ .parent = true, .inParent = 0, .elsewhere = 1 }) == Listing::kElsewhere);
	CHECK(CellRules::Judge({ .elsewhere = 1 }) == Listing::kNoParent);
	CHECK(CellRules::Judge({}) == Listing::kNowhere);
}

TEST("cells: an actor is collected only when listed right; an item also when it is in no cell at all, let go of by the world")
{
	for (const auto listing : { Listing::kRight, Listing::kNowhere, Listing::kNoParent, Listing::kNotListed, Listing::kTwice, Listing::kElsewhere }) {
		CHECK(CellRules::MayCollect(listing, true) == (listing == Listing::kRight));
		CHECK(CellRules::MayCollect(listing, false) == (listing == Listing::kRight || listing == Listing::kNowhere));
		CHECK(CellRules::Name(listing) != "?");
	}
}

TEST("delete: one the cells do not list right waits with nothing done, and one that cannot wait is only marked")
{
	using DeleteRules::Step;
	CHECK(DeleteRules::Plan({ .listed = false }).empty());
	CHECK(DeleteRules::Plan({ .mayWait = false, .listed = false }) == (std::vector<Step>{ Step::kFlagDeleted, Step::kWantsDelete }));
}

TEST("cells: one not listed right is looked at now and then, said once and once more, and never forced")
{
	using Say = CellRules::Refusal::Say;
	const auto         start = CellRules::Refusal::Clock::time_point{} + 1h;
	CellRules::Refusal refusal;
	CHECK(refusal.Due(start));
	CHECK(refusal.Refused(start) == Say::kFirst);
	CHECK(!refusal.Due(start + 499ms));
	CHECK(refusal.Due(start + 500ms));
	CHECK(refusal.Refused(start + 500ms) == Say::kNothing);
	CHECK(refusal.Refused(start + 14s) == Say::kNothing);
	CHECK(refusal.Refused(start + 15s) == Say::kGaveUp);
	CHECK(refusal.Refused(start + 60s) == Say::kNothing);
	CHECK(refusal.Due(start + 61s));  // still looked at: it goes should the lists come right
}

TEST("cells: an item's cell is steady only while it is the same one in the same state")
{
	CellRules::Steady steady;
	CHECK(steady.Look(0x96F3, 7, 10) == 0);
	CHECK(steady.Look(0x96F3, 7, 50) == 40);
	CHECK(steady.Look(0x96F3, 6, 51) == 0);  // being detached
	CHECK(steady.Look(0x96F3, 4, 52) == 0);
	CHECK(steady.Look(0x96F3, 4, 90) == 38);  // detached, and left so
	CHECK(steady.Look(0, 0, 91) == 0);
	CHECK(steady.Look(0, 0, 131) == 40);  // in no cell
}

TEST("cells: the cells a reference has been in are kept, the oldest let go of, and a new one with its id begins with none")
{
	CellRules::Been been;
	CHECK(been.Of(0xFF000898).empty());
	been.In(0xFF000898, 0x96F3);
	been.In(0xFF000898, 0x16204);
	been.In(0xFF000898, 0x96F3);
	been.In(0xFF000898, 0);
	REQUIRE(been.Of(0xFF000898).size() == 2);
	CHECK(been.Of(0xFF000898).back() == 0x96F3);
	for (std::uint32_t cell = 1; cell <= CellRules::Been::MOST; ++cell) {
		been.In(0xFF000898, cell);
	}
	CHECK(been.Of(0xFF000898).size() == CellRules::Been::MOST);
	CHECK(been.Of(0xFF000898).front() == 1);
	been.Start(0xFF000898);
	CHECK(been.Of(0xFF000898).empty());
}

TEST("cells: a new actor at an address a cell had listed before it was placed is found, with that cell")
{
	const int            freed = 0;
	const int            other = 0;
	CellRules::Addresses before;
	before.Add(&freed, 0x96F3);
	CHECK(before.ListedBy(&freed) == 0x96F3u);
	CHECK(!before.ListedBy(&other));
}

TEST("cells wiring: actors are placed through the check, and every way out looks at the cells first")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto read = [&](const char* a_file) { return SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / a_file)); };
	const auto has = [](const std::string& a_code, std::string_view a_text) { return a_code.find(a_text) != std::string::npos; };
	// a_then is there, and after a_from: one not found at all is not "after".
	const auto after = [](const std::string& a_code, std::size_t a_from, std::string_view a_then) { return a_code.find(a_then, a_from) != std::string::npos; };
	// No actor of ours is placed past the check.
	const auto players = read("RemotePlayers.cpp");
	const auto leaving = read("RemotePlayersLeaving.cpp");
	const auto copies = read("NpcSyncCopies.cpp");
	std::string npcs;     // all of NpcSync's files
	std::string friends;  // and all of RemotePlayers', what they share among them
	int         files = 0;
	int         friendFiles = 0;
	for (const auto& entry : std::filesystem::directory_iterator(*root / "src" / "game")) {
		if (entry.path().extension() == ".cpp" && entry.path().stem().string().starts_with("NpcSync")) {
			npcs += SourceTree::WithoutComments(SourceTree::Read(entry.path()));
			++files;
		}
		if (entry.path().stem().string().starts_with("RemotePlayers")) {
			friends += SourceTree::WithoutComments(SourceTree::Read(entry.path()));
			++friendFiles;
		}
	}
	CHECK(files >= 9);
	CHECK(friendFiles >= 9);
	for (const auto* code : { &players, &copies }) {
		CHECK(has(*code, "CellLists::PlaceActor(base)"));
	}
	CHECK(!has(friends, "PlaceObjectAtMe("));
	CHECK(!has(npcs, "PlaceObjectAtMe("));
	// What is attached is looked at in each tick before the graveyard is, or everything would count as just attached.
	const auto tend = leaving.find("void TendGraveyard()");
	REQUIRE(tend != std::string::npos);
	const auto looked = leaving.find("CellLists::Tick();", tend);
	REQUIRE(looked != std::string::npos);
	CHECK(after(leaving, looked, "Tend(false);"));
	CHECK(looked < leaving.find("Tend(false);", tend));
	CHECK(has(leaving, ".cellTicks = CellLists::AttachedTicks(cell)"));
	CHECK(has(leaving, "Retire::Hides(facts) ? actor->Get3D()"));
	const auto listing = leaving.find("EngineDelete::ListingOf(actor.get())");
	REQUIRE(listing != std::string::npos);
	CHECK(after(leaving, listing, "EngineDelete::Delete(actor.get()"));
	CHECK(listing < leaving.find("EngineDelete::Delete(actor.get()"));
	// The one door to the collector asks for itself as well, and looks at what is left after.
	const auto door = read("EngineDelete.cpp");
	CHECK(has(door, ".listed = CellRules::MayCollect(ListingOf(a_ref), a_kind == Kind::kActor)"));
	const auto add = door.find("RE::GarbageCollector::GetSingleton()->Add(a_ref, true)");
	REQUIRE(add != std::string::npos);
	CHECK(after(door, add, "CellLists::CheckGone(a_ref, id)"));
	// An item: its cell steady, and looked at after the world let go of it, as that changes its cell.
	const auto drops = read("DropSync.cpp");
	const auto steady = drops.find("still < CellRules::SETTLE_TICKS");
	REQUIRE(steady != std::string::npos);
	const auto letGo = drops.find("LetGoOfWorld(ref);", steady);
	REQUIRE(letGo != std::string::npos);
	CHECK(after(drops, letGo, "EngineDelete::ListingOf(ref)"));
	CHECK(letGo < drops.find("EngineDelete::ListingOf(ref)", steady));
	CHECK(has(read("CellKeep.cpp"), "CellLists::Note(a_actor, parent);"));
}

TEST("cells: an actor goes from one cell's list to another's only when the game is done with both, and a detached one holds nothing up")
{
	using CellRules::MayMove;
	using CellRules::SETTLE_TICKS;
	CHECK(MayMove(true, SETTLE_TICKS, SETTLE_TICKS));
	CHECK(!MayMove(true, SETTLE_TICKS, SETTLE_TICKS - 1));  // the one under it only just attached
	CHECK(!MayMove(true, SETTLE_TICKS - 1, SETTLE_TICKS));  // the one it is in, too
	CHECK(MayMove(false, 0, SETTLE_TICKS));                 // left behind already: out of it before it goes
	CHECK(!MayMove(false, 0, 0));
}
