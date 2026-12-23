#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// Work handed to the game's main thread by other threads (the developer channel's listener, a Papyrus callback): Post
// from any thread, Drain on the main thread once a tick (main.cpp's OnFrame). No game here, so it is unit-tested;
// MainThread.h is the one queue all code posts to.
//
// The idea of F4Multiplayer's src/MainThread.h (commit 1d29178b1), without its window hook: there the queue was
// drained by the hooked game window, here by the tick GameThread gives.
class MainQueue
{
public:
	void Post(std::function<void()> a_work)
	{
		std::scoped_lock lock{ mutex };
		work.push_back(std::move(a_work));
		if (work.size() > most) {
			most = work.size();
		}
	}

	// Runs everything posted before the call, in the order posted, and returns how many ran. Work posted while it
	// runs (by the work itself) waits for the next Drain: one tick never runs for ever.
	std::size_t Drain()
	{
		std::vector<std::function<void()>> now;
		{
			std::scoped_lock lock{ mutex };
			now.swap(work);
		}
		for (std::size_t i = 0; i < now.size(); ++i) {
			if (!now[i]) {
				continue;
			}
			try {
				now[i]();
			} catch (...) {
				// What was not run yet goes first next time: one piece that throws loses only itself.
				std::scoped_lock lock{ mutex };
				work.insert(work.begin(), std::make_move_iterator(now.begin() + static_cast<std::ptrdiff_t>(i) + 1), std::make_move_iterator(now.end()));
				throw;
			}
		}
		return now.size();
	}

	[[nodiscard]] std::size_t Waiting() const
	{
		std::scoped_lock lock{ mutex };
		return work.size();
	}

	// The most pieces of work ever waiting at once.
	[[nodiscard]] std::size_t Most() const
	{
		std::scoped_lock lock{ mutex };
		return most;
	}

private:
	mutable std::mutex                 mutex;
	std::vector<std::function<void()>> work;
	std::size_t                        most = 0;
};

// Calls made off the game's main thread (MainThread::Assert): every one counted, each place said once (its first).
class OffThreadTally
{
public:
	// Counts one; true when a_where was not seen before (the caller logs it).
	bool Note(std::string_view a_where)
	{
		std::scoped_lock lock{ mutex };
		++count;
		return seen.emplace(a_where).second;
	}

	[[nodiscard]] std::uint64_t Count() const
	{
		std::scoped_lock lock{ mutex };
		return count;
	}

private:
	mutable std::mutex              mutex;
	std::uint64_t                   count = 0;
	std::unordered_set<std::string> seen;
};
