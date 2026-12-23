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
	// A load or a new game: our player's duel, and what they asked, is over.
	void ForgetWorld();
	void Clear();

	// Any thread, with no lock: whether harm between our player and that stand-in counts (the host's friendly fire, or our duel).
	[[nodiscard]] bool Harms(std::uint32_t a_standIn);
	// Whether it can between our player and any friend at all, a duel's first seconds included.
	[[nodiscard]] bool Any();

	// Main thread.
	[[nodiscard]] const DuelRules::Ours& Ours();

	// Developer channel `duel [ask N | yes | no | stop]`.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
