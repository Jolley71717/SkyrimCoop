#pragma once

#include <string>

// What the menu of a grindstone, a workbench for armor or an arcane enchanter shows, for the lanes that work such a table with the
// pad (docs/TESTING.md, the dev command `table`). It only reads: nothing of the mod depends on it. On the main thread.
namespace CraftTables
{
	// The game's own state of the open crafting menu (docs/TESTING.md says each word).
	[[nodiscard]] std::string Describe();
}
