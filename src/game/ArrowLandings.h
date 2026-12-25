#pragma once

#include <string>

// A fault of the game's own that many arrows landing at once bring out, with or without this mod. An arrow that sticks in
// something quivers for a moment, and for that its impact step (ArrowProjectile's, +7DDEC0, ID 43697; SE +731FE0, 42534)
// adds it to a list of the projectile manager (+0x58, 44 bytes each; the add: +7F8670, 44096; SE +74A620, 42916). The
// manager's update (+7F7DE0, 44093; SE +749D50, 42913) gives each projectile's update to the game's job threads
// (+803D60, 44231), so two arrows can add at the same time, and nothing locks the list. When it is full both move it to a
// bigger block and both free the old one, and the game crashes then or later. Seen in a crash on 1.7.104: one 176 byte
// block (four entries) freed by two threads.
//
// So one add at a time, by a lock of ours round the whole add. Read in both versions:
// - the add has that one caller, and nothing else puts anything into this list;
// - the only one that goes through it and takes things out is the manager's update itself, after it has waited for the jobs
//   it gave out (+EBB1D0; SE +C31EA0), so it cannot run beside their adds. Its other lists have other users, not this one.
// - the manager's own lock (+0x50) is for those other lists: neither the add nor the pass over this one takes it. It is
//   held while projectiles are ended and taken from their cells, so ours is one of its own: nothing waits for it but another add.
//
// Only where the add starts as it was read. If another mod has changed it, it is left as it is, and the log says so.
namespace ArrowLandings
{
	void Install();

	// "adds=<landed since the start> met=<of those, how many had to wait for another>", for the "shots" command.
	[[nodiscard]] std::string Describe();
}
