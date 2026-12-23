#include "game/QuitPairs.h"

namespace QuitPairs
{
	namespace
	{
		// The game's own condition GetPairedAnimation (+3381B0): it asks the list of running pairs for this actor.
		bool InPair(const RE::SCRIPT_FUNCTION& a_asks, RE::Actor* a_actor)
		{
			double in = 0.0;
			a_asks.conditionFunction(a_actor, nullptr, nullptr, in);
			return in != 0.0;
		}
	}

	void End()
	{
		const auto asks = RE::SCRIPT_FUNCTION::LocateScriptCommand("GetPairedAnimation");
		const auto lists = RE::ProcessLists::GetSingleton();
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!asks || !asks->conditionFunction || !lists || !player) {
			logs::info("Quit: running pairs were not looked for");
			return;
		}
		// All of them first: the first one's end takes the pair out of the list, and the other is no longer found by it.
		std::vector<RE::NiPointer<RE::Actor>> paired;
		if (InPair(*asks, player)) {
			paired.emplace_back(player);
		}
		for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
			for (const auto& handle : *handles) {
				if (auto actor = handle.get(); actor && actor.get() != player && InPair(*asks, actor.get())) {
					paired.push_back(std::move(actor));
				}
			}
		}
		for (const auto& actor : paired) {
			// The call the game makes before it takes a deleted actor's process down (+2F2D70 > +721850; this slot ends in it,
			// +6B60D0): the process names no manager any more when the old one ends, so nobody can take a reference to it. Unlike
			// there, the 3D is still on, and our player is among them, whom that function leaves out.
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> none;
			actor->SetAnimationGraphManagerImpl(none);
		}
		logs::info("Quit: {} in a running pair gave up the animation graph", paired.size());
	}
}
