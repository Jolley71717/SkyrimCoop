#include "Test.h"
#include "SourceTree.h"

#include "TrampolineRoom.h"

#include <format>
#include <regex>
#include <string>
#include <string_view>

// The room for the hooks (src/TrampolineRoom.h): the table that adds them up is whole, and leaves enough.

namespace
{
	std::string Table()
	{
		const auto page = SourceTree::Read(*SourceTree::Root() / "docs/PROTOCOL-049.md");
		const auto from = page.find("## The trampoline");
		const auto to = page.find("Each is the most either version", from);
		return from == std::string::npos || to == std::string::npos ? std::string{} : page.substr(from, to - from);
	}
}

TEST("trampoline: what the hooks take leaves the room kept free, and the table adds up")
{
	const auto  table = Table();
	std::size_t sum = 0;
	std::size_t all = 0;
	int         rows = 0;
	// | Part | what | 33 + 34 = 67 |: the last number of the row is what the part takes
	const std::regex row{ R"(\| (\w+|\*\*All\*\*) \|[^|\n]*\|[^|\n]*?(\d+)(\*\*)? \|)" };
	for (std::sregex_iterator it{ table.begin(), table.end(), row }, end; it != end; ++it) {
		const auto bytes = static_cast<std::size_t>(std::stoul((*it)[2].str()));
		if ((*it)[1].str() == "**All**") {
			all = bytes;
		} else {
			sum += bytes;
			++rows;
		}
	}
	CHECK(rows >= 20);
	CHECK(sum == all);
	CHECK(all > 0 && all < TrampolineRoom::SIZE);
	CHECK(TrampolineRoom::Enough(TrampolineRoom::SIZE - all));
	CHECK(table.find(std::format("`src/TrampolineRoom.h`: {} bytes", TrampolineRoom::SIZE)) != std::string::npos);
	CHECK(TrampolineRoom::Enough(TrampolineRoom::RESERVE));
	CHECK(!TrampolineRoom::Enough(TrampolineRoom::RESERVE - 1));
}

TEST("trampoline: every part that puts a hook in code is in the table, with room for each of them")
{
	const auto  table = Table();
	std::size_t parts = 0;
	for (const auto& [name, code] : SourceTree::Code(*SourceTree::Root(), "src")) {
		const auto file = std::filesystem::path{ name }.stem().string();
		if (file == "CallHook" || file == "EntryHook") {
			continue;  // what the parts hook with
		}
		std::size_t hooks = 0;
		// Without what follows the name: some say the function's type there, some do not.
		for (const std::string_view way : { "write_call<", "write_branch<", "EntryHook::Hook", "CallHook::Entry", "CallHook::Write", "GetTrampoline().allocate" }) {
			for (auto at = code.find(way); at != std::string::npos; at = code.find(way, at + way.size())) {
				++hooks;
			}
		}
		if (hooks == 0) {
			continue;
		}
		++parts;
		// At least a jump for each written there; one in a loop, or an entry's start, takes more: that is the table's to say.
		const std::regex row{ "\\| " + file + " \\|[^|\n]*\\|[^|\n]*?(\\d+) \\|" };
		std::smatch      found;
		const bool       listed = std::regex_search(table, found, row);
		const auto       bytes = listed ? static_cast<std::size_t>(std::stoul(found[1].str())) : 0;
		if (bytes < hooks * 14) {
			CHECK(file == "a part with a row that has room for its hooks");
		}
	}
	CHECK(parts >= 20);
}

TEST("trampoline: made once with that size, and looked at when every hook is in")
{
	const auto main = SourceTree::Read(*SourceTree::Root() / "src/main.cpp");
	const auto made = main.find("SKSE::AllocTrampoline(TrampolineRoom::SIZE);");
	CHECK(made != std::string::npos);
	CHECK(main.find("AllocTrampoline(", made + 25) == std::string::npos);
	const auto last = main.find("GameThread::Install(OnFrame, OnQuit);");
	const auto looked = main.find("CheckHookRoom();", last == std::string::npos ? 0 : last);
	CHECK(last != std::string::npos);
	CHECK(looked != std::string::npos);
	CHECK(looked - last < 60);
}
