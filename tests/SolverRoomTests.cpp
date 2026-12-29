#include "Test.h"

#include "SourceTree.h"
#include "game/SolverRoomRules.h"

#include <string>

using namespace SolverRoomRules;

// A heap of too many bodies (src/game/SolverRoom.h), on a model of the game's loop: it steps until the time has come to its
// mark, and a step whose largest heap does not fit in the buffer does nothing and says so.
namespace
{
	constexpr std::size_t GAMES = 4 * WHOLE;

	struct Physics
	{
		std::size_t need = 0;
		Buffer      buffer{ 0x10000000, 0x10000000 + GAMES, 0x10000000 };
		int         tries = 0;

		int Step()
		{
			++tries;
			return need <= buffer.end - buffer.start ? 0 : NO_ROOM;
		}

		// Whether the frame ends; the game itself would go on for ever.
		bool Frame()
		{
			while (tries < 100) {
				const auto answer = Step();
				if (answer == 0) {
					return true;
				}
				if (const auto size = Next(answer, buffer)) {
					buffer = { 0x40000000, 0x40000000 + size, 0x40000000 };
				}
			}
			return false;
		}
	};
}

TEST("physics room: a heap that does not fit gets more room, and the frame ends")
{
	Physics seen{ .need = 4'252'672 };  // as read from the hung game
	CHECK(seen.Frame());
	CHECK(seen.tries == 2);
	CHECK(seen.buffer.end - seen.buffer.start == 2 * GAMES);

	Physics far{ .need = 100 * WHOLE };  // more than one doubling
	CHECK(far.Frame());
	CHECK(far.buffer.end - far.buffer.start == 128 * WHOLE);

	Physics fits{ .need = 4'081'120 };
	CHECK(fits.Frame());
	CHECK(fits.tries == 1);
	CHECK(fits.buffer.end - fits.buffer.start == GAMES);
}

TEST("physics room: only for want of room, and never while a part of the buffer is in use")
{
	const Buffer game{ 0x10000000, 0x10000000 + GAMES, 0x10000000 };
	CHECK(Next(NO_ROOM, game) == 2 * GAMES);
	CHECK(Next(0, game) == 0);
	CHECK(Next(2, game) == 0);

	auto lent = game;
	lent.loans = 1;
	CHECK(Next(NO_ROOM, lent) == 0);
	auto gap = game;
	gap.gaps = 1;
	CHECK(Next(NO_ROOM, gap) == 0);
	auto on = game;
	on.next += 0x80;
	CHECK(Next(NO_ROOM, on) == 0);
}

TEST("physics room: it stops at the most, and what does not read as the buffer is left alone")
{
	CHECK(Next(NO_ROOM, { 0x10000000, 0x10000000 + MOST / 2, 0x10000000 }) == MOST);
	CHECK(Next(NO_ROOM, { 0x10000000, 0x10000000 + MOST, 0x10000000 }) == 0);

	CHECK(!Sound({}));
	CHECK(!Sound({ 0x10000000, 0x10000000, 0x10000000 }));                  // empty
	CHECK(!Sound({ 0x10000000, 0x10000000 + GAMES + 8, 0x10000000 }));      // no whole megabytes
	CHECK(!Sound({ 0x10000000, 0x10000000 + GAMES, 0x10000000 + GAMES + 8 }));
	CHECK(!Sound({ 0x10000000, 0x10000000 + GAMES, 0x10000000, -1 }));
	CHECK(Sound({ 0x10000000, 0x10000000 + GAMES, 0x10000000 }));
}

TEST("physics room: put in at the start, and every step that finds no room asks for more")
{
	const auto source = SourceTree::Read(*SourceTree::Root() / "src/game/SolverRoom.cpp");
	CHECK(source.find("const auto answer = next(a_world, a_time);\n\t\t\tif (answer == SolverRoomRules::NO_ROOM) {\n\t\t\t\tEnlarge(answer);") != std::string::npos);
	CHECK(SourceTree::Read(*SourceTree::Root() / "src/main.cpp").find("SolverRoom::Install();") != std::string::npos);
	CHECK(!OtherStep(2));  // the game's default
	CHECK(OtherStep(4));   // the multithreaded step, which this does not stand on: the log says so
}
