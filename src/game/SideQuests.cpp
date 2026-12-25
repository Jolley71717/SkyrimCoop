#include "game/SideQuests.h"

#include "game/SideScripts.h"
#include "game/WorldObjects.h"

#undef GetObject  // the Windows headers' macro, and a function of the script engine's here

namespace SideQuests
{
	namespace
	{
		// The script and the function the game runs for a log entry of a quest's stage, as it asks when the stage is set (its
		// script engine's stage event +9DE4C0 ID 53987, which calls this; SE +928810 ID 53176): read from the fragments the
		// quest's record named as it was loaded, under their own lock. False: the entry has none.
		using FragmentOf = bool (*)(RE::SkyrimScript::FragmentSystem*, std::uint32_t, std::uint16_t, std::uint8_t, RE::BSFixedString&, RE::BSFixedString&);

		// The quest an automatic property of a_quest's script a_type holds: none, when it is empty or is no quest.
		std::uint32_t QuestIn(const RE::TESQuest& a_quest, const char* a_type, const std::string& a_property)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return 0;
			}
			const auto                  handle = policy->GetHandleForObject(a_quest.GetFormType(), &a_quest);
			RE::BSTSmartPointer<Object> object;
			if (handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, a_type, object) || !object) {
				return 0;
			}
			const auto held = object->GetVariable(RE::BSFixedString{ std::format("::{}_var", a_property).c_str() });
			const auto holds = held && held->IsObject() ? held->GetObject() : nullptr;
			if (!holds) {
				return 0;
			}
			const auto form = policy->GetObjectForHandle(RE::TESQuest::FORMTYPE, holds->GetHandle());
			const auto quest = form ? form->As<RE::TESQuest>() : nullptr;
			return quest ? quest->GetFormID() : 0u;
		}
	}

	std::vector<std::pair<std::uint32_t, std::uint16_t>> SetsOf(const RE::TESQuest& a_quest, std::uint16_t a_stage, std::uint8_t a_items)
	{
		std::vector<std::pair<std::uint32_t, std::uint16_t>> out;
		const auto                                           game = RE::SkyrimVM::GetSingleton();
		if (!game) {
			return out;
		}
		static REL::Relocation<FragmentOf> fragmentOf{ REL::RelocationID(52553, 53429) };  // +9B2F50; SE +8FB000
		for (std::uint8_t item = 0; item < a_items; ++item) {
			RE::BSFixedString type;
			RE::BSFixedString function;
			if (!fragmentOf(&game->GetVMRuntimeData().fragmentSystem, a_quest.GetFormID(), a_stage, item, type, function) || type.empty() || function.empty()) {
				continue;
			}
			const auto script = WorldObjects::Script(type.c_str());
			if (!script) {
				continue;
			}
			for (const auto& set : SideScripts::SetsOf(*script, function.c_str())) {
				if (const auto quest = QuestIn(a_quest, type.c_str(), set.property); quest != 0 && quest != a_quest.GetFormID()) {
					out.emplace_back(quest, set.stage);
				}
			}
		}
		return out;
	}
}
