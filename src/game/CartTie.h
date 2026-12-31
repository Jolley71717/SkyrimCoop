#pragma once

// A save loaded while our player rides a cart (a new game's opening) left them tied to the cart of the world that went: in the
// save's cell, but at the cart's place, where no later load and no coc got them out. The game does this without the mod too.
//
// On 1.7.104 (1.5.97 in brackets: the same). What carries an actor is a handle on the actor (+1F0; +1E8), and a controller on its
// 3D that writes the carrier's place each frame (+305230, ID 20318; +2AB050, 19916), out of the carrier's body, which it keeps.
// - Getting off (+6ABC00, ID 37903) clears the handle and takes the controller off (+304FD0, ID 20313; +2AAE00, 19911).
// - A load resets each actor (Actor::Revert, +69B5C0, ID 37653; +5F5CD0, 36645; our player's, +7508A0, ID 40543; +6A9430, 39466,
//   calls it): that clears the handle alone. An NPC's controller goes with its 3D. Our player keeps theirs, and so the tie.
// - Then it ties whoever the save says is carried (+69A5A0, ID 37652; +5F4EA0, 36644), and unties nobody.
// So the controller is taken off, by the game's own function, just before the world goes: what the save ties comes after.
namespace CartTie
{
	// The world goes for a save that is loading (main.cpp, LeaveWorld), in a session or not. Main thread.
	void BeforeLoad();
}
