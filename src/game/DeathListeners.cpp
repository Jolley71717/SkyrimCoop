#include "game/DeathListeners.h"

#include "game/NpcRules.h"
#include "game/StandInPeace.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <map>
#include <string_view>

namespace DeathListeners
{
	namespace
	{
		struct Held
		{
			RE::ActorHandle handle;
			bool            ghosted = false;  // made a ghost here (else it was one)
			bool            stilled = false;  // its AI turned off here (else it was off)
		};
		std::map<RE::FormID, Held> held;

		using State = RE::BSScript::ObjectTypeInfo::NamedStateInfo;

		// A state's functions as the engine finds them (+1493250; 1.5.97 +12386D0): so many bytes on from the state, the
		// word at 8 past its lowest nine bits. CommonLib's GetFuncIter reads only nine bits of them, too few for a long script.
		const State::Func* FunctionsOf(const State& a_state)
		{
			std::uint32_t word = 0;
			std::memcpy(&word, reinterpret_cast<const std::byte*>(&a_state) + 8, sizeof(word));
			return reinterpret_cast<const State::Func*>(reinterpret_cast<const std::byte*>(&a_state) + (word >> State::kFuncOffsetShift));
		}

		bool HearsDeaths(const RE::BSScript::ObjectTypeInfo* a_type)
		{
			std::vector<NpcRules::ScriptType> chain;
			const auto                        name = [](const auto& a_function) { return std::string_view{ a_function->GetName().c_str() }; };
			for (auto link = a_type; link && chain.size() < 16; link = link->GetParent()) {
				auto&      type = chain.emplace_back();
				const auto called = link->GetName();
				type.name = called ? called : "";
				const auto functions = link->GetMemberFuncIter();
				for (std::uint32_t i = 0; functions && i < link->GetNumMemberFuncs(); ++i) {
					if (functions[i].func) {
						type.functions.push_back(name(functions[i].func));
					}
				}
				const auto states = link->GetNamedStateIter();
				for (std::uint32_t s = 0; states && s < link->GetNumNamedStates(); ++s) {
					const auto inState = FunctionsOf(states[s]);
					for (std::uint32_t i = 0; i < states[s].GetNumFuncs(); ++i) {
						if (inState[i].func) {
							type.functions.push_back(name(inState[i].func));
						}
					}
				}
			}
			return NpcRules::HearsDeaths(chain);
		}

		bool ScriptHearsDeaths(const RE::BGSRefAlias* a_alias)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return false;
			}
			const auto handle = policy->GetHandleForObject(static_cast<RE::VMTypeID>(RE::BGSRefAlias::VMTYPEID), a_alias);
			if (handle == policy->EmptyHandle()) {
				return false;
			}
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto          it = vm->attachedScripts.find(handle);
			if (it == vm->attachedScripts.end()) {
				return false;
			}
			return std::ranges::any_of(it->second, [](const auto& a_script) {
				const auto object = a_script.get();
				return object && HearsDeaths(object->GetTypeInfo());
			});
		}

		// The alias as one of references that names the actor by its record; else null. The cheap questions come first: this is
		// asked of every alias of every quest.
		const RE::BGSRefAlias* Naming(const RE::BGSBaseAlias* a_alias, const RE::ActorHandle& a_handle, const RE::TESNPC* a_base)
		{
			if (!a_alias) {
				return nullptr;
			}
			const auto fill = a_alias->fillType.get();
			if ((fill != RE::BGSBaseAlias::FILL_TYPE::kForced && fill != RE::BGSBaseAlias::FILL_TYPE::kUniqueActor) || a_alias->GetVMTypeID() != RE::BGSRefAlias::VMTYPEID) {
				return nullptr;
			}
			const auto  ref = static_cast<const RE::BGSRefAlias*>(a_alias);
			const auto& data = ref->fillData;
			const bool  names = fill == RE::BGSBaseAlias::FILL_TYPE::kForced ? data.forced.forcedRef.native_handle() == a_handle.native_handle() :
			                                                                   a_base && data.uniqueActor.uniqueActor == a_base;
			return names ? ref : nullptr;
		}

		bool Holds(RE::Actor* a_actor, const Listener& a_listener)
		{
			const auto aliases = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!aliases) {
				return false;
			}
			RE::BSReadLockGuard l{ aliases->lock };
			return std::ranges::any_of(aliases->aliases, [&](const auto* a_instance) {
				return a_instance && a_instance->quest == a_listener.quest && a_instance->alias == a_listener.alias;
			});
		}

		void PutBack(const Held& a_held)
		{
			const auto actor = a_held.handle.get();
			if (!actor) {
				return;
			}
			if (a_held.ghosted) {
				StandInPeace::SetGhost(actor.get(), false);
			}
			if (a_held.stilled) {
				actor->EnableAI(true);  // as the script native's (+688FB0; 1.5.97 +5E44F0): the flag set
			}
		}
	}

	std::vector<Listener> Of(RE::Actor* a_actor)
	{
		std::vector<Listener> out;
		const auto            data = RE::TESDataHandler::GetSingleton();
		const auto            handle = a_actor ? a_actor->GetHandle() : RE::ActorHandle{};
		if (!data || !handle) {
			return out;
		}
		const auto base = a_actor->GetActorBase();
		for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
			if (!quest) {
				continue;
			}
			for (const auto alias : quest->aliases) {
				if (const auto ref = Naming(alias, handle, base); ref && ScriptHearsDeaths(ref)) {
					out.push_back({ quest, ref });
				}
			}
		}
		return out;
	}

	RE::TESQuest* Unready(const std::vector<Listener>& a_listeners, RE::Actor* a_actor)
	{
		for (const auto& listener : a_listeners) {
			const auto quest = listener.quest;
			const bool running = quest->IsEnabled() && !quest->IsStarting() && !quest->data.flags.any(RE::QuestFlag::kStageWait);
			if (NpcRules::HearsOf(running, !quest->IsEnabled() && quest->IsCompleted(), Holds(a_actor, listener)) == NpcRules::Hears::kNotYet) {
				return quest;
			}
		}
		return nullptr;
	}

	std::string EditorIdOf(RE::TESQuest* a_quest)
	{
		const auto name = a_quest ? a_quest->formEditorID.c_str() : nullptr;
		return std::format("{} ({:08X})", name ? name : "", a_quest ? a_quest->GetFormID() : 0);
	}

	bool Hold(RE::Actor* a_actor)
	{
		if (!a_actor || held.contains(a_actor->GetFormID())) {
			return false;
		}
		Held h{ .handle = a_actor->GetHandle() };
		if (!a_actor->IsGhost()) {
			StandInPeace::SetGhost(a_actor, true);
			h.ghosted = true;
		}
		if (a_actor->IsAIEnabled()) {
			a_actor->EnableAI(false);  // as the script native's (+688FB0; 1.5.97 +5E44F0): the flag off, its body's speed none
			h.stilled = true;
		}
		held.emplace(a_actor->GetFormID(), h);
		return true;
	}

	bool LetGo(RE::FormID a_id)
	{
		const auto it = held.find(a_id);
		if (it == held.end()) {
			return false;
		}
		PutBack(it->second);
		held.erase(it);
		return true;
	}

	void LetGoOthers(const std::vector<RE::FormID>& a_kept)
	{
		std::erase_if(held, [&](const auto& a_entry) {
			if (std::ranges::find(a_kept, a_entry.first) != a_kept.end()) {
				return false;
			}
			PutBack(a_entry.second);
			return true;
		});
	}

	void LetGoAll() { LetGoOthers({}); }
}
