#pragma once

#include <chrono>
#include <map>
#include <set>
#include <string>
#include <string_view>

// What comes of a part of the tick, or a message, that fails (throws): GameThread guards each by itself, so the rest of the tick and
// of the messages goes on. A part of the session's own that goes on failing would leave a session half working for as long as it
// lasts, so then the session ends. A message left out is said once for its kind, and to the player once a session. The game is not in
// here (tests/TickTests.cpp).
namespace TickRules
{
	using Clock = std::chrono::steady_clock;

	inline constexpr int  MOST = 5;                            // failures in one run of them ...
	inline constexpr auto APART = std::chrono::seconds{ 1 };    // ... each this long after the one counted before: a part runs every frame
	inline constexpr auto LASTING = std::chrono::seconds{ 5 };  // ... over this long at the least: a hitch of a few frames is none
	inline constexpr auto QUIET = std::chrono::seconds{ 30 };   // a run is over once this long passed with no failure

	enum class Do : std::uint8_t
	{
		kNothing,
		kSay,  // the first of a run: said once, not each frame
		kEnd,  // it goes on failing: the session ends
	};

	class Failures
	{
	public:
		// a_session: a part of the session's own tick. One that runs without a session too is said and ends none: it would fail on after it.
		[[nodiscard]] Do Failed(std::string_view a_part, Clock::time_point a_now, bool a_session)
		{
			auto it = runs.find(a_part);
			if (it != runs.end() && a_now - it->second.last >= QUIET) {
				runs.erase(it);
				it = runs.end();
			}
			if (it == runs.end()) {
				runs.emplace(std::string{ a_part }, Run{ .since = a_now, .counted = a_now, .last = a_now, .count = 1 });
				return Do::kSay;
			}
			auto& run = it->second;
			run.last = a_now;
			if (a_now - run.counted >= APART) {
				run.counted = a_now;
				++run.count;
			}
			return a_session && run.count >= MOST && a_now - run.since >= LASTING ? Do::kEnd : Do::kNothing;
		}

		// Another session: counted and said afresh.
		void Forget() { runs.clear(); }

	private:
		struct Run
		{
			Clock::time_point since{};
			Clock::time_point counted{};
			Clock::time_point last{};
			int               count = 0;
		};

		std::map<std::string, Run, std::less<>> runs;
	};

	// The messages left out of a session.
	class Skipped
	{
	public:
		struct Say
		{
			bool log = false;     // the first of its kind
			bool player = false;  // the first of all
		};
		[[nodiscard]] Say Failed(std::uint32_t a_kind)
		{
			const bool first = kinds.empty();
			return { .log = kinds.insert(a_kind).second, .player = first };
		}
		void Forget() { kinds.clear(); }

	private:
		std::set<std::uint32_t> kinds;
	};
}
