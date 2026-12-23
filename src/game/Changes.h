#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Changed targets (docs/DESIGN.md, "Changed targets"; rules: src/game/ChangeRules.h): what the Wabbajack does to an NPC, and
// any mod's effect that works as it does. Its script takes the NPC out of the world (Disable), puts a creature in its place
// that remembers it, and brings the NPC back where that creature is when its time is up or the caster strikes it.
// - The caster's game runs the NPC for it (Effects: Route::kTake), so the script runs on the real one, for its own player.
// - While the NPC is out of the world there, that game goes on running it (NpcSync::Hold) and says so (kNpcChanged); the others
//   take theirs out of the world too, by the engine's own Disable, and put it back by its Enable: as the word ends or its game
//   leaves, before every save and load, and as the session ends. The creature is shared as any NPC a script places.
// - A friend's blow on the creature brings the NPC back as the caster's would (Struck).
//
// Main thread, but where said.
namespace Changes
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, before NpcSync's: one just taken out of the world is held before it is let go of.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::NpcChanged& a_msg);
	void Clear();
	// SKSE's kSaveGame: every NPC we took out of the world is back in it for the save; the next frames take them out again.
	void BeforeSave();
	// A load or a new game, before it.
	void ForgetWorld();

	// Whether an effect's script names a creature or a race. Any thread.
	[[nodiscard]] bool NamesCreature(const RE::EffectSetting* a_base);
	// An effect took hold on an actor here (the magic target hook). Any thread.
	void Touched(RE::MagicTarget* a_target, const RE::MagicTarget::AddTargetData& a_data);
	// A friend struck an NPC we run: one that stands for a changed NPC hears it as struck by our player.
	void Struck(RE::Actor* a_actor);

	// Developer channel `changes`.
	[[nodiscard]] std::string Describe();
}
