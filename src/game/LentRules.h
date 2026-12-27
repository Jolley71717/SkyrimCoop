#pragma once

#include "Protocol.h"

#include <chrono>
#include <cstdint>
#include <map>

// A dragon that one game made as it ran and a friend tamed (docs/DESIGN.md, "Riding dragons"): the tamer's game runs it under its maker's
// key, the copy it had placed a real one from then on. Its maker's game shows it through its own dragon, which stays in its world; the
// others go on with their copies. Once its maker's has it no more it gets the tamer's own key (NpcMade::was). The rules, free of the
// game: tests/LentTests.cpp; the server's half is common/NpcBook.h and common/MadeBook.h, the game's src/game/NpcSync.cpp.
namespace LentRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// One nobody runs after its tamer's game did waits so long for its maker's before a friend's keeps its copy of it: a little over the
	// server's own wait (MadeBook::BACK_WAIT), which holds what made it for its maker till then.
	inline constexpr auto HAND_BACK = 6s;
	// States by a name one had before are dropped for so long after it got another. The server gives the old one out again later than
	// that (MadeBook::RENAME_WAIT).
	inline constexpr auto OLD_NAME = 8s;

	[[nodiscard]] constexpr bool Ours(const Protocol::NpcKey& a_key, std::uint32_t a_us) { return a_key.IsSpawn() && a_key.spawner == a_us; }
	[[nodiscard]] constexpr bool Friends(const Protocol::NpcKey& a_key, std::uint32_t a_us) { return a_key.IsSpawn() && a_key.spawner != a_us; }

	// Who ran it before nobody did was not its maker's game (a_was: that one; 0: nobody): it waits for its maker's.
	[[nodiscard]] constexpr bool GoesBack(const Protocol::NpcKey& a_key, std::uint32_t a_was) { return a_key.IsSpawn() && a_was != 0 && a_was != a_key.spawner; }

	// One of a friend's that we run and the scan did not see in our loaded world: what becomes of it.
	enum class Unseen : std::uint8_t
	{
		kStay,     // our player's tamed one, or our own NPC that showed it: left as it is
		kForget,   // no more in our world
		kTakeOut,  // a copy we placed: out, as any copy
	};
	[[nodiscard]] constexpr Unseen WhenUnseen(bool a_there, bool a_own, bool a_kept)
	{
		return !a_there ? Unseen::kForget : a_own || a_kept ? Unseen::kStay : Unseen::kTakeOut;
	}

	// The names some had before.
	class OldNames
	{
	public:
		void Add(const Protocol::NpcKey& a_key, Clock::time_point a_now)
		{
			std::erase_if(names, [&](const auto& a_one) { return a_now - a_one.second >= OLD_NAME; });
			names[a_key] = a_now;
		}
		[[nodiscard]] bool Has(const Protocol::NpcKey& a_key, Clock::time_point a_now) const
		{
			const auto it = names.find(a_key);
			return it != names.end() && a_now - it->second < OLD_NAME;
		}
		void Clear() { names.clear(); }

	private:
		std::map<Protocol::NpcKey, Clock::time_point> names;
	};
}
