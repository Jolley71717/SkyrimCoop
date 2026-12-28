#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <vector>

// Which of a friend's blows the scripts of the game that runs the NPC still have to hear of (docs/DESIGN.md, "A friend's blow
// is heard by the scripts"), free of the game (src/game/HitWord.h is the game's side; tests/HitWordTests.cpp).
//
// The engine tells the scripts of a blow (OnHit) as it lands, and a friend's lands in their own game. Here their stand-in swings
// too, and often strikes the same NPC: the engine reports that one itself, a little before or after the friend's word of the
// blow. When the swing goes past it here, nobody tells. So each blow waits a moment for the engine's report, and is told only
// when none came: once, either way.
namespace HitWordRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// How far apart the friend's word of a blow and their stand-in's swing here may be (its states play a delay behind, an arrow flies).
	inline constexpr auto        TOGETHER = 1s;
	// Two reports of one attacker on one NPC this close are one blow.
	inline constexpr auto        ECHO = 50ms;
	inline constexpr std::size_t MAX_WAITING = 256;

	// Whether a friend's hit is one the engine would tell of here only by their stand-in's swing. Not magic, whose effect is put on
	// the NPC here too, which the engine reports; nor a script's kill or a kill move, which are no blows; nor one on a ghost, which
	// the engine lets pass before it says anything (+6CD2F0; SE +628C20).
	[[nodiscard]] constexpr bool IsBlow(std::uint8_t a_flags, bool a_ghost)
	{
		return !a_ghost && (a_flags & (Protocol::kHitSpell | Protocol::kHitScript | Protocol::kHitKillMove)) == 0;
	}

	// Whether a friend's hit is one a script that asks for the player's blow may take for it (BossRules::Shape::calls): magic too, which
	// the engine tells of with the stand-in as its caster.
	[[nodiscard]] constexpr bool IsStrike(std::uint8_t a_flags, bool a_ghost) { return !a_ghost && (a_flags & (Protocol::kHitScript | Protocol::kHitKillMove)) == 0; }

	// Whether it is still told a moment later: not to one that died meanwhile (its scripts hear of the death itself), nor here once another
	// game runs it.
	[[nodiscard]] constexpr bool StillTold(bool a_dead, bool a_copy) { return !a_dead && !a_copy; }

	// Whether a friend's hit that is about to kill the NPC is told at once, before it dies. The engine tells of every blow before it takes the
	// health, the last one too (+6CA640; SE +626400), and a script may act at just that one: a boss's that kills his helpers at the blow
	// which finds him with no health. No swing of the stand-in is waited for, as one that came first found him with health left. Magic too: its
	// effect is put on him here at another moment than the word of what it took.
	[[nodiscard]] constexpr bool ToldAsItKills(std::uint8_t a_flags, bool a_ghost) { return IsStrike(a_flags, a_ghost); }

	struct Blow
	{
		std::uint32_t npc = 0;
		std::uint32_t attacker = 0;  // the friend's stand-in here
		std::uint8_t  flags = 0;     // Protocol::NpcHitFlags
		bool          operator==(const Blow&) const = default;
	};

	class Book
	{
	public:
		// The engine reported a blow of a stand-in here. a_weapon: the report is of a weapon or a fist, not of what is on it.
		void Reported(std::uint32_t a_npc, std::uint32_t a_attacker, bool a_weapon, Clock::time_point a_now)
		{
			if (!a_weapon) {
				return;
			}
			Forget(a_now);
			if (std::ranges::any_of(reports, [&](const Report& a_one) { return a_one.npc == a_npc && a_one.attacker == a_attacker && a_now - a_one.at < ECHO; })) {
				return;
			}
			const auto blow = std::ranges::find_if(waiting, [&](const Waiting& a_one) { return a_one.blow.npc == a_npc && a_one.blow.attacker == a_attacker; });
			const bool taken = blow != waiting.end();
			if (taken) {
				waiting.erase(blow);
			}
			if (reports.size() >= MAX_WAITING) {
				reports.pop_front();
			}
			reports.push_back({ a_npc, a_attacker, a_now, taken });
		}

		// A friend's blow took effect on an NPC this game runs (IsBlow).
		void Landed(const Blow& a_blow, Clock::time_point a_now)
		{
			Forget(a_now);
			const auto report = std::ranges::find_if(reports, [&](const Report& a_one) { return !a_one.taken && a_one.npc == a_blow.npc && a_one.attacker == a_blow.attacker; });
			if (report != reports.end()) {
				report->taken = true;
				return;
			}
			if (waiting.size() < MAX_WAITING) {
				waiting.push_back({ a_blow, a_now });
			}
		}

		// The blows the engine will not report any more: to be told now.
		[[nodiscard]] std::vector<Blow> Due(Clock::time_point a_now)
		{
			std::vector<Blow> out;
			while (!waiting.empty() && a_now - waiting.front().at >= TOGETHER) {
				out.push_back(waiting.front().blow);
				waiting.pop_front();
			}
			return out;
		}

		[[nodiscard]] std::size_t Count() const { return waiting.size(); }
		void                      Clear()
		{
			waiting.clear();
			reports.clear();
		}

	private:
		struct Report
		{
			std::uint32_t     npc = 0;
			std::uint32_t     attacker = 0;
			Clock::time_point at{};
			bool              taken = false;  // a blow is matched with it
		};
		struct Waiting
		{
			Blow              blow;
			Clock::time_point at{};
		};
		void Forget(Clock::time_point a_now)
		{
			while (!reports.empty() && a_now - reports.front().at >= TOGETHER) {
				reports.pop_front();
			}
		}
		std::deque<Report>  reports;
		std::deque<Waiting> waiting;
	};
}
