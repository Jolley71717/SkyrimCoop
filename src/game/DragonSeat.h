#pragma once

#include "game/DragonSeatRules.h"

#include <string>

// The engine's two gates before a friend's stand-in, or a copy of an NPC, gets on the copy of a dragon (src/game/DragonSeatRules.h).
// Everything else of the ride is Riding's. Main thread, but the two hooks, which may be called on any.
namespace DragonSeat
{
	// The two hooks, both or neither: without them friends are shown on foot by their dragon (says so).
	void Install();

	// Whether a_mount is a dragon another game runs, and the hooks are in: only then the rest is asked.
	[[nodiscard]] bool Takes(RE::Actor* a_mount);
	// Another game says a_rider rides a_mount, both here with their 3D: said every tick for as long as it does.
	void Pair(RE::Actor* a_rider, RE::Actor* a_mount);
	// Why a_rider can't be got on a_mount now, but for what passes by itself (DragonSeatRules::WhyNot).
	[[nodiscard]] DragonSeatRules::No WhyNot(RE::Actor* a_rider, RE::Actor* a_mount);
	// The engine's own seat without the climb: it asks only whether the mount is taken.
	void Direct(RE::Actor* a_rider, RE::Actor* a_mount);

	// Once a tick after every Pair of it: the pairs not said in it are over, and their dragons' flags are the engine's again
	// once nobody is on them.
	void Frame();
	void BeforeSave();
	// Another world: no pair is known.
	void Forget();
	// ... and it is up: a flag its save kept of a ride that is over is worked out again (once a while in a session too, as dragons come near).
	void AfterLoad();

	// For the developer channel's `ride`.
	[[nodiscard]] std::string Describe();
}
