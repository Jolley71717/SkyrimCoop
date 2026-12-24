#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

// A message on the game's HUD that stays long enough to be read (tests/NoticeTests.cpp). No game in it.
//
// The game's own call for one (SendHUDMessage::ShowHUDMessage, AE ID 52933 +991A30, SE ID 52050) takes a text, a sound and
// whether the same text within 5 s is let go: no time. The HUD's movie has the time, and it is the same for every message:
// a line is 80 frames long at 24 a second, 14 to come in, and with no other waiting it goes at once from there. So it is up
// for 3.3 s and fades for most of them. What can be done is to say it again as the last one goes.
namespace NoticeRules
{
	using Clock = std::chrono::steady_clock;

	class Repeated
	{
	public:
		static constexpr auto EVERY = std::chrono::milliseconds{ 3000 };  // before the last one is gone
		static constexpr int  TIMES = 7;                                  // so it can be read for some 20 seconds

		void Start(std::string a_text)
		{
			text = std::move(a_text);
			left = TIMES;
			next = {};
			said = false;
		}
		// The player knows (they opened the page of the reports): it is not said again. One not said yet is said once all the
		// same.
		void Seen() { left = left != 0 && !said ? 1 : 0; }
		// They left the game they read it in: no repeats in the next one. One not said yet still waits for a game.
		void Left()
		{
			if (said) {
				left = 0;
			}
		}
		// Each frame: what to put on the HUD now, if anything. a_readable: the HUD is on the screen and the game goes on; the
		// message waits for that (after a crash it is due at the main menu), and what a menu hides does not count.
		[[nodiscard]] std::optional<std::string> Next(Clock::time_point a_now, bool a_readable)
		{
			if (left == 0 || !a_readable || a_now < next) {
				return std::nullopt;
			}
			--left;
			said = true;
			next = a_now + EVERY;
			return text;
		}
		[[nodiscard]] int  ToSay() const { return left; }
		[[nodiscard]] bool Said() const { return said; }

	private:
		std::string       text;
		int               left = 0;
		bool              said = false;
		Clock::time_point next{};
	};
}
