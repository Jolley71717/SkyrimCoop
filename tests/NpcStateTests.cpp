#include "Test.h"

#include "SourceTree.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// What NpcSync knows (the variables of src/game/NpcSync*.cpp) and its two clean-ups: Clear, as the session ends, and ForgetWorld, as a
// load takes the world away. Each variable is set anew in both, or stands below with why it stays. A new one is on neither side: it
// has to be thought about. Read where it is written, as this code only runs in the game.

namespace
{
	enum class Stays
	{
		kEnd,    // when the session ends
		kWorld,  // when the world goes
		kBoth
	};

	struct Kept
	{
		std::string_view name;
		Stays            at;
		std::string_view why;
	};

	constexpr Kept KEPT[]{
		// the session goes on over a load
		{ "active", Stays::kWorld, "the session's" },
		{ "ourId", Stays::kWorld, "the session's" },
		{ "hostId", Stays::kWorld, "the session's" },
		{ "owners", Stays::kWorld, "the server's word" },
		{ "sequences", Stays::kWorld, "a number goes on for as long as the others know the last one" },
		{ "upsAsked", Stays::kWorld, "the server's word" },
		{ "upsPassed", Stays::kWorld, "the server's word" },
		{ "theirUps", Stays::kWorld, "the server's word: raised again here as they load" },
		{ "theirMade", Stays::kWorld, "the server's word" },
		{ "theDead", Stays::kWorld, "the session's dead; those killed in this world are forgotten (deadHere)" },
		{ "storyLeft", Stays::kWorld, "the session's dead" },
		{ "diedBefore", Stays::kWorld, "to be said to the server yet" },
		{ "deathsSaid", Stays::kWorld, "said, and Bodies has not taken them yet" },
		{ "answersOwed", Stays::kWorld, "owed to friends in the next frame" },
		{ "health", Stays::kWorld, "by the NPC, not by its actor here; healthLooks says that no copy was seen since" },
		{ "healthCounts", Stays::kWorld, "counts" },
		{ "hitSeq", Stays::kWorld, "a number goes on for the session" },
		{ "refusalsLoggedAll", Stays::kWorld, "a bound on the log for the session" },
		{ "flightsLogged", Stays::kWorld, "a bound on the log for the session" },
		{ "stoppedClock", Stays::kWorld, "how long a menu held our world" },
		// ... and these are gone over one by one, or go by themselves
		{ "copies", Stays::kWorld, "each is taken off its actor" },
		{ "places", Stays::kWorld, "each is told of the new world" },
		{ "ourDowns", Stays::kWorld, "filled there: said in the next frame" },
		{ "deletedSpawns", Stays::kWorld, "emptied in the next frame" },
		{ "runIds", Stays::kWorld, "made anew by the next scan" },
		{ "heard", Stays::kWorld, "taken in the next frame" },
		{ "recording", Stays::kWorld, "how many runIds holds" },
		{ "fights", Stays::kWorld, "each is over by its time" },
		{ "borrowing", Stays::kEnd, "EndBorrowed" },
		{ "healthLooks", Stays::kEnd, "a number that only goes up" },
		// in the co-save, whose own clean-up is RevertCoSave
		{ "homes", Stays::kBoth, "outlives the session until each is back" },
		{ "stops", Stays::kBoth, "WakeAll" },
		{ "restAgain", Stays::kBoth, "WakeAll" },
		// other modules', who end them
		{ "kept", Stays::kBoth, "Hold: Changes takes each back" },
		{ "standing", Stays::kBoth, "Stand: Changes takes each back" },
		{ "casts", Stays::kBoth, "HoldCast: Scenes hands over an empty one" },
		// neither a session's nor a world's
		{ "stoodIds", Stays::kBoth, "KeepBodiesUnseen, after stood is emptied" },
		{ "letGoPending", Stays::kBoth, "ResetLetGo, which leaves those it can't reset yet" },
		{ "letGoAt", Stays::kBoth, "each is over by its time" },
		{ "inWorldSince", Stays::kBoth, "ResetLetGo asks the game" },
		{ "nextScan", Stays::kBoth, "the clock's" },
		{ "nextMagicka", Stays::kBoth, "the clock's" },
		{ "stageMade", Stays::kBoth, "the clock's" },
		{ "mayRest", Stays::kBoth, "what the game's saves were hooked for" },
		{ "scriptsHooked", Stays::kBoth, "a hook's" },
		{ "magicHookAsked", Stays::kBoth, "a hook's" },
		{ "hitSink", Stays::kBoth, "the game's to call" },
		{ "deathSink", Stays::kBoth, "a count for the developer channel, emptied as it is read" },
		{ "counts", Stays::kBoth, "counts for the developer channel" },
		{ "madeCounts", Stays::kBoth, "counts for the developer channel" },
		{ "copyMagicRefused", Stays::kBoth, "counts for the developer channel" },
		{ "pairActionsSent", Stays::kBoth, "a count for the developer channel" },
		{ "refuseCopyMagic", Stays::kBoth, "the developer channel's switch" },
		{ "armTaught", Stays::kBoth, "the developer channel's, taken back by its own word" },
		{ "saidCopyIdsFull", Stays::kBoth, "said once" },
		{ "placingOurs", Stays::kBoth, "one call's" },
		{ "killingOnWord", Stays::kBoth, "one call's" },
		{ "ourRaise", Stays::kBoth, "one call's" },
	};

	// The names of the variables at a file's own level: two tabs in, in a namespace of its own.
	std::vector<std::string> Variables(const std::string& a_code)
	{
		std::vector<std::string> out;
		std::istringstream       lines{ a_code };
		bool                     inside = false;
		for (std::string line; std::getline(lines, line);) {
			line.erase(line.find_last_not_of(" \t\r") + 1);
			if (line == "\tnamespace" || line.starts_with("\tinline namespace")) {
				inside = true;
			} else if (line == "\t}") {
				inside = false;
			}
			if (!inside || line.size() < 4 || !line.starts_with("\t\t") || !std::isalpha(static_cast<unsigned char>(line[2])) || line.back() != ';') {
				continue;
			}
			const std::string_view text{ line.data() + 2, line.size() - 3 };
			if (std::ranges::any_of(std::vector<std::string_view>{ "using ", "constexpr ", "struct ", "class ", "enum ", "extern ", "static_assert" },
					[&](std::string_view a_word) { return text.starts_with(a_word); })) {
				continue;
			}
			// A count for the developer channel, a lock, another name of a part, the game's own function behind a hook.
			auto declared = text.substr(0, (std::min)(text.find(" = "), text.find('{')));
			if (declared.starts_with("std::atomic<std::uint64_t>") && declared.find("Logged") == std::string_view::npos) {
				continue;
			}
			if (declared.back() == ')' || declared.starts_with("std::atomic<std::uint32_t>") || declared.starts_with("std::mutex") || declared.contains('&')) {
				continue;
			}
			declared = declared.substr(0, declared.find_last_not_of(' ') + 1);
			const auto name = declared.substr(declared.find_last_of(" *") + 1);
			if (!name.starts_with("original")) {
				out.emplace_back(name);
			}
		}
		return out;
	}

	// The body of a function: of NpcSync's own, one tab in, or of those its files share, two.
	std::string Body(const std::string& a_code, const std::string& a_head)
	{
		for (const std::string tabs : { "\n\t", "\n\t\t" }) {
			if (const auto at = a_code.find(tabs + a_head + "\n"); at != std::string::npos) {
				return a_code.substr(at, a_code.find(tabs + "}", at) - at);
			}
		}
		return {};
	}

	// ... and of each function without a value that it calls on a line of its own: a file's own part of a clean-up.
	std::string WithParts(const std::string& a_code, const std::string& a_head)
	{
		const auto         body = Body(a_code, a_head);
		auto               out = body;
		std::istringstream lines{ body };
		for (std::string line; std::getline(lines, line);) {
			const auto from = line.find_first_not_of('\t');
			const auto to = line.find("();");
			if (from != std::string::npos && to != std::string::npos && std::ranges::all_of(line.substr(from, to - from), [](unsigned char a_char) { return std::isalnum(a_char) != 0; })) {
				out += Body(a_code, "void " + line.substr(from, to - from) + "()");
			}
		}
		return out;
	}

	// Whether a body sets a variable anew: given a value, emptied, counted on, or handed to what forgets a world.
	bool SetsAnew(const std::string& a_body, std::string_view a_name)
	{
		const auto word = [](char a_char) { return std::isalnum(static_cast<unsigned char>(a_char)) || a_char == '_'; };
		for (auto at = a_body.find(a_name); at != std::string::npos; at = a_body.find(a_name, at + 1)) {
			auto end = at + a_name.size();
			if (word(a_body[at - 1]) || a_body[at - 1] == '.' || (end < a_body.size() && word(a_body[end]))) {
				continue;
			}
			while (end < a_body.size() && (word(a_body[end]) || a_body[end] == '.')) {
				++end;
			}
			const auto told = std::string_view{ a_body }.substr(at + a_name.size(), end - at - a_name.size());
			const auto call = told.substr(told.find_last_of('.') + 1);
			const auto line = a_body.rfind('\n', at) + 1;
			if (a_body.compare(end, 3, " = ") == 0 || a_body.compare(at - 2, 2, "++") == 0 ||
				std::string_view{ a_body }.substr(line, at - line).contains("WorldGone(") ||
				(a_body[end] == '(' && (call == "clear" || call == "Clear" || call == "Assign" || call == "reset" || call == "WorldGone"))) {
				return true;
			}
		}
		return false;
	}
}

TEST("npc state: every variable is set anew as the session ends and as the world goes, or says why it stays")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::vector<std::string> names;
	std::string              code;
	for (const auto& entry : std::filesystem::directory_iterator(*root / "src" / "game")) {
		if (entry.path().extension() != ".cpp" || !entry.path().stem().string().starts_with("NpcSync")) {
			continue;
		}
		const auto one = SourceTree::WithoutComments(SourceTree::Read(entry.path()));
		std::ranges::move(Variables(one), std::back_inserter(names));
		code += one;
	}
	const auto end = WithParts(code, "void Clear()");
	const auto world = WithParts(code, "void ForgetWorld()");
	REQUIRE(names.size() > 80);
	REQUIRE(end.size() > 1000);
	REQUIRE(world.size() > 1000);
	std::map<std::string_view, const Kept*> stays;
	for (const auto& one : KEPT) {
		CHECK(!one.why.empty());
		CHECK(stays.emplace(one.name, &one).second);
		if (std::ranges::find(names, one.name) == names.end()) {
			Test::Fail(__FILE__, __LINE__, std::string{ one.name } + " is listed as staying, and is no variable any more");
		}
	}
	for (const auto& name : names) {
		const auto one = stays.find(name);
		const auto look = [&](const std::string& a_body, Stays a_at, const char* a_when) {
			Test::Checked();
			const bool may = one != stays.end() && (one->second->at == a_at || one->second->at == Stays::kBoth);
			if (SetsAnew(a_body, name) == may) {
				Test::Fail(__FILE__, __LINE__, name + (may ? " is listed as staying " : " is neither set anew nor listed as staying ") + a_when + (may ? ", and is set anew" : ""));
			}
		};
		look(end, Stays::kEnd, "when the session ends");
		look(world, Stays::kWorld, "when the world goes");
	}
}
