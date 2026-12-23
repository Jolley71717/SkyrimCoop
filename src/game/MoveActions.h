#pragma once

#include <optional>

// The engine's own ways for an actor to change how it goes, for the actors this game moves for another game (a friend's
// stand-in, a copy of an NPC): asked as the game asks them of its own player and NPCs, never as a bare graph event or a
// written state bit. Each is read in both games' code; the addresses are at the calls (MoveActions.cpp).
namespace MoveActions
{
	// One jump: the engine's own (ActionJump, and only if the graph takes it, the character controller's jump). True when
	// the controller is asked to jump; false when it is not on the ground or the action was refused.
	// From there the engine does the rest itself: the controller rises and falls, Actor::Move performs ActionFall and
	// ActionLand (whose idles end the graph's jump) as the controller's state changes.
	bool Jump(RE::Actor* a_actor);

	// Sneaking begun or ended, as the player's sneak button does it (SneakHandler, +7B3A80): the action ActionSneak (59),
	// whose Skyrim.esm idles pick the start or the stop by whether it sneaks now, and the engine's own SetSneaking. True when
	// the action was taken. a_force: the actor counts as sneaking though its graph turned the action away (a race with no
	// sneak of its own); ending it always counts, for the same reason.
	bool Sneak(RE::Actor* a_actor, bool a_on, bool a_force = false);

	// Whether the engine has it sneaking, set where its own code sets it (SetSneaking): the actor state's bit, the graph's
	// iIsInSneak and the perks' sneak spell together. No action: its graph's pose is not changed.
	void SetSneaking(RE::Actor* a_actor, bool a_on);

	// Whether it hovers, by its graph's isLevitating (a vampire lord's); none: its race has no such graph. In the air or on
	// the ground it is no sneaking (Sneak does nothing for it): the sneak action's idle for that graph is LevitationToggle,
	// the same one both ways (Dawnguard.esm's VampireLordLevitateToggle and ...WhileMoving), which ToggleHover performs.
	[[nodiscard]] std::optional<bool> Hovers(RE::Actor* a_actor);
	bool                              ToggleHover(RE::Actor* a_actor);

	// A sprint begun or ended by the actions the game makes its player's with (ActionSprintStart 65, ActionSprintStop 66).
	// True when the action was taken.
	bool Sprint(RE::Actor* a_actor, bool a_start);

	// The speeds its process keeps worked out for how it goes now are dropped, to be worked out anew: the engine does so each
	// time it changes an actor's sneaking or sprinting.
	void DropSpeeds(RE::Actor* a_actor);
}
