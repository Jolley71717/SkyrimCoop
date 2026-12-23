#pragma once

// Quitting with somebody under the crosshair. SKSE holds a reference to whoever the crosshair is on, for its crosshair event
// (its hook on the game's crosshair update), and lets go of it only as the process ends, when the game's data is gone. If that was
// the last one, the game's destructor of an actor then reads through a null pointer (+1C2280) and the quit ends as a crash.
namespace QuitCrosshair
{
	// The game's own crosshair update, told that there is nobody: whoever listens to it lets go, SKSE too. On the main thread, at
	// the quit, before the game takes anything down.
	void LetGo();
}
