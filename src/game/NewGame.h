#pragma once

#include "Protocol.h"
#include "game/MenuModel.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace RE
{
	class Actor;
}

// Start new with friends (docs/DESIGN.md, "Start new with friends"): the waiting room the host opens from the main menu,
// the new game started in every game of the room at once, and the gathering points of the opening (GatherRules.h), where
// each game holds its own scene until every player of the run is there; in the cart, friends' stand-ins ride in the free
// seats of the carts (SeatRules.h). Every game plays its own opening: nothing here sets a stage or starts a scene in
// another game. Main thread, but Seated (the stand-in update hooks, any thread) and the scene hook (the game's scene
// update).
namespace NewGame
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// The scene phase hook and the menu watch. Once, when the game's data is loaded.
	bool Install();

	// The menu: host from the main menu and open the room; our player ready (or not); the host's start.
	void Together();
	void Ready(bool a_ready);
	void StartTogether();
	// The host's "Go on without them": the points our game is held at let go now, without those not there.
	void GoOn();
	// The room as the menu shows it.
	[[nodiscard]] MenuModel::Room Room();

	// The session: let in (our player id, the host's); the server's words; each frame while let in.
	void Welcomed(std::uint32_t a_playerId);
	void HeardRoom(const Protocol::Room& a_room);
	void HeardStart(const Protocol::RoomStart& a_start);
	void HeardGather(const Protocol::GatherState& a_state);
	void Frame(const SendFn& a_send);
	// Leaving the session: every hold let go, every rider let off, the run over.
	void Clear();
	// A new world (main.cpp NewWorld): the riders of the old one are gone with it; the run goes on.
	void ForgetWorld();

	// A friend's stand-in seated here by the run (none now: HidesStandIn): the engine's vehicle carries it, not its friend's states.
	// Any thread.
	[[nodiscard]] bool Seated(const RE::Actor* a_actor);
	// A run is on and its opening quest runs: a save now is most likely the opening's own (its RequestSave and RequestAutoSave).
	[[nodiscard]] bool OpeningRuns();
	// A friend's stand-in is not drawn here while a run's ride goes on (OpeningRules::HidesStandIn): not placed, and one
	// placed is taken away. Once our ride and theirs are over it is drawn again, set on free ground clear of the ride's
	// vehicles once placed. Main thread.
	[[nodiscard]] bool HidesStandIn(std::uint32_t a_player);

	// Developer channel `newgame [seats <ref hex> [riders] | seats around <ref hex> [radius] [riders] | racemenu close]`:
	// the room, the run, each point (arrived, let go, how many there), what is held, who is seated; the seats a reference
	// gives as a vehicle for that many riders; the race menu closed (the rig: Done and the name box are a player's).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
