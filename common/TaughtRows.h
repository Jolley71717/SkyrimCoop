#pragma once

#include <array>
#include <cstdint>
#include <string_view>

// The words of power and spells the talks and scenes of a quest teach the player who has them (docs/DESIGN.md, "Gifts of a
// quest's objects"): only what the quest itself gives is given. By the plugin that has both and their IDs in it; read from every
// script of a talk's line in the base game and its add-ons. Not here: what is bought (Nirya, MG01), what a line teaches without
// setting a stage (Tolfdir's ward, MG01: the talker's alone, and each can ask), and what makes a player
// another kind of being. Free of the game: the server asks it too (GiftBook).
namespace TaughtRows
{
	struct Row
	{
		std::string_view plugin;
		std::uint32_t    quest = 0;
		std::uint32_t    form = 0;
	};

	inline constexpr std::array ROWS{
		Row{ "Skyrim.esm", 0x01EA54, 0x0618C6 },     // DB05, the Dark Brotherhood's reward
		Row{ "Skyrim.esm", 0x01EA55, 0x0618C6 },     // DB06, which the same talk begins
		Row{ "Skyrim.esm", 0x026C4D, 0x05DD5D },     // MS06, Styrr's spell
		Row{ "Dawnguard.esm", 0x00C73A, 0x007CB7 },  // DLC1VQDragon, Soul Tear's three words
		Row{ "Dawnguard.esm", 0x00C73A, 0x007CB8 },
		Row{ "Dawnguard.esm", 0x00C73A, 0x007CB9 },
	};

	[[nodiscard]] constexpr bool SamePlugin(std::string_view a_left, std::string_view a_right)
	{
		constexpr auto low = [](char a_c) { return a_c >= 'A' && a_c <= 'Z' ? static_cast<char>(a_c - 'A' + 'a') : a_c; };
		if (a_left.size() != a_right.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a_left.size(); ++i) {
			if (low(a_left[i]) != low(a_right[i])) {
				return false;
			}
		}
		return true;
	}

	// Whether a quest teaches a form, each by its plugin and its ID in it.
	[[nodiscard]] constexpr bool Teaches(std::string_view a_questPlugin, std::uint32_t a_quest, std::string_view a_formPlugin, std::uint32_t a_form)
	{
		for (const auto& row : ROWS) {
			if (row.quest == a_quest && row.form == a_form && SamePlugin(row.plugin, a_questPlugin) && SamePlugin(row.plugin, a_formPlugin)) {
				return true;
			}
		}
		return false;
	}

	// For the server, which knows no plugins: false when a form is one of these, by its ID in the usual load order (Skyrim.esm
	// first, Dawnguard.esm third), and the quest is none that teaches it. What it can't tell, each game does.
	[[nodiscard]] constexpr bool MayBeOf(std::uint32_t a_quest, std::uint32_t a_form)
	{
		bool taught = false;
		for (const auto& row : ROWS) {
			const std::uint32_t at = SamePlugin(row.plugin, "Dawnguard.esm") ? 0x02000000u : 0u;
			if ((at | row.form) == a_form) {
				if ((at | row.quest) == a_quest) {
					return true;
				}
				taught = true;
			}
		}
		return !taught;
	}
}
