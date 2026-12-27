#include "game/Minds.h"

#include "DevLine.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/Effects.h"
#include "game/HookTarget.h"
#include "game/MindRules.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"

#include <Windows.h>

#include <charconv>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>

static_assert(MindRules::AV_AGGRESSION == std::to_underlying(RE::ActorValue::kAggression));
static_assert(MindRules::AV_CONFIDENCE == std::to_underlying(RE::ActorValue::kConfidence));
static_assert(MindRules::AV_PARALYSIS == std::to_underlying(RE::ActorValue::kParalysis));
static_assert(EffectRules::kCalm == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kCalm));
static_assert(EffectRules::kDemoralize == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kDemoralize));
static_assert(EffectRules::kFrenzy == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kFrenzy));
static_assert(EffectRules::kTurnUndead == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kTurnUndead));
static_assert(EffectRules::kRally == std::to_underlying(RE::EffectArchetypes::ArchetypeID::kRally));

namespace Minds
{
	namespace
	{
		using Clock = MindRules::Clock;
		using namespace std::chrono_literals;

		// The NPCs are looked at this often (a few dozen lists of a few effects each).
		constexpr auto LOOK_EVERY = 200ms;

		bool                                       active = false;
		std::uint32_t                              ourId = 0;
		std::map<Protocol::NpcKey, MindRules::Npc> npcs;
		Clock::time_point                          nextLook{};

		struct Counts
		{
			std::uint64_t said = 0, lastSaid = 0, heard = 0, heardLast = 0;
			std::uint64_t put = 0, putOurs = 0, refused = 0, noItem = 0, notMind = 0, retimed = 0, ended = 0, takenOver = 0;
		};
		Counts counts;

		// ---- the engine's check of an effect about to be put on ----
		//
		// MagicTarget's making of an effect (AE +5D30D0, SE +554700) first asks AddTargetData::CheckAddEffect (AE +5D1C10,
		// SE +5535C0): the magic effect's conditions (the target the subject, the caster the target), what resists it, and
		// for a calm, a fear, a fury the level it works up to. Of an effect that holds in the NPC's own game already all
		// of that was asked there; asked again here of a stand-in, or of nobody, it would fail or be rolled anew.
		using CheckFn = bool (*)(RE::MagicTarget::AddTargetData*, RE::ActiveEffectFactory::CheckTargetArgs*, float);
		using ConditionsFn = bool (*)(RE::EffectSetting*, RE::TESObjectREFR*, RE::TESObjectREFR*);
		CheckFn           nextCheck = nullptr;
		ConditionsFn      nextConditions = nullptr;
		thread_local bool sure = false;  // this thread puts on one that holds already
		thread_local bool met = false;   // ... one whose conditions its caster's game asked

		bool Check(RE::MagicTarget::AddTargetData* a_data, RE::ActiveEffectFactory::CheckTargetArgs* a_args, float a_resistance)
		{
			return sure || nextCheck(a_data, a_args, a_resistance);
		}

		bool Conditions(RE::EffectSetting* a_base, RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_caster)
		{
			return met || nextConditions(a_base, a_target, a_caster);
		}

		// What the call at a_site calls now, when that is a_expected or another plugin's hook of the same call; 0: neither.
		std::uintptr_t CalledAt(std::uintptr_t a_site, std::uintptr_t a_expected)
		{
			std::uint8_t code[5]{};
			std::memcpy(code, reinterpret_cast<const void*>(a_site), sizeof(code));
			const auto               target = HookTarget::CallTarget(a_site, code);
			MEMORY_BASIC_INFORMATION info{};
			const bool               queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
			const bool               inGame = queried && info.AllocationBase == ::GetModuleHandleW(nullptr);
			const auto verdict = HookTarget::JudgeCall(target, a_expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
			return verdict == HookTarget::CallVerdict::kNotTheCall ? 0 : target;
		}

		// ---- an actor's effects ----

		std::int32_t KindOf(const RE::EffectSetting* a_base) { return static_cast<std::int32_t>(std::to_underlying(a_base->GetArchetype())); }
		std::int32_t ValueOf(const RE::EffectSetting* a_base) { return static_cast<std::int32_t>(std::to_underlying(a_base->data.primaryAV)); }

		const RE::EffectSetting* BaseOf(std::uint32_t a_id)
		{
			const auto form = RE::TESForm::LookupByID(a_id);
			return form ? form->As<RE::EffectSetting>() : nullptr;
		}

		bool Paralyses(const Protocol::MindEffect& a_effect)
		{
			const auto base = BaseOf(a_effect.base);
			return base && MindRules::Paralyses(KindOf(base), ValueOf(base));
		}

		// A live effect as the session says it (none: not one of the mind, over, or of a magic effect no other game has).
		std::optional<Protocol::MindEffect> Said(const RE::ActiveEffect* a_effect)
		{
			using Flag = RE::ActiveEffect::Flag;
			const auto item = a_effect ? a_effect->spell : nullptr;
			const auto part = a_effect ? a_effect->effect : nullptr;
			const auto base = part ? part->baseEffect : nullptr;
			if (!item || !base || a_effect->flags.any(Flag::kDispelled, Flag::kInactive) || FormIds::IsRuntime(base->GetFormID()) ||
				!MindRules::Carried(KindOf(base), ValueOf(base), a_effect->duration, item->GetCastingType() == RE::MagicSystem::CastingType::kConstantEffect)) {
				return std::nullopt;
			}
			Protocol::MindEffect out;
			out.base = base->GetFormID();
			for (std::uint32_t i = 0; i < item->effects.size() && i <= 0xFF && !FormIds::IsRuntime(item->GetFormID()); ++i) {
				if (item->effects[i] == part) {
					out.item = item->GetFormID();
					out.index = static_cast<std::uint8_t>(i);
				}
			}
			const float amount = MindRules::LevelCapped(KindOf(base)) ? part->effectItem.magnitude : std::fabs(a_effect->magnitude);
			out.magnitude = Protocol::IsEffectAmount(amount) ? amount : 0.0f;
			out.area = (std::min)(part->effectItem.area, Protocol::MAX_EFFECT_AREA);
			out.type = (std::min)(static_cast<std::uint8_t>(std::to_underlying(item->GetSpellType())), Protocol::MAX_SPELL_TYPE);
			out.casting = (std::min)(static_cast<std::uint8_t>(std::to_underlying(item->GetCastingType())), Protocol::MAX_CASTING_TYPE);
			out.castingSource = (std::min)(static_cast<std::uint8_t>(std::to_underlying(a_effect->castingSource)), Protocol::MAX_CASTING_SOURCE);
			out.seconds = a_effect->duration;
			out.left = std::clamp(a_effect->duration - a_effect->elapsedSeconds, 0.0f, a_effect->duration);
			if (const auto caster = a_effect->caster.get()) {
				out.caster = caster->IsPlayerRef() ? ourId : RemotePlayers::PlayerOf(caster.get());
			}
			return out.left > 0.0f && Protocol::MindEffectHolds(out) ? std::optional{ out } : std::nullopt;
		}

		template <class Do>
		void Each(RE::Actor* a_actor, Do&& a_do)
		{
			const auto target = a_actor->AsMagicTarget();
			const auto list = target ? target->GetActiveEffectList() : nullptr;
			if (!list) {
				return;
			}
			for (auto* effect : *list) {
				if (effect) {
					a_do(effect);
				}
			}
		}

		std::vector<Protocol::MindEffect> Read(RE::Actor* a_actor)
		{
			std::vector<Protocol::MindEffect> out;
			Each(a_actor, [&](RE::ActiveEffect* a_effect) {
				if (const auto said = Said(a_effect)) {
					out.push_back(*said);
				}
			});
			return MindRules::Once(std::move(out));
		}

		// The live one of a_actor's that a_id names (the one with the most time left).
		RE::ActiveEffect* Live(RE::Actor* a_actor, const MindRules::Id& a_id)
		{
			RE::ActiveEffect* found = nullptr;
			float             most = 0.0f;
			Each(a_actor, [&](RE::ActiveEffect* a_effect) {
				if (const auto said = Said(a_effect); said && MindRules::IdOf(*said) == a_id && said->left > most) {
					found = a_effect;
					most = said->left;
				}
			});
			return found;
		}

		void SetTime(RE::ActiveEffect* a_effect, float a_seconds, float a_left)
		{
			a_effect->duration = Numbers::Or(a_seconds, a_effect->duration, "an effect's time");
			a_effect->elapsedSeconds = Numbers::Or((std::max)(0.0f, a_seconds - a_left), a_effect->elapsedSeconds, "an effect's time gone");
		}

		// The effect as this game may hold it, by its own data (MindRules::Bounded); none with a_known false: no such item or
		// magic effect here.
		std::optional<Protocol::MindEffect> Bound(const Protocol::MindEffect& a_effect, bool& a_known)
		{
			MindRules::Own own;
			const auto     base = BaseOf(a_effect.base);
			a_known = base != nullptr;
			if (!base) {
				return std::nullopt;
			}
			if (a_effect.item != 0) {
				const auto [item, part] = Effects::ItemOf(a_effect);
				a_known = item && part && part->baseEffect == base;
				if (!a_known) {
					return std::nullopt;
				}
				own = { .always = item->GetCastingType() == RE::MagicSystem::CastingType::kConstantEffect,
					.magnitude = part->effectItem.magnitude,
					.seconds = static_cast<float>(part->effectItem.duration) };
			} else {
				own = { .always = a_effect.casting == std::to_underlying(RE::MagicSystem::CastingType::kConstantEffect), .magnitude = a_effect.magnitude, .seconds = (std::min)(a_effect.seconds, MindRules::MADE_SECONDS) };
			}
			own.archetype = KindOf(base);
			own.value = ValueOf(base);
			own.strengthless = base->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kNoMagnitude);
			return MindRules::Bounded(a_effect, own);
		}

		std::vector<Protocol::MindEffect> Bound(const std::vector<Protocol::MindEffect>& a_effects)
		{
			std::vector<Protocol::MindEffect> out;
			for (const auto& effect : a_effects) {
				bool known = false;
				if (auto bound = Bound(effect, known)) {
					out.push_back(std::move(*bound));
				}
			}
			return out;
		}

		enum class PutResult
		{
			kPut,
			kNoItem,   // this game has no such item
			kRefused,  // the engine did not take it
		};

		// Puts one that holds in the NPC's own game on its actor here, by the engine's own making of an effect (AE +5D30D0,
		// SE +554700), without what MagicTarget::AddTarget and Character's do around it, which was all done once where it was
		// cast: a hostile spell's alarm and hit event (AE +6D7B90), its absorption and its caster's skill use (AE +5D1DA0).
		PutResult Put(RE::Actor* a_actor, const Protocol::MindEffect& a_effect)
		{
			using MakeFn = bool (*)(RE::MagicTarget*, RE::MagicTarget::AddTargetData&);
			static const REL::Relocation<MakeFn> make{ REL::RelocationID(33763, 34547) };  // +5D30D0; SE +554700
			const auto                           target = a_actor->AsMagicTarget();
			const auto [item, part] = Effects::ItemOf(a_effect);
			if (!item || !target || part->baseEffect->GetFormID() != a_effect.base) {
				return PutResult::kNoItem;
			}
			RE::NiPointer<RE::Actor> caster;
			if (a_effect.caster == ourId) {
				caster.reset(RE::PlayerCharacter::GetSingleton());
			} else if (a_effect.caster != 0) {
				caster = RemotePlayers::StandInOf(a_effect.caster);
			}
			RE::MagicTarget::AddTargetData data{};
			data.caster = caster.get();
			data.magicItem = item;
			data.effect = part;
			data.explosionPoint = a_actor->GetPosition();
			data.magnitude = Numbers::Or(a_effect.magnitude, 0.0f, "an effect's size");
			data.power = 1.0f;
			data.castingSource = static_cast<RE::MagicSystem::CastingSource>(a_effect.castingSource);
			sure = true;
			const bool made = make(target, data);
			sure = false;
			// The newest one of it: just made, so not started yet (the engine starts it as it next updates the actor).
			RE::ActiveEffect* live = nullptr;
			Each(a_actor, [&](RE::ActiveEffect* a_active) {
				if (a_active->spell == item && a_active->effect == part && a_active->flags.none(RE::ActiveEffect::Flag::kDispelled) &&
					(!live || a_active->elapsedSeconds < live->elapsedSeconds)) {
					live = a_active;
				}
			});
			if (!made || !live) {
				return PutResult::kRefused;
			}
			SetTime(live, a_effect.seconds, a_effect.left);
			if (!MindRules::LevelCapped(KindOf(part->baseEffect))) {
				live->magnitude = std::copysign(a_effect.magnitude, live->magnitude);
			}
			// Its own conditions are its runner's to ask (each second, ActiveEffect::EvaluateConditions, +5BB470; SE +53E3E0,
			// which asks none of one marked so): one that stops holding there is ended here by the runner's word.
			live->conditionStatus = RE::ActiveEffect::ConditionStatus::kNA;
			return PutResult::kPut;
		}

		// What the session's word asks of this game's actor, done.
		void Do(RE::Actor* a_actor, MindRules::Npc& a_npc, const MindRules::Plan& a_plan, bool a_runs, Clock::time_point a_now)
		{
			for (const auto& id : a_plan.end) {
				if (const auto live = Live(a_actor, id)) {
					live->Dispel(true);
					++counts.ended;
				}
			}
			for (const auto& effect : a_plan.retime) {
				if (const auto live = Live(a_actor, MindRules::IdOf(effect))) {
					SetTime(live, effect.seconds, effect.left);
					++counts.retimed;
				}
			}
			if (a_plan.put.empty() || !nextCheck || a_npc.tries >= MindRules::MAX_TRIES || a_now < a_npc.nextTry) {
				return;
			}
			++a_npc.tries;
			a_npc.nextTry = a_now + MindRules::TRY_EVERY;
			for (const auto& effect : a_plan.put) {
				const auto result = Put(a_actor, effect);
				switch (result) {
				case PutResult::kPut:
					++(a_runs ? counts.putOurs : counts.put);
					logs::info("Minds: {:08X} {} {:08X} #{} of player {} on, {:.0f} s left of {:.0f}", a_actor->GetFormID(), a_runs ? "runs here now with" : "(a copy) has", effect.base,
						effect.index, effect.caster, effect.left, effect.seconds);
					break;
				case PutResult::kNoItem:
					++counts.noItem;
					break;
				case PutResult::kRefused:
					++counts.refused;
					break;
				}
			}
		}

		bool Usable(RE::Actor* a_actor) { return a_actor && !a_actor->IsPlayerRef() && !a_actor->IsDisabled() && a_actor->Is3DLoaded() && !a_actor->IsDead(); }
	}

	ConditionsMet::ConditionsMet(bool a_met) :
		before(met)
	{
		met = a_met;
	}

	ConditionsMet::~ConditionsMet() { met = before; }

	void Install()
	{
		if (nextCheck) {
			return;
		}
		const auto make = REL::RelocationID(33763, 34547).address();        // +5D30D0; SE +554700
		const auto check = REL::RelocationID(33741, 34525).address();       // +5D1C10; SE +5535C0
		const auto conditions = REL::RelocationID(11013, 11085).address();  // +14B890; SE +FBC60
		const auto checkSite = make + (REL::Module::IsSE() ? 0xDB : 0xF1);  // the call at +5D31C1; SE +5547DB
		const auto conditionsSite = check + 0x85;                           // the call at +5D1C95; SE +553645
		const auto checkNow = CalledAt(checkSite, check);
		const auto conditionsNow = CalledAt(conditionsSite, conditions);
		if (!checkNow || !conditionsNow) {
			logs::warn("Minds: the game's check of a magic effect is not as it should be: not hooked, a calm, a fear or a fury ends as its NPC changes hands");
			return;
		}
		nextConditions = reinterpret_cast<ConditionsFn>(conditionsNow);
		SKSE::GetTrampoline().write_call<5>(conditionsSite, &Conditions);
		nextCheck = reinterpret_cast<CheckFn>(checkNow);
		SKSE::GetTrampoline().write_call<5>(checkSite, &Check);
		logs::info("Minds: hooked the check of a magic effect about to take hold");
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
		active = true;
	}

	void Clear()
	{
		active = false;
		ourId = 0;
		npcs.clear();
		nextLook = {};
	}

	void SpawnGone(const Protocol::NpcKey& a_key) { npcs.erase(a_key); }

	void Renamed(const Protocol::NpcKey& a_old, const Protocol::NpcKey& a_new)
	{
		if (auto node = npcs.extract(a_old)) {
			node.key() = a_new;
			npcs.erase(a_new);
			npcs.insert(std::move(node));
		}
	}

	void Left(std::uint32_t a_player)
	{
		std::erase_if(npcs, [&](const auto& a_entry) { return a_entry.first.IsSpawn() && a_entry.first.spawner == a_player; });
	}

	void ForgetWorld()
	{
		for (auto& [key, npc] : npcs) {
			npc.ran = false;
			npc.takeOver = false;
			npc.ends = 0;
			npc.tries = 0;
			npc.nextTry = {};
		}
	}

	void Heard(const Protocol::NpcMinds& a_msg)
	{
		if (!active || a_msg.runner == ourId) {
			return;
		}
		const auto now = Clock::now();
		for (const auto& mind : a_msg.npcs) {
			++(a_msg.last ? counts.heardLast : counts.heard);
			if (!npcs.contains(mind.key) && ((mind.effects.empty() && !mind.leftOut) || npcs.size() >= MindBook::MAX_KEPT)) {
				continue;
			}
			auto theirs = mind;
			for (const auto& effect : mind.effects) {
				bool known = false;
				if (!Bound(effect, known)) {
					++(known ? counts.notMind : counts.noItem);
					theirs.leftOut = theirs.leftOut || !known;
				}
			}
			npcs[mind.key].Heard(theirs, a_msg.runner, a_msg.last, NpcSync::RunnerOf(mind.key) == ourId, now);
		}
		nextLook = {};  // done this tick
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		if (!active || now < nextLook) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		std::vector<Protocol::NpcMind> said;
		std::set<Protocol::NpcKey>     ours;
		for (const auto& [key, actor] : NpcSync::RunActors()) {
			if (!Usable(actor.get())) {
				continue;
			}
			ours.insert(key);
			auto       has = Read(actor.get());
			const auto it = npcs.find(key);
			if (it == npcs.end() && (has.empty() || npcs.size() >= MindBook::MAX_KEPT)) {
				continue;
			}
			auto& npc = it == npcs.end() ? npcs[key] : it->second;
			if (!npc.ran) {
				npc.ran = true;
				npc.takeOver = it != npcs.end();  // the last runner's word, to go on with
				npc.tries = 0;
				npc.nextTry = {};
			}
			if (npc.takeOver) {
				const auto word = Bound(npc.Word(now));
				const auto plan = MindRules::PlanFor(word, npc.ended, has, true, Paralyses);
				if (!plan.put.empty() && npc.tries < MindRules::MAX_TRIES && nextCheck) {
					Do(actor.get(), npc, plan, true, now);
					continue;  // looked at again: said once it holds, or was tried enough
				}
				Do(actor.get(), npc, plan, true, now);
				npc.takeOver = false;
				++counts.takenOver;
				has = Read(actor.get());
			}
			if (npc.Says(has, now)) {
				said.push_back({ key, has, npc.lacks });
			}
		}
		for (auto& [key, npc] : npcs) {
			if (!npc.ran || ours.contains(key) || NpcSync::RunnerOf(key) == ourId) {
				continue;
			}
			// Another game's now. What took hold here since our last word (a friend's spell that crossed the hand-over) is
			// this game's last word of it.
			npc.ran = false;
			npc.takeOver = false;
			npc.ends = 0;
			const auto actor = NpcSync::ActorOf(key);
			if (!Usable(actor.get())) {
				continue;
			}
			if (auto has = Read(actor.get()); MindRules::Differs(npc.Word(now), has)) {
				npc.Told(has, now);
				said.push_back({ key, std::move(has), npc.lacks });
				++counts.lastSaid;
			}
		}
		for (const auto& [key, actor] : NpcSync::CopyActors()) {
			const auto it = npcs.find(key);
			if (it == npcs.end() || it->second.ran || !Usable(actor.get())) {
				continue;
			}
			auto& npc = it->second;
			npc.Looked(now);
			Do(actor.get(), npc, MindRules::PlanFor(Bound(npc.Word(now)), npc.ended, Read(actor.get()), false, Paralyses), false, now);
		}
		counts.said += said.size();
		for (auto& packet : Protocol::MindMessages(said)) {
			a_send(std::move(packet), true);
		}
		std::erase_if(npcs, [&](const auto& a_entry) { return a_entry.second.Done(now); });
	}

	Held HeldBy(RE::Actor* a_actor)
	{
		Held out;
		if (a_actor) {
			for (const auto& effect : Read(a_actor)) {
				++out.count;
				out.left = (std::max)(out.left, effect.left);
			}
		}
		return out;
	}

	std::string Command(std::string_view a_args)
	{
		const auto text = [](const std::vector<Protocol::MindEffect>& a_effects) {
			std::string out;
			for (const auto& effect : a_effects) {
				const auto base = BaseOf(effect.base);
				out += std::format("{}{:08X}#{}:kind={},left={:.0f}/{:.0f},of={}", out.empty() ? "" : ";", effect.item != 0 ? effect.item : effect.base, effect.index,
					base ? KindOf(base) : -1, effect.left, effect.seconds, effect.caster);
			}
			return out.empty() ? std::string{ "none" } : out;
		};
		const auto words = DevLine::Words(a_args);
		if (!words.empty()) {
			std::uint32_t id = 0;
			const auto    end = words[0].data() + words[0].size();
			const auto    read = std::from_chars(words[0].data(), end, id, 16);
			const auto    actor = read.ec == std::errc{} && read.ptr == end ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr;
			if (!actor) {
				return "error: usage: minds [<form id of an actor>]";
			}
			const auto key = NpcSync::KeyOf(actor);
			const auto it = key ? npcs.find(*key) : npcs.end();
			return std::format("id={:08X} runner={} here={} session={}", id, key ? NpcSync::RunnerOf(*key) : 0, text(Read(actor)),
				it == npcs.end() ? std::string{ "none" } : text(it->second.Word(Clock::now())));
		}
		return std::format("active={} hooked={} kept={} said={} lastSaid={} heard={} heardLast={} takenOver={} putOurs={} put={} refused={} noItem={} notMind={} retimed={} ended={}", active ? 1 : 0,
			nextCheck ? 1 : 0, npcs.size(), counts.said, counts.lastSaid, counts.heard, counts.heardLast, counts.takenOver, counts.putOurs, counts.put, counts.refused, counts.noItem, counts.notMind,
			counts.retimed, counts.ended);
	}
}
