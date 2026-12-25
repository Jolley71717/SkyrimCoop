#pragma once

#include "Protocol.h"
#include "game/SafeSpot.h"

#include <chrono>
#include <optional>
#include <string>

// The last safe spot, the game's side (docs/DESIGN.md, "The whole group down"; the rules are src/game/SafeSpot.h): the way our
// player walks is kept, and with them down it is walked back by the engine's own rays. Main thread.
namespace SafeSpots
{
	// Each frame our player is up in a session, or lies waiting (a_up false: they may still slide or fly): the way kept.
	void Walk(RE::PlayerCharacter* a_player, SafeSpot::Clock::time_point a_now, bool a_up);
	// Down: where our player lies, and the spot to start again from. None: not known yet, ask again next frame.
	[[nodiscard]] std::optional<Protocol::GroupDown> Offer(RE::PlayerCharacter* a_player);
	// The interior cell or the worldspace our player is in.
	[[nodiscard]] std::optional<SafeSpot::Place> PlaceOf(RE::PlayerCharacter* a_player);
	// A move of our player the game has queued is not done yet.
	[[nodiscard]] bool MoveWaits(RE::PlayerCharacter* a_player);
	// Places kept, and since the game started the rays and sweeps asked of the physics world, the bodies they met and the owners looked up (dev channel `downed`).
	[[nodiscard]] std::string Describe();
	// Another world: a load or a new game.
	void Clear();
}
