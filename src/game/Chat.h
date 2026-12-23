#pragma once

#include "Protocol.h"
#include "game/ChatRules.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Text chat (docs/DESIGN.md, "Text chat"): a player types a line, and everyone in the session sees who said it for a
// while, at the left of the HUD. The mod's menu (Menu.h) has the page it is typed on, with the last lines, and the
// one that mutes a player. The rules are ChatRules.h's and common/ChatText.h's. No text and no player's name ever goes in
// the log or to the developer channel. Main thread only, but for the drawing, which has a copy of its own.
namespace Chat
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;  // a packet, reliably

	// Once the game's data is loaded: whether the HUD menu's advance is hooked. FriendMarkers has the one hook of it, and calls
	// OnHud from there each frame.
	void Install(bool a_hudHooked);
	void OnHud(RE::IMenu& a_hud);

	// Let into a session. The same one again keeps its lines, and who is muted.
	void Welcomed(std::uint32_t a_ourId, std::uint64_t a_sessionId);
	// Out of it (perhaps for a moment): nothing on the screen, and nothing goes out.
	void Clear();
	// Once a tick while in the session.
	void Frame(const SendFn& a_send);

	void Heard(const Protocol::ChatLine& a_line, std::string_view a_name);
	void Refused(const Protocol::ChatRefusal& a_refusal);

	// A line of our player's for everyone. False: not in a session, or nothing in it to send.
	bool Say(std::string_view a_text);

	// A text that did not go out, for the next line typed.
	void                      KeepDraft(std::string a_text);
	[[nodiscard]] std::string TakeDraft();

	void               Mute(std::uint32_t a_player, bool a_on);
	[[nodiscard]] bool Muted(std::uint32_t a_player);

	// The lines to look back over, oldest first.
	[[nodiscard]] std::vector<ChatRules::Line> Lines();

	// For the developer channel's `chat`: counts only.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
