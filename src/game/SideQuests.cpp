#include "game/SideQuests.h"

#include "game/PexRead.h"
#include "game/WorldObjects.h"

#include <map>
#include <memory>
#include <mutex>

#undef GetObject  // the Windows headers' macro, and a function of the script engine's here

namespace SideQuests
{
	namespace
	{
		// The script and the function the game runs for a log entry of a quest's stage, as it asks when the stage is set (its
		// script engine's stage event +9DE4C0 ID 53987, which calls this; SE +928810 ID 53176): read from the fragments the
		// quest's record named as it was loaded, under their own lock. False: the entry has none. The stage and the entry are
		// compared as 32 bits there.
		using FragmentOf = bool (*)(RE::SkyrimScript::FragmentSystem*, std::uint32_t, std::uint32_t, std::uint32_t, RE::BSFixedString&, RE::BSFixedString&);

		std::mutex lock;  // over both
		Result     read;
		bool       done = false;
	}

	std::vector<Fragment> FragmentsOf(std::uint32_t a_quest, std::uint16_t a_stage, std::uint8_t a_items)
	{
		std::vector<Fragment> out;
		const auto            game = RE::SkyrimVM::GetSingleton();
		if (!game) {
			return out;
		}
		static REL::Relocation<FragmentOf> fragmentOf{ REL::RelocationID(52553, 53429) };  // +9B2F50; SE +8FB000
		for (std::uint8_t item = 0; item < a_items; ++item) {
			RE::BSFixedString type;
			RE::BSFixedString function;
			if (fragmentOf(&game->GetVMRuntimeData().fragmentSystem, a_quest, a_stage, item, type, function) && !type.empty() && !function.empty()) {
				out.push_back({ a_quest, a_stage, type.c_str(), function.c_str() });
			}
		}
		return out;
	}

	void Read(std::vector<Fragment> a_fragments)
	{
		// by script: each file is read once, for all the stages it has the functions of
		auto                     of = std::make_shared<std::map<std::string, std::vector<Fragment>>>();
		std::vector<std::string> types;
		for (auto& fragment : a_fragments) {
			auto& all = (*of)[PexRead::Lowered(fragment.script)];
			if (all.empty()) {
				types.push_back(fragment.script);
			}
			all.push_back(std::move(fragment));
		}
		if (types.empty()) {
			std::lock_guard guard{ lock };
			done = true;
			return;
		}
		WorldObjects::ReadScripts(types, [of, count = types.size()](const std::string& a_type, const PexRead::Script* a_script, double a_ms) {
			// the reading thread alone comes here, a file at a time
			std::vector<Result::One> found;
			for (const auto& fragment : of->at(PexRead::Lowered(a_type))) {
				if (auto sets = a_script ? SideScripts::SetsOf(*a_script, fragment.function) : std::vector<SideScripts::Sets>{}; !sets.empty()) {
					found.push_back({ fragment, std::move(sets) });
				}
			}
			std::lock_guard guard{ lock };
			++read.scripts;
			read.ms += a_ms;
			read.found.insert(read.found.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
			done = read.scripts == count;
		});
	}

	std::optional<Result> Take()
	{
		std::lock_guard guard{ lock };
		if (!std::exchange(done, false)) {
			return std::nullopt;
		}
		return std::exchange(read, {});
	}

	std::uint32_t QuestIn(const RE::TESQuest& a_quest, const std::string& a_script, const std::string& a_property)
	{
		using namespace RE::BSScript;
		const auto vm = Internal::VirtualMachine::GetSingleton();
		const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		if (!policy) {
			return 0;
		}
		const auto                  handle = policy->GetHandleForObject(a_quest.GetFormType(), &a_quest);
		RE::BSTSmartPointer<Object> object;
		if (handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, a_script.c_str(), object) || !object) {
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
