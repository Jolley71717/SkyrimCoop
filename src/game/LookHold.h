#pragma once

// Our player's looking about, kept from the mouse and the right stick for a while (the ping wheel; Pings.cpp): the rule alone.
// The game asks a flag of each of its input handlers before it hands it an event, sets it once, as it makes the handler, and never
// again (PlayerInputHandler::inputEventHandlingEnabled, +8). So whoever turns the look handler's off must turn it on again: no
// load and no menu does. Walking, attacking and every release of a button go on as ever.
//
// It gives back only what it took: found off, the flag is somebody else's matter. tests/PingWheelTests.cpp. No destructor
// gives back: the one there is lives as long as the game, whose handler is gone by then.
class LookHold
{
public:
	void Take(bool* a_enabled)
	{
		if (!taken && a_enabled && *a_enabled) {
			*a_enabled = false;
			taken = a_enabled;
		}
	}
	void GiveBack()
	{
		if (taken) {
			*taken = true;
			taken = nullptr;
		}
	}
	[[nodiscard]] bool Holds() const { return taken != nullptr; }

private:
	bool* taken = nullptr;
};
