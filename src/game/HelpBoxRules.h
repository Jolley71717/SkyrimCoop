#pragma once

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The game's help boxes, for the rig (the developer channel's `boxes`, HelpBoxes.h): which open menu the rig may close
// and what the reply says. No game here, so it is unit-tested.
namespace HelpBoxRules
{
	// The menus `boxes close` closes: those the game itself closes with a hide message and nothing else. The tutorial
	// box's own "CloseMenu" callback (SE 1.7.104 +987210, registered by TutorialMenu::Accept +987140) only queues
	// UIMessageQueue::AddMessage("Tutorial Menu", kHide); its ProcessMessage (+986D40) does the same on its user event.
	// A message box (a script waits on its answer), a book or the lock (both tidy up on their way out) are not here: the
	// rig is told they are open, not closed behind the game's back.
	inline constexpr std::array<std::string_view, 1> CLOSABLE{ "Tutorial Menu" };

	[[nodiscard]] inline bool Closable(std::string_view a_menu)
	{
		return std::ranges::find(CLOSABLE, a_menu) != CLOSABLE.end();
	}

	// One menu on the game's stack.
	struct Open
	{
		std::string name;   // as the game names it ("Tutorial Menu")
		bool        modal;  // its kModal flag: it holds the player's input
	};

	// A menu's name as one word in a status line ("Tutorial_Menu"), as `where` writes it.
	[[nodiscard]] inline std::string Word(std::string_view a_name)
	{
		std::string out{ a_name };
		std::ranges::replace(out, ' ', '_');
		return out;
	}

	namespace detail
	{
		template <class Pick>
		std::string List(std::span<const Open> a_open, Pick a_pick)
		{
			std::string out;
			for (const auto& menu : a_open) {
				if (a_pick(menu)) {
					out += (out.empty() ? "" : ",") + Word(menu.name);
				}
			}
			return out.empty() ? "none" : out;
		}
	}

	// The reply: "closed=<what a hide was asked for>" (`boxes close`) or "closable=<what close would close>" (`boxes`),
	// then "left=<modal menus open that are not closed>" and "tutorials=on|off|?" (the game's bShowTutorials as it is).
	// A hide is queued: the game takes the menu off its stack in its next frame, so `where` reads it gone a frame later.
	[[nodiscard]] inline std::string Reply(std::span<const Open> a_open, bool a_closing, std::optional<bool> a_tutorials)
	{
		const auto closable = detail::List(a_open, [](const Open& a_menu) { return Closable(a_menu.name); });
		const auto left = detail::List(a_open, [](const Open& a_menu) { return a_menu.modal && !Closable(a_menu.name); });
		return std::string{ a_closing ? "closed=" : "closable=" } + closable + " left=" + left +
		       " tutorials=" + (a_tutorials ? (*a_tutorials ? "on" : "off") : "?");
	}
}
