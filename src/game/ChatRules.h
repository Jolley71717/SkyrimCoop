#pragma once

#include "ChatText.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Text chat (Chat.h) without the game: the lines heard, which of them the screen shows and for how long, who is muted,
// what becomes of a line the server refused, and when the chat's key opens it. No game here, so the tests run all of it.
namespace ChatRules
{
	using Clock = std::chrono::steady_clock;

	inline constexpr std::size_t KEPT = 100;       // lines to look back over
	inline constexpr std::size_t ON_SCREEN = 6;    // at most, while playing
	inline constexpr auto        SHOWN_FOR = std::chrono::seconds{ 12 };
	inline constexpr std::size_t SENT_KEPT = 8;    // our lines whose answer may still come

	// A line's name, in the menu and on the HUD: ours in a color of its own, so a friend who is named "You" is not us.
	inline constexpr std::uint32_t THEIR_COLOR = 0xE8C070;
	inline constexpr std::uint32_t OUR_COLOR = 0x8FC4E8;
	[[nodiscard]] constexpr std::uint32_t NameColor(bool a_own) { return a_own ? OUR_COLOR : THEIR_COLOR; }

	// Where the HUD's lines stand, on its stage of 1280 by 720: at the left, over the subtitles. Those take 240 to 1040
	// across and 534 to 597 down, and nothing else is there. a_bottom is the stage's own.
	inline constexpr float LEFT = 34.0f;
	inline constexpr float WIDTH = 400.0f;
	inline constexpr float MARGIN = 2.0f;           // of the box behind them, below the lowest
	inline constexpr float ABOVE_BOTTOM = 190.0f;   // the lowest line's foot
	inline constexpr float TALLEST = 300.0f;        // all of them together

	// How high a line that needs a_needed is drawn where a_room is left: nothing when it does not fit. The newest is
	// always there, cut to the room if it must be.
	[[nodiscard]] constexpr std::optional<float> Height(float a_needed, float a_room, bool a_newest)
	{
		if (a_needed <= a_room) {
			return a_needed;
		}
		return a_newest ? std::optional{ a_room } : std::nullopt;
	}

	struct Line
	{
		std::uint64_t     number = 0;  // from 1, in the order heard
		std::uint32_t     playerId = 0;
		std::string       name;  // as it was then: the player may have left since. Ours is only as Lines and Recent give it
		std::string       text;
		Clock::time_point at{};
		bool              own = false;

		friend bool operator==(const Line&, const Line&) = default;
	};

	class Log
	{
	public:
		// Let into a session: another than the last one starts from nothing. The same one again (the connection came back)
		// keeps its lines, and who is muted: the server gives each player their number back.
		void Welcomed(std::uint32_t a_ourId, std::uint64_t a_session)
		{
			if (session != a_session) {
				*this = {};
				session = a_session;
			}
			ourId = a_ourId;
			sent.clear();  // a line on its way when the connection went is not answered any more
		}

		// The next line of ours goes out: its number.
		[[nodiscard]] std::uint32_t Sending(std::string a_text)
		{
			sent.emplace_back(++lastSent, std::move(a_text));
			if (sent.size() > SENT_KEPT) {
				sent.pop_front();
			}
			return lastSent;
		}

		// A line the server passed on; false when it is not shown: no line by the rules (the server lets none through, but
		// a changed one might), or its player is muted.
		bool Heard(std::uint32_t a_player, std::string_view a_name, std::string_view a_text, Clock::time_point a_now)
		{
			if (!ChatText::Passes(a_text)) {
				return false;
			}
			const bool own = a_player == ourId;
			if (own) {  // the oldest of ours with that text has arrived
				for (auto it = sent.begin(); it != sent.end(); ++it) {
					if (it->second == a_text) {
						sent.erase(it);
						break;
					}
				}
			}
			if (Muted(a_player)) {
				return false;
			}
			lines.push_back({ ++lastHeard, a_player, own ? std::string{} : ChatText::ShownName(a_name, a_player), std::string{ a_text }, a_now, own });
			if (lines.size() > KEPT) {
				lines.pop_front();
			}
			return true;
		}

		// The server did not pass our line on. Its text waits for the player in the chat's line (Draft), unless a later one
		// does already.
		bool Refused(std::uint32_t a_number)
		{
			for (auto it = sent.begin(); it != sent.end(); ++it) {
				if (it->first == a_number) {
					if (draft.empty()) {
						draft = std::move(it->second);
					}
					sent.erase(it);
					return true;
				}
			}
			return false;
		}

		// The text a chat that opens starts with, once.
		[[nodiscard]] std::string TakeDraft() { return std::exchange(draft, {}); }
		void                      KeepDraft(std::string a_text) { draft = std::move(a_text); }

		// Nobody mutes themselves.
		void Mute(std::uint32_t a_player, bool a_on)
		{
			if (a_on && a_player != ourId) {
				muted.insert(a_player);
			} else {
				muted.erase(a_player);
			}
		}
		[[nodiscard]] bool        Muted(std::uint32_t a_player) const { return muted.contains(a_player); }
		[[nodiscard]] std::size_t MutedCount() const { return muted.size(); }

		// The lines to look back over, oldest first, without a muted player's. a_you is the word before our own, asked for each
		// time: the player may have changed the language since.
		[[nodiscard]] std::vector<Line> Lines(std::string_view a_you) const
		{
			std::vector<Line> out;
			for (const auto& line : lines) {
				if (!Muted(line.playerId)) {
					out.push_back(Named(line, a_you));
				}
			}
			return out;
		}

		// The lines on the screen while playing, oldest first; a_you as in Lines.
		[[nodiscard]] std::vector<Line> Recent(Clock::time_point a_now, std::string_view a_you) const
		{
			std::vector<Line> out;
			for (auto it = lines.rbegin(); it != lines.rend() && out.size() < ON_SCREEN && a_now - it->at < SHOWN_FOR; ++it) {
				if (!Muted(it->playerId)) {
					out.insert(out.begin(), Named(*it, a_you));
				}
			}
			return out;
		}

	private:
		[[nodiscard]] static Line Named(Line a_line, std::string_view a_you)
		{
			if (a_line.own) {
				a_line.name = a_you;
			}
			return a_line;
		}

		std::uint64_t                                      session = 0;
		std::uint32_t                                      ourId = 0;
		std::uint64_t                                      lastHeard = 0;
		std::uint32_t                                      lastSent = 0;
		std::deque<Line>                                   lines;
		std::deque<std::pair<std::uint32_t, std::string>>  sent;
		std::set<std::uint32_t>                            muted;
		std::string                                        draft;
	};

	// The key that opens the chat is a letter unless set otherwise, and it is still down when the line takes text: what it
	// types until it is let go is no part of the line. Another key going down ends that too (its release may be missed).
	class Opener
	{
	public:
		void Opened() { waiting = true; }
		void KeyUp() { waiting = false; }    // the opening key's
		void KeyDown() { waiting = false; }  // any: a held key does not go down again
		[[nodiscard]] bool Takes() const { return !waiting; }

	private:
		bool waiting = false;
	};

	// Whether the player holds an attack, a block or a shout. The chat holds the game's controls as it opens, and a button
	// let go after that never tells them: the block would stay up. A held button is told every frame, so one not told of for
	// STALE is up, its release missed (it was let go under another menu, where it has another name).
	class HeldAttack
	{
	public:
		static constexpr auto STALE = std::chrono::milliseconds{ 500 };

		void Down(Clock::time_point a_now) { seen = a_now; }  // pressed, or still held
		void Up() { seen.reset(); }
		[[nodiscard]] bool Held(Clock::time_point a_now) const { return seen && a_now - *seen < STALE; }

	private:
		std::optional<Clock::time_point> seen;
	};

	// Where the player is, for the key.
	struct Place
	{
		bool inSession = false;  // let in
		bool inWorld = false;
		bool modal = false;      // a menu has the keys: a message box, the mod's own menu
		bool textField = false;  // some text is being typed: the console, a name, another mod's search box
		bool paused = false;     // a menu that stops the game
		bool loading = false;
		bool gameplay = false;   // the keys are the player's: no menu has them, a conversation or a lock included
		bool attacking = false;  // an attack or a block is held (HeldAttack)
	};

	[[nodiscard]] constexpr bool CanOpen(const Place& a_place)
	{
		return a_place.inSession && a_place.inWorld && !a_place.modal && !a_place.textField && !a_place.paused && !a_place.loading && a_place.gameplay && !a_place.attacking;
	}
}
