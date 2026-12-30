#include "Test.h"

#include "RuntimeFeatures.h"
#include "SourceTree.h"

#include <cctype>
#include <format>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// One DLL for both lines of the game (docs/DESIGN.md, "Both game lines"): every engine address the plugin's own code
// names has its Special Edition (1.5.97) id beside its Anniversary Edition id. A reference with no SE id (a first
// argument of 0) is allowed only for a feature turned off on the Special Edition (src/RuntimeFeatures.h), and its line
// says which ("SE: off, <key>"). Every other reference's line names the SE address it was matched to ("SE +RVA"), as
// the rule asks. A single-runtime REL::ID or a fixed REL::Offset has no place in the plugin's code: it is one line's
// address only.

namespace
{
	struct Reference
	{
		std::string file;
		int         line = 0;
		std::string text;     // the whole source line
		std::string seArg;    // the first argument as written
	};

	// The code part of a line: before a // comment (a "//" inside a string literal does not occur on these lines).
	std::string_view CodeOf(std::string_view a_line)
	{
		const auto at = a_line.find("//");
		return at == std::string_view::npos ? a_line : a_line.substr(0, at);
	}

	std::vector<Reference> References(const std::filesystem::path& a_root)
	{
		static const std::regex call{ R"((?:RelocationID|RELOCATION_ID|VariantID)\s*\(\s*([^,\)]*)\s*,)" };
		std::vector<Reference>  found;
		std::error_code         error;
		for (const auto& entry : std::filesystem::recursive_directory_iterator{ a_root / "src", error }) {
			const auto ext = entry.path().extension();
			if (!entry.is_regular_file() || (ext != ".cpp" && ext != ".h")) {
				continue;
			}
			std::istringstream lines{ SourceTree::Read(entry.path()) };
			std::string        text;
			int                number = 0;
			while (std::getline(lines, text)) {
				++number;
				const std::string code{ CodeOf(text) };
				for (std::sregex_iterator it{ code.begin(), code.end(), call }, end; it != end; ++it) {
					found.push_back({ std::filesystem::relative(entry.path(), a_root).generic_string(), number, text, (*it)[1].str() });
				}
			}
		}
		return found;
	}

	bool IsZero(std::string_view a_arg)
	{
		while (!a_arg.empty() && std::isspace(static_cast<unsigned char>(a_arg.back()))) {
			a_arg.remove_suffix(1);
		}
		return a_arg == "0";
	}
}

TEST("runtime ids: every engine reference has its 1.5.97 id, or its feature is listed as off on the Special Edition")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);  // run the tests from the repository or its build folder
	const auto references = References(*root);
	CHECK(references.size() >= 30);  // the scan finds them (about 35 today)
	for (const auto& ref : references) {
		if (IsZero(ref.seArg)) {
			static const std::regex off{ R"(SE: off, ([A-Za-z0-9_-]+))" };
			std::smatch             m;
			const bool              named = std::regex_search(ref.text, m, off);
			if (!named || !RuntimeFeatures::Find(m[1].str())) {
				Test::Fail(ref.file.c_str(), ref.line, "an engine reference with no SE id (0) whose line names no feature of RuntimeFeatures::OFF_ON_SE (\"SE: off, <key>\")");
			}
			continue;
		}
		// The vtables CommonLib names (RE::VTABLE_*) carry both ids already; a literal pair names the SE address it was
		// matched to on the same line.
		if (ref.text.find("SE +") == std::string::npos) {
			Test::Fail(ref.file.c_str(), ref.line, "an engine reference whose line does not name its SE address (\"SE +RVA\")");
		}
	}
}

TEST("runtime features: a listed feature asks whether it is off, and returns, before it takes an address")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::set<std::string> asked;
	for (const auto& ref : References(*root)) {
		static const std::regex off{ R"(SE: off, ([A-Za-z0-9_-]+))" };
		std::smatch             m;
		if (!IsZero(ref.seArg) || !std::regex_search(ref.text, m, off)) {
			continue;
		}
		const auto         key = m[1].str();
		std::istringstream lines{ SourceTree::Read(*root / ref.file) };
		std::string        text;
		bool               asks = false;     // in the function the reference is in, so far
		bool               returns = false;  // ... and the way out after it
		for (int number = 1; number < ref.line && std::getline(lines, text); ++number) {
			const std::string code{ CodeOf(text) };
			if (code == "\t}" || code == "}") {
				asks = returns = false;  // a function's end
			}
			if (code.find("RuntimeFeatures::Off(\"" + key + "\"") != std::string::npos) {
				asks = true;
			}
			returns = returns || (asks && code.find("return") != std::string::npos);
		}
		if (!asks || !returns) {
			Test::Fail(ref.file.c_str(), ref.line, "an engine reference of a feature that is off on the Special Edition, with no RuntimeFeatures::Off(\"" + key + "\") and a return before it in its function");
		}
		asked.insert(key);
	}
	for (const auto& feature : RuntimeFeatures::OFF_ON_SE) {
		if (!asked.contains(std::string{ feature.key })) {
			Test::Fail(__FILE__, __LINE__, std::string{ feature.key } + " is on the list, and no reference is of it");
		}
	}
}

TEST("runtime ids: no single-runtime address in the plugin's code (REL::ID, REL::Offset)")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	static const std::regex single{ R"(REL::(ID|Offset)\s*[\(\{])" };
	for (const auto& [file, code] : SourceTree::Code(*root, "src")) {
		std::istringstream lines{ code };
		std::string        text;
		int                number = 0;
		while (std::getline(lines, text)) {
			++number;
			if (std::regex_search(text, single)) {
				Test::Fail(file.c_str(), number, "REL::ID or REL::Offset: one runtime's address only; use REL::RelocationID(se, ae)");
			}
		}
	}
}

TEST("runtime features: the off-on-SE list has unique keys, each saying what goes, and is off only on the Special Edition")
{
	for (std::size_t i = 0; i < RuntimeFeatures::OFF_ON_SE.size(); ++i) {
		const auto& feature = RuntimeFeatures::OFF_ON_SE[i];
		CHECK(!feature.key.empty());
		CHECK(!feature.what.empty());
		CHECK(RuntimeFeatures::Off(feature.key, true));
		CHECK(!RuntimeFeatures::Off(feature.key, false));
		for (std::size_t j = i + 1; j < RuntimeFeatures::OFF_ON_SE.size(); ++j) {
			CHECK(feature.key != RuntimeFeatures::OFF_ON_SE[j].key);
		}
	}
	CHECK(!RuntimeFeatures::Off("no-such-feature", true));
}
