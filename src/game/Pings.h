#pragma once

#include "Protocol.h"
#include "game/PingGestures.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Pings and shared waypoints (docs/DESIGN.md, "Pings and shared waypoints"): the ping key points out what our player looks
// at to everyone in the session for some seconds, and the custom marker each player has on their own map is shown to the
// others with its owner's name. Drawn by FriendMarkers. Nothing is placed in the world and nothing goes in a save; our
// player's own custom marker is read, never written in play (the developer command alone places one). The rules with no game in them are src/game/PingRules.h. Main thread.
namespace Pings
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// At kDataLoaded: listens for the ping key.
	void Install();
	// At each welcome, with our number: the session has none of our marks, and says the others' again.
	void Started(std::uint32_t a_us);
	// Each frame in the session.
	void Frame(const SendFn& a_send);
	// A load begins: a touch of the key half done comes to nothing, and an open wheel closes.
	void CallOff();
	void Heard(const Protocol::Ping& a_ping);
	// What a friend's last ping means, that it is gone, or who is on their way to one (us too); or that the server passes such words on.
	void Heard(const Protocol::PingWord& a_word);
	void Heard(const Protocol::Waypoint& a_point);
	// A player left: their ping and their waypoint go with them.
	void Left(std::uint32_t a_playerId);
	// Leaving the session.
	void Clear();

	// What is to be drawn now, by our player's settings.
	struct Mark
	{
		std::uint32_t player = 0;
		bool          waypoint = false;
		std::string   name;  // whose; a ping's says what it means, and of what
		PingGestures::Reading reading = PingGestures::Reading::kLook;  // a ping's
		std::uint32_t cell = 0;
		std::uint32_t worldspace = 0;
		float         x = 0, y = 0, z = 0;
		std::size_t   coming = 0;  // how many are on their way to a ping
	};
	[[nodiscard]] std::vector<Mark> Marks();

	// Developer channel `pings [press [twice|hold] | mark <x> <y> <z> | unmark]`: the counts, the marks and our own marker as the game
	// has it; press is the key; mark places or moves our own marker by the game's own function, unmark takes it off.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
