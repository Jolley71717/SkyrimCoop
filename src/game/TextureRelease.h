#pragma once

#include <string>
#include <string_view>

// Skyrim 1.7.104 loses the graphics memory of nearly every texture it lets go of, with or without this mod: hundreds
// of MB in a few trips to a far city (docs/TEXTURE-LEAK.md). Its texture destroy (+100F190, ID 77322) releases each object of a
// texture twice; the file loader (+101F230) hands out one reference, and 1.5.97's destroy (+D6EC70, ID 75527) releases
// once. This puts a destroy in its place that releases each once (TextureReleaseRules.h).
//
// The fix is DwemerEngineer's: "GOG and 1.7 Memory Leak Fix", https://github.com/DwemerEngineer/GOG-Leak-Fix, under the GNU
// General Public License, version 3, as this mod is. The replacement below follows its src/main.cpp; the checks around it
// (the version, the bytes, that plugin itself, the switch) are ours.
//
// Only in 1.7.104, only while the function is byte for byte the game's own, only without that plugin, and only with
// bFixTextureLeak (on unless the player turns it off). Anything else is left alone, and the log says why.
namespace TextureRelease
{
	// Once every plugin is loaded (SKSE's kPostLoad): what the others changed as they loaded is seen, and the game has not
	// made a texture yet, on its one thread. a_testedGame: this is 1.7.104.
	void Install(bool a_on, bool a_testedGame);

	// Later in the start (kDataLoaded): whether ours is still the one in place, said in the log if it is not.
	void LookAgain();

	// The developer channel's `textures [mark]`: whether it is in place, what it has done so far, and the graphics memory this
	// game uses (MB), now and against the last mark.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
