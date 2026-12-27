#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// The friends who play their own opening while our player plays ours (docs/DESIGN.md, "Friends in the opening"): each shown
// here by a figure that touches nothing, and our player said to them. Only what a figure needs passes (Protocol::OpeningPart),
// and nothing of it reaches our opening's quest, scenes, people or save.
//
// On the ride to Helgen a figure takes a free place on our own cart, in the pose of a prisoner. In the keep, the cave and
// outside again it walks where its friend walks, with their face and in what they wear, when both are in the same part of it.
// It is seen through as it comes very near, and as its friend is not heard any more.
// Main thread.
namespace OpeningGhosts
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// What mods add to our player's looks, read and sent by the session: a_again, all of it from the start.
	using ModLooksFn = std::function<void(bool a_again, const std::function<void(std::vector<std::uint8_t>)>& a_say)>;

	// Each frame our game is apart from the session's world.
	void Frame(const SendFn& a_send, const ModLooksFn& a_modLooks);
	// Our own opening is over: nothing more is said or heard, and a figure that walks stays until its friend's stand-in is seen
	// in its place, or goes as one not heard any more. After, each frame from then on, once the stand-ins are placed.
	void Over();
	void After();
	// A word of another player in their opening. The key of the line that says where they are now, when they have come to a
	// new place (apart.making, apart.keep, apart.cave: {name}); else empty.
	[[nodiscard]] std::string_view Heard(const Protocol::OpeningPart& a_part);
	// That player left, or is out of their opening.
	void Left(std::uint32_t a_playerId);
	// The session ended: every figure goes.
	void Clear();
	// A load or a new game: the figures go with the world.
	void ForgetWorld();

	// Developer channel `newgame friends`: per figure its state, its place in the cart and off it, and the frames it was
	// solid in; after them the totals, which stay after a figure went.
	[[nodiscard]] std::string Describe();
}
