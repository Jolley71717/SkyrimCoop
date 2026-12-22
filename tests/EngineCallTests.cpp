#include "Test.h"

#include "SourceTree.h"

#include <array>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// Calls of the game or of CommonLib that crashed a game here, and whose name says nothing of it. The plugin's code runs
// only in the game, so they are looked for where it is written; each has a call to use in its place.

namespace
{
	struct Banned
	{
		std::string_view call;
		std::string_view file;  // only in this file; empty: anywhere
		std::string_view instead;
	};

	constexpr std::array BANNED{
		// Casts whatever the handle names to an actor, unchecked. AIProcess::target names any reference: a furniture read
		// as an actor crashed the tick.
		Banned{ "Actor::LookupByHandle(", "", "TESObjectREFR::LookupByHandle and As<RE::Actor>()" },
		// Reads fixed offsets that moved on 1.7: it gave a bad pointer and crashed both games.
		Banned{ "GetTintList(", "", "GetPlayerRuntimeData()'s overlayTintMasks, else its tintMasks" },
		// An actor's Disable is a task run a frame later. A load begun before that unloads the actor, and the task crashed.
		Banned{ "->Disable()", "RemotePlayers.cpp", "DisableNow" },
		Banned{ "->Disable()", "NpcSync.cpp", "RemotePlayers' graveyard" },
	};

	// Each banned call in a source text, as "line N: ...". What a comment says is no call.
	std::vector<std::string> Found(std::string_view a_text, std::string_view a_file)
	{
		std::vector<std::string> out;
		std::istringstream       lines{ std::string{ a_text } };
		std::string              line;
		for (int number = 1; std::getline(lines, line); ++number) {
			const std::string_view code = std::string_view{ line }.substr(0, line.find("//"));
			for (const auto& banned : BANNED) {
				if ((banned.file.empty() || banned.file == a_file) && code.contains(banned.call)) {
					out.push_back("line " + std::to_string(number) + ": " + std::string{ banned.call } + " (use " + std::string{ banned.instead } + ")");
				}
			}
		}
		return out;
	}
}

TEST("engine calls: the ones that crashed a game are found in code, not in comments, each where it is wrong")
{
	CHECK(Found("if (auto partner = RE::Actor::LookupByHandle(process->target); partner) {\n", "Pairs.cpp").size() == 1);
	CHECK(Found("const auto masks = a_player->GetTintList();\n", "DevCommands.cpp").size() == 1);
	CHECK(Found("\n\t\tactor->Disable();\n", "RemotePlayers.cpp").size() == 1);
	CHECK(Found("a_ref->Disable();\n", "Pickups.cpp").empty());  // a thing on the ground, no actor
	CHECK(Found("// Not GetTintList(): its fixed offsets are wrong\n", "DevCommands.cpp").empty());
	CHECK(Found("RE::TESObjectREFR::LookupByHandle(process->target)\n", "Pairs.cpp").empty());
}

TEST("engine calls: none of the ones that crashed a game is in the plugin")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	int files = 0;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(*root / "src")) {
		const auto extension = entry.path().extension();
		if (!entry.is_regular_file() || (extension != ".cpp" && extension != ".h")) {
			continue;
		}
		++files;
		const auto name = entry.path().filename().string();
		for (const auto& found : Found(SourceTree::Read(entry.path()), name)) {
			CHECK(name + " " + found == "");
		}
	}
	CHECK(files > 100);
}
