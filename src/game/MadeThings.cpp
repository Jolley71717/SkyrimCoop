#include "game/MadeThings.h"

#include "FormIds.h"
#include "Numbers.h"

#include <algorithm>
#include <unordered_set>

// Windows' headers name GetObjectA GetObject; BGSDefaultObjectManager's GetObject is meant here.
#undef GetObject

namespace MadeThings
{
	std::vector<Protocol::MadePart> PartsOf(const RE::MagicItem* a_made)
	{
		std::vector<Protocol::MadePart> parts;
		if (!a_made) {
			return parts;
		}
		using Flag = RE::EffectSetting::EffectSettingData::Flag;
		for (const auto effect : a_made->effects) {
			if (!effect || !effect->baseEffect || FormIds::IsRuntime(effect->baseEffect->GetFormID()) || effect->conditions.head) {
				return {};
			}
			const auto& flags = effect->baseEffect->data.flags;
			parts.push_back({ .effect = effect->baseEffect->GetFormID(),
				.magnitude = flags.any(Flag::kNoMagnitude) ? 0.0f : effect->effectItem.magnitude,
				.area = flags.any(Flag::kNoArea) ? 0 : effect->effectItem.area,
				.duration = flags.any(Flag::kNoDuration) ? 0 : effect->effectItem.duration });
		}
		return parts;
	}

	bool Known(RE::FormID a_effect, bool a_armor)
	{
		struct Effects
		{
			std::unordered_set<RE::FormID> weapons;
			std::unordered_set<RE::FormID> armor;
		};
		// Read once: no plugin's enchantment comes or goes while the game runs.
		static const Effects known = [] {
			Effects out;
			if (const auto data = RE::TESDataHandler::GetSingleton()) {
				for (const auto enchantment : data->GetFormArray<RE::EnchantmentItem>()) {
					if (!enchantment || FormIds::IsRuntime(enchantment->GetFormID()) || enchantment->data.spellType == RE::MagicSystem::SpellType::kStaffEnchantment) {
						continue;
					}
					auto& into = enchantment->data.castingType == RE::MagicSystem::CastingType::kConstantEffect ? out.armor : out.weapons;
					for (const auto effect : enchantment->effects) {
						if (effect && effect->baseEffect) {
							into.insert(effect->baseEffect->GetFormID());
						}
					}
				}
			}
			return out;
		}();
		return (a_armor ? known.armor : known.weapons).contains(a_effect);
	}

	bool IsBrew(const RE::TESForm* a_form)
	{
		const auto manager = RE::BGSCreatedObjectManager::GetSingleton();
		const auto brew = a_form ? a_form->As<RE::AlchemyItem>() : nullptr;
		if (!manager || !brew || !FormIds::IsRuntime(brew->GetFormID())) {
			return false;
		}
		RE::BSSpinLockGuard guard{ manager->lock };
		const auto&         made = brew->IsPoison() ? manager->poisons : manager->potions;
		const auto          it = made.find(brew->GetFormID());
		return it != made.end() && it->second.magicItem == brew;
	}

	RE::AlchemyItem* BrewBase(bool a_poison)
	{
		const auto defaults = RE::BGSDefaultObjectManager::GetSingleton();
		const auto base = defaults ? defaults->GetObject<RE::AlchemyItem>(a_poison ? RE::DefaultObjectID::kBasePoison : RE::DefaultObjectID::kBasePotion) : nullptr;
		return base && *base && !FormIds::IsRuntime((*base)->GetFormID()) && (*base)->IsPoison() == a_poison ? *base : nullptr;
	}

	bool KnownInBrews(RE::FormID a_effect)
	{
		// Read once, as Known's.
		static const std::unordered_set<RE::FormID> known = [] {
			std::unordered_set<RE::FormID> out;
			const auto                     add = [&](const RE::MagicItem* a_item) {
				if (!a_item || FormIds::IsRuntime(a_item->GetFormID())) {
					return;
				}
				for (const auto effect : a_item->effects) {
					if (effect && effect->baseEffect) {
						out.insert(effect->baseEffect->GetFormID());
					}
				}
			};
			if (const auto data = RE::TESDataHandler::GetSingleton()) {
				std::ranges::for_each(data->GetFormArray<RE::IngredientItem>(), add);
				std::ranges::for_each(data->GetFormArray<RE::AlchemyItem>(), add);
			}
			return out;
		}();
		return known.contains(a_effect);
	}

	bool IsBrew(const Protocol::DroppedItem& a_item)
	{
		const auto base = a_item.made.empty() || a_item.base == 0 ? nullptr : RE::TESForm::LookupByID(a_item.base);
		return base && base->Is(RE::FormType::AlchemyItem);
	}

	bool Can(const Protocol::DroppedItem& a_item)
	{
		if (IsBrew(a_item)) {
			return std::ranges::all_of(a_item.made, [](const Protocol::MadePart& a_part) { return KnownInBrews(a_part.effect); });
		}
		const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(a_item.base);
		const bool armor = base && base->Is(RE::FormType::Armor);
		return base && (armor || base->Is(RE::FormType::Weapon)) && std::ranges::all_of(a_item.made, [&](const Protocol::MadePart& a_part) { return Known(a_part.effect, armor); });
	}

	namespace
	{
		// False: an effect this game lacks.
		bool EffectsOf(std::span<const Protocol::MadePart> a_parts, RE::BSTArray<RE::Effect>& effects)
		{
			for (const auto& part : a_parts) {
				const auto base = RE::TESForm::LookupByID<RE::EffectSetting>(part.effect);
				if (!base) {
					return false;
				}
				auto& effect = effects.emplace_back();
				effect.effectItem.magnitude = Numbers::Or(part.magnitude, 0.0f, "the size of what a player made");
				effect.effectItem.area = part.area;
				effect.effectItem.duration = part.duration;
				effect.baseEffect = base;
			}
			return true;
		}
	}

	RE::AlchemyItem* Brew(const RE::AlchemyItem* a_base, std::span<const Protocol::MadePart> a_parts, std::uint32_t a_count)
	{
		const auto               manager = RE::BGSCreatedObjectManager::GetSingleton();
		RE::BSTArray<RE::Effect> effects;
		if (!manager || !a_base || a_parts.empty() || !EffectsOf(a_parts, effects)) {
			return nullptr;
		}
		RE::CreatedObjPtr<RE::AlchemyItem> brew;  // holds it till it is counted
		if (a_base->IsPoison()) {
			manager->AddPoison(reinterpret_cast<RE::BSTSmartPointer<RE::AlchemyItem>&>(brew), effects);
		} else {
			manager->AddPotion(brew, effects);
		}
		for (std::uint32_t i = 0; brew && i < (std::max)(a_count, 1u); ++i) {
			manager->IncrementRef(brew.get());
		}
		return brew.get();
	}

	RE::EnchantmentItem* Make(const RE::TESBoundObject* a_item, std::span<const Protocol::MadePart> a_parts)
	{
		const auto               manager = RE::BGSCreatedObjectManager::GetSingleton();
		RE::BSTArray<RE::Effect> effects;
		if (!manager || !a_item || a_parts.empty() || !EffectsOf(a_parts, effects)) {
			return nullptr;
		}
		return a_item->Is(RE::FormType::Armor) ? manager->AddArmorEnchantment(effects) : manager->AddWeaponEnchantment(effects);
	}
}
