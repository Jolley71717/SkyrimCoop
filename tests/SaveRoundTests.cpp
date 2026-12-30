#include "Test.h"

#include "SourceTree.h"
#include "game/SaveRound.h"
#include "game/SaveTrouble.h"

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

TEST("save trouble: the player is told once for a save that something failed in, and of no failure outside one")
{
	SaveTrouble trouble;
	trouble.Failed();  // a part of the tick, no save's
	trouble.Begun();
	CHECK(!trouble.Over());
	trouble.Begun();
	trouble.Failed();
	trouble.Failed();
	CHECK(trouble.Over());
	CHECK(!trouble.Over());  // once
	trouble.Failed();        // after it
	trouble.Begun();
	CHECK(!trouble.Over());
	// It begins twice, by the game's call and by SKSE's word: what failed between the two is told.
	trouble.Begun();
	trouble.Failed();
	trouble.Begun();
	CHECK(trouble.Over());
	// Two saves with no frame between them: the first one's is not forgotten, and said once.
	trouble.Begun();
	trouble.Failed();
	trouble.Begun();
	CHECK(trouble.Over());
	CHECK(!trouble.Over());
}

TEST("save trouble, the game side: a failed part and a record that could not be written say so, and the frame after tells the player")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	const auto over = main.find("if (GameThread::SaveOver()) {");
	REQUIRE(over != std::string::npos);
	const auto told = main.find("GameThread::Part(\"TellSaveTrouble\", [&] { TellSaveTrouble(); });", over);
	CHECK((told != std::string::npos && told < main.find("BugReport::Frame", over)));
	const auto tells = main.find("void TellSaveTrouble()");
	REQUIRE(tells != std::string::npos);
	CHECK(main.substr(tells, main.find("\n\t}\n", tells) - tells).contains("Text::Get(\"notice.save_trouble\")"));
	const auto save = main.find("case SKSE::MessagingInterface::kSaveGame:");
	REQUIRE(save != std::string::npos);
	CHECK(main.find("GameThread::SaveBegun();", save) < main.find("GameThread::Part(", save));
	// The first thing of a save, ahead of what may return early: SKSE's word of it comes later.
	const auto call = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/SaveCall.cpp"));
	const auto before = call.find("void Before()");
	REQUIRE(before != std::string::npos);
	CHECK(call.find("GameThread::SaveBegun();", before) < call.find("if (!before) {", before));
	const auto thread = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/GameThread.cpp"));
	const auto failed = thread.find("void PartFailed(");
	REQUIRE(failed != std::string::npos);
	CHECK(thread.find("SaveFailed();", failed) < thread.find("try {", failed));
	std::size_t records = 0;
	for (const auto& [name, code] : SourceTree::Code(*root, "src")) {
		for (auto at = code.find("\"Co-save: could not "); at != std::string::npos; at = code.find("\"Co-save: could not ", at + 1)) {
			++records;
			const auto next = code.find('\n', at) + 1;
			if (!code.substr(code.find_first_not_of('\t', next)).starts_with("GameThread::SaveFailed();")) {
				Test::Fail(__FILE__, __LINE__, name + ": a record that could not be written, and the player hears nothing");
			}
		}
	}
	CHECK(records >= 25);
}
