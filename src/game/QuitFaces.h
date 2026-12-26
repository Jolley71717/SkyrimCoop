#pragma once

// Quitting with a face just moved. Each face the engine updates goes on a list of its own (+43A4E0), which a job of the next frame
// empties (+6E6250). After the last frame nobody does: the list lets go only as the process ends (+178A140), when the game's data is
// gone. If a face's last reference is that one, freeing its model reads through a null pointer (+435DBE) and the quit ends as a crash.
namespace QuitFaces
{
	// Empties the list by the game's own function, while its data is there. On the main thread, at the quit, after our own bodies are
	// gone and before the game takes anything down.
	void LetGo();
}
