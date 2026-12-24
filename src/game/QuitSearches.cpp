#include "game/QuitSearches.h"

#include "game/QuitSearchRules.h"

#include <thread>

namespace QuitSearches
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		// The game's manager of path searches: what the hold is made of (+11F60B0, +11F59B0; SE +10E2810, +10E2110). Only read here.
		struct Manager
		{
			std::byte     unk00[0x38];
			std::uint32_t running;  // 38: searches under way, counted by each one itself (+11F44D0; SE +10E0C80)
		};
		static_assert(offsetof(Manager, running) == 0x38);

		// The hold in the game's own pieces, as it takes it while it goes on playing (+64FA90; SE +5AB8A0): asked for, then looked at
		// after each update. Not the one call it makes before a save (+11F3A00), which waits without a limit and keeps the manager's
		// lock meanwhile. A search put off by the hold stays in its queue, and the shutdown's own cancel empties that (+EC5CB0).
		class Engine
		{
		public:
			Engine()
			{
				static const REL::Relocation<Manager** (*)()> get{ REL::RelocationID(29765, 30584) };  // +4D45C0; SE +470860
				manager = get();
			}

			bool Ready() const { return manager && *manager; }

			void Ask()
			{
				static const REL::Relocation<void (*)(Manager**)> ask{ REL::RelocationID(88946, 91401) };  // +11F39B0; SE +10E05E0
				ask(manager);
			}

			void Step()
			{
				static const REL::Relocation<void (*)(Manager**, void*)> update{ REL::RelocationID(88945, 91400) };  // +11F3950; SE +10E0580
				update(manager, nullptr);  // as the game's frame calls it (+6593E3)
			}

			bool Held() const
			{
				static const REL::Relocation<bool (*)(Manager**)> held{ REL::RelocationID(88948, 91403) };  // +11F3B10; SE +10E0690
				return held(manager);
			}

			QuitSearchRules::Duration Waited() const { return std::chrono::duration_cast<QuitSearchRules::Duration>(Clock::now() - began); }

			void Rest() const { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }

			std::uint32_t Running() const { return Ready() ? (*manager)->running : 0; }

		private:
			Manager**         manager = nullptr;
			Clock::time_point began = Clock::now();
		};
	}

	void Hold()
	{
		Engine     engine;
		const auto before = engine.Running();
		const auto result = QuitSearchRules::Hold(engine);
		switch (result.outcome) {
		case QuitSearchRules::Outcome::kNoManager:
			logs::info("Quit: the game has no path searches to hold");
			break;
		case QuitSearchRules::Outcome::kHeld:
			logs::info("Quit: path searches on hold after {} ms ({} ran as it was asked for)", result.waited.count(), before);
			break;
		case QuitSearchRules::Outcome::kLimit:
			logs::warn("Quit: {} path search(es) still running after {} ms ({} ran as the hold was asked for): not waited for any longer", engine.Running(), result.waited.count(), before);
			break;
		}
	}
}
