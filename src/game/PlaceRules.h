#pragma once

#include "Protocol.h"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>

// One place for each NPC of the load order, in every game (docs/DESIGN.md, "One place for each NPC"). The game that runs it says
// where it is, its cell included; another game's own of it is taken there when it would be seen, or run, somewhere else. No game
// here: tests/PlaceTests.cpp; the game's side is NpcSync.cpp (TendPlaces, TendAway).
namespace PlaceRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// Inside: the cell. Outside: the worldspace. Both 0: a place this game lacks (Protocol::PlayerState).
	struct Space
	{
		std::uint32_t cell = 0;
		std::uint32_t worldspace = 0;

		[[nodiscard]] constexpr bool Known() const { return cell != 0 || worldspace != 0; }
		constexpr bool operator==(const Space&) const = default;
	};
	[[nodiscard]] constexpr Space SpaceOf(const Protocol::PlayerState& a_at) { return { a_at.cell, a_at.worldspace }; }

	[[nodiscard]] inline std::optional<float> Apart(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b)
	{
		return SpaceOf(a_a) == SpaceOf(a_b) ? std::optional{ std::hypot(a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z) } : std::nullopt;
	}

	// ---- the runner's side: an NPC that went away by itself ----

	// An NPC we run went through a door, or its quest moved it, out of our loaded world, while our player stayed where they
	// were. It was let go of then, and a friend's game that still had its own at the old place took that one up: the NPC was in
	// two places. It stays ours: the engine goes on with it unloaded, as with everybody at home far away, and we say where it is.
	// One our player left behind (its space is the one it was last seen in) is let go of, as ever.
	[[nodiscard]] constexpr bool WentAway(const std::optional<Space>& a_lastSeen, const std::optional<Space>& a_now)
	{
		return a_lastSeen && a_now && a_now->Known() && *a_lastSeen != *a_now;
	}

	// How often its place is said. A friend's game takes a word for a recent one for five seconds (StateBuffer::STALE_AFTER).
	inline constexpr auto AWAY_EVERY = 1s;
	// No more than this many: each stays only until it is seen again or a friend comes to it.
	inline constexpr std::size_t MOST_AWAY = 128;
	// A friend this near it has it in their loaded world, or in a moment: their game runs it.
	inline constexpr float FRIEND_HAS = 8000.0f;

	struct AwayFacts
	{
		bool                 there = false;  // in memory, not deleted, not switched off
		bool                 alive = false;
		std::optional<float> nearestFriend;  // in its space
	};
	[[nodiscard]] constexpr bool StaysOurs(const AwayFacts& a_facts)
	{
		return a_facts.there && a_facts.alive && !(a_facts.nearestFriend && *a_facts.nearestFriend <= FRIEND_HAS);
	}

	// ---- everybody else's side: where its runner has it ----

	// What a runner said last of an NPC nobody runs now is where the next one takes it up, for this long by the game's clock.
	// After it the NPC's day has gone on, and where the engine puts it as its cell loads is as good in one game as in another.
	inline constexpr float WORD_HOURS = 1.0f;
	// One of ours within this of the last runner's place, in the same space, stands there as good as exactly: it is not thrown.
	inline constexpr float NEAR_ENOUGH = 1024.0f;
	// Put there again no sooner than this (ours walked out of that door again by its own day, or a move did not take).
	inline constexpr auto FOLLOW_EVERY = 2s;
	// The place its runner said has to be this near our player for ours, not loaded, to be fetched there.
	inline constexpr float FETCH_WITHIN = 8000.0f;
	// The host follows only NPCs it saw go, and no more than this many at one scan.
	inline constexpr std::size_t HOST_FOLLOWS = 2;

	enum class Owner
	{
		kNobody,
		kUs,
		kOther,
	};

	enum class Do
	{
		kNothing,
		kFollow,  // ours is put where its runner has it, or had it last
		kAsk,     // the host's quest holds ours elsewhere: the host's game asks to run it
	};

	struct Facts
	{
		Owner                                owner = Owner::kNobody;
		std::optional<Protocol::PlayerState> ours;            // where our own is; none: not in memory
		bool                                 drawn = false;   // ... and it is seen here (NpcRules::OursHere)
		bool                                 host = false;    // this is the host's game: its world is everyone's
		bool                                 sent = false;    // a quest or scene running here directs it: never moved from where that has it, in any game
		bool                                 free = false;    // nothing here holds it: alive, on, no talk, fight, scene, pair or player's follower
		std::optional<float>                 theirsFromUs;    // how far the runner's place is from our player, where that is loaded
	};

	// What this game knows of one NPC's place.
	class Word
	{
	public:
		// Its runner said where it is.
		void Said(const Protocol::PlayerState& a_at, std::uint32_t a_by, Clock::time_point a_now, float a_hours)
		{
			at = a_at;
			by = a_by;
			saidAt = a_now;
			hours = a_hours;
			open = SpaceOf(a_at).Known();
		}
		// Something of it is still to be judged.
		[[nodiscard]] bool Open() const { return open; }
		// We run it: the place is ours to say.
		void Ours()
		{
			open = false;
			seenWith = 0;
		}
		// Another world was loaded: ours are where that has them. Only what a runner goes on saying holds in it (a_run).
		void World(bool a_run)
		{
			seenWith = 0;
			open = open && a_run;
		}

		[[nodiscard]] Do Judge(const Facts& a_facts, Clock::time_point a_now, float a_hours)
		{
			if (a_facts.owner == Owner::kUs) {
				Ours();
				return Do::kNothing;
			}
			if (!open || !a_facts.ours) {
				return Do::kNothing;
			}
			const auto apart = Apart(*a_facts.ours, at);
			if (a_facts.owner == Owner::kOther) {
				if (apart) {
					seenWith = a_facts.drawn ? by : seenWith;
					return Do::kNothing;  // in one space: moved by its states (NpcRules::CopyMode)
				}
				// Ours not seen here stays at home until it would be: a copy shows the runner's meanwhile (NpcRules::WhoShows).
				if (!a_facts.drawn || a_now - saidAt > RECENT) {
					return Do::kNothing;
				}
				return a_facts.sent ? (a_facts.host ? Do::kAsk : Do::kNothing) : Follow(a_facts, a_now);
			}
			if (std::abs(a_hours - hours) > WORD_HOURS) {
				open = false;
				return Do::kNothing;
			}
			if (apart && *apart <= NEAR_ENOUGH) {
				open = false;  // taken up: where it goes from here is its own day
				return Do::kNothing;
			}
			if (a_facts.sent || !(a_facts.drawn || (a_facts.theirsFromUs && *a_facts.theirsFromUs <= FETCH_WITHIN))) {
				return Do::kNothing;
			}
			return Follow(a_facts, a_now);
		}

		// Ours was put there.
		void Followed(Clock::time_point a_now) { movedAt = a_now; }

		[[nodiscard]] const Protocol::PlayerState& At() const { return at; }

	private:
		static constexpr auto RECENT = 5s;

		[[nodiscard]] Do Follow(const Facts& a_facts, Clock::time_point a_now) const
		{
			if (a_facts.host && (by == 0 || seenWith != by)) {
				return Do::kNothing;  // not one the host saw go
			}
			return a_facts.free && (!movedAt || a_now - *movedAt >= FOLLOW_EVERY) ? Do::kFollow : Do::kNothing;
		}

		Protocol::PlayerState            at;
		Clock::time_point                saidAt{};
		float                            hours = 0.0f;  // of the game's clock, as it was said
		bool                             open = false;  // not taken up yet
		std::uint32_t                    by = 0;        // the player whose game said it
		std::uint32_t                    seenWith = 0;  // the runner whose NPC stood in one space with ours, seen here
		std::optional<Clock::time_point> movedAt;
	};

	// ---- a friend's own world: nothing of the session stays in it ----

	// Where a joiner's own NPCs stood before the session first moved them into another space, by their form id. They are put back
	// for each save, and when the session is over. The host's world is the session's: nothing is kept for it.
	class Homes
	{
	public:
		struct Home
		{
			Protocol::PlayerState                at;
			bool                                 over = false;  // the session is over: to be put back as soon as that can be
			std::optional<Protocol::PlayerState> back;          // out of the session's place for a save: where it goes again
		};
		// About to be moved from a_was.
		void Moved(std::uint32_t a_id, const Protocol::PlayerState& a_was, bool a_host)
		{
			if (a_host) {
				return;
			}
			homes.try_emplace(a_id, Home{ .at = a_was }).first->second.over = false;  // the first place stands
		}
		void Over()
		{
			for (auto& [id, home] : homes) {
				home.over = true;
				home.back.reset();
			}
		}
		// Whether one at a_now is to be put back: in its own space it stands as any copy of a friend's does.
		[[nodiscard]] static bool Out(const Home& a_home, const Protocol::PlayerState& a_now) { return !Apart(a_home.at, a_now); }
		void Clear() { homes.clear(); }  // another world

		std::map<std::uint32_t, Home> homes;
	};
}
