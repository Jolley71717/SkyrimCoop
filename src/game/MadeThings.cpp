#include "game/MadeThings.h"

#include "FormIds.h"
#include "Numbers.h"

#include <algorithm>
#include <unordered_set>

namespace MadeThings
{
	std::vector<Protocol::MadePart> PartsOf(const RE::EnchantmentItem* a_enchantment)
	{
		std::vector<Protocol::MadePart> parts;
		if (!a_enchantment) {
			return parts;
		}
		using Flag = RE::EffectSetting::EffectSettingData::Flag;
		for (const auto effect : a_enchantment->effects) {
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

	bool Can(const Protocol::DroppedItem& a_item)
	{
		const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(a_item.base);
		const bool armor = base && base->Is(RE::FormType::Armor);
		return base && (armor || base->Is(RE::FormType::Weapon)) && std::ranges::all_of(a_item.made, [&](const Protocol::MadePart& a_part) { return Known(a_part.effect, armor); });
	}

	RE::EnchantmentItem* Make(const RE::TESBoundObject* a_item, std::span<const Protocol::MadePart> a_parts)
	{
		const auto manager = RE::BGSCreatedObjectManager::GetSingleton();
		if (!manager || !a_item || a_parts.empty()) {
			return nullptr;
		}
		RE::BSTArray<RE::Effect> effects;
		for (const auto& part : a_parts) {
			const auto base = RE::TESForm::LookupByID<RE::EffectSetting>(part.effect);
			if (!base) {
				return nullptr;
			}
			auto& effect = effects.emplace_back();
			effect.effectItem.magnitude = Numbers::Or(part.magnitude, 0.0f, "an enchantment's size");
			effect.effectItem.area = part.area;
			effect.effectItem.duration = part.duration;
			effect.baseEffect = base;
		}
		return a_item->Is(RE::FormType::Armor) ? manager->AddArmorEnchantment(effects) : manager->AddWeaponEnchantment(effects);
	}
}
