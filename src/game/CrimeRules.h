#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

// Crime and bounty in a session (docs/DESIGN.md, "Crime and bounty"): which NPCs concern our player's crimes, so that their
// AI runs in this game, where the crime is known; whether an NPC is angry with our player alone; and what the others are
// told. Kept free of the game so every rule is tested (tests/CrimeTests.cpp); src/game/Crime.cpp reads the game.
//
// The engine keeps crime for the player alone: the alarms (theft +681DE0 ID 37422, SE 36427 +5DD770; assault +682ED0, 37425;
// murder +683550, 37426; trespass +683C70, 37427) return for any other actor's or book no gold for them, so a friend's
// stand-in makes no crime here, and each player's bounty is their own by the engine's design. What it does about a crime it
// does in the AI of the NPC who saw it: the report, the warning, the arrest. A copy's AI never runs, so a witness or a guard
// a friend's game runs would let our player go; they are asked for instead.
namespace CrimeRules
{
	// Whether the engine's assault alarm is raised for a blow. Not with a friend's stand-in on either side: the engine takes
	// it for a person of this game, so a foe's blow on our player (friendly fire, a duel) would have it a criminal and bring
	// the guards. And not between friends (Allies::Between). Nor on a body a spell in another game has up (a_victimRaised): with its
	// caster there, the engine asks about a commanded victim by its caster (+68C170, ID 37534; SE +5E7610, 36534), and striking the
	// raised dead of one who fights us is no crime. Here nobody commands it, so it passed for the villager it was, and its own witness.
	[[nodiscard]] constexpr bool RaisesAssault(bool a_victimStandIn, bool a_attackerStandIn, bool a_betweenFriends, bool a_victimRaised)
	{
		return !a_victimStandIn && !a_attackerStandIn && !a_betweenFriends && !a_victimRaised;
	}

	using Clock = std::chrono::steady_clock;

	// How often the copies near our player are asked whether they see them. The engine's own answer goes stale after 2 s
	// (Actor::RequestDetectionLevel +6A2520, ID 37764; SE 36748 +5FC9A0: at priority 3 a value older than that reads 0, one
	// older than 1 s is worked out again), and only an NPC's own AI and the sneak meter keep asking: unasked, a copy sees no crime.
	inline constexpr auto LOOK_EVERY = std::chrono::milliseconds(500);
	// A guard or a trespasser's host comes for our player from here (units); the engine's alarm reaches as far (4000,
	// +6F5820), so no NPC farther off sees a crime reported to it.
	inline constexpr float LOOK_RANGE = 4000.0f;
	// One that saw a crime, or is on an alarm or a warning, concerns us this far: the reach NPCs are handed over at.
	inline constexpr float KEEP_RANGE = 6000.0f;
	// A concern is kept this long after it was last read: past the claim's way there and back, and an NPC between two of
	// its packages.
	inline constexpr auto HOLD = std::chrono::seconds(5);

	// What this game reads of one NPC, one it runs or a copy.
	struct Facts
	{
		bool  alive = false;
		float distance = 0;       // from our player, in the same place
		bool  saw = false;        // the crime it is to react to (HighProcessData::crimeToReactTo) is our player's
		bool  warns = false;      // its package now is an alarm, a trespass or a steal warning (PACKAGE_TYPE 21, 23, 34, 35)
		bool  trespassing = false;  // our player is where they may not be
		bool  sees = false;       // it detects our player now
		bool  guard = false;
		bool  wanted = false;     // its crime faction has a bounty on our player it would stop them for (Wanted)
		bool  staged = false;     // it plays a part in a scene here
		bool  serving = false;    // our player serves a sentence: no guard is after them
	};

	enum class Why : std::uint8_t
	{
		kNone = 0,
		kSaw,
		kWarns,
		kTrespass,
		kGuard,
	};

	[[nodiscard]] constexpr const char* WhyName(Why a_why)
	{
		switch (a_why) {
		case Why::kSaw:
			return "saw";
		case Why::kWarns:
			return "warns";
		case Why::kTrespass:
			return "trespass";
		case Why::kGuard:
			return "guard";
		default:
			return "none";
		}
	}

	// What a crime faction holds against our player.
	struct Bounty
	{
		std::uint32_t gold = 0;
		std::uint32_t violent = 0;
		std::uint32_t nonViolent = 0;
		bool          enemy = false;  // it holds our player for an enemy (a crime was reported to it; arrest resisted)
	};

	// The game's own settings: past how much a guard stops a player on sight, the crime reported or not. 0: never for that.
	struct ArrestAt
	{
		std::int32_t violent = 0;     // iArrestOnSightViolent (+20A07D8): 999
		std::int32_t nonViolent = 0;  // iArrestOnSightNonViolent (+20A07C0): 1000
	};

	// Whether a guard of that crime faction would stop our player when it sees them, as the guard's own check has it
	// (+71D610, ID 39748): any bounty of a faction that is after them, else one past the settings.
	[[nodiscard]] constexpr bool Wanted(const Bounty& a_bounty, const ArrestAt& a_at)
	{
		const auto past = [](std::uint32_t a_gold, std::int32_t a_limit) { return a_limit > 0 && a_gold > static_cast<std::uint32_t>(a_limit); };
		return (a_bounty.enemy && a_bounty.gold != 0) || past(a_bounty.nonViolent, a_at.nonViolent) || past(a_bounty.violent, a_at.violent);
	}

	// Why an NPC concerns our player's crimes now. A guard is asked for only when its own AI would stop our player, and
	// never out of a scene it plays in: the scene would stand still without it.
	[[nodiscard]] constexpr Why Judge(const Facts& a_facts)
	{
		if (!a_facts.alive || a_facts.distance > KEEP_RANGE) {
			return Why::kNone;
		}
		if (a_facts.guard && a_facts.staged) {
			return Why::kNone;
		}
		if (a_facts.saw) {
			return Why::kSaw;
		}
		if (a_facts.warns) {
			return Why::kWarns;
		}
		if (!a_facts.sees || a_facts.distance > LOOK_RANGE) {
			return Why::kNone;
		}
		if (a_facts.guard && a_facts.wanted && !a_facts.serving) {
			return Why::kGuard;
		}
		return a_facts.trespassing ? Why::kTrespass : Why::kNone;
	}

	// The NPCs that concern our player's crimes, each kept HOLD after it was last read so.
	class Concerns
	{
	public:
		void Note(std::uint32_t a_id, Why a_why, Clock::time_point a_now)
		{
			if (a_why != Why::kNone) {
				held[a_id] = { a_why, a_now };
			}
		}

		[[nodiscard]] Why Of(std::uint32_t a_id, Clock::time_point a_now) const
		{
			const auto it = held.find(a_id);
			return it != held.end() && a_now - it->second.second <= HOLD ? it->second.first : Why::kNone;
		}

		void Tidy(Clock::time_point a_now)
		{
			std::erase_if(held, [&](const auto& a_one) { return a_now - a_one.second.second > HOLD; });
		}

		[[nodiscard]] const std::map<std::uint32_t, std::pair<Why, Clock::time_point>>& All() const { return held; }
		void                                                                            Clear() { held.clear(); }

	private:
		std::map<std::uint32_t, std::pair<Why, Clock::time_point>> held;
	};

	// ---- an NPC angry with our player alone ----

	// How one actor's factions take another's, as the engine puts them together (+69CAD0, ID 37667; SE 36659 +5F7200):
	// ally before friend before enemy before neutral. The numbers are FIGHT_REACTION's.
	enum class Reaction : std::uint8_t
	{
		kNeutral = 0,
		kEnemy = 1,
		kAlly = 2,
		kFriend = 3,
	};

	[[nodiscard]] constexpr Reaction Combine(Reaction a_so, Reaction a_next)
	{
		constexpr auto rank = [](Reaction a_one) { return a_one == Reaction::kAlly ? 3 : a_one == Reaction::kFriend ? 2 : a_one == Reaction::kEnemy ? 1 : 0; };
		return rank(a_next) > rank(a_so) ? a_next : a_so;
	}

	// What an NPC's own data says of players.
	struct Nature
	{
		int      aggression = 0;
		Reaction reaction = Reaction::kNeutral;
		bool     keepsOff = false;      // its record has the aggro radius behavior: it warns or attacks who comes near
		bool     attacksNear = false;  // ... and a radius it attacks within (warn and attack, or attack) that is not 0
	};

	// Whether an NPC attacks any player, by its own data, as the engine's own answer to whether it is hostile has it
	// (+68C9D0). First its aggression against how its factions take the players' (+68C170, ID 37534; SE 36534 +5E7610):
	// frenzied, everyone; very aggressive, all but friends; aggressive, enemies; unaggressive, nobody. Then the aggro radius:
	// a wolf or a bear is unaggressive and a giant is neutral, and each attacks whoever comes too near and is no friend. How
	// near anybody is now, and what it does now, are left out: this is what it is, not whom it fights.
	[[nodiscard]] constexpr bool HostileByNature(const Nature& a_npc)
	{
		const bool stranger = a_npc.reaction == Reaction::kNeutral || a_npc.reaction == Reaction::kEnemy;
		switch (a_npc.aggression) {
		case 3:
			return true;
		case 2:
			if (stranger) {
				return true;
			}
			break;
		case 1:
			if (a_npc.reaction == Reaction::kEnemy) {
				return true;
			}
			break;
		default:
			break;
		}
		return a_npc.keepsOff && a_npc.attacksNear && a_npc.aggression != -1 && stranger;
	}

	// What the engine keeps of our player's crimes that an NPC would be angry for. Its flag for an NPC angry with the player
	// is none of it: the engine sets that for any NPC its aggro radius sends into a fight too (+6F5520, +716530), a wolf's or
	// a hired thug's, where there was no crime.
	struct Signs
	{
		bool reacting = false;  // the crime it is to react to (HighProcessData::crimeToReactTo) is our player's
		bool knows = false;     // one of our player's crimes was done to it, or it knows of one (Grudges)
		bool listed = false;    // its reference holds crimes of the player's (ExtraPlayerCrimeList)
		bool outlaw = false;    // its crime faction holds our player for an enemy
	};

	[[nodiscard]] constexpr bool Wronged(const Signs& a_signs)
	{
		return a_signs.reacting || a_signs.knows || a_signs.listed || a_signs.outlaw;
	}

	// Who a crime of our player's was done to or who knows of one, as the engine writes it in the crime (each by its
	// handle), so its own lists of crimes are never walked: it adds to them and takes from them on any thread, with no lock.
	// Kept while the NPC is hostile to our player: it is looked at no more once it is calm (Calm), but the hostility comes
	// only after the crime, so a new one stays CALM_AFTER at the least.
	inline constexpr auto        CALM_AFTER = std::chrono::seconds(60);
	inline constexpr std::size_t MAX_GRUDGES = 512;
	class Grudges
	{
	public:
		using Clock = std::chrono::steady_clock;

		void Note(std::uint32_t a_npc, Clock::time_point a_now)
		{
			if (a_npc == 0) {
				return;
			}
			if (since.size() >= MAX_GRUDGES && !since.contains(a_npc)) {
				since.erase(std::ranges::min_element(since, {}, [](const auto& a_one) { return a_one.second; }));
			}
			since[a_npc] = a_now;
		}
		[[nodiscard]] bool Has(std::uint32_t a_npc) const { return since.contains(a_npc); }
		void               Calm(std::uint32_t a_npc, Clock::time_point a_now)
		{
			if (const auto it = since.find(a_npc); it != since.end() && a_now - it->second >= CALM_AFTER) {
				since.erase(it);
			}
		}
		[[nodiscard]] std::size_t Size() const { return since.size(); }
		void                      Clear() { since.clear(); }

	private:
		std::map<std::uint32_t, Clock::time_point> since;
	};

	// Whether an NPC that is hostile to our player is so for our player's own crime, and no enemy of a friend's: a crime
	// of theirs is behind it (Wronged), and nothing in its own data makes it an enemy of players. A bandit our player struck
	// stays every player's foe, and so does a wolf.
	[[nodiscard]] constexpr bool OursAlone(bool a_wronged, bool a_hostileByNature)
	{
		return a_wronged && !a_hostileByNature;
	}

	// ---- what the others are told ----

	inline constexpr auto BEAT_EVERY = std::chrono::seconds(1);
	// A bounty that grows by several crimes is told once in this long, with the sum then.
	inline constexpr auto BOUNTY_EVERY = std::chrono::seconds(5);

	// Our player's bounties, read once a beat, and what of them is news. The first reading after a welcome or a load is
	// where they stand, no news. A bounty paid or served is told as cleared; one that is lowered and not gone is not told.
	class News
	{
	public:
		using Bounties = std::map<std::uint32_t, std::uint32_t>;  // crime faction -> gold (none: 0)

		[[nodiscard]] std::vector<Protocol::CrimeNews> Beat(const Bounties& a_now, std::uint32_t a_jail, Clock::time_point a_at)
		{
			std::vector<Protocol::CrimeNews> out;
			if (!known) {
				known = true;
				told = a_now;
				jail = a_jail;
				return out;
			}
			const auto wasJail = std::exchange(jail, a_jail);
			if (a_jail != 0 && a_jail != wasJail) {
				out.push_back({ .kind = Protocol::CrimeNews::kJailed, .hold = a_jail });
			}
			for (auto it = told.begin(); it != told.end();) {
				const auto now = a_now.find(it->first);
				const auto gold = now != a_now.end() ? now->second : 0u;
				if (gold == 0) {
					// The jail takes the bounty as it takes the player: one notice, the jail's.
					if (a_jail != it->first) {
						out.push_back({ .kind = Protocol::CrimeNews::kCleared, .hold = it->first });
					}
					last.erase(it->first);
					it = told.erase(it);
					continue;
				}
				it->second = (std::min)(it->second, gold);
				++it;
			}
			for (const auto& [hold, gold] : a_now) {
				const auto it = told.find(hold);
				if (gold == 0 || (it != told.end() && it->second >= gold)) {
					continue;
				}
				if (const auto at = last.find(hold); at != last.end() && a_at - at->second < BOUNTY_EVERY) {
					continue;  // told at the beat that is past it
				}
				told[hold] = gold;
				last[hold] = a_at;
				out.push_back({ .kind = Protocol::CrimeNews::kBounty, .hold = hold, .gold = gold });
			}
			return out;
		}

		void Forget()
		{
			known = false;
			told.clear();
			last.clear();
			jail = 0;
		}

	private:
		bool                                       known = false;
		Bounties                                   told;  // as the others know them
		std::map<std::uint32_t, Clock::time_point> last;  // when each was last told
		std::uint32_t                              jail = 0;
	};
}
