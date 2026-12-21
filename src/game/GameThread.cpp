#include "game/GameThread.h"

#include "game/HookTarget.h"

#include <Windows.h>

namespace GameThread
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto INTERVAL = 16ms;
		// A tick queued and not run by then (the stand-in: SKSE's queue is not being run), or none at all from the frame
		// hook by then (the game's main update is not run: a loading screen can do that). Said once a stall.
		constexpr auto STALL = 10s;
		constexpr auto WATCH_EVERY = 1s;

		std::thread::id            loadThread;
		std::atomic<Tick>          tick{ nullptr };
		std::atomic<bool>          queued{ false };
		std::atomic<std::uint64_t> ticks{ 0 };
		Clock::time_point          installedAt;
		// the tick now running (none: 0): when it began, on which thread, and where it is (Stage)
		std::atomic<std::int64_t>  runningSince{ 0 };
		std::atomic<std::uint32_t> runningThread{ 0 };
		std::atomic<const char*>   stage{ "" };
		std::atomic<std::uint32_t> stageForm{ 0 };
		std::atomic<std::int64_t>  stageSince{ 0 };
		std::atomic<std::int64_t>  lastEnded{ 0 };  // when the last tick ended (the frame hook's stall watch)

		// ---- the frame hook ----

		// Main::Update (+658870, AE 36564; SE +5B2FF0, 35565), the game's update of a frame on its main thread, near its end
		// (after the world's, the menus' and the scripts' updates of the frame) asks MemoryManager for the thread's scrap heap
		// (+CDD7E0, AE 68088; SE +C01800, 66841, called with the manager and no name) at +C26 (SE +731), and the call after
		// (+CDFE10) cleans that heap. Main::Update makes that call every frame it runs, whatever the game shows (only its
		// early return while Alt and Tab are held skips it): the tick runs there, on the thread the console's own commands
		// run on, and the scrap the tick's engine calls take is cleaned in the same frame.
		constexpr std::uintptr_t FRAME_CALL = 0xC26;
		constexpr std::uintptr_t FRAME_CALL_SE = 0x731;
		using ScrapFn = void* (*)(void*, const char*);
		ScrapFn nextScrap = nullptr;  // set before the call is written: the game's function, or the hook we chain to
		bool    fromFrame = false;

		std::string DeviceText();
		void        RunTick();

		void GuardedTick()
		{
			// An exception must never escape into the game's update.
			try {
				RunTick();
			} catch (const std::exception& e) {
				runningSince = 0;
				logs::error("Game thread: the tick failed: {}", e.what());
			} catch (...) {
				runningSince = 0;
				logs::error("Game thread: the tick failed");
			}
		}

		void* FrameCall(void* a_manager, const char* a_name)
		{
			if (tick.load(std::memory_order_acquire)) {
				GuardedTick();
			}
			return nextScrap(a_manager, a_name);
		}

		// ---- the stand-in and the stall watch ----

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
				logs::info("Game thread: the first tick ran {} ms after it was set ({}); on the game's main thread: {}",
					std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - installedAt).count(),
					fromFrame ? "the frame hook in the game's main update" : "SKSE's task queue, a stand-in for the frame hook", IsLoadThread() ? "yes" : "NO");
			}
			runningThread = ::GetCurrentThreadId();
			Stage("begun");
			runningSince = NowTicks();
			if (const auto fn = tick.load()) {
				fn();
			}
			runningSince = 0;
			lastEnded = NowTicks();
			queued = false;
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

		void Pump()
		{
			const auto tasks = SKSE::GetTaskInterface();
			auto       queuedAt = Clock::now();
			bool       stallTold = false;
			for (;;) {
				std::this_thread::sleep_for(INTERVAL);
				// One at a time: a queue that is not being run must not fill with ticks.
				if (!queued.exchange(true)) {
					queuedAt = Clock::now();
					stallTold = false;
					tasks->AddTask([] {
						GuardedTick();
						queued = false;
					});
				} else if (!stallTold && Clock::now() - queuedAt >= STALL) {
					stallTold = true;
					// Running and not ended (stuck in the part it names), or never begun (SKSE's queue not run).
					if (runningSince.load() != 0) {
						TellUnended();
					} else {
						logs::warn("Game thread: a tick queued {} s ago has not begun (SKSE's task queue is not being run: a loading screen?); the last one ended in {}; {}",
							std::chrono::duration_cast<std::chrono::seconds>(STALL).count(), stage.load(), DeviceText());
					}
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
		const auto site = REL::RelocationID(35565, 36564).address() + (se ? FRAME_CALL_SE : FRAME_CALL);  // +658870 + C26; SE +5B2FF0 + 731
		const auto expected = REL::RelocationID(66841, 68088).address();                                // +CDD7E0; SE +C01800
		std::uint8_t code[5]{};
		std::memcpy(code, reinterpret_cast<const void*>(site), sizeof(code));
		const auto target = HookTarget::CallTarget(site, code);
		const auto image = reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr));
		MEMORY_BASIC_INFORMATION info{};
		const bool queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
		const bool inGame = queried && reinterpret_cast<std::uintptr_t>(info.AllocationBase) == image;
		const auto verdict = HookTarget::JudgeCall(target, expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
		if (verdict == HookTarget::CallVerdict::kNotTheCall) {
			logs::warn("Game thread: the game's main update does not make the call the frame hook takes (game+{:X}: {:02X} to {:#x}): not hooked, the tick runs on SKSE's task queue",
				site - image, code[0], target);
			return false;
		}
		nextScrap = reinterpret_cast<ScrapFn>(target);
		SKSE::GetTrampoline().write_call<5>(site, &FrameCall);
		fromFrame = true;
		logs::info("Game thread: hooked the game's main update (game+{:X}){}", site - image,
			verdict == HookTarget::CallVerdict::kChained ? ", chained to another plugin's hook of the same call" : "");
		return true;
	}

	bool Install(Tick a_tick)
	{
		if (tick.load()) {
			return true;  // once is enough: a second kDataLoaded (none is expected) changes nothing
		}
		installedAt = Clock::now();
		if (fromFrame) {
			lastEnded = NowTicks();
			tick.store(a_tick, std::memory_order_release);
			std::thread(Watch).detach();
			logs::info("Game thread: ticking once a frame from the game's main update, on its main thread (the frame hook)");
			return true;
		}
		if (!SKSE::GetTaskInterface()) {
			logs::error("Game thread: SKSE gives no task interface; nothing of the plugin runs each frame");
			return false;
		}
		tick = a_tick;
		std::thread(Pump).detach();
		logs::info("Game thread: ticking every {} ms through SKSE's task queue (the frame hook is not written)", INTERVAL.count());
		return true;
	}

	bool FromFrame()
	{
		return fromFrame;
	}

	std::uint64_t Ticks()
	{
		return ticks.load();
	}

	void NoteLoadThread()
	{
		loadThread = std::this_thread::get_id();
	}

	bool IsLoadThread()
	{
		return std::this_thread::get_id() == loadThread;
	}

	void Stage(const char* a_stage, std::uint32_t a_form)
	{
		stage = a_stage;
		stageForm = a_form;
		stageSince = NowTicks();
	}
}
