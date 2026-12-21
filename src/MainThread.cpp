#include "MainThread.h"

#include "MainQueue.h"
#include "game/GameThread.h"

#include <Windows.h>

namespace MainThread
{
	namespace
	{
		// A long queue is said once: the tick may not be running (a loading screen holds the main update).
		constexpr std::size_t WARN_AT = 256;

		std::thread::id   mainThread;
		MainQueue         queue;
		OffThreadTally    offThread;
		std::atomic<std::uint64_t> dropped{ 0 };
		HookThreads::Record        hooks;
		std::atomic<bool> longTold{ false };
	}

	void NoteMain()
	{
		mainThread = std::this_thread::get_id();
	}

	bool IsMain()
	{
		return std::this_thread::get_id() == mainThread;
	}

	void Post(std::function<void()> a_work)
	{
		queue.Post(std::move(a_work));
		if (const auto waiting = queue.Waiting(); waiting > WARN_AT && !longTold.exchange(true)) {
			logs::warn("Main thread: {} pieces of work wait for it (the frame hook {}; {} ticks so far); none is dropped", waiting, GameThread::HookState(),
				GameThread::Ticks());
		}
	}

	std::size_t Drain()
	{
		return queue.Drain();
	}

	std::size_t PostedMost()
	{
		return queue.Most();
	}

	std::size_t Waiting()
	{
		return queue.Waiting();
	}

	void Assert(std::string_view a_where)
	{
		if (IsMain()) {
			return;
		}
		if (offThread.Note(a_where)) {
			logs::error("Main thread: {} ran off the game's main thread (thread {}); counted in `status` as offThread", a_where, ::GetCurrentThreadId());
		}
	}

	bool Allowed(std::string_view a_where)
	{
		if (IsMain()) {
			return true;
		}
		dropped.fetch_add(1, std::memory_order_relaxed);
		if (offThread.Note(a_where)) {
			logs::error("Main thread: {} was asked off the game's main thread (thread {}) and was not done; counted in `status` as offThread and dropped", a_where,
				::GetCurrentThreadId());
		}
		return false;
	}

	bool MayWrite(const void* a_object, std::string_view a_where)
	{
		return OwnUpdate::Of(a_object) || Allowed(a_where);
	}

	std::uint64_t OffThread()
	{
		return offThread.Count();
	}

	std::uint64_t Dropped()
	{
		return dropped.load(std::memory_order_relaxed);
	}

	void Saw(Hook a_hook)
	{
		hooks.Note(a_hook, IsMain(), [] { return GameThread::Ticking(); });
	}

	std::string HooksText()
	{
		return hooks.Text();
	}
}
