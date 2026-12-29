#pragma once

#include <string>

// The end of the Thieves Guild's story, the game's side: what a game that hears of its stages alone is left without is made here, once
// a second, from the quest's own data (GuildEndRules.h). In a session or not: an old save may have been left so. Main thread.
namespace GuildEnd
{
	void Install();

	void Frame();

	// Another world is loaded, or none.
	void ForgetWorld();

	// For the dev command `downed`.
	[[nodiscard]] std::string Describe();
}
