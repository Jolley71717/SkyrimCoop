#pragma once

#include "Protocol.h"

#include <cstdint>

// A house's chests in our own game (docs/DESIGN.md "A house's chests"): one closed to our player doesn't open for them, and
// what only this game has in it of theirs comes back to them. The rules: src/game/HouseRules.h. Main thread, but where said.
namespace HouseChests
{
	bool Install();

	// Each frame, in a session or not, after LootSync has read our player's moves: the chests a right went from are shut and
	// give back what is our player's.
	void Frame();

	// ---- from LootSync, as it reads our player's moves

	// The container menu shows a_chest, or is about to.
	void Opened(RE::FormID a_chest);
	// Our player's hand moved something at the chest shown.
	void Touched(RE::FormID a_chest);
	// The house to name with a move at a_ref (0: in none), and whether the session is told of the move: not when the chest is closed
	// to our player and a script made it or opened the menu it was made in. That stays this game's own.
	struct Where
	{
		std::uint32_t house = 0;
		bool          told = true;
	};
	[[nodiscard]] Where At(RE::TESObjectREFR* a_ref, bool a_byHand);
	// A move at a house's chest goes to the session: the others have it too.
	void Reported(const Protocol::LootEntry& a_move);
	// All our player's moves so far are read.
	void Settle();
	// Whether moves of our player's at a_chest may still be unread: nothing else is to be moved there now.
	[[nodiscard]] bool Watching(RE::FormID a_chest);
	// The session did not take a move of ours made in this world (LootEntry::answer).
	void NotTaken(const Protocol::LootEntry& a_move, std::uint8_t a_answer);

	// ---- from LootSync's event sink. Any thread

	// Whether the move the event tells of is ours to give back, no doing of our player's.
	[[nodiscard]] bool GivingBack();
	// Something went from chest to chest.
	void Moved(RE::FormID a_from, RE::FormID a_to, RE::FormID a_item, std::uint32_t a_count);

	// The co-save: what our player put in chests of houses not theirs that no other game has.
	inline constexpr std::uint32_t COSAVE_CHESTS = 0x43484B53;  // "SKHC"
	inline constexpr std::uint32_t COSAVE_CHESTS_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// The developer channel: `house` (what is known of the houses and what is remembered in their chests).
	[[nodiscard]] std::string Describe();
}
