#pragma once

// The game stands still for good when too many bodies lie in one heap, with or without this mod. The physics works out a
// heap of touching bodies in one buffer, made once at the start (+104B780, ID 77856) with a fixed 4 MB (+20D1774, no
// setting). Before each step it asks whether the largest heap fits (+B6E1B0; +10E0B90). If not, the step does nothing and
// answers 1, and the time does not move on. The loop around it (+104AC30, ID 77851) steps until the time has come to its
// mark, so it asks the same again for ever, and the main thread waits for it.
//
// Seen once, read from the hung game: fourteen of twenty skeletons a quest's script had killed in a row had come to lie on
// one spot. Their heap needed 4,252,672 bytes of 4,194,304.
//
// This stands on that loop's one call of the step (+B5B0B0, ID 61410). When the step answers 1, a buffer of twice the size
// takes the old one's place while nobody has any of it, and the game's own next try fits. The game frees the buffer it has
// as it quits; the smaller ones stay until then.
//
// Only where the call and the buffer are as read; else nothing is written, and the log says so. The Special Edition's
// (1.5.97) code was not read for this: off there (src/RuntimeFeatures.h).
namespace SolverRoom
{
	void Install();
}
