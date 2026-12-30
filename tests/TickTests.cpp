#include "Test.h"

#include "SourceTree.h"
#include "game/TickRules.h"

#include <format>
#include <regex>

// A part of the tick, or a message, that fails: the others go on, it is said once, and one that goes on failing ends the session
// (src/game/TickRules.h, GameThread::Part and Message).

namespace
{
	using namespace std::chrono_literals;
	using TickRules::Do;

	const TickRules::Clock::time_point T0{ std::chrono::hours(1) };

	// A function's body: up to the closing brace at its own depth.
	std::string Body(const std::string& a_code, std::string_view a_head)
	{
		const auto from = a_code.find(a_head);
		if (from == std::string::npos) {
			return {};
		}
		const auto  line = a_code.rfind('\n', from) + 1;
		std::string end = "\n" + a_code.substr(line, a_code.find_first_not_of('\t', line) - line) + "}\n";
		return a_code.substr(from, a_code.find(end, from) - from);
	}
}

TEST("tick: a part that fails each frame is said once, and ends the session after five seconds of it")
{
	TickRules::Failures failures;
	CHECK(failures.Failed("A", T0) == Do::kSay);
	for (int frame = 1; frame < 300; ++frame) {
		CHECK(failures.Failed("A", T0 + frame * 16ms) == Do::kNothing);  // 4.8 s
	}
	CHECK(failures.Failed("A", T0 + 5s) == Do::kEnd);
	CHECK(failures.Failed("A", T0 + 6s) == Do::kEnd);  // still, should nobody have listened
}

TEST("tick: one that works for most of the time goes on failing all the same")
{
	TickRules::Failures failures;
	CHECK(failures.Failed("A", T0) == Do::kSay);
	Do last = Do::kNothing;
	for (int second = 1; second <= 5; ++second) {
		failures.Worked("A");  // the frames between: it looks once a second
		last = failures.Failed("A", T0 + second * 1s);
	}
	CHECK(last == Do::kEnd);
}

TEST("tick: a few failures long ago are forgotten once it worked again")
{
	TickRules::Failures failures;
	for (int i = 0; i < 4; ++i) {
		(void)failures.Failed("A", T0 + i * 1s);
	}
	failures.Worked("A");
	CHECK(failures.Failed("A", T0 + 3s + TickRules::QUIET) == Do::kSay);
	failures.Worked("A");
	CHECK(failures.Failed("A", T0 + 10s + TickRules::QUIET) == Do::kNothing);
}

TEST("tick: a kind of message that comes seldom and never once worked is counted over any time")
{
	TickRules::Failures failures;
	CHECK(failures.Failed("message 9", T0) == Do::kSay);
	for (int i = 1; i < TickRules::MOST - 1; ++i) {
		CHECK(failures.Failed("message 9", T0 + i * 5min) == Do::kNothing);
	}
	CHECK(failures.Failed("message 9", T0 + 1h) == Do::kEnd);
}

TEST("tick: one part's failures are not another's, and a new session counts afresh")
{
	TickRules::Failures failures;
	for (int i = 0; i < 4; ++i) {
		(void)failures.Failed("A", T0 + i * 2s);
	}
	CHECK(failures.Failed("B", T0 + 8s) == Do::kSay);
	failures.Forget();
	CHECK(!failures.Any());
	CHECK(failures.Failed("A", T0 + 9s) == Do::kSay);
}

TEST("tick: the welcome must not fail once")
{
	TickRules::Failures failures;
	CHECK(failures.Failed("message 2", T0, true) == Do::kEnd);
}

TEST("tick: every module's call of a frame, and of the end of a session, has a guard of its own")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	// What is asked in passing there: no module's work.
	const std::vector<std::string> asked{ "Config::Get", "LocalPlayer::InWorld", "HangWatch::SetLoading", "HangWatch::SetSaveOrLoad", "CrashWatch::SetSession", "UI::GetSingleton", "Steam::Available", "Steam::StopHosting",
		"Steam::Leave", "GameThread::Broken", "Session::BrokeDown", "RemotePlayers::Count", "Clock::now", "GameThread::Part" };
	static const std::regex module{ R"((\w+::\w+)\()" };
	std::size_t             guarded = 0;
	const auto              look = [&](const std::string& a_body, std::string_view a_where) {
		REQUIRE(!a_body.empty());
		std::istringstream lines{ a_body };
		for (std::string line; std::getline(lines, line);) {
			std::size_t calls = 0;
			for (auto it = std::sregex_iterator(line.begin(), line.end(), module); it != std::sregex_iterator(); ++it) {
				calls += std::ranges::find(asked, (*it)[1].str()) == asked.end() && !(*it)[1].str().starts_with("std::") && !(*it)[1].str().starts_with("logs::") ? 1 : 0;
			}
			const bool part = line.contains("GameThread::Part(\"");
			guarded += part ? 1 : 0;
			if (calls > (part ? 1u : 0u)) {
				Test::Fail(__FILE__, __LINE__, std::format("{}: no guard of its own: {}", a_where, line));
			}
		}
	};
	look(Body(main, "void OnFrame()"), "main's frame");
	look(Body(session, "\tvoid Frame()"), "the session's frame");
	look(Body(session, "void AloneInOurWorld()"), "our world alone");
	look(Body(session, "void LeaveWorld(bool"), "the session left");
	look(Body(session, "void EndNow(std::string_view a_why, bool a_intoLobby)\n"), "the session's end");
	CHECK(guarded > 150);
	// Each message for itself, and none goes round it.
	const auto read = Body(session, "bool Read()");
	CHECK(read.contains("GameThread::Message(") && read.contains("[&] { Handle(event.data); }"));
	std::size_t handled = 0;
	for (auto at = session.find("Handle("); at != std::string::npos; at = session.find("Handle(", at + 1)) {
		++handled;
	}
	CHECK(handled == 2);  // itself and that one
	CHECK(!session.contains("GameThread::Stage(") && !main.contains("GameThread::Stage("));
	// The session's end is asked for in the frame, and the failures' guard closes the wheel.
	CHECK(Body(main, "void OnFrame()").contains("Session::BrokeDown();"));
	const auto thread = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/GameThread.cpp"));
	CHECK(Body(thread, "\tvoid PartFailed(").contains("Pings::CallOff();"));
	CHECK(Body(thread, "void GuardedTick()").contains("Pings::CallOff();"));
}
