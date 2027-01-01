#pragma once

#include <string>
#include <string_view>

namespace RE
{
	class TESObjectREFR;
}

// Giving a friend beside us something by hand (docs/DESIGN.md, "Giving a friend something"; the rules are TradeRules.h).
// A press on a friend's stand-in opens the game's own container window on an empty container of ours that carries their name.
// As it closes, each stack in it is dropped at the friend's feet with their name on it (DropSync::Hand), and their game picks it
// up by itself. What can't be given, and everything if the friend is gone, goes back into our player's pack.
//
// The container is made for one window and goes with it. No save holds it (BeforeSave), and nothing of ours takes it for a
// container of the world: it is made at run time (LootRules::Scope::kRuntimeHolder).
//
// Main thread, but for Offers and Prompt.
namespace Trade
{
	// At kDataLoaded: the press on a friend. False: it is not heard here (the log says why).
	bool Install();

	// Every tick, in a session or not. a_session: let in, and in the shared world.
	void Frame(bool a_session);

	// SKSE's kSaveGame: what is in the window is back in our player's pack, and the container out of the world.
	void BeforeSave();
	// A load or a new game took the world our window was in.
	void AfterLoad(bool a_worked);

	// Whether a press on a_ref, a friend's stand-in, would open the window: the prompt says so only then. Any thread.
	[[nodiscard]] bool Offers(const RE::TESObjectREFR* a_ref);
	// The crosshair's words over that stand-in, as the game's own are made ("%s\n%s"); none if nothing is offered. Any thread.
	[[nodiscard]] std::string Prompt(RE::TESObjectREFR* a_ref);

	// Developer channel `trade [open <player id> | hold <seconds> | close]`: the window and what it gave so far. hold: its things
	// wait so long once it has shut, for a test of what may happen in between.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
