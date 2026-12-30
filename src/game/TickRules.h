#pragma once

#include <chrono>
#include <map>
#include <string>
#include <string_view>

// What comes of a part of the tick, or a kind of message, that fails (throws): GameThread::Part and Message guard each by
// itself, so the rest of the tick and of the messages goes on. Failing on, it would leave a session half working for as long as
// it lasts, so then the session ends. The game is not in here (tests/TickTests.cpp).
// Seen in a game at 44a69828 with throws put in for it: said once, the rest of the tick and the later messages went on, and the
// session ended: for a kind of message after five seconds of them, for a part as it failed on some seconds after its first. Our player
// could join again after it.
namespace TickRules
{
	using Clock = std::chrono::steady_clock;

	inline constexpr int  MOST = 5;                            // failures in one run of them ...
	inline constexpr auto LASTING = std::chrono::seconds{ 5 };  // ... over this long at the least: a hitch of a few frames is none
	inline constexpr auto QUIET = std::chrono::seconds{ 30 };   // a run is over once it worked again and this long passed with no failure

	enum class Do : std::uint8_t
	{
		kNothing,
		kSay,  // the first of a run: said once, not each frame
		kEnd,  // it goes on failing: the session ends
	};

	class Failures
	{
	public:
		// a_vital: what must not fail once (the welcome): nothing of the session is right after it.
		[[nodiscard]] Do Failed(std::string_view a_part, Clock::time_point a_now, bool a_vital = false)
		{
			auto it = runs.find(a_part);
			if (it != runs.end() && it->second.worked && a_now - it->second.last >= QUIET) {
				runs.erase(it);
				it = runs.end();
			}
			const bool first = it == runs.end();
			if (first) {
				it = runs.emplace(std::string{ a_part }, Run{ .since = a_now }).first;
			}
			auto& run = it->second;
			++run.count;
			run.last = a_now;
			run.worked = false;
			if (a_vital || (run.count >= MOST && a_now - run.since >= LASTING)) {
				return Do::kEnd;
			}
			return first ? Do::kSay : Do::kNothing;
		}

		// It ran to its end. Most parts never fail: nothing to look up then.
		void Worked(std::string_view a_part)
		{
			if (runs.empty()) {
				return;
			}
			if (const auto it = runs.find(a_part); it != runs.end()) {
				it->second.worked = true;
			}
		}

		[[nodiscard]] bool Any() const { return !runs.empty(); }

		// Another session: counted and said afresh.
		void Forget() { runs.clear(); }

	private:
		struct Run
		{
			Clock::time_point since{};
			Clock::time_point last{};
			int               count = 0;
			bool              worked = false;  // since the last failure
		};

		std::map<std::string, Run, std::less<>> runs;
	};
}
