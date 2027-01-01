#pragma once

#include "Protocol.h"
#include "Text.h"
#include "game/ClaimRules.h"
#include "game/HouseRules.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// A house's chests in our own game (docs/DESIGN.md "A house's chests"), and any container a player claims ("A chest of one's own"): one closed to our player doesn't open for them, and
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
	// The house to name with a move at a_ref (0: in none), and whether the session is told of the move: not when the chest is
	// closed to our player and a quest has it open all the same (HouseRules::HoldsOpen), or a script made it or opened the menu it was made in. That stays this game's own.
	struct Where
	{
		std::uint32_t house = 0;
		bool          told = true;
	};
	[[nodiscard]] Where At(RE::TESObjectREFR* a_ref, bool a_byHand);
	// A move at a house's chest that is dealt with: what of it others have goes to the session, the rest is off the book (TookOwn).
	// a_kind: the stack as it is in this game (a brew's own form, which the move does not name).
	void Reported(const Protocol::LootEntry& a_move, const HouseRules::Kind& a_kind);
	// Our player took a_count of a_kind out of a_ref: how many of them were our player's own there, in no other game
	// (HouseRules::PutBook::TookOwn). The session is told of the others.
	[[nodiscard]] std::uint32_t TookOwn(RE::TESObjectREFR* a_ref, const HouseRules::Kind& a_kind, std::uint32_t a_count);
	// How many of a_kind in a_ref are our player's own, and in no other game. a_doubts: as for Kept.
	[[nodiscard]] std::uint32_t OwnAt(RE::TESObjectREFR* a_ref, const HouseRules::Kind& a_kind, bool a_doubts = true);
	// All our player's moves so far are read.
	void Settle();
	// Whether moves of our player's at a_chest may still be unread: nothing else is to be moved there now.
	[[nodiscard]] bool Watching(RE::FormID a_chest);
	// Whether a move of the session's may be made at a_ref: not a take at a chest of our player's own house by one they don't let
	// in, unless the move names the house (then the server has judged it).
	[[nodiscard]] bool MayBeMade(RE::TESObjectREFR* a_ref, const Protocol::LootEntry& a_move, std::uint32_t a_ourId);
	// The session's move of what a player made was made at a_ref. a_ours: it is our player's own, which our world lacked.
	void MarkedMade(RE::TESObjectREFR* a_ref, const Protocol::LootEntry& a_move, bool a_ours);
	// What tells a stack from a plain one of its item (HouseRules::Mark). Any thread, on a list nothing else changes meanwhile.
	[[nodiscard]] std::uint64_t MarkOf(RE::ExtraDataList* a_list);
	// a_count of a kind went from our player into a_ref unseen by the menu (HouseRules::Unwatched): remembered, in a house not theirs.
	void PutUnwatched(RE::TESObjectREFR* a_ref, const HouseRules::Stack& a_stack);
	// Of a_there, the plain ones of an item in a_ref, how many of each kind are our player's own, and in no other game.
	// a_doubts false: but for those the session may have after all (Unanswered), for a count that has them already.
	[[nodiscard]] HouseRules::ByOwner Kept(RE::TESObjectREFR* a_ref, RE::FormID a_item, const HouseRules::ByOwner& a_there, bool a_doubts = true);
	// Moves of ours the session has not answered, as it ends or a save made then is loaded; and one of them it has after all.
	void Unanswered(const std::vector<Protocol::LootEntry>& a_moves);
	void Arrived(std::uint32_t a_tag, const Protocol::LootEntry& a_move);
	// All of ours the session may still have or take, at a catch-up's end and at a save: no other is in doubt any more.
	void Settled(const std::vector<Protocol::LootEntry>& a_out);
	// The session did not take a move of ours made in this world (LootEntry::answer).
	void NotTaken(const Protocol::LootEntry& a_move, std::uint8_t a_answer);

	// ---- from LootSync's event sink. Any thread

	// Whether the move the event tells of is ours to give back, no doing of our player's.
	[[nodiscard]] bool GivingBack();
	// Something went from chest to chest.
	void Moved(RE::FormID a_from, RE::FormID a_to, RE::FormID a_item, std::uint32_t a_count);

	// ---- from the session

	// The chests of our player's house where they are, once on a connection: what to tell the server, if anything.
	[[nodiscard]] std::optional<Protocol::HouseChestList> News();
	// A new connection: the server hears it all again.
	void Joined();

	// ---- for the menu: who can use the container our player opened last (ClaimRules)

	struct ForMenu
	{
		RE::FormID      chest = 0;  // 0: none to show
		std::string     name;
		ClaimRules::Can can = ClaimRules::Can::kNone;
		ClaimRules::Rule rule = ClaimRules::Rule::kEveryone;  // kSession: as the house
		bool            ourHouse = false;
		bool            refills = false;  // the game empties and fills it again now and then
		std::string     owner;            // whose it is, when it is another's
	};
	[[nodiscard]] ForMenu Last();
	// Our player says who can use a_chest: what to tell them, if anything.
	[[nodiscard]] std::optional<Text::Note> Claim(RE::FormID a_chest, ClaimRules::Rule a_rule);
	// A claim of our player's the server did not take, in words.
	[[nodiscard]] Text::Note NotClaimed(const Protocol::HouseRights::Refused& a_refused);

	// The co-save: what our player put in chests of houses not theirs that no other game has.
	inline constexpr std::uint32_t COSAVE_CHESTS = 0x43484B53;  // "SKHC"
	inline constexpr std::uint32_t COSAVE_CHESTS_VERSION = 1;
	// What the two owe each other and could not give yet (their cell not here), in a record of its own: an older version passes over it.
	inline constexpr std::uint32_t COSAVE_OWED = 0x4F484B53;  // "SKHO"
	inline constexpr std::uint32_t COSAVE_OWED_VERSION = 1;
	void ReadOwed(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// What our player made and put in chests of houses not theirs, which every game has: theirs again as the chest closes to them.
	inline constexpr std::uint32_t COSAVE_LENT = 0x4C484B53;  // "SKHL"
	inline constexpr std::uint32_t COSAVE_LENT_VERSION = 1;
	void ReadLent(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// The developer channel: `house` (what is known of the houses and what is remembered in their chests).
	[[nodiscard]] std::string Describe();
}
