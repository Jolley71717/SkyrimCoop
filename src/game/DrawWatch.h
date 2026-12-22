#pragma once

#include <cstdint>

namespace RE
{
	class Actor;
}

// A stand-in's or a copy's draw or sheathe that was cut off is ended as the game ends its player's (DrawWatchRules.h).
namespace DrawWatch
{
	// Each update of a stand-in or a copy, on the thread it is updated on. a_equipping: the models of what its hands hold
	// are still loading. True when a draw or a sheathe was ended now.
	bool Tend(RE::Actor* a_actor, bool a_equipping);
	// How many times a_actor's were (`describe`'s drawsEnded).
	[[nodiscard]] std::uint64_t EndedOf(const RE::Actor* a_actor);
}
