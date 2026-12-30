#pragma once

// Which of the holders LootSync waits for never come: in no plugin of this load order, or deleted by the last one that has it.
// The game keeps no list of the references it has not loaded, so the plugin files are asked, on a thread of their own, once some
// have been away for a while (FarRules::Asker). Only a whole reading of every file says "never"; anything else leaves them waiting.
namespace FarHolders
{
	using Clock = std::chrono::steady_clock;

	// The holders known to never come, of those far. a_far(): the ids of those far and not in memory. Main thread's tick, about each second.
	[[nodiscard]] std::vector<std::uint32_t> Never(Clock::time_point a_now, const std::function<std::vector<std::uint32_t>()>& a_far);
}
