#include "game/LoadCall.h"

#include "game/CallHook.h"
#include "game/HookTarget.h"

#include <Windows.h>

namespace LoadCall
{
	namespace
	{
		// The game passes two (the main object and what kind of load it is); four are passed on, whatever another plugin's hook reads.
		using EmptyFn = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);

		EmptyFn next = nullptr;  // what the call went to before: the game's function, or another plugin's hook
		Fn      before = nullptr;

		std::uintptr_t Empty(std::uintptr_t a_1, std::uintptr_t a_2, std::uintptr_t a_3, std::uintptr_t a_4)
		{
			try {
				before();
			} catch (const std::exception& e) {
				logs::error("Load: what we keep of the world could not all be let go before it went: {}", e.what());
			} catch (...) {
				logs::error("Load: what we keep of the world could not all be let go before it went");
			}
			return next(a_1, a_2, a_3, a_4);
		}
	}

	bool Install(Fn a_before)
	{
		if (next) {
			return true;
		}
		const auto   expected = REL::RelocationID(34869, 35779).address();  // +627680; SE +58A810
		const auto   site = CallHook::Where(REL::RelocationID(34677, 35600).address(), REL::Module::IsSE() ? SITE_SE : SITE, expected);  // +618970; SE +57D1A0
		std::uint8_t code[5]{};
		std::memcpy(code, reinterpret_cast<const void*>(site), sizeof(code));
		const auto               target = HookTarget::CallTarget(site, code);
		MEMORY_BASIC_INFORMATION info{};
		const bool               queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
		const bool               inGame = queried && info.AllocationBase == ::GetModuleHandleW(nullptr);
		const auto verdict = HookTarget::JudgeCall(target, expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
		if (verdict == HookTarget::CallVerdict::kNotTheCall) {
			logs::warn("Load: the game does not empty the world where it was read (game+{:X}: {:02X}): not hooked; a load refused in the game's box is taken for a real one",
				site - REL::Module::get().base(), code[0]);
			return false;
		}
		before = a_before;
		next = reinterpret_cast<EmptyFn>(target);
		SKSE::GetTrampoline().write_call<5>(site, &Empty);
		logs::info("Load: hooked the game's emptying of the world for a save (game+{:X}){}", site - REL::Module::get().base(),
			verdict == HookTarget::CallVerdict::kChained ? ", around another plugin's hook of the same call" : "");
		return true;
	}

	bool Installed() { return next != nullptr; }
}
