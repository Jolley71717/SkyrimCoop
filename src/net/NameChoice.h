#pragma once

#include "Name.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

// The name other players see for us: sPlayerName in the ini, the player character's name in the game, or the Steam
// name. The choice is kept free of the game so it can be tested; whoever connects reads the three values and sends the result
// in the Hello.
namespace NameChoice
{
	// sPlayerName's value for "the name of the character I play".
	inline constexpr std::string_view CHARACTER = "character";

	// Shown when the ini gives no name, there is no usable character name and Steam has none.
	inline constexpr std::string_view FALLBACK = "Dragonborn";

	namespace detail
	{
		inline std::string_view Trim(std::string_view a_str)
		{
			const auto first = a_str.find_first_not_of(" \t\r\n");
			if (first == std::string_view::npos) {
				return {};
			}
			return a_str.substr(first, a_str.find_last_not_of(" \t\r\n") - first + 1);
		}

		inline bool EqualsNoCase(std::string_view a_a, std::string_view a_b)
		{
			return std::ranges::equal(a_a, a_b, [](char a_x, char a_y) {
				return std::tolower(static_cast<unsigned char>(a_x)) == std::tolower(static_cast<unsigned char>(a_y));
			});
		}

		// A name the server keeps something of (common/Name.h: letters and digits of any script stay; control
		// characters and markup go, and one left with nothing becomes "Player 3"). A blank one is none.
		inline bool Usable(std::string_view a_name)
		{
			return !Name::Sanitize(a_name).empty();
		}
	}

	// Whether the ini asks for the character's name.
	[[nodiscard]] inline bool WantsCharacter(std::string_view a_ini)
	{
		return detail::EqualsNoCase(detail::Trim(a_ini), CHARACTER);
	}

	// The name to send. a_ini is sPlayerName; a_character is the player character's display name ("" when there is no
	// player yet or it has no name); a_steam is the Steam persona name ("" without Steam).
	//   "character"        the character's name, else the Steam name, else "Dragonborn"
	//   a name             that name, as written
	//   empty (old inis)   the Steam name, else "Dragonborn"
	[[nodiscard]] inline std::string Choose(std::string_view a_ini, std::string_view a_character, std::string_view a_steam)
	{
		const auto ini = detail::Trim(a_ini);
		if (!ini.empty() && !WantsCharacter(ini)) {
			return std::string{ ini };
		}
		const auto character = detail::Trim(a_character);
		if (WantsCharacter(ini) && detail::Usable(character)) {
			return std::string{ character };
		}
		const auto steam = detail::Trim(a_steam);
		return std::string{ steam.empty() ? FALLBACK : steam };
	}

	// The name to say in place of a_said, the last one said, while in a session: the character's, once there is one and it
	// is another (a character made after joining from the main menu, another character's save loaded). None when it is the
	// same, when the ini names us itself, or while the character has no name: a name once shown is never taken back.
	[[nodiscard]] inline std::optional<std::string> Renamed(std::string_view a_said, std::string_view a_ini, std::string_view a_character)
	{
		const auto character = detail::Trim(a_character);
		if (!WantsCharacter(a_ini) || !detail::Usable(character) || character == a_said) {
			return std::nullopt;
		}
		return std::string{ character };
	}
}
