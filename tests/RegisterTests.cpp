#include "Test.h"

#include "LootSaveRecord.h"
#include "LootMarksRecord.h"
#include "LootWaitRecord.h"
#include "Protocol.h"
#include "SourceTree.h"
#include "game/PlaceRules.h"
#include "game/RollRules.h"

#include <map>
#include <regex>
#include <set>
#include <sstream>

// The register of message numbers and co-save records (docs/PROTOCOL-049.md) against the code: whoever takes a number or a tag looks
// there for a free one.

namespace
{
	constexpr int FIRST = 104;  // the register's first number: those below are older than it

	std::string Page()
	{
		const auto root = SourceTree::Root();
		return root ? SourceTree::Read(*root / "docs/PROTOCOL-049.md") : std::string{};
	}

	// The cells of each row of the table under a heading, its head left out.
	std::vector<std::vector<std::string>> Rows(const std::string& a_page, std::string_view a_heading)
	{
		std::vector<std::vector<std::string>> out;
		const auto                            from = a_page.find(a_heading);
		std::istringstream                    lines{ from == std::string::npos ? std::string{} : a_page.substr(from + a_heading.size()) };
		std::string                           line;
		int                                   heads = 0;
		while (std::getline(lines, line) && !line.starts_with("#")) {
			if (!line.starts_with("|")) {
				continue;
			}
			if (heads++ < 2) {
				continue;
			}
			std::vector<std::string> cells;
			std::istringstream       parts{ line.substr(1) };
			for (std::string cell; std::getline(parts, cell, '|');) {
				cells.push_back(cell);
			}
			out.push_back(std::move(cells));
		}
		return out;
	}

	// The numbers a text names: "104 to 109", "113, 114", "150".
	std::set<int> NumbersOf(const std::string& a_text)
	{
		static const std::regex one{ R"((\d+)(?: to (\d+))?)" };
		std::set<int>           out;
		for (std::sregex_iterator it{ a_text.begin(), a_text.end(), one }, end; it != end; ++it) {
			const int from = std::stoi((*it)[1].str());
			const int to = (*it)[2].matched ? std::stoi((*it)[2].str()) : from;
			for (int n = from; n <= to && n < 256; ++n) {
				out.insert(n);
			}
		}
		return out;
	}

	// Each message type's number, as common/Protocol.h has it.
	std::map<int, std::string> Types()
	{
		std::map<int, std::string> out;
		const auto                 root = SourceTree::Root();
		if (!root) {
			return out;
		}
		const auto              code = SourceTree::WithoutComments(SourceTree::Read(*root / "common/Protocol.h"));
		const auto              from = code.find("enum class MessageType");
		const auto              body = code.substr(from, code.find("};", from) - from);
		static const std::regex type{ R"(\b(k\w+)\s*=\s*(\d+))" };
		for (std::sregex_iterator it{ body.begin(), body.end(), type }, end; it != end; ++it) {
			out.emplace(std::stoi((*it)[2].str()), (*it)[1].str());
		}
		return out;
	}
}

TEST("register: every message number since protocol 49 has its row, with its type, and none that is taken is called free")
{
	const auto types = Types();
	REQUIRE(types.size() > 150);
	REQUIRE(types.at(static_cast<int>(Protocol::MessageType::kSideAsk)) == "kSideAsk");
	std::map<int, std::string> named;  // the register's
	std::set<int>              told;   // each number with a row, or kept for one
	for (const auto& row : Rows(Page(), "## Message types")) {
		REQUIRE(row.size() >= 3);
		const auto numbers = NumbersOf(row[0]);
		REQUIRE(!numbers.empty());
		static const std::regex  kept{ R"((\d+(?: to \d+)?(?: and \d+)?) kept)" };
		std::smatch              more;
		std::set<int>            spare = std::regex_search(row[2], more, kept) ? NumbersOf(more[1].str()) : std::set<int>{};
		const bool               open = row[1].find("free") != std::string::npos;
		for (const int n : numbers) {
			if (!told.insert(n).second) {
				Test::Fail(__FILE__, __LINE__, std::format("{} stands in two rows of the register", n));
			}
			const auto type = types.find(n);
			if (open != (type == types.end())) {
				Test::Fail(__FILE__, __LINE__, std::format("{} is {} in the register, and {} in Protocol.h", n, open ? "free" : "taken", type == types.end() ? "nothing" : type->second));
			} else if (!open && row[2].find("`" + type->second + "`") == std::string::npos) {
				Test::Fail(__FILE__, __LINE__, std::format("{} is {}, which its row does not name", n, type->second));
			}
		}
		for (const int n : spare) {
			if (!told.insert(n).second || types.contains(n)) {
				Test::Fail(__FILE__, __LINE__, std::format("{} is kept for a feature in the register, and taken", n));
			}
		}
	}
	for (int n = FIRST; n < 256; ++n) {
		if (!told.contains(n)) {
			Test::Fail(__FILE__, __LINE__, std::format("{} has no row in the register", n));
		}
	}
}

TEST("register: every record of the co-save has its row, with the version that is written")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	// A version that is not beside its tag.
	const std::map<std::string, std::uint32_t> elsewhere{ { "SKLO", LootSaveRecord::VERSION }, { "SKLT", LootWaitRecord::VERSION }, { "SKLL", LootWaitRecord::LIVES_VERSION }, { "SKLM", LootMarksRecord::VERSION }, { "SKLN", LootMarksRecord::VERSION }, { "SKHM", PlaceRules::HOMES_VERSION }, { "SKNS", PlaceRules::STOPS_VERSION },
		{ "SKRL", RollRules::PUT_BACK_VERSION }, { "SKGV", RollRules::GIFTS_VERSION } };
	std::map<std::string, std::pair<std::string, std::uint32_t>> records;  // tag -> its constant and version
	for (const auto& [file, code] : SourceTree::Code(*root, "src/game")) {
		static const std::regex tag{ R"((COSAVE_\w+)\s*=\s*0x([0-9A-Fa-f]{8})\s*;)" };
		for (std::sregex_iterator it{ code.begin(), code.end(), tag }, end; it != end; ++it) {
			const auto  value = std::stoul((*it)[2].str(), nullptr, 16);
			std::string name;
			for (int i = 0; i < 4; ++i) {
				name += static_cast<char>((value >> (8 * i)) & 0xFF);
			}
			const auto    constant = (*it)[1].str();
			std::uint32_t version = 0;
			std::smatch   found;
			if (std::regex_search(code, found, std::regex{ constant + R"(_VERSION\s*=\s*(\d+)\s*;)" })) {
				version = static_cast<std::uint32_t>(std::stoul(found[1].str()));
			} else if (const auto at = elsewhere.find(name); at != elsewhere.end()) {
				version = at->second;
			}
			const auto module = std::filesystem::path{ file }.stem().string();
			records.emplace(name, std::pair{ module + "::" + constant, version });
		}
	}
	REQUIRE(records.size() > 20);
	std::set<std::string> rows;
	for (const auto& row : Rows(Page(), "## Records of the co-save")) {
		REQUIRE(row.size() >= 4);
		static const std::regex quoted{ "`(SK\\w\\w)`" };
		std::smatch             tag;
		REQUIRE(std::regex_search(row[0], tag, quoted));
		const auto name = tag[1].str();
		CHECK(rows.insert(name).second);
		if (name == "SKCO") {
			continue;  // the whole block's mark
		}
		const auto record = records.find(name);
		if (record == records.end()) {
			Test::Fail(__FILE__, __LINE__, name + " is in the register and not in the code");
			continue;
		}
		const auto versions = NumbersOf(row[1].substr(0, row[1].find_first_of(",(")));
		if (versions != std::set<int>{ static_cast<int>(record->second.second) }) {
			Test::Fail(__FILE__, __LINE__, std::format("{} is written as version {}, which its row does not say", name, record->second.second));
		}
		if (row[2].find("`" + record->second.first + "`") == std::string::npos) {
			Test::Fail(__FILE__, __LINE__, std::format("{} is {}, which its row does not name", name, record->second.first));
		}
	}
	for (const auto& [name, record] : records) {
		if (!rows.contains(name)) {
			Test::Fail(__FILE__, __LINE__, std::format("{} ({}) has no row in the register", name, record.first));
		}
	}
}
