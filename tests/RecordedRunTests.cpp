// The server against a run recorded earlier (tests/RecordedRun.h): the same messages at the same times bring the same answers and the
// same log, byte for byte and in the same order. The recording holds one line for each turn the server did something in: its number, what
// was said, how much the server did and a sum of it all.
//
// A change that is to change nothing leaves the recording as it is. One that changes what the server does records anew, and the
// pull request says so: run the test, look at the turns it names, and copy recorded-run.txt from the folder it was run in over
// tests/recorded/session.txt. recorded-run-full.txt beside it has every message and line: written by the old build and the new one,
// the two differ in just what changed.
//
// What it does not reach: a budget whose messages count only in a state the run never brings about (some 20 of the 86: an answer to a
// call, a quest's choice, a rest ...). One changed there is seen by that message's own tests, if at all.
//
// The order in some of the server's books is the standard library's own, so the recording is Visual C++'s; elsewhere two runs are
// compared with each other.

#include "RecordedRun.h"

#include "SourceTree.h"
#include "Test.h"

#include <fstream>

namespace
{
	std::vector<std::string> Lines(std::string_view a_text)
	{
		std::vector<std::string> out;
		for (std::size_t at = 0; at < a_text.size();) {
			const auto end = std::min(a_text.find('\n', at), a_text.size());
			out.emplace_back(a_text.substr(at, end - at));
			at = end + 1;
		}
		return out;
	}

	struct Record
	{
		std::vector<std::string>       lines;
		std::vector<RecordedRun::Turn> turns;
	};

	Record Played()
	{
		Record out;
		int    number = 0;
		RecordedRun::Play([&](RecordedRun::Turn a_turn) {
			++number;
			if (!a_turn.events.empty()) {
				out.lines.push_back(std::format("{} {}: {} {:08x}", number, a_turn.name, a_turn.events.size(), a_turn.Sum() & 0xFFFFFFFF));
				out.turns.push_back(std::move(a_turn));
			}
		});
		return out;
	}

	void Write(const char* a_file, const Record& a_run, bool a_full)
	{
		std::ofstream out{ a_file, std::ios::binary };
		for (std::size_t i = 0; i < a_run.lines.size(); ++i) {
			out << a_run.lines[i] << '\n';
			if (a_full) {
				for (const auto& event : a_run.turns[i].events) {
					out << "\t" << RecordedRun::Said(event) << '\n';
				}
			}
		}
	}

	void Compare(const std::vector<std::string>& a_kept, const Record& a_run)
	{
		CHECK(a_kept.size() > 1000);
		Test::Checked();
		const auto same = std::ranges::mismatch(a_kept, a_run.lines);
		if (same.in1 == a_kept.end() && same.in2 == a_run.lines.end()) {
			return;
		}
		const auto  turn = static_cast<std::size_t>(same.in2 - a_run.lines.begin());
		std::string text = std::format("a turn is not what was recorded: {}, now: {}", same.in1 != a_kept.end() ? *same.in1 : "nothing", same.in2 != a_run.lines.end() ? *same.in2 : "nothing");
		if (turn < a_run.turns.size()) {
			const auto& events = a_run.turns[turn].events;
			for (std::size_t i = 0; i < std::min<std::size_t>(events.size(), 12); ++i) {
				text += "\n      " + RecordedRun::Said(events[i]);
			}
		}
		Write("recorded-run.txt", a_run, false);
		Write("recorded-run-full.txt", a_run, true);
		Test::Fail(__FILE__, __LINE__, text + "\n      (all of it: recorded-run-full.txt)");
	}
}

TEST("recorded run: the server says and logs what it did when the run was recorded")
{
	const auto run = Played();
#ifdef _MSC_VER
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto kept = *root / "tests" / "recorded" / "session.txt";
	Compare(std::filesystem::exists(kept) ? Lines(SourceTree::Read(kept)) : std::vector<std::string>{}, run);
#else
	Compare(Played().lines, run);
#endif
}
