#pragma once

#include "Protocol.h"

#include <cstdint>
#include <optional>
#include <vector>

// What tells an item in a holder from a plain one of its base, as the session's moves say it (LootEntry::marks): temper,
// enchantment, poison, soul, name, and what its player made or brewed by what it does. On the main thread, never while a load runs.
namespace MarkedThings
{
	// An item as a move names it: a brew goes by the plugin's base of it, and its effects.
	struct Told
	{
		RE::FormID          item = 0;
		Protocol::ItemMarks marks;
	};

	// Nothing: a plain one, one a quest holds, or one that can't be said whole (an effect no plugin has on such a thing, one past
	// what is given, a name or look a mod made as the game ran): that stays its player's. a_list none: the ones without extras.
	[[nodiscard]] std::optional<Told> Read(RE::TESBoundObject* a_item, RE::ExtraDataList* a_list);

	struct Stack
	{
		RE::TESBoundObject* item = nullptr;
		RE::ExtraDataList*  list = nullptr;  // none: the ones without extras
		std::uint32_t       count = 0;
	};

	// The stacks in a_ref that are what a marked move names (Protocol::MarkKey). Good until its inventory changes.
	[[nodiscard]] std::vector<Stack> In(RE::TESObjectREFR* a_ref, const Protocol::LootEntry& a_move);

	// The same thing made here, into a_ref. Throws when this game can't make it: never a plain one in its place.
	void Put(RE::TESObjectREFR* a_ref, const Protocol::LootEntry& a_move);
}
