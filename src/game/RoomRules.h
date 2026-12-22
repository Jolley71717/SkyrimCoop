#pragma once

#include "Protocol.h"

#include <optional>
#include <string_view>

// Our side of the waiting room of a new game together (docs/DESIGN.md, "Start new with friends"; the server's side is
// common/RoomBook.h): what our player asked for on the menu, and the word it makes. Only a game at its main menu can
// start a new game, so only there does it open a room or say it is ready; one that loads a save says so no longer. No
// game here: tests/RoomTests.cpp.
namespace RoomRules
{
	class Wants
	{
	public:
		void Open() { word = { true, false }; }
		void Ready(bool a_ready) { word.ready = a_ready; }
		void Clear()
		{
			word = {};
			said = {};
		}

		// The word to say now (none: nothing changed since the last).
		std::optional<Protocol::RoomWord> Say(bool a_atMainMenu)
		{
			if (!a_atMainMenu) {
				word = {};
			}
			if (word == said) {
				return std::nullopt;
			}
			return said = word;
		}

		// The room as the server has it now, our own entry's ready with it: a room shut (started, or its host gone) takes
		// back what was said and asked for.
		void Heard(const Protocol::Room& a_room, bool a_ourReady)
		{
			if (a_room.open) {
				said.ready = a_ourReady;
			} else if (said.open || said.ready) {
				Clear();
			}
		}

	private:
		Protocol::RoomWord word;
		Protocol::RoomWord said;
	};

	// What a friend is told when the connection to the host ends: what became of the game, and what to do. a_opening: they
	// are in their own opening, which goes on without the host; a_room: they wait in the room, at the main menu.
	[[nodiscard]] constexpr std::string_view LostKey(bool a_opening, bool a_room)
	{
		return a_opening ? "notice.lost_opening" : a_room ? "notice.lost_room" : "notice.lost";
	}

	// Whether the menu offers our player a new game of their own in a room that started without them: a friend who came
	// late, one whose game fell over before its first save, or one who was not at the main menu. Each opening is its
	// player's own, so there is nothing to catch up with.
	[[nodiscard]] constexpr bool MayBegin(bool a_started, bool a_atMainMenu, bool a_beginning)
	{
		return a_started && a_atMainMenu && !a_beginning;
	}
}
