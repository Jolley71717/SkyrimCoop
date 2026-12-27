#pragma once

#include "Protocol.h"

#include <span>
#include <vector>

// Enchantments players make at a table, by what they do (docs/DESIGN.md, "Dropped items"). Each is a form its own game made
// as it ran (its ID says nothing in another), so another game makes one that does the same with the game's own maker. On the main thread, never
// while a load runs, and with no lock on the item's extras held.
namespace MadeThings
{
	// What a_enchantment does, in its order. What an effect has no use for (a strength, an area or a time its own form rules out) is
	// 0, as the maker compares it. Empty: nothing that can be said (an effect with no form, or with conditions, which the maker drops: it would
	// make another each time).
	[[nodiscard]] std::vector<Protocol::MadePart> PartsOf(const RE::EnchantmentItem* a_enchantment);

	// Whether an enchantment of the loaded plugins has that effect on armor, or on weapons.
	[[nodiscard]] bool Known(RE::FormID a_effect, bool a_armor);

	// Whether this game can make a dropped item's: a weapon or armor, and each effect one it knows on such.
	[[nodiscard]] bool Can(const Protocol::DroppedItem& a_item);

	// The enchantment that does a_parts, for one item: the game's maker finds the one there is, or makes it, and counts who has it
	// (+63F130, ID 36165, weapons; +63F1D0, ID 36166, armor; SE IDs 35263, 35264). So it is called once for each item given, and never taken off
	// again, as the game itself never does (+63F3D0, ID 36169, frees it at once although another item has it). It must not be kept
	// past a load, which may make the form anew. Null: an effect this game lacks.
	[[nodiscard]] RE::EnchantmentItem* Make(const RE::TESBoundObject* a_item, std::span<const Protocol::MadePart> a_parts);
}
