#pragma once

#include <string>

// Whether the engine saves now, and why not (src/game/SaveCheckRules.h): the dev command `cansave`. The console's save
// that the engine refuses only shows "You cannot save right now." and the console still ran: the rig asks this first.
namespace SaveCheck
{
	// On the main thread. "can=1 why=none", "can=0 why=<reasons>", or "error: ..." when not in the world.
	std::string Command();
}
