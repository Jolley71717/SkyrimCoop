#include "Test.h"

#include "SourceTree.h"

#include "game/QuitSoundRules.h"

#include <thread>

// No sound starts once the game quits (src/game/QuitSoundRules.h).

using namespace std::chrono_literals;

TEST("quit sounds: open until it is shut, then refused, and counted")
{
	QuitSoundRules::Gate gate;
	CHECK(gate.Empty());
	REQUIRE(gate.Enter());
	CHECK(!gate.Empty());
	gate.Leave();
	CHECK(gate.Empty());
	gate.Shut();
	CHECK(!gate.Enter());
	CHECK(gate.Empty());  // one turned away is not inside
	CHECK(gate.Made() == 1);
	CHECK(gate.Refused() == 1);
	gate.Open();
	CHECK(gate.Enter());
}

TEST("quit sounds: one just being started is waited for, with the gate shut behind it")
{
	QuitSoundRules::Gate gate;
	REQUIRE(gate.Enter());
	int        rests = 0;
	const bool empty = QuitSoundRules::ShutAndWait(gate, [] { return 0ms; }, [&] {
		CHECK(!gate.Enter());
		if (++rests == 3) {
			gate.Leave();
		}
	});
	CHECK(empty);
	CHECK(rests == 3);
}

TEST("quit sounds: the wait ends at its limit, and the gate stays shut")
{
	QuitSoundRules::Gate     gate;
	QuitSoundRules::Duration now{ 0 };
	REQUIRE(gate.Enter());
	CHECK(!QuitSoundRules::ShutAndWait(gate, [&] { return now; }, [&] { now += 100ms; }));
	CHECK(now == QuitSoundRules::LIMIT);
	CHECK(!gate.Enter());
}

TEST("quit sounds: once the wait is over no start runs on another thread")
{
	int late = 0;
	for (int round = 0; round < 200; ++round) {
		QuitSoundRules::Gate gate;
		std::atomic<bool>    outputs{ true };  // what the shutdown takes away
		std::atomic<int>     missed{ 0 };
		std::atomic<bool>    end{ false };
		std::thread          audio{ [&] {
			while (!end) {
				if (gate.Enter()) {
					missed += outputs ? 0 : 1;
					gate.Leave();
				}
			}
		} };
		while (gate.Made() == 0) {
			std::this_thread::yield();
		}
		const bool empty = QuitSoundRules::ShutAndWait(gate, [] { return 0ms; }, [] { std::this_thread::yield(); });
		outputs = false;
		while (gate.Refused() == 0) {
			std::this_thread::yield();
		}
		end = true;
		audio.join();
		late += missed + (empty ? 0 : 1);
	}
	CHECK(late == 0);
}

// Code that only runs in the game, checked where it is written.
TEST("quit sounds: the quit stops them, and a refused start is marked as the game marks its own")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "main.cpp"));
	const auto quit = main.find("void OnQuit()");
	REQUIRE(quit != std::string::npos);
	const auto body = main.substr(quit, main.find("void OnFrame()", quit) - quit);
	const auto stop = body.find("QuitSounds::Stop();");
	REQUIRE(stop != std::string::npos);
	CHECK(stop < body.find("QuitSearches::Hold();"));  // that is the last step
	CHECK(main.contains("QuitSounds::Install();"));
	const auto sounds = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "QuitSounds.cpp"));
	const auto hook = sounds.find("StartHook(void* a_sound)");
	REQUIRE(hook != std::string::npos);
	const auto refused = sounds.find("if (!gate.Enter())", hook);
	const auto marked = sounds.find("MarkFailed(a_sound);", hook);
	const auto asked = sounds.find("originalStart(a_sound)", hook);
	REQUIRE(refused != std::string::npos);
	REQUIRE(marked != std::string::npos);
	REQUIRE(asked != std::string::npos);
	CHECK(refused < marked);
	CHECK(marked < asked);
}
