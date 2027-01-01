#pragma once

#include "FormIds.h"
#include "Protocol.h"
#include "game/LootRules.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The game-free half of giving items by dropping them (docs/DESIGN.md, "Dropped items"; the game side is
// src/game/DropSync, the server's book common/DropStore.h): what may be given, when a dropped item has come to rest,
// where each game shows its copy, our player's claims and takes, our drops the server has not confirmed, and what our
// world holds of the session's drops (the co-save record the server makes the session agree with). Ported from the
// sister project's DropBook, with Skyrim's items. Kept free of the game so it can be tested (tests/DropTests.cpp).
//
// The class is every item a player can drop, judged by its form type and its extras, never by a name, so a mod's item
// is given as the base game's are: weapons and armor (tempered, enchanted, poisoned, renamed: each travels with it),
// ammo, potions and food, ingredients, misc items and gold, soul gems (with their soul), scrolls, torches.
namespace DropRules
{
	using Clock = std::chrono::steady_clock;
	using ItemKind = LootRules::ItemKind;

	// ---- what may be given ------------------------------------------------------------------------------------------

	// Whether an enchantment its player made can be given.
	enum class Made : std::uint8_t
	{
		kUntold,   // not said by its effects: it has none, or one no other game has, or that no enchantment of this kind has
		kTold,     // it is
		kTooMuch,  // past what is given (Protocol::MadeHolds): the item stays its owner's, who is told so
	};
	// a_carriesIt: it is a weapon or armor, or a brew. a_known: whether an effect is one that something of the loaded plugins has on
	// that kind of item (an enchantment of a weapon or armor; an ingredient, a potion or a poison).
	template <class Known>
	[[nodiscard]] Made JudgeMade(std::span<const Protocol::MadePart> a_made, bool a_carriesIt, float a_charge, Known&& a_known)
	{
		if (!a_carriesIt || a_made.empty() || !std::ranges::all_of(a_made, [&](const Protocol::MadePart& a_part) { return a_part.effect != 0 && a_known(a_part.effect); })) {
			return Made::kUntold;
		}
		return Protocol::MadeHolds(a_made) && !(a_charge > Protocol::MAX_MADE_CHARGE) ? Made::kTold : Made::kTooMuch;
	}

	struct ItemFacts
	{
		ItemKind      kind = ItemKind::kOther;
		std::uint32_t count = 0;
		bool          named = false;               // the engine's event named the reference the item became
		bool          runtimeBase = false;         // its base form was made at run time (a potion a player brewed)
		bool          runtimeEnchantment = false;  // an enchantment a player made (a runtime form no other game has)
		Made          made = Made::kUntold;        // ... and whether it can be said by what it does (JudgeMade)
		Made          brew = Made::kUntold;        // whether its base is a brew of a player's that can be said so
		bool          runtimePoison = false;       // a poison a player brewed
		bool          stolen = false;              // it is marked as stolen from someone
		bool          ownerUntold = false;         // ... whom the others can't be told: a run-time form, or no NPC or faction
		bool          poisoned = false;            // a poison is on it
		bool          quest = false;               // a quest alias holds it (a plugin's own reference: any alias of a running quest)
		bool          switches = false;            // a plugin's own reference that others are switched on and off with, or that is with another
		bool          scripted = false;            // no drop menu was open and the dev channel did not drop it: a script's
		                                           // DropObject (a weapon rack, a mannequin, a mod placing our gear)
	};

	enum class Givable : std::uint8_t
	{
		kYes,
		kNoReference,  // the engine's event named no reference: nothing to take out of our world for the copy
		kScripted,     // a script dropped it (DropObject with no drop menu open): the script keeps the reference (a rack
		               // holds it, a mod placed it) and would be left holding a deleted one; it stays an ordinary item
		kPlaced,       // a plugin's own reference in a tie of enable parent and child. One that others follow would take them with it,
		               // put away for the session's copy; and one that follows another is switched as that one is at every
		               // load (+2E1020), so it would be back beside the friend's
		kNotItem,      // not an item a player carries (or a kind this class doesn't know)
		kOwn,          // keys and books: each player's own, as in containers (LootRules::ItemScope)
		kQuest,        // a quest's item
		kRuntime,      // its base, its enchantment or its poison was made at run time and can't be said by what it does
		kOwner,        // stolen, and whom from can't be said to the others (someone made at run time, or a poison is on it
		               // too): given, it would be clean
		kCount,        // no count, or more than one reference holds
		kTooMuch,      // its player's own enchantment, or brew, is past what is given (Protocol::MadeHolds)
	};
	inline constexpr std::size_t GIVABLE_COUNT = static_cast<std::size_t>(Givable::kTooMuch) + 1;

	[[nodiscard]] constexpr Givable Judge(const ItemFacts& a_item)
	{
		if (!a_item.named) {
			return Givable::kNoReference;
		}
		if (a_item.scripted) {
			return Givable::kScripted;
		}
		if (a_item.kind == ItemKind::kOther) {
			return Givable::kNotItem;
		}
		if (a_item.kind == ItemKind::kKey || a_item.kind == ItemKind::kBook) {
			return Givable::kOwn;
		}
		if (a_item.quest) {
			return Givable::kQuest;
		}
		if (a_item.switches) {
			return Givable::kPlaced;
		}
		if ((a_item.runtimeBase && a_item.brew == Made::kUntold) || (a_item.runtimeEnchantment && a_item.made == Made::kUntold) || a_item.runtimePoison) {
			return Givable::kRuntime;
		}
		if (a_item.stolen && (a_item.ownerUntold || a_item.poisoned)) {
			return Givable::kOwner;
		}
		if (a_item.count == 0 || a_item.count > Protocol::MAX_DROP_COUNT) {
			return Givable::kCount;
		}
		if ((a_item.runtimeEnchantment && a_item.made == Made::kTooMuch) || (a_item.runtimeBase && a_item.brew == Made::kTooMuch)) {
			return Givable::kTooMuch;
		}
		return Givable::kYes;
	}

	[[nodiscard]] constexpr const char* GivableName(Givable a_why)
	{
		switch (a_why) {
		case Givable::kYes:
			return "given";
		case Givable::kNoReference:
			return "noref";
		case Givable::kScripted:
			return "scripted";
		case Givable::kPlaced:
			return "placed";
		case Givable::kNotItem:
			return "notitem";
		case Givable::kOwn:
			return "own";
		case Givable::kQuest:
			return "quest";
		case Givable::kRuntime:
			return "runtime";
		case Givable::kOwner:
			return "owner";
		case Givable::kCount:
			return "count";
		case Givable::kTooMuch:
			return "toomuch";
		}
		return "?";
	}

	// The line on the screen (its key in the texts) for an item our player dropped that no friend gets: every one dropped by hand in a
	// session, but not a key or a book, which everybody reads and uses for themself, nor what named no reference: a potion drunk in the
	// open inventory, food, a tome read or an item a quest takes sends the same event (+6D5890, +2310F0), and nothing was dropped.
	// Empty: nothing is said. a_byHand: from a drop menu, not by a script.
	[[nodiscard]] constexpr std::string_view StaysLine(Givable a_why, bool a_byHand, bool a_inSession)
	{
		if (!a_byHand || !a_inSession || a_why == Givable::kYes || a_why == Givable::kNoReference || a_why == Givable::kScripted ||
			a_why == Givable::kOwn) {
			return {};
		}
		return a_why == Givable::kTooMuch ? "drops.toomuch" : "drops.own";
	}

	// ---- what a plugin placed, found and dropped again ------------------------------------------------------------------

	// Most things picked up in the world are dropped as a new reference, made at run time. A persistent one is not: the engine keeps
	// its reference with the item (+2E7B60, +161750) and puts that same one into the world again (+22DA70). Scripts, aliases and
	// mods may point to it, so it is never deleted: only what was made at run time is.
	[[nodiscard]] constexpr bool MayDelete(std::uint32_t a_ref) { return FormIds::IsRuntime(a_ref); }

	// Those of our player's drops that lie in the session, each by the drop's nonce. The reference stays where it came to rest,
	// disabled, with all it carries, while the session's copy stands for it; and it is the one that comes back, whenever ours does.
	class Originals
	{
	public:
		static constexpr float NEAR_ENOUGH = 1.0f;

		struct Original
		{
			std::uint32_t ref = 0;
			std::uint32_t base = 0;
			float         x = 0.0f;
			float         y = 0.0f;
			float         z = 0.0f;
			bool          byUs = false;  // it was on until we put it away
		};

		// Put away for the drop a_nonce. One reference is one item: it stands for its last drop alone.
		void Hold(std::uint64_t a_nonce, const Original& a_what)
		{
			if (a_nonce == 0 || a_what.ref == 0 || MayDelete(a_what.ref)) {
				return;
			}
			std::erase_if(held, [&](const auto& a_entry) { return a_entry.second.ref == a_what.ref; });
			held.insert_or_assign(a_nonce, a_what);
		}
		// Back in our world, or in our player's bag.
		void Forget(std::uint64_t a_nonce) { held.erase(a_nonce); }

		[[nodiscard]] const Original* Find(std::uint64_t a_nonce) const
		{
			const auto it = held.find(a_nonce);
			return it != held.end() ? &it->second : nullptr;
		}
		// Whether it still is where it was put away: one that a script, or the reset of its cell, moved since is not the item that lay
		// there, and the item comes back as a new reference instead.
		[[nodiscard]] static constexpr bool Still(const Original& a_what, float a_x, float a_y, float a_z)
		{
			const float x = a_x - a_what.x;
			const float y = a_y - a_what.y;
			const float z = a_z - a_what.z;
			return x * x + y * y + z * z <= NEAR_ENOUGH * NEAR_ENOUGH;
		}

		// Whether it is switched on again though it is not the item that comes back, being elsewhere: a second item, seldom, but no quest
		// whose object we left switched off for ever. Never one that somebody else had switched off before us.
		[[nodiscard]] static constexpr bool LetsGo(const Original& a_what, bool a_disabled, bool a_still) { return a_what.byUs && a_disabled && !a_still; }

		[[nodiscard]] std::size_t Size() const { return held.size(); }
		// Another world: a load puts each reference where that save has it.
		void Clear() { held.clear(); }

	private:
		std::map<std::uint64_t, Original> held;
	};

	// ---- whose it is ------------------------------------------------------------------------------------------------

	// The owner a reference of the item is placed with, in every game: whom it was stolen from, else that game's own player
	// (a_us, their base form). One with no owner is the place's (+300CF0), so in an inn, a shop or a home taking it would be
	// theft: a player's pick-up (+74C560) raises the alarm (+681DE0) and marks it stolen. The game's own drop in such a place
	// gives an item that has no owner its player's too (+746E00; elsewhere it leaves it without, where nobody asks), and that
	// pick-up takes the player's own mark off again.
	enum class FormIs : std::uint8_t  // what this game has under the ID StolenFrom gives
	{
		kNone,
		kSomeone,  // an NPC or a faction
		kPotion,   // a real poison with no hits left, as 0.3.0 may send it
		kOther,
	};
	enum class Whose : std::uint8_t
	{
		kOurs,
		kTheirs,   // stolen from them
		kUnknown,  // stolen, but from someone this game lacks: no copy here, as it would be clean
	};
	[[nodiscard]] constexpr Whose OwnerOf(const Protocol::DroppedItem& a_item, FormIs a_from)
	{
		if (Protocol::StolenFrom(a_item) == 0 || a_from == FormIs::kPotion) {
			return Whose::kOurs;
		}
		return a_from == FormIs::kSomeone ? Whose::kTheirs : Whose::kUnknown;
	}

	// ---- when it has come to rest -------------------------------------------------------------------------------------

	// A dropped item falls and rolls: it is reported where it comes to rest, so every copy lies where the dropper sees
	// it. At rest: still for STILL_FOR, and no sooner than MIN_WAIT after the drop; or MAX_WAIT after it, wherever it is
	// (an item rocking on a slope).
	inline constexpr auto MIN_WAIT = std::chrono::milliseconds(1500);
	inline constexpr auto STILL_FOR = std::chrono::milliseconds(500);
	inline constexpr auto MAX_WAIT = std::chrono::seconds(5);
	// Moved: by more than this since the last look (units).
	inline constexpr float STILL_UNITS = 2.0f;

	[[nodiscard]] constexpr bool Settled(Clock::duration a_sinceDrop, Clock::duration a_sinceMoved)
	{
		return (a_sinceDrop >= MIN_WAIT && a_sinceMoved >= STILL_FOR) || a_sinceDrop >= MAX_WAIT;
	}

	// ---- where each game shows its copy -------------------------------------------------------------------------------

	// A copy is placed while our player is in the same place (the same interior cell, or the same worldspace) within
	// PLACE_WITHIN, and removed once they are past REMOVE_PAST or elsewhere: the gap keeps a player standing at the edge
	// from placing and removing it every frame.
	inline constexpr float PLACE_WITHIN = 5000.0f;
	inline constexpr float REMOVE_PAST = 7000.0f;

	enum class CopyWant : std::uint8_t
	{
		kKeep,    // as it is (placed or not)
		kPlace,   // place it now
		kRemove,  // remove it now
	};

	// a_sameSpace: our player is where the item lies; a_distance: how far from it; a_placed: our copy is in the world;
	// a_placeable: this game has every form of the item (FormTranslate left its base) and knows the place.
	[[nodiscard]] constexpr CopyWant Want(bool a_placeable, bool a_sameSpace, float a_distance, bool a_placed)
	{
		if (!a_placeable) {
			return a_placed ? CopyWant::kRemove : CopyWant::kKeep;
		}
		if (a_placed) {
			return !a_sameSpace || a_distance > REMOVE_PAST ? CopyWant::kRemove : CopyWant::kKeep;
		}
		return a_sameSpace && a_distance <= PLACE_WITHIN ? CopyWant::kPlace : CopyWant::kKeep;
	}

	// ---- our player's claims -------------------------------------------------------------------------------------------

	// Our player pressed Take (activated) a copy: one claim per item until the server answers, at most MAX_OUT at once
	// (a held key doesn't send one a frame). An unanswered claim may go again after CLAIM_RETRY (an answer lost with a
	// reconnect).
	class Claims
	{
	public:
		static constexpr auto        CLAIM_RETRY = std::chrono::seconds(5);
		static constexpr std::size_t MAX_OUT = 8;

		// Whether to claim a_dropId now.
		bool Start(std::uint32_t a_dropId, Clock::time_point a_now)
		{
			if (a_dropId == 0) {
				return false;
			}
			if (const auto it = out.find(a_dropId); it != out.end()) {
				if (a_now - it->second < CLAIM_RETRY) {
					return false;
				}
				it->second = a_now;
				return true;
			}
			if (out.size() >= MAX_OUT) {
				return false;
			}
			out.emplace(a_dropId, a_now);
			return true;
		}

		// The server answered (the item went, to us or another). True when it was ours to wait for.
		bool Answered(std::uint32_t a_dropId) { return out.erase(a_dropId) != 0; }

		[[nodiscard]] bool        Waiting(std::uint32_t a_dropId) const { return out.contains(a_dropId); }
		[[nodiscard]] std::size_t Size() const { return out.size(); }
		void                      Clear() { out.clear(); }

	private:
		std::map<std::uint32_t, Clock::time_point> out;
	};

	// What friends gave our player by hand (Protocol::DroppedItem::receiverId): each is asked for once in a world. One that could
	// not be finished, or went to another first, lies there like any drop, for our player's own hand.
	class Gifts
	{
	public:
		static constexpr auto SAY_EVERY = std::chrono::seconds(10);

		// Heard lying there.
		void Lies(const Protocol::DroppedItem& a_drop, std::uint32_t a_us)
		{
			if (a_us != 0 && a_drop.receiverId == a_us && a_drop.ownerId != a_us && !asked.contains(a_drop.dropId)) {
				waiting.insert(a_drop.dropId);
			}
		}
		void Gone(std::uint32_t a_dropId) { waiting.erase(a_dropId); }
		void Asked(std::uint32_t a_dropId)
		{
			waiting.erase(a_dropId);
			asked.insert(a_dropId);
		}

		[[nodiscard]] std::vector<std::uint32_t> Waiting() const { return { waiting.begin(), waiting.end() }; }
		[[nodiscard]] bool                       Any() const { return !waiting.empty(); }

		// Whether to say that a_giver gave something: not again for each thing of one window.
		bool Says(std::uint32_t a_giver, Clock::time_point a_now)
		{
			auto&      last = said[a_giver];
			const bool says = !last || a_now - *last >= SAY_EVERY;
			last = a_now;
			return says;
		}

		// Another world or session.
		void Clear()
		{
			waiting.clear();
			asked.clear();
			said.clear();
		}

	private:
		std::set<std::uint32_t>                                   waiting;
		std::set<std::uint32_t>                                   asked;
		std::map<std::uint32_t, std::optional<Clock::time_point>> said;
	};

	// A DropGone heard: whether it grants our claim, to pick our copy up as our take. Only a grant to us that answers a
	// claim of ours made in this world, whether or not it still waits (a_nonce, its echo of the claim's number, is a_ourNonce: our loads
	// and new games so far, from 1). A grant of a claim made before a load (it reached the server first, its answer came
	// after) is not ours to pick up or give back: the load's record settles it (DropStore::Reconcile). Picked up, the
	// item was in our player's hands and lying in the session again by that record: two of it (the TLA+ spec DropSave,
	// finding F10). Nor is the record's own reconcile (nonce 0). One of this world is ours even when a grant to
	// another ended our claim first (it was given back, our claim still on its way, and granted then): left there, the
	// server would hold it as ours and no game would have it.
	struct HeardGone
	{
		bool          toUs = false;     // its taker is our player
		std::uint32_t nonce = 0;
		std::uint32_t ourNonce = 0;
	};

	[[nodiscard]] constexpr bool AnswersClaim(const HeardGone& a_gone)
	{
		return a_gone.toUs && a_gone.nonce != 0 && a_gone.nonce == a_gone.ourNonce;
	}

	// Whether it ends our claim of it: it went to another (or back to its owner), or it answers ours. A grant to us that
	// answers no claim of this world leaves a claim made since waiting for its own answer.
	[[nodiscard]] constexpr bool EndsClaim(const HeardGone& a_gone)
	{
		return !a_gone.toUs || AnswersClaim(a_gone);
	}

	// ---- a take being finished ----------------------------------------------------------------------------------------

	// A take the server granted us: our game picks its copy up as our player's own take, and checks both that the copy
	// left the world and that our player's count of its base rose by the drop's count. Picked up again every RETRY_EVERY
	// while the copy still lies there, at most TRIES times; then it is given back to the session (kGiveBack).
	inline constexpr auto          TAKE_RETRY_EVERY = std::chrono::milliseconds(500);
	inline constexpr std::uint32_t TAKE_TRIES = 4;
	// How long after the copy left the world the count may take to rise (the engine adds it in its own task).
	inline constexpr auto TAKE_SETTLE = std::chrono::seconds(2);

	enum class TakeState : std::uint8_t
	{
		kDone,      // the copy left the world and the count rose: ours
		kWait,      // not yet: look again next frame
		kRetry,     // the copy still lies there: pick it up again now
		kGiveBack,  // tried TAKE_TRIES times and it still lies there: the session gets it back
		kUnsure,    // the copy left the world, but the count did not rise in TAKE_SETTLE: kept as ours, counted
	};

	struct TakeFacts
	{
		bool            copyInWorld = true;
		std::int64_t    before = 0;  // our player's count of the base when the take began
		std::int64_t    now = 0;
		std::uint32_t   count = 0;
		std::uint32_t   tries = 1;                // pick-ups made so far
		Clock::duration sinceTry{};               // since the last one
		std::optional<Clock::duration> sinceGone;  // since the copy was first seen gone
	};

	[[nodiscard]] constexpr TakeState JudgeTake(const TakeFacts& a_take)
	{
		if (!a_take.copyInWorld) {
			if (a_take.now >= a_take.before + static_cast<std::int64_t>(a_take.count)) {
				return TakeState::kDone;
			}
			return a_take.sinceGone && *a_take.sinceGone >= TAKE_SETTLE ? TakeState::kUnsure : TakeState::kWait;
		}
		if (a_take.sinceTry < TAKE_RETRY_EVERY) {
			return TakeState::kWait;
		}
		return a_take.tries >= TAKE_TRIES ? TakeState::kGiveBack : TakeState::kRetry;
	}

	// A take still being finished as a save is made (SKSE's kSaveGame, before the co-save is written): it must not wait
	// for the next frame, or the save holds the item (in our player's hands, or as the copy lying unblocked) while its
	// record lacks the take, and a load of it has the server lay the item down again: two of it. The copy out of the
	// world is ours (as kDone and kUnsure keep it), recorded taken before the co-save is written. The copy still lying
	// there is taken out of the world for the save (named in the co-save) and the take given back to the session: the
	// save holds no copy and no take, and the session's item lies there again for anyone.
	enum class SaveTake : std::uint8_t
	{
		kTook,      // the copy left the world: the record names the take
		kGiveBack,  // the copy still lies there: out of the world for the save, given back
	};

	[[nodiscard]] constexpr SaveTake JudgeTakeAtSave(const TakeFacts& a_take)
	{
		return a_take.copyInWorld ? SaveTake::kGiveBack : SaveTake::kTook;
	}

	// ---- our drops reported, not answered yet ----------------------------------------------------------------------------

	// Whether two are the same thing: all that makes the item (what it is, how many, its extras), not where it lies nor
	// whose or which drop it is.
	[[nodiscard]] inline bool SameItem(const Protocol::DroppedItem& a_one, const Protocol::DroppedItem& a_other)
	{
		return a_one.base == a_other.base && a_one.count == a_other.count && a_one.health == a_other.health &&
		       a_one.enchantment == a_other.enchantment && a_one.enchantmentMax == a_other.enchantmentMax && a_one.charge == a_other.charge &&
		       a_one.poison == a_other.poison && a_one.poisonCount == a_other.poisonCount && a_one.soul == a_other.soul && a_one.name == a_other.name &&
		       a_one.made == a_other.made;
	}

	// Our drops at rest, reported and waiting for the server's offer, by our nonce. The offer takes the reported item out of
	// our world, and it is found by its run-time ID, which the game gives to the next item it makes once the item is
	// picked up. So 5 dropped and reported, picked up, and 3 of the same dropped before the offer came may lie there under
	// the ID of the 5: the offer of the 5 must not take the 3 (the session would have 5 and our player's world 3 less: two
	// of them from nowhere). Three things tell the old item from the new: a tick that sees the ID free (ForgetGone), a new
	// drop named by the ID (Named), and, for what no tick has seen yet, the item there now being another (StillThere).
	class Reports
	{
	public:
		static constexpr std::size_t MAX = 64;
		static constexpr auto        FORGET = std::chrono::seconds(60);  // no answer (a lost session): it stays ours

		struct Report
		{
			std::uint32_t         ref = 0;  // 0: picked up since; its offer is answered kKept
			Protocol::DroppedItem item;     // as it was reported
			Clock::time_point     sent{};
		};

		// a_item reported, lying there as a_ref. False when full (it is not reported, and stays ours).
		bool Sent(std::uint32_t a_ref, const Protocol::DroppedItem& a_item, Clock::time_point a_now)
		{
			return out.size() < MAX && out.emplace(a_item.nonce, Report{ a_ref, a_item, a_now }).second;
		}

		// References of ours gone from the world: a_exists(ref), whether this game still has it. On every tick.
		template <class Exists>
		void ForgetGone(Exists&& a_exists)
		{
			for (auto& [nonce, report] : out) {
				if (report.ref != 0 && !a_exists(report.ref)) {
					report.ref = 0;
				}
			}
		}

		// Another drop of our player's became a_ref: what we reported under that ID was picked up.
		void Named(std::uint32_t a_ref)
		{
			for (auto& [nonce, report] : out) {
				if (report.ref == a_ref) {
					report.ref = 0;
				}
			}
		}

		// The one an offer of a_nonce answers; nullptr: we wait for none.
		[[nodiscard]] const Report* Find(std::uint64_t a_nonce) const
		{
			const auto it = out.find(a_nonce);
			return it != out.end() ? &it->second : nullptr;
		}

		// Whether the reported item still lies there: a_there, what its reference is now (none: nothing in the world).
		[[nodiscard]] static bool StillThere(const Report& a_report, const std::optional<Protocol::DroppedItem>& a_there)
		{
			return a_report.ref != 0 && a_there && SameItem(a_report.item, *a_there);
		}

		void Answered(std::uint64_t a_nonce) { out.erase(a_nonce); }

		// Those unanswered for FORGET: how many were let go of.
		std::size_t Expire(Clock::time_point a_now)
		{
			return std::erase_if(out, [&](const auto& a_entry) { return a_now - a_entry.second.sent >= FORGET; });
		}

		// The references they lie there as (for the search: never another drop's).
		void AddTo(std::unordered_set<std::uint32_t>& a_known) const
		{
			for (const auto& [nonce, report] : out) {
				if (report.ref != 0) {
					a_known.insert(report.ref);
				}
			}
		}

		// The connection was lost: no offer of these comes any more. Those that lie there still, to be reported afresh.
		[[nodiscard]] std::vector<Report> Lost()
		{
			std::vector<Report> there;
			for (auto& [nonce, report] : std::exchange(out, {})) {
				if (report.ref != 0) {
					there.push_back(std::move(report));
				}
			}
			return there;
		}

		[[nodiscard]] bool        Contains(std::uint64_t a_nonce) const { return out.contains(a_nonce); }
		[[nodiscard]] std::size_t Size() const { return out.size(); }
		void                      Clear() { out.clear(); }

	private:
		std::map<std::uint64_t, Report> out;
	};

	// What becomes of a drop of ours that is still to be reported. One of a lost connection (dropped while we were out, or its
	// report unanswered as the line went) waits for the return, also while its cell is not loaded.
	enum class Rest : std::uint8_t
	{
		kGone,    // picked up again, or no more: forgotten
		kWait,
		kReport,
	};
	struct RestFacts
	{
		bool there = false;     // it lies in our world
		bool withCell = false;  // it went with its cell, and the game keeps it with that
		bool settled = false;   // it came to rest (Settled)
		bool shared = false;    // we are in, and the server knows what our world holds
		bool linkLost = false;  // one of a lost connection
		bool paced = true;      // ... whose turn it is: they go one by one (LOST_EVERY)
	};
	[[nodiscard]] constexpr Rest JudgeRest(const RestFacts& a_rest)
	{
		if (!a_rest.there) {
			return a_rest.linkLost && a_rest.withCell ? Rest::kWait : Rest::kGone;
		}
		return a_rest.settled && a_rest.shared && (!a_rest.linkLost || a_rest.paced) ? Rest::kReport : Rest::kWait;
	}
	inline constexpr auto LOST_EVERY = std::chrono::milliseconds(300);  // the server takes four a second on end, and refuses more

	// ---- our drops the server hasn't confirmed ------------------------------------------------------------------------

	// Our drops our game took out of its world (kPlaced sent) that the server hasn't yet said lie there. The server forgets
	// an offer whose dropper leaves before their kPlaced reaches it, so if we leave first the item would be in no world:
	// our game gives each one left here back to our world instead (and our record no longer says it left). The server
	// tells us once it lies there (kDropPlaced, as everyone), or by its list or someone's take of it.
	class Unconfirmed
	{
	public:
		static constexpr std::size_t MAX = 64;

		// False when full (the drop is not taken out of our world then: kKept).
		bool Swapped(const Protocol::DroppedItem& a_drop)
		{
			if (out.size() >= MAX && !out.contains(a_drop.dropId)) {
				return false;
			}
			out[a_drop.dropId] = a_drop;
			return true;
		}

		// The server says it lies there (or lay there: someone took it).
		bool Heard(std::uint32_t a_dropId) { return out.erase(a_dropId) != 0; }

		[[nodiscard]] const std::map<std::uint32_t, Protocol::DroppedItem>& All() const { return out; }
		// We left: the ones never heard of, in the order they were dropped, to be given back to our world.
		std::vector<Protocol::DroppedItem> TakeAll()
		{
			std::vector<Protocol::DroppedItem> all;
			for (auto& [id, drop] : out) {
				all.push_back(std::move(drop));
			}
			out.clear();
			return all;
		}

		[[nodiscard]] bool        Waiting(std::uint32_t a_dropId) const { return out.contains(a_dropId); }
		[[nodiscard]] std::size_t Size() const { return out.size(); }
		void                      Clear() { out.clear(); }

	private:
		std::map<std::uint32_t, Protocol::DroppedItem> out;
	};

	// ---- what our world holds of the session's drops ------------------------------------------------------------------

	// Per session (a save may have played in more than one), what the drops did to our world: the drops whose item left it
	// (by our game's nonce) and the drops it took in (by drop ID). Saved in the co-save with each save, read back with it,
	// and sent to the server after every welcome and load (Protocol::DropRecord). The oldest session past MAX_SESSIONS,
	// and the oldest entry of a session past Protocol::MAX_DROP_RECORD, are forgotten.
	class Record
	{
	public:
		static constexpr std::size_t   MAX_SESSIONS = 8;
		static constexpr std::uint16_t VERSION = 1;

		// We are in a_session now (its welcome): its entry is the one changed and sent, the newest.
		void Bind(std::uint64_t a_session)
		{
			current = a_session;
			if (a_session == 0) {
				return;
			}
			const auto it = std::ranges::find(sessions, a_session, &Session::id);
			if (it != sessions.end()) {
				auto session = std::move(*it);
				sessions.erase(it);
				sessions.push_back(std::move(session));
				return;
			}
			sessions.push_back(Session{ a_session, {}, {} });
			while (sessions.size() > MAX_SESSIONS) {
				sessions.pop_front();
			}
		}
		[[nodiscard]] std::uint64_t Current() const { return current; }

		// An item we dropped left our world (our copy of it is the session's now).
		void Made(std::uint64_t a_nonce) { Add(Entry()->made, a_nonce); }
		// An item we dropped is back in our world after all (we left before the server confirmed it, or it went back
		// with us as we left).
		void Unmade(std::uint64_t a_nonce) { Erase(Entry()->made, a_nonce); }
		// ... in a_session's entry, bound or not: an item given back to our world after we left a_session (the record is
		// bound to no session by then, and that entry is the one a rejoin or a later save sends). Nothing if not kept.
		void Unmade(std::uint64_t a_session, std::uint64_t a_nonce)
		{
			if (const auto s = Find(a_session)) {
				Erase(s->made, a_nonce);
			}
		}
		// The session played last as the save was made, whose items the save may hold (InSave). 0: none.
		[[nodiscard]] std::uint64_t Newest() const { return sessions.empty() ? 0 : sessions.back().id; }
		// The save being made holds these items of ours (InSave): their nonces go to the end of this session's, in this order,
		// as their references come last in the list of what the save names. So a load knows which is whose with nothing more
		// in the save, and a game that knows nothing of it reads the record as ever.
		void HeldBySave(const std::vector<std::uint64_t>& a_nonces)
		{
			auto& made = Entry()->made;
			for (const auto nonce : a_nonces) {
				if (std::erase(made, nonce) != 0) {
					made.push_back(nonce);
				}
			}
		}
		// Whose nonce stands at that place from the end of that list (0: the last). 0: nobody's.
		[[nodiscard]] std::uint64_t NewestAt(std::size_t a_fromEnd) const
		{
			if (sessions.empty() || a_fromEnd >= sessions.back().made.size()) {
				return 0;
			}
			const auto& made = sessions.back().made;
			return made[made.size() - 1 - a_fromEnd];
		}
		// A load gave some of them back to this world (AtLoad::kKeep), each by its place from the end of that list (0: the
		// last): they are out of it no more.
		void NewestBack(const std::vector<std::size_t>& a_fromEnd)
		{
			if (sessions.empty()) {
				return;
			}
			auto&                      made = sessions.back().made;
			std::vector<std::uint64_t> back;
			for (const auto at : a_fromEnd) {
				if (at < made.size()) {
					back.push_back(made[made.size() - 1 - at]);
				}
			}
			for (const auto nonce : back) {
				Erase(made, nonce);
			}
		}
		// We took a drop: it is in our world.
		void Took(std::uint32_t a_dropId)
		{
			Add(Entry()->taken, a_dropId);
			if (current != 0) {
				unsaved.insert({ current, a_dropId });
			}
		}
		// A take we could not finish: it is not in our world.
		void Untook(std::uint32_t a_dropId)
		{
			Erase(Entry()->taken, a_dropId);
			unsaved.erase({ current, a_dropId });
		}

		// The takes of the session we are in that a save of this world holds, and the news that one was just written.
		[[nodiscard]] std::vector<std::uint32_t> SavedTakes() const
		{
			std::vector<std::uint32_t> ids;
			if (const auto s = Find(current)) {
				std::ranges::copy_if(s->taken, std::back_inserter(ids), [&](std::uint32_t a_id) { return !unsaved.contains({ current, a_id }); });
			}
			return ids;
		}
		// A save's takes: those no save had held as it was written (Unsaved), and that one being on the disk (MarkSaved).
		using Takes = std::set<std::pair<std::uint64_t, std::uint32_t>>;
		[[nodiscard]] const Takes& Unsaved() const { return unsaved; }
		void MarkSaved(const Takes& a_takes)
		{
			for (const auto& take : a_takes) {
				unsaved.erase(take);
			}
		}

		[[nodiscard]] bool HasMade(std::uint64_t a_nonce) const
		{
			const auto s = Find(current);
			return s && std::ranges::find(s->made, a_nonce) != s->made.end();
		}
		[[nodiscard]] bool HasTaken(std::uint32_t a_dropId) const
		{
			const auto s = Find(current);
			return s && std::ranges::find(s->taken, a_dropId) != s->taken.end();
		}

		// The record of the session we are in, for the server.
		[[nodiscard]] Protocol::DropRecord ForSession() const
		{
			Protocol::DropRecord record{ .sessionId = current, .made = {}, .taken = {} };
			if (const auto s = Find(current)) {
				record.made.assign(s->made.begin(), s->made.end());
				record.taken.assign(s->taken.begin(), s->taken.end());
			}
			return record;
		}

		[[nodiscard]] bool Empty() const { return sessions.empty(); }
		[[nodiscard]] std::size_t Sessions() const { return sessions.size(); }

		// The co-save's bytes: the version, the sessions (oldest first), each its id and its lists.
		[[nodiscard]] std::vector<std::uint8_t> Save() const
		{
			std::vector<std::uint8_t> out;
			Put(out, VERSION);
			Put(out, static_cast<std::uint16_t>(sessions.size()));
			for (const auto& s : sessions) {
				Put(out, s.id);
				Put(out, static_cast<std::uint16_t>(s.made.size()));
				for (const auto nonce : s.made) {
					Put(out, nonce);
				}
				Put(out, static_cast<std::uint16_t>(s.taken.size()));
				for (const auto id : s.taken) {
					Put(out, id);
				}
			}
			return out;
		}

		// The record a save held (Save's bytes). False, the record empty, for bytes that can't be read: the world is then
		// taken to hold none of any session's drops.
		bool Load(std::span<const std::uint8_t> a_bytes)
		{
			sessions.clear();
			unsaved.clear();  // all it has is in that save
			current = 0;
			std::size_t   at = 0;
			std::uint16_t version = 0;
			std::uint16_t count = 0;
			if (!Get(a_bytes, at, version) || version != VERSION || !Get(a_bytes, at, count) || count > MAX_SESSIONS) {
				return false;
			}
			for (std::uint16_t i = 0; i < count; ++i) {
				Session       s;
				std::uint16_t n = 0;
				if (!Get(a_bytes, at, s.id) || !Get(a_bytes, at, n) || n > Protocol::MAX_DROP_RECORD) {
					sessions.clear();
					return false;
				}
				for (std::uint16_t j = 0; j < n; ++j) {
					std::uint64_t nonce = 0;
					if (!Get(a_bytes, at, nonce)) {
						sessions.clear();
						return false;
					}
					s.made.push_back(nonce);
				}
				if (!Get(a_bytes, at, n) || n > Protocol::MAX_DROP_RECORD) {
					sessions.clear();
					return false;
				}
				for (std::uint16_t j = 0; j < n; ++j) {
					std::uint32_t id = 0;
					if (!Get(a_bytes, at, id)) {
						sessions.clear();
						return false;
					}
					s.taken.push_back(id);
				}
				sessions.push_back(std::move(s));
			}
			if (at != a_bytes.size()) {
				sessions.clear();
				return false;
			}
			return true;
		}

		void Clear()
		{
			sessions.clear();
			unsaved.clear();
			current = 0;
		}

	private:
		struct Session
		{
			std::uint64_t             id = 0;
			std::deque<std::uint64_t> made;
			std::deque<std::uint32_t> taken;
		};

		Session* Entry()
		{
			if (current == 0) {
				return &unbound;  // no session: nothing kept
			}
			const auto it = std::ranges::find(sessions, current, &Session::id);
			if (it != sessions.end()) {
				return &*it;
			}
			Bind(current);
			return &sessions.back();
		}
		[[nodiscard]] const Session* Find(std::uint64_t a_id) const
		{
			if (a_id == 0) {
				return nullptr;
			}
			const auto it = std::ranges::find(sessions, a_id, &Session::id);
			return it != sessions.end() ? &*it : nullptr;
		}
		Session* Find(std::uint64_t a_id)
		{
			if (a_id == 0) {
				return nullptr;
			}
			const auto it = std::ranges::find(sessions, a_id, &Session::id);
			return it != sessions.end() ? &*it : nullptr;
		}

		template <class T>
		static void Add(std::deque<T>& a_list, T a_value)
		{
			if (std::ranges::find(a_list, a_value) != a_list.end()) {
				return;
			}
			a_list.push_back(a_value);
			while (a_list.size() > Protocol::MAX_DROP_RECORD) {
				a_list.pop_front();
			}
		}
		template <class T>
		static void Erase(std::deque<T>& a_list, T a_value)
		{
			std::erase(a_list, a_value);
		}

		template <class T>
		static void Put(std::vector<std::uint8_t>& a_out, T a_value)
		{
			for (std::size_t i = 0; i < sizeof(T); ++i) {
				a_out.push_back(static_cast<std::uint8_t>((static_cast<std::uint64_t>(a_value) >> (8 * i)) & 0xFF));
			}
		}
		template <class T>
		static bool Get(std::span<const std::uint8_t> a_in, std::size_t& a_at, T& a_value)
		{
			if (a_at + sizeof(T) > a_in.size()) {
				return false;
			}
			std::uint64_t v = 0;
			for (std::size_t i = 0; i < sizeof(T); ++i) {
				v |= static_cast<std::uint64_t>(a_in[a_at + i]) << (8 * i);
			}
			a_value = static_cast<T>(v);
			a_at += sizeof(T);
			return true;
		}

		std::deque<Session> sessions;
		std::uint64_t       current = 0;
		Session             unbound;
		// Takes (session, drop) no save holds yet. Not in the save itself: what a save has, it holds.
		Takes unsaved;
	};

	// ---- what lies in the session, as this game heard it ------------------------------------------------------------

	// The drops lying in the session as this game heard them (kDropPlaced to all, a kDropList, gone with kDropGone), so a
	// copy is kept of each. A list being heard replaces the book once its last packet comes (BeginList, Listed, EndList):
	// the drops it lacks are gone. A drop heard placed while a list is coming is kept too (it may have been placed after
	// the server wrote the list).
	class Lying
	{
	public:
		void Placed(const Protocol::DroppedItem& a_drop)
		{
			drops[a_drop.dropId] = a_drop;
			if (listing) {
				listed.insert(a_drop.dropId);
			}
		}
		// Gone: true when it lay here.
		bool Gone(std::uint32_t a_dropId)
		{
			listed.erase(a_dropId);
			return drops.erase(a_dropId) != 0;
		}
		void BeginList()
		{
			if (!listing) {
				listing = true;
				listed.clear();
			}
		}
		void Listed(const Protocol::DroppedItem& a_drop)
		{
			BeginList();
			Placed(a_drop);
		}
		// The list's last packet came: the drops it did not name are gone, each returned.
		std::vector<std::uint32_t> EndList()
		{
			std::vector<std::uint32_t> gone;
			for (auto it = drops.begin(); it != drops.end();) {
				if (!listed.contains(it->first)) {
					gone.push_back(it->first);
					it = drops.erase(it);
				} else {
					++it;
				}
			}
			listing = false;
			listed.clear();
			return gone;
		}

		[[nodiscard]] const Protocol::DroppedItem* Find(std::uint32_t a_dropId) const
		{
			const auto it = drops.find(a_dropId);
			return it != drops.end() ? &it->second : nullptr;
		}
		// Our own drops lying there (ownerId a_us), for the give-back as we leave.
		[[nodiscard]] std::vector<Protocol::DroppedItem> OwnedBy(std::uint32_t a_us) const
		{
			std::vector<Protocol::DroppedItem> out;
			for (const auto& [id, drop] : drops) {
				if (drop.ownerId == a_us) {
					out.push_back(drop);
				}
			}
			return out;
		}
		[[nodiscard]] const std::map<std::uint32_t, Protocol::DroppedItem>& All() const { return drops; }
		[[nodiscard]] std::size_t Size() const { return drops.size(); }
		void Clear()
		{
			drops.clear();
			listed.clear();
			listing = false;
		}

	private:
		std::map<std::uint32_t, Protocol::DroppedItem> drops;
		std::unordered_set<std::uint32_t>              listed;
		bool                                           listing = false;
	};

	// ---- our items others took, kept until a save of theirs holds them -------------------------------------------------------

	class Pledges
	{
	public:
		void Lent(const Protocol::DroppedItem& a_drop) { items[a_drop.dropId] = a_drop; }
		// Our own, granted to us and given back: ours to keep until the server's word that it lies there again. The server lists
		// it as ours, not as lent, so its list does not end this; a load does (FromLoad).
		void GivenBack(const Protocol::DroppedItem& a_drop)
		{
			items[a_drop.dropId] = a_drop;
			givenBack.insert(a_drop.dropId);
		}
		void FromLoad()
		{
			for (const auto id : std::exchange(givenBack, {})) {
				items.erase(id);
			}
		}
		// The taker's save holds it, it lies there again, or it was handed back to us.
		void Settled(std::uint32_t a_dropId)
		{
			items.erase(a_dropId);
			givenBack.erase(a_dropId);
		}
		// The server's word of all of them, in packets: in the place of what we had, once the last is here.
		void Listed(const Protocol::DropList& a_list)
		{
			for (const auto& drop : a_list.drops) {
				listed[drop.dropId] = drop;
			}
			if (a_list.last) {
				for (const auto id : givenBack) {
					listed.insert({ id, items.at(id) });
				}
				items = std::exchange(listed, {});
			}
		}
		[[nodiscard]] const std::map<std::uint32_t, Protocol::DroppedItem>& All() const { return items; }
		[[nodiscard]] std::size_t Size() const { return items.size(); }
		void Clear()
		{
			items.clear();
			listed.clear();
			givenBack.clear();
		}

	private:
		std::map<std::uint32_t, Protocol::DroppedItem> items;
		std::map<std::uint32_t, Protocol::DroppedItem> listed;
		std::set<std::uint32_t>                        givenBack;  // of items
	};

	// ---- our items lying in the session, in a save ------------------------------------------------------------------------

	// Those of our items that a save made now must hold: they left our world for the session (the record says so), and still
	// lie there, or the server has not said yet that they do, or a friend has them whose saves don't yet. A save without them would have them nowhere once it is loaded
	// outside the session. a_takenOutAfter: whether what is placed for the save is sure to be taken out as it is written
	// (SaveCall::Inside); if not, none is placed, and the save is as it was before.
	[[nodiscard]] inline std::vector<Protocol::DroppedItem> InSave(bool a_takenOutAfter, const Record& a_record, const Lying& a_lying,
		const Unconfirmed& a_unconfirmed, std::uint32_t a_us, const Pledges& a_pledges = {})
	{
		std::vector<Protocol::DroppedItem> items;
		if (!a_takenOutAfter || a_us == 0) {
			return items;
		}
		for (auto& drop : a_lying.OwnedBy(a_us)) {
			if (a_record.HasMade(drop.nonce)) {
				items.push_back(std::move(drop));
			}
		}
		for (const auto& [id, drop] : a_unconfirmed.All()) {
			if (a_record.HasMade(drop.nonce) && !a_lying.Find(id)) {
				items.push_back(drop);
			}
		}
		for (const auto& [id, drop] : a_pledges.All()) {
			if (a_record.HasMade(drop.nonce) && !a_lying.Find(id) && !a_unconfirmed.Waiting(id)) {
				items.push_back(drop);
			}
		}
		return items;
	}

	// Where an item of ours goes that is put back into our world, for a save or as we leave a session.
	enum class Home : std::uint8_t
	{
		kSpot,  // where it lay, in its own cell or world, however far our player is; never by our player
		kPack,  // that place can't be used: our player's pack
	};

	// a_interior: the cell it names is an interior this game has. a_world: this game has the world it names.
	[[nodiscard]] inline Home HomeOf(const Protocol::DroppedItem& a_item, bool a_interior, bool a_world)
	{
		if (!std::isfinite(a_item.x) || !std::isfinite(a_item.y) || !std::isfinite(a_item.z)) {
			return Home::kPack;
		}
		return (a_item.cell != 0 ? a_interior : a_item.worldspace != 0 && a_world) ? Home::kSpot : Home::kPack;
	}

	// Whether an item the co-save keeps whole (it had no place in the save's world) comes back at this load: as with those that
	// do lie in it (JudgeAtLoad), anywhere but in the session it lies in. a_session: ours now (0: none). a_saved: the save's.
	[[nodiscard]] constexpr bool OwedAtLoad(std::uint64_t a_session, std::uint64_t a_saved)
	{
		return a_session == 0 || a_session != a_saved;
	}

	// What a_gather gives, tried once more should it fail: it only reads. A second failure is passed on.
	template <class Gather>
	[[nodiscard]] auto GatheredOrAgain(Gather&& a_gather)
	{
		try {
			return a_gather();
		} catch (...) {
		}
		return a_gather();
	}

	// Our items are placed for a save by a_place, which puts one that has no place into a_owed (the save keeps it whole). Should it
	// fail on its way, all of them are owed, those placed already too, which a_undo takes out of the world again: whatever fails, each
	// of a_items is in the save, once. The failure is passed on.
	template <class Place, class Undo>
	void PlacedOrOwed(std::vector<Protocol::DroppedItem> a_items, std::vector<Protocol::DroppedItem>& a_owed, Place&& a_place, Undo&& a_undo)
	{
		try {
			a_place(std::as_const(a_items));
		} catch (...) {
			a_owed = std::move(a_items);
			a_undo();
			throw;
		}
	}

	// The way into the pack. A pick-up is what the game does with a thing of our player's own. It is a theft for one stolen from
	// somebody: whoever sees it raises the alarm a second time (+681DE0, from +74C560). And it takes nothing the game calls
	// unplayable, but leaves it lying. Those two are added to the pack as they are, with nobody's hand on them.
	enum class PackWay : std::uint8_t
	{
		kPickUp,
		kAdd,
	};
	[[nodiscard]] constexpr PackWay PackWayOf(bool a_stolen, bool a_playable)
	{
		return a_stolen || !a_playable ? PackWay::kAdd : PackWay::kPickUp;
	}

	// Whether what was handed to the pack is in it, or was: its count there rose, the reference picked up left the world, or the
	// game told that our player gained it. Another mod may take it out again within the same call: then the count says nothing, and
	// giving it again would double it.
	[[nodiscard]] constexpr bool WasGiven(std::int64_t a_before, std::int64_t a_now, bool a_leftWorld, bool a_told)
	{
		return a_now > a_before || a_leftWorld || a_told;
	}

	// A form as its plugin names it, which holds whatever the load order is by then. No plugin: no form, or, with a
	// number, one that could not be named: something was there, and what it was nobody can say any more.
	struct FormName
	{
		std::string   plugin;
		std::uint32_t local = 0;

		bool operator==(const FormName&) const = default;
	};

	// An item the co-save keeps whole, with the names of what makes it that item: its base, its enchantment, and its poison or whom
	// it was stolen from. waits: it lies in no session, but waits in our saves until it can come back as it was.
	struct Kept
	{
		Protocol::DroppedItem   item;
		std::array<FormName, 3> names;
		bool                    waits = false;
		std::vector<FormName>   madeNames;  // of each effect of an enchantment its player made (item.made), in that order
	};

	// In the place of the enchantment's name when its player made it: no plugin has it, so an older version, which knows nothing of the
	// record of what it does (MadeToBytes), lets the item wait instead of giving it back without its enchantment.
	inline const FormName MADE_ENCHANTMENT{ {}, 0xFFFFFFFF };

	// Its player's own enchantment, and nothing says any more what it did: an older version saved the item since, or that record was damaged.
	[[nodiscard]] inline bool LostMade(const Kept& a_kept)
	{
		return a_kept.names[1] == MADE_ENCHANTMENT && (a_kept.item.made.empty() || a_kept.item.made.size() != a_kept.madeNames.size());
	}

	// At a load: each named form's ID as it is now (a_find: 0 for one this game lacks), and whether the item can come back. One that
	// lacks a mod would come back as less than it was, a stolen one as our player's own, so it goes on waiting for that mod.
	// One whose player's own enchantment is lost (LostMade) comes back without it: no later save would say it either.
	// Without names (a save of 0.3.3) the IDs are as the save's own load order gave them.
	template <class Find>
	[[nodiscard]] bool ComesBack(Kept& a_kept, Find&& a_find)
	{
		bool whole = true;
		const std::array ids{ &a_kept.item.base, &a_kept.item.enchantment, &a_kept.item.poison };
		for (std::size_t i = 0; i < ids.size(); ++i) {
			if (const auto& name = a_kept.names[i]; i == 1 && name == MADE_ENCHANTMENT) {
				*ids[i] = 0;
				if (LostMade(a_kept)) {
					a_kept.item.made.clear();
					a_kept.item.enchantmentMax = 0;
					a_kept.item.charge = -1.0f;
				}
				for (std::size_t k = 0; k < a_kept.item.made.size(); ++k) {
					a_kept.item.made[k].effect = a_kept.madeNames[k].plugin.empty() ? 0 : a_find(a_kept.madeNames[k]);
					whole = whole && a_kept.item.made[k].effect != 0;
				}
			} else if (!name.plugin.empty()) {
				*ids[i] = a_find(name);
				whole = whole && *ids[i] != 0;
			} else if (name.local != 0) {
				whole = false;
			}
		}
		return whole;
	}

	// At a load: what becomes of each item the co-save keeps whole (nullopt: it can't be read, but keeps its place for the names).
	// a_home: those that lay in a session come back here too (OwedAtLoad). a_back(kept) brings one back, or says false: it goes on
	// waiting in a_waiting, which every save writes whole. So does one whose turn fails: it is lost to no save, and costs the others
	// nothing. a_namesShort: the names were there and could not all be read, so whether an item without them waits is not known; it is
	// taken to: rather there twice than gone. How many failed.
	template <class Back>
	std::size_t EachOwed(std::vector<std::optional<Protocol::DroppedItem>> a_items, std::vector<Kept> a_names, bool a_namesShort, bool a_home,
		std::vector<Kept>& a_waiting, Back&& a_back)
	{
		std::size_t failed = 0;
		a_waiting.reserve(a_waiting.size() + a_items.size());  // from here nothing but a_back can fail
		for (std::size_t i = 0; i < a_items.size(); ++i) {
			if (!a_items[i]) {
				continue;
			}
			Kept kept;
			if (i < a_names.size()) {
				kept = std::move(a_names[i]);
			} else {
				kept.waits = a_namesShort;
			}
			auto made = std::move(kept.item.made);
			kept.item = std::move(*a_items[i]);
			kept.item.made = std::move(made);
			if (!kept.waits && !a_home) {
				continue;  // it lies in the session
			}
			bool back = false;
			try {
				back = a_back(kept);
			} catch (...) {
				++failed;
			}
			if (!back) {
				kept.waits = true;
				a_waiting.push_back(std::move(kept));
			}
		}
		return failed;
	}

	// The names, in a record of their own beside the items' (in the same order): that one stays as 0.3.3 writes and reads it.
	[[nodiscard]] inline std::vector<std::uint8_t> NamesToBytes(const std::vector<Kept>& a_kept)
	{
		std::vector<std::uint8_t> out;
		const auto number = [&](std::uint32_t a_value, int a_bytes) {
			for (int i = 0; i < a_bytes; ++i) {
				out.push_back(static_cast<std::uint8_t>(a_value >> (8 * i)));
			}
		};
		number(static_cast<std::uint32_t>(a_kept.size()), 4);
		for (const auto& kept : a_kept) {
			number(kept.waits ? 1 : 0, 1);
			for (const auto& name : kept.names) {
				const auto size = (std::min<std::size_t>)(name.plugin.size(), 0xFFFF);
				number(static_cast<std::uint32_t>(size), 2);
				out.insert(out.end(), name.plugin.begin(), name.plugin.begin() + static_cast<std::ptrdiff_t>(size));
				number(name.local, 4);
			}
		}
		return out;
	}

	// Each item's names and whether it waits, its item empty. Of bytes cut short (a damaged save), those read whole before the cut.
	[[nodiscard]] inline std::vector<Kept> NamesFromBytes(std::span<const std::uint8_t> a_bytes)
	{
		std::size_t at = 0;
		bool        good = true;
		const auto number = [&](std::size_t a_size) {
			std::uint32_t value = 0;
			if (!good || a_bytes.size() - at < a_size) {
				good = false;
				return value;
			}
			for (std::size_t i = 0; i < a_size; ++i) {
				value |= static_cast<std::uint32_t>(a_bytes[at++]) << (8 * i);
			}
			return value;
		};
		std::vector<Kept> out;
		const auto        n = number(4);
		for (std::uint32_t i = 0; good && i < n; ++i) {
			Kept kept;
			kept.waits = number(1) != 0;
			for (auto& name : kept.names) {
				const auto size = number(2);
				if (!good || a_bytes.size() - at < size) {
					return out;
				}
				name.plugin.assign(a_bytes.begin() + static_cast<std::ptrdiff_t>(at), a_bytes.begin() + static_cast<std::ptrdiff_t>(at + size));
				at += size;
				name.local = number(4);
			}
			if (good) {
				out.push_back(std::move(kept));
			}
		}
		return out;
	}

	// What the enchantments their player made do, in one more record beside the items' (in the same order; no effects for an item
	// with none), each effect by its plugin's name.
	[[nodiscard]] inline std::vector<std::uint8_t> MadeToBytes(const std::vector<Kept>& a_kept)
	{
		constexpr std::size_t MOST_NAME = 0xFFFF;
		Protocol::Writer      w{ Protocol::MessageType::kReportDrop };  // (its first byte says nothing here)
		w.U32(static_cast<std::uint32_t>(a_kept.size()));
		for (const auto& kept : a_kept) {
			const auto count = kept.names[1] == MADE_ENCHANTMENT ? (std::min)({ kept.item.made.size(), kept.madeNames.size(), Protocol::MAX_MADE_PARTS }) : 0;
			w.U8(static_cast<std::uint8_t>(count));
			for (std::size_t i = 0; i < count; ++i) {
				const auto& name = kept.madeNames[i];
				w.U16(static_cast<std::uint16_t>((std::min)(name.plugin.size(), MOST_NAME)));
				for (std::size_t k = 0; k < (std::min)(name.plugin.size(), MOST_NAME); ++k) {
					w.U8(static_cast<std::uint8_t>(name.plugin[k]));
				}
				w.U32(name.local);
				w.F32(kept.item.made[i].magnitude);
				w.U32(kept.item.made[i].area);
				w.U32(kept.item.made[i].duration);
			}
		}
		return w.Data();
	}

	// Into the items the names were read for. One whose effects can't be read has none (LostMade).
	inline void MadeFromBytes(std::span<const std::uint8_t> a_bytes, std::vector<Kept>& a_kept)
	{
		Protocol::Reader r{ a_bytes };
		r.U8();
		const auto n = r.U32();
		if (!r.Ok() || n != a_kept.size()) {
			return;
		}
		for (auto& kept : a_kept) {
			const auto                      count = r.U8();
			std::vector<Protocol::MadePart> made;
			std::vector<FormName>           names;
			if (!r.Ok() || count > Protocol::MAX_MADE_PARTS) {
				return;
			}
			for (std::uint8_t i = 0; i < count; ++i) {
				FormName   name;
				const auto size = r.U16();
				for (std::uint16_t k = 0; r.Ok() && k < size; ++k) {
					name.plugin.push_back(static_cast<char>(r.U8()));
				}
				name.local = r.U32();
				Protocol::MadePart part{ .effect = 1 };  // named, not known yet: ComesBack finds it
				part.magnitude = r.F32();
				part.area = r.U32();
				part.duration = r.U32();
				if (!r.Ok() || !Protocol::MadePartHolds(part)) {
					return;
				}
				made.push_back(part);
				names.push_back(std::move(name));
			}
			kept.item.made = std::move(made);
			kept.madeNames = std::move(names);
		}
	}

	// What the co-save names, as pairs of a reference and its base: first the session's copies, then OURS_FROM_HERE if there are
	// any of ours, then our own items put into the save (InSave). That entry names no reference (none has ID 0), so a game of 0.3.2
	// or older passes over it, and removes both kinds. A copy can't be told by being disabled: one that went with its cell when
	// it unloaded (Retire::Lost) is in the save as it was, enabled.
	using Named = std::pair<std::uint32_t, std::uint32_t>;
	inline constexpr Named OURS_FROM_HERE{ 0, 0 };

	// Where ours begin in the list; its size: none are ours (a save of 0.3.2 or older too).
	[[nodiscard]] inline std::size_t FirstOurs(const std::vector<Named>& a_named)
	{
		const auto it = std::ranges::find(a_named, OURS_FROM_HERE);
		return it == a_named.end() ? a_named.size() : static_cast<std::size_t>(it - a_named.begin()) + 1;
	}

	// What a load does with one the list names.
	enum class AtLoad : std::uint8_t
	{
		kNothing,  // not in this world
		kRemove,   // a copy; or our item, loaded in the very session it lies in: the server knows who has it now
		kKeep,     // our item, loaded anywhere else: ours again, whoever took it since (nothing lost goes before never doubled)
	};

	// a_ours: it is named after OURS_FROM_HERE. a_there: the world has it (or keeps it for a cell not loaded). a_disabled: it is there
	// and disabled. a_session: the session we are in (0: none). a_saved: Record::Newest of the save.
	[[nodiscard]] constexpr AtLoad JudgeAtLoad(bool a_ours, bool a_there, bool a_disabled, std::uint64_t a_session, std::uint64_t a_saved)
	{
		if (!a_there) {
			return AtLoad::kNothing;
		}
		return a_ours && !a_disabled && (a_session == 0 || a_session != a_saved) ? AtLoad::kKeep : AtLoad::kRemove;
	}

	// ---- an offer heard ---------------------------------------------------------------------------------------------------

	// What our game does with a kDropPlaced (Offer): a_ours: its owner is us and its nonce one we reported and are still
	// waiting on (a_waiting); a_stillThere: our item still lies where it came to rest (not picked up again).
	// a_neverLeft: it is ours and our record has it as never out of our world (an offer that came after we stopped waiting).
	enum class Offer : std::uint8_t
	{
		kRefused,  // dropId 0: not given; our item stays ours, an ordinary one
		kSwap,     // the offer: take our item out of our world, record it, say kPlaced, show the session's copy
		kKept,     // the offer, but our player picked it up again: kKept, it never lay anywhere
		kLies,     // it lies there for everyone (ours confirmed, or anyone's): keep a copy of it
	};

	[[nodiscard]] constexpr Offer HearPlaced(std::uint32_t a_dropId, bool a_ours, bool a_waiting, bool a_stillThere, bool a_neverLeft = false)
	{
		if (a_ours && a_waiting) {
			if (a_dropId == 0) {
				return Offer::kRefused;
			}
			return a_stillThere ? Offer::kSwap : Offer::kKept;
		}
		if (a_dropId == 0) {
			return Offer::kRefused;
		}
		return a_neverLeft ? Offer::kKept : Offer::kLies;
	}

	// ---- which reference a drop became -----------------------------------------------------------------------------------

	// The engine's container event for our player's drop names the reference the item became by its form ID. Read as
	// the handle CommonLib declares there it named none, for every drop, so nothing was given at first (every drop judged
	// noref). The reference is found three ways, the first that answers, whichever way our player dropped the item (the
	// inventory menu's Drop, the console's player.drop, a script's DropObject, the dev channel's):
	//   1. the event's own ID, of a reference there as the event came (kEvent) or by the tick (kLate);
	//   2. what our player's drop call returned: the game side hooks the player's RemoveItem (reason kDropping, into the
	//      world) and DropObject, and hands each reference they made here (AddCall); an event of the same item takes the
	//      oldest one of the same count, else the oldest of that item: kCall;
	//   3. a search near our player, once an event has waited CALL_WAIT for its call: a reference made at run time of the
	//      same item and count, in the world, within SEARCH_RADIUS, that is no drop this game knows of nor one named
	//      before; the newest (the highest run-time ID): kSearch.
	// An event none of them names is kNone, judged noref as before: nothing taken out of our world, nothing given.
	enum class NamedBy : std::uint8_t
	{
		kEvent,   // the event's ID, its reference there in the sink
		kLate,    // the event's ID, its reference there by the tick
		kCall,    // the reference our player's drop call returned
		kSearch,  // found near our player
		kNone,    // not found: noref
	};
	inline constexpr std::size_t NAMED_BY_COUNT = static_cast<std::size_t>(NamedBy::kNone) + 1;

	[[nodiscard]] constexpr const char* NamedByName(NamedBy a_by)
	{
		switch (a_by) {
		case NamedBy::kEvent:
			return "event";
		case NamedBy::kLate:
			return "late";
		case NamedBy::kCall:
			return "call";
		case NamedBy::kSearch:
			return "search";
		case NamedBy::kNone:
			return "none";
		}
		return "?";
	}

	class Naming
	{
	public:
		static constexpr auto        CALL_WAIT = std::chrono::milliseconds(250);  // an event with no reference waits this for its call
		static constexpr auto        CALL_KEEP = std::chrono::seconds(2);         // a call no event took is forgotten after this
		static constexpr std::size_t MAX_EVENTS = 64;
		static constexpr std::size_t MAX_CALLS = 64;
		static constexpr std::size_t MAX_RECENT = 256;    // references named lately and still there, never handed to a later event
		static constexpr float       SEARCH_RADIUS = 1024.0f;  // units around our player (an item rolls down stairs)

		struct Event
		{
			std::uint32_t     ref = 0;  // the reference the event named (there in the sink, or late); 0: none
			std::uint32_t     base = 0;
			std::uint32_t     count = 0;
			bool              byPlayer = false;
			bool              late = false;  // its reference was there on the tick, not yet in the sink
			Clock::time_point at{};          // when the tick first read it
			std::uint32_t     lent = 0;      // of count, those lent our player (UseRules::Loans): carried along
		};

		struct Named
		{
			Event   event;  // event.ref: the reference it became (0 with kSearch: the caller searches)
			NamedBy by = NamedBy::kNone;
		};

		// A reference near our player, for the search.
		struct Found
		{
			std::uint32_t ref = 0;
			std::uint32_t base = 0;
			std::uint32_t count = 1;  // its count (1 when it holds none)
			bool          runtime = false;
			bool          inWorld = false;
			float         distance = 0.0f;
		};

		// Of a stack of a_count dropped by hand, a_lent of them lent our player for a friend's use: how many stay in the
		// world, their own (0: none does, the whole stack goes).
		[[nodiscard]] static constexpr std::uint32_t Stays(std::uint32_t a_count, std::uint32_t a_lent) { return a_count - (std::min)(a_count, a_lent); }

		// Whether a save made now would hold a lent item dropped by hand that is not taken out of the world yet: one still
		// waiting to be named here (a_queued: or one the tick has not read at all).
		[[nodiscard]] bool SaveHoldsLent(bool a_queued) const
		{
			return a_queued || std::ranges::any_of(events, [](const Event& a_event) { return a_event.lent != 0; });
		}

		// An event of our player's drop. False when full (the caller counts it, and the drop stays an ordinary item).
		bool AddEvent(const Event& a_event)
		{
			if (a_event.base == 0 || events.size() >= MAX_EVENTS) {
				return false;
			}
			events.push_back(a_event);
			return true;
		}

		// A reference our player's drop call made. None (0), or one named already, is not kept; past MAX_CALLS the
		// oldest goes (forgotten).
		void AddCall(std::uint32_t a_ref, std::uint32_t a_base, std::uint32_t a_count, Clock::time_point a_now)
		{
			if (a_ref == 0 || a_base == 0 || recent.contains(a_ref) || std::ranges::find(calls, a_ref, &Call::ref) != calls.end()) {
				return;
			}
			if (calls.size() >= MAX_CALLS) {
				calls.pop_front();
				++forgotten;
			}
			calls.push_back({ a_ref, a_base, a_count, a_now });
		}

		// The events named or due for a search now, in the order they came; the others wait. Calls no event took in
		// CALL_KEEP are forgotten.
		std::vector<Named> Take(Clock::time_point a_now)
		{
			std::vector<Named> out;
			for (auto it = events.begin(); it != events.end();) {
				auto event = *it;
				if (event.ref != 0) {
					if (const auto call = std::ranges::find(calls, event.ref, &Call::ref); call != calls.end()) {
						calls.erase(call);
					}
					Gave(event.ref);
					out.push_back({ event, event.late ? NamedBy::kLate : NamedBy::kEvent });
					it = events.erase(it);
					continue;
				}
				auto call = std::ranges::find_if(calls, [&](const Call& a_call) { return a_call.base == event.base && a_call.count == event.count; });
				if (call == calls.end()) {
					call = std::ranges::find(calls, event.base, &Call::base);
				}
				if (call != calls.end()) {
					event.ref = call->ref;
					calls.erase(call);
					Gave(event.ref);
					out.push_back({ event, NamedBy::kCall });
					it = events.erase(it);
					continue;
				}
				if (a_now - event.at >= CALL_WAIT) {
					out.push_back({ event, NamedBy::kSearch });
					it = events.erase(it);
					continue;
				}
				++it;
			}
			while (!calls.empty() && a_now - calls.front().at >= CALL_KEEP) {
				calls.pop_front();
				++forgotten;
			}
			return out;
		}

		// The search: of the references near our player (a_near), the one a drop of a_count of a_base became, if any:
		// made at run time, in the world, within SEARCH_RADIUS, of that count (a_count 0: any), not one this game knows
		// (a_known: our drops pending, reported, swapped, the session's copies) nor one named before; the newest of them.
		[[nodiscard]] std::optional<std::uint32_t> Search(std::span<const Found> a_near, std::uint32_t a_base, std::uint32_t a_count,
			const std::unordered_set<std::uint32_t>& a_known) const
		{
			std::optional<std::uint32_t> best;
			for (const auto& found : a_near) {
				if (found.ref == 0 || found.base != a_base || !found.runtime || !found.inWorld || found.distance > SEARCH_RADIUS ||
					(a_count != 0 && found.count != a_count) || a_known.contains(found.ref) || recent.contains(found.ref)) {
					continue;
				}
				if (!best || found.ref > *best) {
					best = found.ref;
				}
			}
			return best;
		}

		// A reference named (by the search too): never handed to another event while it exists (ForgetGone).
		void Gave(std::uint32_t a_ref)
		{
			if (a_ref == 0 || recent.contains(a_ref)) {
				return;
			}
			if (recentOrder.size() >= MAX_RECENT) {
				recent.erase(recentOrder.front());
				recentOrder.pop_front();
			}
			recentOrder.push_back(a_ref);
			recent.insert(a_ref);
		}

		// A reference named and gone from the world since: the game gives its run-time ID to the next thing it makes, so a
		// call or a search that finds the ID again found a new item. a_exists(ref): whether this game still has it. Called
		// before the calls are taken in, on every tick, so an ID is seen free between its two lives.
		template <class Exists>
		void ForgetGone(Exists&& a_exists)
		{
			for (auto it = recentOrder.begin(); it != recentOrder.end();) {
				if (a_exists(*it)) {
					++it;
					continue;
				}
				recent.erase(*it);
				it = recentOrder.erase(it);
			}
		}

		[[nodiscard]] std::size_t   Waiting() const { return events.size(); }
		[[nodiscard]] std::size_t   Calls() const { return calls.size(); }
		[[nodiscard]] std::uint64_t Forgotten() const { return forgotten; }

		// A welcome or a load: drops from before are ordinary items. What was named stays named.
		void Clear()
		{
			events.clear();
			calls.clear();
		}

	private:
		struct Call
		{
			std::uint32_t     ref = 0;
			std::uint32_t     base = 0;
			std::uint32_t     count = 0;
			Clock::time_point at{};
		};

		std::deque<Event>                 events;
		std::deque<Call>                  calls;
		std::deque<std::uint32_t>         recentOrder;
		std::unordered_set<std::uint32_t> recent;
		std::uint64_t                     forgotten = 0;
	};
}
