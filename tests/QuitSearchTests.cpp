#include "Test.h"

#include "SourceTree.h"

#include "game/QuitContacts.h"
#include "game/QuitSearchRules.h"

// The game's path searches put on hold at the quit (src/game/QuitSearchRules.h): asked for once, waited for, never beyond the limit.

using namespace std::chrono_literals;

namespace
{
	// A game whose searches end after so many updates; each rest takes a_rest.
	struct Game
	{
		bool                      ready = true;
		int                       endsAfter = 0;  // updates until it is held; under 0: never
		QuitSearchRules::Duration rest = 1ms;

		int                       asked = 0;
		int                       steps = 0;
		int                       rests = 0;
		bool                      early = false;  // looked at or updated before it was asked
		QuitSearchRules::Duration now{ 0 };

		bool Ready() const { return ready; }
		void Ask() { ++asked; }
		void Step()
		{
			early |= asked == 0;
			++steps;
			if (steps > 100000) {
				throw std::runtime_error("it does not end");
			}
		}
		bool Held()
		{
			early |= asked == 0;
			return asked > 0 && endsAfter >= 0 && steps >= endsAfter;
		}
		QuitSearchRules::Duration Waited() const { return now; }
		void                      Rest()
		{
			++rests;
			now += rest;
		}
	};
}

TEST("quit searches: held already, nothing is waited for")
{
	Game       game{ .endsAfter = 0 };
	const auto result = QuitSearchRules::Hold(game);
	CHECK(result.outcome == QuitSearchRules::Outcome::kHeld);
	CHECK(game.asked == 1);
	CHECK(game.steps == 0);
	CHECK(game.rests == 0);
}

TEST("quit searches: none running, the first update is enough and nothing is slept")
{
	Game       game{ .endsAfter = 1 };
	const auto result = QuitSearchRules::Hold(game);
	CHECK(result.outcome == QuitSearchRules::Outcome::kHeld);
	CHECK(result.steps == 1);
	CHECK(game.rests == 0);
}

TEST("quit searches: running ones are waited for, asked for only once")
{
	Game       game{ .endsAfter = 40 };
	const auto result = QuitSearchRules::Hold(game);
	CHECK(result.outcome == QuitSearchRules::Outcome::kHeld);
	CHECK(game.asked == 1);
	CHECK(result.steps == 40);
	CHECK(result.waited == 39ms);
	CHECK(!game.early);
}

TEST("quit searches: one that never ends does not hold up the quit")
{
	Game       game{ .endsAfter = -1 };
	const auto result = QuitSearchRules::Hold(game);
	CHECK(result.outcome == QuitSearchRules::Outcome::kLimit);
	CHECK(result.waited == QuitSearchRules::LIMIT);
	CHECK(QuitSearchRules::LIMIT <= 1s);
	CHECK(game.asked == 1);

	// a thread that comes back late: one rest over the limit at most
	Game       slow{ .endsAfter = -1, .rest = 300ms };
	const auto late = QuitSearchRules::Hold(slow);
	CHECK(late.outcome == QuitSearchRules::Outcome::kLimit);
	CHECK(late.waited == 1200ms);
}

TEST("quit searches: with no manager the game is not touched")
{
	Game       game{ .ready = false };
	const auto result = QuitSearchRules::Hold(game);
	CHECK(result.outcome == QuitSearchRules::Outcome::kNoManager);
	CHECK(game.asked == 0);
	CHECK(game.steps == 0);
}

TEST("quit contacts: whoever still waits on the list is forgotten, and a list that is not as read is left alone")
{
	using QuitContacts::Judge;
	using QuitContacts::What;
	constexpr std::uintptr_t LIST = 0x1000;
	constexpr auto           COUNT = LIST + QuitContacts::COUNT_AT;
	CHECK(Judge(LIST, COUNT, 0) == What::kEmpty);
	CHECK(Judge(LIST, COUNT, 1) == What::kForget);
	CHECK(Judge(LIST, COUNT, QuitContacts::MOST) == What::kForget);
	CHECK(Judge(LIST, COUNT, QuitContacts::MOST + 1) == What::kNotAsRead);
	CHECK(Judge(LIST, COUNT + 8, 1) == What::kNotAsRead);
	CHECK(Judge(COUNT, LIST, 1) == What::kNotAsRead);
}

TEST("quit contacts: the list is looked at after the game's shutdown, not before")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto text = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "GameThread.cpp"));
	const auto call = text.find("void ShutdownCall()");
	REQUIRE(call != std::string::npos);
	const auto body = text.substr(call, text.find("struct Site", call) - call);
	const auto down = body.find("shutdown();");
	const auto forget = body.find("QuitContacts::Forget();");
	REQUIRE(down != std::string::npos);
	REQUIRE(forget != std::string::npos);
	CHECK(forget > down);
}

// Code that only runs in the game, checked where it is written: the quit asks for the hold, after the rest of our own steps.
TEST("quit searches: the quit puts them on hold, as its last step, and the call without a limit is not used")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "main.cpp"));
	const auto quit = main.find("void OnQuit()");
	REQUIRE(quit != std::string::npos);
	const auto body = main.substr(quit, main.find("void OnFrame()", quit) - quit);
	const auto hold = body.find("QuitSearches::Hold();");
	REQUIRE(hold != std::string::npos);
	CHECK(hold > body.find("QuitPairs::End();"));
	CHECK(hold > body.find("QuitCrosshair::LetGo();"));
	const auto faces = body.find("QuitFaces::LetGo();");
	REQUIRE(faces != std::string::npos);
	CHECK(faces > body.find("QuitCrosshair::LetGo();"));  // who goes with these may leave their face to the list
	CHECK(faces > body.find("RaceMenu::AtQuit("));
	CHECK(hold > faces);

	const auto engine = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "QuitSearches.cpp"));
	CHECK(engine.contains("QuitSearchRules::Hold(engine)"));
	CHECK(!engine.contains("91402"));  // the game's own wait
}
