#pragma once

#include <string>
#include <string_view>

// Quitting while the game's audio thread starts a sound. The shutdown takes the sound outputs away with the game's data (+785670,
// +CD8050) and ends the audio thread only later in the same function (+CCAE20, from +654892). A sound started in between is given an
// output that is gone, a null pointer (+CD7630), and XAudio reads through it: the quit ends as a crash.
namespace QuitSounds
{
	// Puts our gate in front of the start of a sound. Once, before the first tick.
	void Install();

	// From here on no sound starts: it fails the way the game's own start does when it gets no voice. Those that play go on. One just
	// being started is waited for, a second at most. On the main thread, at the quit, before the game takes anything down.
	void Stop();

	// Developer channel, `newsounds off | on | say`: the gate shut and opened again while the game goes on.
	std::string Command(std::string_view a_args);
}
