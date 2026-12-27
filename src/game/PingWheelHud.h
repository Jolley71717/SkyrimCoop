#pragma once

#include "game/PingWheel.h"

namespace RE
{
	class IMenu;
}

// The ping wheel on the HUD (docs/DESIGN.md, "Pings and shared waypoints"): its four words round the crosshair, the chosen
// one lit. Drawn from the friend markers' hook of the HUD menu's advance, as the chat's lines are: no menu of the game's, so
// nothing pauses.
namespace PingWheelHud
{
	// Whether the HUD menu is hooked. Without it there is no wheel, and a hold of the key is "going here" at once.
	void               Install(bool a_hudHooked);
	[[nodiscard]] bool Ready();

	// Each frame while it is open, and once when it is not any more. Main thread.
	void Show(const PingWheel::Wheel& a_wheel);

	// From the HUD menu's advance.
	void OnHud(RE::IMenu& a_hud);
}
