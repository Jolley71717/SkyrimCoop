#include "game/CraftTables.h"

#include "Numbers.h"

#include <bit>
#include <cstdint>
#include <format>

namespace CraftTables
{
	namespace
	{
		using Bench = RE::TESFurniture::WorkBenchData::BenchType;
		using Smithing = RE::CraftingSubMenus::SmithingMenu;
		using Enchanting = RE::CraftingSubMenus::EnchantConstructMenu;

		std::string IdOf(const RE::TESForm* a_form)
		{
			return a_form ? std::format("{:08X}", a_form->GetFormID()) : std::string{ "none" };
		}

		std::string IdOf(const RE::InventoryEntryData* a_entry)
		{
			return IdOf(a_entry ? static_cast<const RE::TESForm*>(a_entry->object) : nullptr);
		}

		// at= the entry the selection is on, chosen= the one A has chosen (X asks about that one alone,
		// +920C30; SE +86CA10), health= what it has, makes= what it would have.
		std::string Smith(const Smithing& a_menu)
		{
			// The library calls the first member of an entry a form: it is the entry of the bag (+9217E0 puts it there, +9228D0 reads the item and
			// its extras of it). The two at 20 and 24 are floats, how good the item is and would be, and X wants a whole step between them.
			const auto entry = [&](std::uint32_t a_index) { return a_index < a_menu.recipes.size() ? &a_menu.recipes[a_index] : nullptr; };
			const auto item = [](const Smithing::SmithingItemEntry* a_entry) { return a_entry ? reinterpret_cast<const RE::InventoryEntryData*>(a_entry->item) : nullptr; };
			const auto at = entry(a_menu.currentIndex);
			const auto chosen = entry(static_cast<std::uint32_t>(a_menu.selectedIndex));
			const bool better = at && std::bit_cast<float>(at->unk24) - std::bit_cast<float>(at->unk20) >= 1.0f;
			const bool parts = at && at->unk28 != std::byte{ 0 };
			const bool perks = at && at->unk29 != std::byte{ 0 };
			return std::format("table=smithing entries={} at={} chosen={} health={:.2f} makes={:.2f} better={} parts={} perks={} can={}", a_menu.recipes.size(), IdOf(item(at)),
				IdOf(item(chosen)), at ? Numbers::Or(at->unk18, 0.0f, "table.health") : 0.0f, at ? Numbers::Or(at->unk1C, 0.0f, "table.makes") : 0.0f, better ? 1 : 0,
				parts ? 1 : 0, perks ? 1 : 0, chosen && chosen == at && better && parts && perks ? 1 : 0);
		}

		const char* CategoryName(std::uint32_t a_category)
		{
			switch (a_category) {  // the order of the menu's own list (+91B010), not that of the library's Category
			case Enchanting::FilterTypes::kDisenchant:
				return "disenchant";
			case Enchanting::FilterTypes::kDivider:
				return "divider";
			case Enchanting::FilterTypes::kItem:
				return "item";
			case Enchanting::FilterTypes::kEnchantment:
				return "enchantment";
			case Enchanting::FilterTypes::kSoulGem:
				return "soulgem";
			default:
				return "?";
			}
		}

		// category= the one of the list at the left, at= the entry the selection is on in the list beside it, known= the enchantments listed,
		// then what is chosen. can= X asks whether to make it (+923350; SE +86EE80).
		std::string Enchant(const Enchanting& a_menu)
		{
			using Flag = Enchanting::FilterFlag;
			const auto effect = [](const Enchanting::CategoryListEntry& a_entry) { return a_entry.filterFlag.any(Flag::EffectWeapon, Flag::EffectArmor); };
			std::size_t known = 0;
			for (const auto& entry : a_menu.listEntries) {
				known += entry && effect(*entry) ? 1 : 0;
			}
			std::string at = "none";
			bool        open = false;
			if (a_menu.hasHighlightedEntry && a_menu.highlightIndex < a_menu.listEntries.size()) {
				if (const auto entry = a_menu.listEntries[a_menu.highlightIndex].get()) {
					at = effect(*entry) ? IdOf(static_cast<const Enchanting::EnchantmentEntry*>(entry)->data) : IdOf(static_cast<const Enchanting::ItemChangeEntry*>(entry)->data);
					open = entry->enabled;
				}
			}
			const auto& chosen = a_menu.selected;
			const auto  first = chosen.effects.empty() ? nullptr : chosen.effects[0].get();
			const auto  category = static_cast<std::uint32_t>(a_menu.currentCategory.underlying());
			const bool  can = chosen.item && chosen.soulGem && first && category != Enchanting::FilterTypes::kDisenchant && !a_menu.sliderShown;
			const auto  name = a_menu.customName.c_str();
			return std::format("table=enchanting entries={} known={} category={} at={} enabled={} item={} gem={} effects={} effect={} strength={:.2f} cost={:.2f} charge={:.0f} slider={} can={} name={}",
				a_menu.listEntries.size(), known, CategoryName(category), at, open ? 1 : 0, chosen.item ? IdOf(chosen.item->data) : "none",
				chosen.soulGem ? IdOf(chosen.soulGem->data) : "none", chosen.effects.size(), first ? IdOf(first->data) : "none",
				first ? Numbers::Or(first->magnitude, 0.0f, "table.strength") : 0.0f, Numbers::Or(a_menu.enchantmentCost, 0.0f, "table.cost"),
				Numbers::Or(a_menu.chargeAmount, 0.0f, "table.charge"), a_menu.sliderShown ? 1 : 0, can ? 1 : 0, name && *name ? name : "none");
		}
	}

	std::string Describe()
	{
		const auto ui = RE::UI::GetSingleton();
		const auto map = RE::ControlMap::GetSingleton();
		if (!ui || !map) {
			return "error: no UI";
		}
		// typing= a text field takes the keyboard (the enchanter's, for an item's name).
		const auto typing = std::format(" typing={}", map->GetRuntimeData().textEntryCount != 0 ? 1 : 0);
		const auto menu = ui->IsMenuOpen(RE::CraftingMenu::MENU_NAME) ? ui->GetMenu<RE::CraftingMenu>() : RE::GPtr<RE::CraftingMenu>{};
		const auto sub = menu ? menu->GetCraftingSubMenu() : nullptr;
		if (!sub || !sub->furniture) {
			return "table=none" + typing;
		}
		// The menu makes its inner one by the bench's kind (+9161C0; SE +862C80).
		switch (sub->furniture->workBenchData.benchType.get()) {
		case Bench::kSmithingWeapon:
		case Bench::kSmithingArmor:
			return Smith(*static_cast<const Smithing*>(sub)) + typing;
		case Bench::kEnchanting:
		case Bench::kEnchantingExperiment:
			return Enchant(*static_cast<const Enchanting*>(sub)) + typing;
		default:
			return "table=other" + typing;
		}
	}
}
