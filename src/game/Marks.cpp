#include "game/Marks.h"

#include "DevLine.h"
#include "Numbers.h"
#include "game/MarkRules.h"

#include <charconv>
#include <format>
#include <unordered_map>
#include <utility>

namespace Marks
{
	namespace
	{
		struct Held
		{
			RE::ActorHandle handle;
			RE::ActorValue  which;
			MarkRules::Kept kept;
		};
		std::unordered_map<RE::FormID, Held> held;
		std::uint64_t                        puts = 0;

		std::optional<RE::ActorValue> Asks(const RE::EffectSetting* a_base, const RE::TESCondition& a_conditions)
		{
			for (auto item = a_conditions.head; item; item = item->next) {
				const auto& data = item->data;
				const auto  value = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(data.functionData.params[0]));
				if (MarkRules::IsMark({ .effect = static_cast<std::int32_t>(std::to_underlying(a_base->GetArchetype())),
						.function = static_cast<std::int32_t>(std::to_underlying(data.functionData.function.get())),
						.value = value,
						.ofItself = data.object.get() == RE::CONDITIONITEMOBJECT::kSelf && !data.flags.swapTarget,
						.offAtNought = !data.flags.global && MarkRules::OffAtNought(static_cast<std::int32_t>(data.flags.opCode), data.comparisonValue.f) })) {
					return static_cast<RE::ActorValue>(value);
				}
			}
			return std::nullopt;
		}

		// Which value an ability of a_actor's hides them by. The engine asks an ability's conditions again each second and takes the effect
		// off or puts it on by the answer (ActiveEffect::EvaluateConditions, +5BB470; SE +53E3E0), on a copy too. Off, it stays in the list,
		// marked so (+5BB6C0): the list loses only what is dispelled (+5D2080). So a value of 0 is found and said like any other.
		std::optional<RE::ActorValue> Which(RE::Actor* a_actor)
		{
			const auto target = a_actor->AsMagicTarget();
			const auto list = target ? target->GetActiveEffectList() : nullptr;
			if (!list) {
				return std::nullopt;
			}
			for (const auto* live : *list) {
				if (!live || !live->spell || live->spell->GetSpellType() != RE::MagicSystem::SpellType::kAbility || !live->effect || !live->effect->baseEffect) {
					continue;
				}
				const auto base = live->effect->baseEffect;
				if (const auto which = Asks(base, live->effect->conditions)) {
					return which;
				}
				if (const auto which = Asks(base, base->conditions)) {
					return which;
				}
			}
			return std::nullopt;
		}

		void Put(RE::Actor* a_actor, RE::ActorValue a_which, float a_value)
		{
			if (const auto values = a_actor->AsActorValueOwner()) {
				values->SetActorValue(a_which, Numbers::Or(a_value, 0.0f, "a value a script hides an NPC by"));
				++puts;
			}
		}

		void Back(const Held& a_held)
		{
			const auto actor = a_held.handle.get();
			const auto values = actor ? actor->AsActorValueOwner() : nullptr;
			if (const auto own = values ? a_held.kept.Back(values->GetActorValue(a_held.which)) : std::nullopt) {
				Put(actor.get(), a_held.which, *own);
			}
		}
	}

	std::optional<std::uint8_t> Of(RE::Actor* a_actor)
	{
		const auto which = a_actor && !a_actor->IsDead() ? Which(a_actor) : std::nullopt;
		const auto values = which ? a_actor->AsActorValueOwner() : nullptr;
		return values ? MarkRules::Said(values->GetActorValue(*which)) : std::nullopt;
	}

	bool Follows(std::uint32_t a_id) { return held.contains(a_id); }

	void Follow(RE::Actor* a_actor, std::optional<std::uint8_t> a_runners)
	{
		if (!a_runners) {
			LetGo(a_actor);
			return;
		}
		const auto values = a_actor ? a_actor->AsActorValueOwner() : nullptr;
		if (!values) {
			return;
		}
		auto it = held.find(a_actor->GetFormID());
		if (it == held.end()) {
			const auto which = Which(a_actor);
			if (!which) {
				return;
			}
			it = held.try_emplace(a_actor->GetFormID(), Held{ .handle = a_actor->GetHandle(), .which = *which, .kept = {} }).first;
			logs::info("NPCs: {:08X}, a copy, is seen or unseen as its runner says", a_actor->GetFormID());
		}
		if (const auto put = it->second.kept.Follow(values->GetActorValue(it->second.which), *a_runners)) {
			Put(a_actor, it->second.which, *put);
		}
	}

	void LetGo(RE::Actor* a_actor)
	{
		if (const auto it = a_actor ? held.find(a_actor->GetFormID()) : held.end(); it != held.end()) {
			Back(it->second);
			held.erase(it);
		}
	}

	void LetAllGo()
	{
		for (const auto& [id, one] : held) {
			Back(one);
		}
		held.clear();
	}

	std::string Command(std::string_view a_args)
	{
		const auto    words = DevLine::Words(a_args);
		std::uint32_t id = 0;
		const auto    end = words.empty() ? nullptr : words[0].data() + words[0].size();
		const auto    read = words.empty() ? std::from_chars_result{ nullptr, std::errc::invalid_argument } : std::from_chars(words[0].data(), end, id, 16);
		const auto    actor = read.ec == std::errc{} && read.ptr == end ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr;
		if (!actor) {
			return "error: usage: marks <form id of an actor>";
		}
		const auto which = Which(actor);
		const auto values = which ? actor->AsActorValueOwner() : nullptr;
		if (!values) {
			return std::format("mark=none puts={}", puts);
		}
		return std::format("mark={} value={:.0f} unseen={} follows={} puts={}", std::to_underlying(*which) - MarkRules::FIRST_VARIABLE + 1, values->GetActorValue(*which),
			values->GetActorValue(RE::ActorValue::kInvisibility) > 0.0f ? 1 : 0, held.contains(id) ? 1 : 0, puts);
	}
}
