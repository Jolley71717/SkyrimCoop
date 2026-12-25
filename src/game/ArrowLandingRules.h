#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

// One landing arrow at a time adds itself to the game's list of quivering ones (src/game/ArrowLandings.h). No game here:
// tests/ArrowLandingTests.cpp.
namespace ArrowLandingRules
{
	// The first whole instructions of the game's add, read in the two executables; none cares where it stands. Any other
	// start is another version's or another mod's, and is left alone (EntryHook.h).
	inline constexpr std::array<std::uint8_t, 15> START_AE{ 0x40, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0xC7, 0x44, 0x24, 0x20, 0xFE, 0xFF, 0xFF, 0xFF };
	inline constexpr std::array<std::uint8_t, 12> START_SE{ 0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x85, 0xD2 };

	class Gate
	{
	public:
		// Runs a_add while no other thread is in it. The lock lets a thread that holds it in again, so it can never wait for itself.
		template <class Add>
		void Pass(Add&& a_add)
		{
			std::unique_lock lock{ one, std::try_to_lock };
			if (!lock.owns_lock()) {
				met.fetch_add(1, std::memory_order_relaxed);
				lock.lock();
			}
			adds.fetch_add(1, std::memory_order_relaxed);
			a_add();
		}

		[[nodiscard]] std::uint64_t Adds() const { return adds.load(std::memory_order_relaxed); }
		[[nodiscard]] std::uint64_t Met() const { return met.load(std::memory_order_relaxed); }  // those that had to wait: two landed at once

	private:
		std::recursive_mutex       one;
		std::atomic<std::uint64_t> adds = 0;
		std::atomic<std::uint64_t> met = 0;
	};
}
