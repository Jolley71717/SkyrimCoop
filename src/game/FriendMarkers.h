#pragma once

#include "game/MarkerRules.h"

#include <cstdint>
#include <optional>
#include <string>

// Each friend on our compass, the world map and the local map, and their name over their head (docs/DESIGN.md, "Friends
// on the compass and the maps"). What is shown where is MarkerRules (game-free, tested); the friends' places are their
// states (RemotePlayers) and their statuses (Party: travelling, inside and the way in, health).
//
// Drawn with the menus' own Flash (ActionScript 2: empty clips and the drawing API, a text field for the name), in a
// layer of ours on top of each: no swf of ours, nothing of the menus changed. The HUD's layer is drawn as the HUD menu
// advances (the compass and the names), the map's as the map menu does. And the game's own compass shows each friend
// whose stand-in is loaded here as its own marker (a hook of the Compass's update adds it to the compass's store, as
// the game adds the player's own marker): then ours is not drawn on the compass for that friend.
//
// What the players point out and the markers they put on their own maps (Pings) are drawn in the same layers: a ping on
// the HUD where it is, on the compass and the maps; a friend's waypoint on the compass and the maps; each with its
// player's name.
//
// Main thread: Frame takes what is to be drawn; the menus' hooks draw it.
namespace FriendMarkers
{
	// At kDataLoaded: hooks the HUD menu's and the map menu's advance. Each says in the log when it can't.
	// Returns whether the HUD menu's is: the chat's lines are drawn from it too.
	bool Install();

	// Once a tick in a session: each friend's place, look and name as the menus will draw them.
	void Frame();
	// The session ended (or none): nothing is drawn.
	void Clear();

	// The map a worldspace is shown on (a walled city's own is its parent's), 0 for none; and where our player is.
	[[nodiscard]] std::uint32_t     MapWorldOf(std::uint32_t a_worldId);
	[[nodiscard]] MarkerRules::Here HereNow();

	// Developer channel `markers`: what each menu drew last (the compass found, its width and the turn it shows (span=),
	// whether what is drawn on it can be seen (shown=1, or 0 and why) and where each mark is on the screen (at=, "off" when
	// outside it); the map's camera and the spot of each friend in its units; the names shown; the engine part: the game's
	// own compass markers of friends added and how many markers the compass was handed).
	[[nodiscard]] std::string Command();

	// Whether the game's own compass showed this friend (by player id) last frame: its stand-in is loaded here, and our
	// layer then draws no second mark for it (developer channel `describe`).
	[[nodiscard]] bool EngineShows(std::uint32_t a_player);
	// Whether our own mark of this friend was on it, to be seen. None: the HUD was never drawn.
	[[nodiscard]] std::optional<bool> OursShows(std::uint32_t a_player);
}
