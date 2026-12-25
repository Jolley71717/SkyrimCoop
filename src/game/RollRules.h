#pragma once

#include "DeathAge.h"
#include "FormIds.h"
#include "Protocol.h"
#include "SharedRoll.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// How this game rolls a levelled NPC in a session, and what it puts back after one (docs/DESIGN.md, "Shared enemy
// rolls"). The engine's side is SharedRolls.cpp. Form ids here are this game's own (translated at the edge,
// FormTranslate.h). No game code: tests/SharedRollTests.cpp.
namespace RollRules
{
	// More than any evening's play meets; a list in the co-save that says more was not written by this mod.
	inline constexpr std::size_t MAX_PUT_BACK = 4096;

	// ---- the session, as this game knows it ------------------------------------------------------------------------

	// What a zone gives the engine, and which it is (0: none).
	struct ZoneHere
	{
		std::uint32_t    id = 0;
		SharedRoll::Zone bounds;
	};

	// The game's own settings the level is worked out with.
	struct Settings
	{
		float        scale = 1.0f;  // fLevelScalingMult
		std::int32_t down = 0;      // iCalcLevelAdjustDown
		std::int32_t up = 0;        // iCalcLevelAdjustUp
	};

	// One roll to make now.
	struct Plan
	{
		std::uint16_t zoneLevel = 0;  // the zone's, before the small variance: what is compared with our player's own
		std::uint16_t listLevel = 0;  // what the list is read at
		std::uint64_t seed = 0;
		std::uint32_t life = 0;
		std::uint32_t pick = 0;       // the session's, which stands whatever our dice give; 0: none said yet
		std::uint32_t wait = Protocol::WAIT_UNKNOWN;  // of a life that begins now: what the engine waited (Protocol::Roll::wait)
		bool          newZone = false;  // this game is the first to meet the zone, as far as it knows: said to the session
	};

	// What this game knows, as it rolls one, of how long the dead stay so. Left out, nothing is known, and no death ends.
	struct Waits
	{
		double        hour = 0;                             // our calendar's
		std::uint32_t ours = Protocol::WAIT_UNKNOWN;        // the engine's for this one: iHoursToRespawnCell, or the cleared one's where its location is cleared
		std::uint32_t longest = Protocol::WAIT_UNKNOWN;     // the longer of the two
		bool          hosting = false;
	};

	// Whether an NPC the list is asked for was met before, by the engine's own note: the last-seen mark, written as it goes out
	// of high process or its cell goes, and held at 0 while it is in high process (near the player, a body too: a script may
	// reset one there). One never met has no mark, and is not in high process yet as its cell first comes in.
	[[nodiscard]] constexpr bool Met(std::uint32_t a_lastSeen, bool a_high) { return a_lastSeen != 0 || a_high; }

	class Book
	{
	public:
		// A welcome: a new session's, or the same one's again. What it holds is sent again after it.
		void Start(std::uint64_t a_session)
		{
			Clear();
			session = a_session;
			on = true;
		}

		void Clear()
		{
			on = false;
			session = 0;
			level = 0;
			zones.clear();
			rolls.clear();
			lived.clear();
			aliveIn.clear();
			begun.clear();
			deaths.clear();
			// touched stays: it is this world's, whatever session comes next
		}

		void Level(const Protocol::SessionLevelIs& a_msg) { level = a_msg.level; }

		void Zones(const Protocol::ZoneLevels& a_msg)
		{
			for (const auto& zone : a_msg.zones) {
				if (zones.contains(zone.zone) || zones.size() < MAX_KEPT) {
					zones[zone.zone] = zone.level;  // the server's word stands
				}
			}
		}

		// The session's word on one NPC. True when this game rolled that life otherwise (it stands here as it was rolled).
		bool Said(const Protocol::Roll& a_roll)
		{
			const auto was = rolls.find(a_roll.ref);
			if (was == rolls.end()) {
				if (rolls.size() < MAX_KEPT) {
					rolls.emplace(a_roll.ref, a_roll);
				}
				return false;
			}
			const bool other = Lived(a_roll.ref, a_roll.life) && lived[a_roll.ref].pick != a_roll.pick && was->second.pick != a_roll.pick;
			if (was->second.life < a_roll.life) {
				Begins({ a_roll.ref, a_roll.life, false });
			} else if (const auto here = lived.find(a_roll.ref); a_roll.life < was->second.life && here != lived.end() && here->second.life > a_roll.life) {
				// The life we rolled did not begin: its death was too young for the server. What stands here is the one it has.
				here->second.life = a_roll.life;
				aliveIn.erase(a_roll.ref);
				std::erase_if(begun, [&](const Begun& a_one) { return a_one.ref == a_roll.ref && a_one.life > a_roll.life; });
			}
			was->second = a_roll;
			return other;
		}

		// Whether levelled NPCs are rolled the session's way now: in a session whose level is known.
		[[nodiscard]] bool          On() const { return on && level != 0; }
		[[nodiscard]] std::uint16_t SessionLevel() const { return on ? level : std::uint16_t{ 0 }; }
		[[nodiscard]] std::size_t   ZoneCount() const { return zones.size(); }
		[[nodiscard]] std::size_t   RollCount() const { return rolls.size(); }

		// a_key: the reference's name in every game (SharedRoll::StableKey). a_met: it was here with its cell before (Met); one that
		// never was is rolled again as its cell first comes in, and is still in the same life. a_dead: it still reads as dead here
		// (the engine takes that off only after the list). None when nothing is rolled for the session.
		std::optional<Plan> For(std::uint32_t a_ref, std::uint64_t a_key, const ZoneHere& a_zone, const Settings& a_settings, bool a_met = true, bool a_dead = false, const Waits& a_waits = {})
		{
			if (!On()) {
				return std::nullopt;
			}
			Plan plan;
			if (const auto said = rolls.find(a_ref); said != rolls.end()) {
				plan.life = said->second.life;
				plan.pick = said->second.pick;
				if (a_met && (said->second.flags & Protocol::kRollDead) != 0 && (Lived(a_ref, plan.life) || AliveIn(a_ref, plan.life) || (a_dead && !lived.contains(a_ref)))) {
					// It was met and died, and its cell brings it back: another life. One killed before a load may not be in memory as
					// the load ends (Dead, Stands), so nothing is known of its life here: that it lies dead here says it.
					// But not one that died too lately in the session (MayEnd): it is the same one, which NpcSync kills as it loads.
					if (const auto wait = MayEnd(a_ref, plan.life, a_waits)) {
						++plan.life;
						plan.pick = 0;
						plan.wait = *wait;
					}
				}
			}
			plan.seed = SharedRoll::SeedOf(session, a_key, plan.life);
			if (const auto zone = a_zone.id != 0 ? zones.find(a_zone.id) : zones.end(); zone != zones.end()) {
				plan.zoneLevel = zone->second;
			} else {
				plan.zoneLevel = SharedRoll::ZoneLevel(level, a_zone.id != 0 ? std::optional{ a_zone.bounds } : std::nullopt, a_settings.scale);
				if (a_zone.id != 0 && zones.size() < MAX_KEPT) {
					zones.emplace(a_zone.id, plan.zoneLevel);
					plan.newZone = true;
				}
			}
			plan.listLevel = SharedRoll::ListLevel(plan.zoneLevel, a_settings.down, a_settings.up, plan.seed);
			return plan;
		}

		// This game rolled a_ref's life as a_pick: it is that until the session says otherwise.
		void Rolled(std::uint32_t a_ref, std::uint32_t a_original, std::uint32_t a_pick, std::uint32_t a_life)
		{
			if (!lived.contains(a_ref) && lived.size() >= MAX_KEPT) {
				return;
			}
			lived[a_ref] = { a_life, a_pick };
			aliveIn.erase(a_ref);
			touched.erase(a_ref);  // it has its first things now
			const auto said = rolls.find(a_ref);
			// (none begins with the body of the life the session has dead)
			if (a_life != 0 && (said == rolls.end() || said->second.life != a_life || (said->second.flags & Protocol::kRollDead) == 0)) {
				Begins({ a_ref, a_life, true });
			}
			if (said == rolls.end()) {
				if (rolls.size() < MAX_KEPT) {
					rolls.emplace(a_ref, Protocol::Roll{ .ref = a_ref, .original = a_original, .pick = a_pick, .life = a_life });
				}
			} else if (said->second.life < a_life || said->second.pick == 0) {
				const auto dead = said->second.life == a_life ? said->second.flags & Protocol::kRollDead : 0;
				said->second = { .ref = a_ref, .original = a_original, .pick = a_pick, .life = a_life, .flags = static_cast<std::uint8_t>(dead) };
			}
		}

		// One this game's save held already stands here as a_pick, and lives: it is the session's life of it. What to say of
		// it, once; nothing when the session has it so, or has it dead (it is killed here then, NpcSync).
		std::optional<Protocol::Roll> Saved(std::uint32_t a_ref, std::uint32_t a_original, std::uint32_t a_pick)
		{
			if (!On() || a_pick == 0 || a_original == 0 || lived.contains(a_ref) || lived.size() >= MAX_KEPT) {
				return std::nullopt;
			}
			const auto said = rolls.find(a_ref);
			if (said != rolls.end() && (said->second.flags & Protocol::kRollDead) != 0) {
				return std::nullopt;
			}
			const auto life = said != rolls.end() ? said->second.life : 0;
			const bool so = said != rolls.end() && said->second.pick == a_pick;
			lived[a_ref] = { life, a_pick };
			if (said == rolls.end() && rolls.size() < MAX_KEPT) {
				rolls.emplace(a_ref, Protocol::Roll{ .ref = a_ref, .original = a_original, .pick = a_pick, .life = life });
			}
			return so ? std::nullopt : std::optional{ Protocol::Roll{ .ref = a_ref, .original = a_original, .pick = a_pick, .life = life, .flags = Protocol::kRollSaved } };
		}

		// One of our save comes in with its cell, not drawn yet and alive, and stands as a_pick. True when the session has it
		// as another: it can be turned before anyone sees it, and nothing need be said (a friend's word never takes the place
		// of the one that stands). Not on the host's game (a_host): what its save holds may take that place, so it is said
		// first (Saved) and the server's answer decides. One the session has no word on is said once it is near, after
		// whatever the engine does with it as its cell comes in.
		[[nodiscard]] bool Meets(std::uint32_t a_ref, std::uint32_t a_pick, bool a_host)
		{
			const auto said = rolls.find(a_ref);
			if (!On() || a_host || a_pick == 0 || lived.contains(a_ref) || lived.size() >= MAX_KEPT || said == rolls.end() || said->second.pick == 0 ||
				said->second.pick == a_pick || (said->second.flags & Protocol::kRollDead) != 0) {
				return false;
			}
			lived[a_ref] = { said->second.life, a_pick };
			return true;
		}

		// The session's pick for one that stands here, alive, as another; 0: it stands as it should, or never stood here.
		[[nodiscard]] std::uint32_t Wrong(std::uint32_t a_ref) const
		{
			const auto here = lived.find(a_ref);
			const auto said = here != lived.end() ? rolls.find(a_ref) : rolls.end();
			const bool same = said == rolls.end() || said->second.life != here->second.life || said->second.pick == here->second.pick;
			return same || (said->second.flags & Protocol::kRollDead) != 0 ? 0 : said->second.pick;
		}

		// Our player moved items to or from this levelled NPC, in a session or not: it is left as it is until it is rolled
		// again, or what was given would go with it. The list is this world's, as the items are: each save carries it
		// (WriteGifts), and a load puts that save's in its place. True when it has just grown past what a save's list holds.
		bool Touch(std::uint32_t a_ref)
		{
			if (a_ref == 0 || touched.contains(a_ref)) {
				return false;
			}
			if (touched.size() >= MAX_KEPT) {
				allTouched = true;
				return false;
			}
			touched.insert(a_ref);
			return touched.size() == MAX_PUT_BACK + 1;
		}

		[[nodiscard]] bool Touched(std::uint32_t a_ref) const { return allTouched || touched.contains(a_ref); }

		// A save's list, in place of this one. a_all: it could not name them all (or can't be read): any NPC may be one.
		void TouchedAre(const std::vector<std::uint32_t>& a_refs, bool a_all)
		{
			touched = { a_refs.begin(), a_refs.end() };
			allTouched = a_all;
		}

		void                                     Untouch(std::uint32_t a_ref) { touched.erase(a_ref); }
		[[nodiscard]] std::vector<std::uint32_t> TouchedOnes() const { return { touched.begin(), touched.end() }; }
		[[nodiscard]] bool                       AllTouched() const { return allTouched; }

		// A levelled NPC this game's save held already stands here as the session's life of it: after its death, its next
		// roll here is another life.
		void Stands(std::uint32_t a_ref)
		{
			if (const auto said = rolls.find(a_ref); said != rolls.end() && (lived.contains(a_ref) || lived.size() < MAX_KEPT)) {
				lived[a_ref] = { said->second.life, said->second.pick };
			}
		}

		// Another world is loaded: what this game rolled in the one before stands nowhere.
		void ForgetWorld()
		{
			lived.clear();
			aliveIn.clear();
		}

		// ---- how long it has been dead ----
		// The session has a_ref dead of the life a_life since a_hour, by our calendar, which passes as the session's does however far
		// apart the two stand. a_ours: this game said it.
		void Died(std::uint32_t a_ref, std::uint32_t a_life, double a_hour, bool a_ours)
		{
			if (deaths.contains(a_ref) || deaths.size() < MAX_KEPT) {
				deaths[a_ref] = { a_life, a_hour, a_ours };
			}
		}

		// It lives in the session (raised, not brought back by its cell).
		void Lives(std::uint32_t a_ref) { deaths.erase(a_ref); }

		// ---- which life ----
		// A levelled NPC that dies and is brought back by its cell is another one: a death, and what was taken from its body, are of
		// one life of it. The session is in the latest any game rolled; a game whose cell has not come back yet still has the body of
		// one before.

		// One that a_life began for: rolled by this game as its cell brought it back (a_here: it stands here so, with its first
		// things), or heard of (what lies here, if anything, is of a life before).
		struct Begun
		{
			std::uint32_t ref = 0;
			std::uint32_t life = 0;
			bool          here = false;
			bool operator==(const Begun&) const = default;
		};
		[[nodiscard]] std::vector<Begun> TakeBegun() { return std::exchange(begun, {}); }

		// The life the session has it in; 0 for one with no roll.
		[[nodiscard]] std::uint32_t Life(std::uint32_t a_ref) const
		{
			const auto said = rolls.find(a_ref);
			return said != rolls.end() ? said->second.life : 0;
		}

		// The session has it back from the dead, and not dead again: a body of it here is of a life before.
		[[nodiscard]] bool Back(std::uint32_t a_ref) const
		{
			const auto said = rolls.find(a_ref);
			return said != rolls.end() && said->second.life != 0 && (said->second.flags & Protocol::kRollDead) == 0;
		}

		// Whether the life of what stands or lies here is known: rolled by this game, or looked at since the load.
		[[nodiscard]] bool KnowsHere(std::uint32_t a_ref) const { return lived.contains(a_ref); }

		// It is seen alive here: whatever it was rolled as, it is the session's NPC, in the life the session has it in (a body of a life
		// before that was raised to show the one that lives in its runner's game, too). That life.
		std::uint32_t Alive(std::uint32_t a_ref)
		{
			const auto life = Life(a_ref);
			if (Back(a_ref) && !Lived(a_ref, life) && (aliveIn.contains(a_ref) || aliveIn.size() < MAX_KEPT)) {
				aliveIn[a_ref] = life;
			}
			return life;
		}

		// The life of what stands or lies here.
		[[nodiscard]] std::uint32_t LifeHere(std::uint32_t a_ref, bool a_dead) const
		{
			const auto life = Life(a_ref);
			if (!a_dead || life == 0) {
				return life;
			}
			std::optional<std::uint32_t> here;
			if (const auto was = lived.find(a_ref); was != lived.end()) {
				here = was->second.life;
			}
			if (const auto was = aliveIn.find(a_ref); was != aliveIn.end()) {
				here = (std::max)(here.value_or(0), was->second);
			}
			// Nothing known of it since the load: the body of the life the session has it dead in, or one from before the life it lives.
			return here.value_or(Back(a_ref) ? life - 1 : life);
		}

		// The dead ones the session told of: after a load, those the loaded world holds stand here (Stands).
		[[nodiscard]] std::vector<std::uint32_t> Dead() const
		{
			std::vector<std::uint32_t> dead;
			for (const auto& [ref, roll] : rolls) {
				if ((roll.flags & Protocol::kRollDead) != 0) {
					dead.push_back(ref);
				}
			}
			return dead;
		}

	private:
		static constexpr std::size_t MAX_KEPT = 32768;

		void Begins(const Begun& a_one)
		{
			if (begun.size() < MAX_KEPT) {
				begun.push_back(a_one);
			}
		}

		[[nodiscard]] bool AliveIn(std::uint32_t a_ref, std::uint32_t a_life) const
		{
			const auto was = aliveIn.find(a_ref);
			return was != aliveIn.end() && was->second == a_life;
		}

		[[nodiscard]] bool Lived(std::uint32_t a_ref, std::uint32_t a_life) const
		{
			const auto here = lived.find(a_ref);
			return here != lived.end() && here->second.life == a_life;
		}

		struct Here
		{
			std::uint32_t life = 0;
			std::uint32_t pick = 0;
		};

		struct Fallen
		{
			std::uint32_t life = 0;
			double        hour = 0;
			bool          ours = false;
		};

		// The engine's wait, when a_ref has been dead that long in the session, of the life a_life; none while its death stands. Where
		// the host's world, or this game for a death it said, brings one back, that wait is this world's own. For another's death the
		// place may be cleared in their world and not in ours, which nobody says: the longer of the two waits then.
		[[nodiscard]] std::optional<std::uint32_t> MayEnd(std::uint32_t a_ref, std::uint32_t a_life, const Waits& a_waits) const
		{
			const auto death = deaths.find(a_ref);
			if (death == deaths.end() || death->second.life != a_life) {
				return std::nullopt;
			}
			const auto wait = a_waits.hosting || death->second.ours ? a_waits.ours : (std::max)(a_waits.ours, a_waits.longest);
			return DeathAge::Outlived(a_waits.hour - death->second.hour, wait) ? std::optional{ wait } : std::nullopt;
		}

		bool                                              on = false;
		std::uint64_t                                     session = 0;
		std::uint16_t                                     level = 0;
		std::unordered_map<std::uint32_t, std::uint16_t>  zones;
		std::unordered_map<std::uint32_t, Protocol::Roll> rolls;
		std::unordered_map<std::uint32_t, Here>           lived;  // the last life of each this game rolled, and as what it stands
		std::unordered_map<std::uint32_t, std::uint32_t>  aliveIn;  // a later life each was seen alive in here, not rolled here
		std::vector<Begun>                                begun;    // not taken yet (TakeBegun)
		std::unordered_map<std::uint32_t, Fallen>         deaths;   // the session's, by our calendar
		std::unordered_set<std::uint32_t>                 touched;
		bool                                              allTouched = false;  // the list lacks some: each NPC counts as one
	};

	// ---- which hooks are in ----------------------------------------------------------------------------------------

	enum class Part
	{
		kOff,        // the resolver's call is not ours: levelled NPCs are this game's own, as before protocol 49
		kTakesOnly,  // the dice or the level are not: this game rolls its own and takes the session's pick where it has one
		kFull,
	};

	[[nodiscard]] constexpr Part Of(bool a_list, bool a_level, bool a_dice)
	{
		return !a_list ? Part::kOff : a_level && a_dice ? Part::kFull : Part::kTakesOnly;
	}

	// ---- put back after a session ----------------------------------------------------------------------------------
	//
	// An NPC rolled in a session above our own player's level stays that in our save. The engine would roll some of them
	// again one day (those with the Respawn flag, in a zone that resets: +676210), the rest never. So each is kept in the
	// co-save, and when its cell comes back with no session on, the engine is let bring it back as it does its own
	// respawns: rolled again, at our own player's level.

	struct Harder
	{
		std::uint32_t ref = 0;
		bool          touched = false;  // our player moved items to or from it, or had it follow: left as it is
		bool operator==(const Harder&) const = default;
	};

	class PutBacks
	{
	public:
		// False: the list is full.
		bool Add(std::uint32_t a_ref)
		{
			if (list.contains(a_ref)) {
				return true;  // rolled again above our level: still one, and what our player did to it stays known
			}
			if (list.size() >= MAX_PUT_BACK) {
				return false;
			}
			list.emplace(a_ref, false);
			return true;
		}

		bool Erase(std::uint32_t a_ref) { return list.erase(a_ref) != 0; }

		// The one after a_ref, round and round (0: the list is empty): one is looked at a frame.
		[[nodiscard]] std::uint32_t After(std::uint32_t a_ref) const
		{
			if (list.empty()) {
				return 0;
			}
			const auto next = list.upper_bound(a_ref);
			return next != list.end() ? next->first : list.begin()->first;
		}

		void Touch(std::uint32_t a_ref)
		{
			if (const auto it = list.find(a_ref); it != list.end()) {
				it->second = true;
			}
		}

		[[nodiscard]] std::optional<Harder> Of(std::uint32_t a_ref) const
		{
			const auto it = list.find(a_ref);
			return it != list.end() ? std::optional{ Harder{ it->first, it->second } } : std::nullopt;
		}

		[[nodiscard]] std::vector<Harder> All() const
		{
			std::vector<Harder> all;
			all.reserve(list.size());
			for (const auto& [ref, touched] : list) {
				all.push_back({ ref, touched });
			}
			return all;
		}

		[[nodiscard]] std::size_t Size() const { return list.size(); }
		void                      Clear() { list.clear(); }

	private:
		std::map<std::uint32_t, bool> list;
	};

	// Whether an NPC on the list is put back now. Read from the engine as its cell comes back; what can't be read is unsure,
	// and one that is unsure is left as it is.
	struct Facts
	{
		bool listed = false;
		bool touched = false;
		bool session = false;       // in one, or on the way into one
		bool loading = false;       // a save is being loaded
		bool playersCell = false;   // our player stood in this cell before it came back (a load into it, a session's end)
		bool dead = false;
		bool disabled = false;      // or deleted
		bool sureOfBase = false;    // its record and the one it was placed as could be read
		bool special = false;       // essential, protected or unique, on the reference or either record
		bool alias = false;         // a quest's alias holds it
		bool companion = false;     // follows our player, summoned, commanded
		bool liked = false;         // a relationship with our player above neutral
		bool elsewhere = false;     // not in the cell or the land it was placed in, or that can't be read
	};

	// Whoever a respawn would spoil: it gives an NPC its first inventory, place and health again.
	[[nodiscard]] constexpr bool Keeps(const Facts& a_facts)
	{
		return a_facts.touched || a_facts.disabled || !a_facts.sureOfBase || a_facts.special || a_facts.alias || a_facts.companion || a_facts.liked;
	}

	enum class Verdict
	{
		kNotListed,
		kNotNow,    // its turn may come: it stays on the list
		kForget,    // dead: off the list
		kLeft,      // left as it is; it stays on the list, and may be put back when that changes
		kPutBack,
	};

	[[nodiscard]] constexpr Verdict Judge(const Facts& a_facts)
	{
		if (!a_facts.listed) {
			return Verdict::kNotListed;
		}
		if (a_facts.session || a_facts.loading || a_facts.playersCell) {
			return Verdict::kNotNow;
		}
		if (a_facts.dead) {
			return Verdict::kForget;
		}
		if (Keeps(a_facts) || a_facts.elsewhere) {
			return Verdict::kLeft;
		}
		return Verdict::kPutBack;
	}

	// ---- the list in the co-save ------------------------------------------------------------------------------------
	// By plugin file name and the reference's number within it, so a changed load order names the same NPCs:
	// U16 plugins, each a U16 length and its name; U32 entries, each a U16 plugin, a U32 number and a U8 (1: touched).

	// ---- turning one that stands here otherwise than the session has it --------------------------------------------------

	struct TurnFacts
	{
		Facts npc;            // listed, session and elsewhere don't count here: a turn is for a session, and takes it home
		bool  on = false;     // bTurnEnemies, and this game rolls or takes the session's picks
		bool  wrong = false;  // the session has it as another (Book::Wrong)
		bool  ours = false;   // ... and that one is an NPC of this game's plugins
		bool  tried = false;  // turned into that one already, and it did not become it
		bool  drawn = false;  // its 3D is up
	};

	enum class Turn
	{
		kNo,     // nothing to turn
		kLeave,  // left as it is, though the session has another
		kLater,
		kTurn,
	};

	// Never one that is drawn: it waits for its cell to go and come back.
	[[nodiscard]] constexpr Turn JudgeTurn(const TurnFacts& a_facts)
	{
		if (!a_facts.on || !a_facts.wrong || a_facts.npc.dead) {
			return Turn::kNo;
		}
		if (!a_facts.ours || a_facts.tried || Keeps(a_facts.npc)) {
			return Turn::kLeave;
		}
		return a_facts.npc.loading || a_facts.drawn ? Turn::kLater : Turn::kTurn;
	}

	inline constexpr std::uint32_t PUT_BACK_VERSION = 1;
	inline constexpr std::size_t   MAX_PUT_BACK_BYTES = 2 + MAX_PUT_BACK * (2 + Protocol::MAX_PLUGIN_NAME_LENGTH) + 4 + MAX_PUT_BACK * 7;

	namespace detail
	{
		template <class T>
		void Put(std::vector<std::uint8_t>& a_out, T a_value)
		{
			const auto at = a_out.size();
			a_out.resize(at + sizeof(T));
			std::memcpy(a_out.data() + at, &a_value, sizeof(T));
		}

		struct Taker
		{
			std::span<const std::uint8_t> data;
			bool                          ok = true;

			template <class T>
			T Take()
			{
				T value{};
				if (!ok || data.size() < sizeof(T)) {
					ok = false;
					return value;
				}
				std::memcpy(&value, data.data(), sizeof(T));
				data = data.subspan(sizeof(T));
				return value;
			}
		};
	}

	// a_pluginOf(ref): the plugin's file name, empty when it has none (left out).
	template <class PluginOf>
	[[nodiscard]] std::vector<std::uint8_t> WritePutBacks(const std::vector<Harder>& a_list, PluginOf a_pluginOf)
	{
		std::vector<std::string>                       plugins;
		std::unordered_map<std::string, std::uint16_t> places;
		std::vector<std::uint8_t>                      entries;
		std::uint32_t                                  count = 0;
		for (const auto& entry : a_list) {
			const std::string plugin{ a_pluginOf(entry.ref) };
			if (plugin.empty() || plugin.size() > Protocol::MAX_PLUGIN_NAME_LENGTH || FormIds::IsRuntime(entry.ref) || count >= MAX_PUT_BACK) {
				continue;
			}
			const auto [place, added] = places.try_emplace(plugin, static_cast<std::uint16_t>(plugins.size()));
			if (added) {
				plugins.push_back(plugin);
			}
			detail::Put(entries, place->second);
			detail::Put(entries, FormIds::LocalPart(entry.ref));
			detail::Put(entries, static_cast<std::uint8_t>(entry.touched ? 1 : 0));
			++count;
		}
		std::vector<std::uint8_t> out;
		detail::Put(out, static_cast<std::uint16_t>(plugins.size()));
		for (const auto& plugin : plugins) {
			detail::Put(out, static_cast<std::uint16_t>(plugin.size()));
			out.insert(out.end(), plugin.begin(), plugin.end());
		}
		detail::Put(out, count);
		out.insert(out.end(), entries.begin(), entries.end());
		return out;
	}

	struct ReadBack
	{
		std::vector<Harder> list;
		std::uint32_t       gone = 0;  // of plugins this load order lacks: their NPCs are gone with them
	};

	// None for anything WritePutBacks does not write. a_formOf(plugin, number): the reference's id in this load order, or 0.
	template <class FormOf>
	[[nodiscard]] std::optional<ReadBack> ReadPutBacks(std::span<const std::uint8_t> a_data, FormOf a_formOf)
	{
		if (a_data.size() > MAX_PUT_BACK_BYTES) {
			return std::nullopt;
		}
		detail::Taker            in{ a_data };
		std::vector<std::string> plugins;
		const auto               pluginCount = in.Take<std::uint16_t>();
		if (!in.ok || pluginCount > MAX_PUT_BACK) {
			return std::nullopt;
		}
		for (std::uint16_t i = 0; i < pluginCount; ++i) {
			const auto length = in.Take<std::uint16_t>();
			if (!in.ok || length == 0 || length > Protocol::MAX_PLUGIN_NAME_LENGTH || in.data.size() < length) {
				return std::nullopt;
			}
			plugins.emplace_back(reinterpret_cast<const char*>(in.data.data()), length);
			in.data = in.data.subspan(length);
		}
		const auto count = in.Take<std::uint32_t>();
		if (!in.ok || count > MAX_PUT_BACK || in.data.size() != count * std::size_t{ 7 }) {
			return std::nullopt;
		}
		ReadBack out;
		for (std::uint32_t i = 0; i < count; ++i) {
			const auto plugin = in.Take<std::uint16_t>();
			const auto number = in.Take<std::uint32_t>();
			const auto touched = in.Take<std::uint8_t>();
			if (!in.ok || plugin >= plugins.size() || number == 0 || number > FormIds::FULL_LOCAL || touched > 1) {
				return std::nullopt;
			}
			if (const std::uint32_t ref = a_formOf(plugins[plugin], number); ref != 0) {
				out.list.push_back({ ref, touched == 1 });
			} else {
				++out.gone;
			}
		}
		return out;
	}

	// ---- who our player gave to or took from, in the co-save ---------------------------------------------------------
	// A record of its own beside the list above, so that one's layout stays: U8 (1: there were more than fit, or an older
	// list lacked some), then the NPCs as above.
	inline constexpr std::uint32_t GIFTS_VERSION = 1;
	inline constexpr std::size_t   MAX_GIFTS_BYTES = 1 + MAX_PUT_BACK_BYTES;

	struct Gifts
	{
		std::vector<std::uint32_t> list;
		bool                       all = false;  // any NPC may be one: none is turned
	};

	template <class PluginOf>
	[[nodiscard]] std::vector<std::uint8_t> WriteGifts(const Gifts& a_gifts, PluginOf a_pluginOf)
	{
		std::vector<Harder> entries;
		entries.reserve(a_gifts.list.size());
		for (const auto ref : a_gifts.list) {
			entries.push_back({ ref, true });
		}
		const auto                list = WritePutBacks(entries, a_pluginOf);
		std::vector<std::uint8_t> out;
		detail::Put(out, static_cast<std::uint8_t>(a_gifts.all || a_gifts.list.size() > MAX_PUT_BACK ? 1 : 0));
		out.insert(out.end(), list.begin(), list.end());
		return out;
	}

	// What can't be read (damaged, or a later version's) may have named anyone: nobody is turned rather than a gift lost.
	template <class FormOf>
	[[nodiscard]] Gifts ReadGifts(std::uint32_t a_version, std::span<const std::uint8_t> a_data, FormOf a_formOf)
	{
		if (a_version != GIFTS_VERSION || a_data.empty() || a_data[0] > 1) {
			return { .list = {}, .all = true };
		}
		const auto back = ReadPutBacks(a_data.subspan(1), a_formOf);
		Gifts      out{ .list = {}, .all = !back || a_data[0] == 1 };
		if (back) {
			for (const auto& entry : back->list) {
				out.list.push_back(entry.ref);
			}
		}
		return out;
	}
}
