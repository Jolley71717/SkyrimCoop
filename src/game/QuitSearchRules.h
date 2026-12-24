#pragma once

#include <chrono>
#include <cstdint>

// How the game's path searches are put on hold at the quit (QuitSearches.h): asked for once, then waited for in short steps, and
// never longer than the limit. A quit that hangs is worse than the crash this avoids, so the way out is always the quit as the game
// does it. The hold is not let go of again: nothing after it needs a path.
namespace QuitSearchRules
{
	using Duration = std::chrono::milliseconds;

	// The game waits the same way, without a limit, before every save.
	inline constexpr Duration LIMIT{ 1000 };

	enum class Outcome : std::uint8_t
	{
		kNoManager,  // the game has nothing that searches: nothing was asked for
		kHeld,       // no search runs, and none starts
		kLimit       // one still runs: the game quits as it would without this, only that no new one starts
	};

	struct Result
	{
		Outcome       outcome = Outcome::kNoManager;
		std::uint32_t steps = 0;
		Duration      waited{ 0 };
	};

	// a_engine: Ready(), Ask() (no new search), Step() (the game's own update of its searches), Held() (none runs), Waited() (since
	// it was made) and Rest() (a moment for the threads that search).
	template <class Engine>
	Result Hold(Engine& a_engine, Duration a_limit = LIMIT)
	{
		Result result;
		if (!a_engine.Ready()) {
			return result;
		}
		a_engine.Ask();
		while (true) {
			if (a_engine.Held()) {
				result.outcome = Outcome::kHeld;
				break;
			}
			if (a_engine.Waited() >= a_limit) {
				result.outcome = Outcome::kLimit;
				break;
			}
			a_engine.Step();
			++result.steps;
			if (!a_engine.Held()) {
				a_engine.Rest();
			}
		}
		result.waited = a_engine.Waited();
		return result;
	}
}
