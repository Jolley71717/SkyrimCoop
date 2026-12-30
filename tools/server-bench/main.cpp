// How long the session server takes for each kind of message and each timed step: the median, the 99th percentile and the worst, in
// nanoseconds. For a comparison before and after a change to the server, on the same PC with the same build; the numbers mean
// nothing by themselves. Built only when asked for, never packaged:
//
//   xmake build SkyrimCoopServerBench && build/windows/x64/releasedbg/SkyrimCoopServerBench [rounds]
//
// One server, its host's game and two friends, and nobody else: in each round every message there is (tests/ProtocolSamples.h) comes
// from the host and from a friend, and every sequence of tools/fuzz/Scenarios.h that needs no other server. The server's clock is the
// input's (tools/fuzz/FuzzClock.h), so its budgets, waits and rests are the same in every run; the time taken is the real one.
// common/Server.cpp says where (SERVER_PROBE); a span holds the few nanoseconds of the clock's two readings.

#include <chrono>

namespace
{
	using RealClock = std::chrono::high_resolution_clock;  // named before the server's clock takes the steady one's place
}

#include "../fuzz/FuzzClock.h"

#include "Test.h"

namespace
{
	std::map<std::string, std::vector<std::int64_t>, std::less<>> g_spans;  // the server's thread alone, until it has stopped
	std::atomic<bool>                                             g_counts{ false };

	struct Span
	{
		explicit Span(std::string_view a_name, int a_kind = 0) :
			name(a_name),
			kind(a_kind),
			from(RealClock::now())
		{}
		~Span()
		{
			const auto took = std::chrono::duration_cast<std::chrono::nanoseconds>(RealClock::now() - from).count();
			if (!g_counts) {
				return;
			}
			if (kind == 0) {
				auto it = g_spans.find(name);
				if (it == g_spans.end()) {
					it = g_spans.emplace(std::string{ name }, std::vector<std::int64_t>{}).first;
				}
				it->second.push_back(took);
			} else {
				g_spans[std::format("{} {:3}", name, kind)].push_back(took);
			}
		}
		std::string_view      name;
		int                   kind;
		RealClock::time_point from;
	};
}

#define SERVER_PROBE(...) const Span span{ __VA_ARGS__ }
#include "../fuzz/Scenarios.h"
#include "CountedServer.h"

int main(int a_argc, char** a_argv)
{
	const int               rounds = a_argc > 1 ? std::atoi(a_argv[1]) : 400;
	constexpr std::uint64_t HOST = 0x1122334455667788ull;
	Server::Options         options;
	options.hostIdentity = HOST;
	{
		Fixture f{ options };
		f.fake->SetLocal(1);
		for (PeerId peer = 1; peer <= 3; ++peer) {
			auto hello = Fixture::MakeHello(std::format("Player {}", peer), peer == 1 ? HOST : peer);
			hello.plugins = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp" }, { "L.esl" });
			if (!f.Join(peer, hello)) {
				std::fprintf(stderr, "player %u was not let in\n", peer);
				return 1;
			}
		}
		std::uint32_t turn = 100;
		const auto    say = [&](PeerId a_peer, const std::vector<std::uint8_t>& a_packet) {
			f.fake->Deliver(a_peer, a_packet);
			f.fake->Deliver(a_peer, Protocol::Encode(Protocol::Apart{ 0, false, ++turn }));  // or nothing after it would be heard
		};
		const auto settle = [&] {
			if (!f.fake->Settle()) {
				std::fprintf(stderr, "the server stopped\n");
				std::exit(1);
			}
			FuzzClock::Advance(std::chrono::seconds(10));  // the budgets fill again
			for (PeerId peer = 1; peer <= 3; ++peer) {
				(void)f.fake->Take(peer);
			}
		};
		for (int round = -20; round < rounds; ++round) {
			if (round == 0) {
				g_counts = true;  // the first rounds only fill the books and the caches
			}
			for (const PeerId peer : { 1u, 2u }) {
				for (const auto& sample : ProtocolSamples::Samples()) {
					const auto type = static_cast<Protocol::MessageType>(sample.packet[0]);
					if (type != Protocol::MessageType::kHostCommand) {  // it would send a player away
						say(peer, sample.packet);
					}
				}
				settle();
			}
			for (const auto& scenario : Scenarios::All()) {
				if (scenario.setup != 0 || scenario.name == "door keeper") {
					continue;
				}
				for (const auto& [peer, packet] : scenario.steps) {
					if (peer != 0) {
						say(static_cast<PeerId>(peer), packet);
					}
				}
				settle();
			}
			if (f.server.Players() != 3) {
				std::fprintf(stderr, "a player was lost in round %d\n", round);
				return 1;
			}
		}
	}
	std::printf("%-26s %9s %9s %9s %9s %11s\n", "span (ns)", "times", "median", "99%", "worst", "all (us)");
	std::int64_t messages = 0, steps = 0;
	for (auto& [name, took] : g_spans) {
		std::ranges::sort(took);
		const auto all = std::accumulate(took.begin(), took.end(), std::int64_t{ 0 });
		(name.starts_with("message") ? messages : steps) += name == "hello" ? 0 : all;
		std::printf("%-26s %9zu %9lld %9lld %9lld %11lld\n", name.c_str(), took.size(), static_cast<long long>(took[took.size() / 2]),
			static_cast<long long>(took[took.size() * 99 / 100]), static_cast<long long>(took.back()), static_cast<long long>(all / 1000));
	}
	std::printf("all messages %lld us, all steps %lld us, %d rounds\n", static_cast<long long>(messages / 1000), static_cast<long long>(steps / 1000), rounds);
	return 0;
}
