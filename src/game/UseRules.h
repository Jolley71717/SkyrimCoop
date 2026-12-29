#pragma once

#include "Protocol.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// What a friend's use of a mechanism did, made in every game (docs/DESIGN.md, "Doors, locks and mechanisms", "What a use
// did"). Kept free of the game so every rule is tested (tests/UseTests.cpp); src/game/WorldObjects.cpp reads the game
// and makes what these decide.
//
// A friend's use is made in each other game by the friend's stand-in (RefRules, WorldObjects::Used), so the mechanism's
// own script runs there as it ran in the user's game. That is not always the same run: a script may check what its user
// carries (a claw door wants its claw, a keyhole its key, an altar its gem), and the stand-in carries none of it; or it
// may do nothing for anyone but the player. Two things close that, each by what the engine keeps, never by a script's
// name, so a mod's mechanism is covered as the base game's are:
// - the items the mechanism's own scripts name (their properties: an item, a list of items, an alias's item) that the
//   user holds go with the use, and are lent while it is made (Loans), then taken back: to the stand-in, and to our own
//   player too, since the base game's scripts take any user but look for the item on the player (every activator script of
//   the base game that checks an item asks Game.GetPlayer() for it, none asks who used it);
// - the user's game says what the use did near the mechanism for 10 seconds after it (Capture): the animation events
//   played on activators and movable statics (a claw door's rings and its fall, a pillar's turn, a gate built as an
//   activator), and the references enabled or disabled (a wall that opens a hidden way, a bridge put across). Each other
//   game makes what its own stand-in's use did not (Mirror): an animation no event here matched, a reference not yet so.
// A door's open state and a lock a use moves are shared as every door's are (RefRules), and are not effects here.
namespace UseRules
{
	using Clock = std::chrono::steady_clock;
	using Protocol::LentItem;
	using Protocol::UseEffect;

	// ---- the items lent with a use --------------------------------------------------------------------------------

	// An item's kind, from its base's form type (WorldObjects). A kind an NPC equips, drinks or reads on its own
	// (weapons, armor, ammunition, torches, scrolls, potions) is never lent: a stand-in given one could use it.
	enum class ItemKind : std::uint8_t
	{
		kMisc,        // a claw, a gem, a Dwemer part, a lexicon, a sphere: what mechanisms ask for most
		kKey,
		kSoulGem,
		kBook,        // a note, a journal, an Elder Scroll
		kIngredient,  // last of the kinds lent
		kPotion,
		kGear,        // armor, a weapon, ammunition: never lent, but an altar may take it (AltarRules.h)
		kEquippable,  // a scroll, a torch
		kNotItem,
	};

	constexpr bool Lendable(ItemKind a_kind) { return a_kind <= ItemKind::kIngredient; }

	// Whether a script's run may take a thing of this kind from our player. a_friends: a friend's stand-in began it, by using an
	// altar, a rack, a trap, anything. Such a script often takes from "the player", whoever used it, and in this game that is
	// ours: by form, the piece they wear first. What the friend held of a kind that is lent was given to our player for it, and
	// the loan settles whose it was (Loans); nothing else is the friend's, so nothing else is taken.
	constexpr bool MayTakeOurs(bool a_friends, ItemKind a_kind) { return !a_friends || a_kind == ItemKind::kNotItem || Lendable(a_kind); }

	// Whether a script's message is kept off our player's screen: a box ("you lack the required item") meant for the friend whose
	// use began the run. One of one button is answered as if it was pressed. One that asks something (more buttons) is the
	// friend's to answer, and nobody knows here what they say: the run is left open (ObjectRuns::LeaveOpen), and what a yes does
	// comes from their game. A line in the corner stops no one, and is hidden only in a run left open.
	enum class Box : std::uint8_t
	{
		kShown,
		kPressed,
		kLeftOpen,
	};
	constexpr Box BoxOf(bool a_friends, bool a_box, std::size_t a_buttons, bool a_open)
	{
		if (!a_friends) {
			return Box::kShown;
		}
		return a_open || (a_box && a_buttons > 1) ? Box::kLeftOpen : a_box ? Box::kPressed : Box::kShown;
	}

	// ... and the answer of a box left open: no button of it.
	inline constexpr std::int32_t NO_BUTTON = -1;
	// A box whose script asks for the no alone, so that any other answer is a yes: that no is its answer.
	struct NoOf
	{
		std::string_view plugin;
		std::uint32_t    box = 0;  // its ID in that plugin
		std::int32_t     answer = 0;
	};
	inline constexpr std::array NOES{
		NoOf{ "Dawnguard.esm", 0x002924, 1 },  // the Soul Cairn's lightning rods: a yes wakes three and uses the rod up
	};
	[[nodiscard]] inline std::int32_t LeftAnswer(std::string_view a_plugin, std::uint32_t a_box)
	{
		const auto it = std::ranges::find_if(NOES, [&](const NoOf& a_n) { return a_n.box == a_box && a_n.plugin == a_plugin; });
		return it != NOES.end() ? it->answer : NO_BUTTON;
	}

	// Whose run of an object's script it is: one stack of the script engine, by who the event that began it names (who used the
	// object, walked into it, hit it). Remembered from the first call asked about, as a script may write over it later.
	class ObjectRuns
	{
	public:
		static constexpr auto        KEEP = std::chrono::minutes(2);
		static constexpr std::size_t MOST = 64;

		// a_standIn: the event names a friend's stand-in, as the stack reads now. True: the run is the friend's.
		bool Friends(std::uint32_t a_stack, std::uint32_t a_object, bool a_standIn, Clock::time_point a_now)
		{
			std::erase_if(runs, [&](const Run& a_r) { return a_now - a_r.last > KEEP; });
			const auto it = std::ranges::find_if(runs, [&](const Run& a_r) { return a_r.stack == a_stack && a_r.object == a_object; });
			if (it != runs.end()) {
				it->last = a_now;
				return it->friends;
			}
			if (runs.size() >= MOST) {  // one of our own, whose event is read again as it was; a friend's only when all are
				const auto own = std::ranges::find(runs, false, &Run::friends);
				runs.erase(own != runs.end() ? own : runs.begin());
			}
			runs.push_back({ a_stack, a_object, a_standIn, a_now });
			return a_standIn;
		}

		// A friend's run asked something (BoxOf): from here on it does nothing here that is asked about.
		void LeaveOpen(std::uint32_t a_stack, std::uint32_t a_object)
		{
			for (auto& run : runs) {
				run.open = run.open || (run.friends && run.stack == a_stack && run.object == a_object);
			}
		}
		[[nodiscard]] bool Open(std::uint32_t a_stack, std::uint32_t a_object) const
		{
			return std::ranges::any_of(runs, [&](const Run& a_r) { return a_r.open && a_r.stack == a_stack && a_r.object == a_object; });
		}
		[[nodiscard]] bool AnyOpen() const { return std::ranges::any_of(runs, &Run::open); }

		void Clear() { runs.clear(); }  // a load: a stack's number says nothing after it

	private:
		struct Run
		{
			std::uint32_t     stack = 0;
			std::uint32_t     object = 0;
			bool              friends = false;
			Clock::time_point last{};
			bool              open = false;  // LeaveOpen
		};
		std::deque<Run> runs;
	};

	// A form a mechanism's script names, and how many of it our player holds now.
	struct Named
	{
		std::uint32_t base = 0;
		ItemKind      kind = ItemKind::kNotItem;
		std::int64_t  held = 0;
	};

	struct LendPick
	{
		std::vector<LentItem> lent;
		std::uint32_t         kept = 0;  // held and named, of a kind never lent
		std::uint32_t         cut = 0;   // past MAX_LENT
		std::vector<LentItem> gear;      // of what is kept, armor, weapons and ammunition: said, for an altar here to be told of

		// What the use says: what is lent, then as much of the gear as there is room for. Each game lends the one and only knows
		// of the other. What finds no room the friend's altar is told they had none of: it lays nothing, and nothing is lost.
		[[nodiscard]] std::vector<LentItem> Said() const
		{
			auto out = lent;
			for (const auto& item : gear) {
				if (out.size() < Protocol::MAX_LENT) {
					out.push_back(item);
				}
			}
			return out;
		}
	};

	// What a use lends: each named form our player holds, of a kind that can be lent, once (named twice: once), with as
	// many as our player holds (at most 0xFFFF), at most Protocol::MAX_LENT. What is not an item is passed over (a
	// script names sounds, messages, quests and references as well).
	inline LendPick PickLent(const std::vector<Named>& a_named)
	{
		LendPick                   out;
		std::vector<std::uint32_t> seen;
		for (const auto& named : a_named) {
			if (named.base == 0 || named.held <= 0 || named.kind == ItemKind::kNotItem || std::ranges::find(seen, named.base) != seen.end()) {
				continue;
			}
			seen.push_back(named.base);
			const LentItem item{ named.base, static_cast<std::uint16_t>((std::min<std::int64_t>)(named.held, 0xFFFF)) };
			if (!Lendable(named.kind)) {
				++out.kept;
				if (named.kind == ItemKind::kGear) {
					out.gear.push_back(item);
				}
			} else if (out.lent.size() >= Protocol::MAX_LENT) {
				++out.cut;
			} else {
				out.lent.push_back(item);
			}
		}
		return out;
	}

	// Items lent here to stand-ins and to our player for a friend's use: taken back LEND_FOR after (the script has checked by then), before
	// a save (no stand-in is in a save, nor what it holds) and, past MAX_LOANS, the oldest at once.
	inline constexpr auto        LEND_FOR = std::chrono::seconds(10);
	inline constexpr std::size_t MAX_LOANS = 128;

	struct Loan
	{
		std::uint32_t     standIn = 0;
		std::uint32_t     base = 0;
		std::uint16_t     count = 0;
		Clock::time_point until{};
		std::int64_t      own = 0;  // of its own the borrower held (our player's): never taken back
	};

	// A borrower that is our player (its reference id), else a stand-in's.
	inline constexpr std::uint32_t OUR_PLAYER = 0x14;

	class Loans
	{
	public:
		void Lent(std::uint32_t a_standIn, const std::vector<LentItem>& a_items, Clock::time_point a_now)
		{
			for (const auto& item : a_items) {
				if (item.base != 0 && item.count != 0) {
					loans.push_back({ a_standIn, item.base, item.count, a_now + LEND_FOR });
				}
			}
			Trim(a_now);
		}

		// One item lent to our player, who held a_held of it as it was lent: what is theirs stays theirs, whatever the script
		// took meanwhile.
		void LentToUs(const LentItem& a_item, std::int64_t a_held, Clock::time_point a_now)
		{
			if (a_item.base == 0 || a_item.count == 0) {
				return;
			}
			std::int64_t out = 0;  // of what they hold, already on loan
			for (const auto* book : { &early, &loans }) {
				for (const auto& loan : *book) {
					out += loan.standIn == OUR_PLAYER && loan.base == a_item.base ? loan.count : 0;
				}
			}
			loans.push_back({ OUR_PLAYER, a_item.base, a_item.count, a_now + LEND_FOR, (std::max<std::int64_t>)(a_held - out, 0) });
			Trim(a_now);
		}

		void Trim(Clock::time_point a_now)
		{
			while (loans.size() > MAX_LOANS) {
				loans.front().until = a_now;  // due at once
				early.push_back(loans.front());
				loans.erase(loans.begin());
			}
		}

		// The loans due now, out of the book: the game takes them back.
		[[nodiscard]] std::vector<Loan> Due(Clock::time_point a_now)
		{
			auto out = std::exchange(early, {});
			const auto due = std::ranges::partition(loans, [&](const Loan& a_loan) { return a_loan.until > a_now; });
			out.insert(out.end(), due.begin(), due.end());
			loans.erase(due.begin(), due.end());
			return out;
		}

		// Every loan, out of the book (a save).
		[[nodiscard]] std::vector<Loan> All()
		{
			auto out = std::exchange(early, {});
			out.insert(out.end(), loans.begin(), loans.end());
			loans.clear();
			return out;
		}

		// Whether a_standIn holds a loan of a_base now (the container event's sink asks, for each move from a stand-in).
		[[nodiscard]] bool Lends(std::uint32_t a_standIn, std::uint32_t a_base) const
		{
			const auto of = [&](const Loan& a_loan) { return a_loan.standIn == a_standIn && a_loan.base == a_base; };
			return std::ranges::any_of(loans, of) || std::ranges::any_of(early, of);
		}

		// The stand-in's own run of the use moved a_count of a_base out of it (a script handed it on: into a holder, onto
		// the ground, or used it up): how many of those were lent, out of the book (oldest loan first), so they are
		// neither taken back from it later nor counted as gone. Its own items of that base (a stand-in may carry some)
		// are the rest.
		[[nodiscard]] std::uint32_t Moved(std::uint32_t a_standIn, std::uint32_t a_base, std::uint32_t a_count)
		{
			std::uint32_t lent = 0;
			for (auto* book : { &early, &loans }) {
				for (auto& loan : *book) {
					if (lent >= a_count) {
						break;
					}
					if (loan.standIn == a_standIn && loan.base == a_base) {
						const auto n = (std::min<std::uint32_t>)(loan.count, a_count - lent);
						loan.count = static_cast<std::uint16_t>(loan.count - n);
						lent += n;
					}
				}
				std::erase_if(*book, [](const Loan& a_loan) { return a_loan.count == 0; });
			}
			return lent;
		}

		// Our player's items of a base moved out of their inventory, of those they held as their own and those lent to them.
		struct Split
		{
			std::uint32_t own = 0;   // the session's to hear, as any move of our player's
			std::uint32_t lent = 0;  // out of the book: never told as ours, and no copy of it stays where it went by hand
		};

		// a_count of a_base left our player: by their own hand (a menu they moved it in) or by a script. A hand gives its
		// own first, the lent ones only past those: what a player puts in a chest is theirs as long as they had one. A
		// script in the friend's use asks for what the friend had, which is what was lent.
		[[nodiscard]] Split Left(std::uint32_t a_base, std::uint32_t a_count, bool a_byHand)
		{
			const auto ours = [&](const Loan& a_loan) { return a_loan.standIn == OUR_PLAYER && a_loan.base == a_base; };
			std::int64_t own = 0;
			for (const auto* book : { &early, &loans }) {
				for (const auto& loan : *book) {
					own = ours(loan) ? (std::max)(own, loan.own) : own;
				}
			}
			const auto first = a_byHand ? static_cast<std::uint32_t>((std::min<std::int64_t>)(own, a_count)) : 0;
			Split      out;
			out.lent = Moved(OUR_PLAYER, a_base, a_count - first);
			out.own = a_count - out.lent;
			for (auto* book : { &early, &loans }) {
				for (auto& loan : *book) {
					if (ours(loan)) {
						loan.own = (std::max<std::int64_t>)(loan.own - out.own, 0);
					}
				}
			}
			return out;
		}

		// a_count lent items our player put in a holder by hand are theirs again (they took them back out before the holder
		// was cleared of them): on loan, due at once.
		void Again(std::uint32_t a_base, std::uint32_t a_count, Clock::time_point a_now)
		{
			std::int64_t own = 0;
			for (const auto& loan : loans) {
				own = loan.standIn == OUR_PLAYER && loan.base == a_base ? (std::max)(own, loan.own) : own;
			}
			if (a_base != 0 && a_count != 0) {
				early.push_back({ OUR_PLAYER, a_base, static_cast<std::uint16_t>((std::min<std::uint32_t>)(a_count, 0xFFFF)), a_now, own });
			}
		}

		[[nodiscard]] std::size_t Out() const { return loans.size() + early.size(); }
		void                      Clear()
		{
			loans.clear();
			early.clear();
		}

		// How many to take back: what was lent, at most what the borrower holds now past its own (the script may have taken it).
		[[nodiscard]] static std::int32_t Back(const Loan& a_loan, std::int64_t a_held)
		{
			return static_cast<std::int32_t>(std::clamp<std::int64_t>(a_held - a_loan.own, 0, a_loan.count));
		}

	private:
		std::vector<Loan> loans;
		std::vector<Loan> early;
	};

	// The lent items our player put in holders by hand: each comes out of its holder again once no menu shows it (the
	// menu's list names the holder's entries), unless our player took it back out first.
	class HandPuts
	{
	public:
		struct Put
		{
			std::uint32_t holder = 0;
			std::uint32_t base = 0;
			std::uint32_t count = 0;
		};

		void Add(std::uint32_t a_holder, std::uint32_t a_base, std::uint32_t a_count)
		{
			const auto it = std::ranges::find_if(puts, [&](const Put& a_put) { return a_put.holder == a_holder && a_put.base == a_base; });
			if (it != puts.end()) {
				it->count += a_count;
			} else if (a_count != 0) {
				puts.push_back({ a_holder, a_base, a_count });
			}
		}

		// Our player took a_count of a_base out of a_holder: how many of those are the lent ones they had put there.
		[[nodiscard]] std::uint32_t BackOut(std::uint32_t a_holder, std::uint32_t a_base, std::uint32_t a_count)
		{
			const auto it = std::ranges::find_if(puts, [&](const Put& a_put) { return a_put.holder == a_holder && a_put.base == a_base; });
			if (it == puts.end()) {
				return 0;
			}
			const auto n = (std::min)(it->count, a_count);
			it->count -= n;
			if (it->count == 0) {
				puts.erase(it);
			}
			return n;
		}

		[[nodiscard]] std::vector<std::uint32_t> Holders() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& put : puts) {
				out.push_back(put.holder);
			}
			return out;
		}

		// Those to take out of their holders now, out of the book: every one whose holder no menu shows.
		template <class Shown>
		[[nodiscard]] std::vector<Put> Due(Shown&& a_shown)
		{
			std::vector<Put> out;
			std::erase_if(puts, [&](const Put& a_put) {
				if (a_shown(a_put.holder)) {
					return false;
				}
				out.push_back(a_put);
				return true;
			});
			return out;
		}

		// Every one, out of the book, whatever menu shows its holder (a save: none may be in it).
		[[nodiscard]] std::vector<Put> All() { return std::exchange(puts, {}); }

		void Clear() { puts.clear(); }

	private:
		std::vector<Put> puts;
	};

	// Where a lent item the stand-in's run handed on went, and what this game does about it. The user's game made the
	// same move with the user's own item and says it as that class says our player's moves: a put into a holder the
	// session shares goes through loot sync (LootSync, LootRules::Of), so the holder here gets it from there, and the
	// stand-in's copy is taken back out of it (else the holder would hold two). A put that loot sync leaves each game's
	// own (a key, a book, a living actor, a merchant's chest), a drop onto the ground (a script's drop is no player's
	// drop: DropSync says only those) and an item used up stay as the script left them: this game's run of the script is
	// the only one that makes that move here, as the user's made it there.
	enum class LentWent : std::uint8_t
	{
		kUsedUp,        // to nobody, nothing placed: the script used it up
		kDropped,       // to nobody, placed in the world
		kSharedHolder,  // into a holder whose moves the session shares
		kOwnHolder,     // into a holder each game keeps its own
	};

	[[nodiscard]] constexpr bool TakeOutOfHolder(LentWent a_went) { return a_went == LentWent::kSharedHolder; }

	[[nodiscard]] constexpr const char* LentWentName(LentWent a_went)
	{
		switch (a_went) {
		case LentWent::kUsedUp:
			return "used up";
		case LentWent::kDropped:
			return "dropped";
		case LentWent::kSharedHolder:
			return "put in a holder the session shares";
		case LentWent::kOwnHolder:
			return "put in a holder each game keeps";
		}
		return "?";
	}

	// ---- what our player's use did, in our game -------------------------------------------------------------------

	inline constexpr auto        WATCH_FOR = std::chrono::seconds(10);      // after our player's use
	inline constexpr float       EFFECT_REACH = 2000.0f;                    // u from the mechanism
	inline constexpr auto        SEND_EVERY = std::chrono::milliseconds(500);
	inline constexpr std::size_t MAX_PER_USE = 64;  // effects one use says (past it, counted, not said)
	inline constexpr std::size_t MAX_WATCHED = 4;   // uses watched at once (a fifth ends the oldest's watch)

	// A thing a quest holds is remembered nowhere: its quest says where it stands. But for these, which the quest never puts back
	// for one who was not there: the area behind the Eldergleam's last root is switched on by that root's opening alone. Kept
	// switched on while the quest runs and none of `ends` is done: past the last root, or once the group took the sapling instead, it
	// would set a stage that is none of the tale's any more. Never kept switched off.
	struct HeldRow
	{
		std::uint32_t    ref = 0;  // Skyrim.esm's
		std::string_view quest;
		std::array<std::uint16_t, 4> ends{};
	};
	inline constexpr HeldRow KEPT_THOUGH_HELD[] = {
		{ 0x00079AF9, "T03", { 50, 70, 75, 200 } },
	};
	// The row a_ref is kept by when a_what is done to it; none for one that is not kept.
	[[nodiscard]] constexpr const HeldRow* KeptBy(std::uint32_t a_ref, std::uint8_t a_what)
	{
		for (const auto& row : KEPT_THOUGH_HELD) {
			if (row.ref == a_ref && a_what == UseEffect::kEnable) {
				return &row;
			}
		}
		return nullptr;
	}

	// Our player's hit on a thing whose own script answers hits (a root that opens to one blade alone): no stand-in makes it, for
	// its script asks who hit with what; what it does near it is watched and said as a use's is.
	struct HitFacts
	{
		bool shareable = false;  // a reference every game has
		bool actor = false;
		bool trap = false;       // a trap this game shares: its own word
		bool answers = false;    // a script of its own has code for OnHit
		bool watched = false;    // a use of it, or a hit on it, is watched now: this one is part of that
	};
	[[nodiscard]] constexpr bool HitBegins(const HitFacts& a_facts) { return a_facts.shareable && !a_facts.actor && !a_facts.trap && a_facts.answers && !a_facts.watched; }

	// A friend's press of a lever goes to its scripts alone (a lever that is furniture), and what the lever activates in turn (its
	// record's activate children) is started by the lever's own animation as a rule, which its script plays here or the friend's
	// effects do. A lever whose children nothing started within WATCH has them started by us, once: never twice.
	class ChildStarts
	{
	public:
		using Span = std::chrono::duration<double>;
		static constexpr Span        WATCH{ 4.0 };       // of time the game runs: a menu that pauses it stops the children too
		static constexpr Span        KEEP{ 15.0 };       // ... watched on, for the log
		static constexpr std::size_t MAX_WATCHED = 32;

		void Pressed(std::uint32_t a_lever)
		{
			std::erase_if(levers, [&](const Lever& a_one) { return a_one.ref == a_lever; });
			if (a_lever != 0 && levers.size() < MAX_WATCHED) {
				levers.push_back({ .ref = a_lever });
			}
		}

		// One of its children was activated by it. Whether it is watched.
		bool Started(std::uint32_t a_lever)
		{
			const auto it = std::ranges::find(levers, a_lever, &Lever::ref);
			if (it == levers.end()) {
				return false;
			}
			it->started = true;
			return true;
		}

		// The levers whose children are to be started now. a_ran: how long the game ran since the last look. a_running(lever): its
		// children's timer is past 0 (once seen is enough: it goes back to 0 after the last). a_awaits(lever): an effect of the
		// friend's use of it is still to be played here, which may start them.
		template <class Running, class Awaits>
		[[nodiscard]] std::vector<std::uint32_t> Look(Span a_ran, Running a_running, Awaits a_awaits)
		{
			std::vector<std::uint32_t> out;
			for (auto& lever : levers) {
				lever.watched += a_ran;
				if (!lever.started && a_running(lever.ref)) {
					lever.started = true;
				}
				if (!lever.started && lever.watched >= WATCH && !a_awaits(lever.ref)) {
					lever.started = true;
					out.push_back(lever.ref);
				}
			}
			std::erase_if(levers, [](const Lever& a_one) { return a_one.started && a_one.watched >= KEEP; });
			return out;
		}
		[[nodiscard]] std::size_t Size() const { return levers.size(); }
		void                      Clear() { levers.clear(); }

	private:
		struct Lever
		{
			std::uint32_t ref = 0;
			Span          watched{};
			bool          started = false;
		};
		std::vector<Lever> levers;
	};

	// The uses our player made, each watched WATCH_FOR: what happens near its mechanism is its effect (the newest use's,
	// when two are watched; the game decides by reach). Said in batches every SEND_EVERY, the rest when the watch ends.
	class Capture
	{
	public:
		struct Watching
		{
			std::uint32_t seq = 0;
			std::uint32_t mechanism = 0;
		};

		// Whether what a use did is to be said. That of a thing that holds an item is known a moment later (HeldRules::Kept).
		enum class Tells : std::uint8_t
		{
			kYes,
			kWaits,
			kNever,  // its effects are caught still, so that none passes for another use's, and dropped
		};

		void Begin(std::uint32_t a_seq, std::uint32_t a_mechanism, Clock::time_point a_now, Tells a_tells = Tells::kYes)
		{
			if (watches.size() >= MAX_WATCHED) {
				watches.front().until = a_now;  // ends now: what it holds still goes
			}
			watches.push_back({ .seq = a_seq, .mechanism = a_mechanism, .start = a_now, .until = a_now + WATCH_FOR, .lastSent = a_now, .tells = a_tells });
		}
		// A run of ours for a friend's use of a_mechanism begins at a_now: what it does is none of our player's use just before. Said as
		// theirs it would run the script in the friends' games once more, and shut the door again there.
		void End(std::uint32_t a_mechanism, Clock::time_point a_now)
		{
			for (auto& watch : watches) {
				if (watch.mechanism == a_mechanism) {
					watch.until = (std::min)(watch.until, a_now);
				}
			}
		}
		[[nodiscard]] Tells Told(std::uint32_t a_seq) const
		{
			const auto it = std::ranges::find(watches, a_seq, &Watch::seq);
			return it != watches.end() ? it->tells : Tells::kYes;
		}
		// The uses that wait: for each, when it began. Of two of one mechanism the first: used again before its script was done, it is
		// one run of the script that is judged, for both.
		struct Waits
		{
			std::uint32_t     seq = 0;
			std::uint32_t     mechanism = 0;
			Clock::time_point start{};
		};
		[[nodiscard]] std::vector<Waits> Waiting() const
		{
			std::vector<Waits> out;
			for (const auto& watch : watches) {
				if (watch.tells == Tells::kWaits) {
					out.push_back({ watch.seq, watch.mechanism, watch.start });
				}
			}
			for (auto& one : out) {
				for (const auto& other : out) {
					if (other.mechanism == one.mechanism) {
						one.start = (std::min)(one.start, other.start);
					}
				}
			}
			return out;
		}
		// What such a use did till now, for this world to remember, where it is to be said; else none, and none after.
		[[nodiscard]] std::vector<UseEffect> Decide(std::uint32_t a_seq, bool a_says)
		{
			const auto it = std::ranges::find(watches, a_seq, &Watch::seq);
			if (it == watches.end() || it->tells != Tells::kWaits) {
				return {};
			}
			it->tells = a_says ? Tells::kYes : Tells::kNever;
			if (!a_says) {
				it->pending.clear();
			}
			return it->pending;
		}

		[[nodiscard]] bool Active(Clock::time_point a_now) const
		{
			return std::ranges::any_of(watches, [&](const Watch& a_watch) { return a_now < a_watch.until; });
		}

		// The uses watched now, newest first.
		[[nodiscard]] std::vector<Watching> Watched(Clock::time_point a_now) const
		{
			std::vector<Watching> out;
			for (auto it = watches.rbegin(); it != watches.rend(); ++it) {
				if (a_now < it->until) {
					out.push_back({ it->seq, it->mechanism });
				}
			}
			return out;
		}

		// An effect of the use a_seq, which happened at a_at: false when that use is not watched then, or has said its
		// most (counted as cut).
		// a_cell: where it stands. a_quest: a quest holds it, so no game keeps the word.
		bool Add(std::uint32_t a_seq, std::uint32_t a_ref, std::uint8_t a_what, std::string_view a_event, Clock::time_point a_at, std::uint32_t a_cell = 0,
			bool a_quest = false)
		{
			const auto it = std::ranges::find_if(watches, [&](const Watch& a_watch) { return a_watch.seq == a_seq && a_at < a_watch.until; });
			if (it == watches.end() || a_ref == 0 || a_what > Protocol::USE_EFFECT_MAX || (a_what == UseEffect::kAnim) == a_event.empty()) {
				return false;
			}
			if (it->tells == Tells::kNever) {
				return true;
			}
			if (it->said + it->pending.size() >= MAX_PER_USE) {
				++cut;
				return false;
			}
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(a_at - it->start).count();
			UseEffect effect;
			effect.ref = a_ref;
			effect.what = a_what;
			effect.cell = a_cell;
			effect.quest = a_quest;
			effect.atMs = static_cast<std::uint16_t>(std::clamp<long long>(ms, 0, 0xFFFF));
			if (a_what == UseEffect::kAnim) {
				effect.event = std::string{ a_event.substr(0, Protocol::MAX_ANIM_EVENT) };
			}
			it->pending.push_back(std::move(effect));
			++captured;
			return true;
		}

		// The batches to send now: a watch's new effects once SEND_EVERY has passed since its last, and all it holds
		// when its watch has ended (then it is forgotten). At most Protocol::MAX_USE_EFFECTS a batch.
		[[nodiscard]] std::vector<Protocol::UseEffects> Due(Clock::time_point a_now)
		{
			std::vector<Protocol::UseEffects> out;
			for (auto& watch : watches) {
				const bool ended = a_now >= watch.until;
				if (watch.pending.empty() || watch.tells == Tells::kWaits || (!ended && a_now - watch.lastSent < SEND_EVERY)) {
					continue;
				}
				for (std::size_t i = 0; i < watch.pending.size(); i += Protocol::MAX_USE_EFFECTS) {
					Protocol::UseEffects batch;
					batch.seq = watch.seq;
					batch.mechanism = watch.mechanism;
					const auto end = (std::min)(watch.pending.size(), i + Protocol::MAX_USE_EFFECTS);
					batch.effects.assign(watch.pending.begin() + static_cast<std::ptrdiff_t>(i), watch.pending.begin() + static_cast<std::ptrdiff_t>(end));
					out.push_back(std::move(batch));
				}
				watch.said += watch.pending.size();
				watch.pending.clear();
				watch.lastSent = a_now;
			}
			std::erase_if(watches, [&](const Watch& a_watch) { return a_now >= a_watch.until && a_watch.pending.empty() && a_watch.tells != Tells::kWaits; });
			batches += out.size();
			return out;
		}

		void Clear() { watches.clear(); }

		std::uint64_t captured = 0;
		std::uint64_t cut = 0;
		std::uint64_t batches = 0;

	private:
		struct Watch
		{
			std::uint32_t          seq = 0;
			std::uint32_t          mechanism = 0;
			Clock::time_point      start{};
			Clock::time_point      until{};
			Clock::time_point      lastSent{};
			std::vector<UseEffect> pending;
			std::size_t            said = 0;
			Tells                  tells = Tells::kYes;
		};
		std::vector<Watch> watches;
	};

	// What a placed reference is, for its enabling or disabling as a use's effect.
	enum class Placed : std::uint8_t
	{
		kNot,        // never an effect: an actor, our player, a reference made as the game ran, a deleted one
		kFixed,      // a wall, a bridge, a light that can't be carried, a static, an activator: both ways
		kCarryable,  // an item (a weapon, a gem, a book, a light that can be carried): its enabling only
	};

	// Whether a reference of that kind going enabled (a_disabled false) or disabled is a use's effect. A carryable item
	// disabled is most often one picked up, which loot and drops own, so only its enabling is said: a script putting out
	// a reward (a gem on a pedestal, a key on a table) is.
	[[nodiscard]] constexpr bool EnableSays(Placed a_kind, bool a_disabled)
	{
		return a_kind == Placed::kFixed || (a_kind == Placed::kCarryable && !a_disabled);
	}

	// Enabled or not, of the references near a watched use, read every scan: a change between two reads in a row is an
	// effect; a reference first read (it came within reach, or the watch began) says nothing. The first read is made as
	// the use is made, in the activate event's sink, before the mechanism's script has run (Baseline).
	class EnableWatch
	{
	public:
		void BeginScan() { ++generation; }

		// A reference read as the use was made: taken as read in the last scan, so the next scan's read of it is compared
		// with it. One read already keeps its read (older, and as good a baseline).
		void Baseline(std::uint32_t a_ref, bool a_disabled)
		{
			if (a_ref != 0) {
				last.try_emplace(a_ref, Entry{ a_disabled, generation });
			}
		}

		bool Seen(std::uint32_t a_ref, bool a_disabled)
		{
			auto [it, added] = last.try_emplace(a_ref, Entry{ a_disabled, generation });
			const bool changed = !added && it->second.generation + 1 == generation && it->second.disabled != a_disabled;
			if (!added && it->second.generation == generation) {
				return false;  // read twice in one scan (two watched uses' reaches meet)
			}
			it->second = Entry{ a_disabled, generation };
			return changed;
		}

		// What this scan did not read is forgotten: read again later, it is a first read.
		void EndScan()
		{
			std::erase_if(last, [&](const auto& a_entry) { return a_entry.second.generation != generation; });
		}

		void                      Clear() { last.clear(); }
		[[nodiscard]] std::size_t Size() const { return last.size(); }

	private:
		struct Entry
		{
			bool          disabled = false;
			std::uint64_t generation = 0;
		};
		std::unordered_map<std::uint32_t, Entry> last;
		std::uint64_t                            generation = 0;
	};

	// ---- what a friend's use did, made here ------------------------------------------------------------------------

	inline constexpr auto        MATCH_WAIT = std::chrono::milliseconds(1500);  // after an effect's moment, for ours to match it
	inline constexpr auto        MATCH_WAIT_MADE = std::chrono::seconds(5);      // ... when our stand-in made the use here
	inline constexpr auto        OWN_SLACK = std::chrono::seconds(1);           // an event of ours this much before the use still matches
	inline constexpr auto        OWN_KEEP = std::chrono::seconds(20);
	inline constexpr auto        DOUBLE_WINDOW = std::chrono::seconds(10);
	inline constexpr auto        USE_KEEP = std::chrono::seconds(60);
	inline constexpr std::size_t MAX_PENDING_EFFECTS = 256;
	inline constexpr std::size_t MAX_OWN = 256;
	inline constexpr std::size_t MAX_USES_KEPT = 64;

	// A friend's uses and what they did: each effect waits until MATCH_WAIT after the moment it happened in the user's
	// game (timed from when the use reached this game, where the stand-in made it), then is made unless this game's own
	// run of the use did it already (an animation event played here on that reference since the use, which it takes).
	// Enables and disables are judged by the game: a reference already so is left alone. When our stand-in made the use
	// here, an effect waits MATCH_WAIT_MADE instead: its own run of the script does it all as a rule, and a modded game's
	// script lag or a slow frame rate makes it seconds late. An animation made here and then sent again by this game's
	// own run within DOUBLE_WINDOW, with no effect waiting for it, is a repeat: the animation hook does not pass it to
	// the graph (Repeat), so a late run never turns a pillar twice. Our player's own use of a mechanism ends that
	// (OurUse): what follows it is our player's doing.
	class Mirror
	{
	public:
		struct Make
		{
			std::uint32_t player = 0;
			std::uint32_t seq = 0;
			UseEffect     effect;
		};

		// A friend's use reached this game now (its stand-in made it, or not): its effects are timed from now here.
		// a_madeHere: our stand-in of them made it (its own run of the script is under way), so its effects wait longer.
		void UseHeard(std::uint32_t a_player, std::uint32_t a_seq, Clock::time_point a_now, bool a_madeHere = false)
		{
			if (uses.size() >= MAX_USES_KEPT) {
				uses.erase(uses.begin());
			}
			uses.push_back({ a_player, a_seq, a_now, a_madeHere });
		}

		// ... our stand-in of them has made it since (the game took the stand-in's activation).
		void MadeHere(std::uint32_t a_player, std::uint32_t a_seq)
		{
			const auto use = std::ranges::find_if(uses, [&](const Use& a_use) { return a_use.player == a_player && a_use.seq == a_seq; });
			if (use != uses.end()) {
				use->madeHere = true;
			}
		}

		// What a friend's use did in its user's game.
		void Heard(const Protocol::UseEffects& a_msg, Clock::time_point a_now)
		{
			const auto use = std::ranges::find_if(uses, [&](const Use& a_use) { return a_use.player == a_msg.playerId && a_use.seq == a_msg.seq; });
			for (const auto& effect : a_msg.effects) {
				++heard;
				if (pending.size() >= MAX_PENDING_EFFECTS) {
					++cut;
					continue;
				}
				const auto at = std::chrono::milliseconds(effect.atMs);
				// a use that never reached this game (its message lost to a budget, or sent before we joined): timed as if
				// it had, when this effect is heard
				const auto base = use != uses.end() ? use->at : a_now - at;
				const Clock::duration wait = use != uses.end() && use->madeHere ? Clock::duration{ MATCH_WAIT_MADE } : Clock::duration{ MATCH_WAIT };
				pending.push_back({ Make{ a_msg.playerId, a_msg.seq, effect }, base, (std::max)(a_now, base + at) + wait });
			}
		}

		// An animation event this game is about to send to a reference's graph, not by our Make: true when it is this
		// game's own repeat of one we made (within DOUBLE_WINDOW, no effect waiting for it), which is then not sent. Each
		// make holds back one repeat (counted as doubled).
		[[nodiscard]] bool Repeat(std::uint32_t a_ref, std::string_view a_event, Clock::time_point a_at)
		{
			const bool awaited = std::ranges::any_of(pending, [&](const Pending& a_p) { return a_p.make.effect.what == UseEffect::kAnim && a_p.make.effect.ref == a_ref && a_p.make.effect.event == a_event; });
			if (awaited) {
				return false;
			}
			const auto made = std::ranges::find_if(madeEvents, [&](const Event& a_e) { return !a_e.used && a_e.ref == a_ref && a_e.event == a_event && a_at >= a_e.at && a_at - a_e.at <= DOUBLE_WINDOW; });
			if (made == madeEvents.end()) {
				return false;
			}
			made->used = true;
			++doubled;
			return true;
		}

		// An animation event played here on a reference (its graph took it), not by our Make: what matches an effect.
		void Played(std::uint32_t a_ref, std::string_view a_event, Clock::time_point a_at)
		{
			if (own.size() >= MAX_OWN) {
				own.erase(own.begin());
			}
			own.push_back({ a_ref, std::string{ a_event }, a_at, false });
		}

		// Both at once: a repeat is held back (true), anything else is played.
		bool Own(std::uint32_t a_ref, std::string_view a_event, Clock::time_point a_at)
		{
			if (Repeat(a_ref, a_event, a_at)) {
				return true;
			}
			Played(a_ref, a_event, a_at);
			return false;
		}

		// Our player used a mechanism: what is sent after it is our player's doing, never a repeat to hold back.
		void OurUse() { madeEvents.clear(); }

		// Due now, in the order they happened: the animations no event of ours matched, and every enable and disable.
		[[nodiscard]] std::vector<Make> Due(Clock::time_point a_now)
		{
			std::erase_if(own, [&](const Event& a_e) { return a_now - a_e.at > OWN_KEEP; });
			std::erase_if(madeEvents, [&](const Event& a_e) { return a_now - a_e.at > DOUBLE_WINDOW; });
			std::erase_if(uses, [&](const Use& a_use) { return a_now - a_use.at > USE_KEEP; });
			const auto due = std::ranges::stable_partition(pending, [&](const Pending& a_p) { return a_p.due > a_now; });
			std::vector<Pending> ready(due.begin(), due.end());
			pending.erase(due.begin(), due.end());
			std::ranges::stable_sort(ready, [](const Pending& a_l, const Pending& a_r) { return a_l.base + std::chrono::milliseconds(a_l.make.effect.atMs) < a_r.base + std::chrono::milliseconds(a_r.make.effect.atMs); });
			std::vector<Make> out;
			for (auto& p : ready) {
				if (p.make.effect.what == UseEffect::kAnim) {
					const auto match = std::ranges::find_if(own, [&](const Event& a_e) {
						return !a_e.used && a_e.ref == p.make.effect.ref && a_e.event == p.make.effect.event && a_e.at + OWN_SLACK >= p.base;
					});
					if (match != own.end()) {
						match->used = true;
						++matched;
						done.push_back(std::move(p.make.effect));
						continue;
					}
				}
				++toMake;
				out.push_back(std::move(p.make));
			}
			return out;
		}

		// The effects found due and matched since the last call: this game's own run did them.
		[[nodiscard]] std::vector<UseEffect> TakeMatched() { return std::exchange(done, {}); }

		// Whether an effect on that reference waits: a kept word on it is older, or says the same, so it waits too.
		[[nodiscard]] bool Awaits(std::uint32_t a_ref) const
		{
			return std::ranges::any_of(pending, [&](const Pending& a_p) { return a_p.make.effect.ref == a_ref; });
		}

		// We are playing this animation (a Make; said before it is sent, so a repeat racing it is caught): one this game
		// itself sends after it, within DOUBLE_WINDOW and with no effect waiting for it, is a repeat (Repeat).
		void Made(std::uint32_t a_ref, std::string_view a_event, Clock::time_point a_now)
		{
			if (madeEvents.size() >= MAX_OWN) {
				madeEvents.erase(madeEvents.begin());
			}
			madeEvents.push_back({ a_ref, std::string{ a_event }, a_now, false });
		}

		// ... and its graph did not take it: nothing played, so no repeat of it is held back.
		void Unmade(std::uint32_t a_ref, std::string_view a_event)
		{
			for (auto it = madeEvents.end(); it != madeEvents.begin();) {
				--it;
				if (!it->used && it->ref == a_ref && it->event == a_event) {
					madeEvents.erase(it);
					return;
				}
			}
		}

		// Whether animation events played here are worth reading now: a friend's use was heard lately, an effect waits, or
		// one was made lately.
		[[nodiscard]] bool Listening(Clock::time_point a_now) const
		{
			return !pending.empty() || !madeEvents.empty() ||
			       std::ranges::any_of(uses, [&](const Use& a_use) { return a_now - a_use.at < WATCH_FOR + MATCH_WAIT + std::chrono::seconds(5); });
		}

		[[nodiscard]] std::size_t Waiting() const { return pending.size(); }

		void Clear()
		{
			uses.clear();
			pending.clear();
			own.clear();
			madeEvents.clear();
			done.clear();
		}

		std::uint64_t heard = 0;    // effects heard
		std::uint64_t matched = 0;  // ... done here already by our own run of the use
		std::uint64_t toMake = 0;   // ... handed to the game to make
		std::uint64_t doubled = 0;  // animations made here, then sent again by our own run: held back (Repeat)
		std::uint64_t cut = 0;      // past MAX_PENDING_EFFECTS

	private:
		struct Use
		{
			std::uint32_t     player = 0;
			std::uint32_t     seq = 0;
			Clock::time_point at{};
			bool              madeHere = false;
		};
		struct Pending
		{
			Make              make;
			Clock::time_point base{};
			Clock::time_point due{};
		};
		struct Event
		{
			std::uint32_t     ref = 0;
			std::string       event;
			Clock::time_point at{};
			bool              used = false;
		};
		std::vector<Use>     uses;
		std::vector<Pending> pending;
		std::vector<Event>   own;
		std::vector<Event>   madeEvents;
		std::vector<UseEffect> done;  // matched, not taken yet
	};

	// ---- the kept pieces, followed ---------------------------------------------------------------------------------

	inline constexpr auto PIECE_SETTLE = std::chrono::seconds(5);  // a piece's own script may pose it again as it loads
	inline constexpr auto PIECE_SAY_EVERY = std::chrono::seconds(2);
	inline constexpr auto PIECE_SAY_MOST = std::chrono::seconds(30);  // a change waits no longer than this for friends' uses to settle
	inline constexpr auto OWN_CHANGE = std::chrono::seconds(5);
	inline constexpr auto PIECE_FLIP_SPAN = std::chrono::minutes(1);
	inline constexpr std::size_t PIECE_FLIPS = 3;

	// Whether an animation a kept piece played later in a friend's game is to be made here. Not on a piece loaded here whose last
	// animation happened here too (a_lived, PieceWatch::Lived): its script plays the later one itself. One that came in only
	// after the use has its pose from a word, and no script here to end it. An older one that waits still is replaced.
	[[nodiscard]] constexpr bool TakesFollowed(bool a_loaded, bool a_olderWaits, bool a_lived) { return !a_loaded || a_olderWaits || !a_lived; }

	// The pieces a use once switched or moved, while they are loaded here: whatever changes one later (a timer of its script, a
	// quest, the console) is the last word on it too. Read again every scan; a piece not read in a scan is not loaded any more.
	class PieceWatch
	{
	public:
		void Begin() { ++generation; }

		// Whether a_ref changed: since the scan before, or, first read, from what this world's record has (a_kept; kUnknown when
		// it doesn't say, or can't be trusted to).
		bool Read(std::uint32_t a_ref, bool a_disabled, std::uint8_t a_kept, Clock::time_point a_now)
		{
			const auto [it, added] = last.try_emplace(a_ref, Entry{ a_disabled, generation, a_now });
			const bool before = added ? a_kept == Protocol::UseMark::kDisabled : it->second.disabled;
			it->second.disabled = a_disabled;
			it->second.generation = generation;
			return (!added || a_kept != Protocol::UseMark::kUnknown) && before != a_disabled;
		}
		void End()
		{
			std::erase_if(last, [&](const auto& a_e) {
				if (a_e.second.generation == generation) {
					return false;
				}
				lived.erase(a_e.first);
				return true;
			});
		}

		// Made so here, or said already: no change of the piece's own.
		void Set(const Protocol::UseMark& a_mark)
		{
			if (const auto it = last.find(a_mark.ref); it != last.end() && a_mark.on != Protocol::UseMark::kUnknown) {
				it->second.disabled = a_mark.on == Protocol::UseMark::kDisabled;
			}
		}

		// The session's word on it made here just now (or found so): what its script does to that at once is no news in a
		// friend's game (MaySay).
		void Made(const Protocol::UseMark& a_mark, Clock::time_point a_now)
		{
			Set(a_mark);
			if (const auto it = last.find(a_mark.ref); it != last.end() && a_mark.on != Protocol::UseMark::kUnknown) {
				it->second.made = a_now;
			}
		}

		// An animation of it happened here, by a use or its own script, not by a word made: until it is not loaded any more.
		void Live(std::uint32_t a_ref) { lived.insert(a_ref); }
		[[nodiscard]] bool Lived(std::uint32_t a_ref) const { return lived.contains(a_ref); }

		// Whether a switching of it seen now is said to the session. In a friend's game a script may switch a piece by that
		// player's own quests as it loads, or right after the session's word: that is their game's alone. The host's counts.
		[[nodiscard]] bool MaySay(std::uint32_t a_ref, bool a_host, Clock::time_point a_now) const
		{
			const auto it = last.find(a_ref);
			return a_host || (Settled(a_ref, a_now) && (!it->second.made || a_now - *it->second.made >= PIECE_SETTLE));
		}

		// Whether an animation it plays now is news: not while it is loading.
		[[nodiscard]] bool Settled(std::uint32_t a_ref, Clock::time_point a_now) const
		{
			const auto it = last.find(a_ref);
			return it != last.end() && a_now - it->second.since >= PIECE_SETTLE;
		}

		void Clear()
		{
			last.clear();
			lived.clear();
		}

	private:
		struct Entry
		{
			bool              disabled = false;
			std::uint64_t     generation = 0;
			Clock::time_point since{};
			std::optional<Clock::time_point> made;
		};
		std::unordered_map<std::uint32_t, Entry> last;
		std::unordered_set<std::uint32_t>        lived;
		std::uint64_t                            generation = 0;
	};

	// Two games whose scripts want a piece otherwise would switch it back and forth for ever: past PIECE_FLIPS opposite
	// switchings within PIECE_FLIP_SPAN, the session's words and its own changes alike, a game says it no more until it has
	// come to rest. The host's game says then how it is in its world, once for a piece (Rested).
	class PieceFlips
	{
	public:
		enum class By : std::uint8_t
		{
			kWord,  // the session's word on it, made here
			kSelf,  // its own change
		};
		// It was switched here now. a_friendsUse: while a friend's use is being made here, which may switch it to and fro: not
		// counted. Whether a change of its own may be said.
		bool Note(std::uint32_t a_ref, bool a_disabled, By a_by, bool a_friendsUse, Clock::time_point a_now)
		{
			std::erase_if(pieces, [&](const auto& a_e) { return !a_e.second.unsaid && a_now - a_e.second.last >= PIECE_FLIP_SPAN; });
			const auto [it, added] = pieces.try_emplace(a_ref, Entry{ .disabled = a_disabled });
			auto& piece = it->second;
			std::erase_if(piece.flips, [&](Clock::time_point a_at) { return a_now - a_at >= PIECE_FLIP_SPAN; });
			if (std::exchange(piece.disabled, a_disabled) != a_disabled && !a_friendsUse) {
				piece.flips.push_back(a_now);
			}
			piece.last = a_now;
			const bool may = piece.flips.size() <= PIECE_FLIPS;
			piece.unsaid = a_by == By::kSelf && !may;
			return may;
		}
		// A use did it, here or owed to our world yet: its word is the session's newest, so nothing is left to be said.
		void Used(std::uint32_t a_ref)
		{
			if (const auto it = pieces.find(a_ref); it != pieces.end()) {
				it->second.unsaid = false;
			}
		}
		// The pieces at rest whose last change was not said, and whether each is disabled: once for each piece. a_waits: whether
		// a switching of it waits to be made here: that word is newer than how it stands, which is not said then.
		template <class Waits>
		[[nodiscard]] std::vector<std::pair<std::uint32_t, bool>> Rested(Clock::time_point a_now, Waits&& a_waits)
		{
			std::vector<std::pair<std::uint32_t, bool>> out;
			for (auto& [ref, piece] : pieces) {
				if (piece.unsaid && a_now - piece.last >= PIECE_FLIP_SPAN) {
					piece.unsaid = false;
					if (!a_waits(ref) && rested.insert(ref).second) {
						out.emplace_back(ref, piece.disabled);
					}
				}
			}
			return out;
		}
		// Whether to log that it isn't said: once for a piece.
		bool Log(std::uint32_t a_ref) { return logged.insert(a_ref).second; }
		void Clear()
		{
			pieces.clear();
			logged.clear();
			rested.clear();
		}

	private:
		struct Entry
		{
			bool                           disabled = false;
			bool                           unsaid = false;
			Clock::time_point              last{};
			std::vector<Clock::time_point> flips;
		};
		std::unordered_map<std::uint32_t, Entry> pieces;
		std::unordered_set<std::uint32_t>        logged;
		std::unordered_set<std::uint32_t>        rested;
	};

	// What followed pieces came to, to be said: the newest of each piece's parts, together every PIECE_SAY_EVERY, and not while
	// a friend's use is being made here (its user's game says what it did).
	class PieceSays
	{
	public:
		void Add(UseEffect a_effect, Clock::time_point a_now)
		{
			Drop(Protocol::MarkOf(a_effect));
			since = waiting.empty() ? a_now : since;
			a_effect.atMs = 0;
			waiting.push_back(std::move(a_effect));
		}

		// Those parts were made or said otherwise since: nothing of them is to be said any more.
		void Drop(const Protocol::UseMark& a_parts)
		{
			std::erase_if(waiting, [&](const UseEffect& a_e) {
				return a_e.ref == a_parts.ref && (a_e.what == UseEffect::kAnim ? !a_parts.event.empty() : a_parts.on != Protocol::UseMark::kUnknown);
			});
		}

		// a_mark without the parts that wait here: the session's word on them is older.
		[[nodiscard]] Protocol::UseMark Without(Protocol::UseMark a_mark) const
		{
			for (const auto& effect : waiting) {
				if (effect.ref == a_mark.ref) {
					a_mark = Protocol::WithoutUseMark(std::move(a_mark), Protocol::MarkOf(effect));
				}
			}
			return a_mark;
		}

		[[nodiscard]] std::vector<Protocol::UseEffects> Due(bool a_friendsUse, Clock::time_point a_now)
		{
			std::vector<Protocol::UseEffects> out;
			if (waiting.empty() || a_now - since < (a_friendsUse ? Clock::duration{ PIECE_SAY_MOST } : Clock::duration{ PIECE_SAY_EVERY })) {
				return out;
			}
			for (auto& effect : std::exchange(waiting, {})) {
				if (out.empty() || out.back().effects.size() >= Protocol::MAX_USE_EFFECTS) {
					out.emplace_back();
				}
				out.back().effects.push_back(std::move(effect));
			}
			return out;
		}

		void Clear() { waiting.clear(); }

	private:
		std::vector<UseEffect> waiting;
		Clock::time_point      since{};
	};

	// The parts of pieces our player's own uses changed just now: a kept word that comes meanwhile was sent before it.
	class OwnChanges
	{
	public:
		void Note(const Protocol::UseMark& a_mark, Clock::time_point a_now)
		{
			std::erase_if(changes, [&](const auto& a_c) { return a_now - a_c.second >= OWN_CHANGE; });
			changes.emplace_back(a_mark, a_now);
		}
		// a_mark without them.
		[[nodiscard]] Protocol::UseMark Without(Protocol::UseMark a_mark, Clock::time_point a_now) const
		{
			for (const auto& [mark, at] : changes) {
				if (mark.ref == a_mark.ref && a_now - at < OWN_CHANGE) {
					a_mark = Protocol::WithoutUseMark(std::move(a_mark), mark);
				}
			}
			return a_mark;
		}
		void Clear() { changes.clear(); }

	private:
		std::vector<std::pair<Protocol::UseMark, Clock::time_point>> changes;
	};

	// Animations a piece's graph did not take: tried again a few times while the piece is loaded, then kept for its next loading.
	class RefusedPlays
	{
	public:
		static constexpr int  TRIES = 5;
		static constexpr auto EVERY = std::chrono::seconds(2);

		[[nodiscard]] bool May(std::uint32_t a_ref, Clock::time_point a_now) const
		{
			const auto it = refused.find(a_ref);
			return it == refused.end() || (it->second.times < TRIES && a_now - it->second.at >= EVERY);
		}
		// How many times by now.
		int Refused(std::uint32_t a_ref, Clock::time_point a_now)
		{
			auto& entry = refused[a_ref];
			entry.at = a_now;
			return ++entry.times;
		}
		// It played, or is not loaded any more.
		void Over(std::uint32_t a_ref) { refused.erase(a_ref); }
		void Clear() { refused.clear(); }

	private:
		struct Entry
		{
			int               times = 0;
			Clock::time_point at{};
		};
		std::unordered_map<std::uint32_t, Entry> refused;
	};

	// The last animation events read here (the dev command `anims`), whoever played them: ours made for a friend marked.
	inline constexpr std::size_t ANIM_RING = 64;

	class AnimRing
	{
	public:
		struct Entry
		{
			std::uint32_t     ref = 0;
			std::string       event;
			bool              made = false;
			Clock::time_point at{};
		};

		void Add(std::uint32_t a_ref, std::string_view a_event, bool a_made, Clock::time_point a_at)
		{
			if (ring.size() >= ANIM_RING) {
				ring.erase(ring.begin());
			}
			ring.push_back({ a_ref, std::string{ a_event }, a_made, a_at });
			++total;
		}

		// That reference's entries, oldest first.
		[[nodiscard]] std::vector<Entry> Of(std::uint32_t a_ref) const
		{
			std::vector<Entry> out;
			std::ranges::copy_if(ring, std::back_inserter(out), [&](const Entry& a_e) { return a_e.ref == a_ref; });
			return out;
		}

		void Clear() { ring.clear(); }

		std::uint64_t total = 0;

	private:
		std::vector<Entry> ring;
	};
}
