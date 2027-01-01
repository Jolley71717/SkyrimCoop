#pragma once

#include "Protocol.h"

#include <span>
#include <vector>

// Enchantments players make at a table, and potions and poisons they brew, by what they do (docs/DESIGN.md, "Dropped items"). Each is a form its own game made
// as it ran (its ID says nothing in another), so another game makes one that does the same with the game's own maker. On the main thread, never
// while a load runs, and with no lock on the item's extras held.
namespace MadeThings
{
	// What a_made does, in its order. What an effect has no use for (a strength, an area or a time its own form rules out) is
	// 0, as the maker compares it. Empty: nothing that can be said (an effect with no form, or with conditions, which the maker drops: it would
	// make another each time).
	[[nodiscard]] std::vector<Protocol::MadePart> PartsOf(const RE::MagicItem* a_made);

	// Whether an enchantment of the loaded plugins has that effect on armor, or on weapons.
	[[nodiscard]] bool Known(RE::FormID a_effect, bool a_armor);

	// A potion or poison its player brewed: one the game's own maker of them holds (+63F270, +63F320), not any other form made as the
	// game ran (a mod's, whose name and look no effects would say).
	[[nodiscard]] bool IsBrew(const RE::TESForm* a_form);

	// The plugin's form every game starts a brew from (+640180: default objects 200 and 201 of 1.7.104): in the place of the brew's own
	// where an item is told of or saved. Null: none, or none of a plugin's.
	[[nodiscard]] RE::AlchemyItem* BrewBase(bool a_poison);

	// Whether an ingredient, potion or poison of the loaded plugins has that effect.
	[[nodiscard]] bool KnownInBrews(RE::FormID a_effect);

	// Whether a dropped item is a brew: a potion's or a poison's base, and what it does.
	[[nodiscard]] bool IsBrew(const Protocol::DroppedItem& a_item);

	// The brew that does a_parts, a poison when a_base is one: the one there is, or a new one, as the alchemy table makes it (+63F270, ID 36167;
	// +63F320, ID 36168; SE IDs 35265, 35266). The table counts one holder for each potion it hands over (+63F540, ID 36170, in +91FAB0),
	// drinking one takes one off (+6D5890) and the last frees the form, so a_count are counted here, and never taken off again but by the game.
	// Null: an effect this game lacks.
	[[nodiscard]] RE::AlchemyItem* Brew(const RE::AlchemyItem* a_base, std::span<const Protocol::MadePart> a_parts, std::uint32_t a_count);

	// Whether this game can make a dropped item's: a weapon or armor, or a brew, and each effect one it knows on such.
	[[nodiscard]] bool Can(const Protocol::DroppedItem& a_item);

	// The enchantment that does a_parts, for one item: the game's maker finds the one there is, or makes it, and counts who has it
	// (+63F130, ID 36165, weapons; +63F1D0, ID 36166, armor; SE IDs 35263, 35264). So it is called once for each item given, and never taken off
	// again, as the game itself never does (+63F3D0, ID 36169, frees it at once although another item has it). It must not be kept
	// past a load, which may make the form anew. Null: an effect this game lacks.
	[[nodiscard]] RE::EnchantmentItem* Make(const RE::TESBoundObject* a_item, std::span<const Protocol::MadePart> a_parts);
}
