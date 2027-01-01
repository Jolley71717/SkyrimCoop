#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace SKSE
{
	class SerializationInterface;
}

// Items players give each other by dropping them (docs/DESIGN.md, "Dropped items"; the rules, free of the game, are
// src/game/DropRules.h, the server's book common/DropStore.h). Our player drops an item (the inventory's Drop): once it
// comes to rest it is reported (kReportDrop); the server offers it back to us, and our game takes our item out of our
// world and shows the session's copy in its place (kClaimDrop kPlaced), so the item is in no world twice. Every game
// shows a copy of each item lying in the session near its player, blocked from activation: our player's Take on a copy
// is a claim (kClaimDrop kTake), and only the player the server grants it to picks it up (kDropGone names them). A take
// that can't be finished goes back to the session (kGiveBack).
//
// Copies are never saved: they are taken out before a save (and named in the co-save, so a load removes any a save kept),
// and placed again after. Our own items lying in the session are in every save, as ordinary items: loaded outside that
// session they are ours again, loaded in it they go and the server decides. The co-save holds this world's record of the session's drops (what left it, what it took in),
// sent to the server after every welcome and load, so a load is made to agree with the session.
//
// As our player leaves the session, our drops still lying, and our drops the server had not confirmed yet, go back to our
// world (where they lay, else in our player's pack): the server withdraws them for everyone as we leave.
//
// From the tick (GameThread), and from SKSE's messages and co-save callbacks: every entry point takes one lock over
// DropSync's state, never while sending. The event sinks never take it: they queue.
namespace DropSync
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// At kDataLoaded: the event sinks (our player's drops, our player's activations). False when the game's event source
	// is not there.
	bool Install();

	// The session let us in as a_playerId. Nothing is said of our drops until the server's book of them has a name (Book).
	// a_back: into the session we lost, by ourselves: what our player dropped since is offered to it.
	void Welcomed(std::uint32_t a_playerId, bool a_back = false);

	// The server's book of drops (kDropBook): this world's record of it is sent. Another than before: that one was emptied, and
	// ours that lay in it, or were lent, are ours again.
	void Book(std::uint64_t a_id);

	// Once a tick while in a session and let in: reports our drops that came to rest, claims the copies our player took,
	// finishes our grants, places and removes the copies near our player, sends the record when it is due.
	void Frame(const SendFn& a_send);

	// Every tick, in a session or not: the copies on their way out, and our items going back to our world after a session.
	void Idle();

	// From the session: an item offered to us or lying there (kDropPlaced), one that went (kDropGone), the list of what
	// lies there (kDropList).
	void Placed(const Protocol::DroppedItem& a_drop);
	void Gone(const Protocol::DropGone& a_gone);
	void Listed(const Protocol::DropList& a_list);

	// ... friends' saves hold these of ours now (kDropsSaved): we keep them no longer. All of ours friends have that no save
	// of theirs holds (kDropsLent). One we took, that this world lacks and that has no other owner left: into our world (kDropYours).
	void Saved(const Protocol::DropsSaved& a_saved);
	void Lent(const Protocol::DropList& a_list);
	void Yours(const Protocol::DroppedItem& a_drop);

	// The marks of an item (its temper, enchantment, poison, soul, name) put on a stack's list, as on a copy placed of a drop.
	void DressStack(RE::ExtraDataList& a_list, const Protocol::DroppedItem& a_item);

	// What our player gives a friend by hand (Trade.h): up to a_most stacks out of a_box, each dropped at a_at with a_receiver's name
	// on it. What can't be given stays in the box. How many stacks went.
	std::uint32_t Hand(RE::TESObjectREFR& a_box, std::uint32_t a_receiver, const RE::NiPoint3& a_at, std::size_t a_most);
	// A reference of ours out of the world now, deleted later, and out of every save meanwhile.
	void TakeOut(RE::TESObjectREFR& a_ref);

	// kSaveGame: the copies are taken out of the world (named in the co-save), placed again after; and our own items lying in
	// the session are put into it, for the game's call that writes the save alone.
	void BeforeSave(std::string_view a_name);  // the save's, as kSaveGame has it
	// As that call returns (SaveCall.h): they are out of our world again.
	void AfterSave();

	// A save was loaded (its co-save read first) or a new game started: the copies of the world before are forgotten,
	// those the save kept removed, the record is the save's (none for a new game), and it is sent again in a session.
	// a_worked false (kPostLoadGame's word): nothing changes. The game says so only of a save that needs content it lacks, before it
	// touches the world our player is in (+618970; SE +57D1A0, ID 34677), and "No" in its box leaves them there (+62CD70).
	void AfterLoad(bool a_worked);
	void NewGame();

	// The session ended: our items lying there go back to our world, the others' copies go.
	void Clear();
	// ... by the connection, and we may come back to it by ourselves: the same, and our player's drops wait for that. Until then
	// none is offered twice: each is reported under a new number. Forget: we do not go back after all.
	void LinkLost();
	void Forget();

	// The co-save: the record, and the copies taken out for the save (to be removed should a load bring any back).
	inline constexpr std::uint32_t COSAVE_DROPS = 0x52444B53;  // "SKDR"
	inline constexpr std::uint32_t COSAVE_DROPS_VERSION = 1;
	inline constexpr std::uint32_t COSAVE_OWED = 0x4F444B53;  // "SKDO"
	// Raise it when Protocol::DropToSave changes, and read the old one too (a unit test holds the layout).
	inline constexpr std::uint32_t COSAVE_OWED_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// ... and the items it keeps whole for our player's pack (a record of its own, COSAVE_OWED).
	void ReadOwed(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// ... and the names of those items' forms (DropRules::NamesToBytes), since 0.3.4: written with that record alone, in its order.
	inline constexpr std::uint32_t COSAVE_NAMES = 0x4E444B53;  // "SKDN"
	inline constexpr std::uint32_t COSAVE_NAMES_VERSION = 1;
	void ReadNames(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// ... and what the enchantments our player made on them do (DropRules::MadeToBytes): written with that record alone, after the
	// names and in their order, and only when one has such.
	inline constexpr std::uint32_t COSAVE_MADE = 0x4D444B53;  // "SKDM"
	inline constexpr std::uint32_t COSAVE_MADE_VERSION = 1;
	void ReadMade(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// Developer channel: `drops` (one line of counts), `drops list` (what lies in the session, each with its copy here),
	// `drops drop <item hex> <n>` (our player drops n, a stack of that many with its extras, as the inventory's Drop does), `drops take <drop
	// id>` (our player takes the copy, as Take on it does), `drops count <item hex>` (how many our player has), `drops enchant <item hex>
	// <enchantment hex> <times>` (one with an enchantment of our player's own, as a table makes it), `drops made
	// [<item hex>]` (the references the running game made and still knows). No names.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
