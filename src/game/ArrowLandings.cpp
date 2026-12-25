#include "game/ArrowLandings.h"

#include "game/ArrowLandingRules.h"
#include "game/EntryHook.h"

#include <format>

namespace ArrowLandings
{
	namespace
	{
		using AddFn = void (*)(void*, RE::Projectile*);

		AddFn                   original = nullptr;
		ArrowLandingRules::Gate gate;

		void Add(void* a_manager, RE::Projectile* a_arrow)
		{
			gate.Pass([&] { original(a_manager, a_arrow); });
		}
	}

	void Install()
	{
		if (original) {
			return;
		}
		const auto     entry = REL::RelocationID(42916, 44096).address();  // +7F8670; SE +74A620
		constexpr auto WHO = "Arrow landings"sv;
		constexpr auto WHAT = "adding of a landed arrow"sv;
		constexpr auto LOST = "the game's own fault with many arrows landing at once is not mended here"sv;
		if (REL::Module::IsSE()) {
			EntryHook::Hook(entry, ArrowLandingRules::START_SE, &Add, original, WHO, WHAT, LOST);
		} else {
			EntryHook::Hook(entry, ArrowLandingRules::START_AE, &Add, original, WHO, WHAT, LOST);
		}
	}

	std::string Describe()
	{
		return std::format("adds={} met={}", gate.Adds(), gate.Met());
	}
}
