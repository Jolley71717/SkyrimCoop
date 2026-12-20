#pragma once

#include "Protocol.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Lasting effects seen, the game's side (docs/DESIGN.md, "Lasting effects seen"; the rules are
// src/game/EffectLookRules.h). What a lasting magic effect shows on an actor, shown the same in every game:
// - Said: our player's and the NPCs' this game runs active effects are read every EffectLookRules::SAY_EVERY; the set
//   that shows (a shader or an art kept on, Invisibility) is said whenever it changes or an effect is cast again, its
//   end when nothing shows or the actor is no longer ours (kEffectLooks).
// - Shown: a friend's set is put on the actor that shows it here (a stand-in, a copy), looks only: the effect's shader
//   (TESObjectREFR::ApplyEffectShader) and hit art (ApplyArtObject), each on a lease of EffectLookRules::LEASE renewed
//   while it is wanted, and Invisibility's refraction. One the engine shows there itself (the stand-in's replayed cast)
//   is left to the engine. Taken off when its runner's set drops it, its time is up, the actor goes, before a save
//   (put on again after), or the session ends.
// - Ended: an effect a stand-in or a copy cast on itself (a replayed cast) that its runner's set lacks is dispelled.
//
// Main thread.
namespace EffectLooks
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// Welcomed into a session as a_ourId.
	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome: ours said, theirs shown, natives a runner lacks ended.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::EffectLooks& a_msg);
	// A player left: their set and their game's NPCs' sets are forgotten (their stand-in goes; the NPCs' new runners say
	// theirs).
	void Left(std::uint32_t a_playerId);
	// The session ended: every look of ours taken off, nothing known.
	void Clear();
	// A load or a new game takes the world: the looks put on are forgotten (they went with it), the sets heard kept.
	void ForgetWorld();
	// SKSE's kSaveGame: every look of ours taken off (none is in the save; a lease ends any the engine keeps anyway); put
	// on again by the next tend.
	void BeforeSave();
	// An actor of ours on its way out of the world (a stand-in, a copy of a spawn): its looks taken off.
	void Release(RE::Actor* a_actor);

	// Developer channel `effects`: ours (sets said, ends, actors watched) | theirs (sets heard, shown, put on, kept,
	// stopped, again, native, refracted) | natives (ended) | savedOff, released. `effects last`: the last said, heard and
	// put on. `effects list`: each set heard and where it shows. `effects state <local id>`: what that actor has: its set
	// (wanted=), ours=, natives=, shader= and art= (alive looks of ours), refracted=. `effects find <flesh|invisibility|
	// cloak|plain>`: the lowest-id self spell of that kind (the rig's set-up): spell=<id> effect=<id>.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
