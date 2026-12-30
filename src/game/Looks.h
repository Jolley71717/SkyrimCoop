#pragma once

#include "game/LookRules.h"

// A watcher's pace with the game asked whether our player plays (LookRules::Pace). Main thread.
namespace Looks
{
	class Watcher
	{
	public:
		explicit Watcher(LookRules::Clock::duration a_every) :
			pace(a_every) {}

		// Once a frame: whether to look now. Never on a loading screen, at the main menu or while a menu stops the game.
		[[nodiscard]] bool Due();
		[[nodiscard]] LookRules::Clock::time_point Played() const { return pace.Played(); }
		void Soon() { pace.Soon(); }

	private:
		LookRules::Pace pace;
	};

	// Whether we host or were let into a session. Asked at a look, not each frame.
	[[nodiscard]] bool InSession();
}
