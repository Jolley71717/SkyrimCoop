#include "Test.h"

#include "SourceTree.h"
#include "Text.h"
#include "game/GoRules.h"

#include <map>
#include <string>
#include <vector>

// Go to a friend (docs/DESIGN.md, "Go to a friend"): whether a friend can be gone to, and whether there is a way out from
// where they are (src/game/GoRules.h). The menu's row is in MenuTests.cpp.

namespace
{
	using GoRules::Friend;
	using GoRules::Place;
	using GoRules::Reach;
	using GoRules::Why;

	constexpr Place TAMRIEL{ .world = 0x3C };
	constexpr Place SOVNGARDE{ .world = 0x2EE41 };
	constexpr Place HALL{ .cell = 0x100 };
	constexpr Place CAVE{ .cell = 0x200 };
	constexpr Place DEEP{ .cell = 0x201 };

	using Doors = std::map<Place, std::vector<Place>>;

	bool Out(const Place& a_from, const Doors& a_doors)
	{
		return GoRules::WayOut(a_from, [](const Place& a_at) { return a_at == TAMRIEL; }, [&](const Place& a_at) {
			const auto it = a_doors.find(a_at);
			return it != a_doors.end() ? it->second : std::vector<Place>{};
		});
	}
}

TEST("go to: a friend is reachable on foot, under water, in a fight or on a horse")
{
	CHECK(Reach({}) == Why::kNone);
	CHECK(Reach({ .mounted = true, .mountFlies = false }) == Why::kNone);
}

TEST("go to: a friend is not reachable while loading, in a menu, in their opening or in the air")
{
	CHECK(Reach({ .known = false }) == Why::kAway);
	CHECK(Reach({ .travelling = true }) == Why::kAway);
	CHECK(Reach({ .stopped = true }) == Why::kAway);
	CHECK(Reach({ .opening = true }) == Why::kOpening);
	CHECK(Reach({ .known = false, .opening = true }) == Why::kOpening);
	CHECK(Reach({ .inAir = true }) == Why::kAir);
	CHECK(Reach({ .mounted = true, .mountFlies = true }) == Why::kAir);
	CHECK(Reach({ .mounted = true }) == Why::kAir);  // a mount this game doesn't know may be a dragon
}

TEST("go to: a friend where there is no way out is not reachable, unless our player is in that very place already")
{
	CHECK(Reach({ .closed = true }) == Why::kClosed);
	CHECK(Reach({ .closed = true, .together = true }) == Why::kNone);
	CHECK(Reach({ .together = true }) == Why::kNone);
	// The other reasons hold there too, and the closed place is named before the air.
	CHECK(Reach({ .inAir = true, .closed = true }) == Why::kClosed);
	CHECK(Reach({ .inAir = true, .closed = true, .together = true }) == Why::kAir);
	CHECK(Reach({ .stopped = true, .closed = true }) == Why::kAway);
	CHECK(Reach({ .opening = true, .closed = true, .together = true }) == Why::kOpening);
}

TEST("go to: every reason has its text")
{
	for (const auto why : { Why::kAway, Why::kOpening, Why::kAir, Why::kClosed }) {
		const auto key = GoRules::WhyText(why);
		CHECK(key.starts_with("go.why."));
		CHECK(Text::Get(key) != key);
		CHECK(GoRules::WhyName(why) != "?");
	}
	CHECK(GoRules::WhyText(Why::kNone).empty());
}

TEST("go to: a world lets a player fast travel unless it says no, an interior only when it says yes")
{
	CHECK(!GoRules::Travels(true, false, false));  // an ordinary interior
	CHECK(GoRules::Travels(true, true, false));
	CHECK(GoRules::Travels(false, false, false));
	CHECK(!GoRules::Travels(false, false, true));  // Sovngarde
}

TEST("go to: there is a way out where fast travel is, and through doors that lead there")
{
	CHECK(Out(TAMRIEL, {}));
	CHECK(Out(CAVE, { { CAVE, { TAMRIEL } } }));
	CHECK(Out(DEEP, { { DEEP, { CAVE } }, { CAVE, { DEEP, TAMRIEL } } }));
}

TEST("go to: there is no way out of a room with no door, or whose doors lead only round or to a world like Sovngarde")
{
	CHECK(!Out(DEEP, {}));
	CHECK(!Out(SOVNGARDE, { { SOVNGARDE, { HALL } }, { HALL, { SOVNGARDE } } }));
	CHECK(!Out(DEEP, { { DEEP, { CAVE } }, { CAVE, { DEEP } }, { TAMRIEL, { DEEP } } }));  // a door in is no door out
}

TEST("go to: a search with no end stops, and keeps nobody away")
{
	std::size_t asked = 0;
	CHECK(GoRules::WayOut(CAVE, [](const Place&) { return false; }, [&](const Place& a_at) {
		++asked;
		return std::vector<Place>{ { .cell = a_at.cell + 1 } };
	}));
	CHECK(asked == GoRules::MOST_PLACES);
}

TEST("go to: a friend in a prison's cell is in jail, a visitor further off in the same building is not")
{
	using GoRules::InJail;
	const std::vector<GoRules::Spot> cells{ { 0.0f, 0.0f, 0.0f }, { 3000.0f, 0.0f, 0.0f } };
	CHECK(InJail({ 0.0f, 0.0f, 0.0f }, cells, false));
	CHECK(InJail({ -200.0f, 150.0f, 20.0f }, cells, false));
	CHECK(InJail({ 3100.0f, 0.0f, 0.0f }, cells, false));
	CHECK(!InJail({ 900.0f, 0.0f, 0.0f }, cells, false));
	CHECK(!InJail({ 0.0f, 0.0f, -600.0f }, cells, false));
}

TEST("go to: an interior marked as a jail counts as a whole, however far its marker is; another one does not")
{
	const std::vector<GoRules::Spot> entrance{ { 0.0f, 0.0f, 0.0f } };
	CHECK(GoRules::InJail({ 4000.0f, 0.0f, 0.0f }, entrance, true));  // Cidhna Mine
	CHECK(!GoRules::InJail({ 4000.0f, 0.0f, 0.0f }, entrance, false));
	CHECK(GoRules::InJail({ 900.0f, 0.0f, 0.0f }, {}, true));
	CHECK(!GoRules::InJail({ 900.0f, 0.0f, 0.0f }, {}, false));
}

TEST("go to: a friend in a cell is not reachable, from elsewhere or from the same prison")
{
	CHECK(Reach({ .jailed = true }) == Why::kClosed);
	CHECK(Reach({ .jailed = true, .together = true }) == Why::kClosed);
	CHECK(Reach({ .jailed = true, .closed = true, .together = true }) == Why::kClosed);
}

TEST("go: a cave that opens only onto an island with no way off leads back to it; one with another door out does not")
{
	constexpr Place ISLAND{ .world = 0x94B35 };
	const Doors     doors{ { ISLAND, { CAVE } }, { CAVE, { ISLAND, DEEP } }, { DEEP, { CAVE } } };
	const auto      leads = [](const Place& a_from, const Place& a_to, const Doors& a_doors) {
        return GoRules::LeadsBackTo(a_from, a_to, [](const Place& a_place) { return a_place == TAMRIEL; }, [&](const Place& a_place) {
            const auto it = a_doors.find(a_place);
            return it != a_doors.end() ? it->second : std::vector<Place>{};
        });
	};
	CHECK(leads(ISLAND, ISLAND, doors));
	CHECK(leads(CAVE, ISLAND, doors));
	CHECK(leads(DEEP, ISLAND, doors));
	CHECK(!leads(TAMRIEL, ISLAND, doors));
	CHECK(!leads(HALL, ISLAND, doors));
	CHECK(!leads(Place{}, Place{}, doors));
	auto open = doors;
	open[DEEP].push_back(TAMRIEL);
	CHECK(!leads(DEEP, ISLAND, open));
	CHECK(!leads(CAVE, ISLAND, open));  // the island is next door, and there is a way out as well
}
