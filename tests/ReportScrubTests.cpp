#include "Test.h"

#include "Redact.h"
#include "ReportBundle.h"
#include "ReportScrub.h"
#include "SourceTree.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The bug report (src/ReportBundle.h, common/ReportScrub.h). Every name, id and address here is made up:
// 76561190000000000 is below every account's id, and U:1:4294967290 is past the last account Steam has given out.

namespace
{
	using Known = ReportScrub::Known;

	bool IsAlias(std::string_view a_text)
	{
		return a_text.size() == 7 && a_text[0] == '~' && std::ranges::all_of(a_text.substr(1), [](char a_c) { return (a_c >= '0' && a_c <= '9') || (a_c >= 'a' && a_c <= 'f'); });
	}

	// a_got is a_want, where "~??????" in a_want stands for any alias.
	bool Matches(std::string_view a_got, std::string_view a_want)
	{
		constexpr std::string_view ANY = "~??????";
		std::size_t                g = 0;
		for (std::size_t w = 0; w < a_want.size();) {
			if (a_want.substr(w).starts_with(ANY)) {
				if (!IsAlias(a_got.substr(g, 7))) {
					return false;
				}
				g += 7;
				w += ANY.size();
				continue;
			}
			if (g >= a_got.size() || a_got[g] != a_want[w]) {
				return false;
			}
			++g;
			++w;
		}
		return g == a_got.size();
	}

	struct Case
	{
		std::string in;
		std::string out;
		int         line = 0;
	};

	struct Cases
	{
		Known             known;
		std::vector<Case> cases;
	};

	// tests/ReportScrubCases.txt, which dist/SkyrimCoop-report.ps1's self-test reads too.
	std::optional<Cases> LoadCases()
	{
		const auto root = SourceTree::Root();
		if (!root) {
			return std::nullopt;
		}
		const auto text = SourceTree::Read(*root / "tests" / "ReportScrubCases.txt");
		Cases      cases;
		std::optional<Case> pending;
		int                 number = 0;
		for (std::size_t start = 0; start < text.size();) {
			auto end = text.find('\n', start);
			if (end == std::string::npos) {
				end = text.size();
			}
			std::string_view line{ text.data() + start, end - start };
			start = end + 1;
			++number;
			if (line.ends_with('\r')) {
				line.remove_suffix(1);
			}
			for (const auto [prefix, paths] : { std::pair{ std::string_view{ "path: " }, true }, std::pair{ std::string_view{ "name: " }, false } }) {
				if (line.starts_with(prefix)) {
					const auto arrow = line.find(" => ");
					if (arrow != std::string_view::npos) {
						auto& to = paths ? cases.known.paths : cases.known.names;
						to.push_back({ std::string{ line.substr(prefix.size(), arrow - prefix.size()) }, std::string{ line.substr(arrow + 4) } });
					}
				}
			}
			if (line.starts_with("in: ")) {
				pending = Case{ std::string{ line.substr(4) }, {}, number };
			} else if (line.starts_with("out: ") && pending) {
				pending->out = std::string{ line.substr(5) };
				cases.cases.push_back(std::move(*pending));
				pending.reset();
			}
		}
		return cases;
	}

	// A folder of its own in the temp folder, removed at the end.
	struct TempFolder
	{
		std::filesystem::path path = Test::TempPath("skyrimcoop-report", "");
		TempFolder() { std::filesystem::create_directories(path); }
		~TempFolder()
		{
			std::error_code error;
			std::filesystem::remove_all(path, error);
		}
		void Put(const std::filesystem::path& a_name, std::string_view a_text) const
		{
			std::filesystem::create_directories((path / a_name).parent_path());
			std::ofstream out{ path / a_name, std::ios::binary | std::ios::trunc };
			out << a_text;
		}
		[[nodiscard]] std::vector<std::string> Names() const
		{
			std::vector<std::string> names;
			for (const auto& entry : std::filesystem::directory_iterator{ path }) {
				names.push_back(ReportBundle::Utf8(entry.path().filename()));
			}
			std::ranges::sort(names);
			return names;
		}
	};

	std::string ReadFile(const std::filesystem::path& a_path)
	{
		std::ifstream in{ a_path, std::ios::binary };
		return { std::istreambuf_iterator<char>{ in }, std::istreambuf_iterator<char>{} };
	}

	Known Players()
	{
		Known known;
		known.paths.push_back({ "C:\\Users\\Wanda", "%USERPROFILE%" });
		known.names.push_back({ "Bob", "<player A>" });
		known.names.push_back({ "Alice", "<you>" });
		return known;
	}
}

TEST("report scrub: every case in tests/ReportScrubCases.txt comes out as it says")
{
	const auto cases = LoadCases();
	REQUIRE(cases);
	REQUIRE(cases->cases.size() >= 25);
	REQUIRE(!cases->known.paths.empty());
	REQUIRE(!cases->known.names.empty());
	for (const auto& one : cases->cases) {
		const auto got = ReportScrub::Line(one.in, cases->known);
		if (!Matches(got, one.out)) {
			Test::Print("    line %d: %s\n      got:  %s\n      want: %s\n", one.line, one.in.c_str(), got.c_str(), one.out.c_str());
		}
		CHECK(Matches(got, one.out));
		// Scrubbing what is scrubbed changes nothing: a report made from a report's text says the same.
		CHECK(ReportScrub::Line(got, cases->known) == got);
	}
}

TEST("report scrub: a file's lines come out as each does alone, with their line breaks as they were")
{
	const auto cases = LoadCases();
	REQUIRE(cases);
	std::string crlf;
	std::string lf;
	for (const auto& one : cases->cases) {
		crlf += one.in + "\r\n";
		lf += one.in + "\n";
	}
	std::string want;
	for (const auto& one : cases->cases) {
		want += ReportScrub::Line(one.in, cases->known) + "\r\n";
	}
	CHECK(ReportScrub::Text(crlf, cases->known) == want);
	std::string wantLf = want;
	std::erase(wantLf, '\r');
	CHECK(ReportScrub::Text(lf, cases->known) == wantLf);
	CHECK(ReportScrub::Text("no break at the end, Bob", Players()) == "no break at the end, <player A>");
	CHECK(ReportScrub::Text("", Players()).empty());
	CHECK(ReportScrub::Text("\n\r\n", Players()) == "\n\r\n");
}

TEST("report scrub: one Steam account has one alias in every form it is written in, and another has another")
{
	// Account 4294967290: [U:1:4294967290], STEAM_0:0:2147483645, 0x01100001FFFFFFFA and 76561202255233018 are all it.
	const auto line = ReportScrub::Line("a 76561202255233018 b [U:1:4294967290] c STEAM_0:0:2147483645 d 0x01100001FFFFFFFA e", {});
	REQUIRE(line.size() == std::string_view{ "a ~000000 b [~000000] c ~000000 d ~000000 e" }.size());
	const auto alias = line.substr(2, 7);
	CHECK(IsAlias(alias));
	CHECK(line == std::format("a {0} b [{0}] c {0} d {0} e", alias));
	CHECK(alias == Redact::Alias(76561202255233018ull));
	// STEAM_0:1:n is the account after STEAM_0:0:n.
	const auto other = ReportScrub::Line("STEAM_0:1:2147483645", {});
	CHECK(IsAlias(other));
	CHECK(other == Redact::Alias(76561202255233019ull));
	CHECK(other != alias);
	// Past an account's 32 bits, or inside a word, it is not one.
	CHECK(ReportScrub::Line("U:1:99999999999 xU:1:5 STEAM_0:2:5", {}) == "U:1:99999999999 xU:1:5 STEAM_0:2:5");
}

TEST("report scrub: a known folder is found with either slash, doubled backslashes and in any case, and only as a whole folder")
{
	Known known;
	known.paths.push_back({ "C:\\Users\\Wanda\\", "%USERPROFILE%" });  // a last slash changes nothing
	known.paths.push_back({ "C:\\Users\\Wanda\\OneDrive\\Documents", "%DOCUMENTS%" });
	CHECK(ReportScrub::Line("C:\\Users\\Wanda\\OneDrive\\Documents\\My Games", known) == "%DOCUMENTS%\\My Games");  // the longest first
	CHECK(ReportScrub::Line("c:/users/wanda/onedrive/documents/My Games", known) == "%DOCUMENTS%/My Games");
	CHECK(ReportScrub::Line("C:\\\\Users\\\\Wanda\\\\AppData", known) == "%USERPROFILE%\\\\AppData");
	CHECK(ReportScrub::Line("\"C:\\Users\\Wanda\"", known) == "\"%USERPROFILE%\"");
	CHECK(ReportScrub::Line("C:\\Users\\Wanda", known) == "%USERPROFILE%");
	// Wanda-2 is another user, and so is Wanda.Old; "Wanda." ends a sentence.
	CHECK(ReportScrub::Line("C:\\Users\\Wanda-2\\x", known) == "C:\\Users\\<user>\\x");
	CHECK(ReportScrub::Line("C:\\Users\\Wanda.Old\\x", known) == "C:\\Users\\<user>\\x");
	CHECK(ReportScrub::Line("in C:\\Users\\Wanda.", known) == "in %USERPROFILE%.");
	// A drive letter inside a word is not the path's.
	CHECK(ReportScrub::Line("XC:\\Users\\Wanda\\x", known) == "XC:\\Users\\<user>\\x");
}

TEST("report scrub: a name goes as a whole word, and names that are no one's never go")
{
	CHECK(ReportScrub::Line("Bob, bob and BOB but not Bobcat or ABob", Players()) == "<player A>, <player A> and <player A> but not Bobcat or ABob");
	// A short name only as it is written.
	Known known;
	known.names.push_back({ "Jo", "<player B>" });
	CHECK(ReportScrub::Line("Jo joined; jo, JO and Joe stay", known) == "<player B> joined; jo, JO and Joe stay");
	// Names that start or end with something other than a letter.
	known.names.push_back({ "[TAG] Zed!", "<player C>" });
	CHECK(ReportScrub::Line("x[TAG] Zed!y", known) == "x<player C>y");

	CHECK(ReportScrub::IsNumberedPlayer("player 2"));
	CHECK(ReportScrub::IsNumberedPlayer("Player 12"));
	CHECK(!ReportScrub::IsNumberedPlayer("player"));
	CHECK(!ReportScrub::IsNumberedPlayer("player "));
	CHECK(!ReportScrub::IsNumberedPlayer("player 2a"));
	CHECK(!ReportScrub::IsNumberedPlayer("players 2"));
	CHECK(!ReportScrub::IsNumberedPlayer("Bob"));

	CHECK(ReportScrub::IsCommonUserName("Admin"));
	CHECK(ReportScrub::IsCommonUserName("steamuser"));
	CHECK(ReportScrub::IsCommonUserName("USER"));
	CHECK(!ReportScrub::IsCommonUserName("Wanda"));
	CHECK(!ReportScrub::IsCommonUserName("users2"));
}

TEST("report scrub: a very long line still loses its ids, addresses and names")
{
	const std::string padding(5000, 'x');
	const auto        line = ReportScrub::Line("Chat: " + padding + " Bob 76561190000000000 198.51.100.7", Players());
	CHECK(line.starts_with("Chat: xxx"));
	CHECK(line.find("<player A>") != std::string::npos);
	CHECK(line.find("7656") == std::string::npos);
	CHECK(line.ends_with("198.51.100.x"));
	// A long run of what could be an IPv6 address or an id does no harm either.
	const std::string colons(20000, ':');
	CHECK(ReportScrub::Line(colons, {}) == colons);
	const std::string digits(20000, '7');
	CHECK(ReportScrub::Line(digits, {}) == digits);
}

TEST("report bundle: the newest crash or hang report wants a bug report until one is written after it")
{
	using ReportBundle::NeedsReport;
	CHECK(!NeedsReport({}));
	CHECK(!NeedsReport({ "SkyrimCoop.log", "SkyrimCoop.1.log", "crash-2026-11-01-10-00-00.log" }));
	CHECK(NeedsReport({ "SkyrimCoop-crash-2026-11-02_10-00-00.txt" }));
	CHECK(NeedsReport({ "SkyrimCoop-hang-2026-11-02_10-00-00.txt" }));
	CHECK(NeedsReport({ "SkyrimCoop-report-2026-11-01_10-00-00.txt", "SkyrimCoop-crash-2026-11-02_10-00-00.txt" }));
	CHECK(!NeedsReport({ "SkyrimCoop-report-2026-11-02_10-00-00.txt", "SkyrimCoop-crash-2026-11-02_10-00-00.txt" }));  // a hang's, the same second
	CHECK(!NeedsReport({ "SkyrimCoop-report-2026-11-03_10-00-00.txt", "SkyrimCoop-crash-2026-11-02_10-00-00.txt", "SkyrimCoop-hang-2026-11-01_10-00-00.txt" }));
	CHECK(NeedsReport({ "SkyrimCoop-report-2026-11-03_10-00-00.txt", "SkyrimCoop-hang-2026-11-04_10-00-00.txt" }));
	// A dump, a half-written report or another name is none.
	CHECK(!NeedsReport({ "SkyrimCoop-hang-2026-11-02_10-00-00.dmp", "SkyrimCoop-crash-2026-11-02_10-00-00.txt.tmp", "SkyrimCoop-crash-latest.txt" }));
	// A half-written bug report is none either.
	CHECK(NeedsReport({ "SkyrimCoop-report-2026-11-03_10-00-00.txt.tmp", "SkyrimCoop-crash-2026-11-02_10-00-00.txt" }));

	CHECK(ReportBundle::Newest({ "SkyrimCoop-crash-2026-11-01_10-00-00.txt", "SkyrimCoop-crash-2026-11-02_09-00-00.txt", "SkyrimCoop-crash-2026-10-30_23-00-00.txt" },
			  CrashReport::FILE_PREFIX) == "SkyrimCoop-crash-2026-11-02_09-00-00.txt");
	CHECK(ReportBundle::IsCrashLoggerLog("crash-2026-11-02-10-00-00.log"));
	CHECK(ReportBundle::IsCrashLoggerLog("Crash-2026-11-02-10-00-00.LOG"));
	CHECK(!ReportBundle::IsCrashLoggerLog("crash-.log"));
	CHECK(!ReportBundle::IsCrashLoggerLog("SkyrimCoop.log"));
	CHECK(!ReportBundle::IsCrashLoggerLog("crash-2026-11-02-10-00-00.dmp"));
}

TEST("report bundle: a crash only a crash logger caught wants a bug report, and an old crash log does not")
{
	TempFolder folder;
	folder.Put("SkyrimCoop.log", "this launch\n");
	folder.Put("SkyrimCoop.1.log", "the launch that crashed\n");
	folder.Put("Crashlogs/crash-2026-11-28-10-00-00.log", "the crash\n");
	const auto now = std::filesystem::file_time_type::clock::now();
	const auto previous = now - std::chrono::hours{ 2 };
	std::filesystem::last_write_time(folder.path / "SkyrimCoop.log", now);
	std::filesystem::last_write_time(folder.path / "SkyrimCoop.1.log", previous);
	const auto logger = folder.path / "Crashlogs" / "crash-2026-11-28-10-00-00.log";
	std::filesystem::last_write_time(logger, previous + std::chrono::seconds{ 3 });
	CHECK(ReportBundle::NeedsReport(folder.path, "SkyrimCoop.log"));
	// A few seconds before the log's last line is the same crash too.
	std::filesystem::last_write_time(logger, previous - std::chrono::seconds{ 20 });
	CHECK(ReportBundle::NeedsReport(folder.path, "SkyrimCoop.log"));
	// A bug report written after it: done.
	folder.Put("SkyrimCoop-report-2026-11-28_10-05-00.txt", "report");
	std::filesystem::last_write_time(folder.path / "SkyrimCoop-report-2026-11-28_10-05-00.txt", previous + std::chrono::minutes{ 5 });
	CHECK(!ReportBundle::NeedsReport(folder.path, "SkyrimCoop.log"));
	std::filesystem::remove(folder.path / "SkyrimCoop-report-2026-11-28_10-05-00.txt");
	// A crash log from a launch long before the last one.
	std::filesystem::last_write_time(logger, previous - std::chrono::hours{ 30 });
	CHECK(!ReportBundle::NeedsReport(folder.path, "SkyrimCoop.log"));
	// No previous launch's log: nothing to tie it to.
	std::filesystem::last_write_time(logger, now);
	std::filesystem::remove(folder.path / "SkyrimCoop.1.log");
	CHECK(!ReportBundle::NeedsReport(folder.path, "SkyrimCoop.log"));
	// The mod's own crash report needs no crash logger.
	folder.Put("SkyrimCoop-crash-2026-11-28_09-59-59.txt", "crash\n");
	CHECK(ReportBundle::NeedsReport(folder.path, "SkyrimCoop.log"));
	CHECK(!ReportBundle::NeedsReport(folder.path / "missing", "SkyrimCoop.log"));
}

TEST("report bundle: it takes both logs, the newest crash and hang reports and a crash logger's newest log, and never a dump")
{
	TempFolder folder;
	folder.Put("SkyrimCoop.log", "now\n");
	folder.Put("SkyrimCoop.1.log", "before\n");
	folder.Put("SkyrimCoop.2.log", "long ago\n");
	folder.Put("SkyrimCoop-crash-2026-11-01_10-00-00.txt", "old crash\n");
	folder.Put("SkyrimCoop-crash-2026-11-02_10-00-00.txt", "crash\n");
	folder.Put("SkyrimCoop-crash-2026-11-02_10-00-00.dmp", "MDMP");
	folder.Put("SkyrimCoop-hang-2026-11-03_10-00-00.txt", "hang\n");
	folder.Put("SkyrimCoop-hang-2026-11-03_10-00-00.dmp", "MDMP");
	folder.Put("SkyrimCoop-hang-2026-11-04_10-00-00.txt.tmp", "half a hang\n");
	folder.Put("crash-2026-11-01-10-00-00.log", "older logger\n");
	folder.Put("Crashlogs/crash-2026-11-02-10-00-00.log", "logger\n");
	folder.Put("Crashlogs/deeper/crash-2026-11-09-10-00-00.log", "two folders down\n");
	folder.Put("skse64.log", "SKSE runtime: initialize\n");
	folder.Put("Plugins/plugins.txt", "*Skyrim.esm\n");
	const auto now = std::filesystem::file_time_type::clock::now();
	std::filesystem::last_write_time(folder.path / "crash-2026-11-01-10-00-00.log", now - std::chrono::hours{ 24 });
	std::filesystem::last_write_time(folder.path / "Crashlogs" / "crash-2026-11-02-10-00-00.log", now - std::chrono::hours{ 1 });

	const auto parts = ReportBundle::Pick(folder.path, "SkyrimCoop.log", folder.path / "Plugins" / "plugins.txt");
	REQUIRE(parts.size() == 7);
	using ReportBundle::Kind;
	CHECK(parts[0].kind == Kind::kLog);
	CHECK(parts[0].shown == "SkyrimCoop.log");
	CHECK(parts[1].kind == Kind::kPreviousLog);
	CHECK(parts[1].shown == "SkyrimCoop.1.log");
	CHECK(parts[2].kind == Kind::kCrashReport);
	CHECK(parts[2].shown == "SkyrimCoop-crash-2026-11-02_10-00-00.txt");
	CHECK(parts[3].kind == Kind::kHangReport);
	CHECK(parts[3].shown == "SkyrimCoop-hang-2026-11-03_10-00-00.txt");
	CHECK(parts[4].kind == Kind::kCrashLogger);
	CHECK(parts[4].shown == "Crashlogs/crash-2026-11-02-10-00-00.log");
	CHECK(parts[5].kind == Kind::kSkseLog);
	CHECK(parts[5].shown == "skse64.log");
	CHECK(parts[6].kind == Kind::kLoadOrder);
	CHECK(parts[6].shown == "plugins.txt");  // the file's name only, never its folder
	CHECK(ReportBundle::Pick(folder.path, "SkyrimCoop.log", folder.path / "missing.txt").size() == 6);
	for (const auto& part : parts) {
		CHECK(!part.path.extension().string().ends_with("dmp"));
	}

	// With nothing there but the log, the log.
	TempFolder bare;
	bare.Put("SkyrimCoop.log", "now\n");
	const auto alone = ReportBundle::Pick(bare.path, "SkyrimCoop.log");
	REQUIRE(alone.size() == 1);
	CHECK(alone[0].kind == Kind::kLog);
	TempFolder empty;
	CHECK(ReportBundle::Pick(empty.path, "SkyrimCoop.log").empty());
	CHECK(ReportBundle::Pick(empty.path / "missing", "SkyrimCoop.log").empty());
}

TEST("report bundle: a file too long keeps its start and its end, cut at lines, and says how much is left out")
{
	using ReportBundle::PART_MAX;
	CHECK(ReportBundle::Joined("short\n", "", 6) == "short\n");
	const std::uintmax_t size = PART_MAX + 4096;
	const auto           joined = ReportBundle::Joined("first\nsecond\nhalf a li", "ne\nlast but one\nlast\n", size);
	constexpr std::string_view head = "first\nsecond\n";
	constexpr std::string_view tail = "last but one\nlast\n";
	const auto                 left = (size - head.size() - tail.size() + 1023) / 1024;
	CHECK(joined == std::format("first\nsecond\n[... {} KB of this file left out here: the report keeps a long file's start and end ...]\nlast but one\nlast\n", left));

	TempFolder folder;
	std::string longText;
	for (int i = 0; longText.size() <= PART_MAX + 100000; ++i) {
		longText += std::format("line {} Bob was here\n", i);
	}
	folder.Put("SkyrimCoop.log", longText);
	const auto read = ReportBundle::Read(folder.path / "SkyrimCoop.log");
	REQUIRE(read);
	CHECK(read->size() < PART_MAX + 200);
	CHECK(read->starts_with("line 0 Bob was here\n"));
	CHECK(read->ends_with(longText.substr(longText.rfind("line "))));
	CHECK(read->find("KB of this file left out here") != std::string::npos);
	CHECK(!ReportBundle::Read(folder.path / "missing.log"));
}

TEST("report bundle: the report is one scrubbed text file, written whole, and only the newest three are kept")
{
	TempFolder folder;
	folder.Put("SkyrimCoop.log", "SkyrimCoop 0.4.0\r\n[info] Bob joined as player 2 from 198.51.100.7\r\n[info] Log: C:\\Users\\Wanda\\Documents\\My Games\\Skyrim Special Edition\\SKSE\\SkyrimCoop.log\r\n");
	folder.Put("SkyrimCoop-hang-2026-11-28_10-00-00.txt", "Hang: the game froze; Steam: Alice (76561190000000000)\n");
	folder.Put("SkyrimCoop-hang-2026-11-28_10-00-00.dmp", "MDMP Bob");
	for (const auto* old : { "2026-11-01_10-00-00", "2026-11-02_10-00-00", "2026-11-03_10-00-00", "2026-11-04_10-00-00" }) {
		folder.Put(std::format("SkyrimCoop-report-{}.txt", old), "old");
	}
	folder.Put("SkyrimCoop-report-2026-11-05_10-00-00.txt.tmp", "half");

	const ReportBundle::Facts facts{ "0.4.0", "2026-11-29 10:15:00", "asked for in the menu", "1.7.104, SKSE 2.3.1" };
	const auto                written = ReportBundle::Write(folder.path, "SkyrimCoop.log", "2026-11-29_10-15-00", facts, Players());
	REQUIRE(written.error.empty());
	CHECK(written.path == folder.path / "SkyrimCoop-report-2026-11-29_10-15-00.txt");

	const auto text = ReadFile(written.path);
	CHECK(text.starts_with("SkyrimCoop 0.4.0 bug report, 2026-11-29 10:15:00 (asked for in the menu)\nSkyrim Special Edition 1.7.104, SKSE 2.3.1\n"));
	CHECK(text.find("https://github.com/Jolley71717/SkyrimCoop/issues/new?template=bug_report.yml") != std::string::npos);
	CHECK(text.find("  this launch's plugin log: SkyrimCoop.log (") != std::string::npos);
	CHECK(text.find("  the previous launch's plugin log: none\n") != std::string::npos);
	CHECK(text.find("  the mod's newest crash report: none\n") != std::string::npos);
	CHECK(text.find("  the mod's newest hang report: SkyrimCoop-hang-2026-11-28_10-00-00.txt (") != std::string::npos);
	CHECK(text.find("===== SkyrimCoop.log: this launch's plugin log =====\n") != std::string::npos);
	CHECK(text.find("[info] <player A> joined as player 2 from 198.51.100.x\r\n") != std::string::npos);
	CHECK(text.find("[info] Log: %USERPROFILE%\\Documents\\My Games\\Skyrim Special Edition\\SKSE\\SkyrimCoop.log\r\n") != std::string::npos);
	CHECK(text.find("Steam: <you> (~") != std::string::npos);
	CHECK(text.find("===== end of SkyrimCoop-hang-2026-11-28_10-00-00.txt =====\n") != std::string::npos);
	// Nothing it was told to take out, and never the dump.
	for (const auto* gone : { "Bob", "Alice", "Wanda", "7656", "198.51.100.7", "MDMP" }) {
		CHECK(text.find(gone) == std::string::npos);
	}

	const auto names = folder.Names();
	CHECK(std::ranges::count_if(names, [](const std::string& a_name) { return a_name.starts_with("SkyrimCoop-report-"); }) == 3);
	CHECK(std::ranges::find(names, "SkyrimCoop-report-2026-11-29_10-15-00.txt") != names.end());
	CHECK(std::ranges::find(names, "SkyrimCoop-report-2026-11-04_10-00-00.txt") != names.end());
	CHECK(std::ranges::find(names, "SkyrimCoop-report-2026-11-03_10-00-00.txt") != names.end());
	CHECK(std::ranges::find(names, "SkyrimCoop-report-2026-11-05_10-00-00.txt.tmp") == names.end());
	CHECK(std::ranges::find(names, "SkyrimCoop-hang-2026-11-28_10-00-00.dmp") != names.end());  // the dump stays where it was

	// Now no crash or hang wants another.
	CHECK(!ReportBundle::NeedsReport(names));

	// A folder that isn't there: an error, no throw.
	const auto failed = ReportBundle::Write(folder.path / "missing", "SkyrimCoop.log", "2026-11-29_10-15-01", facts, Players());
	CHECK(failed.path.empty());
	CHECK(!failed.error.empty());
}

// A crash logger writes what it likes, and the player's own Steam name may be in it. The mod knows that name from Steam
// alone: with Steam off, or before it answered, nothing would take it out of a file that is posted in public.
TEST("report bundle: a crash logger's log stays out while the player's own Steam name isn't known, and the report says so")
{
	TempFolder folder;
	folder.Put("SkyrimCoop.log", "[info] a line of ours\n");
	folder.Put("SkyrimCoop-hang-2026-11-28_10-00-00.txt", "Hang: the game froze\n");
	folder.Put("Crashlogs/crash-2026-11-28-10-00-00.log", "persona: Marigold\n");
	ReportBundle::Facts facts{ "0.4.0", "2026-11-29 10:15:00", "asked for in the menu", "1.7.104, SKSE 2.3.1" };
	CHECK(!facts.ownSteamName);  // not said is not known

	const auto without = ReportBundle::Write(folder.path, "SkyrimCoop.log", "2026-11-29_10-15-00", facts, Players());
	REQUIRE(without.error.empty());
	const auto text = ReadFile(without.path);
	CHECK(text.find("Marigold") == std::string::npos);
	CHECK(text.find("  a crash logger's newest crash log: Crashlogs/crash-2026-11-28-10-00-00.log is left out: it may hold your Steam name,") != std::string::npos);
	CHECK(text.find("===== Crashlogs/") == std::string::npos);
	CHECK(text.find("[info] a line of ours\n") != std::string::npos);  // the mod's own files are all in it
	CHECK(text.find("Hang: the game froze\n") != std::string::npos);

	// Text handed to it all the same (another caller) stays out too.
	const std::vector<ReportBundle::Gathered> gathered{ { .part = { ReportBundle::Kind::kCrashLogger, folder.path / "x.log", "x.log" }, .text = "persona: Marigold\n", .size = 18 } };
	CHECK(ReportBundle::Assemble(facts, gathered, Players()).find("Marigold") == std::string::npos);

	// The name known, the log is in, without it.
	facts.ownSteamName = true;
	auto known = Players();
	known.names.push_back({ "Marigold", std::string{ ReportScrub::YOU } });
	const auto with = ReportBundle::Write(folder.path, "SkyrimCoop.log", "2026-11-29_10-15-02", facts, known);
	REQUIRE(with.error.empty());
	const auto whole = ReadFile(with.path);
	CHECK(whole.find("persona: <you>\n") != std::string::npos);
	CHECK(whole.find("Marigold") == std::string::npos);
	CHECK(whole.find("is left out") == std::string::npos);

	// The plugin says it is known only as Steam itself has given the name.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::vector<std::string> said;
	for (const auto& [name, code] : SourceTree::Code(*root, "src")) {
		for (auto at = code.find("Name::kOwnSteam)"); at != std::string::npos; at = code.find("Name::kOwnSteam)", at + 1)) {
			said.push_back(name);
		}
	}
	CHECK(said == std::vector<std::string>{ "src/steam/Steam.cpp" });
	// Whether it is known is asked before the names are read: a name given in between would be in the log and not taken out.
	const auto writer = SourceTree::WithoutComments(SourceTree::Read(*root / "src/BugReport.cpp"));
	const auto asked = writer.find("const bool steamNameKnown = KnowsSteamName();");
	const auto names = writer.find("const auto known = Snapshot();");
	CHECK(asked != std::string::npos);
	CHECK(names != std::string::npos);
	CHECK(asked < names);
	CHECK(writer.find(".ownSteamName = steamNameKnown,") != std::string::npos);
	// The script for a game that won't start never knows it.
	const auto script = SourceTree::Read(*root / "dist" / "SkyrimCoop-report.ps1");
	CHECK(script.find("Kind = 'CrashLogger'; Path = $logger.File.FullName; Shown = $logger.Shown; LeftOut = $true }") != std::string::npos);
	CHECK(script.find("if ($part.PSObject.Properties['LeftOut']) { continue }") != std::string::npos);
}

TEST("report bundle: the release zip holds the report script, and the guide and the bug form point to the report")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto package = SourceTree::Read(*root / "tools" / "package.ps1");
	CHECK(package.find("Copy-Item (Join-Path $root 'dist\\SkyrimCoop-report.ps1') (Join-Path $stage 'SkyrimCoop')") != std::string::npos);
	const auto script = SourceTree::Read(*root / "dist" / "SkyrimCoop-report.ps1");
	REQUIRE(!script.empty());
	// Plain text a player can read (and Windows PowerShell 5.1 reads without a BOM): ASCII only.
	CHECK(std::ranges::all_of(script, [](char a_c) { return static_cast<unsigned char>(a_c) < 0x80; }));
	CHECK(script.find("Set-ExecutionPolicy") == std::string::npos);
	// package.ps1's leak scan refuses a zip with a file that holds "Users\" or "Users/" in any case (a build path).
	std::string lower = script;
	std::ranges::transform(lower, lower.begin(), [](char a_c) { return a_c >= 'A' && a_c <= 'Z' ? static_cast<char>(a_c - 'A' + 'a') : a_c; });
	CHECK(lower.find("users\\") == std::string::npos);
	CHECK(lower.find("users/") == std::string::npos);
	const auto guide = SourceTree::Read(*root / "dist" / "INSTALL.md");
	CHECK(guide.find("SkyrimCoop-report.ps1") != std::string::npos);
	CHECK(guide.find("Write a bug report") != std::string::npos);
	CHECK(guide.find("ExecutionPolicy") == std::string::npos);
	const auto form = SourceTree::Read(*root / ".github" / "ISSUE_TEMPLATE" / "bug_report.yml");
	CHECK(form.find("SkyrimCoop-report-") != std::string::npos);
	CHECK(form.find("SkyrimCoop-report.ps1") != std::string::npos);
}
