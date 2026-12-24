#pragma once

#include <array>
#include <string_view>

// Written by tools/questscan.ps1 -Write from the game's own files; do not edit by hand, run it again. The functions of
// scripts that make the player another kind of being (they set the player's race) which a stage of a quest a session may
// share calls (tools/questscan.cs, CharacterCalls), each with those stages. Not run for a stage another player set: who
// becomes a vampire is the player who chose it (Keeps).
namespace KeepRules
{
	struct CharacterCall
	{
		std::string_view script;
		std::string_view function;
	};

	inline constexpr std::array<CharacterCall, 4> CHARACTER_CALLS{ {
		{ "DLC1VampireTurnScript", "ReceiveHarkonsGift" },  // DLC1VQ03Vampire 0, DLC1VQ06 0
		{ "DLC1VampireTurnScript", "ReceiveSeranasGift" },  // DLC1VQ04 110
		{ "PlayerVampireQuestScript", "VampireChange" },  // DLC1VQ03Vampire 0, DLC1VQ04 110, DLC1VQ06 0
		{ "PlayerVampireQuestScript", "VampireProgression" },  // DLC1VQ03Vampire 67
	} };
}
