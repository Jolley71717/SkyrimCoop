#include "game/Changes.h"

#include "FormIds.h"
#include "game/ChangeRules.h"
#include "game/EffectRules.h"
#include "game/NpcSync.h"

#include <atomic>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

#undef GetObject  // Windows' macro; a script variable's member is meant

namespace Changes
{
	namespace
	{
		using Clock = ChangeRules::Clock;
		using Key = Protocol::NpcKey;
		using Do = ChangeRules::Hidden::Do;

		constexpr std::size_t MAX_TOUCHED = 64;
		constexpr std::size_t MAX_CHANGED = Protocol::MAX_CHANGED;
		constexpr std::size_t MAX_DEPTH = 16;

		// The scripts a record carries, as the engine keeps them until something takes them on: in its bind policy's map at +20,
		// by the record's handle (+148A0C0 ID 104189 reads them, +1488DA0 ID 104179 puts them there, +148D460 ID 104232 finds them). Each
		// is counted, then its script's name. The same in 1.5.97, whose lookup is +122C060 (ID 97369): lock at +18, map at +20.
		struct BoundScript
		{
			std::uint32_t     refCount;  // 00
			std::uint32_t     pad04;     // 04
			RE::BSFixedString name;      // 08
		};
		using BoundScripts = RE::BSTHashMap<RE::VMHandle, RE::BSTSmallSharedArray<BoundScript*>>;
		static_assert(sizeof(BoundScripts) == sizeof(RE::BSScript::ObjectBindPolicy::attachedScripts));
		static_assert(offsetof(RE::BSScript::ObjectBindPolicy, attachedScripts) == 0x20);

		std::atomic<bool> active{ false };
		std::uint32_t     ourId = 0;

		std::mutex                                     namesLock;
		std::unordered_map<RE::FormID, bool>           names;    // effects looked at
		std::mutex                                     touchedLock;
		std::unordered_map<RE::FormID, Clock::time_point> touched;  // until when

		std::set<Key>                         held;    // ours, out of the world by a script here
		std::set<Key>                         ended;   // to say
		std::set<Key>                         words;   // the others'
		std::map<Key, ChangeRules::Hidden>    hidden;  // ours to show again
		struct Counts
		{
			std::uint64_t said = 0, ended = 0, heard = 0, hidden = 0, shown = 0, struck = 0;
		};
		Counts counts;

		// We hid it ourselves for a friend's game: no script of ours did.
		bool HiddenByUs(const Key& a_key)
		{
			const auto it = hidden.find(a_key);
			return it != hidden.end() && it->second.Ours();
		}

		RE::Actor* Find(const Key& a_key)
		{
			return a_key.IsSpawn() ? nullptr : RE::TESForm::LookupByID<RE::Actor>(a_key.id);
		}

		// The engine's own way out of the world and back, as a script's Disable and Enable: Actor's Disable (+6754E0 ID 37267,
		// over +2F2D70 ID 19801) and Enable (+2F2840 ID 19800), which mark the change for a save themselves (+1E6480 ID 14646):
		// after the Enable the form is saved as in the world.
		void Make(const Key& a_key, RE::Actor* a_actor, Do a_do)
		{
			if (a_do == Do::kHide) {
				a_actor->Disable();
				++counts.hidden;
				logs::info("Changes: {:08X} out of our world while it is something else in a friend's game", a_key.id);
			} else if (a_do == Do::kShow) {
				a_actor->Enable(false);
				++counts.shown;
				logs::info("Changes: {:08X} back in our world", a_key.id);
			}
		}

		void ShowAll()
		{
			for (auto& [key, one] : hidden) {
				if (const auto actor = Find(key)) {
					Make(key, actor, one.Out(actor->IsDisabled()));
				}
			}
		}

		bool ReadNames(const RE::EffectSetting* a_base)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto policy = vm ? vm->GetObjectBindPolicy() : nullptr;
			if (!handles || !policy) {
				return false;
			}
			const auto handle = handles->GetHandleForObject(a_base->GetFormType(), a_base);
			if (handle == handles->EmptyHandle()) {
				return false;
			}
			std::vector<RE::BSFixedString> scripts;
			{
				RE::BSSpinLockGuard guard{ policy->attachedScriptsLock };
				const auto&         bound = reinterpret_cast<const BoundScripts&>(policy->attachedScripts);
				if (const auto it = bound.find(handle); it != bound.end()) {
					for (const auto one : it->second) {
						if (one) {
							scripts.push_back(one->name);
						}
					}
				}
			}
			for (const auto& name : scripts) {
				RE::BSTSmartPointer<ObjectTypeInfo> type;
				if (!vm->GetScriptObjectType1(name, type) || !type || !type->IsLinkedValid()) {
					continue;
				}
				std::size_t depth = 0;
				for (const ObjectTypeInfo* link = type.get(); link && depth < MAX_DEPTH; link = link->GetParent(), ++depth) {
					const auto properties = link->GetPropertyIter();
					for (std::uint32_t i = 0; properties && i < link->GetNumProperties(); ++i) {
						const auto& kind = properties[i].info.type;
						const auto  of = kind.IsObject() ? kind.GetTypeInfo() : nullptr;
						if (of && of->GetName() && ChangeRules::NamesCreature(of->GetName())) {
							return true;
						}
					}
				}
			}
			return false;
		}

		// The script of a_actor that holds a_other in one of its variables (the creature's remembers whom to bring back).
		std::optional<RE::BSFixedString> ScriptHolding(RE::Actor* a_actor, RE::Actor* a_other)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!handles) {
				return std::nullopt;
			}
			const auto mine = handles->GetHandleForObject(a_actor->GetFormType(), a_actor);
			const auto theirs = handles->GetHandleForObject(a_other->GetFormType(), a_other);
			if (mine == handles->EmptyHandle() || theirs == handles->EmptyHandle()) {
				return std::nullopt;
			}
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto          it = vm->attachedScripts.find(mine);
			if (it == vm->attachedScripts.end()) {
				return std::nullopt;
			}
			for (const auto& script : it->second) {
				const auto object = script.get();
				const auto type = object && object->IsInitialized() ? object->GetTypeInfo() : nullptr;
				const auto count = type ? type->GetTotalNumVariables() : 0;
				for (std::uint32_t i = 0; i < count; ++i) {
					const auto& variable = object->variables[i];
					const auto  value = variable.IsObject() ? variable.GetObject() : nullptr;
					if (value && value->GetHandle() == theirs) {
						return RE::BSFixedString{ type->GetName() };
					}
				}
			}
			return std::nullopt;
		}

		// An effect lately on one we run, and it is out of the world: that effect's script did it.
		void TendTouched(const SendFn& a_send, Clock::time_point a_now)
		{
			std::vector<RE::FormID> ids;
			{
				std::scoped_lock l{ touchedLock };
				std::erase_if(touched, [&](const auto& a_one) { return a_now >= a_one.second; });
				for (const auto& [id, until] : touched) {
					ids.push_back(id);
				}
			}
			for (const auto id : ids) {
				const Key  key{ id, 0 };
				const auto actor = Find(key);
				if (!actor || !actor->IsDisabled() || actor->IsDeleted() || held.contains(key) || held.size() >= MAX_CHANGED || HiddenByUs(key) || NpcSync::RunnerOf(key) != ourId) {
					continue;
				}
				held.insert(key);
				ended.erase(key);
				NpcSync::Hold(key, true);
				a_send(Protocol::Encode(Protocol::NpcChanged{ .key = key, .changed = true }), true);
				++counts.said;
				logs::info("Changes: {:08X} is changed: a script took it out of our world after an effect on it", id);
			}
		}

		void TendHeld()
		{
			for (auto it = held.begin(); it != held.end();) {
				const auto actor = Find(*it);
				if (actor && actor->IsDisabled() && !actor->IsDeleted() && NpcSync::RunnerOf(*it) == ourId) {
					++it;
					continue;
				}
				logs::info("Changes: {:08X} is itself again", it->id);
				NpcSync::Hold(*it, false);
				ended.insert(*it);
				it = held.erase(it);
			}
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
		active = true;
	}

	void Clear()
	{
		ShowAll();
		active = false;
		ourId = 0;
		for (const auto& key : held) {
			NpcSync::Hold(key, false);
		}
		held.clear();
		ended.clear();
		words.clear();
		hidden.clear();
		std::scoped_lock l{ touchedLock };
		touched.clear();
	}

	void Frame(const SendFn& a_send)
	{
		if (!active) {
			return;
		}
		TendHeld();
		for (const auto& key : std::exchange(ended, {})) {
			a_send(Protocol::Encode(Protocol::NpcChanged{ .key = key }), true);
			++counts.ended;
		}
		TendTouched(a_send, Clock::now());
		for (const auto& key : words) {
			hidden.try_emplace(key);
		}
		for (auto it = hidden.begin(); it != hidden.end();) {
			const auto actor = Find(it->first);
			const bool word = words.contains(it->first);
			if (actor && !actor->IsPlayerRef()) {
				Make(it->first, actor, it->second.Look(word, actor->Is3DLoaded() && !actor->IsDeleted(), actor->IsDisabled()));
			}
			it = word ? std::next(it) : hidden.erase(it);
		}
	}

	void Heard(const Protocol::NpcChanged& a_msg)
	{
		if (!active || a_msg.key.IsSpawn()) {
			return;
		}
		++counts.heard;
		if (!a_msg.changed) {
			words.erase(a_msg.key);
		} else if (words.size() < MAX_CHANGED) {
			words.insert(a_msg.key);
		}
	}

	void BeforeSave() { ShowAll(); }

	void ForgetWorld()
	{
		ShowAll();
		hidden.clear();
		for (const auto& key : held) {
			NpcSync::Hold(key, false);
			ended.insert(key);
		}
		held.clear();
		std::scoped_lock l{ touchedLock };
		touched.clear();
	}

	bool NamesCreature(const RE::EffectSetting* a_base)
	{
		if (!a_base || FormIds::IsRuntime(a_base->GetFormID())) {
			return false;
		}
		{
			std::scoped_lock l{ namesLock };
			if (const auto it = names.find(a_base->GetFormID()); it != names.end()) {
				return it->second;
			}
		}
		const bool       is = ReadNames(a_base);
		std::scoped_lock l{ namesLock };
		names.emplace(a_base->GetFormID(), is);
		return is;
	}

	void Touched(RE::MagicTarget* a_target, const RE::MagicTarget::AddTargetData& a_data)
	{
		const auto base = a_data.effect ? a_data.effect->baseEffect : nullptr;
		if (!active.load(std::memory_order_relaxed) || !base || !a_target || !a_target->MagicTargetIsActor()) {
			return;
		}
		const auto ref = a_target->GetTargetStatsObject();
		if (!ref || ref->IsPlayerRef() || FormIds::IsRuntime(ref->GetFormID()) || (base->GetArchetype() != RE::EffectSetting::Archetype::kScript && !NamesCreature(base))) {
			return;
		}
		std::scoped_lock l{ touchedLock };
		if (touched.size() < MAX_TOUCHED || touched.contains(ref->GetFormID())) {
			touched[ref->GetFormID()] = Clock::now() + ChangeRules::TOUCH_LASTS;
		}
	}

	void Struck(RE::Actor* a_actor)
	{
		using namespace RE::BSScript;
		const auto vm = Internal::VirtualMachine::GetSingleton();
		const auto handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
		if (!a_actor || !handles) {
			return;
		}
		for (const auto& key : held) {
			const auto other = Find(key);
			const auto script = other ? ScriptHolding(a_actor, other) : std::nullopt;
			if (!script) {
				continue;
			}
			RE::BSTSmartPointer<IStackCallbackFunctor> none;
			const bool                                 told = vm->DispatchMethodCall2(handles->GetHandleForObject(a_actor->GetFormType(), a_actor), *script, "OnHit",
				RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(RE::PlayerCharacter::GetSingleton()), static_cast<RE::TESForm*>(nullptr), static_cast<RE::BGSProjectile*>(nullptr),
					false, false, false, false),
				none);
			++counts.struck;
			logs::info("Changes: a friend struck {:08X}, which stands for {:08X}: its script {} told", a_actor->GetFormID(), key.id, told ? "is" : "could not be");
			return;
		}
	}

	std::string Describe()
	{
		std::string out = std::format("active={} said={} ended={} heard={} hidden={} shown={} struck={}", active ? 1 : 0, counts.said, counts.ended, counts.heard, counts.hidden,
			counts.shown, counts.struck);
		const auto one = [&](std::string_view a_whose, const Key& a_key) {
			const auto actor = Find(a_key);
			out += std::format(" | {} npc={:08X} disabled={} byUs={}", a_whose, a_key.id, actor && actor->IsDisabled() ? 1 : 0, HiddenByUs(a_key) ? 1 : 0);
		};
		for (const auto& key : held) {
			one("ours", key);
		}
		for (const auto& key : words) {
			one("theirs", key);
		}
		return out;
	}
}
