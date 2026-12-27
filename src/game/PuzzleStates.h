#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// How puzzles stand, in a session and in the world's record (docs/DESIGN.md, "Puzzles"): the states and plain values of the
// scripts of a pillar, of the lever that counts it, of the controller behind a gate. After our player's use, once those scripts
// are at rest, the group is said (kPuzzles) and kept in the record; the session's word on a group (kPuzzleWords) is written into
// the same scripts here, whole, in one frame, while they are at rest. The rules, free of the game, are PuzzleScripts.h (which
// variables) and PuzzleShare.h (when).
//
// The writing is behind bWritePuzzles, off until it is proven in a game: until then a word is only compared with what is here.
// From the tick alone.
namespace PuzzleStates
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// Our player used a_ref, a mechanism whose use is shared: its group is read until it is at rest.
	void Used(std::uint32_t a_ref);
	// A friend did: what is known of its group waits for their word, as it does after a use of ours.
	void UsedByFriend(std::uint32_t a_ref);

	// Whether this world's record keeps them: only while they are written too (bWritePuzzles), for what is kept now would be written
	// later, by a version that writes, over what was done since.
	[[nodiscard]] bool Keeps();

	// Once a tick in a session and let in, after WorldObjects; Alone outside one: our own uses go into the world's record.
	void Frame(const SendFn& a_send);
	void Alone();

	// From the session (kPuzzleWords), and the host's own record's that this world doesn't have yet.
	void Heard(const Protocol::Puzzles& a_word);
	void Owed(const std::vector<Protocol::PuzzleGroup>& a_groups);

	// Things our game put back as they were made; another world, a load or the session's end: no word is followed any more.
	void Forgotten(const std::vector<std::uint32_t>& a_refs);
	void Clear();

	// Developer channel: `puzzle` (counts), `puzzle write <on | off>` (bWritePuzzles for this run), `puzzle ref <ref hex>` (its group: what
	// is shared of each script, and how it compares with the session's word), `puzzle type <script>` (what its code says).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
