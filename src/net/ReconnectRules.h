#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

// When this game goes back by itself into a friend's session it lost, and when it does not (docs/DESIGN.md, "Getting back
// in"). Session.cpp tells it what happened and does what it says; the game, Steam and the network are not in here, so
// every case is unit tested (tests/ReconnectTests.cpp).
//
// After F4Multiplayer's, which tries every 5 seconds for as long as it takes. What went wrong there is why this one stops:
// a friend left waiting who loaded another save took it into the session, and a host who came back with another character
// got the friend back into a story that was not theirs. So a try is given up for good once the player's own world changes,
// and a session that is not the one lost is left again before anything of it is heard. Nor does it go on where being let in
// is what ends it: two games with one identity (a copied or synced Documents folder) each take the other's place.
namespace ReconnectRules
{
	using Clock = std::chrono::steady_clock;

	inline constexpr auto DELAY = std::chrono::seconds{ 5 };   // from a lost connection, or a try that failed, to the next try
	inline constexpr auto WITHIN = std::chrono::minutes{ 5 };  // no try begins later than this after the connection was lost

	inline constexpr auto QUICK = std::chrono::seconds{ 15 };  // lost this soon after being let in: let in for nothing
	inline constexpr int  MOST_QUICK = 3;                      // that often in a row, and it stops

	// How a connection to a host ended.
	enum class End : std::uint8_t
	{
		kLost,        // nothing more was heard, or no answer came at all
		kHostClosed,  // the host said goodbye: it stopped hosting
		kTurnedAway,  // the host said no, and why
		kHosted,      // the host was this game itself
	};

	// a_hosted: the host was this game; a_told: the host said why; a_goodbye: the connection ended with a goodbye; a_wasIn: we
	// had been let in; a_waiting: we were told that the host is asked. The server also says goodbye to one who is slow to say
	// hello (a long load just then), so before either a goodbye does not mean that the host stopped.
	[[nodiscard]] constexpr End HowEnded(bool a_hosted, bool a_told, bool a_goodbye, bool a_wasIn, bool a_waiting)
	{
		return a_hosted ? End::kHosted : a_told ? End::kTurnedAway : a_goodbye && (a_wasIn || a_waiting) ? End::kHostClosed : End::kLost;
	}

	enum class Do : std::uint8_t
	{
		kNothing,
		kTry,          // connect again now
		kSaySteam,     // Steam's own connection is down: say so, once each time it goes
		kSaySteamBack,
		kGiveUp,       // it took too long: say so. Nothing more is tried
	};

	class Keeper
	{
	public:
		// The player joins a session, by their own hand or a friend's invite: what was tried before is over.
		void Join() { *this = Keeper{}; }

		// The player left, called it off or hosts; the tries are over.
		void Stop() { *this = Keeper{}; }

		// Let into a session. False when it is another one than the one that was lost: the caller leaves it at once.
		bool Welcomed(std::uint64_t a_session, Clock::time_point a_now)
		{
			const bool same = !lostSession || *lostSession == a_session;
			const int  soFar = quick;
			*this = Keeper{};
			if (same) {
				session = a_session;
				letIn = a_now;
				quick = soFar;
			}
			return same;
		}

		// The connection to the host ended, or a try did. True when it will be tried again.
		bool Ended(End a_end, bool a_inWorld, Clock::time_point a_now)
		{
			if (a_end != End::kLost) {
				Stop();
				return false;
			}
			if (const auto in = std::exchange(letIn, std::nullopt)) {
				quick = a_now - *in < QUICK ? quick + 1 : 0;
				if (quick >= MOST_QUICK) {
					Stop();
					return false;
				}
			}
			if (!since) {
				since = a_now;
				lostSession = std::exchange(session, std::nullopt);
				hadWorld = a_inWorld;
			}
			next = a_now + DELAY;
			return true;
		}

		// The player's world went: a save chosen in the menu, a new game, the main menu. True when that ends the tries. Not for
		// one who was at the main menu when the connection was lost, or never came up: their first load is on the way in.
		bool WorldGone()
		{
			if (!since || !hadWorld) {
				return false;
			}
			Stop();
			return true;
		}

		// Once a tick while Trying(). a_connecting: a try is under way. a_steamDown: the way to the host is Steam's, and our Steam
		// has no connection to its servers.
		Do Step(Clock::time_point a_now, bool a_inWorld, bool a_connecting, bool a_steamDown)
		{
			if (!since) {
				return Do::kNothing;
			}
			hadWorld = hadWorld || a_inWorld;
			if (a_connecting) {
				return Do::kNothing;
			}
			if (a_now - *since >= WITHIN) {
				Stop();
				return Do::kGiveUp;
			}
			if (a_steamDown != std::exchange(steamDown, a_steamDown)) {
				if (!a_steamDown) {
					next = a_now + DELAY;  // Steam's own ways to the host come up a moment later
				}
				return a_steamDown ? Do::kSaySteam : Do::kSaySteamBack;
			}
			return !steamDown && a_now >= next ? Do::kTry : Do::kNothing;
		}

		[[nodiscard]] bool Trying() const { return since.has_value(); }

	private:
		std::optional<std::uint64_t>     session;      // the one we are in
		std::optional<std::uint64_t>     lostSession;  // the one we were in as the connection was lost; none when we never were
		std::optional<Clock::time_point> since;        // lost then, and trying since
		std::optional<Clock::time_point> letIn;        // into the one we are in
		int                              quick = 0;    // times in a row it was lost within QUICK of that
		Clock::time_point                next{};
		bool                             hadWorld = false;
		bool                             steamDown = false;
	};
}
