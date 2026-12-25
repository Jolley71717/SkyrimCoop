#pragma once

#include "Protocol.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <set>
#include <utility>

// A player's own horse in a session (docs/DESIGN.md, "Your own horse"): which are ours, what becomes of our own reference
// while a friend's horse is the same one, and how a friend's is borrowed and given back. The server says whose each is and who
// has it (common/HorseBook.h). No game here: tests/HorseTests.cpp.
namespace HorseRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// ---- which are ours ----

	struct Facts
	{
		bool mount = false;       // of a race that can be ridden, and no dragon
		bool dead = false;
		bool commanded = false;   // a summon (Arvak): its caster's as any summon is
		bool raised = false;      // up as a spell's thrall, its body all the same
		bool borrowed = false;    // a friend's, that we show or ride
		bool gone = false;        // disabled or deleted: not there yet, or no longer
		bool ownerUs = false;     // the reference's owner is our player or their faction: bought at a stable, Frost once he is ours
		bool horseFaction = false;  // in the game's own faction for the player's horses: a homestead's, a tamed one
		bool given = false;       // one a quest gives that has no mark at all, known by its reference: Shadowmere
		bool ownerOther = false;  // somebody else owns it: a stable's, a guard's; stolen when ridden
		bool lastRidden = false;  // the engine's own "last ridden mount" of our player; alone no mark of an owner's
	};

	// No one mark covers them all, so any does. To have ridden one is none: horses nobody owns stand about the world (hunters',
	// Karliah's, at camps), and one ride must not take such a one out of the world everybody shares (InUse). A stolen one is never
	// ours either. A dead one is none for now: Shadowmere, back up after her days, is ours again.
	[[nodiscard]] constexpr bool Ours(const Facts& a_facts)
	{
		if (!a_facts.mount || a_facts.dead || a_facts.gone || a_facts.commanded || a_facts.borrowed) {
			return false;
		}
		return a_facts.ownerUs || (!a_facts.ownerOther && (a_facts.horseFaction || a_facts.given));
	}

	// Whether the session names it with our player as its owner: any of theirs, a body too, lying or raised, so its death is told of that horse and
	// not of the same reference in everybody's world.
	[[nodiscard]] constexpr bool Named(Facts a_facts)
	{
		a_facts.dead = false;
		a_facts.commanded = a_facts.commanded && !a_facts.raised;
		return Ours(a_facts);
	}

	// The horse our player rides or rode last, but the world's: it goes along on their fast travel, as the engine has it, and is
	// run and copied as any NPC of the load order.
	[[nodiscard]] constexpr bool InUse(const Facts& a_facts) { return a_facts.mount && a_facts.lastRidden && !a_facts.gone && !Ours(a_facts); }

	// ---- our own reference of a horse ----

	// What the session makes of a load-order horse of our world.
	enum class Shown
	{
		kWorld,  // nobody's: run and copied as any NPC of the load order
		kOurs,   // our player's: said to the others as ours, whatever the same reference is in their worlds
		kUnseen, // out of sight where it stands (OutOfSight.h: nothing of it is in a save), so it isn't there twice
	};
	struct RefFacts
	{
		bool ours = false;
		bool lent = false;        // ours, and a friend rides it
		bool friendsNear = false; // not ours, but a friend's in their world, and the copy that shows theirs is near
		bool free = true;         // nothing holds it: our player on it, a talk, a scene
		bool needed = false;      // a quest of ours has our player after it (QuestWants)
	};
	// Asked again all the while: what comes to hold it brings it back in sight at once.
	[[nodiscard]] constexpr Shown ShownAs(const RefFacts& a_facts)
	{
		if (a_facts.ours) {
			return a_facts.lent ? Shown::kUnseen : Shown::kOurs;
		}
		return a_facts.friendsNear && a_facts.free && !a_facts.needed ? Shown::kUnseen : Shown::kWorld;
	}

	// Whether an objective in this state (0 to 5, the engine's own) is one our player is after: shown (1), so neither completed nor
	// failed, shown or not. The three houses' quests run on for good with all of theirs completed.
	[[nodiscard]] constexpr bool ObjectiveOpen(int a_state) { return a_state == 1; }

	// A quest that holds the horse in an alias. That alone says nothing: the stables' own quest holds every horse for sale, and the
	// latest one bought.
	struct QuestFacts
	{
		bool running = false;
		bool objective = false;    // one of its objectives is open (ObjectiveOpen)
		bool questObject = false;  // the alias is marked a quest object
	};
	[[nodiscard]] constexpr bool QuestWants(const QuestFacts& a_facts) { return a_facts.running && (a_facts.objective || a_facts.questObject); }

	// ---- lent out ----

	// What becomes here of the copy of a friend's own horse, by who has borrowed it (0: nobody). The borrower's game says the
	// one they ride as its own; the copy of the horse at home would stand beside it.
	enum class CopyIs
	{
		kShown,
		kHeld,  // lent to us: neither placed nor taken away, the answer to our asking takes it up
		kGone,  // at once, whatever its owner's game still says of it
	};
	[[nodiscard]] constexpr CopyIs CopyWhile(std::uint32_t a_by, std::uint32_t a_us)
	{
		return a_by == 0 ? CopyIs::kShown : a_by == a_us ? CopyIs::kHeld : CopyIs::kGone;
	}

	// ---- back to its owner ----

	inline constexpr auto LEFT_KNOWN = 5s;  // where the friend's copy stood last is where they left it only so long

	inline constexpr float NEAR_OWNER = 4096.0f;  // a cell: a call away

	struct BackFacts
	{
		std::optional<float> leftFrom;     // how far from us the friend got off; none: in another place than ours
		std::optional<float> standsFrom;   // how far from us ours stands, out of sight all the while; none: in another place than ours
		bool                 lastRidden = false;  // it is the horse that goes with us (we have ridden no other since)
		bool                 outdoors = false;    // our player is where a horse can be
		bool                 held = false;        // a quest or a scene of ours has it, or somebody is on it: never moved
	};
	enum class Back
	{
		kStays,      // where it stood all along
		kWhereLeft,  // where the friend got off, close by us
		kToUs,       // to our side: we went on without it while it was lent
	};
	// Never far from us by a friend's ride, so no save of ours has it lost: moved only to a place near us, or not at all. And only within
	// the worldspace it stands in: a walled city is one of its own, and our fast travel leaves a horse behind that stands in another
	// than where we start and arrive (+744600).
	[[nodiscard]] constexpr Back GoesBack(const BackFacts& a_facts)
	{
		if (a_facts.held || !a_facts.standsFrom) {
			return Back::kStays;
		}
		if (a_facts.outdoors && a_facts.leftFrom && *a_facts.leftFrom <= NEAR_OWNER) {
			return Back::kWhereLeft;
		}
		const bool here = *a_facts.standsFrom <= NEAR_OWNER;
		return a_facts.outdoors && a_facts.lastRidden && !here ? Back::kToUs : Back::kStays;
	}

	// Whether a_z is a height a horse can be put down at: by the land there. A friend who fell through the world leaves the copy far
	// below it; on a bridge or in deep water the land is no guide, and it isn't put there either.
	inline constexpr float BY_LAND = 200.0f;
	[[nodiscard]] constexpr bool ByLand(float a_z, std::optional<float> a_land)
	{
		return a_land && a_z - *a_land <= BY_LAND && *a_land - a_z <= BY_LAND;
	}

	// The book's word that ours are lent, once our player loaded another world: a number of ours may be another horse there. Not
	// believed until the book has said it free since, which it does as it hears of the load.
	class OldLoans
	{
	public:
		void Loaded(std::set<std::uint32_t> a_lent) { old.merge(a_lent); }
		// Each time the book is heard, with those of ours it has lent.
		void Heard(const std::set<std::uint32_t>& a_lent)
		{
			std::erase_if(old, [&](std::uint32_t a_id) { return !a_lent.contains(a_id); });
		}
		[[nodiscard]] bool Has(std::uint32_t a_id) const { return old.contains(a_id); }
		void               Forget() { old.clear(); }

	private:
		std::set<std::uint32_t> old;
	};

	// ---- borrowing ----

	// The one friend's horse our player asked for or rides. The copy that shows it here becomes our player's mount, said to the
	// others as any made mount of ours; its owner's own is out of sight in their world for so long.
	class Loan
	{
	public:
		static constexpr auto ANSWER_WAIT = 5s;   // for the server's word
		static constexpr auto GET_ON_WAIT = 15s;  // from its yes until the engine has us in the saddle
		static constexpr auto OFF_FOR = 3s;       // on foot this long is off for good: not a fall and up again

		enum class State
		{
			kNone,
			kAsked,
			kGettingOn,
			kRiding,
		};
		enum class Do
		{
			kNothing,
			kGetOn,     // the engine's own way onto it, now
			kGiveBack,  // say so, and take our copy away
		};
		struct See
		{
			bool on = false;       // the engine has our player on it, or getting on or off it
			bool there = true;     // the copy is in our world, alive
		};

		// Our player pressed a friend's horse. Whether to ask the server.
		bool Press(const Protocol::NpcKey& a_horse, Clock::time_point a_now)
		{
			if (state != State::kNone) {
				return false;
			}
			state = State::kAsked;
			horse = a_horse;
			since = a_now;
			return true;
		}

		// The server's answer about a_horse. A yes that comes too late is given back: our player walked on. One about another
		// than we asked for since is given back only once the later answer is no: a yes to that one took its place at the server.
		Do Answered(const Protocol::NpcKey& a_horse, bool a_lent, Clock::time_point a_now)
		{
			if (state != State::kAsked) {
				return a_lent && state == State::kNone ? Do::kGiveBack : Do::kNothing;
			}
			if (a_horse != horse) {
				late = late || a_lent;
				return Do::kNothing;
			}
			const bool owed = std::exchange(late, false);
			state = a_lent ? State::kGettingOn : State::kNone;
			since = a_now;
			return a_lent ? Do::kGetOn : owed ? Do::kGiveBack : Do::kNothing;
		}

		// The server's word that the loan of a_horse is over: its owner's game has it no more, or another world. Whether our
		// player is to get off, and our copy to go; there is nothing to give back.
		bool Ended(const Protocol::NpcKey& a_horse)
		{
			if (a_horse != horse || (state != State::kGettingOn && state != State::kRiding)) {
				return false;
			}
			state = State::kNone;
			return true;
		}

		// Once a tick.
		Do Tick(const See& a_see, Clock::time_point a_now)
		{
			switch (state) {
			case State::kNone:
				return Do::kNothing;
			case State::kAsked:
				if (a_now - since >= ANSWER_WAIT) {
					state = State::kNone;
					return std::exchange(late, false) ? Do::kGiveBack : Do::kNothing;
				}
				return Do::kNothing;
			case State::kGettingOn:
			case State::kRiding:
				break;
			}
			if (a_see.there && a_see.on) {
				state = State::kRiding;
				since = a_now;
				return Do::kNothing;
			}
			const Clock::duration wait = state == State::kRiding ? Clock::duration{ OFF_FOR } : Clock::duration{ GET_ON_WAIT };
			if (a_see.there && a_now - since < wait) {
				return Do::kNothing;
			}
			state = State::kNone;
			return Do::kGiveBack;
		}

		// Our world goes (a load, the session's end). Whether there is something to give back.
		bool Drop()
		{
			const bool had = state == State::kGettingOn || state == State::kRiding;
			state = State::kNone;
			return std::exchange(late, false) || had;
		}

		[[nodiscard]] State                   Now() const { return state; }
		[[nodiscard]] const Protocol::NpcKey& Horse() const { return horse; }

	private:
		State             state = State::kNone;
		Protocol::NpcKey  horse;
		bool              late = false;  // a yes for one before it came meanwhile: we have that one
		Clock::time_point since{};
	};

	// Our player's getting onto the lent horse: a moment after our copy is let go of (its graph is sent to its default state first),
	// and again when it didn't take, only from beside it: they may have walked on.
	class GetOn
	{
	public:
		static constexpr auto  FIRST = 300ms;
		static constexpr auto  AGAIN = 2s;
		static constexpr int   TRIES = 3;
		static constexpr float REACH = 400.0f;

		void Begin(Clock::time_point a_now)
		{
			next = a_now + FIRST;
			tries = 0;
		}
		// Once a tick while the loan waits for it. Whether to have the engine do it now.
		bool Tick(float a_distance, bool a_busy, Clock::time_point a_now)
		{
			if (tries >= TRIES || a_now < next || a_busy || !(a_distance <= REACH)) {
				return false;
			}
			next = a_now + AGAIN;
			++tries;
			return true;
		}
		[[nodiscard]] int Tries() const { return tries; }

	private:
		Clock::time_point next{};
		int               tries = 0;
	};

	// The engine keeps one "last ridden mount" of our player, and takes that one along on a fast travel. A borrowed horse becomes
	// it, so our own would be left behind on the next trip: what it was before is kept and given back with the loan.
	class LastMount
	{
	public:
		void Borrowed(std::uint32_t a_before)
		{
			if (!before) {  // a second one borrowed right after the first: ours is still the one before both
				before = a_before;
			}
		}
		// What to set it to, if anything. a_now: what it is; a_borrowed: the copy given back. Another since: our player's choice.
		[[nodiscard]] std::optional<std::uint32_t> Returned(std::uint32_t a_now, std::uint32_t a_borrowed)
		{
			const auto was = before;
			before.reset();
			return was && a_now == a_borrowed ? was : std::nullopt;
		}
		// Around a save, which has no copy in it: what it is to be while the save is written, and what after. None: as it is.
		[[nodiscard]] std::optional<std::uint32_t> ForSave(std::uint32_t a_now, std::uint32_t a_borrowed) const
		{
			return before && a_borrowed != 0 && a_now == a_borrowed ? before : std::nullopt;
		}
		[[nodiscard]] std::optional<std::uint32_t> AfterSave(std::uint32_t a_now, std::uint32_t a_borrowed) const
		{
			return before && a_borrowed != 0 && a_now == *before ? std::optional{ a_borrowed } : std::nullopt;
		}
		[[nodiscard]] std::optional<std::uint32_t> Before() const { return before; }
		void Forget() { before.reset(); }

	private:
		std::optional<std::uint32_t> before;
	};

	// The owner's side of the same: their own trips take their last ridden horse along from any distance, so while a friend has it
	// it is not that one. It is again after the loan, and in every save. Each: what to set it to, if anything (0: none).
	class SetAside
	{
	public:
		// Once a tick. a_now: the last ridden one; a_borrowed: a friend's that our player has (0: none), which is no choice of
		// theirs over ours: LastMount has ours meanwhile; a_lent: whether a horse is with a friend.
		template <class Lent>
		[[nodiscard]] std::optional<std::uint32_t> Tick(std::uint32_t a_now, std::uint32_t a_borrowed, Lent&& a_lent)
		{
			if (a_now != 0 && a_now == a_borrowed) {
				return std::nullopt;
			}
			if (a_now != 0) {
				aside = a_lent(a_now) ? a_now : 0;  // (another one ridden since: our player's choice)
				return aside != 0 ? std::optional{ 0u } : std::nullopt;
			}
			if (aside != 0 && !a_lent(aside)) {
				return std::exchange(aside, 0);
			}
			return std::nullopt;
		}
		// Before a save, and before the session's end; the next tick sets it aside again.
		[[nodiscard]] std::optional<std::uint32_t> ForSave(std::uint32_t a_now) const
		{
			return a_now == 0 && aside != 0 ? std::optional{ aside } : std::nullopt;
		}
		[[nodiscard]] std::uint32_t Aside() const { return aside; }
		void Forget() { aside = 0; }

	private:
		std::uint32_t aside = 0;
	};

	// ---- the press ----

	struct PressFacts
	{
		bool friends = false;  // a copy of a friend's own horse
		bool dead = false;
		bool ridden = false;   // somebody is on it here
		bool busy = false;     // our player sits, rides, or is in a scene or a pair
	};
	enum class Press
	{
		kEngine,   // none of ours: the engine's own way with it
		kAsk,
		kNothing,  // swallowed
	};
	[[nodiscard]] constexpr Press OnPress(const PressFacts& a_facts)
	{
		if (!a_facts.friends || a_facts.dead) {
			return Press::kEngine;
		}
		return a_facts.ridden || a_facts.busy ? Press::kNothing : Press::kAsk;
	}

	// ---- after a load ----

	// A save made on a friend's horse lacks it, and the engine lets the ride go at the load. Should it not, our player sits on nothing
	// and can't move: they are got up, once, when it has been so for a while with the world up.
	class SitsOnNothing
	{
	public:
		static constexpr auto FOR = 2s;

		struct See
		{
			bool sitting = false;    // the engine has our player sitting or riding, or on their way
			bool mount = false;      // ... on a mount that is there
			bool furniture = false;  // ... on a piece of furniture
		};
		void Loaded()
		{
			watches = true;
			since.reset();
		}
		// Once a tick with the world up. Whether to get them up now.
		bool Tick(const See& a_see, Clock::time_point a_now)
		{
			if (!watches) {
				return false;
			}
			if (!a_see.sitting || a_see.mount || a_see.furniture) {
				watches = false;  // as the save should have them
				return false;
			}
			since = since.value_or(a_now);
			if (a_now - *since < FOR) {
				return false;
			}
			watches = false;
			return true;
		}

	private:
		bool                             watches = false;
		std::optional<Clock::time_point> since;
	};
}
