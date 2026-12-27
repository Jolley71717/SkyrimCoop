#pragma once

#include "Protocol.h"
#include "game/QuestRules.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

// Gifts of a quest's objects (docs/DESIGN.md, "Gifts of a quest's objects"), the rules, free of the game:
// tests/GiftTests.cpp; what reads and changes the game is src/game/QuestGifts.cpp.
//
// A stage's own fragment runs in every game, and gives every player what it gives. An altar, a pedestal or a trigger runs
// its script only in the game of the player who used it: it gives that player the thing, and sets the stage that spends the
// object in every game. So a script's run (one stack of the script engine) begun by an object's own event, that gives our
// player a thing and sets a stage, is a gift of that stage, and each other player gets theirs as the stage is made there.
namespace GiftRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;
	using Protocol::QuestGift;

	// ---- the game of the player who used it: which stage a thing came with ---------------------------------------------

	inline constexpr auto        STACK_KEEP = 2min;  // a script's run that waited longer between the two is not one gesture
	inline constexpr std::size_t MAX_STACKS = 64;

	// More of the same thing in one run (three soaked taproots, one call each) is one gift of so many. A reference with an ID
	// of a plugin's is a thing of its own.
	[[nodiscard]] constexpr bool SameKind(const QuestGift& a_a, const QuestGift& a_b)
	{
		return a_a.placed == 0 && a_b.placed == 0 && a_a.itemId == a_b.itemId && a_a.giver == a_b.giver && a_a.flags == a_b.flags;
	}

	// What a talk teaches is a gift as well: the run begun by a line that teaches our player a word of power or a spell runs in
	// the game of the player who talks alone, and the stage it sets in every game. The item is the word or the spell; of a word
	// the count says how far it was taught.
	inline constexpr std::uint32_t WORD_KNOWN = 1;     // Game.TeachWord
	inline constexpr std::uint32_t WORD_UNLOCKED = 2;  // ... and Game.UnlockWord: no dragon soul is asked for it

	[[nodiscard]] constexpr bool WordHad(std::uint32_t a_taught, bool a_known, bool a_unlocked) { return a_known && (a_unlocked || a_taught < WORD_UNLOCKED); }

	// Which spells a talk's teaching shares: one cast like any other, and a power (the Dark Brotherhood's reward), but not the
	// werewolf's: who has that chose it (Aela gives it in a talk too). No ability, disease or other kind: those make a player what
	// they are.
	inline constexpr std::uint32_t BEAST_POWER = 0x00092C48;
	[[nodiscard]] constexpr bool Teachable(std::uint32_t a_spell, bool a_ordinary, bool a_power) { return (a_ordinary || a_power) && a_spell != BEAST_POWER; }

	// How a second call for the same thing in one run counts.
	enum class More : std::uint8_t
	{
		kAdds,   // three taproots
		kLevel,  // a word taught, then unlocked: the further of the two
	};

	// The things and stages of the script runs under way. A thing goes with the last stage its run set before it, or with
	// the first one it sets after it.
	class Stacks
	{
	public:
		// What an object's script gave our player (a_gift without quest and stage). With a stage set before it: the gift, its
		// count that of the whole run so far.
		std::optional<QuestGift> Gave(std::uint32_t a_stack, QuestGift a_gift, Clock::time_point a_now, More a_more = More::kAdds)
		{
			auto& run = Run(a_stack, a_now);
			if (run.alone) {
				return std::nullopt;
			}
			auto& things = run.quest != 0 ? run.given : run.things;
			a_gift.questId = run.quest;
			a_gift.stage = run.stage;
			const auto say = [&] {
				if (run.quest == 0) {
					return std::optional<QuestGift>{};
				}
				Said(run, a_gift);
				return std::optional{ a_gift };
			};
			const auto it = std::ranges::find_if(things, [&](const QuestGift& a_g) { return SameKind(a_g, a_gift); });
			if (it != things.end()) {
				it->count = a_more == More::kLevel ? (std::max)(it->count, a_gift.count) : (std::min)(it->count + a_gift.count, Protocol::MAX_REWARD_COUNT);
				a_gift = *it;
			} else {
				things.push_back(a_gift);
			}
			return say();
		}

		// A thing the run put in the world was taken out of it again before its stage: only shown (the hammer laid on the
		// altar of "The Cursed Tribe" before Volendrung). True: it was one of the run's.
		bool TookAway(std::uint32_t a_stack, std::uint32_t a_placed)
		{
			const auto it = std::ranges::find(runs, a_stack, &One::stack);
			return a_placed != 0 && it != runs.end() && std::erase_if(it->things, [&](const QuestGift& a_g) { return a_g.placed == a_placed; }) != 0;
		}

		// A stage an object's script set: what its run gave before it.
		std::vector<QuestGift> Set(std::uint32_t a_stack, std::uint32_t a_quest, std::uint16_t a_stage, Clock::time_point a_now)
		{
			auto& run = Run(a_stack, a_now);
			run.quest = a_quest;
			run.stage = a_stage;
			auto out = std::exchange(run.things, {});
			for (auto& gift : out) {
				gift.questId = a_quest;
				gift.stage = a_stage;
				Said(run, gift);
			}
			run.given = out;
			return out;
		}

		// What the run teaches is our player's alone: it makes them another kind of being (a vampire's gift, taken in a talk), or
		// they pay for it (a College mage's spells, whose stage may come before the gold). What it taught already, to be taken back.
		std::vector<QuestGift> OursAlone(std::uint32_t a_stack, Clock::time_point a_now)
		{
			auto& run = Run(a_stack, a_now);
			run.alone = true;
			run.things.clear();
			run.given.clear();
			return std::exchange(run.said, {});
		}

		[[nodiscard]] std::size_t Size() const { return runs.size(); }
		void                      Clear() { runs.clear(); }

	private:
		struct One
		{
			std::uint32_t          stack = 0;
			std::uint32_t          quest = 0;  // the last stage it set
			std::uint16_t          stage = 0;
			std::vector<QuestGift> things;     // given, no stage set yet
			std::vector<QuestGift> given;      // ... with the last stage it set
			std::vector<QuestGift> said;       // ... with any stage it set
			bool                   alone = false;  // OursAlone
			Clock::time_point      last;
		};

		static void Said(One& a_run, const QuestGift& a_gift)
		{
			if (std::ranges::none_of(a_run.said, [&](const QuestGift& a_g) { return a_g.questId == a_gift.questId && a_g.stage == a_gift.stage && SameKind(a_g, a_gift); })) {
				a_run.said.push_back(a_gift);
			}
		}

		One& Run(std::uint32_t a_stack, Clock::time_point a_now)
		{
			std::erase_if(runs, [&](const One& a_r) { return a_now - a_r.last > STACK_KEEP; });
			auto it = std::ranges::find(runs, a_stack, &One::stack);
			if (it == runs.end()) {
				if (runs.size() >= MAX_STACKS) {
					runs.pop_front();
				}
				runs.push_back({ .stack = a_stack });
				it = runs.end() - 1;
			}
			it->last = a_now;
			return *it;
		}

		std::deque<One> runs;
	};

	// Our player's own, on their way to the session. One given after its run's stage waits a moment, as more of it may come.
	inline constexpr auto        MORE_WAIT = 1s;
	inline constexpr std::size_t MAX_TO_SAY = 256;
	class ToSay
	{
	public:
		void Add(const QuestGift& a_gift, Clock::time_point a_at);
		std::vector<QuestGift> Take(Clock::time_point a_now)
		{
			std::vector<QuestGift> out;
			std::erase_if(waits, [&](const auto& a_w) { return a_w.second <= a_now && (out.push_back(a_w.first), true); });
			return out;
		}
		void Drop(const QuestGift& a_gift);
		void Clear() { waits.clear(); }

	private:
		std::vector<std::pair<QuestGift, Clock::time_point>> waits;
	};

	// ---- every game: what our player has had --------------------------------------------------------------------------

	enum class From : std::uint8_t
	{
		kOurs = 0,     // our player used the object
		kSession = 1,  // given here for a friend's use
		kOwed = 2,     // a stage left out here owes it (QuestRules::STAGE_OWED)
	};
	inline constexpr std::uint8_t FROM_MAX = 2;

	struct Had
	{
		QuestGift    gift;
		From         from = From::kOurs;
		std::uint32_t instead = 0;    // kOwed: what is taken for it
		bool         waits = false;   // heard or owed, not given yet
		bool         due = false;     // ... and its stage was made (or left out) here
		bool operator==(const Had&) const = default;
	};

	[[nodiscard]] constexpr bool SameGift(const QuestGift& a_a, const QuestGift& a_b)
	{
		return a_a.questId == a_b.questId && a_a.stage == a_b.stage && a_a.itemId == a_b.itemId && a_a.placed == a_b.placed;
	}

	inline void ToSay::Add(const QuestGift& a_gift, Clock::time_point a_at)
	{
		if (const auto it = std::ranges::find_if(waits, [&](const auto& a_w) { return SameGift(a_w.first, a_gift); }); it != waits.end()) {
			*it = { a_gift, a_at };
		} else if (waits.size() < MAX_TO_SAY) {
			waits.push_back({ a_gift, a_at });
		}
	}

	inline void ToSay::Drop(const QuestGift& a_gift)
	{
		std::erase_if(waits, [&](const auto& a_w) { return SameGift(a_w.first, a_gift); });
	}

	// What the judgement of the session's word on a stage (QuestRules::Judge) means for the gifts that wait for it.
	enum class Word : std::uint8_t
	{
		kNothing,  // still to come, or not this game's: they wait (done here before: Judge below drops them)
		kHad,      // made here, or left out for good as our player was far away: theirs now
		kPassed,   // our world went past it another way (Silus spared, the ring kept): never theirs
	};
	[[nodiscard]] constexpr Word WordOf(QuestRules::Verdict a_verdict)
	{
		return a_verdict == QuestRules::Verdict::kMake || a_verdict == QuestRules::Verdict::kFarPast ? Word::kHad :
		       a_verdict == QuestRules::Verdict::kPassed                                            ? Word::kPassed :
		                                                                                              Word::kNothing;
	}

	inline constexpr std::size_t MAX_HAD = 4096;

	enum class Owing : std::uint8_t
	{
		kOwed,
		kKnown,  // owed before, given or not
		kHas,    // our player carries one
		kLost,   // nobody knows whether they had it
	};

	// What becomes of a gift that waits, by what this game is with its stage.
	struct StageHere
	{
		bool shared = false;     // the quest is here and the session shares it here
		bool withheld = false;   // a story the session had finished before our player came: its gifts are kept out (KeepRules)
		bool done = false;       // the stage is done here
	};

	enum class Next : std::uint8_t
	{
		kWait,
		kGive,
		kDrop,  // never theirs from the session: an old story's, or a stage their own play did before
	};

	[[nodiscard]] constexpr Next Judge(const Had& a_had, const StageHere& a_here)
	{
		if (!a_here.shared) {
			return Next::kWait;
		}
		if (a_here.withheld) {
			return Next::kDrop;
		}
		if (a_had.due) {
			return Next::kGive;
		}
		return a_here.done ? Next::kDrop : Next::kWait;
	}

	// Whether a gift that waits is handed over just before its stage is made here: a thing an alias of the quest holds, for the
	// stage's own fragment, or what follows it, may empty the alias (Auriel's Bow), and then only another of its kind is left.
	[[nodiscard]] constexpr bool GoesBefore(const Had& a_had, std::uint32_t a_quest, std::uint16_t a_stage, const StageHere& a_here)
	{
		return a_had.waits && a_had.gift.questId == a_quest && a_had.gift.stage == a_stage && (a_had.gift.flags & QuestGift::kFromAlias) != 0 &&
		       a_here.shared && !a_here.withheld && !a_here.done;
	}

	// The gifts our player has had, and those that wait: in the co-save, so a rejoin gives nothing twice and a load gives
	// again only what the loaded world has not.
	class Book
	{
	public:
		// Our player got it from the object. True: news to say. False: it was given here already for a friend's use.
		bool Ours(const QuestGift& a_gift)
		{
			if (const auto it = Find(a_gift); it != had.end()) {
				if (!it->waits) {
					if (it->from != From::kOurs || a_gift.count <= it->gift.count) {
						return false;
					}
					it->gift.count = a_gift.count;  // more of it from the same run
					return true;
				}
				it->gift.count = (std::max)(it->gift.count, a_gift.count);
				it->waits = false;  // they were at it as a friend was: this one is theirs
				it->from = From::kOurs;
				return true;
			}
			return Add({ .gift = a_gift, .from = From::kOurs });
		}

		// From the session, or owed. False: known already (or no room).
		bool Heard(const QuestGift& a_gift) { return Find(a_gift) == had.end() && Add({ .gift = a_gift, .from = From::kSession, .waits = true, .due = false }); }
		// a_has: our player carries one, so an earlier version gave it, or a record that is gone knew of it. a_lost: this
		// save's record could not be read, so nobody knows: rather none than a second artifact.
		Owing Owe(const QuestGift& a_gift, std::uint32_t a_instead, bool a_has, bool a_lost)
		{
			if (Find(a_gift) != had.end()) {
				return Owing::kKnown;
			}
			const bool settled = a_has || a_lost;
			if (!Add({ .gift = a_gift, .from = From::kOwed, .instead = a_instead, .waits = !settled, .due = true })) {
				return Owing::kKnown;
			}
			return a_has ? Owing::kHas : a_lost ? Owing::kLost : Owing::kOwed;
		}

		// The session's word on a stage was made, or left out for good, here: what waits for it is due.
		void StageHad(std::uint32_t a_quest, std::uint16_t a_stage)
		{
			for (auto& one : had) {
				if (one.waits && one.gift.questId == a_quest && one.gift.stage == a_stage) {
					one.due = true;
				}
			}
		}

		// Our world went past the stage another way: what waits for it is never theirs. What is due stays: its stage was made
		// or left out here before.
		std::size_t StagePassed(std::uint32_t a_quest, std::uint16_t a_stage)
		{
			return std::erase_if(had, [&](const Had& a_h) { return a_h.waits && !a_h.due && a_h.gift.questId == a_quest && a_h.gift.stage == a_stage; });
		}

		void Given(const QuestGift& a_gift)
		{
			if (const auto it = Find(a_gift); it != had.end()) {
				it->waits = false;
			}
		}
		// Ours after all, no gift (Stacks::OursAlone).
		void TakeBack(const QuestGift& a_gift)
		{
			std::erase_if(had, [&](const Had& a_h) { return a_h.from == From::kOurs && SameGift(a_h.gift, a_gift); });
		}
		void Drop(const QuestGift& a_gift)
		{
			std::erase_if(had, [&](const Had& a_h) { return a_h.waits && SameGift(a_h.gift, a_gift); });
		}

		// Whether an object that is about to give our player a_item gave it through a friend's use already.
		[[nodiscard]] bool GaveFor(std::uint32_t a_giver, std::uint32_t a_item) const
		{
			return a_giver != 0 && std::ranges::any_of(had, [&](const Had& a_h) {
				return a_h.from == From::kSession && !a_h.waits && a_h.gift.giver == a_giver && a_h.gift.itemId == a_item;
			});
		}

		[[nodiscard]] std::vector<Had> Waiting() const
		{
			std::vector<Had> out;
			std::ranges::copy_if(had, std::back_inserter(out), [](const Had& a_h) { return a_h.waits; });
			return out;
		}

		// What the host's game says of its world: every gift of an object in it, whoever's, one still on its way to our
		// player too (due as they talk, say): its stage is in that world.
		[[nodiscard]] std::vector<QuestGift> World() const
		{
			std::vector<QuestGift> out;
			for (const auto& one : had) {
				if (one.from != From::kOwed && (!one.waits || one.due)) {
					out.push_back(one.gift);
				}
			}
			return out;
		}

		// What waits from the session goes with it, but for what is due: its stage is made here, and no later word brings it.
		void LeaveSession()
		{
			std::erase_if(had, [](const Had& a_h) { return a_h.waits && !a_h.due; });
		}

		[[nodiscard]] const std::vector<Had>& All() const { return had; }
		void                                  Load(std::vector<Had> a_had) { had = std::move(a_had); }
		void                                  Clear() { had.clear(); }

	private:
		std::vector<Had>::iterator Find(const QuestGift& a_gift)
		{
			return std::ranges::find_if(had, [&](const Had& a_h) { return SameGift(a_h.gift, a_gift); });
		}
		bool Add(const Had& a_had)
		{
			if (had.size() >= MAX_HAD) {
				return false;
			}
			had.push_back(a_had);
			return true;
		}

		std::vector<Had> had;
	};
}
