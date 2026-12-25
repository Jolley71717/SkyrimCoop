#include "game/PathGuard.h"

#include "ActionLog.h"
#include "game/HookTarget.h"
#include "game/PathGuardRules.h"

#include <Windows.h>

#include <mutex>
#include <unordered_set>

namespace PathGuard
{
	namespace
	{
		using SetPathFn = bool (*)(RE::Actor*, void**);

		SetPathFn                      next = nullptr;  // what the call went to before: the game's function, or a plugin's code
		std::mutex                     notedLock;       // the game's job threads run the travel
		std::unordered_set<RE::FormID> noted;           // NPCs the log has named

		void Note(RE::Actor* a_actor)
		{
			const auto id = a_actor->GetFormID();
			ActionLog::Did("hold back a missing path of", id);
			{
				const std::scoped_lock lock{ notedLock };
				if (!noted.insert(id).second) {
					return;
				}
			}
			const auto base = a_actor->GetBaseObject();
			logs::warn("Path guard: NPC {:08X} (base {:08X}) is to travel while it gets on or off a horse, and has no path: the game would have ended here; it asks again instead",
				id, base ? base->GetFormID() : 0);
		}

		bool SetPath(RE::Actor* a_actor, void** a_path)
		{
			return PathGuardRules::Hand(a_actor, a_path, next, Note);
		}
	}

	void Install()
	{
		if (next) {
			return;
		}
		const bool se = REL::Module::IsSE();
		const auto site = REL::RelocationID(28447, 29199).address() + (se ? PathGuardRules::SITE_SE : PathGuardRules::SITE_AE);  // +4893D0; SE +427730
		const auto expected = REL::RelocationID(36785, 37801).address();                     // +6A56B0; SE +5FFA90
		std::array<std::uint8_t, PathGuardRules::BEFORE.size() + PathGuardRules::CALL + PathGuardRules::AFTER.size()> code{};
		std::memcpy(code.data(), reinterpret_cast<const void*>(site - PathGuardRules::BEFORE.size()), code.size());
		std::uint8_t call[PathGuardRules::CALL]{};
		std::memcpy(call, code.data() + PathGuardRules::BEFORE.size(), sizeof(call));
		const auto               target = HookTarget::CallTarget(site, call);
		MEMORY_BASIC_INFORMATION info{};
		const bool               queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
		const bool               inGame = queried && info.AllocationBase == ::GetModuleHandleW(nullptr);
		const auto verdict = HookTarget::JudgeCall(target, expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
		if (!PathGuardRules::RightPlace(code) || verdict == HookTarget::CallVerdict::kNotTheCall) {
			logs::warn("Path guard: the game's travel code is not as it should be: not hooked, the game's own fault with a rider who has no path stays");
			return;
		}
		next = reinterpret_cast<SetPathFn>(target);  // before the call is ours: a job thread may be in it at once
		SKSE::GetTrampoline().write_call<PathGuardRules::CALL>(site, &SetPath);
		logs::info("Path guard: hooked the travel of NPCs at middle distance{}",
			verdict == HookTarget::CallVerdict::kChained ? ", in front of another plugin's hook of the same call" : "");
	}
}
