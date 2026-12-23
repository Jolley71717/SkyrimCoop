#include "Test.h"

#include "SourceTree.h"
#include "game/LoadRules.h"

#include <format>
#include <regex>

// A load can be refused with our player still in their world: the save needs a mod this game lacks, and they answer No.
// SKSE says "about to load" before the game has decided. What a load undoes must wait until the game takes the world.

namespace
{
	// Where a module may be told that the world goes or that another is here. Nowhere else: SKSE's messages come for a refused load too.
	constexpr std::string_view TOLD_IN[]{ "void LeaveWorld()", "void NewWorld(", "void LoadedWorld(", "void OnRevert(" };

	// A function's body in main.cpp: up to the closing brace at its own depth (one tab).
	std::string Body(const std::string& a_code, std::string_view a_head)
	{
		const auto from = a_code.find(a_head);
		if (from == std::string::npos) {
			return {};
		}
		return a_code.substr(from, a_code.find("\n\t}\n", from) - from);
	}

	std::vector<std::string> Told(const std::string& a_code)
	{
		static const std::regex  call{ R"((\w+)::(AfterLoad|BeforeLoad|NewGame|ForgetWorld|ForgetStandIns|WorldGone)\()" };
		std::vector<std::string> found;
		for (auto it = std::sregex_iterator(a_code.begin(), a_code.end(), call); it != std::sregex_iterator(); ++it) {
			found.push_back((*it)[1].str() + "::" + (*it)[2].str());
		}
		return found;
	}
}

TEST("load: no module is told that the world goes, or that another is here, straight from SKSE's messages")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	auto       messages = Told(Body(main, "void OnSKSEMessage("));
	for (const auto& name : messages) {
		Test::Fail(__FILE__, __LINE__, name + " is called in OnSKSEMessage, which hears of a refused load too: call it in LeaveWorld or LoadedWorld");
	}
	// Under the two messages of a load, only these are called at all, whatever a module's function is named.
	const auto body = Body(main, "void OnSKSEMessage(");
	for (const std::string_view message : { "kPreLoadGame:", "kPostLoadGame:" }) {
		const auto from = body.find(message);
		REQUIRE(from != std::string::npos);
		const auto part = body.substr(from, body.find("\n\t\t\tbreak;", from) - from);
		static const std::regex  module{ R"((\w+)::\w+\()" };
		std::size_t              calls = 0;
		for (auto it = std::sregex_iterator(part.begin(), part.end(), module); it != std::sregex_iterator(); ++it) {
			++calls;
			const auto name = (*it)[1].str();
			if (name != "logs" && name != "PlayerCharacter" && name != "LoadCall" && name != "HangWatch") {  // the hang watch times the load, a refused one too
				Test::Fail(__FILE__, __LINE__, it->str() + "...) is called under " + std::string{ message } + ", for a refused load too");
			}
		}
		CHECK(calls > 0);
	}
	// Every other place is one of those above, or the main menu's own (WatchNewWorld).
	std::size_t known = messages.size() + Told(Body(main, "void WatchNewWorld()")).size();
	for (const auto head : TOLD_IN) {
		const auto told = Told(Body(main, head));
		CHECK(told.size() > 3);  // found, and what it was
		known += told.size();
	}
	CHECK(known == Told(main).size());
}

TEST("load: every module with something to do at a load is told of it")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	const auto leaves = Body(main, "void LeaveWorld()");
	const auto loaded = Body(main, "void LoadedWorld(");
	std::size_t seen = 0;
	for (const auto& entry : std::filesystem::directory_iterator(*root / "src/game")) {
		if (entry.path().extension() != ".h") {
			continue;
		}
		const auto code = SourceTree::WithoutComments(SourceTree::Read(entry.path()));
		const auto module = entry.path().stem().string();
		if (module.ends_with("Rules")) {
			continue;  // a module's rules (DuelRules, RollRules, WorldRecordRules): told by their module, which is looked at here
		}
		const auto told = [&](std::string_view a_declared, const std::string& a_in, std::string_view a_name) {
			if (!code.contains(a_declared)) {
				return;
			}
			++seen;
			const auto call = std::format("{}::{}(", module, a_name);
			if (!a_in.contains("\t" + call) && !a_in.contains(" " + call)) {  // a line of its own, or its answer kept (WorldRecord)
				Test::Fail(__FILE__, __LINE__, std::format("{}::{} is not called where a load is told", module, a_name));
			}
		};
		told("void AfterLoad(", loaded, "AfterLoad");
		told("bool AfterLoad(", loaded, "AfterLoad");
		told("void BeforeLoad(", leaves, "BeforeLoad");
		told("void ForgetWorld(", leaves, "ForgetWorld");
		told("void ForgetStandIns(", leaves, "ForgetStandIns");
	}
	CHECK(seen >= 25);
}

TEST("load: one the game refuses leaves the world, and nothing is done after it")
{
	LoadRules::Watch load;
	CHECK(!load.Asked("Save1", false, true));  // about to load: the game may refuse yet
	CHECK(load.Loading());
	CHECK(load.End(false) == LoadRules::Ended::kKept);
	CHECK(!load.Loading());
}

TEST("load: one that works leaves the world once, as the game empties it, and the refused one before it changes nothing of that")
{
	LoadRules::Watch load;
	(void)load.Asked("Refused", true, true);
	(void)load.End(false);
	CHECK(!load.Asked("Save2", false, true));
	CHECK(!load.Left());
	CHECK(load.Leaves());
	CHECK(load.Left());
	CHECK(!load.Leaves());
	CHECK(load.Name() == "Save2");
	CHECK(!load.Died());
	CHECK(load.End(true) == LoadRules::Ended::kLoaded);
	(void)load.Asked("Save3", false, true);
	CHECK(load.End(false) == LoadRules::Ended::kKept);  // the world left for Save2 is not Save3's doing
}

TEST("load: with the game's own word of it not heard, the world is left at SKSE's, and a failed load says so")
{
	LoadRules::Watch load;
	CHECK(load.Asked("Save1", true, false));
	CHECK(load.Died());
	CHECK(!load.Leaves());
	CHECK(load.End(false) == LoadRules::Ended::kBroken);
	CHECK(load.Asked("Save2", false, false));
	CHECK(load.End(true) == LoadRules::Ended::kLoaded);
}

TEST("load: main leaves the world as the game empties it, and tells nobody of a load that was refused")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto main = SourceTree::WithoutComments(SourceTree::Read(*root / "src/main.cpp"));
	CHECK(main.contains("LoadCall::Install([] {\n\t\t\tif (load.Leaves()) {\n\t\t\t\tLeaveWorld();\n\t\t\t}\n\t\t});"));
	const auto messages = Body(main, "void OnSKSEMessage(");
	CHECK(messages.contains("if (load.Asked(MessageText(a_msg), died, LoadCall::Installed())) {\n\t\t\t\t\tLeaveWorld();\n\t\t\t\t}"));
	CHECK(messages.contains("switch (load.End(a_msg->data != nullptr)) {"));
	CHECK(messages.contains("\t\t\t\tLoadedWorld(true);\n\t\t\t\tbreak;"));
	CHECK(messages.contains("case LoadRules::Ended::kBroken:\n\t\t\t\tLoadedWorld(false);\n\t\t\t\tbreak;"));
	const auto count = [&](std::string_view a_call) {
		std::size_t found = 0;
		for (auto at = main.find(a_call); at != std::string::npos; at = main.find(a_call, at + 1)) {
			++found;
		}
		return found;
	};
	CHECK(count("LeaveWorld()") == 3);   // itself and the two above
	CHECK(count("LoadedWorld(") == 3);
}
