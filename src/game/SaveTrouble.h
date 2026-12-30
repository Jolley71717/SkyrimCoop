#pragma once

#include <atomic>

// Whether something of ours failed while a save was made, so that the player is told once for that save. Such a save may lack
// something, or hold something of a session's. No game here: tests/SaveRoundTests.cpp.
class SaveTrouble
{
public:
	// A save begins. What the one before it still has to say is kept, should no frame have come between them.
	void Begun() { making = true; }
	// Something failed. Outside a save it is no save's trouble.
	void Failed()
	{
		if (making) {
			failed = true;
		}
	}
	// The save is over (the first frame after it): whether the player is to be told.
	[[nodiscard]] bool Over()
	{
		making = false;
		return failed.exchange(false);
	}

private:
	std::atomic<bool> making{ false };
	std::atomic<bool> failed{ false };
};
