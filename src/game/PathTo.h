#pragma once

#include <string>
#include <string_view>

// The developer channel's `pathto`: our own player walks to a reference or a point on the navmesh, moved by the engine
// as it moves an NPC (PathPlan.h says how and why; it decides, this does what it says in the game). For the rig's
// walk-ups, where walkto's straight line ends at a wall. Developer channel only (bDevChannel): the command is not there
// without it.
namespace PathTo
{
	// pathto ... (PathPlan::USAGE), on the main thread.
	std::string Command(std::string_view a_args);

	// Each tick on the main thread: steps the walk.
	void Frame();

	// A load or a new game is about to replace the world: the walk ends and the player is let go.
	void ForgetWorld(std::string_view a_why);

	// The game is about to write a save: the player is let go first (no save holds it AI-driven); driven again after.
	void BeforeSave();
}
