#pragma once

#include <cstdint>

// Quitting with a ragdoll that was just made or taken away. Its contact listener is changed by the next frame: until then the ragdoll and
// its world wait on a list (+7DCC30, emptied by +7DC990), which holds a reference to each. The shutdown does not empty it, and what it
// takes down itself can add to it. The list lets go only as the process ends (+17A05C0), when their memory is gone: the quit ends as a
// crash (+AA2776).
namespace QuitContacts
{
	// From the list's start to its count, as its own release reads it (+7DCFF0).
	inline constexpr std::uintptr_t COUNT_AT = 0x828;
	inline constexpr std::uint32_t  MOST = 10000;  // more than this is no count

	enum class What : std::uint8_t
	{
		kEmpty,
		kForget,
		kNotAsRead,
	};
	[[nodiscard]] constexpr What Judge(std::uintptr_t a_list, std::uintptr_t a_count, std::uint32_t a_waiting)
	{
		if (a_count - a_list != COUNT_AT || a_waiting > MOST) {
			return What::kNotAsRead;
		}
		return a_waiting == 0 ? What::kEmpty : What::kForget;
	}

	// Forgets whoever still waits, without letting go of them. On the main thread, right after the game's shutdown: nothing is added any
	// more (+7D9AA0), and Windows takes the memory back.
	void Forget();
}
