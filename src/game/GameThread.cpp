#include "game/GameThread.h"

namespace GameThread
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto INTERVAL = 16ms;
		// A tick queued and not run by then: SKSE's queue is not being run (a loading screen can do that). Said once.
		constexpr auto STALL = 10s;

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
				logs::info("Game thread: the first tick ran {} ms after the pump started (SKSE's task queue, a stand-in for the frame hook); "
						   "on the game's main thread: {}",
					std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - installedAt).count(), IsLoadThread() ? "yes" : "NO");
			}
			runningThread = ::GetCurrentThreadId();
			Stage("begun");
			runningSince = NowTicks();
			if (const auto fn = tick.load()) {
				fn();
			}
			runningSince = 0;
			queued = false;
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
						// An exception must never escape into the game's task loop.
						try {
							RunTick();
						} catch (const std::exception& e) {
							runningSince = 0;
							queued = false;
							logs::error("Game thread: the tick failed: {}", e.what());
						} catch (...) {
							runningSince = 0;
							queued = false;
							logs::error("Game thread: the tick failed");
						}
					});
				} else if (!stallTold && Clock::now() - queuedAt >= STALL) {
					stallTold = true;
					// Running and not ended (stuck in the part it names), or never begun (SKSE's queue not run).
					if (const auto since = runningSince.load(); since != 0) {
						const auto form = stageForm.load();
						logs::warn("Game thread: the tick begun {} s ago on thread {} has not ended: it is in {}{} since {} ms; {}",
							std::chrono::duration_cast<std::chrono::seconds>(Clock::duration{ NowTicks() - since }).count(), runningThread.load(), stage.load(),
							form != 0 ? std::format(" ({:08X})", form) : std::string{},
							std::chrono::duration_cast<std::chrono::milliseconds>(Clock::duration{ NowTicks() - stageSince.load() }).count(), DeviceText());
					} else {
						logs::warn("Game thread: a tick queued {} s ago has not begun (SKSE's task queue is not being run: a loading screen?); the last one ended in {}; {}",
							std::chrono::duration_cast<std::chrono::seconds>(STALL).count(), stage.load(), DeviceText());
					}
				}
			}
		}
	}

	bool Install(Tick a_tick)
	{
		if (tick.load()) {
			return true;  // once is enough: a second kDataLoaded (none is expected) changes nothing
		}
		if (!SKSE::GetTaskInterface()) {
			logs::error("Game thread: SKSE gives no task interface; nothing of the plugin runs each frame");
			return false;
		}
		tick = a_tick;
		installedAt = Clock::now();
		std::thread(Pump).detach();
		logs::info("Game thread: ticking every {} ms through SKSE's task queue (the frame hook is not written yet)", INTERVAL.count());
		return true;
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
