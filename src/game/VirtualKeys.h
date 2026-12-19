#pragma once

#include <string>
#include <string_view>

// The developer channel's scripted keyboard and mouse, for rig tests (KeysPlan.h holds what is held). Each time the game
// polls its keyboard and mouse devices, our keys, mouse buttons, wheel, mouse movement and typed characters are added to
// the game's input queue after the devices' own, so the game's control map and menus take them as a player's. It works
// with the window in front or not, and nothing goes through Windows' input: the keyboard and mouse of whoever sits at the
// PC are left alone. (F4Multiplayer's key, mouse and click commands do go through Windows; they are not carried.)
//
// While the game sees a gamepad it ignores mapped keys and the mouse, so the virtual pad (VirtualPad.h) is unplugged
// first: `pad unplug`. The reply says so when it isn't.
//
// Developer channel only (bDevChannel): without it nothing is hooked.
namespace VirtualKeys
{
	// Once the game's input devices are made (SKSE's kDataLoaded): hooks their polls (developer channel only).
	void Install();

	// keys ... (KeysPlan::USAGE), on the main thread.
	std::string Command(std::string_view a_args);
}
