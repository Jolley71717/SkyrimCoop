#include "Test.h"

#include "SourceTree.h"
#include "game/GuildEndRules.h"
#include "game/SafeSpot.h"

#include <algorithm>
#include <array>
#include <optional>

using namespace GuildEndRules;

namespace
{
	constexpr float OUT_AT = -6333.0f, TOP_AT = -5912.0f, FLOOR_AT = -7640.0f;

	Flood Hall(float a_water)
	{
		return { .here = true, .due = true, .taken = false, .shut = true, .at = a_water, .out = OUT_AT, .top = TOP_AT };
	}
	// What is done over so many looks, the water going up by a_rise each.
	std::array<int, 3> Looks(FloodWatch& a_watch, Flood a_flood, int a_looks, float a_rise = 0.0f)
	{
		std::array<int, 3> out{};
		for (int i = 0; i < a_looks; ++i) {
			++out[static_cast<std::size_t>(a_watch.Look(a_flood))];
			a_flood.at = (std::min)(a_flood.at + a_rise, a_flood.top);
		}
		return out;
	}
	constexpr std::size_t RAISED = 1, OPENED = 2;
}

TEST("guild end: water that stands low in the hall with Mercer dead is raised, and one that rises is left to itself")
{
	FloodWatch dry;
	CHECK(Looks(dry, Hall(FLOOR_AT), STANDS_STILL)[RAISED] == 0);  // the script waits too, before it moves it
	CHECK(Looks(dry, Hall(FLOOR_AT), 1)[RAISED] == 1);
	CHECK(Looks(dry, Hall(FLOOR_AT), STANDS_STILL)[RAISED] == 1);  // a call that came to nothing is made again
	FloodWatch rising;
	CHECK(Looks(rising, Hall(FLOOR_AT), 400, 9.0f)[RAISED] == 0);
	FloodWatch full;
	CHECK(Looks(full, Hall(TOP_AT - 1.0f), 100)[RAISED] == 0);
}

TEST("guild end: nothing is done to the hall before Mercer is dead, nor while our player is elsewhere")
{
	FloodWatch watch;
	auto       alive = Hall(FLOOR_AT);
	alive.due = false;
	auto away = Hall(TOP_AT);
	away.taken = true;
	away.here = false;
	CHECK(Looks(watch, alive, 200)[0] == 200);
	CHECK(Looks(watch, away, 200)[0] == 200);
	CHECK(FLOODS.front() == 45);  // his death
	CHECK(OPENS.front() == 50);   // the Key taken: until then the hall is shut, and whoever is in it goes back for it
}

TEST("guild end: the rocks are taken off the way out once the water stands there and the Key is taken, whatever stage came since")
{
	FloodWatch watch;
	auto       flood = Hall(OUT_AT + 1.0f);
	CHECK(Looks(watch, flood, 5, 9.0f)[OPENED] == 0);  // the Key is still down there
	flood.taken = true;
	CHECK(Looks(watch, flood, STILL_SHUT - 1, 9.0f)[OPENED] == 0);  // the script's own turn
	CHECK(Looks(watch, flood, 1, 9.0f)[OPENED] == 1);
	auto low = Hall(OUT_AT - 50.0f);
	low.taken = true;
	FloodWatch below;
	CHECK(Looks(below, low, 5)[OPENED] == 0);
	auto open = Hall(TOP_AT);
	open.taken = true;
	open.shut = false;
	CHECK(Looks(below, open, 100)[OPENED] == 0);  // as ever
}

TEST("guild end: the armour is given once, to a player the stone never gave it to")
{
	StoneWatch watch;
	const auto gives = [&](bool a_past, std::optional<bool> a_done, bool a_free, int a_looks) {
		int out = 0;
		for (int i = 0; i < a_looks; ++i) {
			out += watch.Gives(a_past, a_done, a_free) ? 1 : 0;
		}
		return out;
	};
	CHECK(gives(false, false, true, 100) == 0);          // the stone still gives it
	CHECK(gives(true, true, true, 100) == 0);            // had: sold, stored or lost since
	CHECK(gives(true, std::nullopt, true, 100) == 0);    // not known
	CHECK(gives(true, false, false, 100) == 0);          // in a talk or a fight
	CHECK(gives(true, false, true, SETTLES - 1) == 0);   // the stone's own run may not be over
	CHECK(gives(true, false, true, 1) == 1);
	CHECK(std::ranges::none_of(STONE_SHUT, [](std::uint16_t a_stage) { return a_stage < 45; }));
	CHECK(std::ranges::contains(STONE_SHUT, 200));  // a late joiner's, an old save's
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/GuildEnd.cpp"));
	const auto kept = code.find("Scripts::SetAtOnce(script, GuildEndRules::STONE_DONE, 1,");
	const auto hands = code.find("Keeps::HandOver(");
	REQUIRE(kept != std::string::npos && hands != std::string::npos);
	CHECK(kept < hands);  // never twice: it is written down first
}

TEST("guild end: Karliah and Brynjolf are both counted where both stand, whichever games run them")
{
	const auto counts = [](WalkWatch& a_watch, const Walk* a_walk, bool a_there, std::optional<std::int32_t> a_counted, std::uint32_t a_looks) {
		int out = 0;
		for (std::uint32_t i = 0; i < a_looks; ++i) {
			out += a_watch.Counts(a_walk, a_there, a_counted) ? 1 : 0;
		}
		return out;
	};
	const auto circle = WalkAt(52);
	const auto suit = WalkAt(40);
	REQUIRE(circle && suit && WalkAt(10));
	CHECK(!WalkAt(50) && !WalkAt(55));
	for (const int here : { 0, 1 }) {  // none or one of the two is ours to run
		WalkWatch watch;
		CHECK(counts(watch, circle, true, here, STOOD) == 0);
		CHECK(counts(watch, circle, true, here, 1) == 1);
	}
	WalkWatch watch;
	CHECK(counts(watch, circle, true, 2, 100) == 0);
	CHECK(counts(watch, circle, false, 1, 100) == 0);  // one is still on the way
	CHECK(counts(watch, circle, true, std::nullopt, 100) == 0);
	CHECK(counts(watch, suit, true, 1, 100) > 0);
	WalkWatch theirs;
	CHECK(counts(theirs, suit, true, 0, NONE_HERE) == 0);  // both ended elsewhere: the stage comes from there
	CHECK(counts(theirs, suit, true, 0, 1) == 1);              // ... or the friends left before: one is counted
	CHECK(counts(theirs, suit, true, 1, STOOD) == 1);          // ... and then the other
	WalkWatch gone;
	CHECK(counts(gone, suit, false, 0, 100) == 0);
	WalkWatch next;
	CHECK(counts(next, suit, true, 1, STOOD) == 0);
	CHECK(counts(next, circle, true, 1, STOOD) == 0);  // another walk begins anew
}

TEST("guild end: the gate Karliah opens is opened where it stayed shut, and only then")
{
	const auto opens = [](bool a_due, bool a_here, std::optional<bool> a_open, std::uint32_t a_looks) {
		GateWatch watch;
		int       out = 0;
		for (std::uint32_t i = 0; i < a_looks; ++i) {
			out += watch.Opens(a_due, a_here, a_open) ? 1 : 0;
		}
		return out;
	};
	CHECK(opens(true, true, false, GATE_SHUT - 1) == 0);  // it may be rising
	CHECK(opens(true, true, false, GATE_SHUT) == 1);
	CHECK(opens(true, true, true, 100) == 0);
	CHECK(opens(false, true, false, 100) == 0);  // she has not pulled the bar yet
	CHECK(opens(true, false, false, 100) == 0);
	CHECK(opens(true, true, std::nullopt, 100) == 0);
}

TEST("guild end: the hall's shakes reach nobody outside it, and all others are the game's")
{
	CHECK(Shakes(FIGHT_MAKER, HALL) && Shakes(WATER_MAKER, HALL));
	CHECK(!Shakes(FIGHT_MAKER, 0x000527F2) && !Shakes(WATER_MAKER, 0x0000003C));
	CHECK(Shakes(0x00012345, 0x000527F2) && Shakes(0, 0));
}

TEST("group down: a place that water has come over since is no place to get up")
{
	CHECK(!SafeSpot::Drowned(-7100.0f, std::nullopt, std::nullopt));
	CHECK(!SafeSpot::Drowned(-7100.0f, -7640.0f, -7050.0f));  // to the hips
	CHECK(SafeSpot::Drowned(-7100.0f, -7640.0f, -6300.0f));
	CHECK(SafeSpot::Drowned(-7100.0f, std::nullopt, -6300.0f));
	CHECK(!SafeSpot::Drowned(-7100.0f, -6300.0f, -6300.0f));  // a dry room under a pool: it was so as they stood there
	CHECK(!SafeSpot::Drowned(-7100.0f, -6300.0f, -7640.0f));
	// The height is kept with each place of the way.
	const SafeSpot::Place here{ .cell = HALL };
	SafeSpot::Way         way;
	const auto            clear = [](const SafeSpot::Point&, const SafeSpot::Point&, float) { return SafeSpot::Met{}; };
	for (int i = 0; i < 4; ++i) {
		way.Keep(here, { .at = { 100.0f * static_cast<float>(i), 0.0f, -7100.0f }, .calm = true, .water = i < 2 ? -6300.0f : -7640.0f }, SafeSpot::BODY, clear);
	}
	const auto found = way.Find(here, { 300.0f, 0.0f, -7100.0f }, SafeSpot::BODY, clear, [](const SafeSpot::Point&) { return true; },
		[](const SafeSpot::Sample& a_one) { return !SafeSpot::Drowned(a_one.at.z, a_one.water, -6300.0f); });
	REQUIRE(found.spot.has_value());
	CHECK(found.spot->at.x < 150.0f);
	const auto root = SourceTree::Root();
	REQUIRE(root);
	CHECK(SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/SafeSpots.cpp")).contains("SafeSpot::Drowned(at.z, a_sample.water, Water::HeightAt(at, cell))"));
	CHECK(SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/SafeSpots.cpp")).contains("sample.water = Water::HeightAt("));
}
