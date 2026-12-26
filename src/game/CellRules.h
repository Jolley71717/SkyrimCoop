#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

// The cells round our player and their lists of references, as far as what this game placed may be taken out of them
// (CellLists.h, Retire.h, DeleteRules.h). No game here, so it is unit-tested.
//
// Why: a cell lists its references by address, each entry holding one count. The game's collector (+64DAB0) takes a
// reference out of its parent cell's list only, and only when it has a parent. One listed in another cell, or with no
// parent, stays listed once it is freed. The next reference made at that address is then "listed already" (+2DC2D0 adds no
// count for it), the removal still drops one (+2D5E60), and it is freed while in use. This is a mend of a risky order: a
// list with such an entry was seen in a crash, but what first left it there is not proven.
namespace CellRules
{
	// A cell is left alone until it has been attached for this many ticks in a row: about half a second.
	inline constexpr std::uint64_t SETTLE_TICKS = 30;

	// Since when each cell round our player has been attached. Told once a tick, all the time: a stand-in taken away in a
	// cell our player has been in for a while does not wait.
	class Attached
	{
	public:
		// a_now: every cell attached at a_tick. One not among them is no longer attached, and begins again when it is back.
		void Look(std::span<const std::uint32_t> a_now, std::uint64_t a_tick)
		{
			std::erase_if(since, [&](const auto& a_entry) { return std::ranges::find(a_now, a_entry.first) == a_now.end(); });
			for (const auto id : a_now) {
				since.try_emplace(id, a_tick);
			}
		}

		// How many ticks it has been attached; none: not, or not seen yet.
		[[nodiscard]] std::uint64_t Ticks(std::uint32_t a_cell, std::uint64_t a_tick) const
		{
			const auto it = since.find(a_cell);
			return it != since.end() && a_tick > it->second ? a_tick - it->second : 0;
		}

		void Clear() { since.clear(); }

	private:
		std::unordered_map<std::uint32_t, std::uint64_t> since;
	};

	// Whether an actor may be moved from one cell's list to another's now: the game is done with the cell it goes into, and with
	// the one it is in, too, while that is attached. One already detached holds nothing up: it goes next, and takes the actor.
	[[nodiscard]] constexpr bool MayMove(bool a_fromAttached, std::uint64_t a_fromTicks, std::uint64_t a_toTicks)
	{
		return a_toTicks >= SETTLE_TICKS && (!a_fromAttached || a_fromTicks >= SETTLE_TICKS);
	}

	// For how many ticks a reference's cell has been the same one in the same state, attached or not. A dropped item's copy
	// may lie in a cell that is not in memory, or with the world and in no cell, and may be deleted there: what matters is
	// that nothing is being done to its cell.
	class Steady
	{
	public:
		// a_cell, a_state: its cell now (0: none) and the state that is in.
		std::uint64_t Look(std::uint32_t a_cell, std::uint8_t a_state, std::uint64_t a_tick)
		{
			if (!seen || cell != a_cell || state != a_state) {
				seen = true;
				cell = a_cell;
				state = a_state;
				since = a_tick;
			}
			return a_tick - since;
		}

	private:
		bool          seen = false;
		std::uint32_t cell = 0;
		std::uint8_t  state = 0;
		std::uint64_t since = 0;
	};

	// How the cells list a reference that is to be given to the collector.
	enum class Listing
	{
		kRight,      // its parent lists it once, and no other cell looked at does
		kNowhere,    // it has no parent, and no cell looked at lists it: there is nothing to take it out of
		kNoParent,   // it has no parent and a cell lists it: the collector would leave it there
		kNotListed,  // its parent does not list it
		kTwice,      // its parent lists it more than once
		kElsewhere,  // another cell lists it as well
	};

	struct Found
	{
		bool        parent = false;
		std::size_t inParent = 0;   // entries in its parent's list
		std::size_t elsewhere = 0;  // entries in the other cells looked at
	};

	[[nodiscard]] constexpr Listing Judge(const Found& a_found)
	{
		if (!a_found.parent) {
			return a_found.elsewhere == 0 ? Listing::kNowhere : Listing::kNoParent;
		}
		if (a_found.elsewhere != 0) {
			return Listing::kElsewhere;
		}
		return a_found.inParent == 1 ? Listing::kRight : a_found.inParent == 0 ? Listing::kNotListed : Listing::kTwice;
	}

	// Whether one listed so may be given to the collector. An actor of ours always has a cell while it is in the world, so
	// one with none waits; an item let go of by the world has none (DropSync, LetGoOfWorld).
	[[nodiscard]] constexpr bool MayCollect(Listing a_listing, bool a_actor)
	{
		return a_listing == Listing::kRight || (a_listing == Listing::kNowhere && !a_actor);
	}

	[[nodiscard]] constexpr std::string_view Name(Listing a_listing)
	{
		switch (a_listing) {
		case Listing::kRight:
			return "listed once, in its own cell";
		case Listing::kNowhere:
			return "it has no cell";
		case Listing::kNoParent:
			return "it has no cell of its own and one lists it";
		case Listing::kNotListed:
			return "its cell does not list it";
		case Listing::kTwice:
			return "its cell lists it more than once";
		case Listing::kElsewhere:
			return "another cell lists it too";
		}
		return "?";
	}

	// One whose listing is not right: looked at again now and then, said when it is first found so and once more after a
	// while. It is never forced: it stays disabled.
	class Refusal
	{
	public:
		using Clock = std::chrono::steady_clock;
		static constexpr auto LOOK_EVERY = std::chrono::milliseconds(500);
		static constexpr auto GIVE_UP_AFTER = std::chrono::seconds(15);

		enum class Say
		{
			kNothing,
			kFirst,
			kGaveUp,  // once
		};

		// Whether it is time to look (looking goes through whole cells).
		[[nodiscard]] bool Due(Clock::time_point a_now) const { return !since || a_now - looked >= LOOK_EVERY; }

		// It was looked at and is not right.
		Say Refused(Clock::time_point a_now)
		{
			looked = a_now;
			if (!since) {
				since = a_now;
				return Say::kFirst;
			}
			if (!gaveUp && a_now - *since >= GIVE_UP_AFTER) {
				gaveUp = true;
				return Say::kGaveUp;
			}
			return Say::kNothing;
		}

	private:
		std::optional<Clock::time_point> since;
		Clock::time_point                looked{};
		bool                             gaveUp = false;
	};

	// The cells each reference of ours has been in, so that a list of a cell it has left is looked at too. By form id.
	class Been
	{
	public:
		static constexpr std::size_t MOST = 8;  // of one reference; the one it left longest ago is forgotten past it

		// Placed anew: the id may have been another's.
		void Start(std::uint32_t a_ref) { cells.erase(a_ref); }

		void In(std::uint32_t a_ref, std::uint32_t a_cell)
		{
			if (a_ref == 0 || a_cell == 0) {
				return;
			}
			auto& list = cells[a_ref];
			std::erase(list, a_cell);
			if (list.size() >= MOST) {
				list.erase(list.begin());
			}
			list.push_back(a_cell);
		}

		[[nodiscard]] std::span<const std::uint32_t> Of(std::uint32_t a_ref) const
		{
			const auto it = cells.find(a_ref);
			return it != cells.end() ? std::span<const std::uint32_t>{ it->second } : std::span<const std::uint32_t>{};
		}

		void Clear() { cells.clear(); }

	private:
		std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> cells;
	};

	// Every address the cells list, before a reference is placed. One placed at an address among them is a new reference
	// under an old entry: the list held the address of one freed before it.
	class Addresses
	{
	public:
		void Add(const void* a_address, std::uint32_t a_cell) { listed.try_emplace(a_address, a_cell); }

		// The cell that had listed it; none: the address is new to them all.
		[[nodiscard]] std::optional<std::uint32_t> ListedBy(const void* a_address) const
		{
			const auto it = listed.find(a_address);
			return it != listed.end() ? std::optional{ it->second } : std::nullopt;
		}

		[[nodiscard]] std::size_t Size() const { return listed.size(); }

	private:
		std::unordered_map<const void*, std::uint32_t> listed;
	};
}
