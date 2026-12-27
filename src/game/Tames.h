#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Taming a dragon together (docs/DESIGN.md, "Riding dragons"; rules: src/game/TameRules.h). What Bend Will's third word puts on a
// dragon is held back (Effects: Route::kTame) until the session has given the dragon to our game, tamed by us; the dragon is said to
// be ours while our quest has it, and let go of when the quest lets it go.
//
// Main thread, but where said.
namespace Tames
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, after Effects' and before NpcSync's: a dragon of ours is held before it is let go of.
	void Frame(const SendFn& a_send);
	// The server's word, before NpcSync hears it: whether it answers us shows by who ran the dragon till now.
	void Owners(const Protocol::NpcOwners& a_msg);
	void Clear();
	// A load or a new game, before it.
	void ForgetWorld();

	// Whether a_base is the effect that tames a dragon. Any thread.
	[[nodiscard]] bool IsTaming(const RE::EffectSetting* a_base);
	// ... and whether it is the one that wins a person over, the second word's (in the third's too). Any thread.
	[[nodiscard]] bool WinsOver(const RE::EffectSetting* a_base);
	// Our player's third word reached a dragon and was held back: a_put puts it on, now or once the dragon is ours.
	void Shouted(RE::Actor* a_dragon, std::function<void()> a_put);

	// Developer channel `tames`: the dragons of now.
	[[nodiscard]] std::string Describe();
}
