#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Scenes that move a quest (docs/DESIGN.md; the rules: src/game/SceneRules.h, common/SceneBook.h). This game says which of them it
// plays, how far and with whom (kScene). The game that leads one runs its whole cast; in the others a copy's step is marked done
// once the leader is past it, so that no scene waits for an NPC another game runs. Nothing here starts, stops or moves a scene.
//
// Main thread.
namespace Scenes
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// At kDataLoaded: the one call by which the engine ends a scene that ran past its last phase. False, said in the log: not hooked.
	bool Install();
	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::Scene& a_msg);
	void Clear();
	// Another game leads a scene this NPC is in, as our own quest fills its cast, wherever the NPC is.
	[[nodiscard]] bool LedElsewhere(const RE::Actor* a_actor);
	// A load or a new game: what plays in it begins anew.
	void ForgetWorld();

	// Developer channel `scenes`: each that plays here (who leads, round, phase, the steps of copies counted done), and counts.
	[[nodiscard]] std::string Describe();
}
