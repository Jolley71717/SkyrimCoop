#include "game/Collect.h"

#include "FormIds.h"
#include "game/LocalPlayer.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <utility>
#include <vector>

namespace Collect
{
	namespace
	{
		struct Given
		{
			RE::ObjectRefHandle handle;  // the one the collector lists it under
			RE::FormID          id = 0;  // as it was
			Kind                kind = Kind::kActor;
		};
		std::vector<Given>   waiting;
		CollectRules::Counts counts;

		constexpr std::size_t Index(Kind a_kind)
		{
			return static_cast<std::size_t>(std::to_underlying(a_kind));
		}
	}

	Answer Ask(const RE::TESObjectREFR* a_ref, bool a_saving)
	{
		if (!a_ref) {
			return Answer::kMarkOnly;
		}
		using Flag = RE::TESForm::RecordFlags;
		return CollectRules::Judge({
			.madeHere = FormIds::IsRuntime(a_ref->GetFormID()),
			.temporary = (a_ref->GetFormFlags() & Flag::kTemporary) != 0,
			.persistent = (a_ref->GetFormFlags() & Flag::kPersistent) != 0,
			.inWorld = LocalPlayer::InWorld(),
			.saving = a_saving,
		});
	}

	void Give(RE::TESObjectREFR* a_ref, Kind a_kind)
	{
		const auto collector = RE::GarbageCollector::GetSingleton();
		if (!a_ref || !collector) {
			return;
		}
		const auto id = a_ref->GetFormID();
		collector->Add(a_ref, true);  // +64DAB0; SE +5AA050
		++counts.given[Index(a_kind)];
		// Add made it a new handle as it listed it. With none it was not listed, and asking for one would make one, which
		// holds the reference: it goes when the last pointer to it does.
		if (a_ref->IsHandleValid()) {
			waiting.push_back({ .handle = a_ref->GetHandle(), .id = id, .kind = a_kind });
		} else {
			logs::warn("Collect: {:08X} was given to the game's collector and not listed", id);
		}
	}

	void Tick()
	{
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
		waiting.clear();
	}

	std::size_t Waiting(Kind a_kind)
	{
		return static_cast<std::size_t>(std::ranges::count(waiting, a_kind, &Given::kind));
	}

	std::string Describe()
	{
		std::string out;
		for (const auto& [kind, name] : { std::pair{ Kind::kActor, "actors" }, std::pair{ Kind::kItem, "items" }, std::pair{ Kind::kMarker, "markers" } }) {
			out += std::format("{}{}: given={} freed={} waiting={}", out.empty() ? "" : " | ", name, counts.given[Index(kind)], counts.freed[Index(kind)], Waiting(kind));
		}
		return out;
	}
}
