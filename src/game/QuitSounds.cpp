#include "game/QuitSounds.h"

#include "game/QuitSoundRules.h"
#include "game/VtableHook.h"

#include <thread>

namespace QuitSounds
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		// BSXAudio2GameSound's start (slot 11, +CD9790; SE +BFD780): makes the sound's voice, sent to the outputs its form names. Only the
		// audio thread asks for it (+CC9F90; it looks at what the start left in the sound, not at what it answers).
		using StartFn = std::uint64_t (*)(void*);
		constexpr std::size_t START_INDEX = 11;
		StartFn               originalStart = nullptr;

		QuitSoundRules::Gate gate;

		// What the start itself does when it gets no voice: the sound is marked as failed.
		void MarkFailed(void* a_sound)
		{
			static const REL::Relocation<char (*)(void*, char)> mark{ REL::RelocationID(66626, 67872) };  // +CD53D0; SE +BF9590
			mark(a_sound, 0);
		}

		std::uint64_t StartHook(void* a_sound)
		{
			if (!gate.Enter()) {
				MarkFailed(a_sound);
				return 0;
			}
			const auto result = originalStart(a_sound);
			gate.Leave();
			return result;
		}
	}

	void Install()
	{
		const REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_BSXAudio2GameSound[0] };  // +1A21110; SE +175B598
		VtableHook::Slot<StartFn>(vtable.address(), START_INDEX, &StartHook, originalStart, "Quit", "start of a sound");
	}

	void Stop()
	{
		if (!originalStart) {
			return;
		}
		const auto began = Clock::now();
		const auto waited = [&] { return std::chrono::duration_cast<QuitSoundRules::Duration>(Clock::now() - began); };
		const bool still = QuitSoundRules::ShutAndWait(gate, waited, [] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); });
		if (still) {
			logs::info("Quit: no sound starts any more, after {} ms ({} started in this game)", waited().count(), gate.Made());
		} else {
			logs::warn("Quit: a sound is still being started after {} ms: not waited for any longer", waited().count());
		}
	}

	std::string Command(std::string_view a_args)
	{
		if (!originalStart) {
			return "error: the start of a sound is not hooked";
		}
		if (a_args == "off") {
			gate.Shut();
		} else if (a_args == "on") {
			gate.Open();
		} else if (a_args != "say") {
			return "error: usage: newsounds <off | on | say>";
		}
		return std::format("newsounds {}: started={} refused={}", gate.IsShut() ? "off" : "on", gate.Made(), gate.Refused());
	}
}
