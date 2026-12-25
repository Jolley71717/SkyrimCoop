#pragma once

#include "game/CellRules.h"

#include <cstdint>
#include <string>

namespace RE
{
	class Actor;
	class TESBoundObject;
	class TESObjectCELL;
	class TESObjectREFR;
}

// What the cells round our player list (CellRules.h says why it is looked at). Only read here, each list under its cell's
// own lock, and by address alone: an entry may name a reference that is freed. Main thread.
namespace CellLists
{
	// Each tick, session or not, before anything of ours is taken out of the world.
	void Tick();
	// A load: the world and its cells are let go of.
	void Forget();

	// How many ticks a cell has been attached (CellRules::SETTLE_TICKS); none for no cell.
	[[nodiscard]] std::uint64_t AttachedTicks(const RE::TESObjectCELL* a_cell);

	// A reference of ours is in that cell now, or was until now.
	void Note(const RE::TESObjectREFR* a_ref, const RE::TESObjectCELL* a_cell);

	// How a reference of ours is listed: in its parent, in the cells it has been in, and in those round our player.
	[[nodiscard]] CellRules::Listing Look(const RE::TESObjectREFR* a_ref);
	// After the collector took it: said loudly when a cell looked at still lists it.
	void CheckGone(const RE::TESObjectREFR* a_ref, std::uint32_t a_id);

	// TESObjectREFR::PlaceObjectAtMe at our player for a base that makes an actor; none: the game made none. Said loudly
	// when a cell had its address listed already. The caller holds it while it works on it.
	[[nodiscard]] RE::NiPointer<RE::Actor> PlaceActor(RE::TESBoundObject* a_base);

	// `collect`: how often each was found.
	[[nodiscard]] std::string Describe();
}
