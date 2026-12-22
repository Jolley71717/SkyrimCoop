#pragma once

#include <string>

// A death loads only a save of the character playing (src/game/SaveGuardRules.h says why and how it picks). The game's
// two reloads after a death are hooked where they call the load: the timed one's queued load in the player's update
// (+7600F0's call of +625850 at +76046C) and the Reload button of the box it shows (+7544B0's jump to +624DE0 at
// +7544C3). Each, before the game's load, makes the manager's last file this character's (its newest, when the last is
// another's), or, with none, goes to the main menu instead, as the box's Main Menu button does (Main's resetGame).
namespace SaveGuard
{
	// Once, at data loaded. False (and said) when the game's code is not as read: the game's reload as it is.
	bool Install();

	// The `saveguard` part of the dev replies: how many death loads were judged, kept, turned and refused.
	std::string Describe();
}
