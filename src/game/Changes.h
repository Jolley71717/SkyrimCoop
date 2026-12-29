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
//   keep theirs in the world but unseen: not drawn, not in anybody's way, not to be activated, struck or cast on, and standing
//   where it is, until the word ends or that game leaves. It is never disabled: a disable is a change the save keeps, and an NPC
//   whose cell is let go of meanwhile would be gone for good. The creature is shared as any NPC a script places.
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
	// SKSE's kSaveGame: nothing of ours is on an unseen NPC for the save; the next frame puts it on again.
	void BeforeSave();
	// Whether that NPC is unseen here. Any thread.
	[[nodiscard]] bool Unseen(std::uint32_t a_id);
	// Whether the game that runs it has it out of the world, whether ours is loaded or not.
	[[nodiscard]] bool Told(const Protocol::NpcKey& a_key);
	// A load or a new game, before it.
	void ForgetWorld();

	// Whether an effect's script names a creature. Any thread.
	[[nodiscard]] bool NamesCreature(const RE::EffectSetting* a_base);
	// Whether an effect's script makes its target an ally of the game's own player (ChangeRules::WinsOver): known once the scripts of
	// all effects that are a script's doing were read, a moment after the session began. Any thread.
	[[nodiscard]] bool WinsOver(const RE::EffectSetting* a_base);
	// An effect took hold on an actor here (the magic target hook). Any thread.
	void Touched(RE::MagicTarget* a_target, const RE::MagicTarget::AddTargetData& a_data);
	// The script of a boss takes him out of our world for a moment (Bosses): if this game runs him he is held through it, and the
	// others keep him unseen meanwhile. Any thread.
	void Jumps(std::uint32_t a_npc);
	// A friend struck an NPC we run: one that stands for a changed NPC hears it as struck by our player.
	void Struck(RE::Actor* a_actor);

	// Developer channel `changes [<form id>]`: those of now, and that one whether it is or not.
	[[nodiscard]] std::string Describe(std::uint32_t a_npc);
}
