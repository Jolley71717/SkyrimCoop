#include "Test.h"

#include "SourceTree.h"

#include <filesystem>
#include <string>
#include <string_view>

// MSVC turns \u in an ordinary string into the code page of the PC that builds it (the test build has no /utf-8), and clang into
// UTF-8: such a letter is written as its UTF-8 bytes (\x), or in a wide or u8 string.

namespace
{
	// The line of the first ordinary string with \u or \U in it, 0 for none. Comments, characters and raw strings are passed over.
	std::size_t OrdinaryEscape(std::string_view a_code)
	{
		std::size_t line = 1;
		const auto  word = [](char a_c) { return (a_c >= '0' && a_c <= '9') || (a_c >= 'A' && a_c <= 'Z') || (a_c >= 'a' && a_c <= 'z') || a_c == '_'; };
		for (std::size_t i = 0; i < a_code.size(); ++i) {
			const auto rest = a_code.substr(i);
			std::size_t skip = 0;
			if (rest.starts_with("//")) {
				skip = (std::min)(rest.find('\n'), rest.size());
			} else if (rest.starts_with("/*")) {
				skip = (std::min)(rest.find("*/", 2), rest.size() - 2) + 2;
			} else if (rest[0] == '\'' && (i == 0 || !word(a_code[i - 1]))) {  // else the mark in 1'000
				skip = 1;
				while (skip < rest.size() && rest[skip] != '\'') {
					skip += rest[skip] == '\\' ? 2 : 1;
				}
				++skip;
			} else if (rest[0] == '"') {
				auto from = i;
				while (from != 0 && word(a_code[from - 1])) {
					--from;
				}
				const auto prefix = a_code.substr(from, i - from);
				if (prefix.ends_with('R')) {
					const auto end = ")" + std::string{ rest.substr(1, rest.find('(') - 1) } + "\"";
					skip = (std::min)(rest.find(end), rest.size() - end.size()) + end.size();
				} else {
					skip = 1;
					while (skip < rest.size() && rest[skip] != '"') {
						if (rest[skip] == '\\') {
							const char next = skip + 1 < rest.size() ? rest[skip + 1] : ' ';
							if ((next == 'u' || next == 'U') && prefix.empty()) {
								return line;
							}
							++skip;
						}
						++skip;
					}
					++skip;
				}
			}
			if (skip != 0) {
				const auto passed = rest.substr(0, skip);
				line += static_cast<std::size_t>(std::ranges::count(passed, '\n'));
				i += passed.size() - 1;
			} else if (rest[0] == '\n') {
				++line;
			}
		}
		return 0;
	}
}

TEST("source text: a letter by its number in an ordinary string is found, and nothing else is taken for one")
{
	CHECK(OrdinaryEscape("a;\nCHECK(x == \"caf\\u00E9\");") == 2u);
	CHECK(OrdinaryEscape("f(L\"\\u00E9\", \"\\U0001F600\")") == 1u);
	CHECK(OrdinaryEscape("f(L\"\\u00E9\", u8\"\\u00E9\", \"\\xC3\\xA9\")") == 0u);
	CHECK(OrdinaryEscape("f(\"C:\\\\users\")") == 0u);  // a backslash, then a u
	CHECK(OrdinaryEscape("// \"\\u00E9\"\n/* \"\\u00E9\" */ R\"x(\"\\u00E9\")x\"") == 0u);
	CHECK(OrdinaryEscape("auto n = 1'000; char q = '\"'; f(\"\\u00E9\")") == 1u);
}

TEST("source text: no ordinary string under src or tests has a letter by its number")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::size_t files = 0;
	for (const auto* folder : { "src", "tests" }) {
		for (const auto& entry : std::filesystem::recursive_directory_iterator{ *root / folder }) {
			const auto ext = entry.path().extension();
			if (!entry.is_regular_file() || (ext != ".cpp" && ext != ".h")) {
				continue;
			}
			++files;
			if (const auto line = OrdinaryEscape(SourceTree::Read(entry.path())); line != 0) {
				Test::Fail(entry.path().filename().string().c_str(), static_cast<int>(line), "write the letter as its UTF-8 bytes: MSVC reads \\u in the PC's own code page");
			}
		}
	}
	CHECK(files > 100u);
}
