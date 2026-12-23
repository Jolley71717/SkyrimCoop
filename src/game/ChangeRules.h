#pragma once

#include <chrono>
#include <cstdint>
#include <string_view>
#include <utility>

// Changed targets (docs/DESIGN.md, "Changed targets"): the rules, free of the game. The game's side is src/game/Changes.cpp;
// tests/ChangeTests.cpp.
namespace ChangeRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// How long after an effect took hold a disable of its target is that effect's script's doing (it runs a few frames later,
	// more when the script machine is busy).
	inline constexpr auto TOUCH_LASTS = 5s;
	// How long our player's effect waits for its target to be ours.
	inline constexpr auto TAKE_WAIT = 3s;

	// A script's property that names a creature or a kind of body: its effect makes its target into one.
	[[nodiscard]] constexpr bool NamesCreature(std::string_view a_type)
	{
		constexpr std::string_view NAMES[] = { "actorbase", "leveledactor", "race" };
		const auto                 same = [](std::string_view a_one, std::string_view a_lower) {
			if (a_one.size() != a_lower.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a_one.size(); ++i) {
				const char c = a_one[i] >= 'A' && a_one[i] <= 'Z' ? static_cast<char>(a_one[i] + 32) : a_one[i];
				if (c != a_lower[i]) {
					return false;
				}
			}
			return true;
		};
		for (const auto name : NAMES) {
			if (same(a_type, name)) {
				return true;
			}
		}
		return false;
	}

	// A real NPC of ours out of the world while another game's script has it changed: disabled by us and enabled again by us,
	// and only then. One our own game disabled is not ours to show, and one our own game showed again is not hidden twice.
	class Hidden
	{
	public:
		enum class Do : std::uint8_t
		{
			kNothing,
			kHide,
			kShow,
		};

		// a_word: the session has it changed; a_here: it stands in our loaded world; a_disabled: as the engine has it.
		[[nodiscard]] Do Look(bool a_word, bool a_here, bool a_disabled)
		{
			if (!a_word) {
				left = false;
				return Out(a_disabled);
			}
			if (ours && !a_disabled) {
				ours = false;
				left = true;
			}
			if (ours || left || !a_here || a_disabled) {
				return Do::kNothing;
			}
			ours = true;
			return Do::kHide;
		}

		// Before a save, a load, and as the session ends: back in the world, to be hidden anew by the next Look, if any.
		[[nodiscard]] Do Out(bool a_disabled) { return std::exchange(ours, false) && a_disabled ? Do::kShow : Do::kNothing; }

		[[nodiscard]] bool Ours() const { return ours; }

	private:
		bool ours = false;
		bool left = false;
	};
}
