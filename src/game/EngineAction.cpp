#include "game/EngineAction.h"

#include "ActionLog.h"

#include <algorithm>
#include <cctype>
#include <memory>

// Windows' headers name GetObjectA GetObject; BGSDefaultObjectManager's GetObject is meant here.
#ifdef GetObject
#	undef GetObject
#endif

namespace EngineAction
{
	namespace
	{
		RE::BGSAction* ActionOf(RE::DEFAULT_OBJECT a_which)
		{
			const auto objects = RE::BGSDefaultObjectManager::GetSingleton();
			return objects ? objects->GetObject<RE::BGSAction>(a_which) : nullptr;
		}
	}

	bool Do(RE::Actor* a_actor, RE::DEFAULT_OBJECT a_which, RE::ActionInput::Priority a_priority)
	{
		const auto action = a_actor ? ActionOf(a_which) : nullptr;
		const std::unique_ptr<RE::TESActionData> data{ action ? RE::TESActionData::Create() : nullptr };
		if (!data) {
			return false;
		}
		data->source.reset(a_actor);
		data->action = action;
		data->priority = a_priority;
		ActionLog::Often("engine action by", a_actor);
		return data->Process();
	}

	std::vector<std::string> EventsOf(RE::Actor* a_actor, RE::DEFAULT_OBJECT a_which)
	{
		std::vector<std::string> out;
		const auto action = a_actor && a_actor->GetBaseObject() ? ActionOf(a_which) : nullptr;
		if (!action) {
			return out;
		}
		// An action's top idle keeps no pointer to the action (its load clears it, +3B8480; SE +358CD0): the game's one table
		// of idles has, for each behaviour file, an array of top idles by the action's index, and each idle its children.
		static REL::Relocation<void**> table{ REL::RelocationID(514291, 400451) };  // +21A05F0; SE +1EC0AA0
		using file_t = RE::NiFormArray*(void*, RE::Actor*);
		static REL::Relocation<file_t> fileOf{ REL::RelocationID(24101, 24599) };  // +3B8E80; SE +3595A0
		using at_t = RE::TESForm*(RE::NiFormArray*, std::uint32_t);
		static REL::Relocation<at_t> at{ REL::RelocationID(16147, 16381) };  // +24AEE0; SE +1F8900, null past the array's end
		const auto file = *table ? fileOf(*table, a_actor) : nullptr;
		const auto top = file ? at(file, action->index) : nullptr;
		if (!top) {
			return out;
		}
		constexpr std::size_t MOST = 4096;  // idles looked at: a mod's idles that hold each other end here
		std::vector<RE::TESForm*> todo{ top };
		for (std::size_t i = 0; i < todo.size() && i < MOST; ++i) {
			const auto idle = todo[i]->As<RE::TESIdleForm>();
			if (!idle) {
				continue;
			}
			std::string name{ idle->animEventName.c_str() ? idle->animEventName.c_str() : "" };
			std::ranges::transform(name, name.begin(), [](unsigned char a_c) { return static_cast<char>(std::tolower(a_c)); });
			if (!name.empty() && std::ranges::find(out, name) == out.end()) {
				out.push_back(std::move(name));
			}
			for (std::uint32_t j = 0; idle->childIdles && j < idle->childIdles->capacity(); ++j) {
				if (const auto child = at(idle->childIdles, j)) {
					todo.push_back(child);
				}
			}
		}
		return out;
	}
}
