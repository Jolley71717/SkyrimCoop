#pragma once

#include "Protocol.h"
#include "game/MenuModel.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Start new with friends (docs/DESIGN.md, "Start new with friends"): the waiting room the host opens from the main menu
// and the new game started in every game of the room at once, and whether our player is in the opening (OpeningRules.h),
// during which our game is apart from the session's world (common/ApartRules.h, net/Session.cpp). Nothing here sets a
// stage, starts a scene or moves anyone: every game plays the opening as it does alone. Main thread.
namespace NewGame
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// The menu: host from the main menu and open the room; our player ready (or not); the host's start; our own new game
	// in a room that started without us.
	void Together();
	void Ready(bool a_ready);
	void StartTogether();
	void Begin();
	// The room as the menu shows it.
	[[nodiscard]] MenuModel::Room Room();

	// The session: let in (our player id); the server's words; each frame while let in, apart or not.
	void Welcomed(std::uint32_t a_playerId);
	void HeardRoom(const Protocol::Room& a_room);
	void HeardStart(const Protocol::RoomStart& a_start);
	void Frame(const SendFn& a_send);
	// What to tell our player when the host is gone while they wait in the room or play their own opening (before Clear);
	// empty: neither, so what any lost session says.
	[[nodiscard]] Text::Note LostNote();
	// Leaving the session: the room forgotten. An opening goes on: it is our game's own.
	void Clear();

	// The game began a new game (SKSE's word), is about to load a save, or is done with it (after WorldRecord::AfterLoad;
	// a_worked: it is loaded).
	void Began();
	void Loading();
	void Loaded(bool a_worked);
	// Each frame, in a session or not: whether our player is in the opening now.
	bool Look();
	// ... as the last look had it.
	[[nodiscard]] bool InOpening();
	// The opening's stage (MQ101's), as the last look read it.
	[[nodiscard]] std::uint16_t Stage();
	// Our player is out of the opening of the new game started from the waiting room (or of its beginning, when an alternate
	// start leaves Helgen out), or back from the race menu in the world they left for it: that world is the others' too.
	[[nodiscard]] bool PlayedTogether();

	// Developer channel `newgame [together | ready [off] | start | begin | racemenu close]`: the menu's rows; alone, the room, whether
	// our player is in the opening, and its quest as the game has it.
	// `racemenu close` shuts the race menu as its Done does once named (a script cannot type the name).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
