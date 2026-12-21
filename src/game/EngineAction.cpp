#include "game/EngineAction.h"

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
		return data->Process();
	}

	std::vector<std::string> EventsOf(RE::DEFAULT_OBJECT a_which)
	{
		std::vector<std::string> out;
		const auto action = ActionOf(a_which);
		const auto data = RE::TESDataHandler::GetSingleton();
		if (!action || !data) {
			return out;
		}
		constexpr int MOST_DEEP = 32;  // a mod's idles that name each other as parents end here
		for (const auto idle : data->GetFormArray<RE::TESIdleForm>()) {
			if (!idle || idle->animEventName.empty()) {
				continue;
			}
			// An idle's parent is another idle or, at the top, the action it is played for (the record's ANAM).
			const RE::TESForm* up = idle->parentIdle;
			for (int i = 0; up && up != action && i < MOST_DEEP; ++i) {
				up = up->Is(RE::FormType::Idle) ? static_cast<const RE::TESIdleForm*>(up)->parentIdle : nullptr;
			}
			if (up != action) {
				continue;
			}
			std::string name{ idle->animEventName.c_str() };
			std::ranges::transform(name, name.begin(), [](unsigned char a_c) { return static_cast<char>(std::tolower(a_c)); });
			if (std::ranges::find(out, name) == out.end()) {
				out.push_back(std::move(name));
			}
		}
		return out;
	}
}
