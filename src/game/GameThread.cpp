#include "game/GameThread.h"

#include "MainThread.h"
#include "game/CallHook.h"
#include "game/HookTarget.h"
#include "game/Pings.h"
#include "game/QuitContacts.h"
#include "game/SaveTrouble.h"
#include "TickRules.h"

#include <Windows.h>

namespace GameThread
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		// No tick from the frame hook by then (the game's main update is not run: a loading screen can do that), or one
		// that has not ended. Said once a stall.
		constexpr auto STALL = 10s;
		constexpr auto WATCH_EVERY = 1s;

		std::atomic<Tick>          tick{ nullptr };
		std::atomic<std::uint64_t> ticks{ 0 };
		Clock::time_point          installedAt;
		// the tick now running (none: 0): when it began, on which thread, and where it is (Stage)
		std::atomic<std::int64_t>  runningSince{ 0 };
		std::atomic<std::uint32_t> runningThread{ 0 };
		std::atomic<const char*>   stage{ "" };
		std::atomic<std::uint32_t> stageForm{ 0 };
		std::atomic<std::int64_t>  stageSince{ 0 };
		std::atomic<std::int64_t>  lastEnded{ 0 };  // when the last tick ended (the frame hook's stall watch)
		std::atomic<bool>          over{ false };   // the game quits: no tick any more, and the stall watch ends
		SaveTrouble                saveTrouble;
		TickRules::Failures        failures;         // the tick's thread alone, as broken
		TickRules::Skipped         skipped;          // so too
		bool                       broken = false;

		// ---- the frame hook ----

		// Main::Update (+658870, AE 36564; SE +5B2FF0, 35565), the game's update of a frame on its main thread, near its end
		// (after the world's, the menus' and the scripts' updates of the frame) asks MemoryManager for the thread's scrap heap
		// (+CDD7E0, AE 68088; SE +C01800, 66841, called with the manager and no name) at +C26 (SE +731), and the call after
		// (+CDFE10) cleans that heap. Main::Update makes that call every frame it runs, whatever the game shows (only its
		// early return while Alt and Tab are held skips it): the tick runs there, on the thread the console's own commands
		// run on, and the scrap the tick's engine calls take is cleaned in the same frame.
		constexpr std::uintptr_t FRAME_CALL = 0xC26;
		constexpr std::uintptr_t FRAME_CALL_SE = 0x731;
		constexpr std::size_t    CLEAN_WITHIN = 0x20;  // from that call to the one that cleans the heap
		using ScrapFn = void* (*)(void*, const char*);
		ScrapFn nextScrap = nullptr;  // set before the call is written: the game's function, or the hook we chain to
		bool    fromFrame = false;
		bool    hookFailed = false;  // HookFrame found the call not as read: no tick, multiplayer off this run

		std::string DeviceText();
		void        RunTick();

		void GuardedTick()
		{
			// An exception must never escape into the game's update. Each part has its own guard (Part); this one is for what stands
			// between them. A tick that fails each time may never come to the pings' part: the wheel is closed here then, or our player
			// could not look round any more.
			try {
				RunTick();
			} catch (const std::exception& e) {
				runningSince = 0;
				logs::error("Game thread: the tick failed: {}", e.what());
				Pings::CallOff();
			} catch (...) {
				runningSince = 0;
				logs::error("Game thread: the tick failed");
				Pings::CallOff();
			}
		}

		void* FrameCall(void* a_manager, const char* a_name)
		{
			if (tick.load(std::memory_order_acquire)) {
				GuardedTick();
			}
			return nextScrap(a_manager, a_name);
		}

		// ---- the quit ----

		// The game's loop (+651300, ID 36544; SE +5AF3D0, 35551): Windows' messages, a frame (Main::Update), then the look at
		// the quit flag, which every way of quitting sets and which ends it. After it comes the one call of the shutdown
		// (+654610, ID 36551; SE +5AF560, 35552): in the loop's own function, on SE in the one around it (+5ACBD0, 35545). Up
		// to that call the engine, the sockets and Steam are all still there.
		constexpr std::uintptr_t UPDATE_CALL = 0x160;  // in the loop
		constexpr std::uintptr_t UPDATE_CALL_SE = 0x11F;
		constexpr std::uintptr_t SHUTDOWN_CALL = 0x1AE;   // in the loop
		constexpr std::uintptr_t SHUTDOWN_CALL_SE = 0x35;  // in the function around it
		using UpdateFn = void (*)(RE::Main*);
		using ShutdownFn = void (*)();
		UpdateFn          update = nullptr;  // each set before its call is written: the game's function, or the hook we chain to
		ShutdownFn        shutdown = nullptr;
		std::atomic<Tick> atQuit{ nullptr };

		// Closing the window destroys it and sets the quit flag (+65F270), and with bAlwaysActive on the loop draws one more
		// frame without a window: Direct3D has no back buffer to give (E_INVALIDARG), and +1012480 uses the one it did not get,
		// a crash at +1012512. With bAlwaysActive off the loop does not draw then, as the window is not the active one. We are
		// who turns it on in a session (Background.h), so that frame is left out: the same way out of the loop as the game's own.
		// Not covered: a window closed while a frame waits for a load and answers Windows' messages itself (+743090, +659EA0):
		// that frame is begun already.
		void UpdateCall(RE::Main* a_main)
		{
			if (a_main->GetRuntimeData().quitGame) {
				logs::info("Game thread: the window was closed: no frame is drawn after it");
				return;
			}
			update(a_main);
		}

		void ShutdownCall()
		{
			tick.store(nullptr, std::memory_order_release);
			over = true;  // the stall watch asks the renderer's device, which the shutdown takes down
			try {
				if (const auto fn = atQuit.load(std::memory_order_acquire)) {
					fn();
				}
			} catch (const std::exception& e) {
				logs::error("Game thread: our end of the session failed: {}", e.what());
			} catch (...) {
				logs::error("Game thread: our end of the session failed");
			}
			shutdown();
			QuitContacts::Forget();  // after it: the shutdown can add to that list
		}

		// What the game's code at a_site calls now, against the function it should call there.
		struct Site
		{
			HookTarget::CallVerdict verdict;
			std::uintptr_t          target;
			std::uint8_t            first;  // the byte there: E8 is a call
		};

		Site Read(std::uintptr_t a_site, std::uintptr_t a_expected)
		{
			std::uint8_t code[5]{};
			std::memcpy(code, reinterpret_cast<const void*>(a_site), sizeof(code));
			const auto target = HookTarget::CallTarget(a_site, code);
			const auto image = reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr));
			MEMORY_BASIC_INFORMATION info{};
			const bool queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
			const bool inGame = queried && reinterpret_cast<std::uintptr_t>(info.AllocationBase) == image;
			return { HookTarget::JudgeCall(target, a_expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame), target, code[0] };
		}

		std::string_view Chained(const Site& a_site)
		{
			return a_site.verdict == HookTarget::CallVerdict::kChained ? ", chained to another plugin's hook of the same call"sv : ""sv;
		}

		// ---- the stall watch ----

		// The renderer's D3D11 device as a stall is told: whether it was removed (GetDeviceRemovedReason: S_OK while it
		// lives; DXGI_ERROR_DEVICE_HUNG 887A0006, _REMOVED 887A0005, _RESET 887A0007, DRIVER_INTERNAL_ERROR 887A0020). A
		// removed device stalls the main thread for good in the engine's wait for a GPU query (+100C560, the dynamic
		// vertex buffers' ring: ID3D11DeviceContext::GetData failing is retried each 1 ms, never given up), as the VM's
		// stalls in travel had it under Scaleform. The device is free-threaded: asked from this thread.
		std::string DeviceText()
		{
			const auto device = RE::BSGraphics::Renderer::GetDevice();
			if (!device) {
				return "the renderer's device: none";
			}
			const auto reason = static_cast<std::uint32_t>(device->GetDeviceRemovedReason());
			return reason == 0 ? std::string{ "the renderer's device: not removed" } : std::format("the renderer's device: removed, reason {:08X}", reason);
		}

		std::int64_t NowTicks()
		{
			return Clock::now().time_since_epoch().count();
		}

		void RunTick()
		{
			const auto count = ++ticks;
			if (count == 1) {
				logs::info("Game thread: the first tick ran {} ms after it was set (the frame hook in the game's main update); on the game's main thread: {}",
					std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - installedAt).count(), MainThread::IsMain() ? "yes" : "NO");
			}
			runningThread = ::GetCurrentThreadId();
			Stage("begun");
			runningSince = NowTicks();
			if (const auto fn = tick.load()) {
				fn();
			}
			runningSince = 0;
			lastEnded = NowTicks();
		}

		void TellUnended()
		{
			const auto since = runningSince.load();
			const auto form = stageForm.load();
			logs::warn("Game thread: the tick begun {} s ago on thread {} has not ended: it is in {}{} since {} ms; {}",
				std::chrono::duration_cast<std::chrono::seconds>(Clock::duration{ NowTicks() - since }).count(), runningThread.load(), stage.load(),
				form != 0 ? std::format(" ({:08X})", form) : std::string{},
				std::chrono::duration_cast<std::chrono::milliseconds>(Clock::duration{ NowTicks() - stageSince.load() }).count(), DeviceText());
		}

		// The frame hook's watch: a tick that does not end, or no tick at all for STALL, said once each stall.
		void Watch()
		{
			bool told = false;
			for (;;) {
				std::this_thread::sleep_for(WATCH_EVERY);
				if (over) {
					return;
				}
				const auto running = runningSince.load();
				const auto ended = lastEnded.load();
				const auto now = NowTicks();
				const bool unended = running != 0 && Clock::duration{ now - running } >= STALL;
				const bool none = running == 0 && ended != 0 && Clock::duration{ now - ended } >= STALL;
				if (!unended && !none) {
					told = false;
					continue;
				}
				if (told) {
					continue;
				}
				told = true;
				if (unended) {
					TellUnended();
				} else {
					logs::warn("Game thread: no tick for {} s (the game's main update is not run: a loading screen?); the last one ended in {}; {}",
						std::chrono::duration_cast<std::chrono::seconds>(Clock::duration{ now - ended }).count(), stage.load(), DeviceText());
				}
			}
		}
	}

	bool HookFrame()
	{
		if (fromFrame) {
			return true;
		}
		const bool se = REL::Module::IsSE();
		const auto frame = REL::RelocationID(35565, 36564).address();  // +658870; SE +5B2FF0
		auto       site = frame + (se ? FRAME_CALL_SE : FRAME_CALL);  // +658870 + C26; SE +5B2FF0 + 731
		const auto expected = REL::RelocationID(66841, 68088).address();                                // +CDD7E0; SE +C01800
		const auto image = REL::Module::get().base();
		auto       found = Read(site, expected);
		if (found.verdict == HookTarget::CallVerdict::kNotTheCall) {
			// An older build of the line (1.6.640 has it elsewhere): found by the call that comes next, the heap's cleaning.
			// Of the update's two calls for the heap only this one has it.
			const auto clean = REL::RelocationID(66890, 68151).address();  // +CDFE10; SE +C03C70
			if (const auto there = CallHook::OnlyCallBefore(frame, expected, clean, CLEAN_WITHIN)) {
				site = there;
				found = Read(site, expected);
				logs::info("Game thread: the frame's call found by the one after it (the update's +{:X})", site - frame);
			}
		}
		if (found.verdict == HookTarget::CallVerdict::kNotTheCall) {
			logs::error("Game thread: the game's main update does not make the call the frame hook takes (game+{:X}: {:02X} to {:#x}): not hooked; multiplayer is off this run",
				site - image, found.first, found.target);
			hookFailed = true;
			return false;
		}
		nextScrap = reinterpret_cast<ScrapFn>(found.target);
		SKSE::GetTrampoline().write_call<5>(site, &FrameCall);
		fromFrame = true;
		logs::info("Game thread: hooked the game's main update (game+{:X}){}", site - image, Chained(found));
		return true;
	}

	void HookQuit()
	{
		const bool se = REL::Module::IsSE();
		const auto image = REL::Module::get().base();
		const auto loop = REL::RelocationID(35551, 36544).address();      // +651300; SE +5AF3D0
		const auto frame = loop + (se ? UPDATE_CALL_SE : UPDATE_CALL);    // +651460; SE +5AF4EF
		const auto drawn = Read(frame, REL::RelocationID(35565, 36564).address());  // +658870; SE +5B2FF0
		if (drawn.verdict == HookTarget::CallVerdict::kNotTheCall) {
			logs::warn("Game thread: the game's loop does not call its update as read (game+{:X}: {:02X} to {:#x}): left alone; closing the window in a session can crash",
				frame - image, drawn.first, drawn.target);
		} else {
			update = reinterpret_cast<UpdateFn>(drawn.target);
			SKSE::GetTrampoline().write_call<5>(frame, &UpdateCall);
			logs::info("Game thread: no frame is drawn once the window is closed (game+{:X}){}", frame - image, Chained(drawn));
		}

		const auto end = REL::RelocationID(35545, 36544).address() + (se ? SHUTDOWN_CALL_SE : SHUTDOWN_CALL);  // +6514AE; SE +5ACC05
		const auto ended = Read(end, REL::RelocationID(35552, 36551).address());                                 // +654610; SE +5AF560
		if (ended.verdict == HookTarget::CallVerdict::kNotTheCall) {
			logs::warn("Game thread: the game does not call its shutdown as read (game+{:X}: {:02X} to {:#x}): left alone; the friends of a player who quits wait for the time-out",
				end - image, ended.first, ended.target);
			return;
		}
		shutdown = reinterpret_cast<ShutdownFn>(ended.target);
		SKSE::GetTrampoline().write_call<5>(end, &ShutdownCall);
		logs::info("Game thread: the session ends before the game's shutdown (game+{:X}){}", end - image, Chained(ended));
	}

	bool Install(Tick a_tick, Tick a_quit)
	{
		if (tick.load()) {
			return true;  // once is enough: a second kDataLoaded (none is expected) changes nothing
		}
		installedAt = Clock::now();
		if (fromFrame) {
			lastEnded = NowTicks();
			atQuit.store(a_quit, std::memory_order_release);
			tick.store(a_tick, std::memory_order_release);
			std::thread(Watch).detach();
			logs::info("Game thread: ticking once a frame from the game's main update, on its main thread (the frame hook)");
			return true;
		}
		// No tick on SKSE's task queue instead: it runs on the game's job threads once a world is loaded, and every game
		// write of the tick would race the engine (F4Multiplayer's rule: no frame hook, nothing runs).
		hookFailed = true;
		logs::error("Game thread: the frame hook is not written (said above); multiplayer is OFF this run: nothing of the plugin runs each frame, no session starts");
		return false;
	}

	bool FromFrame()
	{
		return fromFrame;
	}

	const char* HookState()
	{
		return fromFrame ? "hooked" : (hookFailed ? "failed" : "pending");
	}

	std::uint64_t Ticks()
	{
		return ticks.load();
	}

	void PartFailed(const char* a_name, bool a_session, const char* a_why)
	{
		SaveFailed();
		// Nothing here may cost the parts after it their turn: each in a guard of its own.
		try {
			const std::string at = stage.load();  // a part can say where in it it is
			switch (failures.Failed(a_name, Clock::now(), a_session)) {
			case TickRules::Do::kSay:
				logs::error("Game thread: {} failed{}: {} (said once; what comes after it goes on)", a_name, at == a_name ? "" : " in " + at, a_why);
				break;
			case TickRules::Do::kEnd:
				broken = true;
				break;
			case TickRules::Do::kNothing:
				break;
			}
		} catch (...) {
		}
		try {
			Pings::CallOff();  // it may have been the pings' part: the wheel is closed, or our player could not look round any more
		} catch (...) {
		}
	}

	void SaveBegun() { saveTrouble.Begun(); }
	void SaveFailed() { saveTrouble.Failed(); }
	bool SaveOver() { return saveTrouble.Over(); }

	Heard MessageFailed(std::uint32_t a_kind, bool a_vital, const char* a_why)
	{
		if (a_vital) {
			logs::error("Game thread: message {} of the session failed, and it can't go on without it: {}", a_kind, a_why);
			return Heard::kEnds;
		}
		const auto say = skipped.Failed(a_kind);
		if (say.log) {
			logs::error("Game thread: message {} of the session failed and is left out: {} (said once for its kind; the others are read)", a_kind, a_why);
		}
		return say.player ? Heard::kFirstSkipped : Heard::kSkipped;
	}

	bool Broken()
	{
		return std::exchange(broken, false);
	}

	void ForgetFailures()
	{
		failures.Forget();
		skipped.Forget();
		broken = false;
	}

	void Stage(const char* a_stage, std::uint32_t a_form)
	{
		stage = a_stage;
		stageForm = a_form;
		stageSince = NowTicks();
	}
}
