#pragma once

#include "CrashReport.h"
#include "PoolGuard.h"
#include "StackDepot.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

// The memory guard's watch on whole references (a character, a thing on the ground, an arrow in flight): as one ends, is it
// still in a cell's list, does a handle still lead to it, has it ended before; as one is made, does a cell's list hold its
// address already? Each of these is a crash that comes later and elsewhere: the cell lets go of a count that is not its own.
// For test runs only (docs/DESIGN.md, "The memory guard"). The game's side is game/MemoryGuard.cpp; nothing here reads it.
namespace RefRules
{
	enum class Finding : std::uint8_t
	{
		kNone,
		kEndedWhileListed,
		kEndedTwice,
		kMadeWhileListed,
		kHandleLeft,
	};

	[[nodiscard]] constexpr std::string_view Name(Finding a_finding)
	{
		switch (a_finding) {
		case Finding::kEndedWhileListed:
			return "a reference was freed while a cell's list still holds it";
		case Finding::kEndedTwice:
			return "a reference was freed twice";
		case Finding::kMadeWhileListed:
			return "a new reference has an address that a cell's list holds already";
		case Finding::kHandleLeft:
			return "a reference was freed and a handle still leads to it";
		default:
			return "nothing";
		}
	}

	[[nodiscard]] constexpr Finding JudgeEnd(bool a_ended, bool a_listed)
	{
		return a_ended ? Finding::kEndedTwice : a_listed ? Finding::kEndedWhileListed : Finding::kNone;
	}
	[[nodiscard]] constexpr Finding JudgeMade(bool a_listed) { return a_listed ? Finding::kMadeWhileListed : Finding::kNone; }

	// A cell's list of references (+2DC2D0): a table of pairs (reference, next pair), a power of two of them; the last of a
	// chain has the list's own end mark for the next, an empty pair 0.
	struct List
	{
		std::uint32_t         capacity = 0;
		std::uintptr_t        end = 0;
		const std::uintptr_t* pairs = nullptr;
	};

	// a_hash: the game's of the address (+CE25F0). As its own look-up goes (+2D5E60), but a broken chain ends it.
	[[nodiscard]] inline bool Holds(const List& a_list, std::uintptr_t a_reference, std::uint32_t a_hash)
	{
		if (!a_list.pairs || a_list.capacity == 0 || (a_list.capacity & (a_list.capacity - 1)) != 0) {
			return false;
		}
		const auto from = reinterpret_cast<std::uintptr_t>(a_list.pairs);
		auto       index = std::uintptr_t{ a_hash & (a_list.capacity - 1) };
		for (std::uint32_t steps = 0; steps < a_list.capacity; ++steps) {
			const auto next = a_list.pairs[index * 2 + 1];
			if (next == 0) {
				return false;
			}
			if (a_list.pairs[index * 2] == a_reference) {
				return true;
			}
			if (next == a_list.end || next < from || (next - from) % 16 != 0 || (next - from) / 16 >= a_list.capacity) {
				return false;
			}
			index = (next - from) / 16;
		}
		return false;
	}
}

namespace RefWatch
{
	using RefRules::Finding;

	inline constexpr std::size_t CELLS = 4;  // lists kept in mind for one reference: it is in one, or two as it moves

	// One reference, from its making to the making of the next at its address.
	struct Life
	{
		std::uint32_t                     form = 0;  // the last id it was seen with
		std::uint8_t                      type = 0;  // the form type's number
		bool                              ended = false;
		std::uint32_t                     count = 0;  // of those who still held it as it ended
		std::uint32_t                     madeThread = 0;
		std::uint32_t                     madeAt = 0;
		std::uint32_t                     madeStack = 0;
		std::uint32_t                     endedThread = 0;
		std::uint32_t                     endedAt = 0;
		std::uint32_t                     endedStack = 0;
		std::array<std::uintptr_t, CELLS> cells{};  // whose lists it was put into, newest first
	};

	struct Report
	{
		Finding                           what = Finding::kNone;
		std::uintptr_t                    reference = 0;
		Life                              life;     // before this
		std::array<std::uintptr_t, CELLS> cells{};  // whose lists hold it now
		std::uint32_t                     thread = 0;
		std::uint32_t                     at = 0;
		std::uint32_t                     here = 0;
	};
	using Sink = void (*)(const Report& a_report);
	using HoldsFn = bool (*)(std::uintptr_t a_cell, std::uintptr_t a_reference);

	struct Counts
	{
		std::uint64_t made = 0;
		std::uint64_t ended = 0;
		std::uint64_t listed = 0;
		std::uint64_t found = 0;
	};

	class Watch
	{
	public:
		// a_holds: whether a cell's list holds an address, asked of the game's memory as it is now. a_depot has been made.
		void Start(Sink a_sink, HoldsFn a_holds, StackDepot::Depot& a_depot, std::uint32_t (*a_clock)())
		{
			sink = a_sink;
			holds = a_holds;
			depot = &a_depot;
			clock = a_clock;
		}

		// A reference is made at an address. Said here, and not as the old one ended: a list that got it since is seen too.
		void Made(std::uintptr_t a_reference, const void* a_from)
		{
			auto report = Here(a_reference, a_from);
			{
				const Locked shard{ *this, a_reference };
				auto&        life = shard.lives[a_reference];
				report.life = life;
				report.what = RefRules::JudgeMade(Listing(life, a_reference, report.cells));
				life = { .madeThread = report.thread, .madeAt = report.at, .madeStack = report.here, .cells = report.cells };
			}
			made.fetch_add(1, std::memory_order_relaxed);
			Say(report);
		}

		// The game put it into a cell's list.
		void Listed(std::uintptr_t a_cell, std::uintptr_t a_reference, std::uint32_t a_form, std::uint8_t a_type)
		{
			const Locked                      shard{ *this, a_reference };
			auto&                             life = shard.lives[a_reference];
			std::array<std::uintptr_t, CELLS> kept{ a_cell };
			std::size_t                       count = 1;
			for (const auto cell : life.cells) {
				if (cell != 0 && cell != a_cell && count < CELLS && holds(cell, a_reference)) {
					kept[count++] = cell;
				}
			}
			life.cells = kept;
			life.form = a_form;
			life.type = a_type;
			listed.fetch_add(1, std::memory_order_relaxed);
		}

		// It ends. False: it has ended before, and the game must not end it again.
		bool Ends(std::uintptr_t a_reference, std::uint32_t a_form, std::uint8_t a_type, std::uint32_t a_count, const void* a_from)
		{
			auto report = Here(a_reference, a_from);
			{
				const Locked shard{ *this, a_reference };
				auto&        life = shard.lives[a_reference];
				if (!life.ended) {
					life.form = a_form != 0 ? a_form : life.form;
					life.type = a_type;
					life.count = a_count;
				}
				report.life = life;
				report.what = RefRules::JudgeEnd(life.ended, Listing(life, a_reference, report.cells));
				if (!life.ended) {
					life.ended = true;
					life.endedThread = report.thread;
					life.endedAt = report.at;
					life.endedStack = report.here;
				}
			}
			ended.fetch_add(1, std::memory_order_relaxed);
			Say(report);
			return report.what != Finding::kEndedTwice;
		}

		// Its end is over and a handle still leads to it.
		void HandleLeft(std::uintptr_t a_reference, const void* a_from)
		{
			auto report = Here(a_reference, a_from);
			report.what = Finding::kHandleLeft;
			report.life = About(a_reference).value_or(Life{});
			Say(report);
		}

		[[nodiscard]] std::optional<Life> About(std::uintptr_t a_reference)
		{
			const Locked shard{ *this, a_reference };
			const auto   it = shard.lives.find(a_reference);
			return it == shard.lives.end() ? std::nullopt : std::optional{ it->second };
		}
		// The same on a crashing thread, which may itself hold the lock.
		[[nodiscard]] std::optional<Life> AboutNow(std::uintptr_t a_reference)
		{
			auto& shard = shards[ShardOf(a_reference)];
			if (!TryAcquireSRWLockShared(&shard.lock)) {
				return std::nullopt;
			}
			const auto it = shard.lives.find(a_reference);
			const auto out = it == shard.lives.end() ? std::nullopt : std::optional{ it->second };
			ReleaseSRWLockShared(&shard.lock);
			return out;
		}

		[[nodiscard]] Counts Count() const { return { made.load(), ended.load(), listed.load(), found.load() }; }

	private:
		using Lives = std::unordered_map<std::uintptr_t, Life>;
		struct Shard
		{
			SRWLOCK lock = SRWLOCK_INIT;
			Lives   lives;
		};
		static constexpr std::size_t SHARDS = 64;

		static std::size_t ShardOf(std::uintptr_t a_reference) { return static_cast<std::size_t>((a_reference >> 3) * 0x9E3779B97F4A7C15 >> 58); }

		struct Locked
		{
			Locked(Watch& a_watch, std::uintptr_t a_reference) :
				shard(a_watch.shards[ShardOf(a_reference)]), lives(shard.lives)
			{
				AcquireSRWLockExclusive(&shard.lock);
			}
			~Locked() { ReleaseSRWLockExclusive(&shard.lock); }
			Locked(const Locked&) = delete;
			Locked& operator=(const Locked&) = delete;

			Shard& shard;
			Lives& lives;
		};

		[[nodiscard]] Report Here(std::uintptr_t a_reference, const void* a_from) const
		{
			StackDepot::Stack stack;
			StackDepot::Walk(stack, a_from);
			return { .reference = a_reference, .thread = GetCurrentThreadId(), .at = clock(), .here = depot->Put(stack) };
		}

		// Those of its cells whose lists hold it now.
		bool Listing(const Life& a_life, std::uintptr_t a_reference, std::array<std::uintptr_t, CELLS>& a_cells) const
		{
			std::size_t count = 0;
			for (const auto cell : a_life.cells) {
				if (cell != 0 && holds(cell, a_reference)) {
					a_cells[count++] = cell;
				}
			}
			return count != 0;
		}

		void Say(const Report& a_report)
		{
			if (a_report.what != Finding::kNone) {
				found.fetch_add(1);
				if (sink) {
					sink(a_report);
				}
			}
		}

		Sink                       sink = nullptr;
		HoldsFn                    holds = nullptr;
		StackDepot::Depot*         depot = nullptr;
		std::uint32_t (*clock)() = nullptr;
		std::array<Shard, SHARDS>  shards{};
		std::atomic<std::uint64_t> made{ 0 };
		std::atomic<std::uint64_t> ended{ 0 };
		std::atomic<std::uint64_t> listed{ 0 };
		std::atomic<std::uint64_t> found{ 0 };
	};

	// --- what a finding and a crash say ---

	template <std::size_t N>
	void AppendLife(CrashReport::Text<N>& a_text, std::uintptr_t a_reference, const Life& a_life, std::uint32_t a_now, const StackDepot::Depot& a_depot)
	{
		a_text.Append(a_life.type == 0x3E ? "character " : a_life.type == 0x3D ? "reference " : a_life.type == 0 ? "reference of a kind not known " : "reference of another kind ");
		a_text.AppendHex(a_life.form);
		a_text.Append(" at ");
		a_text.AppendHex(a_reference);
		if (a_life.madeThread != 0) {
			PoolGuard::AppendWho(a_text, "made", a_life.madeThread, a_life.madeAt, a_now, a_depot.Get(a_life.madeStack));
		} else {
			a_text.Append("\n  made before the guard went in");
		}
		if (a_life.ended) {
			PoolGuard::AppendWho(a_text, "freed", a_life.endedThread, a_life.endedAt, a_now, a_depot.Get(a_life.endedStack));
		}
	}

	// a_cellName: appends which cell it is, by the game's memory.
	template <std::size_t N, class CellName>
	void AppendReport(CrashReport::Text<N>& a_text, const Report& a_report, const StackDepot::Depot& a_depot, CellName&& a_cellName)
	{
		a_text.Append(RefRules::Name(a_report.what));
		a_text.Append(": ");
		AppendLife(a_text, a_report.reference, a_report.life, a_report.at, a_depot);
		const auto who = a_report.what == Finding::kEndedTwice      ? "freed again (and not handed on)" :
		                 a_report.what == Finding::kMadeWhileListed ? "the new one made" :
		                                                              "let go by the last of its holders, or deleted,";
		PoolGuard::AppendWho(a_text, who, a_report.thread, a_report.at, a_report.at, a_depot.Get(a_report.here));
		if (a_report.what == Finding::kEndedWhileListed) {
			a_text.Append("\n  the holders it counted then: ");
			a_text.AppendDec(a_report.life.count);
		}
		for (const auto cell : a_report.cells) {
			if (cell != 0) {
				a_text.Append("\n  in the list of ");
				a_cellName(cell);
			}
		}
	}
}
