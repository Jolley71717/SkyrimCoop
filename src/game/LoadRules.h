#pragma once

#include <string>
#include <string_view>
#include <utility>

// Whether a load took our player's world. SKSE says "about to load" before the game has looked at the save, and the game may
// still refuse it there with that world untouched (LoadCall.h): then nothing is undone, and nothing is done after it. No game
// here: tests/LoadTests.cpp.
namespace LoadRules
{
	enum class Ended
	{
		kLoaded,  // our player is in the save's world
		kKept,    // refused: the world, and all we know of it, is as it was
		kBroken,  // failed after the world was given up, or taken to be since the game's own word of it is not heard
	};

	class Watch
	{
	public:
		// SKSE's kPreLoadGame. a_heard: the game's giving up the world will be heard (Leaves). True: it won't be, so the
		// world is to be left now.
		[[nodiscard]] bool Asked(std::string_view a_name, bool a_died, bool a_heard)
		{
			name = a_name;
			died = a_died;
			loading = true;
			left = false;
			return !a_heard && Leaves();
		}

		// The world goes now. True once for each load.
		[[nodiscard]] bool Leaves() { return !std::exchange(left, true); }

		// Whether the world was let go for this load. A load that worked without it (nothing known does that) is one to say in the log.
		[[nodiscard]] bool Left() const { return left; }

		// SKSE's kPostLoadGame, with whether the load worked.
		[[nodiscard]] Ended End(bool a_worked)
		{
			loading = false;
			return a_worked ? Ended::kLoaded : left ? Ended::kBroken : Ended::kKept;
		}

		[[nodiscard]] bool               Loading() const { return loading; }
		[[nodiscard]] const std::string& Name() const { return name; }
		[[nodiscard]] bool               Died() const { return died; }

	private:
		std::string name;             // the save's
		bool        died = false;     // our player was dead: the game loads their last save by itself
		bool        loading = false;  // between SKSE's two messages
		bool        left = false;
	};
}
