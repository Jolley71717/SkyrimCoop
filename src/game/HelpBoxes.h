#pragma once

#include <string>
#include <string_view>

// The game's tutorial and help boxes, for the rig only (developer channel on). A tutorial box (the first conjuration
// cast, the first lock, ...) is modal: it holds the player's input until a button closes it, and a rig step that teaches
// a spell or gives an item could leave one up that nothing on the rig would close. So:
//   - while the developer channel is on, the game's bShowTutorials (Skyrim.ini [Interface]) reads 0 in memory, and the
//     game opens no tutorial box (the plugin writes no ini file);
//   - the developer channel's `boxes [close]` says which boxes are up and closes a tutorial box the way the game does.
// Which menus are closed, and the reply, are HelpBoxRules.h's. Main thread.
namespace HelpBoxes
{
	// Once a tick: bShowTutorials off while the developer channel is on, back as it was when it is not.
	void Frame();

	// For the developer channel's `boxes`: nothing for what is up, "close" to close what may be closed. One line,
	// key=value (HelpBoxRules::Reply).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
