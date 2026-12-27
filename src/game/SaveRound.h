#pragma once

#include <atomic>
#include <utility>

// What goes around the game's writing of the world into a save, whichever of its calls makes it (SaveCall.h): once before it and
// once after, also when both calls are in one save, or the writing throws. No game here: tests/SaveRoundTests.cpp.
class SaveRound
{
public:
	template <class Before, class Next, class After>
	auto Around(const Before& a_before, const Next& a_next, const After& a_after)
	{
		// Whatever way the call ends: what was placed for it goes, and the next save starts as this one did.
		struct Inner
		{
			SaveRound&   round;
			const After& after;
			const bool   first;

			~Inner()
			{
				if (first) {
					after();
				}
				--round.depth;
			}
		} inner{ *this, a_after, depth++ == 0 };
		if (inner.first) {
			a_before();
		}
		return a_next();
	}

	[[nodiscard]] bool Inside() const { return depth.load() > 0; }

private:
	std::atomic<int> depth{ 0 };
};
