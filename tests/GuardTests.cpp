// A stand-in's guard follows its friend's (src/game/GuardRules.h), whatever became of the events that raise and lower it.

#include "Test.h"

#include "Protocol.h"
#include "game/GuardRules.h"
#include "game/StandInRules.h"

#include <optional>

using namespace std::chrono_literals;
using GuardRules::Clock;

namespace
{
	constexpr auto FRAME = 16ms;

	// A stand-in's graph and what is sent to it, as RemotePlayers::PlayActions does it: an event is played when it comes,
	// tried again for ACTION_RETRY when it is turned away, then dropped; then the guard is compared with the friend's.
	struct Scene
	{
		bool blocks = false;  // the stand-in's graph
		bool friendBlocks = false;
		bool ready = true;
		int  told = 0;

		std::optional<bool> event;  // true: blockStart, false: blockStop; not taken yet
		Clock::time_point   born{};
		Clock::time_point   now{ Clock::time_point{} + 1h };
		GuardRules::Watch   watch;

		void Friend(bool a_blocks)
		{
			friendBlocks = a_blocks;
			event = a_blocks;
			born = now;
		}

		// a_takes: whether the graph takes an event now (not while it is staggered)
		void Run(Clock::duration a_for, bool a_takes)
		{
			for (const auto end = now + a_for; now < end; now += FRAME) {
				if (event && now - born >= StandInRules::ACTION_RETRY) {
					event.reset();
				}
				if (event && a_takes) {
					blocks = *event;
					event.reset();
				}
				if (const auto ask = watch.Due(friendBlocks, blocks, ready, now)) {
					++told;
					blocks = a_takes ? *ask : blocks;
				}
			}
		}
	};
}

TEST("guard: a stop turned away until its tries ran out still lowers the stand-in's guard once its graph takes it")
{
	Scene s;
	s.Friend(true);
	s.Run(2s, true);
	REQUIRE(s.blocks);
	CHECK(s.told == 0);  // the event did it
	s.Friend(false);
	s.Run(StandInRules::ACTION_RETRY + 500ms, false);  // staggered throughout
	CHECK(s.blocks);
	CHECK(!s.event);  // dropped
	s.Run(GuardRules::AGAIN + 2 * FRAME, true);
	CHECK(!s.blocks);
}

TEST("guard: a start turned away, or never heard, raises the stand-in's guard while its friend's is up")
{
	Scene lost;
	lost.Friend(true);
	lost.event.reset();  // no stand-in placed when it came
	lost.Run(GuardRules::SETTLE + 2 * FRAME, true);
	CHECK(lost.blocks);

	Scene s;
	s.ready = false;  // its weapon is still coming out
	s.Friend(true);
	s.Run(2s, false);
	CHECK(s.told == 0);
	s.ready = true;
	s.Run(GuardRules::SETTLE + 2 * FRAME, true);
	CHECK(s.blocks);
}

TEST("guard: a stop still owed is let go of when the friend blocks again")
{
	Scene s;
	s.Friend(true);
	s.Run(1s, true);
	s.Friend(false);
	s.Run(2s, false);
	const auto told = s.told;
	CHECK(told > 0);
	s.Friend(true);
	s.Run(3s, true);
	CHECK(s.blocks);
	CHECK(s.told == told);
}

TEST("guard: the events go first: a friend who blocks and stops as usual is told nothing more")
{
	Scene s;
	for (int i = 0; i < 20; ++i) {
		s.Friend(i % 2 == 0);
		s.Run(150ms, false);  // the event a little late
		s.Run(150ms, true);
		CHECK(s.blocks == (i % 2 == 0));
	}
	CHECK(s.told == 0);
}

TEST("guard: a graph that never takes it is asked seldom, not given up")
{
	Scene s;
	s.Friend(true);
	s.Run(1min, false);
	CHECK(s.told >= static_cast<int>(GuardRules::AGAIN_SOON) + 9);
	CHECK(s.told <= static_cast<int>(GuardRules::AGAIN_SOON) + 13);
	s.Run(GuardRules::AGAIN_LATE + FRAME, true);
	CHECK(s.blocks);
}

TEST("guard: the state says it on the wire, beside every other flag")
{
	Protocol::PlayerState state;
	state.flags = Protocol::kBlocking | Protocol::kWeaponDrawn | Protocol::kSneaking | Protocol::kUnderwater;
	const auto back = Protocol::DecodePlayerState(Protocol::Encode(state));
	REQUIRE(back);
	CHECK(back->flags == state.flags);
	CHECK((back->flags & Protocol::kBlocking) != 0);
}
