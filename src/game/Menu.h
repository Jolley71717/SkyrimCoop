#pragma once

#include <string>
#include <string_view>

// The mod's menu (docs/MENU.md): F1 (iKeyMenu) opens it in the game or on the main menu, to host, invite, join a friend,
// join an address, leave, and change every setting. What it shows and does is MenuModel.h's; this is its place in the
// game: a menu of the game's own UI, its keys, mouse and controller, the drawing, and carrying out what was chosen.
//
// It does not pause the game: the others' games go on, so this one must too. While it is up the player's controls are
// held the way the game holds them on its own key-binding page (PlayerControls::ProcessEvent, +7AD900). Main thread only.
namespace Menu
{
	// Once the game's data is loaded.
	void Install();

	// Once a tick.
	void Frame();

	[[nodiscard]] bool IsOpen();

	// Opened on the page that asks the others for hours (Rest.cpp). False while it cannot come up: another menu, a load.
	bool OpenRest();

	// For the developer channel's `menu`: "open", "close", "press <key> [...]", or nothing for what it shows: one line,
	// key=value, never a name, a password or an address.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
