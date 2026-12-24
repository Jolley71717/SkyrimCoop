#pragma once

#include <string>
#include <string_view>

// The developer channel's `texts`: any of the mod's texts as a message on the HUD, one after another, in any language it ships,
// without what they tell having happened. For pictures: does it fit, are its letters there. A player never gets here: the
// channel is off unless its keys are written into the ini by hand. Nothing is written to the ini or sent. Main thread only.
namespace TextShow
{
	// Once a tick.
	void Frame();

	// "say <what> [...]", "run <seconds> <what> [...]", "stop", or nothing for what is still to come (TextShowRules.h).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
