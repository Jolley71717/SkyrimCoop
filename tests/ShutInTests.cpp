#include "Test.h"

#include "SourceTree.h"
#include "game/ShutInRules.h"

#include <algorithm>
#include <initializer_list>
#include <string_view>

using namespace ShutInRules;

namespace
{
	const Clock::time_point T0 = Clock::time_point{} + 1h;

	constexpr At In(float a_x, float a_y, float a_z = 0.0f) { return { .cell = PARTY, .x = a_x, .y = a_y, .z = a_z }; }
	constexpr At Out(float a_x, float a_y, float a_z) { return { .world = TAMRIEL, .x = a_x, .y = a_y, .z = a_z }; }
}

TEST("shut in: the party's side of the locked doors is the hall, the bar, the passage and the front court")
{
	for (const auto& at : { In(-287, 500), In(-596, 18), In(-300, -300), In(900, -100), In(-500, -660), In(-1000, 20), In(-1660, -90), In(-1500, -600), Out(-79908, 114476, -2273), Out(-79289, 111760, -2545) }) {
		CHECK(PartySide(at));
	}
	// the kitchen with its chest, the guards' rooms, upstairs, the yard behind, the road outside, the hills beside the court
	for (const auto& at : { In(-911, -152), In(-1200, -260), In(-900, -600), In(-363, -844), In(1000, -1440), In(-1400, -1100, 288), In(-1400, -600, 288), Out(-80776, 114700, -2280), Out(-81244, 116429, -2124),
			 Out(-79214, 111400, -2571), Out(-78300, 113000, -2500) }) {
		CHECK(!PartySide(at));
	}
	CHECK(!PartySide({ .cell = 0x0007DCFC, .x = -287, .y = 500 }));  // another room at the same spot
	CHECK(!PartySide({ .cell = PARTY + 1, .world = TAMRIEL, .x = -80000, .y = 113000, .z = -2500 }));
}

TEST("shut in: a friend past the doors is in one of the embassy's other rooms")
{
	CHECK(Beyond(In(-911, -152), EMBASSY));
	CHECK(Beyond({ .cell = 0x0007DCFC }, EMBASSY));
	CHECK(!Beyond(In(-287, 500), EMBASSY));          // still at the party
	CHECK(!Beyond({ .cell = BARRACKS }, EMBASSY));   // that leads back to the court
	CHECK(!Beyond({ .cell = 0x000133C6 }, 0x00013163));  // at the inn
	CHECK(!Beyond(Out(-81244, 116429, -2124), EMBASSY));
}

TEST("shut in: only with every way out locked, from the stage that locks them to the one that ends it")
{
	const Facts all{ .shut = true, .inside = true, .locked = true };
	CHECK(ShutIn(all));
	for (const auto change : std::initializer_list<void (*)(Facts&)>{ [](Facts& a_f) { a_f.shut = false; }, [](Facts& a_f) { a_f.over = true; }, [](Facts& a_f) { a_f.inside = false; }, [](Facts& a_f) { a_f.locked = false; },
			 [](Facts& a_f) { a_f.keyHere = true; }, [](Facts& a_f) { a_f.changed = true; } }) {
		auto facts = all;
		change(facts);
		CHECK(!ShutIn(facts));
	}
}

TEST("shut in: the rows are the Hall of Valor, Sovngarde once its quest is over, and the embassy before and after the group has left")
{
	REQUIRE(ROWS.size() == 10);
	const auto& [valor, home, before, after, tower, house, shack, killed, hall, kilkreath] = ROWS;
	CHECK(std::string_view{ valor.quest } == "MQ305" && valor.shuts == 100 && valor.over == 300);
	CHECK(valor.inside({ .cell = VALOR }) && !valor.inside({ .world = SOVNGARDE }) && !valor.inside(In(-287, 500)));
	CHECK(std::ranges::none_of(valor.locks, [](std::uint32_t a_door) { return a_door == 0; }));
	// only to one on the field: whoever is at home would take them away from the end of the story
	CHECK(valor.friendOut({ .world = SOVNGARDE }, 0) && !valor.friendOut({ .cell = VALOR }, 0) && !valor.friendOut({ .world = TAMRIEL }, 0));
	CHECK(valor.door != 0 && valor.world == SOVNGARDE && valor.proof[0] == 0);

	CHECK(std::string_view{ home.quest } == "MQ305" && home.shuts == 300 && home.over == 260 && home.controls);
	CHECK(home.inside({ .cell = VALOR }) && home.inside({ .world = SOVNGARDE }) && !home.inside({ .world = TAMRIEL }));
	CHECK(!home.friendOut && home.locks[0] == 0 && home.marker != 0);

	CHECK(before.shuts == 165 && before.over == 230 && before.proof[0] == 180);
	CHECK(before.inside(In(-287, 500)) && before.inside(Out(-79908, 114476, -2273)));
	CHECK(before.friendOut({ .cell = 0x0007DCFC }, EMBASSY) && !before.friendOut({ .cell = 0x000133C6 }, 0x00013163));
	CHECK(!PartySide(before.spot) && before.spot.cell == PARTY && !before.door && !before.marker);  // past the doors, not out: the gate is locked still

	CHECK(after.shuts == 230 && after.over == 0 && after.proof[0] == 0);
	CHECK(after.inside(In(-287, 500)) && !after.inside(Out(-79908, 114476, -2273)));  // in the court: the gate can be picked
	CHECK(after.friendOut({ .cell = 0x000133C6 }, 0) && !after.friendOut(In(-300, 0), EMBASSY));
	CHECK(after.door == 0x0007C98F && after.world == TAMRIEL);
	// the tower: locked before 70 too, as the quest wants it. A friend who is on to the Sanctuary is not gone to
	CHECK(std::string_view{ tower.quest } == "DB09" && tower.shuts == 70 && tower.over == 200 && tower.proof[0] == 0);
	CHECK(tower.inside({ .cell = TOWER }) && !tower.inside({ .world = SOLITUDE }));
	CHECK(tower.locks[0] == 0x000199D9 && tower.locks[1] == 0x00075B5B);
	CHECK(tower.friendOut({ .world = SOLITUDE }, 0) && !tower.friendOut({ .cell = TOWER }, 0) && !tower.friendOut({ .world = TAMRIEL }, 0));
	CHECK(tower.door == 0x000199D9 && tower.world == SOLITUDE);
	CHECK(std::string_view{ house.quest } == "DA10" && house.shuts == 500 && house.over == 0 && house.proof[0] == 0);
	CHECK(house.inside({ .cell = HOUSE }) && !house.inside({ .world = MARKARTH }));
	CHECK(house.friendOut({ .world = MARKARTH }, 0) && !house.friendOut({ .cell = HOUSE }, 0) && !house.friendOut({ .world = SOLITUDE }, 0));
	CHECK(house.locks[0] == 0x00018BF9 && house.door == 0x00018BF9 && house.world == MARKARTH);
	for (const auto& row : { shack, killed }) {
		CHECK(std::string_view{ row.quest } == "DB02" && row.proof[0] == 0 && row.keyOnBody && !row.friendOut);
		CHECK(row.inside({ .cell = SHACK }) && !row.inside({ .world = TAMRIEL }));
		CHECK(row.locks[0] == 0x00050F28 && row.locks[1] == 0 && row.door == 0x00050F28 && row.world == TAMRIEL);
	}
	// not at 10 or 30: she waits for a captive's death, and has the key for whoever talks with her then. The two never move at once
	CHECK(shack.shuts == 40 && shack.over == killed.shuts && killed.shuts == 220 && killed.over == 0);
	// Harkon's hall: whoever stands before its door with 8 done is let in, not out; not one inside, nor anywhere else outdoors
	CHECK(std::string_view{ hall.quest } == "DLC1VQ02" && hall.shuts == 8 && hall.over == 200 && hall.proof[0] == 0);
	CHECK(std::string_view{ hall.plugin } == "Dawnguard.esm" && hall.locks[0] == 0x00002888 && hall.locks[1] == 0);
	CHECK(hall.inside(Out(-175977, 148400, -12278)) && hall.inside(Out(-176013, 148335, -12280)));
	CHECK(!hall.inside(Out(-174000, 148400, -12278)) && !hall.inside({ .cell = HALL }) && !hall.inside({ .world = SOVNGARDE, .x = -175977, .y = 148400 }));
	CHECK(hall.friendOut({ .cell = HALL }, 0) && !hall.friendOut(Out(-175977, 148400, -12278), 0) && !hall.friendOut({ .cell = 0xFFFFFFFF }, 0));
	CHECK(hall.spot.cell == HALL && hall.told == Told::kHall);
	// Kilkreath: from the sword on, also where its stage was left out (its stand is gone then); behind the door, not before it
	CHECK(std::string_view{ kilkreath.quest } == "DA09" && kilkreath.shuts == 450 && kilkreath.over == 0 && kilkreath.proof[0] == 0);
	CHECK(kilkreath.gone == 0x0007F829 && kilkreath.own == &KILKREATH_DOOR && kilkreath.locks[0] == 0x0009BE57 && kilkreath.locks[1] == 0);
	for (const float x : { 9300.0f, 10127.0f, 11296.0f, 13373.0f }) {
		CHECK(kilkreath.inside({ .cell = KILKREATH, .x = x, .y = 2086, .z = 960 }));
	}
	CHECK(!kilkreath.inside({ .cell = KILKREATH, .x = 8032, .y = 2080, .z = 1388 }) && !kilkreath.inside({ .cell = KILKREATH, .x = 8900, .y = 2656, .z = 1824 }) && !kilkreath.inside({ .cell = HALL, .x = 13373 }));
	CHECK(kilkreath.friendOut({ .cell = KILKREATH, .x = 7968, .y = 5536 }, 0) && kilkreath.friendOut(Out(-93859, 99321, -7025), 0));
	CHECK(!kilkreath.friendOut({ .cell = KILKREATH, .x = 12000, .y = 2080 }, 0) && !kilkreath.friendOut(Out(-93596, 101317, 14262), 0));
	CHECK(kilkreath.friendOut(Out(54000, -20000, 32000), 0));  // on a mountain elsewhere
	CHECK(kilkreath.marker == 0x0004E4EA && kilkreath.told == Told::kHome && !kilkreath.controls);
	for (const auto& row : ROWS) {
		CHECK((row.plugin != nullptr) == (&row == &hall));
		CHECK((row.waits != nullptr) == (&row == &home));
		CHECK((row.gone != 0) == (&row == &kilkreath));
		CHECK((row.own != nullptr) == (&row == &kilkreath));
		CHECK((row.door != 0) + (row.marker != 0) + (row.spot.cell != 0) == 1);  // one way out for whoever is alone
	}
}

namespace
{
	// In a place where the game played alone may have put them: no proof.
	bool ToFriend(Watch& a_watch, bool a_shutIn, bool a_friend, Clock::time_point a_now) { return a_watch.Look(a_shutIn, false, a_friend, a_now) == Way::kFriend; }
}

TEST("shut in: brought after ten seconds, asked again while they can't be, three times at most")
{
	Watch watch;
	CHECK(!ToFriend(watch, true, true, T0));
	CHECK(!ToFriend(watch, true, true, T0 + SETTLES - 1s));
	CHECK(ToFriend(watch, true, true, T0 + SETTLES));  // a fight: not moved
	CHECK(!ToFriend(watch, true, true, T0 + SETTLES + 1s));
	CHECK(ToFriend(watch, true, true, T0 + SETTLES + AGAIN));
	auto now = T0 + SETTLES + AGAIN;
	for (int k = 0; k < MOST; ++k) {
		watch.Moved(Way::kFriend, now);
		CHECK(!ToFriend(watch, true, true, now + 1s));  // the move is under way
		now += SETTLES;
		CHECK(ToFriend(watch, true, true, now) == (k + 1 < MOST));
	}
	CHECK(!ToFriend(watch, false, true, now + 2h));  // out: another time is another time
	CHECK(!ToFriend(watch, true, true, now + 3h));
	CHECK(ToFriend(watch, true, true, now + 3h + SETTLES));
}

TEST("shut in: where the game played alone may have done it nobody is moved until a friend was past the doors")
{
	Watch watch;
	for (int s = 0; s < 600; ++s) {
		CHECK(watch.Look(true, false, false, T0 + std::chrono::seconds(s)) == Way::kNone);
	}
	CHECK(watch.Look(true, false, true, T0 + 600s) == Way::kFriend);  // in a talk: not moved
	// and they quit
	for (int s = 601; s < 620; ++s) {
		CHECK(watch.Look(true, false, false, T0 + std::chrono::seconds(s)) == Way::kNone);
	}
	CHECK(watch.Look(true, false, false, T0 + 620s) == Way::kAlone);
	// a stay begins anew
	CHECK(watch.Look(false, false, false, T0 + 700s) == Way::kNone);
	CHECK(watch.Look(true, false, false, T0 + 701s) == Way::kNone);
	CHECK(watch.Look(true, false, false, T0 + 800s) == Way::kNone);
}

TEST("shut in: a friend who quits before our player is brought to them leaves nobody behind")
{
	Watch watch;
	CHECK(watch.Look(true, false, true, T0) == Way::kNone);
	CHECK(watch.Look(true, false, false, T0 + 1s) == Way::kNone);
	CHECK(watch.Look(true, false, false, T0 + ALONE) == Way::kAlone);
}

TEST("shut in: with no friend to go to, put where the row says, once")
{
	Watch watch;
	CHECK(watch.Look(true, true, false, T0) == Way::kNone);
	CHECK(watch.Look(true, true, false, T0 + ALONE - 1s) == Way::kNone);  // a session may be on its way
	CHECK(watch.Look(true, true, false, T0 + ALONE) == Way::kAlone);      // a talk: not moved
	CHECK(watch.Look(true, true, false, T0 + ALONE + 1s) == Way::kNone);
	CHECK(watch.Look(true, true, false, T0 + ALONE + AGAIN) == Way::kAlone);
	watch.Moved(Way::kAlone, T0 + ALONE + AGAIN);
	for (int s = 0; s < 120; ++s) {
		CHECK(watch.Look(true, true, false, T0 + 60s + std::chrono::seconds(s)) == Way::kNone);
	}
	CHECK(watch.Look(true, true, true, T0 + 1h) == Way::kFriend);  // still to a friend who comes
}

TEST("shut in: not taken home while a friend still plays there, but not kept for ever")
{
	Watch watch;
	for (int s = 0; s < 1200; ++s) {
		CHECK(watch.Look(true, true, false, T0 + std::chrono::seconds(s), true) == Way::kNone);
	}
	CHECK(watch.Look(true, true, false, T0 + WAITS + ALONE, true) == Way::kAlone);  // they may be left there both
	Watch fight;
	for (int s = 0; s < 2400; ++s) {
		CHECK(fight.Look(true, true, false, T0 + std::chrono::seconds(s), true, s % 300 < 200) == Way::kNone);  // with pauses
	}
	CHECK(fight.Look(true, true, false, T0 + 2400s + WAITS + ALONE, true) == Way::kAlone);
	Watch other;
	CHECK(other.Look(true, true, false, T0, true) == Way::kNone);
	CHECK(other.Look(true, true, false, T0 + 60s, true) == Way::kNone);
	CHECK(other.Look(true, true, false, T0 + 61s) == Way::kNone);  // the friend is gone: from now
	CHECK(other.Look(true, true, false, T0 + 60s + ALONE) == Way::kAlone);
}

TEST("shut in: a friend is gone to before that, also after a loading screen of theirs, and three moves that were no way out end it")
{
	Watch watch;
	CHECK(watch.Look(true, true, false, T0) == Way::kNone);
	CHECK(watch.Look(true, true, true, T0 + 5s) == Way::kNone);
	CHECK(watch.Look(true, true, false, T0 + 6s) == Way::kNone);
	CHECK(watch.Look(true, true, false, T0 + ALONE + 4s) == Way::kNone);  // counted from when they were last there
	CHECK(watch.Look(true, true, true, T0 + ALONE + 4500ms) == Way::kFriend);
	auto now = T0 + 1min;
	for (int k = 0; k < MOST; ++k) {
		CHECK(watch.Look(true, true, true, now) == Way::kFriend);
		watch.Moved(Way::kFriend, now);
		now += SETTLES;
	}
	CHECK(watch.Look(true, true, true, now) == Way::kNone);
	CHECK(watch.Look(true, true, true, now + ALONE) == Way::kAlone);
}

TEST("shut out: whoever uses a door a quest locked behind a friend is let through it, and only then")
{
	const DoorFacts all{ .running = true, .shut = true, .locked = true, .friendIn = true };
	CHECK(Judge(all) == Through::kYes);
	for (const auto change : std::initializer_list<void (*)(DoorFacts&)>{ [](DoorFacts& a_f) { a_f.running = false; }, [](DoorFacts& a_f) { a_f.shut = false; }, [](DoorFacts& a_f) { a_f.over = true; }, [](DoorFacts& a_f) { a_f.locked = false; } }) {
		auto facts = all;
		change(facts);
		facts.needed = true;
		CHECK(Judge(facts) == Through::kNotOurs);  // failed, not so far, past it, or the game's own door opens
	}
	// with nobody in there only where the quest can go on: nobody is locked in with one that can't
	auto alone = all;
	alone.friendIn = false;
	CHECK(Judge(alone) == Through::kNobody);
	alone.needed = true;
	CHECK(Judge(alone) == Through::kYes);
}

TEST("shut out: not into a friend's fight out of there, but in once they are gone")
{
	DoorFacts facts{ .running = true, .shut = true, .locked = true, .uproar = true, .friendIn = true, .needed = true };
	CHECK(Judge(facts) == Through::kUproar);
	facts.friendIn = false;
	facts.friendNear = true;  // on the bridge, or on a loading screen
	CHECK(Judge(facts) == Through::kUproar);
	facts.friendNear = false;
	CHECK(Judge(facts) == Through::kYes);
	facts.uproar = false;  // before the murder a friend before the door too is in nobody's way
	facts.friendNear = true;
	CHECK(Judge(facts) == Through::kYes);
}

TEST("shut out: the doors are the Emperor's tower and the abandoned house, each from its lock to where people are let out again")
{
	REQUIRE(DOORS.size() == 2);
	const auto& [tower, house] = DOORS;
	CHECK(std::string_view{ tower.quest } == "DB09" && tower.door == 0x00037F3D && tower.shuts == 20 && tower.over == 70 && tower.uproar == 60);
	CHECK(tower.needs[0].alias == 2 && tower.needs[0].until == 50 && tower.needs[1].alias == 3 && tower.needs[1].until == 60);
	CHECK(std::string_view{ house.quest } == "DA10" && house.door == 0x0001CDD2 && house.shuts == 15 && house.over == 80 && house.uproar == 0);
	CHECK(house.needs[0].alias == 21 && house.needs[0].until == 70 && house.needs[1].until == 0);
	CHECK(DoorOf(0x00037F3D) == &tower && DoorOf(0x0001CDD2) == &house);
	CHECK(!DoorOf(0) && !DoorOf(0x000199D9) && !DoorOf(0x00018BF9));  // from inside: the quest's own lock holds
	for (const auto& row : ROWS) {
		for (const auto& door : DOORS) {
			// nobody is let in where a row would bring them out at once
			CHECK(std::string_view{ row.quest } != door.quest || row.shuts >= door.over);
		}
	}
}

TEST("shut out: by our player's own use of the door, to where the door itself leads")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/ShutIn.cpp"));
	CHECK(code.contains("a_event->actionRef->IsPlayerRef() && ShutInRules::DoorOf(a_event->objectActivated->GetFormID())"));
	CHECK(code.contains("ShutInRules::DoorOf(pressed.exchange(0)); door && LocalPlayer::InWorld()"));
	const auto look = code.find("void LookAtDoor(");
	REQUIRE(look != std::string::npos);
	CHECK(code.find("LookAtDoor(", look + 20) == code.rfind("LookAtDoor("));  // nothing but that use asks
	CHECK(code.contains(".running = stages->running"));
	CHECK(code.contains("room.cell != 0 && Locked(a_door.door)"));
	CHECK(code.contains("Bring::MoveToSpot({ .cell = room.cell, .x = data->position.x"));
	CHECK(code.contains("actor->IsDead() || actor->IsDisabled()"));
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	CHECK(main.contains("ShutIn::Install();"));
}

TEST("shut in: moved by the rule that brings a friend, which no talk, menu or fight passes, and forgotten with the world")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/ShutIn.cpp"));
	CHECK(code.contains("Bring::Move(to->id"));
	CHECK(code.contains("Bring::MoveToSpot(*spot)"));
	CHECK(code.contains("shutIn && Waits(a_row), RE::PlayerCharacter::GetSingleton()->IsInCombat())"));
	CHECK(code.contains("sky->ReleaseWeatherOverride();"));
	CHECK(code.contains("return !key || RE::PlayerCharacter::GetSingleton()->GetInventoryCounts("));  // whoever has the key walks out
	CHECK(code.contains("out.keyHere = a_row.keyOnBody && out.shut && out.locked && KeyHere(IdOf(a_row, a_row.locks[0]));"));
	// a row of another plugin: each of its ids by that plugin's place, each cell it asks about without it
	CHECK(code.contains("a_door == 0 || Locked(IdOf(a_row, a_door))"));
	CHECK(code.contains("a_row.inside(For(a_row, a_at))"));
	CHECK(code.contains("a_row.friendOut(For(a_row, at), "));
	CHECK(code.contains(".cell = IdOf(a_row, a_row.spot.cell)"));
	CHECK(code.contains("out.shut = Done(a_row.quest, a_row.shuts) || Gone(a_row);"));
	CHECK(code.contains("return thing && thing->IsDisabled();"));
	CHECK(code.contains("&& QuestMends::Stands(*a_row.own) != QuestMendRules::Answer::kStands;"));
	CHECK(code.contains("(body && body->IsDead())"));  // Astrid alive, a friend's talk with her done, gives nobody her key
	CHECK(code.contains("&& Bring::Reachable(one.id, SpotOf(one))"));  // one in Sovngarde or a place this game lacks is passed over
	CHECK(!code.contains("MoveOurs("));
	CHECK(!code.contains("MoveTo("));
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	CHECK(!session.contains("ShutIn::"));  // also with no session, and a session's end forgets nothing
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	CHECK(main.contains("ShutIn::Frame();"));
	std::size_t forgets = 0, clears = 0;
	for (auto at = main.find("PutBy::ForgetWorld();"); at != std::string::npos; at = main.find("PutBy::ForgetWorld();", at + 1)) {
		++forgets;
	}
	for (auto at = main.find("ShutIn::ForgetWorld();"); at != std::string::npos; at = main.find("ShutIn::ForgetWorld();", at + 1)) {
		++clears;
	}
	CHECK(forgets == 3 && clears == forgets);  // a load, a new game, a revert
	const auto bring = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Bring.cpp"));
	const auto spot = bring.find("Answer MoveToSpot(");
	REQUIRE(spot != std::string::npos);
	CHECK(bring.find("BringRules::Refuse(", spot) <= bring.find("MoveInto(player", spot));
}
