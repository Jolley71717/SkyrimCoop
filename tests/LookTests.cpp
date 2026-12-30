#include "Test.h"

#include "SourceTree.h"
#include "game/LookRules.h"

// When the watchers of stuck quests look, and what counts as time that was played (src/game/LookRules.h).

namespace
{
	using namespace std::chrono_literals;
	using LookRules::Clock;
	using LookRules::Pace;

	const Clock::time_point T0{ std::chrono::hours(5) };

	// a_for of frames 20 ms apart; how many looks fell due.
	int Run(Pace& a_pace, Clock::time_point& a_now, Clock::duration a_for, bool a_plays)
	{
		int looks = 0;
		for (const auto end = a_now + a_for; a_now < end; a_now += 20ms) {
			looks += a_pace.Due(a_now, a_plays) ? 1 : 0;
		}
		return looks;
	}
}

TEST("looks: one at once, then one a second")
{
	Pace pace{ 1s };
	auto now = T0;
	CHECK(pace.Due(now, true));
	CHECK(!pace.Due(now + 990ms, true));
	CHECK(pace.Due(now + 1000ms, true));
	Pace other{ 1s };
	CHECK(Run(other, now, 10s, true) == 10);
}

TEST("looks: a menu, a loading screen and the main menu are no time played, and nothing is looked at in them")
{
	Pace pace{ 1s };
	auto now = T0;
	(void)Run(pace, now, 5s, true);
	const auto before = pace.Played();
	CHECK(Run(pace, now, 10min, false) == 0);
	CHECK(pace.Played() == before);
	CHECK(!pace.Due(now, true));  // the first frame after it: the ten minutes are not played either
	CHECK(pace.Played() == before);
	(void)Run(pace, now, 5s, true);
	CHECK(pace.Played() - before > 4900ms);
	CHECK(pace.Played() - before <= 5s);
}

TEST("looks: a stall counts for a second at most, and a clock that goes back for nothing")
{
	Pace pace{ 1s };
	(void)pace.Due(T0, true);
	const auto before = pace.Played();
	(void)pace.Due(T0 + 1min, true);
	CHECK(pace.Played() - before == Clock::duration{ Pace::MOST_STEP });
	(void)pace.Due(T0, true);
	CHECK(pace.Played() - before == Clock::duration{ Pace::MOST_STEP });
}

TEST("looks: asked for soon, the next is at once, and the time played goes on")
{
	Pace pace{ 1s };
	CHECK(pace.Due(T0, true));
	CHECK(!pace.Due(T0 + 100ms, true));
	pace.Soon();
	CHECK(pace.Due(T0 + 120ms, true));
	CHECK(!pace.Due(T0 + 140ms, true));
	CHECK(pace.Played() - Clock::time_point{} > 30min);  // a rule whose time was never set takes it for long ago
}

TEST("looks: so many in a row, and one that is not so begins anew")
{
	LookRules::InARow row;
	CHECK(!row.Look(true, 3));
	CHECK(!row.Look(true, 3));
	CHECK(!row.Look(false, 3));
	CHECK(!row.Look(true, 3));
	CHECK(!row.Look(true, 3));
	CHECK(row.Look(true, 3));
	CHECK(row.Look(true, 3));  // and still
	CHECK(!row.Look(false, 0));
	row.Clear();
	CHECK(row.Count() == 0u);
}

TEST("looks: every watcher of a stuck quest looks by that pace, and keeps no clock of its own")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	for (const char* file : { "ControlsBack", "Awaited", "GuildEnd", "Apocrypha", "PutBy", "ShutIn", "QuestMends", "WayBack", "BeastBlood", "Keeps" }) {
		const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game" / (std::string{ file } + ".cpp")));
		if (!code.contains("Looks::Watcher") || !code.contains(".Due()")) {
			Test::Fail(__FILE__, __LINE__, std::string{ file } + " does not look by Looks::Watcher");
		}
		for (const char* own : { "LOOK_EVERY", "nextLook", "GameIsPaused()" }) {
			if (code.contains(own)) {
				Test::Fail(__FILE__, __LINE__, std::string{ file } + " has a pace of its own: " + own);
			}
		}
		// ControlsBack's word from the script engine's thread, and Keeps' other clocks, are told by the clock on purpose.
		if (std::string_view{ file } != "ControlsBack" && std::string_view{ file } != "Keeps" && (code.contains("Clock::now()") || code.contains("steady_clock::now()"))) {
			Test::Fail(__FILE__, __LINE__, std::string{ file } + " measures by the clock: a menu would count as play");
		}
	}
}
