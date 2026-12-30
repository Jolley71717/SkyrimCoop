#pragma once

#include "Protocol.h"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

// One place for each NPC of the load order, in every game (docs/DESIGN.md, "One place for each NPC"). The game that runs it says
// where it is, its cell included; another game's own of it is taken there when it would be seen, or run, somewhere else. No game
// here: tests/PlaceTests.cpp; the game's side is NpcSyncPlaces.cpp (TendPlaces, TendAway).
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
	// How long one of ours that rests is awake once other quests hold it (Word::Rests).
	inline constexpr auto AWAKE_FOR = 10s;
	// One of ours that is somewhere else at once, this soon after a stage of a quest was made here: the stage's script moved it.
	inline constexpr auto STAGE_MOVES = 10s;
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
		kAsk,     // the host's quest holds ours elsewhere, or the host never saw it go: the host's game asks to run it
	};

	struct Facts
	{
		Owner                                owner = Owner::kNobody;
		std::optional<Protocol::PlayerState> ours;            // where our own is; none: not in memory
		bool                                 drawn = false;   // ... and it is seen here (NpcRules::OursHere)
		bool                                 host = false;    // this is the host's game: its world is everyone's
		bool                                 sent = false;    // a quest or scene running here directs it: never moved from where that has it, in any game
		bool                                 free = false;    // nothing here holds it: alive, on, no talk, fight, scene, pair or player's follower
		bool                                 ledElsewhere = false;  // another game leads a scene it is in (Scenes::LedElsewhere)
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
				if (a_facts.host && (a_facts.sent || !SawItGo())) {
					// The host's own place stands: its game takes the NPC over. Not out of a scene another game leads, whose cast the
					// NPC may have left by going through a door: that scene would wait for it.
					return a_facts.ledElsewhere ? Do::kNothing : Do::kAsk;
				}
				return a_facts.sent ? Do::kNothing : Follow(a_facts, a_now);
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

		// Where ours stands, at each look. True: a stage made here has just moved it, while nobody runs it. What its last runner
		// said is older than that, and holds no more.
		bool StoryMoved(Owner a_owner, const std::optional<Protocol::PlayerState>& a_ours, std::optional<Clock::time_point> a_stage, Clock::time_point a_now)
		{
			if (!a_ours) {
				return false;
			}
			const auto before = std::exchange(oursAt, a_ours);
			if (!open || a_owner != Owner::kNobody || !before || !a_stage || a_now - *a_stage > STAGE_MOVES) {
				return false;
			}
			if (const auto apart = Apart(*before, *a_ours); apart && *apart <= NEAR_ENOUGH) {
				return false;
			}
			open = false;
			return true;
		}

		// Ours was put there.
		void Followed(Clock::time_point a_now)
		{
			oursAt = at;
			movedAt = a_now;
			placed = true;
		}

		// Whether the day of ours stands still: we put it where its runner had it, that game still runs it, and nobody sees ours.
		// Left to its day it walked out of the house again within two seconds, was seen at the old place and was put back, 99
		// times in four minutes (seen in a game). a_seen: ours is loaded here, or is about to be. a_quests: what quests here hold
		// it; when that changes it is awake for a while, to take up what they want of it (Facts::sent then keeps it there).
		[[nodiscard]] bool Rests(Owner a_owner, bool a_seen, std::uint64_t a_quests, Clock::time_point a_now)
		{
			placed = placed && a_owner == Owner::kOther;
			if (!placed || a_seen || a_now - saidAt > RECENT) {
				restedWith.reset();
				return false;
			}
			if (restedWith && *restedWith != a_quests) {
				awakeUntil = a_now + AWAKE_FOR;
			}
			restedWith = a_quests;
			return a_now >= awakeUntil;
		}

		[[nodiscard]] const Protocol::PlayerState& At() const { return at; }

	private:
		static constexpr auto RECENT = 5s;

		[[nodiscard]] bool SawItGo() const { return by != 0 && seenWith == by; }
		[[nodiscard]] Do   Follow(const Facts& a_facts, Clock::time_point a_now) const
		{
			if (a_facts.host && !SawItGo()) {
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
		bool                             placed = false;  // where it stands is by our move, for the game that runs it
		std::optional<std::uint64_t>     restedWith;
		Clock::time_point                awakeUntil{};
		std::optional<Protocol::PlayerState> oursAt;  // at the last look
	};

	// ---- an NPC's day that we stopped always goes on again ----

	// The engine's flag for it is written into an NPC's own record and read back from it, as it is (1.7.104 +699230, +699900;
	// 1.5.97 +5F39A0, +5F4150). A reference that is not persistent is written out and freed as its cell leaves memory (+2CF840),
	// at a time nobody tells us of: stopped, it would come back stopped. So we stop only a persistent one, and only one that is so
	// by its own record: one a quest made persistent for a while is let go of again (+204BA0, which asks for that mark).
	struct StopFacts
	{
		bool persistent = false;
		bool byRecord = false;
		bool goesOn = false;  // the engine's flag: a script or the console may have it off already
	};
	[[nodiscard]] constexpr bool MayStop(const StopFacts& a_facts) { return a_facts.persistent && a_facts.byRecord && a_facts.goesOn; }

	// Whose flag is off by us, by form id. None is ever forgotten before the flag is back on it: one that can't be found is owed it,
	// and the list goes into each save's co-save beside the NPCs' own records.
	class Stops
	{
	public:
		[[nodiscard]] bool Stopped(std::uint32_t a_id) const { return stopped.contains(a_id); }
		// Off by us, not by a script: stopped now, or not given back yet.
		[[nodiscard]] bool ByUs(std::uint32_t a_id) const { return stopped.contains(a_id) || owed.contains(a_id); }
		void               Stop(std::uint32_t a_id)
		{
			owed.erase(a_id);
			stopped.insert(a_id);
		}
		// a_given: it was found, and has its flag again.
		void GoesOn(std::uint32_t a_id, bool a_given)
		{
			if (stopped.erase(a_id) != 0 && !a_given) {
				owed.insert(a_id);
			}
		}
		// From a save's list: looked at once it is in memory.
		void Owe(std::uint32_t a_id)
		{
			if (!stopped.contains(a_id)) {
				owed.insert(a_id);
			}
		}
		// a_give(id): whether it was found, and has its flag again.
		template <class Give>
		void GiveBack(const Give& a_give)
		{
			std::erase_if(owed, a_give);
		}
		// Another world, whose co-save says who is owed there.
		void Forget()
		{
			stopped.clear();
			owed.clear();
		}
		[[nodiscard]] const std::set<std::uint32_t>& Now() const { return stopped; }
		// a_awake: those of them that go on only while the save is written. Named too: should another write of it follow.
		[[nodiscard]] std::set<std::uint32_t> ForSave(const std::set<std::uint32_t>& a_awake) const
		{
			auto out = stopped;
			out.insert(owed.begin(), owed.end());
			out.insert(a_awake.begin(), a_awake.end());
			return out;
		}

	private:
		std::set<std::uint32_t> stopped;
		std::set<std::uint32_t> owed;
	};

	// The co-save's record: how many, then the form id of each, in that save's load order.
	inline constexpr std::uint32_t STOPS_VERSION = 1;
	inline constexpr std::size_t   MOST_STOPS = 65536;

	[[nodiscard]] inline std::vector<std::uint32_t> WriteStops(const std::set<std::uint32_t>& a_ids)
	{
		std::vector<std::uint32_t> out{ 0 };
		for (const auto id : a_ids) {
			if (out.size() <= MOST_STOPS) {
				out.push_back(id);
			}
		}
		out[0] = static_cast<std::uint32_t>(out.size() - 1);
		return out;
	}
	// a_now: as for ReadHomes. None: not a record of ours.
	template <class Now>
	[[nodiscard]] std::optional<std::set<std::uint32_t>> ReadStops(std::uint32_t a_version, std::span<const std::uint32_t> a_words, const Now& a_now)
	{
		if (a_version != STOPS_VERSION || a_words.empty() || a_words[0] > MOST_STOPS || a_words.size() != 1 + a_words[0]) {
			return std::nullopt;
		}
		std::set<std::uint32_t> out;
		for (const auto word : a_words.subspan(1)) {
			if (const auto id = a_now(word); id != 0) {
				out.insert(id);
			}
		}
		return out;
	}

	// ---- a friend's own world: nothing of the session stays in it ----

	// Where a joiner's own NPCs stood before the session first moved them into another space, or far, by their form id. They are
	// put back when no session goes on. A save made meanwhile has them where the session had them, and this list beside it in
	// the co-save: nobody is moved for a save, as its cell may just have been attached (CellRules.h). The host's world is the
	// session's: nothing is noted for it.
	inline constexpr std::size_t MOST_HOMES = 4096;

	struct Home
	{
		Protocol::PlayerState at;
		// Where the session had it last: our last move of it, or its runner's states while they moved ours. One that stands
		// somewhere else since was moved by its own world (the story, or its own day), and that stands.
		Protocol::PlayerState last;
		bool                  awake = true;  // the engine did its day before we ever stopped that: a script may have it off for good

		bool operator==(const Home&) const = default;
	};

	enum class Return
	{
		kWait,    // not now: out of memory, in no cell, in a scene or a quest's hands, or held by something
		kForget,  // it is home, or it stays: dead, deleted, our player's follower, or moved by its own world since
		kPut,
	};
	struct HomeFacts
	{
		std::optional<Protocol::PlayerState> now;  // none: not in memory, or in no cell
		bool                                 gone = false;      // deleted or dead
		bool                                 follows = false;   // our player
		bool                                 directed = false;  // a quest or a scene that runs here directs it
		bool                                 free = false;
	};
	[[nodiscard]] inline Return Returns(const Home& a_home, const HomeFacts& a_facts)
	{
		if (a_facts.gone || a_facts.follows) {
			return Return::kForget;
		}
		if (!a_facts.now || a_facts.directed) {
			return Return::kWait;
		}
		const auto moved = Apart(a_home.last, *a_facts.now);
		if (!moved || *moved > NEAR_ENOUGH) {
			return Return::kForget;
		}
		const auto apart = Apart(a_home.at, *a_facts.now);
		if (apart && *apart <= NEAR_ENOUGH) {
			return Return::kForget;
		}
		return a_facts.free ? Return::kPut : Return::kWait;
	}

	class Homes
	{
	public:
		// Whether one more can be noted: an NPC whose home can't be is not moved.
		[[nodiscard]] bool Room(std::uint32_t a_id, bool a_host) const { return a_host || homes.contains(a_id) || homes.size() < MOST_HOMES; }
		// Moved from a_was to a_to: the first place stands.
		void Moved(std::uint32_t a_id, const Protocol::PlayerState& a_was, const Protocol::PlayerState& a_to, bool a_awake, bool a_host)
		{
			if (!a_host) {
				homes.try_emplace(a_id, Home{ .at = a_was, .awake = a_awake }).first->second.last = a_to;
			}
		}
		// Its runner's states have ours at a_at.
		void Stands(std::uint32_t a_id, const Protocol::PlayerState& a_at)
		{
			if (const auto it = homes.find(a_id); it != homes.end()) {
				it->second.last = a_at;
			}
		}

		std::map<std::uint32_t, Home> homes;
	};

	// The co-save's record: how many, then for each its form id, whether it was awake (0.7.0 gave those their day back; not asked
	// any more), and its two places (home, then the session's
	// last), each a cell, a worldspace (ids of that save's load order), a point and a heading: 56 bytes.
	inline constexpr std::uint32_t HOMES_VERSION = 1;
	inline constexpr std::size_t   HOME_WORDS = 14;

	[[nodiscard]] inline std::vector<std::uint32_t> WriteHomes(const std::map<std::uint32_t, Home>& a_homes)
	{
		std::vector<std::uint32_t> out{ static_cast<std::uint32_t>(a_homes.size()) };
		for (const auto& [id, home] : a_homes) {
			out.push_back(id);
			out.push_back(home.awake ? 1u : 0u);
			for (const auto* at : { &home.at, &home.last }) {
				for (const auto word : { at->cell, at->worldspace, std::bit_cast<std::uint32_t>(at->x), std::bit_cast<std::uint32_t>(at->y), std::bit_cast<std::uint32_t>(at->z),
						 std::bit_cast<std::uint32_t>(at->heading) }) {
					out.push_back(word);
				}
			}
		}
		return out;
	}
	// a_now: an id of that load order in this one, 0 when its plugin is gone (that NPC is left out). None: not a record of ours.
	template <class Now>
	[[nodiscard]] std::optional<std::map<std::uint32_t, Home>> ReadHomes(std::uint32_t a_version, std::span<const std::uint32_t> a_words, const Now& a_now)
	{
		if (a_version != HOMES_VERSION || a_words.empty() || a_words[0] > MOST_HOMES || a_words.size() != 1 + a_words[0] * HOME_WORDS) {
			return std::nullopt;
		}
		const auto place = [&](std::span<const std::uint32_t> a_of) {
			Protocol::PlayerState at;
			at.cell = a_of[0] != 0 ? a_now(a_of[0]) : 0;
			at.worldspace = a_of[1] != 0 ? a_now(a_of[1]) : 0;
			at.x = std::bit_cast<float>(a_of[2]);
			at.y = std::bit_cast<float>(a_of[3]);
			at.z = std::bit_cast<float>(a_of[4]);
			at.heading = std::bit_cast<float>(a_of[5]);
			return at;
		};
		const auto good = [](const Protocol::PlayerState& a_at) { return SpaceOf(a_at).Known() && a_at.IsFinite(); };
		std::map<std::uint32_t, Home> out;
		for (std::size_t i = 1; i < a_words.size(); i += HOME_WORDS) {
			const auto id = a_now(a_words[i]);
			const Home home{ .at = place(a_words.subspan(i + 2, 6)), .last = place(a_words.subspan(i + 8, 6)), .awake = a_words[i + 1] != 0 };
			if (id != 0 && good(home.at) && good(home.last)) {
				out.emplace(id, home);
			}
		}
		return out;
	}
}
