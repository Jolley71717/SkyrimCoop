#pragma once

#include "Protocol.h"
#include "game/RideRules.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Riding, the game's side (docs/DESIGN.md, "Riding"; the rules are src/game/RideRules.h, the server's
// common/RideBook.h). This game says what its player rides and what each NPC it runs rides (kRides), as each changes;
// it hears the same of every other game, and seats the actor that shows each such rider here (a friend's stand-in, a
// copy of an NPC another game runs) on the actor that shows its mount (the copy of the friend's horse), through the
// engine's own way onto a mount, so the engine carries it in the saddle and plays the getting on and off. A seated
// rider is not placed by the actor update hooks (Seated); one that drifts from its saddle is put back on it.
//
// Main thread, but Seated (the update hooks, on the game's job threads).
namespace Riding
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// Welcomed into a session as a_ourId.
	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, after NpcSync::Frame: our rides out, every rider here seated or got off.
	void Frame(const SendFn& a_send);
	void Rides(const Protocol::Rides& a_msg);
	// A player left: their ride ends here, and those of the NPCs their game ran.
	void Left(std::uint32_t a_playerId);
	// The session ended: every rider this game seated gets off, and nothing is known.
	void Clear();
	// A load or a new game takes the world: no actor of the old one is held; riders are seated again in the new one.
	void ForgetWorld();
	// An actor of ours on its way out of the world (a stand-in, a copy of a spawn): off its mount, or its rider off it,
	// before it is disabled (RideRules::Leave). Asked each tick until it says true: free to go. Our player on it is got
	// off the game's own way (Actor::Dismount) and waited for, however long; a stand-in or a copy, quickly, at most
	// RideRules::LEAVE_WAIT_OTHERS.
	[[nodiscard]] bool Release(RE::Actor* a_actor, RideRules::Leave& a_leave);
	// a_ref is our player's mount: our player is asked off it the game's own way (at most every LEAVE_ASK_EVERY) and
	// true is returned, so the caller holds its disable until our player is off. a_why: for the log.
	[[nodiscard]] bool HoldForOurRide(RE::TESObjectREFR* a_ref, std::string_view a_why);
	// Whether this game seated a_actor on its mount and the engine has it there (any thread).
	[[nodiscard]] bool Seated(const RE::Actor* a_actor);
	// Whether this game is getting a_actor onto its mount now (RideRules::Seat::Boarding): a stand-in's update hook leaves it
	// to the engine as a seated one, not placed at its friend's saddle height; a copy's looks at Seated alone (any thread).
	[[nodiscard]] bool Boarding(const RE::Actor* a_actor);
	// Whether the engine has yet to get a_actor into its saddle: boarding, or on its mount with the climb still on
	// (RideRules::CLIMB_MAX at most). A stand-in's weapon is away for so long (RideRules::ShowsDrawn), a copy's is not (any thread).
	[[nodiscard]] bool GettingOn(const RE::Actor* a_actor);
	// The mount a friend is on, as their game names it (none: on foot).
	[[nodiscard]] std::optional<Protocol::NpcKey> MountKeyOf(std::uint32_t a_playerId);
	// Whether what a friend rides, as their game says, can fly (a dragon). None when they ride nothing, or a mount this game
	// doesn't know: one of a mod it lacks, or one made as a game ran that isn't here.
	[[nodiscard]] std::optional<bool> MountFlies(std::uint32_t a_playerId);
	// Developer channel `ride`: ours (on a mount or not, the mount's key and actor, the rides said), then each rider
	// another game says rides: on or not, the mount's key and the actor that shows it here, the rider's actor, what the
	// engine says (on that mount, on another, getting on or off), seated, the rounds tried and how, given up, its distance
	// from its saddle, the times it was finished onto it (quicks=) and put back on it (holds=), whether it waits for a new
	// runner (handover=), where its mount is here (mx= my=); the rides of the NPCs we run as said (said npc=); and the
	// counts. `ride find [radius]`: the nearest mount no one rides within radius (default 3000) of our player, its base,
	// distance, and whether the crosshair is on it (aimed=), for the rig to mount. `ride base`: the base of a plain horse
	// of the load order, for the console's placeatme. `ride order`: a horse reference of Skyrim.esm no one rides, for the
	// console's moveto. `ride off <id>`: an NPC this game runs gets off its mount (set-up).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
