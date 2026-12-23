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
		// a_ours: the friend's became our player's as well meanwhile (a script's hire, past the dialogue): the 1 is theirs.
		[[nodiscard]] std::optional<float> Look(bool a_withFriends, float a_count, bool a_ours = false)
		{
			if (a_withFriends && !raised && a_count == 0.0f) {
				raised = true;
				return 1.0f;
			}
			if (!a_withFriends && raised) {
				raised = false;
				if (a_count == 1.0f && !a_ours) {
					return 0.0f;
				}
			}
			return std::nullopt;
		}
		void Forget() { raised = false; }  // the world it was raised in is gone

	private:
		bool raised = false;
	};

	// ---- ours of a friend's follower ----

	// A friend's follower is shown by a placed copy (NpcRules::WhoShows), and ours stays where our game has them: never moved,
	// so no save has them elsewhere. While the copy is near, ours is out of sight (switched off, the game's own way), so there
	// are never two. All that is needed, and all that is undone, is said here.
	struct ApartFacts
	{
		bool friends = false;  // a friend's in the session
		bool ours = false;     // our player's follower too
		bool waits = false;    // ... and waiting, so not going along
		bool dead = false;     // ours is
		bool needed = false;   // a quest of ours points our player to them now, or has them in a scene
	};
	// Not ours that goes along with our player (a quest's own companion: she is near them anyway), nor one our own quest needs
	// seen and spoken to: those show the friend's themselves, as any NPC does.
	[[nodiscard]] constexpr bool Apart(const ApartFacts& a_facts)
	{
		return a_facts.friends && !a_facts.dead && !a_facts.needed && (!a_facts.ours || a_facts.waits);
	}

	// Ours switched off and on again. The game's switching off comes a moment after it is asked for.
	class Unseen
	{
	public:
		static constexpr auto SHOW_AFTER = 3s;  // after the copy was last near: not on and off at the edge of its reach
		static constexpr auto TAKES_WITHIN = 2s;
		enum class Do
		{
			kNothing,
			kHide,
			kShow,
		};

		// Once a tick for each wanted and each known. a_off: switched off now; a_may: nothing holds them (a talk, a mount).
		Do Tend(std::uint32_t a_id, bool a_wanted, bool a_off, bool a_may, Clock::time_point a_now)
		{
			const auto it = all.find(a_id);
			if (it == all.end()) {
				if (!a_wanted || a_off || !a_may) {
					return Do::kNothing;  // (one the game itself has switched off is not ours to switch on)
				}
				all.emplace(a_id, One{ .wantedAt = a_now, .askedAt = a_now });
				return Do::kHide;
			}
			auto& one = it->second;
			if (a_wanted) {
				one.wantedAt = a_now;
				one.leaving = false;
			}
			if (!a_off) {
				if (one.took || a_now - one.askedAt >= TAKES_WITHIN) {
					all.erase(it);  // switched on by a quest, or it never took: asked anew while wanted
				}
				return Do::kNothing;
			}
			one.took = true;
			if (!a_wanted && (one.leaving || a_now - one.wantedAt >= SHOW_AFTER)) {
				all.erase(it);
				return Do::kShow;
			}
			return Do::kNothing;
		}
		// Shown at the next Tend, without the wait (a save, the session's end).
		void Leave()
		{
			for (auto& [id, one] : all) {
				one.leaving = true;
			}
		}
		// The game switched them off as well (a quest's script): they stay off, by its word. Whether they were known.
		bool Theirs(std::uint32_t a_id) { return all.erase(a_id) != 0; }

		[[nodiscard]] std::set<std::uint32_t> Known() const
		{
			std::set<std::uint32_t> out;
			for (const auto& [id, one] : all) {
				out.insert(id);
			}
			return out;
		}
		void Clear() { all.clear(); }

	private:
		struct One
		{
			Clock::time_point wantedAt{};
			Clock::time_point askedAt{};
			bool              took = false;
			bool              leaving = false;
		};
		std::map<std::uint32_t, One> all;
	};
}
