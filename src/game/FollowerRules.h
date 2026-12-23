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
	// so no save has them elsewhere. While the copy is near, ours is out of sight (OutOfSight.h), so there are never two.
	struct ApartFacts
	{
		bool friends = false;  // a friend's in the session
		bool ours = false;     // our player's follower too
		bool waits = false;    // ... and waiting, so not going along
		bool dead = false;     // ours is
		bool needed = false;   // a quest of ours has them, with an objective in our journal, or a scene has them
	};
	// Not ours that goes along with our player (a quest's own companion: she is near them anyway), nor one our own quest needs
	// seen and spoken to: those show the friend's themselves, as any NPC does.
	[[nodiscard]] constexpr bool Apart(const ApartFacts& a_facts)
	{
		return a_facts.friends && !a_facts.dead && !a_facts.needed && (!a_facts.ours || a_facts.waits);
	}

	// Which of ours are out of sight. Nothing of it is in a save (OutOfSight.h), so it needs no undoing before one.
	class Unseen
	{
	public:
		static constexpr auto SHOW_AFTER = 3s;    // after the copy was last near: not in and out at the edge of its reach
		static constexpr auto FIGHT_IDLE = 30s;  // a fight with no blow in it this long holds them no more: the engine can leave one on

		struct Facts
		{
			bool copyNear = false;   // the friend's copy is near our player, and ours in a cell that is loaded
			bool apart = false;  // still a friend's that a copy shows (Apart), and ours alive
			bool drawn = false;  // ours has 3D
			bool free = false;   // nothing holds them: a talk, a mount, a pair
			bool fighting = false;  // the engine has them in a fight
			bool blow = false;      // ... and they strike or are hurt now
		};

		// Once a tick for each that is near and each known. Whether they are out of sight now.
		bool Tend(std::uint32_t a_id, const Facts& a_facts, Clock::time_point a_now)
		{
			const auto it = all.find(a_id);
			if (it == all.end()) {
				const bool fights = Fights(a_id, a_facts, a_now);  // asked whatever else holds them: a fight that ended is forgotten
				if (a_facts.copyNear && a_facts.apart && a_facts.free && !fights) {
					blows.erase(a_id);
					all.emplace(a_id, a_now);
					return true;
				}
				return false;
			}
			if (a_facts.apart && a_facts.copyNear) {
				it->second = a_now;
				return true;
			}
			// Needed by a quest, let go or dead: back at once. Not drawn: nothing is left to keep out of sight.
			if (!a_facts.apart || !a_facts.drawn || a_now - it->second >= SHOW_AFTER) {
				all.erase(it);
				return false;
			}
			return true;
		}
		void Forget(std::uint32_t a_id)
		{
			all.erase(a_id);
			blows.erase(a_id);
		}

		[[nodiscard]] bool Has(std::uint32_t a_id) const { return all.contains(a_id); }
		[[nodiscard]] std::set<std::uint32_t> Known() const
		{
			std::set<std::uint32_t> out;
			for (const auto& [id, at] : all) {
				out.insert(id);
			}
			return out;
		}
		void Clear()
		{
			all.clear();
			blows.clear();
		}

	private:
		struct Fight
		{
			Clock::time_point blow;    // the last one
			Clock::time_point looked;  // the last look at it
		};

		bool Fights(std::uint32_t a_id, const Facts& a_facts, Clock::time_point a_now)
		{
			if (!a_facts.fighting) {
				blows.erase(a_id);
				return false;
			}
			auto& one = blows.try_emplace(a_id, Fight{ a_now, a_now }).first->second;
			// Not looked at for a while (the copy was elsewhere): no telling what fell meanwhile, so its time starts now.
			if (a_facts.blow || a_now - one.looked >= SHOW_AFTER) {
				one.blow = a_now;
			}
			one.looked = a_now;
			return a_now - one.blow < FIGHT_IDLE;
		}

		std::map<std::uint32_t, Clock::time_point> all;    // and when the copy was last near
		std::map<std::uint32_t, Fight>             blows;  // ones the engine has in a fight
	};
}
