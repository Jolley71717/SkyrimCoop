#pragma once

// The clock ServerFuzz runs the server on: it stands still, and moves only when the input says so (Advance), so budgets,
// waits and timeouts are the input's alone and a finding repeats from its file. It takes the place of the standard steady
// clock by name in everything compiled after this file, which xmake.lua puts first in every source of that program: the
// server itself needs no change for it, and no other program sees it. The standard headers come first, whole, so none of
// them is read under the other name.

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <random>
#include <ranges>
#include <semaphore>
#include <set>
#include <shared_mutex>
#include <span>
#include <sstream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace std::chrono
{
	struct fuzz_clock
	{
		using duration = nanoseconds;
		using rep = duration::rep;
		using period = duration::period;
		using time_point = chrono::time_point<fuzz_clock>;
		static constexpr bool is_steady = true;

		static constexpr duration START = hours{ 1000 };
		inline static atomic<rep> reading{ START.count() };

		static time_point now() noexcept { return time_point{ duration{ reading.load() } }; }
	};
}

namespace FuzzClock
{
	inline void Reset() { std::chrono::fuzz_clock::reading = std::chrono::fuzz_clock::START.count(); }
	inline void Advance(std::chrono::nanoseconds a_by) { std::chrono::fuzz_clock::reading += a_by.count(); }
}

#define steady_clock fuzz_clock
