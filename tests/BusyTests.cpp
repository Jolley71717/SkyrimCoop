#include "Test.h"

#include "game/BusyRules.h"

// What our player is in the middle of holds the session's quest steps back (src/game/BusyRules.h).

using namespace BusyRules;
using namespace std::chrono_literals;

namespace
{
	constexpr std::uint32_t QUEST = 0x0004E50D;
	constexpr std::uint32_t OTHER = 0x000D0800;
	constexpr std::uint32_t SCENE = 0x000A1111;
	constexpr std::uint32_t NEXT = 0x000A2222;
	const Clock::time_point T0 = Clock::time_point{} + 1h;
}

TEST("quest waits: for a talk until it is over, and never for good")
{
	Watch watch;
	CHECK(!watch.Holds({}, T0));
	CHECK(watch.Holds({ .talking = true }, T0 + 1s));
	CHECK(watch.Holds({ .talking = true }, T0 + 60s));
	CHECK(!watch.Holds({}, T0 + 61s));
	CHECK(watch.Holds({ .talking = true }, T0 + 62s));
	CHECK(watch.Holds({ .talking = true }, T0 + 62s + MAX_TALK - 1s));  // counted from the start of this one
	CHECK(!watch.Holds({ .talking = true }, T0 + 62s + MAX_TALK));
	CHECK(!watch.Holds({ .talking = true }, T0 + 62s + MAX_TALK + 1h));
	CHECK(!watch.Holds({}, T0 + 3h));
	CHECK(watch.Holds({ .talking = true }, T0 + 4h));  // the next talk is waited for again
}

TEST("quest waits: for a scene of our own, for less long when its own quest's steps wait")
{
	Watch      watch;
	const auto in = [](bool a_waiting, std::uint32_t a_scene = SCENE) { return Player{ .scene = a_scene, .sceneQuest = QUEST, .sceneQuestWaiting = a_waiting }; };
	CHECK(watch.Holds(in(false), T0));
	CHECK(watch.Holds(in(false), T0 + MAX_SCENE - 1s));
	CHECK(!watch.Holds(in(false), T0 + MAX_SCENE));
	CHECK(watch.Holds(in(true, NEXT), T0 + 10min));  // another scene: its own wait
	CHECK(watch.Holds(in(true, NEXT), T0 + 10min + MAX_OWN_QUEST - 1s));
	CHECK(!watch.Holds(in(true, NEXT), T0 + 10min + MAX_OWN_QUEST));
}

TEST("quest waits: not for a scene a step of the session's started, nor the one after it; a talk is waited for in any")
{
	Watch      watch;
	const auto in = [](std::uint32_t a_scene, std::uint32_t a_quest, bool a_talking = false) { return Player{ .talking = a_talking, .scene = a_scene, .sceneQuest = a_quest }; };
	watch.Made(QUEST, T0);
	CHECK(!watch.Holds(in(SCENE, QUEST), T0 + 5s));
	CHECK(watch.SessionScene());
	CHECK(watch.Holds(in(SCENE, QUEST, true), T0 + 6s));
	CHECK(!watch.Holds(in(SCENE, QUEST), T0 + 60s));  // for as long as they are in it
	CHECK(!watch.Holds(in(NEXT, QUEST), T0 + 61s));  // the one it starts
	CHECK(!watch.Holds({}, T0 + 62s));
	CHECK(watch.Holds(in(SCENE, QUEST), T0 + 62s + STARTED_BY_SESSION));  // long after: their own
	CHECK(!watch.SessionScene());

	watch.Clear();
	watch.Made(QUEST, T0);
	CHECK(watch.Holds(in(SCENE, OTHER), T0 + 5s));  // another quest's
	watch.Clear();
	watch.Made(QUEST, T0);
	CHECK(watch.Holds(in(SCENE, QUEST, true), T0 + 5s));  // begun by talking: theirs
	CHECK(watch.Holds(in(SCENE, QUEST), T0 + 6s));
}

TEST("quest waits: from a stage that opens a container for our player until they have shut it")
{
	Watch watch;
	CHECK(!watch.AwaitsHolder());
	watch.Opens(T0);
	CHECK(watch.AwaitsHolder());  // no further step in the same frame
	CHECK(watch.Holds({}, T0));
	CHECK(watch.Holds({}, T0 + 2s));  // not on screen yet
	CHECK(watch.Holds({ .holder = true }, T0 + 3s));
	CHECK(watch.Holds({ .holder = true }, T0 + 60s));
	CHECK(!watch.Holds({}, T0 + 61s));  // shut: at once, though it was opened long ago
	CHECK(!watch.AwaitsHolder());
	watch.Opens(T0 + 2min);
	CHECK(watch.Holds({ .holder = true }, T0 + 2min + 1s));
	CHECK(!watch.Holds({}, T0 + 2min + 2s));  // shut within the time it had to come
}

TEST("quest waits: a container that never comes, or is left open, does not hold the steps for good")
{
	Watch watch;
	watch.Opens(T0);
	CHECK(watch.Holds({}, T0 + OPENS_WITHIN - 1s));
	CHECK(!watch.Holds({}, T0 + OPENS_WITHIN));
	CHECK(!watch.AwaitsHolder());
	CHECK(watch.Holds({ .holder = true }, T0 + 1min));  // opened by their own play: a friend may be ahead
	CHECK(watch.Holds({ .holder = true }, T0 + 1min + MAX_TALK - 1s));
	CHECK(!watch.Holds({ .holder = true }, T0 + 1min + MAX_TALK));
	CHECK(!watch.Holds({ .holder = true }, T0 + 1min + MAX_TALK + 1h));
	CHECK(!watch.Holds({}, T0 + 3h));
	CHECK(watch.Holds({ .holder = true }, T0 + 4h));  // the next one is waited for again
}
