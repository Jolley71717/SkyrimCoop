#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

// When the plugin files are asked about the holders that are not in memory, and what is known of them since (FarHolders).
// Pure rules: the clock comes in as an argument, so this is unit-tested without a game.
namespace FarRules
{
	using Clock = std::chrono::steady_clock;

	class Asker
	{
	public:
		static constexpr auto        FIRST_LOOK = std::chrono::minutes(5);  // one is asked about once away for so long
		static constexpr std::size_t MANY = 1024;                           // this many not asked about yet are not waited for
		// A reading that ended without an answer (a damaged plugin, say) is not begun again before this.
		static constexpr auto AGAIN = std::chrono::minutes(5);

		struct Plan
		{
			std::vector<std::uint32_t> never;  // known to never come
			std::vector<std::uint32_t> ask;    // to be looked up now
		};

		// a_far: those not in memory now. a_reading: the files are being read, nothing more is asked.
		[[nodiscard]] Plan Look(Clock::time_point a_now, const std::vector<std::uint32_t>& a_far, bool a_reading)
		{
			Plan                                                 plan;
			std::unordered_map<std::uint32_t, Clock::time_point> still;
			bool                                                 due = false;
			for (const auto id : a_far) {
				if (const auto it = known.find(id); it != known.end()) {
					if (it->second) {
						plan.never.push_back(id);
					}
					continue;
				}
				const auto it = since.find(id);
				const auto first = it != since.end() ? it->second : a_now;
				still.emplace(id, first);
				due = due || a_now - first >= FIRST_LOOK;
				plan.ask.push_back(id);
			}
			since = std::move(still);
			if (a_reading || a_now < notBefore || (!due && plan.ask.size() < MANY)) {
				plan.ask.clear();
			} else {
				notBefore = a_now + AGAIN;  // until it answers
			}
			return plan;
		}

		// A whole reading of every file: whether each never comes.
		void Answer(std::unordered_map<std::uint32_t, bool> a_answer)
		{
			for (const auto& [id, never] : a_answer) {
				known[id] = never;
			}
			notBefore = {};
		}

	private:
		std::unordered_map<std::uint32_t, bool>              known;
		std::unordered_map<std::uint32_t, Clock::time_point> since;  // first seen far, of those not known
		Clock::time_point                                    notBefore{};
	};
}
