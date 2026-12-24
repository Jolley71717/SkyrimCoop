#include "game/QuitPairs.h"

namespace QuitPairs
{
	namespace
	{
		// The game's registry of running paired animations: its list and its lock (read in +5503F0; SE +4ED8E0).
		struct Registry
		{
			std::uint64_t               unk00;    // 00
			RE::BSTArray<std::uint8_t*> running;  // 08
			mutable RE::BSReadWriteLock lock;     // 20
		};
		static_assert(offsetof(Registry, running) == 0x08 && offsetof(Registry, lock) == 0x20);

		// How many are in a running pair. Each pair (BGSSynchronizedAnimationInstance) has its own lock at +10 and the
		// number of those in it at +70, as the game's own question about one actor reads them (+54D4C0; SE +4EAE10).
		std::uint32_t Count(const Registry& a_registry)
		{
			std::uint32_t         count = 0;
			RE::BSReadLockGuard   list{ a_registry.lock };
			for (const auto pair : a_registry.running) {
				if (pair) {
					RE::BSReadLockGuard one{ *reinterpret_cast<RE::BSReadWriteLock*>(pair + 0x10) };
					count += *reinterpret_cast<const std::uint32_t*>(pair + 0x70);
				}
			}
			return count;
		}
	}

	void End()
	{
		static REL::Relocation<Registry**> registry{ REL::RelocationID(514960, 401100) };  // +31DF410; SE +2EFF990
		if (!*registry) {
			logs::info("Quit: running pairs were not looked for");
			return;
		}
		const auto before = Count(**registry);
		if (before) {
			// What the game calls itself to end every pair when it empties the world before it loads a save (+61CFB0, number 3EC, from
			// +61CE50). It asks nobody's process list, so somebody left behind in another place is found too.
			using func_t = void (*)(Registry*);
			static REL::Relocation<func_t> endAll{ REL::RelocationID(32060, 32814) };  // +550C40; SE +4EE0F0
			endAll(*registry);
		}
		logs::info("Quit: {} in a running pair, {} after the game ended them all", before, before ? Count(**registry) : 0);
	}
}
