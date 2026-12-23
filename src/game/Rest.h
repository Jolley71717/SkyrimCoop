#pragma once

#include "Protocol.h"
#include "game/MenuModel.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Sleep and wait together (docs/DESIGN.md; the rules are src/game/RestRules.h, the server's common/RestBook.h): with friends
// in the session, our player's Sleep/Wait menu stays up only once everyone has agreed. Opened before that, it is shut again
// and the mod's menu asks for how many hours instead; the asker plays on, sees who is waited for, and sleeps or waits by the
// game's own menu when all have agreed. A friend's ask is a notice and three rows in the mod's menu; the rest key (iRestKey)
// agrees. The hours reach every game by the session's one clock (WorldClock), and nothing else of a rest does: no other
// player is moved, put to sleep or given what sleep gives. Main thread.
namespace Rest
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// Listens for the rest key. Once, when the game's data is loaded.
	void Install();
	// The session let us in as a_playerId.
	void Started(std::uint32_t a_playerId);
	// Each frame in the session, just before WorldClock::Frame (which does as this one found). a_others: the other players.
	void Frame(std::size_t a_others, const SendFn& a_send);
	// The ask as the server has it (kRestState).
	void Heard(const Protocol::RestState& a_state);
	// A load or a new game: another world's day count.
	void AfterLoad();
	// The session ended.
	void Clear();

	// The mod's menu: what it shows of the ask, and what the player chose there (said on the next frame).
	[[nodiscard]] MenuModel::Rest ForMenu();
	void                          Ask(std::uint8_t a_hours);
	void                          Answer(Protocol::RestWord a_word);

	// Developer channel `rest [ask <hours> | yes | too | no | key]`: one line, key=value, never a name.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
