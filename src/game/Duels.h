#pragma once

#include "Protocol.h"
#include "game/DuelRules.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Duels (docs/DESIGN.md, "Duels"; protocol 49, kDuel and kDuelNews): two players who agreed to it can hurt each other, by the
// same path as with friendly fire on, and nobody else can. The server keeps who asked whom and who fights (DuelBook.h).
namespace Duels
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	void Heard(const Protocol::DuelNews& a_news, std::uint32_t a_us);
	// Each tick in a session: the foe's stand-in looked up, a duel ended by our death said.
	void Frame(const SendFn& a_send);
	// The next Frame sends it.
	void Say(Protocol::DuelWord a_word, std::uint32_t a_player = 0);
	// A load or a new game: our player's duel, and what they asked or were asked, is over. a_gone: the old world is gone; not
	// yet before a load, which may fail.
	void ForgetWorld(bool a_gone = true);
	// The session's end.
	void Clear();
	// That stand-in is about to be taken away: what the foe's left on our player goes with it. Main thread, while it is there.
	void StandInGoes(std::uint32_t a_standIn);

	// Before the game writes a save: what the foe's stand-in left on our player ends, so none of it is saved. The duel goes on.
	void BeforeSave();
	// Our player lost health to a_dealer (Damage, any thread).
	void HurtUs(std::uint32_t a_dealer);

	// Any thread, with no lock: whether harm between our player and that stand-in counts (the host's friendly fire, or our duel).
	[[nodiscard]] bool Harms(std::uint32_t a_standIn);
	// ... and that stand-in's effect of that kind (EffectRules::Archetype) on our player: in a duel, all but a Disarm.
	[[nodiscard]] bool EffectHarms(std::uint32_t a_standIn, std::int32_t a_archetype);
	// Whether it can between our player and any friend at all, a duel's first seconds included.
	[[nodiscard]] bool Any();

	// Main thread.
	[[nodiscard]] const DuelRules::Ours& Ours();
	// Whether our player, going down now, goes down in a duel, by its foe (DuelRules::DownCounts).
	[[nodiscard]] bool Fighting();

	// Developer channel `duel [ask N | yes | no | stop]`.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
