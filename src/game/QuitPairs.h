#pragma once

// Quitting in the middle of a paired animation, a kill move or a mounting. The game's shutdown destroys each actor's graph manager
// while the actor still names it; the manager's end tells everybody in the pair that it is over (+54F110), they take a new reference
// to the manager that is being destroyed, and it is destroyed twice (+554286). Plain Skyrim does it too.
namespace QuitPairs
{
	// Ends every running pair by the game's own call, while everything is still there: a pair's end empties its list, and what the
	// shutdown takes down after it finds nobody left to tell. On the main thread, at the quit, before the game takes anything down.
	void End();
}
