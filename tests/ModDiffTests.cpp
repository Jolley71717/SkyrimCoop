#include "Test.h"

#include "net/ModDiff.h"

#include <string>
#include <vector>

// Two players' mods compared (src/net/ModDiff.h).

namespace
{
	using ModDiff::Compare;
	using Names = std::vector<std::string>;

	Names Order(Names a_full, const Names& a_light = {})
	{
		return Protocol::ComparedLoadOrder(std::move(a_full), a_light);
	}
	std::string AsItIs(const std::string& a_name) { return a_name; }
}

TEST("mod diff: the same plugins differ in nothing, whatever their case, order or kind")
{
	const auto same = Compare(Order({ "Skyrim.esm", "A.esp", "B.esp" }, { "C.esl", "D.esp" }), Order({ "skyrim.ESM", "b.ESP", "a.esp", "d.esp" }, { "c.ESL" }));
	CHECK(same.Count() == 0u);
	CHECK(same.ours == 5u);  // the light plugins' mark is none
	CHECK(same.others == 5u);
}

TEST("mod diff: a plugin of one side only is that side's, full or light, in that side's order and spelling")
{
	const auto diff = Compare(Order({ "Skyrim.esm", "Mine.esp", "Shared.esp" }, { "MyLight.esl" }), Order({ "Skyrim.esm", "Shared.esp", "Theirs.esp" }, { "Zed.esl", "Also.esl" }));
	CHECK((diff.yours == Names{ "Mine.esp", "MyLight.esl" }));
	CHECK((diff.theirs == Names{ "Theirs.esp", "Zed.esl", "Also.esl" }));
	CHECK(diff.Count() == 5u);
}

TEST("mod diff: a name twice counts once, and an empty one not at all")
{
	const auto diff = Compare({ "A.esp", "a.ESP", "" }, { "B.esp", "B.esp" });
	CHECK((diff.yours == Names{ "A.esp" }));
	CHECK((diff.theirs == Names{ "B.esp" }));
	CHECK(diff.ours == 1u);
	CHECK(diff.others == 1u);
}

TEST("mod diff: the log names every plugin that differs, and the player by number")
{
	const auto diff = Compare({ "Skyrim.esm", "Mine.esp" }, { "Skyrim.esm", "T1.esp", "T2.esp" });
	const auto lines = ModDiff::LogLines(2, diff, AsItIs);
	REQUIRE(lines.size() == 3u);
	CHECK(lines[0] == "player 2 has 3 plugins, we have 2: 3 differ");
	CHECK(lines[1] == "plugins player 2 lacks (1): Mine.esp");
	CHECK(lines[2] == "plugins of player 2 we lack (2): T1.esp, T2.esp");
	CHECK((ModDiff::LogLines(3, Compare({ "A.esp" }, { "a.esp" }), AsItIs) == Names{ "player 3 has 1 plugins, we have 1: the same ones" }));
}
