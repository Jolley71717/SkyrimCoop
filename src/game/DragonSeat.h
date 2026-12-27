#pragma once

#include "game/DragonSeatRules.h"

#include <string>

// The engine's two gates before a friend's stand-in, or a copy of an NPC, gets on the copy of a dragon (src/game/DragonSeatRules.h).
// Everything else of the ride is Riding's. Main thread, but the two hooks, which may be called on any.
namespace DragonSeat
{
	// The check's hook and the keyword's, once the plugins are loaded: without them friends are shown on foot by their dragon (says so).
	void Install();

	// Whether a_mount is a dragon another game runs, and the hooks are in: only then the rest is asked.
	[[nodiscard]] bool Takes(RE::Actor* a_mount);
	// Whether it can carry anybody now (DragonSeatRules::Carries).
	[[nodiscard]] bool Carries(const RE::Actor* a_mount);
	// Whether a_mount has the keyword here only for a friend who rides it, so our own player is kept off it (DragonSeatRules::KeepsOff). Any thread.
	[[nodiscard]] bool Marked(RE::FormID a_mount);
	// Another game says a_rider rides a_mount, both here with their 3D: said every tick for as long as it does.
	void Pair(RE::Actor* a_rider, RE::Actor* a_mount);
	// Whether a_mount flies, or sits on a perch: said with a ride of ours (Protocol::Ride::air).
	[[nodiscard]] bool InAir(const RE::Actor* a_mount);
	// Why a_rider can't be got on a_mount now, but for what passes by itself (DragonSeatRules::WhyNot).
	[[nodiscard]] DragonSeatRules::No WhyNot(RE::Actor* a_rider, RE::Actor* a_mount, bool a_air);
	// The engine's own seat without the climb. It links the two as its mounting does, but asks only whether the mount is taken: what else
	// its check asks is asked here first. kNone: they are linked, and PutActorOnMountQuick finishes the seat once GetMount says so.
	[[nodiscard]] DragonSeatRules::No Direct(RE::Actor* a_rider, RE::Actor* a_mount, bool a_air);
	// A climb that hangs is ended: neither is getting on or off any more. The engine may start it again: to be looked at before the next try.
	void Free(RE::Actor* a_rider, RE::Actor* a_mount);

	// Once a tick after every Pair of it, and out of a session too: the pairs not said in it are over, and their dragons' flags are the engine's again
	// once nobody is on them.
	// a_session: also flags a save kept, on other dragons that come near; out of one those may be another mod's.
	void Frame(bool a_session);
	void BeforeSave();
	// Another world: no pair is known.
	void Forget();
	// ... and it is up: a flag its save kept of a ride that is over is worked out again (once a while in a session too, as dragons come near).
	void AfterLoad();

	// For the developer channel's `ride`.
	[[nodiscard]] std::string Describe();
}
