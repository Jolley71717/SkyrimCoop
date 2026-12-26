#include "game/EngineDelete.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "game/CellLists.h"
#include "game/LocalPlayer.h"

#include <algorithm>
#include <format>
#include <mutex>
#include <utility>
#include <vector>

namespace EngineDelete
{
	namespace
	{
		using RefFlag = RE::TESForm::InGameFormFlag;

		struct Given
		{
			RE::ObjectRefHandle handle;  // the one the collector lists it under
			Kind                kind = Kind::kActor;
		};
		// All of this is the main thread's (GameThread.h, MainThread.h). Locked all the same: its callers hold locks of their
		// own, not one between them. Never held while the engine is called to delete.
		std::mutex          lock;
		std::vector<Given>  waiting;
		DeleteRules::Counts counts;

		constexpr std::size_t Index(Kind a_kind)
		{
			return static_cast<std::size_t>(std::to_underlying(a_kind));
		}

		std::vector<DeleteRules::Step> PlanFor(RE::TESObjectREFR* a_ref, Kind a_kind, bool a_saving, bool a_mayWait)
		{
			using Flag = RE::TESForm::RecordFlags;
			return DeleteRules::Plan({
				.runtime = FormIds::IsRuntime(a_ref->GetFormID()),
				.wasForced = a_ref->inGameFormFlags.all(RefFlag::kRefOriginalPersistent),
				.persistent = (a_ref->GetFormFlags() & Flag::kPersistent) != 0,
				.temporary = (a_ref->GetFormFlags() & Flag::kTemporary) != 0,
				.inWorld = LocalPlayer::InWorld(),
				.saving = a_saving,
				.mayWait = a_mayWait,
				.listed = CellRules::MayCollect(ListingOf(a_ref), a_kind == Kind::kActor),
			});
		}

		void SetMark(RE::TESObjectREFR* a_ref, RefFlag a_flag, bool a_on)
		{
			using set_t = void(RE::TESForm*, std::uint16_t, bool);
			static REL::Relocation<set_t> setFlag{ REL::RelocationID(14506, 14664) };  // +1E6B60; SE +1955A0
			setFlag(a_ref, static_cast<std::uint16_t>(a_flag), a_on);
		}

		void Collect(RE::TESObjectREFR* a_ref, Kind a_kind)
		{
			const auto id = a_ref->GetFormID();
			RE::GarbageCollector::GetSingleton()->Add(a_ref, true);  // +64DAB0; SE +5AA050
			// Add made it a new handle as it listed it. With none it was not listed, and asking for one would make one,
			// which holds the reference: it goes when the last pointer to it does.
			CellLists::CheckGone(a_ref, id);
			const bool listed = a_ref->IsHandleValid();
			const auto handle = listed ? a_ref->GetHandle() : RE::ObjectRefHandle{};
			std::scoped_lock l{ lock };
			++counts.given[Index(a_kind)];
			if (listed) {
				waiting.push_back({ .handle = handle, .kind = a_kind });
			} else {
				logs::warn("Delete: {:08X} was given to the game's collector and not listed", id);
			}
		}
	}

	CellRules::Listing ListingOf(const RE::TESObjectREFR* a_ref)
	{
		return CellLists::Look(a_ref);
	}

	bool MayNow(RE::TESObjectREFR* a_ref, Kind a_kind, bool a_saving)
	{
		return a_ref && !PlanFor(a_ref, a_kind, a_saving, true).empty();
	}

	Done Delete(RE::TESObjectREFR* a_ref, Kind a_kind, bool a_saving, bool a_mayWait)
	{
		if (!a_ref) {
			return Done::kMarked;
		}
		const auto steps = PlanFor(a_ref, a_kind, a_saving, a_mayWait);
		if (steps.empty()) {
			return Done::kWait;
		}
		auto done = Done::kMarked;
		ActionLog::Did("delete", a_ref);
		for (const auto step : steps) {
			switch (step) {
			case DeleteRules::Step::kFlagDeleted:
				a_ref->SetDelete(true);
				break;
			case DeleteRules::Step::kClearForced:
				SetMark(a_ref, RefFlag::kRefOriginalPersistent, false);
				break;
			case DeleteRules::Step::kWantsDelete:
				SetMark(a_ref, RefFlag::kWantsDelete, true);
				break;
			case DeleteRules::Step::kCollect:
				Collect(a_ref, a_kind);
				done = Done::kCollected;
				break;
			}
		}
		return done;
	}

	void Tick()
	{
		std::scoped_lock l{ lock };
		std::erase_if(waiting, [](const Given& a_given) {
			if (a_given.handle.get()) {
				return false;
			}
			++counts.freed[Index(a_given.kind)];
			return true;
		});
	}

	void Forget()
	{
		std::scoped_lock l{ lock };
		waiting.clear();
	}

	std::size_t Waiting(Kind a_kind)
	{
		std::scoped_lock l{ lock };
		return static_cast<std::size_t>(std::ranges::count(waiting, a_kind, &Given::kind));
	}

	std::string Describe()
	{
		std::string out;
		DeleteRules::Counts said;
		{
			std::scoped_lock l{ lock };
			said = counts;
		}
		for (const auto& [kind, name] : { std::pair{ Kind::kActor, "actors" }, std::pair{ Kind::kItem, "items" }, std::pair{ Kind::kMarker, "markers" } }) {
			out += std::format("{}{}: given={} freed={} waiting={}", out.empty() ? "" : " | ", name, said.given[Index(kind)], said.freed[Index(kind)], Waiting(kind));
		}
		return out + " | " + CellLists::Describe();
	}
}
