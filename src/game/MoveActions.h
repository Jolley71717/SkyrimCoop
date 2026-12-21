#pragma once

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
}
