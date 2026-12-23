#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

// How fast one source (ServerTransport::Source: an address, or a Steam account) may try passwords. The first FREE wrong ones
// cost nothing. From then on its answers are looked at one at a time, with a wait after each wrong one, twice as long each time
// up to MOST waits. A friend from the same address (a house, a tunnel) waits their turn, in the order the answers came, and the
// right one gets in, while there is room: only Server::Options::MAX_WAITING_ANSWERS answers wait from one source, and one more is
// refused. So who goes on guessing can keep those places full, and everyone else at that address out, for as long as they go on.
// Nothing a hello by address says would tell the friend from the guesser. Over Steam each account is a source of its own.
// No wrong one for FORGET, and it starts again.
// In memory only, on the server's thread only. Kept free of the server so it can be tested (tests/JoinProofTests.cpp).
class GuessPace
{
public:
	using Clock = std::chrono::steady_clock;

	static constexpr int                  FREE = 5;
	static constexpr int                  MOST = 5;  // of the first wait
	static constexpr std::chrono::minutes FORGET{ 10 };
	static constexpr std::size_t          MAX_SOURCES = 1024;  // the one whose last wrong one is the oldest is forgotten

	explicit GuessPace(Clock::duration a_wait) :
		wait(a_wait)
	{}

	// Whether an answer from a_source may be looked at now.
	[[nodiscard]] bool MayLook(std::uint64_t a_source, Clock::time_point a_now) const
	{
		const auto it = sources.find(a_source);
		return it == sources.end() || a_now >= it->second.next;
	}

	// It was wrong. True the first time its answers have to wait.
	bool Wrong(std::uint64_t a_source, Clock::time_point a_now)
	{
		if (!sources.contains(a_source) && sources.size() >= MAX_SOURCES) {
			sources.erase(std::ranges::min_element(sources, {}, [](const auto& a_entry) { return a_entry.second.last; }));
		}
		auto& source = sources[a_source];
		if (a_now - source.last >= FORGET) {
			source.wrong = 0;
		}
		source.last = a_now;
		source.wrong = (std::min)(source.wrong + 1, 1000);
		if (source.wrong < FREE) {
			return false;
		}
		source.next = a_now + wait * (std::min)(1 << (std::min)(source.wrong - FREE, 8), MOST);
		return source.wrong == FREE;
	}

	[[nodiscard]] std::size_t Size() const { return sources.size(); }

private:
	struct Source
	{
		int               wrong = 0;
		Clock::time_point last{};
		Clock::time_point next{};
	};

	Clock::duration                           wait;
	std::unordered_map<std::uint64_t, Source> sources;
};
