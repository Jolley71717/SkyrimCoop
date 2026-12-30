#include "Test.h"

#include "SourceTree.h"
#include "TickRules.h"
#include "net/VitalKinds.h"

#include <format>
#include <regex>

// A part of the tick, or a message, that fails: the others go on, it is said once, and one that goes on failing ends the session
// (common/TickRules.h, GameThread::Part and Message).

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

TEST("tick: a part of the session's that fails each frame is said once, and ends the session after five seconds of it")
{
	TickRules::Failures failures;
	CHECK(failures.Failed("A", T0, true) == Do::kSay);
	for (int frame = 1; frame < 300; ++frame) {
		CHECK(failures.Failed("A", T0 + frame * 16ms, true) == Do::kNothing);  // 4.8 s
	}
	Do last = Do::kNothing;
	for (int frame = 300; frame < 330 && last != Do::kEnd; ++frame) {
		last = failures.Failed("A", T0 + frame * 16ms, true);
	}
	CHECK(last == Do::kEnd);
}

TEST("tick: one that fails once a second goes on failing all the same")
{
	TickRules::Failures failures;
	CHECK(failures.Failed("A", T0, true) == Do::kSay);
	Do last = Do::kNothing;
	for (int second = 1; second <= 5; ++second) {
		last = failures.Failed("A", T0 + second * 1s, true);
	}
	CHECK(last == Do::kEnd);
}

TEST("tick: short hitches of many frames each, some seconds apart, end nothing")
{
	TickRules::Failures failures;
	for (const auto from : { 0s, 10s, 20s }) {
		for (int frame = 0; frame < 6; ++frame) {
			CHECK(failures.Failed("A", T0 + from + frame * 16ms, true) != Do::kEnd);
		}
	}
}

TEST("tick: failures long ago are forgotten, also of what never worked")
{
	TickRules::Failures failures;
	for (int i = 0; i < 4; ++i) {
		(void)failures.Failed("A", T0 + i * 2s, true);
	}
	const auto later = T0 + 6s + TickRules::QUIET;
	CHECK(failures.Failed("A", later, true) == Do::kSay);
	CHECK(failures.Failed("A", later + 6s, true) == Do::kNothing);
}

TEST("tick: a part that runs without a session too is said once and ends none, however long it fails")
{
	TickRules::Failures failures;
	CHECK(failures.Failed("A", T0, false) == Do::kSay);
	for (int second = 1; second < 60; ++second) {
		CHECK(failures.Failed("A", T0 + second * 1s, false) == Do::kNothing);
	}
}

TEST("tick: one part's failures are not another's, and a new session counts afresh")
{
	TickRules::Failures failures;
	for (int i = 0; i < 4; ++i) {
		(void)failures.Failed("A", T0 + i * 2s, true);
	}
	CHECK(failures.Failed("B", T0 + 8s, true) == Do::kSay);
	failures.Forget();
	CHECK(failures.Failed("A", T0 + 9s, true) == Do::kSay);
}

TEST("messages: one left out is said once for its kind, and to the player once a session")
{
	TickRules::Skipped skipped;
	const auto         first = skipped.Failed(7);
	CHECK(first.log && first.player);
	const auto again = skipped.Failed(7);
	CHECK(!again.log && !again.player);
	const auto other = skipped.Failed(9);
	CHECK(other.log && !other.player);
	skipped.Forget();
	const auto next = skipped.Failed(7);
	CHECK(next.log && next.player);
}

TEST("messages: the session ends without what opens it and what says what is in the world, and with nothing else")
{
	using MT = Protocol::MessageType;
	for (const auto type : { MT::kWelcome, MT::kPluginTable, MT::kApart, MT::kRemoteLoot, MT::kLootCaughtUp, MT::kDropGone, MT::kDropYours, MT::kRemoteAltars, MT::kQuestReset, MT::kSideRows, MT::kSides, MT::kQuestRules, MT::kQuestPlan }) {
		CHECK(VitalKinds::Vital(type));
	}
	for (const auto type : { MT::kRemoteState, MT::kRemoteChat, MT::kNpcStates, MT::kRemoteFace, MT::kPing, MT::kRemoteQuests, MT::kRemoteLine }) {
		CHECK(!VitalKinds::Vital(type));
	}
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	// Where one of them fails nothing after it is read, and nothing more of the frame is run.
	const auto heard = Body(session, "bool Heard(F&& a_read");
	CHECK(heard.contains("case GameThread::Heard::kEnds:\n\t\t\t\tSession::BrokeDown();\n\t\t\t\treturn false;"));
	const auto read = Body(session, "bool Read()");
	CHECK(read.contains("if (!Heard([&] { Handle(event.data); }, event.data.empty() ? 0u : event.data.front(), Vital(event.data))) {\n\t\t\t\t\t\treturn false;"));
	CHECK(Body(session, "\tvoid Frame()").contains("over = !Read(); });\n\t\tif (over) {\n\t\t\treturn;"));
}

TEST("tick: every module's call of a frame, and of the end of a session, has a guard of its own")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	// What is asked in passing there: no module's work.
	const std::vector<std::string> asked{ "Config::Get", "LocalPlayer::InWorld", "HangWatch::SetLoading", "HangWatch::SetSaveOrLoad", "CrashWatch::SetSession", "UI::GetSingleton", "Steam::Available", "Steam::StopHosting",
		"Steam::Leave", "GameThread::Broken", "GameThread::SaveOver", "Session::BrokeDown", "RemotePlayers::Count", "Clock::now", "GameThread::Part", "GameThread::SessionPart" };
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
			const bool part = line.contains("GameThread::Part(\"") || line.contains("GameThread::SessionPart(\"");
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
	CHECK(Body(session, "bool Heard(F&& a_read").contains("GameThread::Message(") && read.contains("[&] { Handle(event.data); }"));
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

// By the text alone: a call without its module's name (CheckSteam) is not seen here, and a guard catches what is thrown, not a
// fault inside the engine (an access violation).
TEST("tick: every module's turn at a load, a new game, a save, the game's reset and a player's leaving has a guard of its own")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	// What is asked in passing there and changes nothing: no module's turn.
	const std::vector<std::string> asked{ "HangWatch::SetSaveOrLoad", "NewGame::InOpening", "LocalPlayer::InWorld", "UI::GetSingleton", "Session::Active", "WorldRecord::Hosts",
		"GameThread::SaveBegun" };
	static const std::regex call{ R"((\w+)::(\w+)\()" };
	static const std::regex guard{ R"re(GameThread::Part\("(\w+::\w+)", \[&\] \{(.*)\}\);)re" };
	const auto calls = [&](const std::string& a_text) {
		std::vector<std::string> out;
		for (auto it = std::sregex_iterator(a_text.begin(), a_text.end(), call); it != std::sregex_iterator(); ++it) {
			const auto by = (*it)[1].str();
			const auto whole = by + "::" + (*it)[2].str();
			if (by != "logs" && by != "std" && std::ranges::find(asked, whole) == asked.end()) {
				out.push_back(whole);
			}
		}
		return out;
	};
	// What is wrong with a body's lines, and how many good guards it has: each holds one call, the one it is named for.
	const auto wrong = [&](const std::string& a_body, std::size_t& a_guarded) {
		std::string        out;
		std::istringstream lines{ a_body };
		for (std::string line; std::getline(lines, line);) {
			std::smatch part;
			if (std::regex_search(line, part, guard)) {
				const auto held = calls(part[2].str());
				if (held.size() == 1 && held[0] == part[1].str()) {
					++a_guarded;
				} else {
					out += std::format("{} holds {} call(s){} ", part[1].str(), held.size(), held.empty() ? "" : ", first " + held[0]);
				}
				continue;
			}
			for (const auto& one : calls(line)) {
				out += one + " ";
			}
		}
		return out;
	};
	const auto look = [&](const std::string& a_body, std::string_view a_where, std::size_t a_count) {
		std::size_t guarded = 0;
		if (const auto out = wrong(a_body, guarded); !out.empty()) {
			Test::Fail(__FILE__, __LINE__, std::format("{}: no guard of its own: {}", a_where, out));
		}
		if (guarded != a_count) {
			Test::Fail(__FILE__, __LINE__, std::format("{}: {} guards, not {}: one is gone, or a new one is to be counted here", a_where, guarded, a_count));
		}
	};
	const auto said = [&](std::string_view a_case) {
		const auto from = main.find(a_case);
		return from == std::string::npos ? std::string{} : main.substr(from, main.find("\n\t\t\tbreak;", from) - from);
	};
	look(Body(main, "void LeaveWorld()"), "a load, the world left", 51);
	look(Body(main, "void LoadedWorld("), "a load, over", 21);
	look(Body(main, "void NewWorld("), "a new game", 60);
	look(said("case SKSE::MessagingInterface::kNewGame:"), "a new game, said by SKSE", 1);
	look(Body(main, "void WatchNewWorld()"), "the main menu after a world", 4);
	look(Body(main, "void OnRevert("), "the game reset", 51);
	look(said("case SKSE::MessagingInterface::kSaveGame:"), "a save", 19);
	look(Body(main, "void OnSave("), "the co-save, written", 18);
	look(Body(session, "void OtherGone("), "another player gone", 16);
	// Seen when it is missing, when one guard holds another call too, another's alone, the same one twice, and none.
	std::size_t guarded = 0;
	const auto  part = [](std::string_view a_name, std::string_view a_held) { return std::format("\t\tGameThread::Part(\"{}\", [&] {{ {} }});\n", a_name, a_held); };
	CHECK(wrong("\t\tRiding::ForgetWorld();\n", guarded) == "Riding::ForgetWorld ");
	CHECK(!wrong(part("Riding::ForgetWorld", "Riding::ForgetWorld(); Pairs::ForgetWorld();"), guarded).empty());
	CHECK(!wrong(part("Riding::ForgetWorld", "Riding::Loaded();"), guarded).empty());
	CHECK(!wrong(part("Riding::ForgetWorld", "Riding::ForgetWorld(); Riding::ForgetWorld();"), guarded).empty());
	CHECK(!wrong(part("Riding::ForgetWorld", ""), guarded).empty());
	CHECK(guarded == 0);
	CHECK(wrong(part("Riding::ForgetWorld", "Riding::ForgetWorld();"), guarded).empty());
	CHECK(guarded == 1);
	// What is not known after a failure is taken so that nothing of another world stays: a friend's game still asks for the doors.
	CHECK(Body(main, "void LoadedWorld(").contains("bool other = a_worked && WorldRecord::Hosts();"));
	CHECK(Body(main, "void NewWorld(").contains("bool other = WorldRecord::Hosts();"));
	const auto record = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/WorldRecord.cpp"));
	const auto fresh = record.find("bool NewGame()");
	REQUIRE(fresh != std::string::npos);
	CHECK(record.find("kept.NewWorld();", fresh) < record.find("NewWorldId()", fresh));  // empty before anything that can fail
	CHECK(record.find("number.New(0);", fresh) < record.find("NewWorldId()", fresh));
}

TEST("tick: only what runs in a session and nowhere else can end it")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	CHECK(!SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp")).contains("SessionPart("));
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src/net/Session.cpp"));
	const auto frame = Body(session, "\tvoid Frame()");
	const auto in = frame.find("if (!client) {");
	REQUIRE(in != std::string::npos);
	const auto first = session.find("SessionPart(");
	CHECK(first > session.find(frame) + in);  // none before there is a connection, nor in what the frame calls
	const std::string  own = frame.substr(frame.find("return;", in));
	std::istringstream lines{ own };
	std::size_t        parts = 0;
	for (std::string line; std::getline(lines, line);) {
		parts += line.contains("GameThread::SessionPart(") ? 1 : 0;
		if (line.contains("GameThread::Part(") && !line.contains("Downed::Frame(0, {})")) {  // which runs without a session too
			Test::Fail(__FILE__, __LINE__, "of the session's own tick, and never ends it: " + line);
		}
	}
	CHECK(parts > 50);
}
