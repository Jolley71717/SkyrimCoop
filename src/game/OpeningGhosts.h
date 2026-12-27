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
// Now: the ride to Helgen. A figure takes a free place on our own cart, in the pose of a prisoner. One on foot is said by its
// game already and not shown yet: that is another way for a figure to be placed (Way), with the same messages.
// Main thread.
namespace OpeningGhosts
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// Each frame our game is apart from the session's world.
	void Frame(const SendFn& a_send);
	// A word of another player in their opening. The key of the line that says where they are now, when they have come to a
	// new place (apart.making, apart.keep, apart.cave: {name}); else empty.
	[[nodiscard]] std::string_view Heard(const Protocol::OpeningPart& a_part);
	// That player left, or is out of their opening.
	void Left(std::uint32_t a_playerId);
	// Our game is not apart, or the session ended: every figure goes.
	void Clear();
	// A load or a new game: the figures go with the world.
	void ForgetWorld();

	// Developer channel `newgame friends`: per figure its state, its place in the cart and off it, and the frames it was
	// solid in; after them the totals, which stay after a figure went.
	[[nodiscard]] std::string Describe();
}
