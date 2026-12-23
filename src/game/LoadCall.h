#pragma once

#include <cstdint>

// The moment a load takes our player's world. BGSSaveLoadGame's load (+618970, ID 35600; SE +57D1A0, 34677) first looks whether
// this game has what the save needs (+6197D0, then +A69C40; SE +57DF20) and returns there if not, with nothing touched: with "No"
// in the game's box our player plays on. Past that its first call is the one that empties the world (+627680, ID 35779; SE +58A810,
// 34869), made at +618B1E (SE +57D2E4) and nowhere else. SKSE's kPreLoadGame comes before all of it, for a refused load as for any,
// and its revert callback after the call. So what a load undoes is undone as this call is made: on the main thread, the world still
// whole, as at kPreLoadGame.
namespace LoadCall
{
	using Fn = void (*)();

	// From the load's start to the call.
	inline constexpr std::uintptr_t SITE = 0x1AE;
	inline constexpr std::uintptr_t SITE_SE = 0x144;

	// Once, at data loaded: a_before is run before each such call. False (and said) when the call is not where it was read:
	// nothing is hooked, and what a load undoes is undone at kPreLoadGame, refused or not.
	bool Install(Fn a_before);

	[[nodiscard]] bool Installed();
}
