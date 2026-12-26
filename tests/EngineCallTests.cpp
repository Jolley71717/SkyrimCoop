#include "Test.h"

#include "SourceTree.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// Calls of the game or of CommonLib that crashed a game here, or can by their code, and whose name says nothing of it. The plugin's code runs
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
		// By its code, no crash of a game is known to be its: it takes a count of the body's 3D and gives it back, and would delete one on its way out a second time.
		// The library hands the handle over by value, the game reads it as an address: it crashed a game.
		Banned{ "SetLastRiddenMount(", "", "SetLastRidden in Horses.cpp" },
		Banned{ "FindCollidableRef(", "", "MetBody::OwnerOf, under the world's lock" },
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

	// Where a source text meets a body of the physics world, or reads one it met, with no guard of the world's lock still in
	// force there: "line N: ...". Another thread may take the body out and free it. a_text without its comments.
	std::vector<std::string> OutsideTheLock(std::string_view a_text)
	{
		constexpr std::array     TOUCHES{ std::string_view{ "PickObject(" }, std::string_view{ "->LinearCast(" }, std::string_view{ "rootCollidable" }, std::string_view{ "met.met[" }, std::string_view{ "OwnerOf(*" } };
		std::vector<std::string> out;
		std::vector<int>         guards;  // the depth of braces each stands in
		int                      depth = 0, line = 1;
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			const auto rest = a_text.substr(i);
			if (a_text[i] == '\n') {
				++line;
			} else if (a_text[i] == '{') {
				++depth;
			} else if (a_text[i] == '}') {
				--depth;
				while (!guards.empty() && guards.back() > depth) {
					guards.pop_back();
				}
			} else if (rest.starts_with("BSReadLockGuard guard{") && rest.substr(0, rest.find(';')).contains("worldLock")) {
				guards.push_back(depth);
			}
			for (const auto touch : TOUCHES) {
				if (guards.empty() && rest.starts_with(touch)) {
					out.push_back("line " + std::to_string(line) + ": " + std::string{ touch });
				}
			}
		}
		return out;
	}
}

TEST("engine calls: a body met is read under the lock it was met under")
{
	CHECK(OutsideTheLock("void F() {\n{\nRE::BSReadLockGuard guard{ w->worldLock };\nw->PickObject(p);\no = OwnerOf(*p.rootCollidable);\n}\n}\n").empty());
	CHECK((OutsideTheLock("void F() {\n{\nRE::BSReadLockGuard guard{ w->worldLock };\nx->LinearCast(b, i, c);\n}\no = OwnerOf(*met.met[i]);\n}\n") ==
		  std::vector<std::string>{ "line 6: OwnerOf(*", "line 6: met.met[" }));
	CHECK(OutsideTheLock("void F() {\nw->PickObject(p);\n}\n").size() == 1);
	CHECK(OutsideTheLock("void F() {\nRE::BSReadLockGuard guard{ vm->otherLock };\nw->PickObject(p);\n}\n").size() == 1);  // another lock

	const auto root = SourceTree::Root();
	REQUIRE(root);
	// Every file that reads a body it met. A ray asked only how far it came (Pings) needs no lock.
	std::vector<std::string> read;
	for (const auto& [name, text] : SourceTree::Code(*root, "src")) {
		if (!text.contains("rootCollidable") && !text.contains("->LinearCast(") && !text.contains("OwnerOf(*")) {
			continue;
		}
		read.push_back(name);
		for (const auto& found : OutsideTheLock(text)) {
			CHECK(name + " " + found == "");
		}
	}
	CHECK(std::ranges::find(read, "src/DevCommands.cpp") != read.end());
	CHECK(std::ranges::find(read, "src/game/SafeSpots.cpp") != read.end());
}

TEST("engine calls: the ones not to be used are found in code, not in comments, each where it is wrong")
{
	CHECK(Found("if (auto partner = RE::Actor::LookupByHandle(process->target); partner) {\n", "Pairs.cpp").size() == 1);
	CHECK(Found("const auto masks = a_player->GetTintList();\n", "DevCommands.cpp").size() == 1);
	CHECK(Found("\n\t\tactor->Disable();\n", "RemotePlayers.cpp").size() == 1);
	CHECK(Found("a_ref->Disable();\n", "Pickups.cpp").empty());  // a thing on the ground, no actor
	CHECK(Found("// Not GetTintList(): its fixed offsets are wrong\n", "DevCommands.cpp").empty());
	CHECK(Found("RE::TESObjectREFR::LookupByHandle(process->target)\n", "Pairs.cpp").empty());
}

TEST("engine calls: none of the ones not to be used is in the plugin")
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
