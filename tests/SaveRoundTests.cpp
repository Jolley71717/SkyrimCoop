#include "Test.h"

#include "SourceTree.h"
#include "game/SaveRound.h"

#include <algorithm>
#include <stdexcept>
#include <string>

// What goes around the game's writing of a save (src/game/SaveRound.h, SaveCall.cpp).

TEST("save round: before and after run once around a save, whichever call writes it, and one inside another adds none")
{
	SaveRound   round;
	std::string did;
	const auto  before = [&] { did += round.Inside() ? 'b' : '?'; };
	const auto  after = [&] { did += round.Inside() ? 'a' : '?'; };
	CHECK(round.Around(before, [&] { did += 'w'; return 5; }, after) == 5);
	CHECK(did == "bwa");
	CHECK(!round.Inside());

	did.clear();
	round.Around(before, [&] { return round.Around(before, [&] { did += 'w'; return 0; }, after); }, after);
	CHECK(did == "bwa");
	CHECK(!round.Inside());
}

TEST("save round: what was placed for a save goes though its writing fails, and the next save is a whole one")
{
	SaveRound   round;
	std::string did;
	const auto  before = [&] { did += 'b'; };
	const auto  after = [&] { did += 'a'; };
	try {
		round.Around(before, []() -> int { throw std::runtime_error("disk"); }, after);
	} catch (const std::runtime_error&) {
		did += 'x';
	}
	CHECK(did == "bax");
	CHECK(!round.Inside());
	did.clear();
	round.Around(before, [&] { did += 'w'; return 0; }, after);
	CHECK(did == "bwa");
}

// 1.5.97 writes a script's save from a call of its own: up to 0.6.1 our items lying in the session were not placed for it.
TEST("save round: both of the game's calls that write a save go through it")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "SaveCall.cpp"));
	std::erase_if(code, [](unsigned char a_c) { return a_c <= ' '; });
	CHECK(code.contains("std::uintptr_tWrite(void*a_game,void*a_file){returnThrough(next,a_game,a_file);}"));
	CHECK(code.contains("returnThrough(nextOther,a_game,a_file);"));
	CHECK(code.contains("returnround.Around(Before,[&]{returna_next(a_game,a_file);},After);"));
	CHECK(code.contains("returnafter&&round.Inside()&&MainThread::IsMain();"));  // placed only where it is taken out again
}
