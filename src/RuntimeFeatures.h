#pragma once

#include <array>
#include <string_view>

// The features turned off on one line of the game alone (docs/DESIGN.md, "Both game lines"). Every engine address the
// plugin uses names its Special Edition (1.5.97) id and its Anniversary Edition (1.6.317 and later) id, but for the features
// listed here: new ones, as work on 1.5.97 has ended, and those whose 1.5.97 code could not be matched with confidence. Such
// a feature asks Off() before it touches the engine. main.cpp logs the whole list at startup. No game code here, so the list
// is unit-tested, and tests/RuntimeIdTests.cpp checks that every reference with no SE id (RelocationID(0, ...)) is in a
// feature listed here and taken only after Off() was asked.
namespace RuntimeFeatures
{
	struct OffOnSe
	{
		std::string_view key;   // the name a source line with no SE id gives (its comment: "SE: off, <key>")
		std::string_view what;  // what the player goes without, for the log
	};

	// Every other engine reference has its 1.5.97 match (docs/DESIGN.md lists how each was matched), and keeps it.
	inline constexpr std::array<OffOnSe, 2> OFF_ON_SE{ {
		{ "quit-contacts", "forgetting the ragdolls that still wait for a contact listener as the game quits" },
		{ "physics-room", "more room for the physics when too many bodies lie in one heap" },
	} };

	[[nodiscard]] constexpr const OffOnSe* Find(std::string_view a_key)
	{
		for (const auto& feature : OFF_ON_SE) {
			if (feature.key == a_key) {
				return &feature;
			}
		}
		return nullptr;
	}

	// Whether a_key's feature is off in this game: on the Special Edition and listed.
	[[nodiscard]] constexpr bool Off(std::string_view a_key, bool a_specialEdition)
	{
		return a_specialEdition && Find(a_key) != nullptr;
	}
}
