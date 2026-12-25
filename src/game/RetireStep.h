#pragma once

#include "game/CellRules.h"
#include "game/Retire.h"

#include <chrono>
#include <cstdint>
#include <optional>

// One step of a stand-in on its way out (Retire.h says when, this says in which order), with what the game does passed in as
// calls: RemotePlayers' Tend passes the game's, tests/StandInModelTests.cpp a model's. No game here.
namespace Retire
{
	using Clock = std::chrono::steady_clock;

	// What is kept of one from tick to tick, as far as the steps need it.
	struct Leaving
	{
		Clock::time_point                placedAt{};  // long ago for one this game did not place
		std::optional<Clock::time_point> disabledAt;
		std::uint64_t                    disabledTick = 0;
		bool                             deleted = false;
		bool                             heldNow = false;  // its cell is not attached or only just, or a load: out of sight (MayTouch)
		CellRules::Refusal               refusal;          // the cells do not list it right: it is not given to the collector
	};

	// a_facts: what the game says of it now. What is known of it from before is filled in.
	[[nodiscard]] inline Facts Since(const Leaving& a_one, Facts a_facts, Clock::time_point a_now, std::uint64_t a_tick)
	{
		a_facts.sincePlaced = a_now - a_one.placedAt;
		a_facts.sinceDisabled = a_one.disabledAt ? std::optional{ a_now - *a_one.disabledAt } : std::nullopt;
		a_facts.ticksSinceDisabled = a_one.disabledAt ? a_tick - a_one.disabledTick : 0;
		return a_facts;
	}

	enum class Did
	{
		kWaits,      // Next said so
		kPutOff,     // it is due to be deleted, and is not yet: asked again at a later tick
		kDisabled,
		kMarked,     // marked for deletion only: held until the game frees it
		kCollected,  // given to the game to free: it is let go of
	};

	// a_disable(): the game's disable, run now. a_listing(): how the cells list it (CellRules::Listing).
	// a_refused(listing, say): they do not list it right. a_mayDelete(): whether anything would be done to delete it now.
	// a_delete(): deleted; whether it was given to the collector.
	template <class Disable, class Listing, class Refused, class MayDelete, class Delete>
	Did Advance(Leaving& a_one, const Facts& a_facts, Clock::time_point a_now, std::uint64_t a_tick, Disable&& a_disable, Listing&& a_listing, Refused&& a_refused,
		MayDelete&& a_mayDelete, Delete&& a_delete)
	{
		switch (Next(a_facts)) {
		case Step::kDisable:
			a_disable();
			a_one.disabledAt = a_now;
			a_one.disabledTick = a_tick;
			return Did::kDisabled;
		case Step::kDelete:
			if (!a_one.refusal.Due(a_now)) {
				return Did::kPutOff;
			}
			if (const CellRules::Listing listing = a_listing(); !CellRules::MayCollect(listing, true)) {
				a_refused(listing, a_one.refusal.Refused(a_now));
				return Did::kPutOff;
			}
			if (!a_mayDelete()) {
				return Did::kPutOff;
			}
			if (a_delete()) {
				return Did::kCollected;
			}
			a_one.deleted = true;
			return Did::kMarked;
		case Step::kWait:
			break;
		}
		return Did::kWaits;
	}
}
