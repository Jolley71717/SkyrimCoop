#pragma once

#include "FormIds.h"
#include "LootSaveRecord.h"
#include "Protocol.h"
#include "game/BodyThings.h"
#include "game/StashRows.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <map>
#include <optional>
#include <span>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Containers and loot as one class (docs/DESIGN.md, "Containers and loot"): which of a player's takes and puts the
// session shares, the ledger a game keeps of the session's numbered moves (what its world holds, kept in its co-save),
// the moves that wait for their holder, and the emptied marker. Kept free of the game so every rule is tested
// (tests/LootTests.cpp); src/game/LootSync.cpp reads the game and makes what these decide.
//
// The class is every holder a player loots, judged by what the engine keeps, never by a script's or a record's name, so
// a mod's chest is shared as the base game's are: every container (chests, barrels, sacks, urns, satchels, wardrobes,
// coffins, Dwemer and mod containers), and the body of every actor kind once it is dead (people, creatures, dragons,
// horses, a follower or a summon that died; an ash pile's or a dragon's remains are its actor's inventory). What stays
// each player's own:
// - a living actor's inventory (a follower's or a horse's pack, a stand-in), but for what a player picks from their
//   pockets or slips into them: that is shared, and made in the other games while that person lives;
// - a merchant's chest (any faction's vendor container), and anything moved while the barter menu is open or just shut;
// - a container that keeps a player's own things for a while (IsStash): where a jail puts what it takes from them (each
//   faction's crime data) and where a script puts all they carry (STASHES, from the scan; KeptBook, any other container a
//   script once did it with, a mod's too). Each game's holds its own
//   player's: shared, the first to get theirs back would take the others' out of every copy;
// - keys, books (notes, journals, skill books and spell tomes: each player reads their own), quest items, and an
//   instance with its own extras (tempered, enchanted or poisoned by a player, renamed, a soul gem a player filled): a
//   move carries the item's base form only, so another game would get a plain copy;
// - a runtime holder or item (FF: made by one game as it ran, a placed chest, a summoned body, a player's potion), but
//   for the body of a session spawn (an NPC a game made as it ran that NpcSync shares: its own, or its copy of a
//   friend's): moves at it name the spawner (protocol 43), and each game makes them in its own actor of that spawn.
// Weapons and armor that are plain base forms (all of Skyrim's loot, enchanted loot included: its enchantment is the
// form's own) are shared like gold, food, ingredients, ammo, potions, soul gems, scrolls and torches.
namespace LootRules
{
	using Clock = std::chrono::steady_clock;
	using LootEntry = Protocol::LootEntry;

	enum class ItemKind : std::uint8_t
	{
		kOther,  // not an inventory item (a form a container can't hold), or one this class doesn't know
		kWeapon,
		kArmor,
		kAmmo,
		kPotion,  // AlchemyItem: potions, poisons, food, drink
		kIngredient,
		kMisc,  // gold, gems, ore and ingots, pelts, clutter, lockpicks
		kBook,  // books, notes, journals, skill books, spell tomes, recipes
		kKey,
		kSoulGem,
		kScroll,
		kLight,  // torches
		kApparatus,
	};

	enum class HolderKind : std::uint8_t
	{
		kOther,      // neither a container nor an actor (a loose item, a door, a player)
		kContainer,  // TESObjectCONT
		kActor,      // any actor: a person, a creature, a dragon, a horse, a follower, a summon
	};

	// What a game knows of the holder of a move, read by LootSync.
	struct Holder
	{
		HolderKind kind = HolderKind::kOther;
		bool       dead = false;     // an actor that is dead here
		bool       raised = false;   // a body a spell has up: the engine calls it living, till it falls
		bool       vendor = false;   // some faction's merchant container
		bool       house = false;    // a container in a player's house, whosever, or one a player claims (Houses::Space)
		bool       storage = false;  // the player's own (owned by the player or the player's faction, or in a cell they own)
		bool       stash = false;    // keeps a player's own things for a while (IsStash)
		bool       runtime = false;  // a runtime reference (FF)
		bool       spawn = false;    // ... that is a session spawn's actor here (NpcSync: ours, or a copy of a friend's)
		bool       asSpawn = false;  // a player's own horse, which goes by a spawn's key though it is a plugin's (Horses::Named)
		bool       follower = false;  // a player's follower in the session, or one that died as one
	};

	// What a game knows of the item of a move.
	struct Item
	{
		ItemKind kind = ItemKind::kOther;
		bool     quest = false;     // a quest item (held in a quest alias as a quest object)
		bool     instance = false;  // the stack moved has its own extras (tempered, a player's enchantment or poison, a name, a filled soul)
		bool     runtime = false;   // a runtime form (FF: a player's own potion or enchanted item)
		bool     told = false;      // what makes it that one can be said (Protocol::ItemMarks), and another game can make the same
	};

	// Why a move is or isn't the session's (counted by name in `loot`).
	enum class Scope : std::uint8_t
	{
		kShared,
		kNotHolder,      // neither a container nor an actor
		kRuntimeHolder,  // a runtime reference
		kLiving,         // a living actor's inventory
		kFollower,       // a player's follower, their pockets and their body: what they carry is their owner's
		kVendor,         // a merchant's chest
		kStash,          // a container that keeps each player's own things for a while
		kBarter,         // the barter menu open, or shut less than BARTER_GRACE ago
		kNotItem,        // a form this class doesn't share
		kRuntimeItem,    // a runtime form
		kKey,
		kBook,
		kQuest,
		kInstance,
	};
	inline constexpr std::size_t SCOPE_COUNT = static_cast<std::size_t>(Scope::kInstance) + 1;

	[[nodiscard]] constexpr const char* ScopeName(Scope a_scope)
	{
		switch (a_scope) {
		case Scope::kShared:
			return "shared";
		case Scope::kNotHolder:
			return "notHolder";
		case Scope::kRuntimeHolder:
			return "runtimeHolder";
		case Scope::kLiving:
			return "living";
		case Scope::kFollower:
			return "follower";
		case Scope::kVendor:
			return "vendor";
		case Scope::kStash:
			return "stash";
		case Scope::kBarter:
			return "barter";
		case Scope::kNotItem:
			return "notItem";
		case Scope::kRuntimeItem:
			return "runtimeItem";
		case Scope::kKey:
			return "key";
		case Scope::kBook:
			return "book";
		case Scope::kQuest:
			return "quest";
		case Scope::kInstance:
			return "instance";
		}
		return "?";
	}

	// The containers a script put everything our player carried in, whichever script did it (a mod's too, which the scan
	// can't know): private from then on, in this world and its saves.
	class KeptBook
	{
	public:
		static constexpr std::size_t MAX_KEPT = 1024;

		// a_container: it is one (not a person, not a body); a_runtime: made as the game ran, each player's own anyway.
		// Whether it is new.
		bool Took(std::uint32_t a_ref, bool a_container, bool a_runtime)
		{
			return a_ref != 0 && a_container && !a_runtime && kept.size() < MAX_KEPT && kept.insert(a_ref).second;
		}

		[[nodiscard]] bool                           contains(std::uint32_t a_ref) const { return kept.contains(a_ref); }
		[[nodiscard]] const std::set<std::uint32_t>& All() const { return kept; }
		void                                         Clear() { kept.clear(); }

	private:
		std::set<std::uint32_t> kept;
	};

	// A container a script fills with what a person of the story carries, to be given back in each game by itself; or one a quest makes
	// its pieces in, out of every player's reach, which a script gives to the player of its own game. Shared, such a gift was said as a
	// take. No game made it, as that place is never loaded: the move waited there for good. Made, it would leave the script nothing to give.
	inline constexpr std::array<std::uint32_t, 2> SCRIPT_STASHES{
		0x000A6F8C,  // C03 15: Aela's gear, while she is a werewolf (BeastBloodRules.h)
		0x000C0BDA,  // the Thieves Guild's quests: the Nightingales' armour of TG08A among others
	};

	// Whether a container keeps a player's own things for a while: one of the scan's (STASHES) or of the list above, one a faction's crime data
	// names for what a jail takes (a_jails: the player's things and the stolen ones), or one that once took everything our
	// player carried (a_kept, KeptBook).
	[[nodiscard]] bool IsStash(std::uint32_t a_ref, const auto& a_jails, const auto& a_kept)
	{
		return a_ref != 0 && (std::ranges::find(STASHES, a_ref) != STASHES.end() || std::ranges::find(SCRIPT_STASHES, a_ref) != SCRIPT_STASHES.end() || a_jails.contains(a_ref) || a_kept.contains(a_ref));
	}

	// How long after the barter menu shuts a move still counts as a trade (its last items land as it closes).
	inline constexpr auto BARTER_GRACE = std::chrono::seconds(1);

	// The holder's part of the scope: whether moves at it are the session's at all (the emptied marker asks only this).
	[[nodiscard]] constexpr Scope HolderScope(const Holder& a_holder, bool a_barter, bool a_pocket = false)
	{
		if (a_holder.kind == HolderKind::kOther) {
			return Scope::kNotHolder;
		}
		if (a_holder.runtime && !a_holder.spawn) {
			return Scope::kRuntimeHolder;
		}
		if (a_holder.stash) {
			return Scope::kStash;
		}
		if (a_barter) {
			return Scope::kBarter;
		}
		if (a_holder.vendor) {
			return Scope::kVendor;
		}
		if (a_holder.kind == HolderKind::kActor && a_holder.follower) {
			return Scope::kFollower;
		}
		if (a_holder.kind == HolderKind::kActor && !a_holder.dead && !a_pocket) {
			return Scope::kLiving;
		}
		return Scope::kShared;
	}

	// The item's part.
	[[nodiscard]] constexpr Scope ItemScope(const Item& a_item)
	{
		if (a_item.kind == ItemKind::kOther) {
			return Scope::kNotItem;
		}
		if (a_item.runtime && !a_item.told) {
			return Scope::kRuntimeItem;
		}
		if (a_item.kind == ItemKind::kKey) {
			return Scope::kKey;
		}
		if (a_item.kind == ItemKind::kBook) {
			return Scope::kBook;
		}
		if (a_item.quest) {
			return Scope::kQuest;
		}
		if (a_item.instance && !a_item.told) {
			return Scope::kInstance;
		}
		return Scope::kShared;
	}

	// Whether our player's move of a_item at a_holder is the session's: the holder first (what it is decides for all its
	// items), then the item.
	[[nodiscard]] constexpr Scope Of(const Holder& a_holder, const Item& a_item, bool a_barter, bool a_pocket = false)
	{
		const auto holder = HolderScope(a_holder, a_barter, a_pocket);
		if (holder != Scope::kShared) {
			return holder;
		}
		// Pockets and a spawn's body, which no save holds, are no place for what is a player's alone: not said there (LootEntry::marks).
		auto item = a_item;
		item.told = item.told && !a_pocket && !a_holder.spawn && !a_holder.asSpawn;
		return ItemScope(item);
	}

	// ---- stolen goods -------------------------------------------------------------------------------------------------

	// How many of an item a holder holds stolen, by whom from (its stacks' ExtraOwnership, but our player's own).
	using Stolen = std::map<std::uint32_t, std::uint32_t>;

	// A part of a move: `count` of its items, stolen from stolenFrom (0: from nobody).
	struct Share
	{
		std::uint32_t stolenFrom = 0;
		std::uint32_t count = 0;
		bool operator==(const Share&) const = default;
	};

	// Whom the items of a move of our player's were stolen from. The engine's event of it (TESContainerChangedEvent) says
	// the item and how many alone, so it is read off the holder's own stacks: what it holds stolen more of after a put than
	// before, and less of after a take. a_before unknown (nullopt: the move was not made in the container menu): said as
	// stolen from nobody, since clean goods must never come out stolen. Never more than a_count in all; the rest was stolen
	// from nobody, and goes last.
	[[nodiscard]] inline std::vector<Share> SharesOf(const std::optional<Stolen>& a_before, const Stolen& a_after, std::uint32_t a_count, bool a_take)
	{
		std::vector<Share> out;
		if (!a_before) {
			if (a_count != 0) {
				out.push_back({ 0, a_count });
			}
			return out;
		}
		auto        left = a_count;
		const auto& before = *a_before;
		const auto& more = a_take ? before : a_after;
		const auto& less = a_take ? a_after : before;
		for (const auto& [from, n] : more) {
			const auto it = less.find(from);
			const auto other = it != less.end() ? it->second : 0u;
			const auto moved = (std::min)(n > other ? n - other : 0u, left);
			if (from != 0 && moved != 0) {
				out.push_back({ from, moved });
				left -= moved;
			}
		}
		if (left != 0) {
			out.push_back({ 0, left });
		}
		return out;
	}

	// What the holder our container menu shows held stolen as the menu opened, kept up with our player's moves there. Our
	// player alone moves things at it while it shows (LootSync's Make waits), so each move is told from the one before. The
	// reading is for that time alone: once the menu shut, others move things there (Clear), and a move a script makes there
	// is not known by it.
	class StolenBook
	{
	public:
		void Opened(std::uint32_t a_holder, std::map<std::uint32_t, Stolen> a_items)
		{
			holder = a_holder;
			items = std::move(a_items);
			seen.clear();
		}

		// A move of our player's at a_holder, which holds a_after of a_item stolen now. a_shown: made while the menu showed it.
		[[nodiscard]] std::vector<Share> Moved(std::uint32_t a_holder, std::uint32_t a_item, const Stolen& a_after, std::uint32_t a_count, bool a_take, bool a_shown = true)
		{
			if (!a_shown || holder == 0 || a_holder != holder) {
				return SharesOf(std::nullopt, a_after, a_count, a_take);
			}
			auto& known = items[a_item];
			auto  shares = SharesOf(known, a_after, a_count, a_take);
			// By what is told, not to a_after at once: a move of several stacks comes as a move each, and all of them are read
			// after the last was made.
			for (const auto& share : shares) {
				if (share.stolenFrom != 0) {
					known[share.stolenFrom] += a_take ? 0u - share.count : share.count;
				}
			}
			seen[a_item] = a_after;
			return shares;
		}

		// The moves made so far are all told: what is there now is where the next ones start.
		void Settle()
		{
			for (auto& [item, now] : seen) {
				items[item] = std::move(now);
			}
			seen.clear();
		}

		void Clear()
		{
			holder = 0;
			items.clear();
			seen.clear();
		}

	private:
		std::uint32_t                   holder = 0;
		std::map<std::uint32_t, Stolen> items;
		std::map<std::uint32_t, Stolen> seen;  // what those moved since the last Settle hold now
	};

	// A stack of an item in a holder, as a take looks for it.
	struct Stack
	{
		std::uint32_t stolenFrom = 0;
		std::uint32_t count = 0;
		bool          kept = false;  // an instance or a quest's: never taken for a plain one
	};
	struct Pick
	{
		std::size_t   stack = 0;
		std::uint32_t count = 0;
		bool operator==(const Pick&) const = default;
	};

	// Which stack the next of a take's a_left items, stolen from a_from, come out of, and how many of them: the first marked
	// so. nullopt: none is (or the take is of clean goods), and the rest is any plain one (NextPlain). Asked again after each,
	// since a stack taken whole is gone.
	[[nodiscard]] constexpr std::optional<Pick> NextStack(std::span<const Stack> a_stacks, std::uint32_t a_left, std::uint32_t a_from)
	{
		if (a_from == 0 || a_left == 0) {
			return std::nullopt;
		}
		for (std::size_t i = 0; i < a_stacks.size(); ++i) {
			if (a_stacks[i].stolenFrom == a_from && a_stacks[i].count != 0 && !a_stacks[i].kept) {
				return Pick{ i, (std::min)(a_left, a_stacks[i].count) };
			}
		}
		return std::nullopt;
	}

	// Which plain ones the next of a_left come out of: those in no list first (Pick::stack UNLISTED: the engine is given no list and
	// takes them itself), then a clean stack, then any that is not kept: a used staff or a used game-made enchanted weapon has a list
	// for its charge and is plain. nullopt: only kept ones are left, and nothing more is taken. Never the engine's own choice there:
	// with none unlisted it takes the first list it finds, which may be a tempered one of the same kind.
	inline constexpr std::size_t UNLISTED = static_cast<std::size_t>(-1);

	[[nodiscard]] constexpr std::optional<Pick> NextPlain(std::span<const Stack> a_stacks, std::int64_t a_unlisted, std::uint32_t a_left)
	{
		if (a_left == 0) {
			return std::nullopt;
		}
		if (a_unlisted > 0) {
			return Pick{ UNLISTED, static_cast<std::uint32_t>((std::min)(static_cast<std::int64_t>(a_left), a_unlisted)) };
		}
		std::optional<Pick> any;
		for (std::size_t i = 0; i < a_stacks.size(); ++i) {
			if (a_stacks[i].count == 0 || a_stacks[i].kept) {
				continue;
			}
			const Pick pick{ i, (std::min)(a_left, a_stacks[i].count) };
			if (a_stacks[i].stolenFrom == 0) {
				return pick;
			}
			if (!any) {
				any = pick;
			}
		}
		return any;
	}

	// Leaves a_ours of the plain ones out of what a take may come out of, by whom they were stolen from (0: nobody): only this game
	// has those (HouseRules::PutBook), so no move of the session's was ever of them.
	inline void Reserve(std::span<Stack> a_stacks, std::int64_t& a_unlisted, const std::map<std::uint32_t, std::int64_t>& a_ours)
	{
		for (auto [from, left] : a_ours) {
			for (auto& stack : a_stacks) {
				if (left > 0 && !stack.kept && stack.stolenFrom == from) {
					const auto n = static_cast<std::uint32_t>((std::min)(left, static_cast<std::int64_t>(stack.count)));
					stack.count -= n;
					left -= n;
				}
			}
			if (from == 0 && left > 0) {
				a_unlisted -= left;
			}
		}
	}

	// What a game does with a move of the session's (another player's, or its own from a catch-up), by its own facts: the
	// sender judged it shared in its game; this game judges again, so what an older build or another game's mods report
	// anyway stays out.
	enum class Verdict : std::uint8_t
	{
		kMake,  // make it here now
		kWait,  // the holder is not loaded here (or its inventory not made yet), or a body a spell has up: wait for it
		kFar,   // the holder's cell is not here: wait until the engine attaches it (Waiting::Came)
		kDead,  // the holder is an actor alive here: wait for its death (up to LIVING_WAIT)
		kSkip,  // not this game's to make (Judge's scope says why)
	};
	struct Judged
	{
		Verdict verdict = Verdict::kSkip;
		Scope   scope = Scope::kShared;
	};
	[[nodiscard]] constexpr Judged Judge(bool a_loaded, const Holder& a_holder, const Item& a_item, bool a_emptied, bool a_pocket = false)
	{
		if (a_holder.stash) {
			return { Verdict::kSkip, Scope::kStash };  // known by its form: not kept waiting for its place to load
		}
		if (!a_loaded) {
			return { Verdict::kWait, Scope::kShared };
		}
		auto holder = HolderScope(a_holder, false, a_pocket);
		if (holder == Scope::kLiving) {
			// A raised body falls sooner or later, a thrall after hours: its moves are never given up on.
			return { a_holder.raised ? Verdict::kWait : Verdict::kDead, holder };
		}
		if (holder != Scope::kShared) {
			return { Verdict::kSkip, holder };
		}
		if (a_emptied) {
			// Storage keeps what each player put there, and so does a chest of any player's house (a friend's own things may lie
			// in it): an emptied marker never takes from it (its moves are shared).
			return a_holder.storage || a_holder.house ? Judged{ Verdict::kSkip, Scope::kShared } : Judged{ Verdict::kMake, Scope::kShared };
		}
		const auto item = ItemScope(a_item);
		return { item == Scope::kShared ? Verdict::kMake : Verdict::kSkip, item };
	}

	// A move at a levelled NPC is of one life of it (LootEntry::life), and what lies or stands here is of a_here
	// (SharedRolls::LifeHere): its cell may have brought it back in one game and not in another. Of the same life, Judge says. One
	// of a life before is no word on the next one's things: never made here. One of a later life waits for that one: the body here
	// keeps what it has until its own cell comes back. a_asking: the session has not said yet whether it is the one the move is of
	// (Ledger::Asking), and lives are each session's own: nothing is left out until then (Waiting::ForgetLives).
	[[nodiscard]] constexpr std::optional<Verdict> OfAnotherLife(std::uint32_t a_move, std::uint32_t a_here, bool a_asking = false)
	{
		if (a_move == a_here || a_move == LootEntry::ANY_LIFE) {
			return std::nullopt;
		}
		return a_move < a_here && !a_asking ? Verdict::kSkip : Verdict::kWait;
	}

	// Whether what a holder holds here now says what it holds for the session (Ledger::CatchUp counts by it): not while its
	// place is not loaded, and not an actor alive here, whose death adds to what it carries. Moves at both wait. But what goes
	// out of a living person's pockets or into them (a_pocket) is made while they live, out of what they have now.
	[[nodiscard]] constexpr bool Countable(bool a_loaded, const Holder& a_holder, bool a_pocket = false)
	{
		const auto scope = HolderScope(a_holder, false, a_pocket);
		return a_loaded && scope != Scope::kLiving && scope != Scope::kFollower;
	}

	// ---- the ledger ---------------------------------------------------------------------------------------------------

	// What this game's world holds of the session's numbered moves: the log's id and the first number it does not hold
	// yet. Kept in the co-save, so a save loaded later asks for the moves from there. Its own moves still out (sent, no
	// echo or answer yet) are kept here too, each by the tag it was sent with: the server answers each move once, with a
	// numbered echo or a kLootAnswer, and carries the tag back as it was (the forms may come back as 0). A save keeps them as
	// well (StillOut): its world holds them, though its number does not say so yet.
	//
	// Our own moves this world lacks (made in a world a load has replaced) are not made in it: its chests and its player's
	// bags are both the save's, and to take from the one what the other does not have would lose it, to put it there would
	// double it. The other games made those moves, though, so they are told the opposite (TakeBack): what our player took is
	// in the chest again, what they put there is not. It is their sum that is told, and what was told is a move of ours like
	// any other: once it is in the log, the sum of ours from an older save's number is nothing, however often it is loaded.
	//
	// The world is replaced at a welcome and at a load (Begin): from that moment, not from when the ask goes out, every
	// move passed on is held until the catch-up of this world's newest ask is done. So a move heard on the loading screen,
	// before the ask can go out, never moves the ledger past moves this world lacks: the catch-up brings it with them. Each
	// ask has its own number, carried by its catch-up and its end: the answers to an older ask (asked for a world replaced
	// since) are void, and an older ask the server never answered (it owes a game one at most, the newest) leaves nothing
	// waiting for it.
	class Ledger
	{
	public:
		struct Mark
		{
			std::uint64_t logId = 0;  // 0: no log (a world that never was in a session)
			std::uint32_t next = 1;
			bool operator==(const Mark&) const = default;
		};

		// What a move heard from the session is to this game.
		enum class Heard : std::uint8_t
		{
			kMake,  // another player's: make it here
			kOwn,   // ours, made in this world as we made it: nothing to make (its number is the ledger's now)
			kHeld,  // heard while this world's catch-up is coming: not made now (the catch-up brings it, if this world lacks it)
			kHad,   // numbered before what this world holds already
			kUndone,  // ours, made in a world a load has replaced: not made here, and to be taken back in the others' (TakeBack)
			kVoid,  // the catch-up of an ask older than this world's newest (a load or a welcome since): not this world's
		};

		// Whose a move echoed or answered was.
		enum class Mine : std::uint8_t
		{
			kNone,    // no move of ours out by that tag (another player's, a stray, or one given up on)
			kNow,     // ours, made in this world
			kBefore,  // ours, made in a world a load has replaced since: this world never made it
		};

		// A move of a catch-up, as the session named it, and what it is to this world.
		struct Step
		{
			LootEntry move;
			Heard     what = Heard::kVoid;
		};

		[[nodiscard]] Mark Saved() const { return mark; }

		// A load (from its co-save; {0, 1} when it held none) or a new game: the world is that one now. A catch-up still
		// coming was asked for the world before: void. Our moves still out were made in the world before: this world
		// lacks them (kUndone), but for those that were out as this save was made (a_stillOut, SaveBook): it holds
		// them. a_known false: the save's ledger, or its record of those (OutAtSave), could not be used, so which of our moves
		// it holds is not known: none is undone, and a friend's emptied marker in the catch-up takes nothing.
		void Loaded(Mark a_mark, const std::vector<LootEntry>& a_stillOut = {}, Clock::time_point a_now = {}, bool a_known = true)
		{
			mark = a_mark.next == 0 ? Mark{ a_mark.logId, 1 } : a_mark;
			asking = false;
			askDue = false;
			known = a_known;
			undone.clear();
			coming.clear();
			std::erase_if(out, [](const OutMove& a_out) { return a_out.unsent; });  // nobody was told: nothing to undo
			for (auto& o : out) {
				o.before = true;
			}
			for (const auto& move : a_stillOut) {
				std::erase_if(out, [&](const OutMove& a_out) { return a_out.move.tag == move.tag; });
				Keep({ .move = move, .at = a_now });
			}
		}

		// Our moves this world holds and the session has not numbered for all it knows: for the save's page (SaveBook).
		[[nodiscard]] std::vector<LootEntry> StillOut() const
		{
			std::vector<LootEntry> moves;
			for (const auto& o : out) {
				if (!o.before) {
					moves.push_back(o.move);
				}
			}
			return moves;
		}

		// This world asks the session for the moves it lacks (a welcome, or a load in a session). From now until the
		// catch-up of this ask is done, moves passed on are held, whenever the ask itself can go out (AskDue: not from a
		// loading screen). Any older ask's catch-up is void from now.
		void Begin()
		{
			asking = true;
			askDue = true;
			if (++ask == 0) {
				ask = 1;
			}
		}

		// The ask to send now: once after each Begin, none otherwise. From the ledger as it is then: a move heard since
		// Begin was held, so the ledger never moved past one this world lacks.
		[[nodiscard]] std::optional<Protocol::LootAsk> AskDue()
		{
			if (!std::exchange(askDue, false)) {
				return std::nullopt;
			}
			return Protocol::LootAsk{ .ask = ask, .logId = mark.logId, .from = mark.next };
		}

		// A move the session passed on (kRemoteLoot): what to do with it. a_ask is the ask its batch answers as a catch-up
		// (0: a move passed on as it came). Our own, matched by its tag, is no longer out: made in this world, it is
		// kOwn; made in a world a load replaced since, this world lacks it (kUndone), in a live echo and in a catch-up alike.
		// One of ours in a catch-up that was not out is of a replaced world too; as a live echo it is one given up on, and of
		// this world. A move held is not matched: the catch-up brings it again, and matches it then. a_move is named as the
		// session named it (its spawner, if any): what is taken back goes out by that name.
		Heard Take(const LootEntry& a_move, std::uint32_t a_ask, std::uint32_t a_ourId)
		{
			if (a_ask != 0) {
				if (!asking || askDue || a_ask != ask) {
					return Heard::kVoid;
				}
			} else if (asking) {
				return Heard::kHeld;
			}
			const bool ours = a_ourId != 0 && a_move.playerId == a_ourId;
			const auto mine = ours ? Match(a_move.tag, nullptr) : Mine::kNone;
			if (a_move.number < mark.next) {
				return Heard::kHad;
			}
			mark.next = a_move.number + 1;
			if (!ours) {
				// What is left there may be a put of ours that the session never got: rather there twice than gone.
				return !known && a_ask != 0 && a_move.kind == LootEntry::kEmptied ? Heard::kHad : Heard::kMake;
			}
			if (mine == Mine::kNow || (mine == Mine::kNone && (a_ask == 0 || !known))) {
				return Heard::kOwn;
			}
			if (a_move.kind != LootEntry::kEmptied && a_move.holderId != 0 && a_move.itemId != 0) {
				auto& sum = undone[KeyOf(a_move)];
				sum.marks = a_move.marks;
				sum.of[a_move.stolenFrom] += a_move.Puts() ? std::int64_t{ a_move.count } : -std::int64_t{ a_move.count };
				sum.pocket = sum.pocket || a_move.Pocket();
				sum.house = a_move.house != 0 ? a_move.house : sum.house;
			}
			return Heard::kUndone;
		}

		// A whole catch-up, once its end is here (a_msg): each move in order, and what it is to this world. Nothing when it is
		// not the answer to this world's newest ask. Only now does the ledger move, so a save made before holds a world and a
		// number that belong together, and everything of ours that is undone is known before any move is made.
		//
		// A log that starts over (from a lower number than asked) is another session's than the save's: its numbers are not
		// the ones this world counted.
		//
		// What a friend took out of a holder where we had put some of it takes what we put first: the save has that in our
		// bags again and they keep it (both have it, as with a dropped item taken after the save). That much of their take
		// is not made here (its count goes down, to 0 at the least) and not taken back in the others' copies, so all the
		// copies come out alike, and nothing another player put there since is touched.
		//
		// Of a take of ours undone, only what their copies had to give went out of them, and only that is told back: when both
		// took the last of a thing before either heard the other, there is nothing to give back. a_have(move) is how many of
		// the move's item its holder holds here now (nullopt: not known, not Countable; then the whole take is
		// told, and a friend's is made as they made it). Their copies hold that, plus the sum of ours undone up to there.
		//
		// Our moves still out that the log does not have never got there (none is sent while asking): they go again (Due), unless
		// the log is another session's, which is not told of them.
		//
		// An a_have that throws is as one that does not know (uncounted): the numbers move on here, so no move may be lost by it.
		template <class Have>
		[[nodiscard]] std::optional<std::vector<Step>> CatchUp(const std::vector<LootEntry>& a_moves, const Protocol::LootCaughtUp& a_msg, std::uint32_t a_ourId, Have a_have)
		{
			if (!Awaits(a_msg.ask)) {
				return std::nullopt;
			}
			const auto count = [&](const LootEntry& a_move) -> std::optional<std::int64_t> {
				try {
					return a_have(a_move);
				} catch (...) {
					++uncounted;
					return std::nullopt;
				}
			};
			const bool same = mark.logId == a_msg.logId;
			if (!same) {
				undone.clear();  // of a session that is over
			}
			mark.next = (std::min)(mark.next, a_msg.from);
			// Our moves out were made here already, and come at their own place in the log, or after it. One sent to another
			// session comes in this log nowhere: what it did is in what a holder has from the start.
			std::map<Key, std::int64_t> ahead;
			for (const auto& o : out) {
				if (!o.before && (same || o.unsent) && o.move.itemId != 0) {
					auto named = o.move;
					if (named.life == LootEntry::ANY_LIFE) {  // read from a save, which has none: the log says whose body it was
						const auto it = std::ranges::find_if(a_moves, [&](const LootEntry& a_move) { return a_ourId != 0 && a_move.playerId == a_ourId && a_move.tag == named.tag; });
						named.life = it != a_moves.end() ? it->life : named.life;
					}
					ahead[KeyOf(named)] += o.move.Puts() ? -std::int64_t{ o.move.count } : std::int64_t{ o.move.count };
				}
			}
			std::map<Key, std::optional<std::int64_t>> held;
			std::set<Key>                              pocketed;  // counted for moves through pockets alone
			std::vector<Step>                          steps;
			steps.reserve(a_moves.size());
			coming.clear();
			for (const auto& move : a_moves) {
				Step step{ move, Take(move, a_msg.ask, a_ourId) };
				if (move.kind != LootEntry::kEmptied && move.holderId != 0 && move.itemId != 0) {
					const auto key = KeyOf(move);
					auto       have = held.find(key);
					if (have == held.end()) {
						std::optional<std::int64_t> now = count(move);
						if (const auto it = ahead.find(key); now && it != ahead.end()) {
							*now += it->second;
						}
						have = held.emplace(key, now).first;
						if (move.Pocket()) {
							pocketed.insert(key);
						}
					} else if (!move.Pocket() && pocketed.erase(key) != 0 && !count(move)) {
						have->second.reset();  // they died since, and are alive here: what the death adds is not in the count
					}
					Follow(step, have->second);
				}
				if (step.what == Heard::kOwn && move.Puts()) {
					coming.push_back(move);
				}
				steps.push_back(step);
			}
			std::erase_if(out, [&](const OutMove& a_out) { return a_out.before || (!same && !a_out.unsent); });
			for (auto& o : out) {
				o.unsent = true;
				o.lost = false;
				o.notBefore = {};
			}
			CaughtUp(a_msg);
			return steps;
		}

		// The end of a catch-up. True when it ends this world's newest ask (the ledger is the log's from now); an older
		// ask's, or one nobody asked for, is false and changes nothing.
		bool CaughtUp(const Protocol::LootCaughtUp& a_msg)
		{
			if (!Awaits(a_msg.ask)) {
				return false;
			}
			asking = false;
			mark.logId = a_msg.logId;
			mark.next = a_msg.next;
			return true;
		}

		[[nodiscard]] bool Asking() const { return asking; }
		std::uint32_t      uncounted = 0;  // how often a holder could not be looked at in a catch-up
		// Whether a_ask is the ask this world waits on: a part of its catch-up is kept for CatchUp.
		[[nodiscard]] bool Awaits(std::uint32_t a_ask) const { return asking && !askDue && a_ask == ask; }

		// How much more of an item our moves undone, and not told yet, had taken from a holder than put there: it holds that
		// again here, which a friend who emptied it did not know. Of plain ones, as an emptied marker is of those alone.
		[[nodiscard]] std::uint32_t TakesUndone(std::uint32_t a_holder, std::uint32_t a_spawner, std::uint32_t a_item, std::uint32_t a_life = 0) const
		{
			const auto it = undone.find({ a_spawner, a_holder, a_item, Life(a_life), 0 });
			return it != undone.end() && it->second.Count() < 0 ? Most(-it->second.Count()) : 0;
		}
		// ... of any item.
		[[nodiscard]] bool AnyTakesUndone(std::uint32_t a_holder, std::uint32_t a_spawner, std::uint32_t a_life = 0) const
		{
			return std::ranges::any_of(undone, [&](const auto& a_one) {
				return std::get<0>(a_one.first) == a_spawner && std::get<1>(a_one.first) == a_holder && std::get<3>(a_one.first) == Life(a_life) && std::get<4>(a_one.first) == 0 && a_one.second.Count() < 0;
			});
		}

		// What to tell the session of our moves undone, once each: the opposite of their sum at each holder, by item and
		// by whom it was stolen from, what goes back there before what comes out of there (none
		// while a catch-up is coming, which may bring more of them). Made here already: the save is from before them.
		[[nodiscard]] std::vector<LootEntry> TakeBack()
		{
			std::vector<LootEntry> moves;
			if (asking) {
				return moves;
			}
			for (const auto& [key, sum] : undone) {
				for (const bool puts : { true, false }) {
					const auto kind = puts ? (sum.pocket ? LootEntry::kPlant : LootEntry::kPut) : (sum.pocket ? LootEntry::kPick : LootEntry::kTake);
					for (const auto& [from, n] : sum.of) {
						for (auto left = puts ? -n : n; left > 0; left -= Protocol::MAX_LOOT_COUNT) {
							moves.push_back({ .holderId = std::get<1>(key), .itemId = std::get<2>(key), .count = Most(left), .spawner = std::get<0>(key), .stolenFrom = from, .house = sum.house, .undo = true, .kind = kind, .life = std::get<3>(key), .marks = sum.marks });
						}
					}
				}
			}
			undone.clear();
			return moves;
		}

		// Our move goes out: tagged, and out until its echo or answer. The move as it is sent (with its tag). a_unsent: it is
		// tagged for a save and goes out later (Due).
		// a_first: it goes before every other that waits (what a load has undone, before what was done since: TakeBack).
		LootEntry Sent(LootEntry a_move, Clock::time_point a_now, bool a_unsent = false, bool a_first = false)
		{
			a_move.tag = nextTag++;
			if (nextTag == 0) {
				nextTag = 1;
			}
			Keep({ .move = a_move, .at = a_now, .unsent = a_unsent });
			if (a_first) {
				std::rotate(out.rbegin(), out.rbegin() + 1, out.rend());
			}
			return a_move;
		}

		// The first tag Sent gives (a random one per run of the game, so a catch-up that holds an earlier run's moves of
		// ours never meets a tag still out in this one).
		void FirstTag(std::uint32_t a_tag) { nextTag = a_tag != 0 ? a_tag : 1; }

		// Our moves that wait to be sent, in the order made: tagged for a save, answered busy AGAIN_AFTER ago or longer, or
		// found missing by a catch-up. They go by the tag they have, which a save may hold. None while a catch-up is coming: what
		// it shows undone is told first, or a friend's copy would lack what we take now and be given it after. One that must
		// wait holds back the ones after it.
		[[nodiscard]] std::vector<LootEntry> Due(Clock::time_point a_now)
		{
			std::vector<LootEntry> moves;
			if (asking) {
				return moves;
			}
			for (auto& o : out) {
				if (o.unsent && !o.before) {
					if (o.notBefore > a_now) {
						break;
					}
					o.unsent = false;
					o.at = a_now;
					moves.push_back(o.move);
				}
			}
			return moves;
		}

		// Our move answered (kLootAnswer). Whose it was (kNone: a stray, or one given up on), and a_sent the move as we sent
		// it (its forms ours, whatever the answer's came back as). It is no longer out, but for one of this world's answered
		// busy: that goes again (Due).
		Mine Answered(const LootEntry& a_move, LootEntry& a_sent, Clock::time_point a_now = {})
		{
			if (a_move.answer == LootEntry::kBusy && a_move.tag != 0) {
				const auto it = std::ranges::find_if(out, [&](const OutMove& a_out) { return a_out.move.tag == a_move.tag && !a_out.before; });
				if (it != out.end()) {
					it->unsent = true;
					it->lost = false;
					it->notBefore = a_now + AGAIN_AFTER;
					a_sent = it->move;
					return Mine::kNow;
				}
			}
			return Match(a_move.tag, &a_sent);
		}

		// Moves out longer than OUT_LOST are given up on (a connection that dropped them): counted as lost, and out no more.
		// They are still known by their tag until the next catch-up is done: it says whether the session had them.
		void Expire(Clock::time_point a_now)
		{
			for (auto& o : out) {
				if (!o.lost && !o.unsent && a_now - o.at > OUT_LOST) {
					o.lost = true;
					++lost;
				}
			}
		}

		// A move of ours in a catch-up is reached, as its steps are made one after the other. Until then a put of ours counts as
		// on its way (PutsOut): a friend's emptied marker before it in the log was said without it.
		void Reached(const LootEntry& a_move)
		{
			std::erase_if(coming, [&](const LootEntry& a_put) { return a_put.number == a_move.number; });
		}

		// How many plain ones of a_item our player put into a_holder in this world that the session has not numbered yet, or that the
		// catch-up being made has further on.
		[[nodiscard]] std::uint32_t PutsOut(std::uint32_t a_holder, std::uint32_t a_item) const
		{
			std::int64_t n = 0;
			for (const auto& o : out) {
				if (!o.before && !o.lost && o.move.Puts() && o.move.holderId == a_holder && o.move.itemId == a_item && o.move.marks.Plain()) {
					n += o.move.count;
				}
			}
			for (const auto& put : coming) {
				n += put.holderId == a_holder && put.itemId == a_item && put.marks.Plain() ? std::int64_t{ put.count } : 0;
			}
			return Most(n);
		}

		[[nodiscard]] std::size_t   Out() const { return static_cast<std::size_t>(std::ranges::count(out, false, &OutMove::lost)); }
		[[nodiscard]] std::size_t   Unsent() const { return static_cast<std::size_t>(std::ranges::count(out, true, &OutMove::unsent)); }
		[[nodiscard]] std::uint64_t Lost() const { return lost; }

		// A session's end, or a welcome before its Begin: no catch-up is coming. The mark stays (the world's), and so do
		// our moves out: a rejoin's catch-up holds those that got there, and the others go again, if it is the same session.
		// What is undone and not told yet waits for it too (CatchUp).
		void Disconnected()
		{
			asking = false;
			askDue = false;
			for (auto& o : out) {
				o.unsent = false;
			}
		}

		static constexpr std::size_t MAX_OUT = 4096;
		static_assert(MAX_OUT == LootSaveRecord::MAX_MOVES);
		static constexpr auto        OUT_LOST = std::chrono::seconds(60);
		static constexpr auto        AGAIN_AFTER = std::chrono::seconds(1);

	private:
		struct OutMove
		{
			LootEntry         move;
			Clock::time_point at;
			bool              before = false;  // made in a world a load has replaced since
			bool              lost = false;    // out longer than OUT_LOST
			bool              unsent = false;  // to be sent yet, or again (Due) ...
			Clock::time_point notBefore{};     // ... from then
		};

		// The sum of our moves undone at a holder, of an item: what we put there less what we took, by whom it was stolen from
		// (0: nobody), so each goes back as what it was. How many a holder has is counted over all of them.
		struct Sum
		{
			std::map<std::uint32_t, std::int64_t> of;
			bool                                  pocket = false;  // a living person's pockets
			std::uint32_t                         house = 0;       // the one whose chest the holder is
			Protocol::ItemMarks                   marks;           // what makes the item that one

			[[nodiscard]] std::int64_t Count() const
			{
				std::int64_t n = 0;
				for (const auto& [from, one] : of) {
					n += one;
				}
				return n;
			}
			// a_n fewer of what we put (Count is a_n or more): those stolen from a_from first, as the one who took them said.
			void LessPut(std::int64_t a_n, std::uint32_t a_from)
			{
				const auto less = [&](std::int64_t& a_one) {
					const auto n = (std::min)(a_n, (std::max<std::int64_t>)(a_one, 0));
					a_one -= n;
					a_n -= n;
				};
				if (const auto it = of.find(a_from); it != of.end()) {
					less(it->second);
				}
				for (auto& [from, one] : of) {
					less(one);
				}
			}
			// a_n fewer of what we took: stolen ones first, so that none comes back marked that may not have been there.
			void LessTaken(std::int64_t a_n)
			{
				for (auto it = of.rbegin(); it != of.rend(); ++it) {
					const auto n = (std::min)(a_n, (std::max<std::int64_t>)(-it->second, 0));
					it->second += n;
					a_n -= n;
				}
			}
		};
		using Key = std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint64_t>;  // spawner, holder, item, the holder's life, the item's marks

		static std::uint32_t Life(std::uint32_t a_life) { return a_life == LootEntry::ANY_LIFE ? 0 : a_life; }
		static Key KeyOf(const LootEntry& a_move) { return { a_move.spawner, a_move.holderId, a_move.itemId, Life(a_move.life), Protocol::MarkKey(a_move.marks) }; }

		static std::uint32_t Most(std::int64_t a_count) { return static_cast<std::uint32_t>((std::min<std::int64_t>)(a_count, Protocol::MAX_LOOT_COUNT)); }

		// A move of a catch-up, followed at a holder that holds a_have of its item in this world at that place in the log
		// (CatchUp). Changes how many of a friend's take are made here, and how many of ours are to be taken back.
		void Follow(Step& a_step, std::optional<std::int64_t>& a_have)
		{
			auto&      move = a_step.move;
			const auto it = undone.find(KeyOf(move));
			auto*      sum = it != undone.end() ? &it->second : nullptr;
			if (a_step.what == Heard::kUndone) {
				if (!move.Puts() && a_have) {
					// Take has it in the sum whole: their copies held the sum before it more than ours.
					const auto theirs = (std::max<std::int64_t>)(0, *a_have + sum->Count() + move.count);
					sum->of[move.stolenFrom] += move.count - (std::min<std::int64_t>)(move.count, theirs);
				}
				return;
			}
			if (a_step.what == Heard::kMake && !move.Puts() && sum && sum->Count() > 0) {
				const auto ours = (std::min<std::int64_t>)(sum->Count(), move.count);
				sum->LessPut(ours, move.stolenFrom);
				move.count -= static_cast<std::uint32_t>(ours);
			}
			if (a_step.what == Heard::kMake && !move.Puts() && a_have) {
				move.count = Most((std::min<std::int64_t>)(move.count, *a_have));  // the rest was not here for them: not out of what we put in since
			}
			if (a_have && (a_step.what == Heard::kMake || a_step.what == Heard::kOwn)) {
				*a_have = (std::max<std::int64_t>)(0, *a_have + (move.Puts() ? std::int64_t{ move.count } : -std::int64_t{ move.count }));
				if (sum && sum->Count() < -*a_have) {
					sum->LessTaken(-*a_have - sum->Count());  // the rolls differ: never more back than there is here
				}
			}
		}

		void Keep(const OutMove& a_out)
		{
			if (out.size() >= MAX_OUT) {
				lost += out.front().lost ? 0 : 1;
				out.pop_front();
			}
			out.push_back(a_out);
		}

		Mine Match(std::uint32_t a_tag, LootEntry* a_sent)
		{
			if (a_tag == 0) {
				return Mine::kNone;
			}
			const auto it = std::ranges::find_if(out, [&](const OutMove& a_out) { return a_out.move.tag == a_tag; });
			if (it == out.end()) {
				return Mine::kNone;
			}
			const auto mine = it->before ? Mine::kBefore : Mine::kNow;
			if (a_sent) {
				*a_sent = it->move;
			}
			out.erase(it);
			return mine;
		}

		std::map<Key, Sum>  undone;
		Mark                mark;
		std::deque<OutMove> out;
		std::vector<LootEntry> coming;       // our puts of the catch-up being made that are not reached yet
		std::uint32_t       ask = 0;         // this world's newest ask (0: none yet)
		bool                asking = false;  // ... its catch-up not done: moves passed on are held
		bool                askDue = false;  // ... and not sent yet
		bool                known = true;    // which of our moves this world holds is known
		std::uint32_t       nextTag = 1;
		std::uint64_t       lost = 0;
	};

	// Which of our moves were still on their way as each save of this run of the game was made: the save's world holds
	// them, and its ledger's number does not say so. Kept in memory by the save's name. The save's own record says it
	// too (LootSaveRecord); this is for one whose record can't be used (JudgeOut).
	class SaveBook
	{
	public:
		static constexpr std::size_t MAX_SAVES = 256;

		// A save written: in place of an older one of that name.
		void Note(std::string_view a_name, const Ledger::Mark& a_mark, std::vector<LootEntry> a_stillOut)
		{
			auto name = NameOf(a_name);
			std::erase_if(saves, [&](const Page& a_page) { return a_page.name == name; });
			if (name.empty()) {
				return;
			}
			if (saves.size() >= MAX_SAVES) {
				saves.pop_front();
			}
			saves.push_back({ std::move(name), a_mark, std::move(a_stillOut) });
		}

		// The moves on their way as the save of that name, with that ledger, was made; nullopt: not a save of this run (or
		// another file has its name now).
		[[nodiscard]] std::optional<std::vector<LootEntry>> Of(std::string_view a_name, const Ledger::Mark& a_mark) const
		{
			const auto name = NameOf(a_name);
			const auto it = std::ranges::find(saves, name, &Page::name);
			if (name.empty() || it == saves.end() || it->mark != a_mark) {
				return std::nullopt;
			}
			return it->stillOut;
		}

		[[nodiscard]] std::size_t Size() const { return saves.size(); }

	private:
		struct Page
		{
			std::string            name;
			Ledger::Mark           mark;
			std::vector<LootEntry> stillOut;
		};

		// The game says it with and without its folder and .ess, in either case.
		static std::string NameOf(std::string_view a_name)
		{
			while (!a_name.empty() && a_name.back() == '\0') {
				a_name.remove_suffix(1);
			}
			if (const auto at = a_name.find_last_of("\\/"); at != std::string_view::npos) {
				a_name.remove_prefix(at + 1);
			}
			std::string name(a_name);
			for (auto& c : name) {
				c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
			}
			if (name.ends_with(".ess")) {
				name.resize(name.size() - 4);
			}
			return name;
		}

		std::deque<Page> saves;
	};

	// Our moves on their way as the save now loaded was made, for Ledger::Loaded.
	struct OutAtSave
	{
		enum class From : std::uint8_t
		{
			kRecord,    // the save's own record says it
			kPage,      // this run of the game made the save, and remembers
			kNowhere,   // a save of a build without the record, made in another run: taken as if there were none
			kAnothers,  // another player's save: none of our moves was on its way in it
			kIgnored,   // the save has a record that can't be used: which of our moves it holds is not known
		};
		From                   from = From::kNowhere;
		std::vector<LootEntry> moves;

		// Ledger::Loaded's a_known: with a record that can't be used nothing of ours is undone, so nothing is lost by it.
		[[nodiscard]] bool Known() const { return from != From::kIgnored; }
	};
	// a_there: the save has a record, a_record what was read of it (nullopt: it can't be read); a_page: SaveBook's.
	// a_identity: our game's (Protocol::Hello). In a friend's copy of the save, or in ours of a friend's, the moves are not ours.
	[[nodiscard]] inline OutAtSave JudgeOut(bool a_there, const std::optional<LootSaveRecord::Record>& a_record, const Ledger::Mark& a_mark, const std::optional<std::vector<LootEntry>>& a_page, std::uint64_t a_identity)
	{
		using From = OutAtSave::From;
		const bool here = a_there && a_record && a_record->logId == a_mark.logId && a_record->next == a_mark.next;
		if (a_there && a_record && a_record->owner != 0 && a_identity != 0 && a_record->owner != LootSaveRecord::Owner(a_identity, a_record->logId)) {
			return { here ? From::kAnothers : From::kIgnored, {} };  // what this run remembers by its name and number is of another save
		}
		if (here && a_record->owner != 0 && a_identity != 0) {
			return { From::kRecord, a_record->moves };
		}
		if (a_page) {
			return { From::kPage, *a_page };
		}
		return { a_there ? From::kIgnored : From::kNowhere, {} };
	}

	// ---- the houses of moves that wait, in a save ----------------------------------------------------------------------

	// A friend's take at a chest of our own house was judged by the session as they made it, and says the house for that. The
	// waiting moves' own record leaves it out, so without this one the take would be judged anew after a load, by a rule our
	// player may have changed since, and left out: the friend and the chest would both have the thing.
	struct MoveHouse
	{
		std::uint32_t number = 0;
		std::uint32_t house = 0;

		bool operator==(const MoveHouse&) const = default;
	};

	[[nodiscard]] inline std::vector<MoveHouse> HousesOf(const std::vector<LootEntry>& a_moves)
	{
		std::vector<MoveHouse> houses;
		for (const auto& move : a_moves) {
			if (move.house != 0) {
				houses.push_back({ move.number, move.house });
			}
		}
		return houses;
	}

	inline void NameHouses(std::vector<LootEntry>& a_moves, const std::vector<MoveHouse>& a_houses)
	{
		std::unordered_map<std::uint32_t, std::uint32_t> of;
		for (const auto& [number, house] : a_houses) {
			of.emplace(number, house);
		}
		for (auto& move : a_moves) {
			if (const auto it = of.find(move.number); it != of.end()) {
				move.house = it->second;
			}
		}
	}

	// ---- moves that wait ----------------------------------------------------------------------------------------------

	// What becomes of a move whose holder no form here has. The engine keeps a reference in memory only while its cell is: all but the
	// persistent ones are freed as the cell is unloaded (+2C5890 through +2CF840 and +64DAB0), and of the base game's containers 93 in
	// 100 are of that kind. So "not there" says nothing of a holder a plugin of this load order numbers (a_plugin): its moves wait
	// until its cell comes in. Never to be made: at one made as a game ran (its id is this run's), one of a plugin that is not here,
	// and one whose things are never shared (a_ownThings: a stash, a trader's chest).
	[[nodiscard]] constexpr Verdict Absent(bool a_runtime, bool a_plugin, bool a_ownThings)
	{
		return a_runtime || !a_plugin || a_ownThings ? Verdict::kSkip : Verdict::kFar;
	}

	// The session's moves this game can't make yet: their holder is not loaded here (or a body still alive here). Each
	// holder's in the order heard: a put that waits holds back the takes after it, or a take would find nothing and the
	// put would leave more than the session has. A move for a living body is given up on after LIVING_WAIT (the session
	// said it died; this game never saw it: another game's own fight).
	//
	// A holder whose cell is not here (kFar) is not tried again and again: its moves lie by until the engine says its reference
	// is attached (Came), and a few are looked at each second for a word that did not come (Sweep). One that is in no plugin
	// here, or deleted there, never comes: LeaveOut. There is room for all a session's log can hold; past it the oldest is
	// handed back (Add), for the player to be told.
	class Waiting
	{
	public:
		static constexpr std::size_t MAX_WAITING = Protocol::MAX_LOOT_LOG;
		static constexpr auto        LIVING_WAIT = std::chrono::minutes(10);
		// A holder that came is tried each time for this long, though its cell does not read attached yet.
		static constexpr auto NEAR_FOR = std::chrono::seconds(10);

		// Whose copy a move waits for: a friend's spawn (its id, its spawner) and the very reference, as another spawn's copy may
		// have the id of this one next. None: a holder that keeps its id. saved: that holder stays in a save (StaysInSave).
		struct For
		{
			std::pair<std::uint32_t, std::uint32_t> spawn{};
			std::uint32_t                           handle = 0;
			bool                                    saved = true;
		};

		// Whether a holder made as the game ran is in our save: a copy we placed of a friend's NPC (a_placed) is taken out before it,
		// and so is one kept as ours when its maker let it go (a_kept). Our own is in it, one that shows a friend's (a twin) too.
		[[nodiscard]] static constexpr bool StaysInSave(bool a_placed, bool a_kept) { return !a_placed && !a_kept; }

		// The move there was no more room for, if any: the oldest of all.
		std::optional<LootEntry> Add(const LootEntry& a_move, Clock::time_point a_now) { return Add(a_move, a_now, For{}); }  // no default argument: g++ takes none of a struct of this class with defaults of its own
		std::optional<LootEntry> Add(const LootEntry& a_move, Clock::time_point, const For& a_for)
		{
			std::optional<LootEntry> lost;
			if (size >= MAX_WAITING) {
				const auto oldest = std::ranges::min_element(holders, {}, [](const auto& a_one) { return a_one.second.moves.front().order; });
				lost = oldest->second.moves.front().move;
				oldest->second.moves.pop_front();
				--size;
				++dropped;
				Tidy(oldest);
			}
			const auto [it, first] = holders.try_emplace(a_move.holderId);
			it->second.moves.push_back({ a_move, ++orders, {}, a_for });
			++size;
			if (first) {
				hot.insert(a_move.holderId);
			}
			return lost;
		}

		// Whether a move for a_holder waits already: a new one for it waits behind it.
		[[nodiscard]] bool Has(std::uint32_t a_holder) const { return holders.contains(a_holder); }

		// Tries each, a holder's in order: a_try(move) says what became of it. A holder whose move still waits has its later moves
		// left to wait too, untried this time, and one that is far is not tried until it came.
		template <class Try>
		void Retry(Clock::time_point a_now, Try a_try)
		{
			Retry(a_now, a_try, [](std::uint32_t) { return 0u; });
		}

		// a_handleOf(id): the handle of the reference that has it now (0: none). A move for a copy whose id is another
		// reference's is dropped: its spawn's next copy is given it again (SpawnBook).
		template <class Try, class HandleOf>
		void Retry(Clock::time_point a_now, Try a_try, HandleOf a_handleOf)
		{
			for (const auto id : std::vector<std::uint32_t>(hot.begin(), hot.end())) {
				const auto it = holders.find(id);
				if (it == holders.end()) {
					continue;
				}
				auto& [moves, triedTill] = it->second;
				if (std::ranges::any_of(moves, [](const Held& a_held) { return a_held.whose.handle != 0; })) {
					if (const std::uint32_t now = a_handleOf(id); now != 0) {
						const auto gone = std::erase_if(moves, [&](const Held& a_held) { return a_held.whose.handle != 0 && a_held.whose.handle != now; });
						othersId += gone;
						size -= gone;
					}
				}
				while (!moves.empty() && Done(moves.front(), a_try(moves.front().move), id, triedTill, a_now)) {
					moves.pop_front();
					--size;
				}
				Tidy(it);
			}
		}

		// The engine attached a_holder's reference: tried from the next Retry on.
		void Came(std::uint32_t a_holder, Clock::time_point a_now)
		{
			if (const auto it = holders.find(a_holder); it != holders.end()) {
				it->second.triedTill = a_now + NEAR_FOR;
				hot.insert(a_holder);
			}
		}

		// The next a_count holders, round them all: one that a_loaded(id) says is here came without a word of it.
		template <class Loaded>
		void Sweep(std::size_t a_count, Clock::time_point a_now, Loaded a_loaded)
		{
			for (auto left = (std::min)(a_count, holders.size()); left != 0; --left) {
				auto it = holders.upper_bound(swept);
				if (it == holders.end()) {
					it = holders.begin();
				}
				swept = it->first;
				if (!hot.contains(swept) && a_loaded(swept)) {
					Came(swept, a_now);
				}
			}
		}

		// The holders that are far.
		[[nodiscard]] std::vector<std::uint32_t> Far() const
		{
			std::vector<std::uint32_t> away;
			for (const auto& [id, holder] : holders) {
				if (!hot.contains(id)) {
					away.push_back(id);
				}
			}
			return away;
		}
		[[nodiscard]] std::size_t FarCount() const { return holders.size() - hot.size(); }

		// A holder that never comes: its moves, out of the list.
		std::vector<LootEntry> LeaveOut(std::uint32_t a_holder)
		{
			std::vector<LootEntry> out;
			if (const auto it = holders.find(a_holder); it != holders.end()) {
				for (const auto& held : it->second.moves) {
					out.push_back(held.move);
				}
				size -= out.size();
				it->second.moves.clear();
				Tidy(it);
			}
			return out;
		}

		// The moves for a friend's spawn whose copy is another now, which is given them all (SpawnBook). By the spawn, never by the
		// old copy's id: that may be another spawn's copy already.
		void Forget(const std::pair<std::uint32_t, std::uint32_t>& a_spawn)
		{
			for (auto it = holders.begin(); it != holders.end();) {
				size -= std::erase_if(it->second.moves, [&](const Held& a_held) { return a_held.whose.handle != 0 && a_held.whose.spawn == a_spawn; });
				Tidy(it++);
			}
		}

		// Another session's lives begin anew: which one of its holder a move is of is not known there.
		void ForgetLives()
		{
			for (auto& [id, holder] : holders) {
				for (auto& held : holder.moves) {
					held.move.life = LootEntry::ANY_LIFE;
				}
			}
		}

		// Each move that waits, a holder's in order (for the co-save): not those whose holder is taken out before the save, whose id is
		// anybody's in the world loaded. One in the save (a twin) needs its own there: the ledger is past them, and nobody gives them again.
		template <class Fn>
		void ForEach(Fn a_fn) const
		{
			for (const auto& [id, holder] : holders) {
				for (const auto& h : holder.moves) {
					if (h.whose.saved) {
						a_fn(h.move);
					}
				}
			}
		}

		[[nodiscard]] std::size_t   Size() const { return size; }
		[[nodiscard]] std::uint64_t Dropped() const { return dropped; }
		[[nodiscard]] std::uint64_t Expired() const { return expired; }
		[[nodiscard]] std::uint64_t OthersId() const { return othersId; }  // dropped, their holder's id another reference's by then
		void                        Clear()
		{
			holders.clear();
			hot.clear();
			size = 0;
		}

	private:
		struct Held
		{
			LootEntry                        move;
			std::uint64_t                    order = 0;  // as heard, over all holders
			std::optional<Clock::time_point> livingSince;  // waiting for a death since
			For                              whose;
		};
		struct Holder
		{
			std::deque<Held>  moves;
			Clock::time_point triedTill{};  // it came: tried until then though it reads far
		};
		using Holders = std::map<std::uint32_t, Holder>;

		// Whether a move is out of the list with what became of it.
		bool Done(Held& a_held, Verdict a_verdict, std::uint32_t a_holder, Clock::time_point a_near, Clock::time_point a_now)
		{
			switch (a_verdict) {
			case Verdict::kMake:
			case Verdict::kSkip:
				return true;
			case Verdict::kDead:
				if (!a_held.livingSince) {
					a_held.livingSince = a_now;
				}
				if (a_now - *a_held.livingSince > LIVING_WAIT) {
					++expired;
					return true;
				}
				return false;
			case Verdict::kFar:
				if (a_now >= a_near) {
					hot.erase(a_holder);
				}
				[[fallthrough]];
			case Verdict::kWait:
				a_held.livingSince.reset();
				return false;
			}
			return false;
		}

		void Tidy(Holders::iterator a_it)
		{
			if (a_it->second.moves.empty()) {
				hot.erase(a_it->first);
				holders.erase(a_it);
			}
		}

		Holders                 holders;
		std::set<std::uint32_t> hot;  // those tried each time: all but the far ones
		std::size_t             size = 0;
		std::uint32_t           swept = 0;
		std::uint64_t           orders = 0;
		std::uint64_t           dropped = 0;
		std::uint64_t           expired = 0;
		std::uint64_t           othersId = 0;
	};

	// Another world is taken from a save, or a new one begins: a_take tells the ledger where that world is (Ledger::Loaded) and what waits
	// in it. Until that is done the ledger is that of a world whose record can't be read, and should a_take fail it stays that one,
	// with nothing waiting: the session is asked for every move. The world before's, kept, would go into the next save, and its
	// moves would never be asked for again. a_ask: we are in a session, so the ask goes out from the world (Ledger::Begin).
	template <class Take>
	void TakeWorld(Ledger& a_ledger, Waiting& a_waiting, bool a_ask, Clock::time_point a_now, Take&& a_take)
	{
		const auto nothing = [&] {
			a_waiting.Clear();
			a_ledger.Loaded({}, {}, a_now, false);
			if (a_ask) {
				a_ledger.Begin();
			}
		};
		nothing();
		try {
			a_take();
		} catch (...) {
			nothing();
			throw;
		}
		if (a_ask) {
			a_ledger.Begin();
		}
	}

	// ---- the emptied marker -------------------------------------------------------------------------------------------

	// Each game rolls a chest's and a body's leveled loot on its own, so the same holder holds different things in two
	// games. When a player's take leaves their copy holding nothing the session shares, their game says so (kEmptied,
	// with its ledger as of then); every other game then takes out of its own copy what is left of each item another
	// player took from that holder since it was last emptied here (its roll had more of it: the takes went in before),
	// and leaves the rest: what only its own roll holds, what its own player alone took (that says nothing of the other
	// copy), and the session's puts the sender had not seen yet (numbered at or after its ledger, or ours still out).
	class TakenBook
	{
	public:
		static constexpr std::size_t MAX_HOLDERS = 4096;

		// A take made here: another player's (counted for a marker), or ours (not).
		void Took(std::uint32_t a_holder, std::uint32_t a_item, bool a_byOther)
		{
			if (a_byOther) {
				Of(a_holder).taken.insert(a_item);
			}
		}

		// A put made here (anyone's), numbered a_number by the session.
		void Put(std::uint32_t a_holder, std::uint32_t a_item, std::uint32_t a_count, std::uint32_t a_number)
		{
			auto& puts = Of(a_holder).puts;
			if (puts.size() < MAX_PUTS) {
				puts.push_back({ a_item, a_count, a_number });
			}
		}

		// A marker as of a_asOf for a_holder: each item another player took from it since it was last emptied here, with
		// how many of it to keep (the session's puts numbered a_asOf or later, plus a_putsOut(item): ours not numbered
		// yet). The holder's record starts again.
		template <class PutsOut>
		[[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>> Emptied(std::uint32_t a_holder, std::uint32_t a_asOf, PutsOut a_putsOut)
		{
			std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
			const auto                                           it = holders.find(a_holder);
			if (it == holders.end()) {
				return out;
			}
			for (const auto item : it->second.taken) {
				std::uint64_t keep = a_putsOut(item);
				for (const auto& put : it->second.puts) {
					if (put.item == item && put.number >= a_asOf) {
						keep += put.count;
					}
				}
				out.emplace_back(item, static_cast<std::uint32_t>((std::min<std::uint64_t>)(keep, Protocol::MAX_LOOT_COUNT)));
			}
			std::ranges::sort(out);
			Forget(a_holder);
			return out;
		}

		void Forget(std::uint32_t a_holder)
		{
			holders.erase(a_holder);
			std::erase(order, a_holder);
		}

		[[nodiscard]] std::size_t Size() const { return holders.size(); }
		void                      Clear()
		{
			holders.clear();
			order.clear();
		}

		struct PutAt
		{
			std::uint32_t item = 0;
			std::uint32_t count = 0;
			std::uint32_t number = 0;
		};
		struct Record
		{
			std::unordered_set<std::uint32_t> taken;
			std::vector<PutAt>                puts;
		};

		// What is known of a holder, and the same given to another: a body's copy placed again, which holds what the one before
		// held (SpawnBook), so a marker means the same for it.
		[[nodiscard]] Record RecordOf(std::uint32_t a_holder) const
		{
			const auto it = holders.find(a_holder);
			return it != holders.end() ? it->second : Record{};
		}
		void Give(std::uint32_t a_holder, const Record& a_record)
		{
			Forget(a_holder);
			if (!a_record.taken.empty() || !a_record.puts.empty()) {
				Of(a_holder) = a_record;
			}
		}

	private:
		static constexpr std::size_t MAX_PUTS = 256;

		Record& Of(std::uint32_t a_holder)
		{
			if (const auto it = holders.find(a_holder); it != holders.end()) {
				return it->second;
			}
			if (holders.size() >= MAX_HOLDERS && !order.empty()) {
				holders.erase(order.front());
				order.pop_front();
			}
			order.push_back(a_holder);
			return holders[a_holder];
		}

		std::unordered_map<std::uint32_t, Record> holders;
		std::deque<std::uint32_t>                 order;  // oldest first
	};

	// Whether our game says a holder empty: once each time its copy here comes to hold nothing the session shares after
	// our player's take, not again until it holds something shared again.
	class EmptyWatch
	{
	public:
		// After our player's take from a_holder: true when the marker is to be sent now.
		bool AfterTake(std::uint32_t a_holder, bool a_holdsShared)
		{
			if (a_holdsShared) {
				said.erase(a_holder);
				return false;
			}
			if (said.size() >= TakenBook::MAX_HOLDERS) {
				said.clear();
			}
			return said.insert(a_holder).second;
		}
		// Our player put something into it: it may be said empty again.
		void AfterPut(std::uint32_t a_holder) { said.erase(a_holder); }
		void Forget(std::uint32_t a_holder) { said.erase(a_holder); }
		void Clear() { said.clear(); }

	private:
		std::unordered_set<std::uint32_t> said;
	};

	// Whether a run-time holder is another reference than the one last seen under its form id: the engine gives such an id out
	// again, and what TakenBook and EmptyWatch know by it was the old body's. A handle tells two references apart. A holder of
	// the load order is itself for good.
	class HolderWatch
	{
	public:
		bool Another(std::uint32_t a_holder, std::uint32_t a_handle)
		{
			if (!FormIds::IsRuntime(a_holder) || a_handle == 0) {
				return false;
			}
			if (seen.size() >= TakenBook::MAX_HOLDERS && !seen.contains(a_holder)) {
				seen.clear();
			}
			const auto [it, fresh] = seen.try_emplace(a_holder, a_handle);
			return !fresh && std::exchange(it->second, a_handle) != a_handle;
		}
		void Clear() { seen.clear(); }

	private:
		std::unordered_map<std::uint32_t, std::uint32_t> seen;
	};

	// How many of a stack a take makes here: as many as the move took, but never more than the copy holds plain (an
	// instance of the item here, tempered or enchanted by a player, is never taken for another game's plain one).
	[[nodiscard]] constexpr std::uint32_t TakeHere(std::uint32_t a_wanted, std::int64_t a_plainHere)
	{
		if (a_plainHere <= 0) {
			return 0;
		}
		return static_cast<std::uint32_t>((std::min<std::int64_t>)(a_wanted, a_plainHere));
	}

	// How many of an item an emptied marker takes out of the copy here: all it holds plain but what it keeps.
	[[nodiscard]] constexpr std::uint32_t EmptyHere(std::int64_t a_plainHere, std::uint32_t a_keep)
	{
		const auto n = a_plainHere - static_cast<std::int64_t>(a_keep);
		return n > 0 ? static_cast<std::uint32_t>((std::min<std::int64_t>)(n, Protocol::MAX_LOOT_COUNT)) : 0;
	}

	// A friend's spawn's body shown here by our copy of it, which NpcSync takes away and places again (around a save, a
	// load): the moves at it, in order, so a copy placed again (a new reference, holding only its base's roll) is made
	// to hold what they made, as its runner's body does. Each spawn's book knows the copy its moves were made on and
	// how many; a new copy gets them all again. Told by its handle as well as its form id (as HolderWatch does): the engine
	// may give a copy placed again the id of the one before, which would pass for the old one and stand there full.
	// Its base's roll is another each time, too. So once it lies dead what it holds is read (Keep), after its death things came, and
	// again as that changes; a later copy of it is made to hold exactly that (Held, Given), and gets only the moves after it.
	// The session's moves are known by their number (a catch-up sends one
	// again); our own go in as our player makes them (on the copy shown then), their echo is not noted.
	class SpawnBook
	{
	public:
		static constexpr std::size_t MAX_SPAWNS = 64;
		static constexpr std::size_t MAX_MOVES = 256;  // of one spawn

		static constexpr std::size_t MAX_CUT = 1024;   // spawns known to have had more than that
		static constexpr std::size_t MAX_BODIES = 512;  // whose things are kept

		using Key = std::pair<std::uint32_t, std::uint32_t>;  // the spawn's id in its spawner's game, the spawner

		// Our copy of it: the reference itself, not only its id.
		struct Copy
		{
			std::uint32_t id = 0;
			std::uint32_t handle = 0;
			bool operator==(const Copy&) const = default;
		};
		// The spawns some move of which is not held (past the bounds): a copy of one placed again would hold more than its
		// runner's body does.
		struct Cut
		{
			std::set<Key>      keys;
			bool               all = false;  // too many to tell
			[[nodiscard]] bool Has(const Key& a_key) const { return all || keys.contains(a_key); }
		};

		// A move at the spawn a_move names (holderId, spawner). a_madeOn: the copy it was made on here (none: not made
		// yet: Sync gives it). False: not noted (seen already, or past the bounds: then made as before, once).
		bool Add(const LootEntry& a_move, const Copy& a_madeOn)
		{
			const Key key{ a_move.holderId, a_move.spawner };
			auto      it = books.find(key);
			if (it == books.end()) {
				if (books.size() >= MAX_SPAWNS) {
					NoteCut(key);
					return false;
				}
				it = books.emplace(key, Book{}).first;
			}
			auto& book = it->second;
			if (a_move.number != 0 && std::ranges::any_of(book.moves, [&](const LootEntry& a_one) { return a_one.number == a_move.number; })) {
				return false;
			}
			if (book.moves.size() >= MAX_MOVES) {
				NoteCut(key);
				return false;
			}
			book.moves.push_back(a_move);
			if (a_madeOn.id != 0 && (a_madeOn == book.on || book.on.id == 0) && book.made + 1 == book.moves.size()) {
				book.on = a_madeOn;
				book.made = book.moves.size();
			}
			return true;
		}

		// The copy a spawn's moves were made on last (none: on none yet).
		[[nodiscard]] Copy On(const Key& a_key) const
		{
			const auto it = books.find(a_key);
			return it == books.end() ? Copy{} : it->second.on;
		}

		// The moves to make on a_copy, the copy of a_key shown now (none: nothing, and the last one stands, which may only be
		// out of sight for a moment): all of them when it is a new one, else those not made on it yet. Counted as made once given.
		std::vector<LootEntry> Sync(const Key& a_key, const Copy& a_copy)
		{
			const auto it = books.find(a_key);
			if (it == books.end() || a_copy.id == 0) {
				return {};
			}
			auto& book = it->second;
			if (book.on != a_copy) {
				if (book.on.id != 0) {
					++placedAgain;
				}
				book.on = a_copy;
				book.made = 0;
			}
			std::vector<LootEntry> out(book.moves.begin() + static_cast<std::ptrdiff_t>(book.made), book.moves.end());
			book.made = book.moves.size();
			return out;
		}

		// What a spawn's body holds, as last read off a copy of it, and what a marker goes by there.
		struct Body
		{
			BodyThings::Things things;
			TakenBook::Record  taken;
			Copy               on;        // the copy that holds them
			std::size_t        after = 0;  // how many of the spawn's moves are in them
		};

		// Whether a_copy, dead, may be read now: every move there was is made on it (a_waits: one for it still waits), and it holds what
		// the one before held.
		[[nodiscard]] bool Reads(const Key& a_key, const Copy& a_copy, bool a_waits) const
		{
			if (a_copy.id == 0 || a_waits) {
				return false;
			}
			const auto body = bodies.find(a_key);
			if (body == bodies.end() ? bodies.size() >= MAX_BODIES : body->second.on != a_copy) {
				return false;
			}
			const auto book = books.find(a_key);
			return book == books.end() || (book->second.on == a_copy && book->second.made == book->second.moves.size());
		}

		// What a_copy holds, read (Reads). True: it is news. A move past the bounds, made on it all the same, is in it: not cut short.
		bool Keep(const Key& a_key, const Copy& a_copy, BodyThings::Things a_things, TakenBook::Record a_taken)
		{
			const auto book = books.find(a_key);
			const auto [it, fresh] = bodies.try_emplace(a_key);
			auto&      body = it->second;
			const bool news = fresh || body.things != a_things;
			body = { std::move(a_things), std::move(a_taken), a_copy, book == books.end() ? 0 : book->second.moves.size() };
			cut.keys.erase(a_key);
			return news;
		}

		// What a_copy, a later one, is to hold before anything else is done with it (none: nothing is known, or it holds it).
		[[nodiscard]] const Body* Held(const Key& a_key, const Copy& a_copy) const
		{
			const auto it = bodies.find(a_key);
			return it != bodies.end() && a_copy.id != 0 && it->second.on != a_copy ? &it->second : nullptr;
		}

		// a_copy holds it now: of the moves only the later ones are left to make there (Sync).
		void Given(const Key& a_key, const Copy& a_copy)
		{
			const auto it = bodies.find(a_key);
			if (it == bodies.end()) {
				return;
			}
			it->second.on = a_copy;
			++bodiesGiven;
			if (const auto book = books.find(a_key); book != books.end()) {
				book->second.on = a_copy;
				book->second.made = (std::min)(it->second.after, book->second.moves.size());
			}
		}

		[[nodiscard]] std::size_t Bodies() const { return bodies.size(); }

		[[nodiscard]] std::vector<Key> Keys() const
		{
			std::vector<Key> out;
			out.reserve(books.size());
			for (const auto& [key, book] : books) {
				out.push_back(key);
			}
			return out;
		}

		// The spawn is gone from its spawner's game (never a copy taken away or placed again, which this book is for): its
		// key may be the next spawn's, whose body holds what it holds.
		void Gone(const Key& a_key)
		{
			books.erase(a_key);
			bodies.erase(a_key);
			cut.keys.erase(a_key);
		}

		[[nodiscard]] const Cut& CutShort() const { return cut; }

		void Clear()
		{
			books.clear();
			bodies.clear();
			cut = {};
		}
		[[nodiscard]] std::size_t Size() const { return books.size(); }

		std::uint64_t overflow = 0;     // moves not noted for the bounds
		std::uint64_t placedAgain = 0;  // copies placed again, given their spawn's moves again
		std::uint64_t bodiesGiven = 0;  // copies made to hold what the one before held

	private:
		struct Book
		{
			std::vector<LootEntry> moves;
			Copy                   on;        // the copy they were made on
			std::size_t            made = 0;  // how many of them
		};
		void NoteCut(const Key& a_key)
		{
			++overflow;
			if (cut.keys.size() < MAX_CUT) {
				cut.keys.insert(a_key);
			} else {
				cut.all = cut.all || !cut.keys.contains(a_key);
			}
		}
		Cut cut;
		std::map<Key, Book> books;
		std::map<Key, Body> bodies;
	};
}
