#include "game/CellLists.h"

#include "game/GameThread.h"
#include "game/LocalPlayer.h"

#include <algorithm>
#include <format>
#include <vector>

namespace CellLists
{
	namespace
	{
		// All of it the main thread's (the tick, and the calls of ours that place and delete).
		CellRules::Attached attached;
		CellRules::Been     been;
		std::uint64_t       placed = 0;  // actors placed and looked at
		std::uint64_t       stale = 0;   // ... at an address a cell had listed already
		std::uint64_t       left = 0;    // given to the collector and listed still

		// The cells the game holds round our player: the interior, the grid outside, our player's own and the worldspace's
		// persistent one. Each once.
		std::vector<RE::TESObjectCELL*> Around()
		{
			std::vector<RE::TESObjectCELL*> cells;
			const auto                      add = [&](RE::TESObjectCELL* a_cell) {
				if (a_cell && std::ranges::find(cells, a_cell) == cells.end()) {
					cells.push_back(a_cell);
				}
			};
			if (const auto tes = RE::TES::GetSingleton()) {
				add(tes->interiorCell);
				const auto grid = tes->gridCells;
				for (std::uint32_t x = 0; grid && x < grid->length; ++x) {
					for (std::uint32_t y = 0; y < grid->length; ++y) {
						add(grid->GetCell(x, y));
					}
				}
			}
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				add(player->GetParentCell());
				const auto world = player->GetWorldspace();
				add(world ? world->persistentCell : nullptr);
			}
			return cells;
		}

		// Every address a cell lists. The set is gone through here and not with ForEachReference: nothing of an entry is
		// read or held, as it may be freed.
		template <class Fn>
		void ForEachAddress(const RE::TESObjectCELL* a_cell, Fn&& a_do)
		{
			const auto&         data = a_cell->GetRuntimeData();
			RE::BSSpinLockGuard locked{ data.spinLock };
			for (const auto& entry : data.references) {
				a_do(static_cast<const void*>(entry.get()));
			}
		}

		std::size_t Entries(const RE::TESObjectCELL* a_cell, const void* a_address)
		{
			std::size_t count = 0;
			ForEachAddress(a_cell, [&](const void* a_one) { count += a_one == a_address ? 1 : 0; });
			return count;
		}

		// Those round our player and those the reference has been in, its parent left out.
		std::vector<RE::TESObjectCELL*> Others(std::uint32_t a_id, const RE::TESObjectCELL* a_parent)
		{
			auto cells = Around();
			for (const auto id : been.Of(a_id)) {
				const auto cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(id);
				if (cell && std::ranges::find(cells, cell) == cells.end()) {
					cells.push_back(cell);
				}
			}
			std::erase(cells, a_parent);
			return cells;
		}
	}

	void Tick()
	{
		if (!LocalPlayer::InWorld()) {
			attached.Clear();  // a load: each cell begins again
			return;
		}
		std::vector<std::uint32_t> now;
		for (const auto cell : Around()) {
			if (cell->IsAttached()) {
				now.push_back(cell->GetFormID());
			}
		}
		attached.Look(now, GameThread::Ticks());
	}

	void Forget()
	{
		attached.Clear();
		been.Clear();
	}

	std::uint64_t AttachedTicks(const RE::TESObjectCELL* a_cell)
	{
		return a_cell && a_cell->IsAttached() ? attached.Ticks(a_cell->GetFormID(), GameThread::Ticks()) : 0;
	}

	void Note(const RE::TESObjectREFR* a_ref, const RE::TESObjectCELL* a_cell)
	{
		if (a_ref && a_cell) {
			been.In(a_ref->GetFormID(), a_cell->GetFormID());
		}
	}

	CellRules::Listing Look(const RE::TESObjectREFR* a_ref)
	{
		const auto       parent = a_ref->GetParentCell();
		CellRules::Found found{ .parent = parent != nullptr, .inParent = parent ? Entries(parent, a_ref) : 0 };
		for (const auto cell : Others(a_ref->GetFormID(), parent)) {
			found.elsewhere += Entries(cell, a_ref);
		}
		return CellRules::Judge(found);
	}

	void CheckGone(const RE::TESObjectREFR* a_ref, std::uint32_t a_id)
	{
		for (const auto cell : Others(a_id, nullptr)) {
			if (Entries(cell, a_ref) != 0) {
				++left;
				logs::error("Cells: STALE ENTRY LEFT: {:08X} was given to the game to free and cell {:08X} still lists its address ({} so far)", a_id, cell->GetFormID(), left);
			}
		}
		been.Start(a_id);  // the id may be the next one's
	}

	RE::NiPointer<RE::Actor> PlaceActor(RE::TESBoundObject* a_base)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !a_base) {
			return nullptr;
		}
		CellRules::Addresses before;
		for (const auto cell : Around()) {
			ForEachAddress(cell, [&](const void* a_one) { before.Add(a_one, cell->GetFormID()); });
		}
		const auto made = player->PlaceObjectAtMe(a_base, false);
		const RE::NiPointer<RE::Actor> actor{ made ? made->As<RE::Actor>() : nullptr };
		if (!actor) {
			return nullptr;
		}
		++placed;
		const auto id = actor->GetFormID();
		if (const auto cell = before.ListedBy(actor.get())) {
			++stale;
			logs::error("Cells: STALE ENTRY FOUND: {:08X} was placed at an address cell {:08X} already listed, from one freed before it: the game may free it while it is in use ({} so far)",
				id, *cell, stale);
		}
		been.Start(id);
		Note(actor.get(), actor->GetParentCell());
		Note(actor.get(), player->GetParentCell());
		return actor;
	}

	std::string Describe()
	{
		return std::format("cells: placed={} staleFound={} staleLeft={}", placed, stale, left);
	}
}
