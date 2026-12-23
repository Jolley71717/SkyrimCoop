#include "game/SaveCall.h"

#include "MainThread.h"
#include "game/HookTarget.h"

#include <Windows.h>

#include <atomic>

namespace SaveCall
{
	namespace
	{
		using WriteFn = std::uintptr_t (*)(void*, void*);

		WriteFn          next = nullptr;  // what the call went to before: SKSE's hook, or the game's function
		Fn               after = nullptr;
		std::atomic<int> depth{ 0 };

		void After()
		{
			try {
				after();
			} catch (const std::exception& e) {
				logs::error("Save: what was placed for the save could not all be taken out again: {}", e.what());
			} catch (...) {
				logs::error("Save: what was placed for the save could not all be taken out again");
			}
		}

		std::uintptr_t Write(void* a_game, void* a_file)
		{
			// Whatever way the call ends: what was placed for it goes, and the next save starts as this one did.
			struct Inner
			{
				Inner() { ++depth; }
				~Inner()
				{
					if (depth.load() == 1) {
						After();
					}
					--depth;
				}
			} inner;
			return next(a_game, a_file);
		}
	}

	bool Install(Fn a_after)
	{
		if (next) {
			return true;
		}
		const auto   site = REL::RelocationID(34818, 35727).address() + (REL::Module::IsSE() ? SITE_SE : SITE);  // +6227F0; SE +586DE0
		const auto   expected = REL::RelocationID(34676, 35599).address();  // +618260; SE +57CCC0
		std::uint8_t code[5]{};
		std::memcpy(code, reinterpret_cast<const void*>(site), sizeof(code));
		const auto               target = HookTarget::CallTarget(site, code);
		MEMORY_BASIC_INFORMATION info{};
		const bool               queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
		const bool               inGame = queried && info.AllocationBase == ::GetModuleHandleW(nullptr);
		const auto verdict = HookTarget::JudgeCall(target, expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
		if (verdict == HookTarget::CallVerdict::kNotTheCall) {
			logs::warn("Save: the game's save does not write the world where it was read (game+{:X}: {:02X}): not hooked; an item of ours lying in a session is not in the saves made there",
				site - REL::Module::get().base(), code[0]);
			return false;
		}
		after = a_after;
		next = reinterpret_cast<WriteFn>(target);
		SKSE::GetTrampoline().write_call<5>(site, &Write);
		logs::info("Save: hooked the game's writing of the world into a save (game+{:X}){}", site - REL::Module::get().base(),
			verdict == HookTarget::CallVerdict::kChained ? ", around SKSE's hook of the same call" : "");
		return true;
	}

	bool Inside()
	{
		return depth.load() > 0 && MainThread::IsMain();
	}
}
