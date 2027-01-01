#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

// Whether a sound may start (QuitSounds.h), asked on the game's audio thread, and shut from the main thread at the quit. Whoever shuts
// it knows, once Empty, that no sound is being started and none will be.
namespace QuitSoundRules
{
	using Duration = std::chrono::milliseconds;

	// How long the quit waits for a sound that is just being started. A quit that hangs is worse than the crash this avoids.
	inline constexpr Duration LIMIT{ 1000 };

	class Gate
	{
	public:
		// Counted as inside before it looks, and Shut shuts before it counts (all in one order): one of the two sees the other.
		[[nodiscard]] bool Enter()
		{
			inside.fetch_add(1);
			if (!shut.load()) {
				made.fetch_add(1, std::memory_order_relaxed);
				return true;
			}
			inside.fetch_sub(1);
			refused.fetch_add(1, std::memory_order_relaxed);
			return false;
		}
		void Leave() { inside.fetch_sub(1); }

		void Shut() { shut.store(true); }
		void Open() { shut.store(false); }

		[[nodiscard]] bool          IsShut() const { return shut.load(); }
		[[nodiscard]] bool          Empty() const { return inside.load() == 0; }
		[[nodiscard]] std::uint64_t Made() const { return made.load(std::memory_order_relaxed); }
		[[nodiscard]] std::uint64_t Refused() const { return refused.load(std::memory_order_relaxed); }

	private:
		std::atomic<std::uint32_t> inside{ 0 };
		std::atomic<bool>          shut{ false };
		std::atomic<std::uint64_t> made{ 0 };
		std::atomic<std::uint64_t> refused{ 0 };
	};

	// Shuts the gate and waits until nobody is inside, a_limit at most. a_waited(): since the start; a_rest(): a moment for the other
	// thread. False: one is still inside.
	template <class Waited, class Rest>
	bool ShutAndWait(Gate& a_gate, Waited a_waited, Rest a_rest, Duration a_limit = LIMIT)
	{
		a_gate.Shut();
		while (!a_gate.Empty()) {
			if (a_waited() >= a_limit) {
				return false;
			}
			a_rest();
		}
		return true;
	}
}
