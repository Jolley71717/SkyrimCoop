#pragma once

#include "Protocol.h"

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

	// The things and stages of the script runs under way. A thing goes with the last stage its run set before it, or with
	// the first one it sets after it.
	class Stacks
	{
	public:
		// What an object's script gave our player (a_gift without quest and stage).
		std::optional<QuestGift> Gave(std::uint32_t a_stack, QuestGift a_gift, Clock::time_point a_now)
		{
			auto& run = Run(a_stack, a_now);
			if (run.quest != 0) {
				a_gift.questId = run.quest;
				a_gift.stage = run.stage;
				return a_gift;
			}
			run.things.push_back(a_gift);
			return std::nullopt;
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
			}
			return out;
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
			Clock::time_point      last;
		};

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
		return a_a.questId == a_b.questId && a_a.stage == a_b.stage && a_a.itemId == a_b.itemId;
	}

	inline constexpr std::size_t MAX_HAD = 4096;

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
					return false;
				}
				it->waits = false;  // they were at it as a friend was: this one is theirs
				it->from = From::kOurs;
				return true;
			}
			return Add({ .gift = a_gift, .from = From::kOurs });
		}

		// From the session, or owed. False: known already (or no room).
		bool Heard(const QuestGift& a_gift) { return Find(a_gift) == had.end() && Add({ .gift = a_gift, .from = From::kSession, .waits = true, .due = false }); }
		bool Owe(const QuestGift& a_gift, std::uint32_t a_instead)
		{
			return Find(a_gift) == had.end() && Add({ .gift = a_gift, .from = From::kOwed, .instead = a_instead, .waits = true, .due = true });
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

		void Given(const QuestGift& a_gift)
		{
			if (const auto it = Find(a_gift); it != had.end()) {
				it->waits = false;
			}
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

		// What the host's game says of its world: every gift of an object in it, whoever's.
		[[nodiscard]] std::vector<QuestGift> World() const
		{
			std::vector<QuestGift> out;
			for (const auto& one : had) {
				if (one.from != From::kOwed && !one.waits) {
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
