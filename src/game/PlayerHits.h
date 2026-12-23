#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// One pipe for what NPCs do to players (src/game/PlayerHitRules.h; docs/DESIGN.md, "Combat").
//
// The victim's game decides its own player's damage from its copy of the NPC (its blow, its projectile, its area): the
// engine's own paths, our player's own armor, perks, resistances, block and god mode. The one kind no copy replays, an
// effect of a target-actor spell, is seen where the NPC runs: the effect hook (RemotePlayers' MagicTarget::AddTarget hooks,
// any thread) hands it here as it lands on a friend's stand-in (NoteOnStandIn; it is refused there, as every effect on a
// stand-in is), the next tick sends it to that friend's game numbered (kPlayerHits), and that game puts it on its player
// (Heard), its copy of the NPC the caster, through the same AddTarget, which the hook lets through (Applying). The same
// kind from a copy on our player is refused (RefusesFromCopy): its runner sends it.
//
// Our own player's healing spell on a friend (Healing Hands, Heal Other) is of that kind too: sent the same way, its attacker
// none, and put on the friend by our stand-in there.
namespace PlayerHits
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// The melee swing's hits, hooked at load: a copy's blow lands on our player only when it fights them here
	// (PlayerHitRules::CopyBlowLands). False (said in the log) when the game's code is not as it should be.
	bool Install();

	// What a blow of our player's does now, by the game's own reckoning, for the friends' games (Protocol::BlowDamage; the
	// player is the server's to name). Main thread.
	[[nodiscard]] std::optional<Protocol::BlowDamage> OurBlows();
	// ... and a friend's.
	void Heard(const Protocol::BlowDamage& a_blows);
	void Left(std::uint32_t a_player);

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome: what the hook noted, sent to each friend's game.
	void Frame(const SendFn& a_send);
	// Hits a friend's game sent: put on our player once each.
	void Heard(const Protocol::PlayerHits& a_msg);
	// What our player's heals restored, as a friend's game says it: our player gets the skill use for it (HealXpRules).
	void Heard(const Protocol::HealsRestored& a_msg);
	void Clear();
	// A load or a new game: a heal cast before it earns nothing after it.
	void ForgetWorld();

	// For the effect hook (any thread): an effect a_caster (an NPC, or our player) puts on a friend's stand-in. True: it is that friend's game's to
	// take (noted, to be sent); the hook refuses it on the stand-in either way.
	bool NoteOnStandIn(RE::Actor* a_caster, RE::Actor* a_standIn, const RE::MagicTarget::AddTargetData& a_data);
	// For the effect hook (any thread): whether an effect a_caster puts on our player is refused, its runner's game sending
	// that kind (counted).
	[[nodiscard]] bool RefusesFromCopy(RE::Actor* a_caster, const RE::MagicTarget::AddTargetData& a_data);
	// A hit the game reported on a friend's stand-in here (the stand-in hit sink): the one-source rule refuses it here (its
	// friend's game decides what lands on them), counted.
	void CountStandInHit();
	// Whether this thread is putting a friend's game's hit on our player (the effect hook lets it through).
	[[nodiscard]] bool Applying();

	// For the hook of an effect's change of a value (Damage, any thread), around the game's own function. Before: the health
	// our player lacks, when a_effect is a friend's heal on them that is waited for and a_value is to be given; else none.
	// After: what came back is noted, for the healer's game.
	[[nodiscard]] std::optional<float> BeforeHeal(const RE::ActiveEffect* a_effect, const RE::Actor* a_actor, float a_value);
	void                               AfterHeal(const RE::ActiveEffect* a_effect, const RE::Actor* a_actor, float a_value, float a_missing);

	// Developer channel `playerhits`: sent (by NPCs we run to friends' stand-ins), spared (friendly fire), heard, applied,
	// refused (and why), dupes, a copy's refused here, hits reported on stand-ins here; `playerhits last`; `playerhits find`:
	// the lowest-id spell of the load order that is delivered to a target actor and takes health (the rig's); `playerhits
	// skill <spell hex>`: the skill use the game's data gives a spell, and our player's Restoration XP. healsSaid=: friends'
	// heals that restored something here, said to them; xpWaiting=, xpPaid=, xpUnpaid=, xpPoints=, lastXp=: our heals of friends
	// that wait for their word, the words that earned something, those that did not, and the points.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
