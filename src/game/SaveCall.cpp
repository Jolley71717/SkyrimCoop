#include "game/SaveCall.h"

#include "MainThread.h"
#include "game/GameThread.h"
#include "game/HookTarget.h"
#include "game/SaveRound.h"

#include <Windows.h>

namespace SaveCall
{
	namespace
	{
		using WriteFn = std::uintptr_t (*)(void*, void*);

		WriteFn   next = nullptr;       // what each call went to before: SKSE's hook, or the game's function
		WriteFn   nextOther = nullptr;  // 1.5.97's other call
		Fn        before = nullptr;
		Fn        after = nullptr;
		SaveRound round;

		void Before()
		{
			GameThread::SaveBegun();  // ahead of SKSE's word of the save: a failure from here on is this save's
			if (!before) {
				return;
			}
			try {
				before();
			} catch (const std::exception& e) {
				logs::error("Save: what must not be in the save could not all be taken out: {}", e.what());
				GameThread::SaveFailed();
			} catch (...) {
				logs::error("Save: what must not be in the save could not all be taken out");
				GameThread::SaveFailed();
			}
		}
		void After()
		{
			if (!after) {
				return;
			}
			try {
				after();
			} catch (const std::exception& e) {
				logs::error("Save: what was placed for the save could not all be taken out again: {}", e.what());
			} catch (...) {
				logs::error("Save: what was placed for the save could not all be taken out again");
			}
		}

		std::uintptr_t Through(WriteFn a_next, void* a_game, void* a_file)
		{
			return round.Around(Before, [&] { return a_next(a_game, a_file); }, After);
		}
		std::uintptr_t Write(void* a_game, void* a_file) { return Through(next, a_game, a_file); }
		std::uintptr_t WriteOther(void* a_game, void* a_file)
		{
			logs::info("Save: the game writes this one from its other call");
			return Through(nextOther, a_game, a_file);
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

	namespace
	{
		constexpr bool AllKnown(std::uintptr_t a_call, std::uintptr_t a_site, std::uintptr_t a_other) { return a_call == a_site || a_call == a_other; }
	}

	bool InstallOther(Fn a_before)
	{
		if (before) {
			return true;
		}
		const auto     site = REL::RelocationID(34818, 35727).address() + (REL::Module::IsSE() ? SITE_SE : SITE);  // +6227F0; SE +586DE0
		const auto     write = REL::RelocationID(34676, 35599).address();                                          // +618260; SE +57CCC0
		std::uintptr_t other = 0;
		std::uintptr_t target = 0;
		bool           chained = false;
		if (REL::Module::IsSE()) {
			other = site - SITE_SE + OTHER_SITE_SE;  // SE +587728, in +5875F0 (34823), which no other version has
			std::uint8_t code[5]{};
			std::memcpy(code, reinterpret_cast<const void*>(other), sizeof(code));
			target = HookTarget::CallTarget(other, code);
			MEMORY_BASIC_INFORMATION info{};
			const bool               queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
			const bool               inGame = queried && info.AllocationBase == ::GetModuleHandleW(nullptr);
			const auto               verdict = HookTarget::JudgeCall(target, write, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
			chained = verdict == HookTarget::CallVerdict::kChained;
			if (verdict == HookTarget::CallVerdict::kNotTheCall) {
				logs::warn("Save: the game's other way of saving is not where it was read (game+{:X}: {:02X}): not hooked", other - REL::Module::get().base(), code[0]);
				return false;
			}
		}
		const auto text = REL::Module::get().segment(REL::Segment::textx);
		for (const auto at : HookTarget::FindCalls(text.address(), { reinterpret_cast<const std::uint8_t*>(text.address()), text.size() }, [&](std::uintptr_t a_target) { return a_target == write; })) {
			if (const auto call = text.address() + at; !AllKnown(call, site, other)) {
				logs::warn("Save: this version of the game writes a save from game+{:X} too, a way not read: what must not be in a save is not made", call - REL::Module::get().base());
				return false;
			}
		}
		before = a_before;
		if (other != 0) {
			nextOther = reinterpret_cast<WriteFn>(target);
			SKSE::GetTrampoline().write_call<5>(other, &WriteOther);
		}
		logs::info("Save: every way the game writes the world into a save is known{}{}", other != 0 ? ", and its other one is hooked" : "", chained ? ", around SKSE's hook of it" : "");
		return true;
	}

	bool Inside()
	{
		return after && round.Inside() && MainThread::IsMain();
	}
}
