#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>

// Giving a friend beside us something by hand (docs/DESIGN.md, "Giving a friend something"), the parts that need no game:
// when a press on a friend opens the window, when the window is over, and whether what is in it goes to them. The game's
// side is src/game/Trade.cpp. What is given is a dropped item with a name on it (Protocol::DroppedItem::receiverId), so all
// that holds for those holds here (DropRules.h, common/DropStore.h). Tests: tests/TradeTests.cpp.
namespace TradeRules
{
	using Clock = std::chrono::steady_clock;

	// How far off the friend may be as the window closes (units). Further, and what was in it stays ours.
	inline constexpr float REACH = 2048.0f;
	// Stacks given at once (Budget). The server takes 32 drops at once and four a second after that (Peer::dropBudget), and our
	// player's own drops come out of the same.
	inline constexpr std::size_t MOST = 24;
	// The window is asked for, and the game opens it some frames later, or never (another menu was first).
	inline constexpr auto OPENS_WITHIN = std::chrono::seconds(2);
	// From the close to the moment its things move: whoever else waits for a menu to shut has had their turn (a lent thing put in
	// it is taken out by then: WorldObjects).
	inline constexpr auto SETTLE = std::chrono::milliseconds(250);

	struct Person
	{
		bool stands = false;  // in the world, seen and on their feet
		bool busy = false;    // our player alone: on a horse, sitting, in a scene, in a fight
	};

	// Whether a press on the friend opens the window, and the prompt under their name says so.
	[[nodiscard]] constexpr bool Offers(bool a_session, bool a_windowOut, const Person& a_us, const Person& a_friend)
	{
		return a_session && !a_windowOut && a_us.stands && !a_us.busy && a_friend.stands;
	}

	// Whether what is in the window goes to the friend, or back into our player's pack.
	[[nodiscard]] constexpr bool Goes(bool a_session, bool a_weStand, bool a_friendStands, bool a_samePlace, float a_distance)
	{
		return a_session && a_weStand && a_friendStands && a_samePlace && a_distance >= 0.0f && a_distance <= REACH;
	}

	// The window, from the press to its things on their way.
	class Window
	{
	public:
		enum class Step : std::uint8_t
		{
			kNone,    // there is none
			kWait,
			kSettle,  // it is over: its things move now, once
		};

		void Asked(Clock::time_point a_now)
		{
			out = true;
			seen = false;
			since = a_now;
		}

		// a_shown: the game's container menu is open on our container now.
		[[nodiscard]] Step Look(bool a_shown, Clock::time_point a_now)
		{
			if (!out) {
				return Step::kNone;
			}
			if (a_shown) {
				seen = true;
				since = a_now;
				return Step::kWait;
			}
			return a_now - since >= (seen ? settle : Clock::duration{ OPENS_WITHIN }) ? Step::kSettle : Step::kWait;
		}

		void Over()
		{
			out = false;
			settle = SETTLE;
		}

		// For a test: this window's things move only so long after it shut, so that something can happen before they do.
		void Hold(Clock::duration a_for) { settle = a_for; }

		[[nodiscard]] bool Out() const { return out; }

	private:
		bool              out = false;
		bool              seen = false;  // it was open
		Clock::time_point since{};       // asked for, or last seen open
		Clock::duration   settle = SETTLE;
	};

	// How many stacks may go now. The server takes 32 drops at once and 4 a second after that (common/server/Drops.cpp); one it refused
	// would lie at the friend's feet in our world alone. So MOST at once, and 3 a second after.
	class Budget
	{
	public:
		static constexpr double A_SECOND = 3.0;

		[[nodiscard]] std::size_t Left(Clock::time_point a_now) const
		{
			const auto back = std::chrono::duration<double>(a_now - at).count() * A_SECOND;
			return static_cast<std::size_t>(std::clamp(static_cast<double>(left) + back, 0.0, static_cast<double>(MOST)));
		}
		void Spent(std::size_t a_count, Clock::time_point a_now)
		{
			left = Left(a_now) - (std::min)(Left(a_now), a_count);
			at = a_now;
		}

	private:
		std::size_t       left = MOST;
		Clock::time_point at{};
	};
}
