#pragma once

#include <string>
#include <vector>

namespace RE
{
	class Actor;
}

// An actor made to do one of the game's default actions (its stagger, its bleedout) the way the engine makes it: the
// action processed (TESActionData::Process), which picks the animation the actor's graph takes now by the game's own
// idles and their conditions, in place of a graph event we would have to pick ourselves (docs/DESIGN.md, "Combat").
namespace EngineAction
{
	// a_which, done by a_actor at a_priority: true when the engine did it. The same call as the engine's own: SE 1.7.104
	// +78DB80 (TESActionData::Process), a jump to +6DFBC0; SE 1.5.97 +6E6120, to +63AF10. Any thread an actor is updated on.
	bool Do(RE::Actor* a_actor, RE::DEFAULT_OBJECT a_which, RE::ActionInput::Priority a_priority);
	// The graph events a_which can end in on a_actor (lower case, each once): those of the idles the loaded plugins list under
	// it for the actor's behaviour file, by the engine's own table of them. Empty for an actor with no such table.
	[[nodiscard]] std::vector<std::string> EventsOf(RE::Actor* a_actor, RE::DEFAULT_OBJECT a_which);
}
