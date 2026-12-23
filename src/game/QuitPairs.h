#pragma once

// Quitting in the middle of a paired animation, a kill move above all. The game's shutdown destroys each actor's graph manager while
// the actor still names it; the manager's end tells both of the pair that it is over, they take a new reference to the manager that
// is being destroyed, and it is destroyed twice (+554286). Plain Skyrim does it too.
namespace QuitPairs
{
	// Whoever is in a running pair gives up the graph manager by the game's own call, while everything is still there. On the main
	// thread, at the quit, before the game takes anything down.
	void End();
}
