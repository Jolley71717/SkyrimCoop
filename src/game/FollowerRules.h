#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

// Followers in a session (docs/DESIGN.md, "Followers"): one owner each, never two of them, their things their owner's. The
// server says whose each is (common/FollowerBook.h). Here is what a game does with that. The game's side is
// src/game/Followers.cpp; no game here: tests/FollowerTests.cpp.
namespace FollowerRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr auto LOOK_EVERY = 1s;

	// ---- which are ours ----

	// Our player's followers as said to the server: the living ones, and one that died a while longer, since its death goes
	// out as the follower's it was (Protocol::kDeathFollower) and may reach the server after our next word.
	inline constexpr auto DEAD_SAID = 15s;
	class Roster
	{
	public:
		// The followers seen at this look, and of the ones known before, which are dead now.
		void Look(const std::set<std::uint32_t>& a_living, const std::set<std::uint32_t>& a_dead, Clock::time_point a_now)
		{
			for (const auto id : living) {
				if (!a_living.contains(id) && a_dead.contains(id)) {
					died[id] = a_now;
				}
			}
			living = a_living;
			std::erase_if(died, [&](const auto& a_one) { return living.contains(a_one.first) || a_now - a_one.second >= DEAD_SAID; });
		}

		[[nodiscard]] std::set<std::uint32_t> Said() const
		{
			auto out = living;
			for (const auto& [id, at] : died) {
				out.insert(id);
			}
			return out;
		}
		[[nodiscard]] const std::set<std::uint32_t>& Living() const { return living; }
		void                                         Clear()
		{
			living.clear();
			died.clear();
		}

	private:
		std::set<std::uint32_t>                    living;
		std::map<std::uint32_t, Clock::time_point> died;
	};

	// ---- two players with the same follower ----

	// Ours is told to wait, by the game's own value for it (WaitingForPlayer, which its follow package asks), while a friend
	// has them: nothing of the hire is undone, no gold, no gear, and they follow our player again once the friend lets go.
	struct Facts
	{
		bool          teammate = false;  // our player's follower here, alive
		bool          waits = false;     // ... of the game's follower quest, whose package the value stops (else a quest's own)
		std::uint32_t owner = 0;         // whose they are in the session; 0: not said yet, or nobody's
		std::uint32_t us = 0;
		bool          held = false;      // we told them to wait
		bool          waiting = false;   // the value says they wait, whoever told them
	};
	enum class Do
	{
		kNothing,
		kWait,    // tell them to wait
		kGoOn,    // let them follow again
		kForget,  // no longer ours to let go of (dismissed or dead, or our player told them to follow)
	};

	[[nodiscard]] constexpr bool Second(const Facts& a_facts)
	{
		return a_facts.teammate && a_facts.owner != 0 && a_facts.owner != a_facts.us;
	}

	[[nodiscard]] constexpr Do Judge(const Facts& a_facts)
	{
		if (Second(a_facts) && a_facts.waits) {
			// Told to follow by our player meanwhile: told to wait again. One our player had waiting already is left so.
			return a_facts.waiting ? Do::kNothing : Do::kWait;
		}
		if (!a_facts.held) {
			return Do::kNothing;
		}
		return a_facts.teammate && a_facts.waiting ? Do::kGoOn : Do::kForget;
	}

	// The game offers a hire only while its count of our player's followers is 0 (a global its dialogue asks, one for people
	// and one for animals), and has a line of its own for the rest ("you've already got someone"). While our player talks
	// with a friend's follower the count is 1, so the game itself turns the hire down before any gold is paid.
	class HireGate
	{
	public:
		// What to write to the count now, if anything.
		[[nodiscard]] std::optional<float> Look(bool a_withFriends, float a_count)
		{
			if (a_withFriends && !raised && a_count == 0.0f) {
				raised = true;
				return 1.0f;
			}
			if (!a_withFriends && raised) {
				raised = false;
				if (a_count == 1.0f) {
					return 0.0f;
				}
			}
			return std::nullopt;
		}
		void Forget() { raised = false; }  // the world it was raised in is gone

	private:
		bool raised = false;
	};

	// ---- one of ours that shows a friend's ----

	// Where ours was when it first showed the friend's. It is led along with the friend's while that place is loaded here;
	// past that it goes back there and a placed copy shows the friend's (NpcRules::WhoShows), so no save has it far from home.
	inline constexpr float AT_HOME = 512.0f;
	[[nodiscard]] constexpr bool GoesHome(float a_offHome, bool a_sameSpace, bool a_homeLoaded)
	{
		return !a_homeLoaded && (!a_sameSpace || a_offHome > AT_HOME);
	}
	// Its 3D may stay a moment after it was sent home: it shows nobody meanwhile.
	inline constexpr auto SENT_HOME = 3s;

	// Whether our player is kept from activating ours that shows a friend's follower: their pockets while sneaking, their body.
	// What they carry is their owner's, and ours holds only this game's own version of it.
	[[nodiscard]] constexpr bool Shut(bool a_friends, bool a_dead, bool a_sneaking)
	{
		return a_friends && (a_dead || a_sneaking);
	}
}
