#pragma once

// The game ends when an NPC at middle distance (process level 1) is to travel while it gets on or off a horse, with or
// without this mod. Its travel procedure for that distance (+4893D0, ID 29199) asks first whether the NPC gets on or off
// (+45C650); if so it makes no path, but still hands over the stored one (+48965F), which is null when the NPC had none.
// The path's receiver reads it at once (+11CC0A0), and the game is gone. The near and the far procedure (+488980, +4899C0)
// hand over only a path they just made. 1.5.97 has the same gap (+427730, ID 28447).
//
// This stands on that one call. With a path the call goes on as it came. With none the answer is "not taken", the game's own
// for a path it cannot use: the procedure returns, and asks again at its next update, when the NPC is on or off the horse.
//
// Only where the code around the call is the game's own as read; else nothing is written, and the log says so.
namespace PathGuard
{
	void Install();
}
