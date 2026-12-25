#include "Test.h"

#include "SourceTree.h"
#include "game/CellRules.h"
#include "game/DeleteRules.h"
#include "game/Retire.h"
#include "game/RetireStep.h"
#include "game/SpaceRules.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

// Friends' stand-ins placed, moved, disabled and deleted in a model of the game's cells, counts and handles, in thousands of
// random orders. The rules round it are the plugin's own: Retire.h, RetireStep.h, DeleteRules.h, CellRules.h, SpaceRules.h.
// The frame round those (Frame, TakeAway, Tend, SendOutReturned here) follows RemotePlayers.cpp by hand.
//
// What is modelled of the game (1.7.104):
// - An insert into a cell's list adds no count for an address it lists already (+2DC2D0); a removal that finds the address
//   always drops one (+2BFE20).
// - The last count gone, the reference is destroyed, whatever still lists it (+6BC4E0, +671010). One still in the active list
//   would be destroyed again by the look at that list: a failure at once here.
// - The handle table holds one count. The collector's Add (+64DAB0) takes a reference out of its parent's list only, makes it
//   a new handle and does nothing for one with no id; the free (+64F7D0), one a frame here, waits for fewer than three counts,
//   its own among them, and drops one of whatever is at the address if the handle does not fit.
// - A cell's unload (+2DBEC0, +2DC620) clears the parent, calls Add without the removal and then empties its own list. What was
//   not deleted is put by with the cell and made again, id and all, as it loads.
// - The detach (+1A5D30) passes over what is disabled or deleted; the disable (+2F2D70) touches neither list nor parent.
// - The worldspace's persistent cell lists one without becoming its parent (+2D6F80): in orders of their own (kPersistent),
//   as it is not known to happen to a stand-in, which is placed non-persistent. Only to one outside, with our player outside.
// - A freed address is the next one given, and so is a free id.
// Not modelled: threads, saves, mounts, menus, and the engine's own bookkeeping for persistent references.

using namespace std::chrono_literals;

namespace
{
	using Clock = std::chrono::steady_clock;

	constexpr int  SLOTS = 48;
	constexpr int  FRIENDS = 4;
	constexpr int  OUTSIDE = 3;     // cells 0 to 2
	constexpr int  INTERIOR = 3;
	constexpr int  PERSISTENT = 4;
	constexpr int  CELLS = 5;
	constexpr auto TICK = 33ms;
	constexpr auto RESPAWN_AFTER = 250ms;  // RemotePlayers.cpp
	constexpr int  ORDERS = 3000;
	constexpr int  PATIENCE = 1500;  // ticks (about 50 s): three times the longest wait there is (Retire::LOAD_WAIT)

	enum class Fault
	{
		kNone,
		kEntryLeft,     // the collector leaves the entry in the list
		kCountDropped,  // one count dropped too often as it is disabled
		kNoParent,      // the parent gone just before the collector is asked
	};

	enum class Do
	{
		// Ours, told between two ticks.
		kJoin,
		kLeave,
		kRejoins,
		kLooks,
		kLoad,
		// The world's, between any two of our steps.
		kFriendGoes,
		kFriendAway,
		kWalk,
		kInside,
		kOutside,
		kAttach,
		kDetach,
		kUnload,
		kHeld,
		kPersistent,
	};
	constexpr std::array NAMES{ "joins", "leaves", "leaves and joins 3 times", "has other looks", "a save is loaded", "goes to cell", "goes elsewhere", "we walk to cell",
		"we go inside", "we go outside to cell", "attached: cell", "detached: cell", "unloaded: cell", "is held by a job of the game", "is listed by the persistent cell" };

	struct Event
	{
		Do  what = Do::kJoin;
		int who = 0;   // a friend, or a cell
		int cell = 0;
		int gap = 0;   // ticks after the one before
		int at = 0;    // which point within the tick
	};

	std::string Say(const Event& a_event)
	{
		std::string out = std::format("+{}.{} ", a_event.gap, a_event.at);
		const auto* name = NAMES[static_cast<std::size_t>(a_event.what)];
		switch (a_event.what) {
		case Do::kLoad:
		case Do::kInside:
			return out + name;
		case Do::kWalk:
		case Do::kOutside:
		case Do::kAttach:
		case Do::kDetach:
		case Do::kUnload:
			return out + std::format("{} {}", name, a_event.cell);
		case Do::kFriendGoes:
			return out + std::format("friend {} {} {}", a_event.who, name, a_event.cell);
		default:
			return out + std::format("friend {} {}", a_event.who, name);
		}
	}

	class World
	{
	public:
		World(const std::vector<Event>& a_order, std::uint32_t a_seed, Fault a_fault) :
			order(a_order), seed(a_seed), fault(a_fault)
		{
			for (int slot = SLOTS; slot-- > 0;) {
				freeSlots.push_back(slot);
			}
			for (int cell = 0; cell < OUTSIDE; ++cell) {
				Attach(cell);
			}
			cells[PERSISTENT].loaded = true;
		}

		// What went wrong first; empty: nothing.
		std::string Run()
		{
			while (failure.empty() && next < order.size()) {
				Tick();
			}
			if (std::ranges::any_of(order, [](const Event& a_event) { return a_event.what == Do::kPersistent; })) {
				// The game itself never takes that entry out here, so only what holds in every tick is asked.
				for (int i = 0; failure.empty() && i < 200; ++i) {
					Tick();
				}
				return failure;
			}
			// The cells settle, inside and then outside: whatever was left anywhere is seen again and goes.
			if (cells[INTERIOR].loaded || !cells[INTERIOR].put.empty()) {
				Settle(true);
			}
			Settle(false);
			return failure;
		}

		std::uint64_t collected = 0;  // given to the collector by us

	private:
		struct Slot
		{
			bool          live = false;
			int           count = 0;
			int           parent = -1;
			std::uint32_t id = 0;
			std::size_t   handle = 0;  // 1-based in handles; 0: none
			std::uint32_t life = 0;    // which reference this is at the address
			bool          has3D = false;
			std::uint64_t in3D = 0;    // when its 3D comes; 0: not on its way
			std::uint64_t out3D = 0;   // when it goes
			bool          disabled = false;
			bool          deleted = false;
			bool          active = false;
			bool          given = false;  // to the collector, by us
			int           held = 0;
			std::uint64_t heldTo = 0;
		};
		struct Handle
		{
			int           slot = -1;
			std::uint32_t life = 0;
			bool          used = false;
		};
		struct Entry
		{
			int           slot = -1;
			std::uint32_t life = 0;  // the test's own knowledge: the game has the address alone
		};
		struct PutBy
		{
			std::uint32_t id = 0;
			bool          disabled = false;
		};
		struct Cell
		{
			bool               loaded = false;
			bool               attached = false;
			std::vector<Entry> list;
			std::vector<PutBy> put;
		};
		struct Friend
		{
			bool              here = false;
			bool              away = false;
			int               at = 0;
			std::size_t       standIn = 0;
			std::uint32_t     id = 0;
			Clock::time_point placedAt{};
			Clock::time_point placeAfter{};
			Clock::time_point nextCellCheck{};
			bool              dressed = false;
			bool              shown = false;
			SpaceRules::Drawn drawn;
		};
		struct Grave : Retire::Leaving
		{
			std::size_t        actor = 0;
			std::uint32_t      id = 0;
			std::optional<int> standsFor;
			Clock::time_point  replacedAt{};
			std::uint32_t      nextTicks = 0;
		};

		// ---- The game ----

		void Fail(std::string a_what)
		{
			if (failure.empty()) {
				failure = std::format("tick {}: {}", tick, a_what);
			}
		}

		int Some(int a_salt, int a_most) const
		{
			auto x = seed * 2654435761u ^ static_cast<std::uint32_t>(tick) * 40503u ^ static_cast<std::uint32_t>(a_salt) * 69069u;
			x ^= x >> 15;
			return static_cast<int>(x % static_cast<std::uint32_t>(a_most + 1));
		}

		int At(std::size_t a_handle) const
		{
			if (a_handle == 0) {
				return -1;
			}
			const auto& handle = handles[a_handle - 1];
			return handle.used && slots[handle.slot].handle == a_handle ? handle.slot : -1;
		}

		void Drop(int a_slot)
		{
			auto& slot = slots[a_slot];
			changed = true;
			if (!slot.live) {
				Fail("a count of a freed one dropped");
				return;
			}
			if (--slot.count > 0) {
				return;
			}
			slot.live = false;
			freeSlots.push_back(a_slot);
			if (slot.active) {
				Fail("freed while in the active list");
			}
			for (const auto& cell : cells) {
				if (std::ranges::find(cell.list, a_slot, &Entry::slot) != cell.list.end()) {
					Fail(std::format("freed while cell {} lists it", &cell - cells.data()));
				}
			}
		}

		void Insert(int a_cell, int a_slot)
		{
			auto& list = cells[a_cell].list;
			if (std::ranges::find(list, a_slot, &Entry::slot) != list.end()) {
				return;
			}
			list.push_back({ a_slot, slots[a_slot].life });
			++slots[a_slot].count;
			changed = true;
		}

		void Remove(int a_cell, int a_slot)
		{
			auto&      list = cells[a_cell].list;
			const auto it = std::ranges::find(list, a_slot, &Entry::slot);
			if (it != list.end()) {
				list.erase(it);
				Drop(a_slot);
			}
		}

		void NewHandle(int a_slot)
		{
			handles.push_back({ a_slot, slots[a_slot].life, true });
			slots[a_slot].handle = handles.size();
			++slots[a_slot].count;
		}

		void FreeHandle(std::size_t a_handle)
		{
			auto& handle = handles[a_handle - 1];
			handle.used = false;
			if (slots[handle.slot].handle == a_handle) {
				slots[handle.slot].handle = 0;
			}
			Drop(handle.slot);
		}

		int Make(std::uint32_t a_id, int a_cell, bool a_disabled)
		{
			if (freeSlots.empty()) {
				Fail("no address left: nothing is freed");
				return -1;
			}
			const int s = freeSlots.back();
			freeSlots.pop_back();
			slots[s] = { .live = true, .count = 1, .parent = a_cell, .id = a_id, .life = ++lives, .disabled = a_disabled };
			NewHandle(s);
			Insert(a_cell, s);
			if (cells[a_cell].attached) {
				ComeIn(s);
			}
			Drop(s);
			return s;
		}

		void ComeIn(int a_slot)
		{
			auto& slot = slots[a_slot];
			if (!slot.disabled && !slot.deleted) {
				slot.active = true;
				slot.in3D = tick + 1 + Some(a_slot, 9);
			}
		}

		void Collect(int a_slot, bool a_remove, bool a_ours)
		{
			auto& slot = slots[a_slot];
			if (slot.id == 0) {
				return;
			}
			changed = true;
			++slot.count;
			slot.active = slot.has3D = false;
			slot.in3D = slot.out3D = 0;
			slot.deleted = true;
			slot.given = slot.given || a_ours;
			if (slot.parent >= 0) {
				if (a_remove && !(a_ours && fault == Fault::kEntryLeft)) {
					Remove(slot.parent, a_slot);
				}
				slot.parent = -1;
			}
			slot.id = 0;
			if (slot.handle != 0) {
				FreeHandle(slot.handle);
			}
			NewHandle(a_slot);
			pending.push_back(slot.handle);
			Drop(a_slot);
		}

		bool FreeLate()
		{
			for (auto it = pending.begin(); it != pending.end(); ++it) {
				const auto handle = *it;
				if (const int s = At(handle); s >= 0) {
					if (++slots[s].count >= 3) {
						Drop(s);
						continue;
					}
					pending.erase(it);
					FreeHandle(handle);
					Drop(s);
					return true;
				}
				pending.erase(it);
				if (handles[handle - 1].used) {
					FreeHandle(handle);
				}
				return true;
			}
			return false;
		}

		void Attach(int a_cell)
		{
			auto& cell = cells[a_cell];
			if (cell.attached) {
				return;
			}
			if (!cell.loaded) {
				cell.loaded = true;
				for (const auto& one : std::exchange(cell.put, {})) {
					Make(one.id, a_cell, one.disabled);
				}
			}
			cell.attached = true;
			for (const auto& entry : cell.list) {
				ComeIn(entry.slot);
			}
		}

		void Detach(int a_cell)
		{
			auto& cell = cells[a_cell];
			if (!std::exchange(cell.attached, false)) {
				return;
			}
			for (const auto& entry : cell.list) {
				if (auto& slot = slots[entry.slot]; !slot.disabled && !slot.deleted) {
					slot.active = slot.has3D = false;
					slot.in3D = 0;
				}
			}
		}

		void Unload(int a_cell)
		{
			auto& cell = cells[a_cell];
			if (cell.attached || !cell.loaded) {
				return;
			}
			const auto list = cell.list;
			for (const auto& entry : list) {
				auto& slot = slots[entry.slot];
				if (slot.id != 0 && !slot.deleted) {
					cell.put.push_back({ slot.id, slot.disabled });
				}
				slot.parent = -1;
				Collect(entry.slot, false, false);
			}
			for (const auto& entry : list) {
				Remove(a_cell, entry.slot);
			}
			cell.loaded = false;
		}

		std::uint32_t FreeId() const
		{
			for (std::uint32_t id = 1;; ++id) {
				if (Named(id) < 0 && !InUse(id)) {
					return id;
				}
			}
		}

		int Named(std::uint32_t a_id) const
		{
			for (int s = 0; s < SLOTS; ++s) {
				if (slots[s].live && slots[s].id == a_id) {
					return s;
				}
			}
			return -1;
		}

		bool InUse(std::uint32_t a_id) const
		{
			return std::ranges::any_of(cells, [&](const Cell& a_cell) { return std::ranges::find(a_cell.put, a_id, &PutBy::id) != a_cell.put.end(); });
		}

		void Engine()
		{
			for (int s = 0; s < SLOTS; ++s) {
				auto& slot = slots[s];
				if (!slot.live) {
					continue;
				}
				if (slot.in3D != 0 && tick >= slot.in3D) {
					slot.in3D = 0;
					slot.has3D = !slot.disabled;
				}
				if (slot.out3D != 0 && tick >= slot.out3D) {
					slot.out3D = 0;
					slot.has3D = false;
				}
				if (slot.held > 0 && tick >= slot.heldTo) {
					--slot.held;
					Drop(s);
				}
			}
			(void)FreeLate();
			if (!inWorld && tick >= worldAt) {
				inWorld = true;
			}
		}

		// ---- Ours, round the rules ----

		Clock::time_point Now() const { return Clock::time_point{ 1h } + tick * TICK; }

		std::vector<int> Around() const
		{
			std::vector<int> out;
			for (int cell = 0; cell < OUTSIDE; ++cell) {
				if (cells[cell].loaded) {
					out.push_back(cell);
				}
			}
			out.push_back(player == INTERIOR ? INTERIOR : PERSISTENT);
			return out;
		}

		CellRules::Listing Look(int a_slot) const
		{
			const auto& slot = slots[a_slot];
			const auto  entries = [&](int a_cell) { return static_cast<std::size_t>(std::ranges::count(cells[a_cell].list, a_slot, &Entry::slot)); };
			CellRules::Found found{ .parent = slot.parent >= 0, .inParent = slot.parent >= 0 ? entries(slot.parent) : 0 };
			auto others = Around();
			for (const auto id : been.Of(slot.id)) {
				if (const int cell = static_cast<int>(id) - 1; std::ranges::find(others, cell) == others.end()) {
					others.push_back(cell);
				}
			}
			for (const int cell : others) {
				found.elsewhere += cell != slot.parent ? entries(cell) : 0;
			}
			return CellRules::Judge(found);
		}

		void Note(std::uint32_t a_id, int a_cell)
		{
			if (a_cell >= 0) {
				been.In(a_id, static_cast<std::uint32_t>(a_cell) + 1);
			}
		}

		std::vector<DeleteRules::Step> Plan(int a_slot) const
		{
			return DeleteRules::Plan({ .inWorld = inWorld, .listed = CellRules::MayCollect(Look(a_slot), true) });
		}

		bool Delete(int a_slot)
		{
			bool given = false;
			for (const auto step : Plan(a_slot)) {
				if (step == DeleteRules::Step::kFlagDeleted) {
					slots[a_slot].deleted = true;
				} else if (step == DeleteRules::Step::kCollect) {
					if (fault == Fault::kNoParent) {
						slots[a_slot].parent = -1;
					}
					been.Start(slots[a_slot].id);
					Collect(a_slot, true, true);
					++collected;
					given = true;
				}
			}
			return given;
		}

		void SendOut(int a_slot, Clock::time_point a_placedAt)
		{
			const auto id = slots[a_slot].id;
			if (std::ranges::find(graves, id, &Grave::id) != graves.end()) {
				return;
			}
			auto& grave = graves.emplace_back();
			grave.placedAt = a_placedAt;
			grave.actor = slots[a_slot].handle;
			grave.id = id;
		}

		void TakeAway(int a_friend, bool a_replaced = false)
		{
			auto&      one = friends[a_friend];
			const int  s = At(one.standIn);
			const bool same = s >= 0 && slots[s].id == one.id;
			if (same) {
				const bool stands = a_replaced && slots[s].has3D;
				SendOut(s, one.placedAt);
				for (auto& grave : graves) {
					if (stands && grave.id == one.id) {
						grave.standsFor = a_friend;
						grave.replacedAt = Now();
					} else if (stands && grave.standsFor == a_friend) {
						grave.standsFor.reset();
					}
				}
			} else {
				lost.Add(one.id);
			}
			one.standIn = 0;
			one.id = 0;
			one.dressed = false;
			one.drawn.Reset();
			one.placeAfter = Now() + (a_replaced ? Clock::duration::zero() : Clock::duration{ RESPAWN_AFTER });
		}

		void SendOutReturned()
		{
			const auto back = lost.Returned([&](const Retire::Lost::Body& a_body) {
				const int s = Named(a_body.id);
				return Retire::Lost::Judge({
					.standIn = true,
					.form = s >= 0,
					.idInUse = InUse(a_body.id),
					.ours = s >= 0,
					.held = s >= 0 && (slots[s].deleted || std::ranges::find(graves, a_body.id, &Grave::id) != graves.end() ||
										  std::ranges::any_of(friends, [&](const Friend& a_friend) { return a_friend.id == a_body.id && At(a_friend.standIn) == s; })),
					.here = s >= 0 && slots[s].handle != 0 && slots[s].parent >= 0,
				});
			});
			for (const auto id : back) {
				SendOut(Named(id), Now());
			}
		}

		void Frame()
		{
			for (int i = 0; i < FRIENDS; ++i) {
				FrameOf(i);
				Between(2);
			}
		}

		void FrameOf(int a_friend)
		{
			auto& one = friends[a_friend];
			if (!one.here) {
				return;
			}
			const int s = At(one.standIn);
			if (one.id != 0 && (s < 0 || slots[s].id != one.id || slots[s].deleted || slots[s].disabled)) {
				TakeAway(a_friend);
				return;
			}
			one.shown = SpaceRules::Judge({
							.hereInWorld = inWorld,
							.haveState = true,
							.haveLooks = true,
							.sameSpace = !one.away && (one.at == INTERIOR) == (player == INTERIOR),
							.distance = cells[one.at].attached ? 0.0f : cells[one.at].loaded ? (SpaceRules::SHOW_WITHIN + SpaceRules::HIDE_BEYOND) / 2 : SpaceRules::HIDE_BEYOND * 2,
							.placed = s >= 0,
						}) == SpaceRules::Why::kShown;
			if (!one.shown) {
				if (s >= 0) {
					TakeAway(a_friend);
				}
				return;
			}
			if (s < 0) {
				if (Now() >= one.placeAfter) {
					const auto id = FreeId();
					const int  made = Make(id, player, false);
					if (made < 0) {
						return;
					}
					been.Start(id);
					Note(id, player);
					lost.Forget(id);
					one.standIn = slots[made].handle;
					one.id = id;
					one.placedAt = Now();
				}
				return;
			}
			if (one.drawn.Tick(slots[s].has3D, Now())) {
				TakeAway(a_friend);
				return;
			}
			if (Now() >= one.nextCellCheck) {
				one.nextCellCheck = Now() + SpaceRules::CELL_CHECK_EVERY;
				const int from = slots[s].parent;
				if (from >= 0 && SpaceRules::Recell(from == INTERIOR, static_cast<std::uint32_t>(from) + 1, static_cast<std::uint32_t>(one.at) + 1, cells[one.at].attached)) {
					Note(one.id, from);
					Remove(from, s);  // +2D6F80: out of the old one, into the new one; its handle holds it meanwhile
					Insert(one.at, s);
					slots[s].parent = one.at;
					Note(one.id, one.at);
				}
			}
			one.dressed = one.dressed || slots[s].has3D;
		}

		bool StandsStill(Grave& a_grave) const
		{
			if (!a_grave.standsFor) {
				return false;
			}
			const auto& one = friends[*a_grave.standsFor];
			const int   s = At(one.standIn);
			const bool  seen = s >= 0 && Retire::NextSeen({ .has3D = slots[s].has3D, .dressed = one.dressed, .process = slots[s].active });
			a_grave.nextTicks = seen ? a_grave.nextTicks + 1 : 0;
			const bool stands = Retire::Stands({ .shown = one.here && one.shown, .nextTicks = a_grave.nextTicks, .since = Now() - a_grave.replacedAt });
			if (!stands) {
				a_grave.standsFor.reset();
			}
			return stands;
		}

		void LookAtCells()
		{
			if (!inWorld) {
				attached.Clear();
				return;
			}
			std::vector<std::uint32_t> now;
			for (const int cell : Around()) {
				if (cells[cell].attached) {
					now.push_back(static_cast<std::uint32_t>(cell) + 1);
				}
			}
			attached.Look(now, tick);
		}

		void Tend()
		{
			std::erase_if(graves, [&](Grave& a_grave) {
				Between(4);
				const int s = At(a_grave.actor);
				if (s < 0 || slots[s].id != a_grave.id) {
					if (!a_grave.deleted) {
						lost.Add(a_grave.id);
					}
					return true;
				}
				if (a_grave.deleted) {
					return false;
				}
				const int  cell = slots[s].parent;
				const bool on = cell >= 0 && cells[cell].attached;
				Note(a_grave.id, cell);
				const bool stands = !a_grave.disabledAt && StandsStill(a_grave);
				const auto facts = Retire::Since(a_grave, {
					.has3D = slots[s].has3D,
					.cellAttached = on,
					.inWorld = inWorld,
					.cellTicks = on ? attached.Ticks(static_cast<std::uint32_t>(cell) + 1, tick) : 0,
					.stands = stands,
				}, Now(), tick);
				const auto did = Retire::Advance(
					a_grave, facts, Now(), tick,
					[&] {
						slots[s].disabled = true;
						slots[s].in3D = 0;
						slots[s].out3D = tick + Some(s, 3);
						if (fault == Fault::kCountDropped) {
							Drop(s);
						}
					},
					[&] { return Look(s); }, [](CellRules::Listing, CellRules::Refusal::Say) {}, [&] { return !Plan(s).empty(); }, [&] { return Delete(s); });
				return did == Retire::Did::kCollected;
			});
		}

		// ---- The order ----

		void Tick()
		{
			++tick;
			Engine();
			Between(0);
			SendOutReturned();
			Between(1);
			Frame();
			LookAtCells();
			Between(3);
			Tend();
			Check();
		}

		// a_point: 0 and 1 before our session's frame, where what comes from the others is told; later ones: the world's alone.
		void Between(int a_point)
		{
			Check();
			while (next < order.size() && failure.empty()) {
				const auto& event = order[next];
				if (tick < last + static_cast<std::uint64_t>(event.gap) || (tick == last + static_cast<std::uint64_t>(event.gap) && a_point < event.at) ||
					(event.what <= Do::kLoad && a_point > 1)) {
					return;
				}
				last = tick;
				++next;
				Happen(event);
				Check();
			}
		}

		void Happen(const Event& a_event)
		{
			auto&      one = friends[a_event.who];
			const bool outside = player != INTERIOR;
			const int  body = At(one.standIn);
			switch (a_event.what) {
			case Do::kJoin:
				one.here = true;
				break;
			case Do::kLeave:
				if (one.here) {
					Leave(a_event.who);
				}
				break;
			case Do::kRejoins:
				for (int i = 0; i < 3 && one.here; ++i) {
					Leave(a_event.who);
					one.here = true;
					FrameOf(a_event.who);
				}
				break;
			case Do::kLooks:
				if (one.id != 0) {
					TakeAway(a_event.who, true);
				}
				break;
			case Do::kLoad:
				LoadSave();
				break;
			case Do::kFriendGoes:
				one.at = a_event.cell;
				one.away = false;
				break;
			case Do::kFriendAway:
				one.away = true;
				break;
			case Do::kWalk:
				if (outside && inWorld && a_event.cell < OUTSIDE && cells[a_event.cell].attached) {
					player = a_event.cell;
				}
				break;
			case Do::kInside:
				if (outside && inWorld) {
					Through(INTERIOR);
				}
				break;
			case Do::kOutside:
				if (!outside && inWorld) {
					Through(a_event.cell % OUTSIDE);
				}
				break;
			case Do::kAttach:
				if (outside && a_event.cell < OUTSIDE) {
					Attach(a_event.cell);
				}
				break;
			case Do::kDetach:
				if (a_event.cell != player) {
					Detach(a_event.cell);
				}
				break;
			case Do::kUnload:
				if (a_event.cell != player) {
					Unload(a_event.cell);
				}
				break;
			case Do::kHeld:
				if (body >= 0 && slots[body].held == 0) {
					++slots[body].count;
					++slots[body].held;
					slots[body].heldTo = tick + 5 + a_event.cell * 20;
				}
				break;
			case Do::kPersistent:
				if (body >= 0 && outside && slots[body].parent != INTERIOR) {  // it is a worldspace's cell
					Insert(PERSISTENT, body);
				}
				break;
			}
		}

		void Leave(int a_friend)
		{
			TakeAway(a_friend);
			const auto at = friends[a_friend].at;
			friends[a_friend] = {};
			friends[a_friend].at = at;
		}

		void Through(int a_cell)
		{
			inWorld = false;
			worldAt = tick + 3 + Some(a_cell, 12);
			for (int cell = 0; cell <= INTERIOR; ++cell) {
				if (cell != a_cell) {
					Detach(cell);
				}
			}
			player = a_cell;
			Attach(a_cell);
		}

		void LoadSave()
		{
			for (auto& one : friends) {  // RemotePlayers::ForgetStandIns
				one.standIn = 0;
				one.id = 0;
				one.dressed = false;
			}
			graves.clear();
			attached.Clear();
			been.Clear();
			lost.Clear();
			for (int s = 0; s < SLOTS; ++s) {
				if (slots[s].live && slots[s].held > 0) {
					--slots[s].held;
					Drop(s);
				}
			}
			for (int cell = 0; cell < CELLS; ++cell) {
				Detach(cell);
				Unload(cell);
				cells[cell].put.clear();
			}
			while (failure.empty() && FreeLate()) {}
			if (std::ranges::any_of(slots, &Slot::live)) {
				Fail("not freed by a load");
			}
			cells[PERSISTENT].loaded = true;
			inWorld = true;
			Through(0);
		}

		// ---- What must hold ----

		void Check()
		{
			if (!failure.empty() || !std::exchange(changed, false)) {
				return;
			}
			std::array<int, SLOTS> due{};
			for (int c = 0; c < CELLS; ++c) {
				for (const auto& entry : cells[c].list) {
					const auto& slot = slots[entry.slot];
					if (!slot.live) {
						Fail(std::format("cell {} lists a freed one", c));
					} else if (slot.life != entry.life) {
						Fail(std::format("cell {} lists another one at a freed one's address", c));
					} else if (slot.given) {
						Fail(std::format("an entry left over: cell {} lists one we gave to the collector", c));
					}
					++due[entry.slot];
				}
			}
			for (const auto& handle : handles) {
				if (handle.used) {
					++due[handle.slot];
				}
			}
			for (int s = 0; s < SLOTS; ++s) {
				if (slots[s].live && slots[s].count != due[s] + slots[s].held) {
					Fail(std::format("{} counts and {} that hold it", slots[s].count, due[s] + slots[s].held));
				}
			}
		}

		std::string Left() const
		{
			if (!inWorld) {
				return "our player is not in the world";
			}
			if (!graves.empty()) {
				return "one on its way out waits for ever";
			}
			if (!pending.empty()) {
				return "one given to the collector is never freed";
			}
			std::array<int, SLOTS> wanted{};
			for (int i = 0; i < FRIENDS; ++i) {
				const auto& one = friends[i];
				const int   s = At(one.standIn);
				if (one.here && !one.away && (one.at == INTERIOR) == (player == INTERIOR) && (s < 0 || !slots[s].has3D || !cells[one.at].attached)) {
					return std::format("friend {} is not there", i);
				}
				if (s >= 0) {
					++wanted[s];
				}
			}
			for (int s = 0; s < SLOTS; ++s) {
				if (slots[s].live != (wanted[s] == 1)) {
					return "a body nobody has";
				}
			}
			for (int cell = 0; cell < CELLS; ++cell) {
				if (cells[cell].loaded && !cells[cell].put.empty()) {
					return "one put by with a loaded cell";
				}
			}
			for (const auto& body : lost.All()) {
				if (!InUse(body.id)) {
					return "one looked for that is nowhere";
				}
			}
			return {};
		}

		void SettleUntil(const char* a_where)
		{
			int  quiet = 0;
			auto left = Left();
			for (int i = 0; failure.empty() && quiet < 3; ++i) {
				if (i >= PATIENCE) {
					Fail(std::format("{}, {}: {}", "the cells have settled", a_where, left));
				}
				Tick();
				left = Left();
				quiet = left.empty() ? quiet + 1 : 0;
			}
		}

		void Settle(bool a_inside)
		{
			for (int i = 0; !inWorld && failure.empty() && i < 60; ++i) {
				Tick();
			}
			if (a_inside && player != INTERIOR) {
				Through(INTERIOR);
			} else if (!a_inside && player == INTERIOR) {
				for (auto& one : friends) {  // out first, so that nothing is left in there
					one.away = true;
				}
				SettleUntil("inside, the friends gone");
				Through(0);
			}
			for (int cell = 0; cell < OUTSIDE; ++cell) {
				if (a_inside) {
					Unload(cell);
				} else {
					Attach(cell);
				}
			}
			for (int i = 0; i < FRIENDS; ++i) {
				friends[i].away = false;
				friends[i].at = a_inside ? INTERIOR : i % OUTSIDE;
			}
			SettleUntil(a_inside ? "inside" : "outside");
			if (failure.empty() && !a_inside && (!lost.All().empty() || std::ranges::any_of(cells, [](const Cell& a_cell) { return !a_cell.put.empty(); }))) {
				Fail("a body is left in a cell for good");
			}
		}

		const std::vector<Event>& order;
		std::uint32_t             seed;
		Fault                     fault;
		std::string               failure;
		std::uint64_t             tick = 0;
		std::uint64_t             last = 0;
		std::size_t               next = 0;
		bool                      changed = false;

		std::array<Slot, SLOTS>  slots{};
		std::vector<int>         freeSlots;
		std::vector<Handle>      handles;
		std::array<Cell, CELLS>  cells{};
		std::vector<std::size_t> pending;
		std::uint32_t            lives = 0;
		int                      player = 0;
		bool                     inWorld = true;
		std::uint64_t            worldAt = 0;

		std::array<Friend, FRIENDS> friends{};
		std::vector<Grave>          graves;
		Retire::Lost                lost;
		CellRules::Attached         attached;
		CellRules::Been             been;
	};

	std::vector<Event> Order(std::uint32_t a_seed, bool a_persistent)
	{
		std::mt19937 random{ a_seed };
		const auto   pick = [&](int a_most) { return static_cast<int>(random() % static_cast<std::uint32_t>(a_most + 1)); };
		// The likelier ones stand more than once.
		constexpr std::array KINDS{ Do::kJoin, Do::kJoin, Do::kLeave, Do::kLeave, Do::kRejoins, Do::kLooks, Do::kLooks, Do::kLoad, Do::kFriendGoes, Do::kFriendGoes, Do::kFriendGoes,
			Do::kFriendAway, Do::kWalk, Do::kWalk, Do::kInside, Do::kInside, Do::kOutside, Do::kOutside, Do::kAttach, Do::kAttach, Do::kAttach, Do::kDetach, Do::kDetach, Do::kDetach,
			Do::kUnload, Do::kUnload, Do::kUnload, Do::kHeld };
		std::vector<Event> order;
		for (int i = 0; i < FRIENDS; ++i) {
			order.push_back({ .what = Do::kJoin, .who = i, .gap = pick(3) });
		}
		for (int left = 8 + pick(32); left > 0; --left) {
			const int length = pick(9);
			Event     event{ .what = KINDS[random() % KINDS.size()],
				.who = pick(FRIENDS - 1),
				.cell = pick(INTERIOR),
				.gap = length < 5 ? pick(2) : length < 9 ? pick(40) : 40 + pick(60),
				.at = pick(4) };
			if (a_persistent && pick(5) == 0) {
				event.what = Do::kPersistent;
			}
			order.push_back(event);
		}
		return order;
	}

	std::string Run(const std::vector<Event>& a_order, std::uint32_t a_seed, Fault a_fault, std::uint64_t* a_collected = nullptr)
	{
		World world{ a_order, a_seed, a_fault };
		auto  failure = world.Run();
		if (a_collected) {
			*a_collected += world.collected;
		}
		return failure;
	}

	// The order with every event left out that the failure does not need.
	std::vector<Event> Shortest(std::vector<Event> a_order, std::uint32_t a_seed, Fault a_fault)
	{
		for (std::size_t size = std::max<std::size_t>(a_order.size() / 2, 1);; size = std::max<std::size_t>(size / 2, 1)) {
			bool shorter = false;
			for (std::size_t from = 0; from < a_order.size();) {
				auto without = a_order;
				without.erase(without.begin() + static_cast<std::ptrdiff_t>(from), without.begin() + static_cast<std::ptrdiff_t>(std::min(from + size, without.size())));
				if (!Run(without, a_seed, a_fault).empty()) {
					a_order = std::move(without);
					shorter = true;
				} else {
					from += size;
				}
			}
			if (size == 1 && !shorter) {
				return a_order;
			}
		}
	}

	struct Found
	{
		std::uint32_t      seed = 0;
		std::string        what;  // empty: no order failed
		std::vector<Event> order;
		std::uint64_t      collected = 0;
	};

	Found Search(int a_orders, Fault a_fault, bool a_persistent)
	{
		Found found;
		for (std::uint32_t seed = 1; seed <= static_cast<std::uint32_t>(a_orders); ++seed) {
			const auto order = Order(seed, a_persistent);
			if (Run(order, seed, a_fault, &found.collected).empty()) {
				continue;
			}
			found.seed = seed;
			found.order = Shortest(order, seed, a_fault);
			found.what = Run(found.order, seed, a_fault);
			break;
		}
		return found;
	}

	void Print(const Found& a_found)
	{
		Test::Print("  seed %u: %s\n", a_found.seed, a_found.what.c_str());
		for (const auto& event : a_found.order) {
			Test::Print("    %s\n", Say(event).c_str());
		}
	}
}

TEST("stand-in model: in no order is one freed while listed or active, left over, doubled or kept waiting")
{
	const auto found = Search(ORDERS, Fault::kNone, false);
	if (!found.what.empty()) {
		Print(found);
	}
	CHECK(found.what.empty());
	CHECK(found.collected > static_cast<std::uint64_t>(ORDERS));  // the orders do take bodies all the way
}

TEST("stand-in model: one the persistent cell lists as well is never given to the collector")
{
	const auto found = Search(ORDERS / 4, Fault::kNone, true);
	if (!found.what.empty()) {
		Print(found);
	}
	CHECK(found.what.empty());
}

// BREAK: three faults put in, each found within a few orders and made short.
TEST("stand-in model: an entry left over, a count dropped too often and a collector's Add with no parent are each found")
{
	for (const auto& [fault, says] : { std::pair{ Fault::kEntryLeft, "an entry left over" }, std::pair{ Fault::kCountDropped, "1 counts and 2 that hold it" },
			 std::pair{ Fault::kNoParent, "an entry left over" } }) {
		const auto found = Search(50, fault, false);
		CHECK(found.what.contains(says));
		CHECK(!found.order.empty());
		CHECK(found.order.size() <= 3);
		if (!found.what.contains(says) || found.order.size() > 3) {
			Print(found);
		}
	}
}

TEST("stand-in model wiring: the graveyard takes its steps through the same header")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "game" / "RemotePlayers.cpp"));
	CHECK(code.contains("struct Grave : Retire::Leaving"));
	CHECK(code.contains("Retire::Since(a_grave, {"));
	CHECK(code.contains("Retire::Advance("));
	CHECK(!code.contains("Retire::Next("));
}
