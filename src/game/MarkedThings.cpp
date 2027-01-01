#include "game/MarkedThings.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/DropRules.h"
#include "game/DropSync.h"
#include "game/MadeThings.h"

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace MarkedThings
{
	namespace
	{
		using Made = DropRules::Made;

		// What a brewed poison or potion does, if it can be said.
		std::vector<Protocol::MadePart> BrewParts(const RE::TESForm* a_brew)
		{
			const auto brew = MadeThings::IsBrew(a_brew) ? a_brew->As<RE::AlchemyItem>() : nullptr;
			auto       parts = brew ? MadeThings::PartsOf(brew) : std::vector<Protocol::MadePart>{};
			if (!brew || DropRules::JudgeMade(parts, MadeThings::BrewBase(brew->IsPoison()) != nullptr, -1.0f, MadeThings::KnownInBrews) != Made::kTold) {
				parts.clear();
			}
			return parts;
		}

		// False: it has something that can't be said.
		bool ReadList(const RE::TESBoundObject* a_item, RE::ExtraDataList* a_list, Protocol::ItemMarks& a_marks)
		{
			if (const auto health = a_list->GetByType<RE::ExtraHealth>(); health && health->health > 1.0f) {
				a_marks.health = health->health;
			}
			if (const auto charge = a_list->GetByType<RE::ExtraCharge>(); charge && charge->charge >= 0.0f) {
				a_marks.charge = Numbers::Or(charge->charge, 0.0f, "an item's charge");  // a staff's and a game-made enchanted weapon's too, whose enchantment is the form's own
			}
			if (const auto ench = a_list->GetByType<RE::ExtraEnchantment>(); ench && ench->enchantment) {
				a_marks.enchantmentMax = ench->charge;
				if (!FormIds::IsRuntime(ench->enchantment->GetFormID())) {
					a_marks.enchantment = ench->enchantment->GetFormID();
				} else {
					const bool armor = a_item->Is(RE::FormType::Armor);
					a_marks.made = MadeThings::PartsOf(ench->enchantment);
					if (DropRules::JudgeMade(a_marks.made, armor || a_item->Is(RE::FormType::Weapon), a_marks.charge,
							[&](std::uint32_t a_effect) { return MadeThings::Known(a_effect, armor); }) != Made::kTold) {
						return false;
					}
				}
			}
			if (const auto poison = a_list->GetByType<RE::ExtraPoison>(); poison && poison->poison && poison->count > 0) {
				a_marks.poisonCount = (std::min<std::uint32_t>)(poison->count, 0xFFFF);
				if (!FormIds::IsRuntime(poison->poison->GetFormID())) {
					a_marks.poison = poison->poison->GetFormID();
				} else if (a_marks.poisonMade = BrewParts(poison->poison); a_marks.poisonMade.empty()) {
					return false;
				}
			}
			if (const auto soul = a_list->GetByType<RE::ExtraSoul>()) {
				a_marks.soul = static_cast<std::uint8_t>(soul->GetContainedSoul());
			}
			if (const auto text = a_list->GetExtraTextDisplayData(); text && text->IsPlayerSet() && !text->displayName.empty()) {
				std::string_view name{ text->displayName.c_str() };
				if (text->customNameLength > 0 && text->customNameLength < name.size()) {
					name = name.substr(0, text->customNameLength);  // without the temper's word
				}
				if (name.size() > Protocol::MAX_ITEM_NAME_LENGTH) {
					return false;
				}
				a_marks.name = name;
			}
			return true;
		}
	}

	std::optional<Told> Read(RE::TESBoundObject* a_item, RE::ExtraDataList* a_list)
	{
		if (!a_item || (a_list && a_list->HasQuestObjectAlias())) {
			return std::nullopt;
		}
		Told told{ .item = a_item->GetFormID() };
		if (a_list && !ReadList(a_item, a_list, told.marks)) {
			return std::nullopt;
		}
		if (FormIds::IsRuntime(told.item)) {
			const auto parts = BrewParts(a_item);
			const auto base = parts.empty() ? nullptr : MadeThings::BrewBase(a_item->As<RE::AlchemyItem>()->IsPoison());
			if (!base || !told.marks.made.empty()) {
				return std::nullopt;
			}
			told.item = base->GetFormID();
			told.marks.made = parts;
		}
		return Protocol::MarkKey(told.marks) != 0 && Protocol::MarksHold(told.marks) ? std::optional{ std::move(told) } : std::nullopt;
	}

	std::vector<Stack> In(RE::TESObjectREFR* a_ref, const Protocol::LootEntry& a_move)
	{
		std::vector<Stack> out;
		const auto         key = Protocol::MarkKey(a_move.marks);
		if (!a_ref || key == 0) {
			return out;
		}
		const auto base = RE::TESForm::LookupByID(a_move.itemId);
		const bool brew = base && base->Is(RE::FormType::AlchemyItem) && !a_move.marks.made.empty();
		const auto same = [&](RE::TESBoundObject* a_item, RE::ExtraDataList* a_list) {
			const auto told = Read(a_item, a_list);
			return told && told->item == a_move.itemId && Protocol::MarkKey(told->marks) == key;
		};
		for (const auto& [object, value] : a_ref->GetInventory([&](RE::TESBoundObject& a_object) {
				 return brew ? a_object.Is(RE::FormType::AlchemyItem) && FormIds::IsRuntime(a_object.GetFormID()) : a_object.GetFormID() == a_move.itemId;
			 })) {
			std::int64_t left = value.first;
			if (value.second && value.second->extraLists) {
				for (const auto list : *value.second->extraLists) {
					if (!list || left <= 0) {
						continue;
					}
					const auto n = (std::min)(left, static_cast<std::int64_t>((std::max)(list->GetCount(), 1)));
					left -= n;
					if (same(object, list)) {
						out.push_back({ object, list, static_cast<std::uint32_t>(n) });
					}
				}
			}
			if (brew && left > 0 && same(object, nullptr)) {
				out.push_back({ object, nullptr, static_cast<std::uint32_t>(left) });
			}
		}
		return out;
	}

	void Put(RE::TESObjectREFR* a_ref, const Protocol::LootEntry& a_move)
	{
		constexpr std::size_t   LIST_BYTES = 0x20;  // as LootSync's AddStolen
		constexpr std::uint32_t MOST = 0x7FFF;      // a stack's count is 16 bits
		const auto& marks = a_move.marks;
		auto        item = RE::TESForm::LookupByID<RE::TESBoundObject>(a_move.itemId);
		const auto  start = item ? item->As<RE::AlchemyItem>() : nullptr;
		const bool  brew = start && !marks.made.empty();

		Protocol::DroppedItem dress;  // what DropSync puts on a stack
		dress.base = a_move.itemId;
		dress.made = marks.made;
		if (!item || (!marks.made.empty() && !MadeThings::Can(dress))) {
			throw std::runtime_error("what its player made can't be made here");
		}
		if (brew) {
			const auto made = MadeThings::Brew(start, marks.made, a_move.count);
			if (!made) {
				throw std::runtime_error("what its player brewed could not be made");
			}
			item = made;
			dress.base = made->GetFormID();
			dress.made.clear();  // the form has them
		}
		dress.health = marks.health;
		dress.enchantment = marks.enchantment;
		dress.enchantmentMax = marks.enchantmentMax;
		dress.charge = Numbers::Or(marks.charge, 0.0f, "an item's charge");
		dress.poison = marks.poison;
		dress.poisonCount = marks.poisonCount;
		dress.soul = marks.soul;
		dress.name = marks.name;
		if (!marks.poisonMade.empty()) {
			const auto poison = MadeThings::Brew(MadeThings::BrewBase(true), marks.poisonMade, 1);
			if (!poison) {
				throw std::runtime_error("the poison its player brewed could not be made");
			}
			dress.poison = poison->GetFormID();
		}
		const auto owner = a_move.stolenFrom != 0 ? RE::TESForm::LookupByID(a_move.stolenFrom) : nullptr;
		const bool stolen = owner && owner->Is(RE::FormType::NPC, RE::FormType::Faction) && !FormIds::IsRuntime(a_move.stolenFrom);
		auto       onList = marks;
		if (brew) {
			onList.made.clear();
		}
		const bool listed = stolen || !onList.Plain();
		for (auto left = a_move.count; left != 0;) {
			const auto n = listed ? (std::min)(left, MOST) : left;
			RE::ExtraDataList* list = nullptr;
			if (listed) {
				const auto memory = RE::malloc(LIST_BYTES);
				if (!memory) {
					throw std::runtime_error("no memory for what tells it from a plain one");
				}
				list = std::construct_at(static_cast<RE::ExtraDataList*>(memory));
				dress.count = 1;
				DropSync::DressStack(*list, dress);
				if (n > 1) {
					list->SetCount(static_cast<std::uint16_t>(n));
				}
				if (stolen) {
					list->SetOwner(owner);
				}
			}
			ActionLog::Did("give an item to", a_ref);
			a_ref->AddObjectToContainer(item, list, static_cast<std::int32_t>(n), nullptr);
			left -= n;
		}
	}
}
