#pragma once

#include "ModLooks.h"

#include <optional>
#include <string>
#include <vector>

// RaceMenu, when a game has it (docs/DESIGN.md, "Players": "Looks from mods"): what it keeps of our player's looks beyond
// the game's own, read through the interfaces it offers other plugins, and a friend's put on their stand-in the same way.
// Only an interface that answers with a version checked here is used; without one, nothing is read and what friends send
// is kept but not shown. Main thread.
//
// RaceMenu saves what it holds of any actor in its own co-save. So nothing of a stand-in may be with it while a save is
// written: BeforeSave takes it all back, AfterSave gives it again.
namespace RaceMenu
{
	// At SKSE's kPostPostLoad, once RaceMenu listens: asks it for its interfaces. Says in the log what answered.
	void Connect();

	// The body's sliders, by name, each the value RaceMenu makes of all who set it (its own menu, a mod that hands out
	// bodies). None without the interface.
	[[nodiscard]] std::optional<std::vector<ModLooks::Slider>> ReadSliders(RE::Actor* a_actor);

	// Gives a stand-in its friend's sliders, in place of any another mod gave it here, and has its body built with them when
	// its 3D is loaded (one loaded later is built with them by RaceMenu). False without the interface.
	bool ShowSliders(RE::Actor* a_actor, const std::vector<ModLooks::Slider>& a_sliders);

	// Whether a stand-in still has the sliders it was given (true for one given none): another mod may set its own.
	[[nodiscard]] bool SlidersHold(RE::Actor* a_actor);

	// Before a stand-in goes: RaceMenu keeps nothing of it.
	void Forget(RE::Actor* a_actor);

	// Around a save (above). AfterSave is asked every frame, and does nothing when nothing was taken back.
	void BeforeSave();
	void AfterSave();

	// A load: RaceMenu drops all it holds, and the stand-ins go with the world.
	void ForgetAll();

	// The developer channel's line: what answered, our sliders, how many stand-ins have theirs.
	[[nodiscard]] std::string Describe();
}
