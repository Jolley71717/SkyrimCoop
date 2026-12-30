// How long the session server takes for each kind of message and each timed step. For a comparison before and after a change to the
// server, on the same PC with the same build; the numbers mean nothing by themselves. Built only when asked for, never packaged:
//
//   xmake build SkyrimCoopServerBench && build/windows/x64/releasedbg/SkyrimCoopServerBench [rounds]
//
// Each round is the session of tests/RecordedRun.h from its start to its end, so all of them, before a change and after, are the same
// messages at the same times by the server's clock; the time taken is the real one. What is printed is the median of the rounds: what
// one round spends in a span (common/Server.cpp says where: SERVER_PROBE), all its times together. A span holds the few nanoseconds of
// the clock's two readings. The last line is the one to compare: run it before and after, in turns, some times each.

#include "Test.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace
{
	using RealClock = std::chrono::steady_clock;

	struct Spent
	{
		std::int64_t all = 0;
		std::int64_t times = 0;
	};
	std::map<std::pair<std::string_view, int>, Spent> g_spans;  // of this round; the server's thread alone, until it has stopped

	struct Span
	{
		explicit Span(std::string_view a_name, int a_kind = 0) :
			name(a_name),
			kind(a_kind),
			from(RealClock::now())
		{}
		~Span()
		{
			if (name == "start") {
				return;  // of the thread that starts the server, which runs by then
			}
			const auto took = std::chrono::duration_cast<std::chrono::nanoseconds>(RealClock::now() - from).count();
			auto&      spent = g_spans[{ name, kind }];
			spent.all += took;
			++spent.times;
		}
		std::string_view      name;  // a literal
		int                   kind;
		RealClock::time_point from;
	};
}

#define SERVER_PROBE(...) const Span span{ __VA_ARGS__ }
#include "CountedServer.h"
#include "RecordedRun.h"

int main(int a_argc, char** a_argv)
{
	const int     rounds = a_argc > 1 ? std::max(1, std::atoi(a_argv[1])) : 200;
	constexpr int WARM = 5;    // the first rounds only fill the caches
	constexpr int BURST = 50;  // of each message past its budget: enough to be there, and not most of the time taken
	struct Row
	{
		std::vector<std::int64_t> all;  // of each round
		std::int64_t              times = 0;
	};
	std::map<std::string, Row> rows;
	std::vector<std::int64_t>  messages, steps, both;
	for (int round = -WARM; round < rounds; ++round) {
		g_spans.clear();
		RecordedRun::Play(nullptr, BURST);
		if (round < 0) {
			continue;
		}
		std::int64_t message = 0, step = 0;
		for (const auto& [name, spent] : g_spans) {
			auto& row = rows[name.second == 0 ? std::string{ name.first } : std::format("{} {:3}", name.first, name.second)];
			row.all.push_back(spent.all);
			row.times = spent.times;
			(name.first == "message" ? message : step) += name.first == "hello" ? 0 : spent.all;
		}
		messages.push_back(message);
		steps.push_back(step);
		both.push_back(message + step);
	}
	const auto median = [](std::vector<std::int64_t>& a_all) {
		std::ranges::sort(a_all);
		return a_all[a_all.size() / 2];
	};
	std::printf("%-26s %9s %12s %12s\n", "span", "times", "round (us)", "each (ns)");
	for (auto& [name, row] : rows) {
		const auto all = median(row.all);
		std::printf("%-26s %9lld %12.1f %12lld\n", name.c_str(), static_cast<long long>(row.times), static_cast<double>(all) / 1000, static_cast<long long>(all / std::max<std::int64_t>(row.times, 1)));
	}
	std::printf("a round: messages %.1f us, steps %.1f us, both %.1f us (the median of %d)\n", static_cast<double>(median(messages)) / 1000, static_cast<double>(median(steps)) / 1000, static_cast<double>(median(both)) / 1000, rounds);
	return 0;
}
