#include "Test.h"

#include "SourceTree.h"
#include "game/ControlsRule.h"

#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// When our player's controls are given back because a quest that took them never will (src/game/ControlsRule.h). Whether the
// game's own function gives them back is seen in a game only: tools/fastlane/stuck.lane.

namespace
{
	using ControlsRule::Clock;
	using ControlsRule::Net;
	using ControlsRule::ROWS;
	using ControlsRule::Watch;
	using ControlsRule::Why;
	using std::chrono::milliseconds;
	using std::chrono::seconds;

	std::size_t RowOf(std::string_view a_quest)
	{
		for (std::size_t k = 0; k < ROWS.size(); ++k) {
			if (ROWS[k].quest == a_quest) {
				return k;
			}
		}
		return ROWS.size();
	}

	// A game looked at once a second: whether, and after how many seconds without movement, the controls are given back.
	struct Play
	{
		Watch               watch;
		Watch::Heres        heres{};
		ControlsRule::Player player;
		Clock::time_point   now = Clock::now();

		std::optional<ControlsRule::Back> Run(int a_looks, milliseconds a_every = seconds{ 1 }, int* a_at = nullptr)
		{
			for (int k = 0; k < a_looks; ++k) {
				now += a_every;
				if (const auto back = watch.Look(player, heres, now)) {
					if (a_at) {
						*a_at = k + 1;
					}
					return back;
				}
			}
			return std::nullopt;
		}
	};

	// Mercer's fight done by a friend (40), then our player walks into the room's trigger.
	Play Mercer()
	{
		Play play;
		auto& here = play.heres[RowOf("TG08B")];
		here.running = true;
		here.given = true;
		play.Run(5);
		here.atTrigger = true;
		play.player.canMove = false;
		return play;
	}

	// The council's scene begun here from the session's 52, its end (300) made before it took the controls (60).
	Play Council()
	{
		Play play;
		auto& here = play.heres[RowOf("MQ302")];
		here.running = true;
		here.given = true;
		play.Run(5);
		here.taken = true;
		play.player.canMove = false;
		return play;
	}
}

TEST("controls: a trigger that takes them after the quest's giving stage is done: given back after 30 s, not before")
{
	auto play = Mercer();
	int  at = 0;
	const auto back = play.Run(60, seconds{ 1 }, &at);
	REQUIRE(back.has_value());
	CHECK(ROWS[back->row].quest == "TG08B");
	CHECK(back->why == Why::kGivenAlready);
	CHECK(at == 30);
}

TEST("controls: a scene's stage that takes them after the giving stage is done: given back")
{
	auto play = Council();
	const auto back = play.Run(60);
	REQUIRE(back.has_value());
	CHECK(ROWS[back->row].quest == "MQ302");
	CHECK(back->why == Why::kGivenAlready);
}

TEST("controls: nothing while our player can move, whatever the quests say")
{
	auto play = Mercer();
	play.player.canMove = true;
	CHECK(!play.Run(300).has_value());
	auto council = Council();
	council.player.canMove = true;
	CHECK(!council.Run(300).has_value());
}

TEST("controls: off for less than 30 s, again and again, is nothing")
{
	auto play = Mercer();
	for (int k = 0; k < 10; ++k) {
		play.player.canMove = false;
		CHECK(!play.Run(29).has_value());
		play.player.canMove = true;
		play.Run(1);
	}
}

TEST("controls: the giving stage still to come is the quest's own: nothing")
{
	auto play = Mercer();
	play.heres[RowOf("TG08B")].given = false;
	CHECK(!play.Run(300).has_value());
	auto council = Council();
	council.heres[RowOf("MQ302")].given = false;
	council.heres[RowOf("MQ302")].scene = true;  // its talks go on
	CHECK(!council.Run(300).has_value());
}

TEST("controls: a giving stage done between two looks, then the trigger: given back")
{
	Play play;
	play.heres[RowOf("TG08B")].running = true;
	play.Run(5);
	play.heres[RowOf("TG08B")].given = true;
	play.heres[RowOf("TG08B")].atTrigger = true;
	play.player.canMove = false;
	CHECK(play.Run(60).has_value());
}

TEST("controls: a giving stage done while they are off has 30 s from then to give them back")
{
	// the trigger took them; a friend's 40 comes 29 s later, and what took them takes them again
	Play play;
	auto& here = play.heres[RowOf("TG08B")];
	here.running = true;
	here.atTrigger = true;
	play.Run(5);
	play.player.canMove = false;
	CHECK(!play.Run(29).has_value());
	here.given = true;
	int at = 0;
	CHECK(play.Run(60, seconds{ 1 }, &at).has_value());
	CHECK(at == 31);  // the look that sees it, and 30 s

	// it gave them back itself, as it does alone: nothing
	Play alone;
	auto& own = alone.heres[RowOf("TG08B")];
	own.running = true;
	own.atTrigger = true;
	alone.Run(5);
	alone.player.canMove = false;
	own.taken = true;
	alone.Run(20);
	own.given = true;
	alone.Run(1);
	alone.player.canMove = true;
	CHECK(!alone.Run(300).has_value());
}

TEST("controls: Maro's scene gives them back itself at its end: it has 90 s")
{
	Play play;
	auto& here = play.heres[RowOf("DB09")];
	here.given = true;
	play.Run(5);
	here.atTrigger = true;
	play.player.canMove = false;
	int at = 0;
	const auto back = play.Run(200, seconds{ 1 }, &at);
	REQUIRE(back.has_value());
	CHECK(ROWS[back->row].quest == "DB09");
	CHECK(at == 90);
}

TEST("controls: away from the trigger, the trigger's quest is not what took them: nothing")
{
	auto play = Mercer();
	play.heres[RowOf("TG08B")].atTrigger = false;
	CHECK(!play.Run(300).has_value());
}

TEST("controls: a scene's quest that does not run, or never set its taking stage, is not what took them: nothing")
{
	Play  over;
	auto& council = over.heres[RowOf("MQ302")];  // finished long before
	council.taken = council.given = true;
	over.Run(5);
	over.player.canMove = false;
	CHECK(!over.Run(300).has_value());
	auto never = Council();
	never.heres[RowOf("MQ302")].taken = false;
	CHECK(!never.Run(300).has_value());
}

TEST("controls: another listed quest between taking and giving holds them rightly: nothing until it is done")
{
	auto play = Mercer();
	auto& odahviing = play.heres[RowOf("MQ303")];
	odahviing.running = true;
	odahviing.taken = true;
	odahviing.scene = true;
	CHECK(!play.Run(300).has_value());
	odahviing.running = false;  // it ended: it holds nothing more
	CHECK(play.Run(60).has_value());
}

TEST("controls: a kill move, a down, a talk or another quest's scene is left to end; the 30 s begin after it")
{
	auto play = Mercer();
	play.player.busy = true;
	CHECK(!play.Run(300).has_value());
	play.player.busy = false;
	int at = 0;
	CHECK(play.Run(60, seconds{ 1 }, &at).has_value());
	CHECK(at == 30);
}

TEST("controls: a stall or a load is not play: a look that comes late counts two seconds at most")
{
	auto play = Mercer();
	CHECK(!play.Run(14, seconds{ 60 }).has_value());
	CHECK(play.Run(2, seconds{ 60 }).has_value());
}

TEST("controls: a save made without them after A Dying Wish: given back, its quest running or stopped since")
{
	for (const bool running : { true, false }) {
		Play play;
		auto& here = play.heres[RowOf("ccKRTSSE001_zQuest")];
		here.running = running;
		here.taken = true;
		here.given = true;
		play.player.canMove = false;
		const auto back = play.Run(60);
		REQUIRE(back.has_value());
		CHECK(ROWS[back->row].quest == "ccKRTSSE001_zQuest");
	}

	Play none;
	none.player.canMove = false;
	CHECK(!none.Run(300).has_value());
}

TEST("controls: A Dying Wish done long ago says nothing of who takes them in play: the Elder Scroll's vision keeps them")
{
	Play play;
	auto& here = play.heres[RowOf("ccKRTSSE001_zQuest")];
	here.running = true;
	here.taken = true;
	here.given = true;
	play.Run(5);  // loaded with them on
	play.player.canMove = false;
	CHECK(!play.Run(300).has_value());
}

TEST("controls: a scene's stages both done long ago say nothing of who takes them now, though the quest runs on")
{
	for (const auto quest : { "MQ302", "MQ303", "DLC2MQ06" }) {
		Play play;
		auto& here = play.heres[RowOf(quest)];
		here.running = true;
		here.taken = true;
		here.given = true;
		play.Run(5);
		play.player.canMove = false;
		CHECK(!play.Run(300).has_value());

		// done in this very play, and the controls on since: the same
		Play later;
		auto& now = later.heres[RowOf(quest)];
		now.running = true;
		later.Run(5);
		now.taken = true;
		now.given = true;
		later.Run(10);
		later.player.canMove = false;
		CHECK(!later.Run(300).has_value());
	}
}

TEST("controls: a save made in a listed scene's hold is given them back too, while its quest runs")
{
	Play play;
	auto& here = play.heres[RowOf("MQ302")];
	here.taken = true;
	here.given = true;
	play.player.canMove = false;
	CHECK(!play.Run(300).has_value());
	here.running = true;
	here.taken = false;  // its scene never took them
	CHECK(!play.Run(300).has_value());
	here.taken = true;
	CHECK(play.Run(60).has_value());
}

TEST("controls: saving and waiting come back with Mercer's row alone")
{
	for (const auto& row : ROWS) {
		CHECK(row.saving == (row.quest == "TG08B"));
	}
}

TEST("controls: a stage that gives them back and was left out here: given back 60 s after the quest went past it, not while our own scene is on")
{
	for (const std::string_view quest : { "MQ201", "DA01" }) {
		for (const bool ended : { false, true }) {
			Play  play;
			auto& here = play.heres[RowOf(quest)];
			here.running = true;
			play.Run(5);
			here.taken = true;
			here.scene = true;
			play.player.canMove = false;
			CHECK(!play.Run(300).has_value());  // our own scene still sets the giving stage
			here.past = true;                   // the friend's later stages were made here
			here.running = !ended;              // ... its end too
			int        at = 0;
			const auto back = play.Run(200, seconds{ 1 }, &at);
			REQUIRE(back.has_value());
			CHECK(ROWS[back->row].quest == quest);
			CHECK(back->why == Why::kPassed);
			CHECK(at == 60);
		}

		// long past, and something else takes them: nothing
		Play  later;
		auto& over = later.heres[RowOf(quest)];
		over.running = true;
		over.taken = true;
		over.past = true;
		later.Run(5);
		later.player.canMove = false;
		CHECK(!later.Run(300).has_value());

		// a save made without them: while the quest runs, not when it is over
		for (const bool running : { true, false }) {
			Play  load;
			auto& saved = load.heres[RowOf(quest)];
			saved.running = running;
			saved.taken = true;
			saved.past = true;
			load.player.canMove = false;
			CHECK(load.Run(200).has_value() == running);
		}
	}
	for (const auto& row : ROWS) {
		CHECK((row.past != 0) == (row.quest == "MQ201" || row.quest == "DA01" || row.quest == "DB02"));
		CHECK((row.past == 0 || row.past > row.take));
	}
}

TEST("controls: given back twice for nothing, the third time is said once and then it is left alone; 30 s of moving begin anew")
{
	auto play = Mercer();
	for (int k = 0; k < 2; ++k) {
		const auto back = play.Run(60);
		REQUIRE(back.has_value());
		CHECK(back->why == Why::kGivenAlready);
		play.player.canMove = true;  // on for a moment, and taken again
		play.Run(5);
		play.player.canMove = false;
	}
	const auto up = play.Run(60);
	REQUIRE(up.has_value());
	CHECK(up->why == Why::kGivenUp);
	CHECK(!play.Run(300).has_value());

	play.player.canMove = true;
	play.Run(31);
	play.player.canMove = false;
	const auto anew = play.Run(60);
	REQUIRE(anew.has_value());
	CHECK(anew->why == Why::kGivenAlready);
}

TEST("controls: taken for the peace council while our player is not in its hall: given back; in the hall they are the council's")
{
	Play play;
	auto& here = play.heres[RowOf("MQ302")];
	here.running = true;
	play.Run(5);
	here.taken = true;
	play.player.canMove = false;
	here.scene = true;
	CHECK(!play.Run(300).has_value());
	here.inHall = false;
	const auto back = play.Run(60);
	REQUIRE(back.has_value());
	CHECK(ROWS[back->row].quest == "MQ302");
	CHECK(back->why == Why::kNotThere);
}

TEST("controls: an oath whose scene ended without its last word gives them back, wherever it was; one that plays keeps them")
{
	for (const std::string_view quest : { "TG08A", "DLC2MQ05" }) {
		Play play;
		auto& here = play.heres[RowOf(quest)];
		here.running = true;
		play.Run(5);
		here.taken = true;
		here.scene = true;
		play.player.canMove = false;
		CHECK(!play.Run(300).has_value());
		here.scene = false;  // whoever led it left, and it never set the stage that gives them back
		int        looks = 0;
		const auto back = play.Run(300, seconds{ 1 }, &looks);
		REQUIRE(back.has_value());
		CHECK(ROWS[back->row].quest == quest);
		CHECK(back->why == Why::kSceneOver);
		CHECK(looks >= 115);
		CHECK(looks <= 125);
	}
}

TEST("controls: no row keeps our player for good: whoever began it died, loaded or left, and its giving stage never comes")
{
	for (std::size_t k = 0; k < ROWS.size(); ++k) {
		const auto& row = ROWS[k];
		const int   end = static_cast<int>((ControlsRule::SCENE_OVER + row.wait).count());
		const auto  begun = [&] {
			Play  play;
			auto& here = play.heres[k];
			here.running = true;
			here.atTrigger = row.ByPlace();
			play.Run(5);
			here.taken = row.take != 0;
			here.current = row.take;
			play.player.canMove = false;
			return play;
		};
		if (!row.loadOnly) {
			auto play = begun();
			play.heres[k].scene = true;  // it really plays: nobody is freed in the middle of it, the rider on the dragon neither
			CHECK(!play.Run(500).has_value());
			play.heres[k].scene = false;  // BREAK: without an end for the row, nothing came here any more
			int        at = 0;
			const auto back = play.Run(1000, seconds{ 1 }, &at);
			REQUIRE(back.has_value());
			CHECK(back->row == k);
			CHECK(back->why == Why::kSceneOver);
			CHECK(at >= end - 2);
			CHECK(at <= end + 2);

			auto stuck = begun();  // the scene waits for good for a thing that does not come (a rider who never sits)
			stuck.heres[k].scene = true;
			CHECK(stuck.Run(700 + static_cast<int>(row.wait.count())).has_value());
		} else {
			CHECK(!begun().Run(1000).has_value());  // in play it says nothing of who took them
		}

		// A save made in that state, and loaded: the same, for every row.
		Play  load;
		auto& saved = load.heres[k];
		saved.running = true;
		saved.taken = row.take != 0;
		saved.current = row.take;
		saved.atTrigger = row.ByPlace();
		load.player.canMove = false;
		int        at = 0;
		const auto back = load.Run(1000, seconds{ 1 }, &at);
		REQUIRE(back.has_value());
		CHECK(back->row == k);
		CHECK(at <= end + 2);
	}
}

TEST("controls: a quest that stops, or is finished by a friend, while it holds our player: they are given back after the row's wait")
{
	for (std::size_t k = 0; k < ROWS.size(); ++k) {
		const auto& row = ROWS[k];
		if (row.loadOnly) {
			continue;
		}
		const int wait = static_cast<int>(row.wait.count());
		for (const bool given : { false, true }) {
			Play  play;
			auto& here = play.heres[k];
			here.running = here.scene = true;
			here.atTrigger = row.ByPlace();
			play.Run(5);
			here.taken = row.take != 0;
			play.player.canMove = false;
			CHECK(!play.Run(60).has_value());  // it plays
			here.running = here.scene = here.atTrigger = false;  // BREAK: every way out asked for a quest that runs
			here.given = given;
			int        at = 0;
			const auto back = play.Run(300, seconds{ 1 }, &at);
			REQUIRE(back.has_value());
			CHECK(back->row == k);
			CHECK(back->why == (given ? Why::kGivenAlready : Why::kSceneOver));
			CHECK(at >= wait);
			CHECK(at <= wait + 1);
		}
		if (row.take == 0) {
			continue;  // a load tells nothing of a trigger that sets no stage, once its quest is over
		}
		// a save made in between: given back too, later; one of a quest that came to its end says nothing
		for (const bool given : { false, true }) {
			Play  load;
			auto& saved = load.heres[k];
			saved.taken = true;
			saved.given = given;
			load.player.canMove = false;
			int        at = 0;
			const auto back = load.Run(400, seconds{ 1 }, &at);
			CHECK(back.has_value() == !given);
			CHECK((given || at >= wait + 88));
		}
	}
}

TEST("controls: a save made while a quest that stopped holds our player says so: given back after the load, whatever its stages say")
{
	for (std::size_t k = 0; k < ROWS.size(); ++k) {
		const auto& row = ROWS[k];
		if (row.loadOnly) {
			continue;
		}
		for (const bool given : { false, true }) {
			Play  play;
			auto& here = play.heres[k];
			here.running = here.scene = true;
			here.atTrigger = row.ByPlace();
			play.Run(5);
			CHECK(play.watch.Save().empty());  // nothing holds them
			here.taken = row.take != 0;
			play.player.canMove = false;
			play.Run(5);
			here.running = here.scene = here.atTrigger = false;
			here.given = given;
			play.Run(5);
			const auto saved = play.watch.Save();
			REQUIRE(!saved.empty());

			Play load;
			load.heres = play.heres;
			load.player.canMove = false;
			REQUIRE(load.watch.Load(saved));  // BREAK: without it a giving stage done, or Maro's bridge, looks like a quest long over
			int        at = 0;
			const auto back = load.Run(400, seconds{ 1 }, &at);
			REQUIRE(back.has_value());
			CHECK(ROWS[back->row].quest == row.quest);  // a save names the quest, and one may have two rows
			CHECK(at >= static_cast<int>(row.wait.count()));
			CHECK(at <= static_cast<int>(row.wait.count()) + 2);

			Play free;  // the controls are on in the loaded world, and go later by something else
			free.heres = play.heres;
			REQUIRE(free.watch.Load(saved));
			free.Run(2);
			free.player.canMove = false;
			CHECK(!free.Run(400).has_value());
		}
	}
	Watch                           watch;
	const std::vector<std::uint8_t> cut{ 5, 'M', 'Q' }, other{ 3, 'X', 'Y', 'Z' };
	CHECK(!watch.Load(cut));
	CHECK(watch.Load(other));  // a row of another version
	CHECK(watch.Save().empty());
}

TEST("controls wiring: a save says which quest holds them, a load of it reads that, and a world left behind takes it along")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "main.cpp"));
	CHECK(main.contains("ControlsBack::WriteCoSave(a_intf);"));
	CHECK(main.contains("ControlsBack::ReadCoSave(a_intf, version, length);"));
	const auto revert = main.find("void OnRevert(");
	REQUIRE(revert != std::string::npos);
	CHECK(main.find("ControlsBack::ForgetWorld();", revert) != std::string::npos);
}

TEST("controls: under way, no scene playing, is not over: carried by a dragon or a carriage, moved by the game, in a fade; but not for good")
{
	const auto held = [](std::size_t a_row) {
		Play  play;
		auto& here = play.heres[a_row];
		here.running = true;
		here.atTrigger = ROWS[a_row].ByPlace();
		play.Run(5);
		here.taken = ROWS[a_row].take != 0;
		play.player.canMove = false;
		return play;
	};
	for (std::size_t k = 0; k < ROWS.size(); ++k) {
		if (ROWS[k].loadOnly) {
			continue;
		}
		const auto end = static_cast<int>((ControlsRule::SCENE_OVER + ROWS[k].wait).count());
		{
			auto play = held(k);
			play.player.moved = true;
			CHECK(!play.Run(590).has_value());
			CHECK(play.Run(50 + static_cast<int>(ROWS[k].wait.count())).has_value());  // it never ends: an end all the same
		}
		{
			auto play = held(k);
			play.player.moved = true;
			CHECK(!play.Run(400).has_value());
			play.player.moved = false;  // arrived, and nothing goes on: the whole wait from here
			int at = 0;
			CHECK(play.Run(1000, seconds{ 1 }, &at).has_value());
			CHECK(at >= end - 2);
		}
		{
			auto play = held(k);
			play.player.seated = true;
			const auto back = play.Run(590);
			CHECK(back.has_value() == !ROWS[k].rides);  // a seat at the council's table carries nobody
			CHECK((back.has_value() || play.Run(50 + static_cast<int>(ROWS[k].wait.count())).has_value()));
		}
		{
			auto play = held(k);
			CHECK(!play.Run(end / 2 - 5, seconds{ 60 }).has_value());  // pauses and slow loads between the looks: two seconds each at most
		}
	}
	for (const auto quest : { "MQ303", "DLC2MQ06", "MQ201" }) {
		CHECK(ROWS[RowOf(quest)].rides);
	}
}

TEST("controls: a row whose scene is over keeps no other quest's from being given back")
{
	auto  play = Mercer();
	auto& ride = play.heres[RowOf("DLC2MQ06")];  // 330 made here for a friend, whose 335 never came
	ride.running = true;
	ride.taken = true;
	const auto back = play.Run(200);
	REQUIRE(back.has_value());
	CHECK(ROWS[back->row].quest == "TG08B");
}

TEST("controls: Maro's trigger near by is not what took them when they went off elsewhere")
{
	Play  play;
	auto& here = play.heres[RowOf("DB09")];
	here.running = true;
	play.Run(5);
	play.player.canMove = false;
	play.Run(5);
	here.atTrigger = true;
	CHECK(!play.Run(1000).has_value());
}

TEST("controls: the Companions' yard walked into after a friend's ceremony: given back, and a ceremony that still plays has its time")
{
	const auto yard = [](bool a_scene) {
		Play  play;
		auto& here = play.heres[RowOf("C02")];
		here.running = true;
		here.given = true;  // the friend's 20
		here.scene = a_scene;
		play.Run(5);
		here.atTrigger = true;
		play.player.canMove = false;
		return play;
	};
	{
		auto       play = yard(false);
		int        at = 0;
		const auto back = play.Run(200, seconds{ 1 }, &at);
		REQUIRE(back.has_value());
		CHECK(ROWS[back->row].quest == "C02");
		CHECK(back->why == Why::kGivenAlready);
		CHECK(at == 30);
	}
	{
		auto play = yard(true);
		int  at = 0;
		CHECK(play.Run(200, seconds{ 1 }, &at).has_value());  // one that hangs keeps nobody for good
		CHECK(at == 90);
		auto goes = yard(true);  // one that goes on may take longer than that, and gives them back itself
		for (int k = 0; k < 6; ++k) {
			++goes.heres[RowOf("C02")].phase;
			CHECK(!goes.Run(40).has_value());
		}
		CHECK(goes.Run(100).has_value());
	}
	{
		// the quest long over: nothing at that place takes them any more
		Play  later;
		auto& here = later.heres[RowOf("C02")];
		here.given = true;
		here.current = 200;
		later.Run(5);
		here.atTrigger = true;
		later.player.canMove = false;
		CHECK(!later.Run(1000).has_value());
	}
	{
		// held in the ceremony, and the friend brings the quest to its end: its scene is stopped
		Play  play;
		auto& here = play.heres[RowOf("C02")];
		here.running = here.scene = true;
		play.Run(5);
		here.atTrigger = true;
		play.player.canMove = false;
		CHECK(!play.Run(60).has_value());
		here.given = true;
		here.running = here.scene = false;
		int at = 0;
		CHECK(play.Run(200, seconds{ 1 }, &at).has_value());
		CHECK(at <= 31);
	}
	auto away = yard(false);
	away.heres[RowOf("C02")].atTrigger = false;
	CHECK(!away.Run(1000).has_value());  // something else took them, elsewhere
}

TEST("controls: Astrid's shack: a sleeper she has no word for is given them back, one she can still speak to waits for her")
{
	const auto shack = [](bool a_given, bool a_past, bool a_running) {
		Play  play;
		auto& here = play.heres[RowOf("DB02")];
		here.running = a_running;
		here.given = a_given;
		here.past = a_past;
		play.Run(5);
		play.player.canMove = false;  // taken by the bed, and brought there after it
		play.Run(1);
		here.atTrigger = true;
		return play;
	};
	{
		auto       play = shack(true, false, true);  // a friend had her talk
		const auto back = play.Run(40);
		REQUIRE(back.has_value());
		CHECK(ROWS[back->row].quest == "DB02");
		CHECK(back->why == Why::kGivenAlready);
	}
	for (const bool running : { true, false }) {
		auto       play = shack(false, true, running);  // a friend killed her
		const auto back = play.Run(40);
		REQUIRE(back.has_value());
		CHECK(back->row == RowOf("DB02"));
	}
	{
		auto play = shack(false, false, false);  // her talk's own stage, 10, is the first of the quest
		CHECK(!play.Run(25).has_value());  // she begins a few seconds after our player is there
		play.player.busy = true;           // and speaks, for as long as our player likes
		CHECK(!play.Run(1000).has_value());
		play.player.busy = false;
		CHECK(!play.Run(110).has_value());  // BREAK: 30 s, as for a quest that has stopped
		CHECK(play.Run(20).has_value());    // she never came to it: free to walk, and she can still be spoken to
	}
	for (const std::uint16_t stage : { 30, 40, 200 }) {
		// past her captives no sleep brings anybody there: what takes them in the shack then is something else
		auto play = shack(true, false, stage != 200);
		CHECK(play.Run(40).has_value());
		Play  later;
		auto& here = later.heres[RowOf("DB02")];
		here.running = stage != 200;
		here.given = true;
		here.current = stage;
		here.atTrigger = true;
		later.Run(5);
		later.player.canMove = false;
		CHECK(!later.Run(1000).has_value());
	}
	{
		// a save made there, and loaded
		Play  load;
		auto& here = load.heres[RowOf("DB02")];
		here.past = true;
		here.atTrigger = true;
		load.player.canMove = false;
		CHECK(load.Run(40).has_value());
	}
	{
		// off for long elsewhere, then in the shack: not the shack's
		Play  play;
		auto& here = play.heres[RowOf("DB02")];
		here.running = true;
		play.Run(5);
		play.player.canMove = false;
		play.Run(10);
		here.atTrigger = true;
		CHECK(!play.Run(1000).has_value());
	}
}

TEST("controls wiring: a row's place is looked at in the game, for the two scripts that leave no trigger box to ask")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	CHECK(SourceTree::Read(*root / "src" / "game" / "ControlsBack.cpp").contains("here.atTrigger = AtTrigger(a_player, row.trigger) || AtSpot(a_player, row.spot);"));
	for (const auto& row : ROWS) {
		CHECK((row.spot.space != 0) == (row.quest == "C02" || row.quest == "DB02"));
		CHECK((row.spot.space == 0 || (row.take == 0 && row.trigger == 0 && row.spot.reach > 0.0f)));
	}
}

namespace
{
	struct Caught
	{
		Net               net;
		Net::Now          now{ .shared = true };
		int               left = 0;  // times it said that it leaves them alone
		Clock::time_point at = Clock::time_point{} + std::chrono::hours{ 1 };

		Caught() { net.Look(now, at); }  // the first look only begins the count

		// The seconds until they are given back, -1: not in that time.
		int Run(int a_seconds)
		{
			for (int k = 1; k <= a_seconds; ++k) {
				const auto what = net.Look(now, at += seconds{ 1 });
				left += what == Net::Do::kLeave ? 1 : 0;
				if (what == Net::Do::kGive) {
					return k;
				}
			}
			return -1;
		}
	};
	constexpr int FREE = static_cast<int>(std::chrono::duration_cast<seconds>(Net::FREE).count());
	constexpr int LONG = static_cast<int>(std::chrono::duration_cast<seconds>(Net::LONG).count());
}

TEST("controls net: movement off with nothing to be seen that holds our player is given back after two minutes, whatever took it")
{
	Caught one;
	CHECK(one.Run(1000) == -1);
	one.now.canMove = false;
	CHECK(one.Run(1000) == FREE);
	// a talk or a down begins it anew, at any length
	Caught talk;
	talk.now.canMove = false;
	CHECK(talk.Run(FREE - 5) == -1);
	talk.now.busy = true;
	CHECK(talk.Run(5000) == -1);
	talk.now.busy = false;
	CHECK(talk.Run(FREE - 5) == -1);
	CHECK(talk.Run(10) > 0);
	// a scene, a ride, a fade, a row that waits: much slower, not never
	Caught held;
	held.now.canMove = false;
	held.now.held = true;
	CHECK(held.Run(5000) == LONG);
	// BREAK: a script's wait between two scenes, after a long one
	Caught gap;
	gap.now.canMove = false;
	for (int k = 0; k < 3; ++k) {
		gap.now.held = true;
		CHECK(gap.Run(200) == -1);
		gap.now.held = false;
		CHECK(gap.Run(5) == -1);
	}
	CHECK(gap.Run(1000) == FREE - 5);
	// a stall is no play
	Caught stall;
	stall.now.canMove = false;
	CHECK(stall.net.Look(stall.now, stall.at) == Net::Do::kNothing);
	CHECK(stall.net.Look(stall.now, stall.at += std::chrono::hours{ 1 }) == Net::Do::kNothing);
}

TEST("controls net: taken again soon after they were given back, or never come, they are left alone until on for a while")
{
	// BREAK: a mod's pose or captivity, which takes them again
	Caught again;
	again.now.canMove = false;
	CHECK(again.Run(1000) == FREE);
	again.now.canMove = true;
	again.Run(10);
	again.now.canMove = false;
	CHECK(again.Run(5000) == -1);
	CHECK(again.left == 1);
	// on for a moment only: still that hold
	again.now.canMove = true;
	again.Run(10);
	again.now.canMove = false;
	CHECK(again.Run(5000) == -1);
	CHECK(again.left == 1);
	again.now.canMove = true;
	again.Run(40);
	again.now.canMove = false;
	CHECK(again.Run(1000) == FREE);
	// taken again between two looks: they never seem to come
	Caught never;
	never.now.canMove = false;
	CHECK(never.Run(1000) == FREE);
	CHECK(never.Run(5000) == -1);
	CHECK(never.left == 1);
	// BREAK: a load begins anew, or a player would be stuck in that save for good
	CHECK(!again.net.Left());
	CHECK(!never.net.Left());
	Caught afterLoad;
	afterLoad.net.Loaded(never.net.Left());
	afterLoad.now.canMove = false;
	CHECK(afterLoad.Run(1000) == FREE);  // one new try
	CHECK(afterLoad.Run(5000) == -1);
	CHECK(afterLoad.left == 1);
	// back for good, and another hold much later
	Caught later;
	for (int k = 0; k < 3; ++k) {
		later.now.canMove = false;
		CHECK(later.Run(1000) == FREE);
		later.now.canMove = true;
		later.Run(40);
	}
	CHECK(later.left == 0);
}

TEST("controls net: activating is off by the handler's own switch, and a werewolf's or a vampire lord's form is no such hold")
{
	using ControlsRule::Acts;
	using ControlsRule::CanAct;
	CHECK(CanAct(Acts{}));
	// BREAK: a script's take moves the handler's switch alone, and the net looked at the map's bit
	CHECK(!CanAct(Acts{ .handler = false }));
	CHECK(!CanAct(Acts{ .map = false }));
	CHECK(CanAct(Acts{ .handler = false, .werewolf = true }));
	CHECK(CanAct(Acts{ .handler = false, .lord = true }));
	CHECK(!CanAct(Acts{ .map = false, .werewolf = true }));
	// a whole night in the form
	for (const auto& form : { Acts{ .handler = false, .werewolf = true }, Acts{ .handler = false, .lord = true } }) {
		Caught beast;
		beast.now.canAct = CanAct(form);
		CHECK(beast.Run(5000) == -1);
		CHECK(beast.left == 0);
	}
	// taken from one who walks: after the long while, but not in a talk or a down; a seat, a ride and a scene count as any hold
	Caught walks;
	walks.now.canAct = CanAct(Acts{ .handler = false });
	CHECK(walks.Run(5000) == LONG);
	Caught down;
	down.now.canAct = false;
	down.now.busy = true;
	CHECK(down.Run(5000) == -1);
	Caught seat;
	seat.now.canAct = false;
	seat.now.held = true;
	CHECK(seat.Run(LONG - 1) == -1);
}

TEST("controls net: what another plugin took and gave back does not keep the net from what a quest takes next")
{
	Caught next;
	next.now.canMove = false;
	next.now.foreign = true;
	CHECK(next.Run(60) == -1);
	CHECK(next.left == 1);
	next.now.canMove = true;
	next.now.foreign = false;
	next.Run(10);
	CHECK(!next.net.Left());
	next.now.canMove = false;
	CHECK(next.Run(1000) == FREE);
}

TEST("controls net: a script of the game's own that takes them again, and hangs too, is given back once more after a long while")
{
	// BREAK: a second scene took them soon after the first one's were given back, and the net never helped again
	Caught quest;
	quest.now.canMove = false;
	quest.now.games = true;
	CHECK(quest.Run(1000) == FREE);
	quest.now.canMove = true;
	quest.Run(10);
	quest.now.canMove = false;
	CHECK(quest.Run(5000) == LONG);
	CHECK(quest.left == 0);
	// they never came: so too
	CHECK(quest.Run(5000) == LONG);
	quest.now.canMove = true;
	quest.Run(40);
	quest.now.canMove = false;
	CHECK(quest.Run(5000) == FREE);
}

TEST("controls net: a world that never was in a session is left to the game, and what another plugin's script took to that plugin")
{
	Caught alone;
	alone.now.shared = false;
	alone.now.canMove = false;
	CHECK(alone.Run(5000) == -1);
	CHECK(alone.left == 0);
	alone.now.shared = true;  // it joins one as it stands
	CHECK(alone.Run(1000) == FREE);

	Caught mods;
	mods.now.canMove = false;
	mods.now.foreign = true;
	CHECK(mods.Run(5000) == -1);
	CHECK(mods.left == 1);
	CHECK(mods.net.Left());
	// taken in a world of its own, which then joins one
	Caught joins;
	joins.now.shared = false;
	joins.now.canMove = false;
	joins.now.foreign = true;
	joins.Run(10);
	CHECK(joins.net.Left());
	joins.now.shared = true;
	CHECK(joins.Run(5000) == -1);
	CHECK(joins.left == 1);
	// saved and loaded: who took them is not known any more, and they stay left alone
	Caught loaded;
	loaded.net.Loaded(true);
	loaded.now.canMove = false;
	CHECK(loaded.Run(5000) == -1);
	loaded.now.canMove = true;
	loaded.Run(40);
	CHECK(!loaded.net.Left());
	loaded.now.canMove = false;
	CHECK(loaded.Run(1000) == FREE);
}

TEST("controls net: the game's own files are told from a mod's, however they are written")
{
	CHECK(ControlsRule::GamesOwn("Skyrim.esm"));
	CHECK(ControlsRule::GamesOwn("HearthFires.esm"));
	CHECK(ControlsRule::GamesOwn("DRAGONBORN.ESM"));
	CHECK(!ControlsRule::GamesOwn("Skyrim.esp"));
	CHECK(!ControlsRule::GamesOwn("ccBGSSSE001-Fish.esm"));
	CHECK(!ControlsRule::GamesOwn(""));
}

TEST("controls net: the Chantry's last hall takes all but movement: given back a minute later where a friend's stage came first")
{
	const auto hall = [](bool a_gives, int a_after = 1) {
		Caught one;
		one.Run(10);
		one.now.takes = true;
		one.Run(a_after);
		one.now.canAct = false;
		one.now.gives = a_gives;
		return one;
	};
	auto late = hall(true);
	CHECK(late.Run(1000) == 60);
	auto slow = hall(true, 10);  // BREAK: the stage's script takes them seconds after the stage is done
	CHECK(slow.Run(1000) == 60);
	CHECK(hall(false).Run(LONG - 1) == -1);  // its own scenes bring that stage
	auto plays = hall(true);
	plays.now.there = true;
	CHECK(plays.Run(LONG - 1) == -1);
	// BREAK: a scene that goes on elsewhere in the world is no word of that hall
	auto elsewhere = hall(true);
	elsewhere.now.held = true;
	CHECK(elsewhere.Run(1000) == 60);
	// long after it, in a dream that takes them too
	Caught dream;
	dream.now.takes = dream.now.gives = true;
	dream.Run(100);
	dream.now.canAct = false;
	CHECK(dream.Run(LONG - 1) == -1);
}

TEST("controls wiring: the net is asked what holds our player, and the rows come first")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "ControlsBack.cpp"));
	CHECK(code.contains("all.busy = Busy(player, ui) || NewGame::InOpening();"));
	CHECK(code.contains("scenes = sceneClock.GoesOn(playing, now);"));
	CHECK(code.contains("all.held = moved || seated || scenes;"));
	CHECK(code.contains("all.there = moved || seated || sceneClock.GoesOn(hall);"));
	CHECK(code.contains("ScenesOf({ \"DLC1_BF_DunTempleQST\", \"DLC1VQ07\" })"));
	CHECK(code.contains("sceneClock.Forget();"));
	CHECK(code.contains("if (ControlsRule::Holds(ROWS[k], heres[k])) {"));
	CHECK(code.contains(".canAct = CanAct(player, *map) };"));
	CHECK(code.contains(".map = a_map.IsActivateControlsEnabled(), .handler = !handler || !handler->disabled };"));
	CHECK(code.contains("HasArchetype(Archetype::kWerewolf)"));
	CHECK(code.contains("HasArchetype(Archetype::kVampireLord)"));
	CHECK(code.contains("net.Given();"));
	CHECK(code.contains("net.Forget();"));
	CHECK(code.contains("shared = shared || inSession;"));
	CHECK(code.contains("all.shared = shared;"));
	CHECK(code.contains("all.foreign = !foreign.empty();"));
	CHECK(code.contains("all.games = games && foreign.empty();"));
	CHECK(code.contains("if (world != 0 && ("));
	CHECK(code.contains("net.Loaded((world & 2) != 0);"));
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "main.cpp"));
	CHECK(main.contains("ControlsBack::ReadShared(a_intf, version, length);"));
	// a save from before that record: the loot record is written only for a world that was in a session
	const auto loot = main.find("type == LootSync::COSAVE_LOOT)");
	const auto was = main.find("ControlsBack::WasShared();");
	CHECK(loot < was);
	CHECK(was < main.find("type == LootSync::COSAVE_HOUSES)"));
	CHECK(SourceTree::Read(*root / "src" / "game" / "Keeps.cpp").contains("if (takes(0) || takes(6)) {"));
	CHECK(SourceTree::Read(*root / "src" / "game" / "Keeps.cpp").contains("ControlsBack::Taken(ForeignPlugin(a_stack));"));
	// BREAK: a load on another thread forgets the net while it is looked at
	const auto look = code.find("net.Look(all, now)");
	REQUIRE(look != std::string::npos);
	CHECK(code.substr(look - 600, 600).contains("std::lock_guard guard{ lock };"));
	CHECK(code.find("watch.Look(ours, heres, now)") < code.find("net.Look(all, now)"));
}

TEST("controls: the peace council's talks stop with our player at the table: given back two minutes later, not while they go on")
{
	const auto at = [] {
		Play play;
		auto& here = play.heres[RowOf("MQ302")];
		here.running = true;
		play.Run(5);
		here.taken = true;
		here.scene = true;
		here.current = 60;
		play.player.canMove = false;
		return play;
	};
	{  // whoever began them left: no scene plays any more
		auto play = at();
		auto& here = play.heres[RowOf("MQ302")];
		CHECK(!play.Run(200).has_value());
		here.scene = false;
		int  looks = 0;
		const auto back = play.Run(300, seconds{ 1 }, &looks);
		REQUIRE(back.has_value());
		CHECK(ROWS[back->row].quest == "MQ302");
		CHECK(back->why == Why::kSceneOver);
		CHECK(looks >= 115);
		CHECK(looks <= 125);
	}
	{  // the pause between two scenes, and a question put to our player
		auto play = at();
		auto& here = play.heres[RowOf("MQ302")];
		for (int k = 0; k < 10; ++k) {
			here.scene = false;
			CHECK(!play.Run(80).has_value());
			play.player.busy = true;
			CHECK(!play.Run(400).has_value());
			play.player.busy = false;
			here.scene = true;
			CHECK(!play.Run(5).has_value());
		}
	}
	{  // a scene that waits for good: new stages keep it, none for ten minutes does not
		auto play = at();
		auto& here = play.heres[RowOf("MQ302")];
		for (std::uint16_t stage = 61; stage < 66; ++stage) {
			here.current = stage;
			CHECK(!play.Run(500).has_value());
		}
		const auto back = play.Run(200);
		REQUIRE(back.has_value());
		CHECK(back->why == Why::kSceneOver);
	}
}

TEST("controls: still off after they were given back, they are given again, 30 s later")
{
	auto play = Mercer();
	REQUIRE(play.Run(60).has_value());
	int at = 0;
	CHECK(play.Run(60, seconds{ 1 }, &at).has_value());
	CHECK(at == 30);
}

TEST("controls net: a scene that stands in one phase for long holds nobody, and one that moves on does")
{
	ControlsRule::SceneClock clock;
	auto                     at = Clock::time_point{} + std::chrono::hours{ 1 };
	const auto               Seconds = [&](int a_n, const ControlsRule::SceneClock::Playing& a_playing) {
        bool goes = false;
        for (int i = 0; i < a_n; ++i) {
            goes = clock.GoesOn(a_playing, at += seconds{ 1 });
        }
        return goes;
	};
	CHECK(!Seconds(1, {}));
	const std::array<std::uint32_t, 2> ofOne{ 1, 3 };
	const std::array<std::uint32_t, 1> ofNone{ 2 };
	CHECK(Seconds(90, { { 1, 0 } }));   // the first look counts nothing
	CHECK(clock.GoesOn(ofOne));
	CHECK(!clock.GoesOn(ofNone));
	CHECK(clock.Going() == std::vector<std::uint32_t>{ 1 });
	CHECK(!Seconds(1, { { 1, 0 } }));   // stood for SCENE_OVER
	CHECK(!clock.GoesOn(ofOne));
	CHECK(clock.Going().empty());
	CHECK(Seconds(1, { { 1, 0 }, { 2, 0 } }));   // another begins beside it
	CHECK(Seconds(1, { { 1, 1 } }));    // it moved on
	CHECK(!Seconds(90, { { 1, 1 } }));
	CHECK(!Seconds(1, {}));
	CHECK(Seconds(1, { { 1, 1 } }));    // played anew
	at += std::chrono::hours{ 1 };  // a load: no play
	CHECK(Seconds(1, { { 1, 1 } }));
	CHECK(!Seconds(90, { { 1, 1 } }));
	clock.Forget();
	CHECK(Seconds(1, { { 1, 1 } }));
}
