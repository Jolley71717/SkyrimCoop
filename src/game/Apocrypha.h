#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// Miraak's end for more than one player, the game side (docs/DESIGN.md, "Miraak's end"; the rules, free of the game, are
// src/game/ApocryphaRules.h). One game's script leads him; what it does for its own player alone is made good here for ours.
// All of it on the main thread.
namespace Apocrypha
{
	// Once a tick, in a session or not: the count of his dragons (a game left alone, or a save made as one died, may have a wrong
	// one). a_session: also our player's souls, and their way home.
	void Frame(bool a_session);
	// The session ended.
	void Clear();
	// A load or a new game.
	void ForgetWorld();

	// Whether a stage of the session's word waits till our player has left Apocrypha.
	[[nodiscard]] bool WaitsTillLeft(std::string_view a_quest, std::uint16_t a_stage);

	// Our player is about to be moved to a friend: a Black Book's way home is put where they stand.
	void BeforeMove();

	// Developer channel `apocrypha`: there=, home= (where the way home leads), reader= (whether the Black Books' quest holds our player), and of his fight dead=, counted=, state=, fought=, paid=; homes=, sent= (ways home put outside the cell of markers, and our player sent out of it); frees= (whether the book on his summit gives the controls back; -1: not known).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
