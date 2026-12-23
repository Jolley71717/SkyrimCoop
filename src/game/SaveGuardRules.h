#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Which save a death loads (src/game/SaveGuard.h). The game's own reload after a death, both ways (the timed one in the
// player's update, +7600F0, and the box's Reload button, +7544B0), loads the save manager's last file name with no look
// at whose save it is (+624DE0; the queued load +625850 reads the same name). That name is the last file saved or
// loaded, but the save list's fill (+624B40, run by the load menu, the main menu's Continue and others) sets it to the
// newest save of ANY character: a joiner who made its character with a new game, or opened the load menu, and then
// died, loaded another character's save. A death loads only a save of the character playing; with none, the game goes
// to the main menu, as its own box's Main Menu button does. No game here: tests/SaveGuardTests.cpp.
namespace SaveGuardRules
{
	// A save of the engine's list (BGSSaveLoadFileEntry: its fileName, its characterID +0x6C).
	struct Save
	{
		std::string_view name;
		std::uint32_t    character = 0;
	};

	enum class Pick
	{
		kKeep,     // the last file is this character's (or whose it is cannot be told): the game's load as it is
		kNewest,   // the last file is another's: this character's newest save instead
		kNone,     // no save of this character: no load, the main menu
	};

	struct Choice
	{
		Pick        pick = Pick::kKeep;
		std::size_t index = 0;  // kNewest: its place in the list
		bool        lastListed = false;  // the last file is in the list
		std::uint32_t lastCharacter = 0; // whose it is (when listed)
		// No character id here (0), and the last file has none either: as far as can be told, this character's. The game gives a
		// character its id when the race menu names it; one played from the main menu's starting coc (the rig's) never had
		// one, and its saves carry 0 too.
		bool bothUnnamed = false;
	};

	// Save names are file names: Windows does not tell case apart.
	[[nodiscard]] constexpr bool SameName(std::string_view a_one, std::string_view a_other)
	{
		if (a_one.size() != a_other.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a_one.size(); ++i) {
			auto l = a_one[i];
			auto r = a_other[i];
			if (l >= 'A' && l <= 'Z') {
				l = static_cast<char>(l - 'A' + 'a');
			}
			if (r >= 'A' && r <= 'Z') {
				r = static_cast<char>(r - 'A' + 'a');
			}
			if (l != r) {
				return false;
			}
		}
		return true;
	}

	// A save's name as SKSE says it as it is loaded may have the file's ending, which the engine's list has not.
	[[nodiscard]] constexpr bool SameSave(std::string_view a_listed, std::string_view a_loaded)
	{
		constexpr std::string_view ENDING = ".ess";
		if (a_loaded.size() > ENDING.size() && SameName(a_loaded.substr(a_loaded.size() - ENDING.size()), ENDING)) {
			a_loaded.remove_suffix(ENDING.size());
		}
		return SameName(a_listed, a_loaded);
	}

	// a_saves: the engine's list, oldest first (the fill takes its last as the newest, +624B40). a_character: the
	// character playing (the manager's currentCharacterID, +0xD0); 0 is none known, and the game's load is kept.
	[[nodiscard]] constexpr Choice ForDeath(std::span<const Save> a_saves, std::string_view a_last, std::uint32_t a_character)
	{
		Choice choice;
		for (const auto& save : a_saves) {
			if (!a_last.empty() && SameName(save.name, a_last)) {
				choice.lastListed = true;
				choice.lastCharacter = save.character;
			}
		}
		if (a_character == 0) {
			choice.bothUnnamed = choice.lastListed && choice.lastCharacter == 0;
			return choice;
		}
		if (choice.lastListed && choice.lastCharacter == a_character) {
			return choice;
		}
		for (std::size_t i = a_saves.size(); i-- > 0;) {
			if (a_saves[i].character == a_character) {
				choice.pick = Pick::kNewest;
				choice.index = i;
				return choice;
			}
		}
		choice.pick = Pick::kNone;
		return choice;
	}
}
