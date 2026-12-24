#pragma once

#include <span>
#include <string>
#include <string_view>

// The developer channel's `modlooks` with words after it, for tools/fastlane/racemenu.lane: what looks mods let a player do
// put on our own player, and what is drawn of them compared with a stand-in that should look the same. Nothing else calls
// it. What it puts on our player stays till a save is loaded.
namespace LooksTry
{
	// modlooks slider <name> <value> | overlay <place> <slot> <texture> <rgb> <alpha> | skin <slots> <texture or -> <rgb or ->
	//          | bone <node> <size> | dye <slots> <layer> <rgb> | head <amount> | swell <amount>
	//          | wear <plugin> | part <a head part's editor name> | compare | shapes | watch | watched
	[[nodiscard]] std::string Command(std::span<const std::string_view> a_words);
}
