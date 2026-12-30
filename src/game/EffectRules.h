#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// What becomes of our player's magic on a copy of an NPC another game runs (docs/DESIGN.md, "Magic on NPCs"), and of our
// player's Slow Time. The game's side is src/game/Effects.cpp; no game here: tests/EffectTests.cpp.
//
// A copy's AI is off and its runner's game decides what its NPC does, so an effect that changes what an NPC does
// (staggered, pushed, paralysed, frightened, calmed, enraged, disarmed, slowed, its stamina or magicka drained, a
// script's doing: Unrelenting Force, Dismay, Kyne's Peace, Disarm, Ice Form, Marked for Death, Dragonrend, every spell,
// enchantment and poison of those kinds) does nothing that lasts on the copy. Each one is held back here and put on the
// real NPC in its runner's game, our player's stand-in its caster there, where it does what it would have; the copy
// shows it as it shows the rest of its runner's NPC (its stagger and its flight are its runner's graph events). What
// takes health is put on both: here it takes the copy's, which goes as our player's hit (CopyHealth, kNpcHits), the one
// time it is counted; there the NPC burns, freezes or bleeds and loses the stamina or magicka that comes with it, and
// the health it would take is held back (HoldsHealth). What gives health (Healing Hands) is the real NPC's alone. What
// makes or moves something in this world (a summon, a raised corpse, a soul trap, a rune's hazard) stays here: it is our
// game's. And what only shows on the NPC (invisible, ethereal) is put on both.
namespace EffectRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// The game's kinds of magic effect (EffectArchetypes::ArchetypeID; Effects.cpp checks them against the game's).
	enum Archetype : std::int32_t
	{
		kArchNone = -1,
		kValueModifier = 0,
		kScript = 1,
		kDispel = 2,
		kCureDisease = 3,
		kAbsorb = 4,
		kDualValueModifier = 5,
		kCalm = 6,
		kDemoralize = 7,
		kFrenzy = 8,
		kDisarm = 9,
		kCommandSummoned = 10,
		kInvisibility = 11,
		kLight = 12,
		kDarkness = 13,
		kNightEye = 14,
		kLock = 15,
		kOpen = 16,
		kBoundWeapon = 17,
		kSummonCreature = 18,
		kDetectLife = 19,
		kTelekinesis = 20,
		kParalysis = 21,
		kReanimate = 22,
		kSoulTrap = 23,
		kTurnUndead = 24,
		kGuide = 25,
		kWerewolfFeed = 26,
		kCureParalysis = 27,
		kCureAddiction = 28,
		kCurePoison = 29,
		kConcussion = 30,
		kValueAndParts = 31,
		kAccumulateMagnitude = 32,
		kStagger = 33,
		kPeakValueModifier = 34,
		kCloak = 35,
		kWerewolf = 36,
		kSlowTime = 37,
		kRally = 38,
		kEnhanceWeapon = 39,
		kSpawnHazard = 40,
		kEtherealize = 41,
		kBanish = 42,
		kSpawnScriptedRef = 43,
		kDisguise = 44,
		kGrabActor = 45,
		kVampireLord = 46,
	};

	// RE::ActorValue::kHealth (Effects.cpp checks it).
	inline constexpr std::int32_t AV_HEALTH = 24;

	enum class Route
	{
		kHere,    // taken here alone (an absorb; what makes or moves something here)
		kRunner,  // held back here, put on the real NPC in its runner's game
		kBoth,    // taken here and there (what takes health: counted here alone; what only shows on the NPC)
		kTake,    // held back here until this game runs the NPC, then put on it, our player its caster
	};

	// What the game's data says of an effect beside its kind. second: the second value it changes (a dual one's; -1: none);
	// harms: it takes rather than gives (its Detrimental flag); recovers: what it changes comes back as it ends (its
	// Recover flag: a Ravage poison, Marked for Death), so on health it is no damage to add up but a state of the NPC, its
	// runner's.
	struct Traits
	{
		std::int32_t second = -1;
		bool         harms = true;
		bool         recovers = false;
	};

	// a_archetype: the effect's kind; a_actorValue: the value it changes (its first; -1 or any for a kind that changes none).
	[[nodiscard]] constexpr Route OnCopy(std::int32_t a_archetype, std::int32_t a_actorValue, const Traits& a_traits = {})
	{
		switch (a_archetype) {
		// What changes a value: health taken is taken here, the copy's share going as a hit, and shows there; health given,
		// and any other value (stamina, magicka, speed, armor, a resistance), is its runner's NPC's.
		case kValueModifier:
		case kDualValueModifier:
		case kValueAndParts:
		case kAccumulateMagnitude:
		case kPeakValueModifier:
			return (a_actorValue == AV_HEALTH || a_traits.second == AV_HEALTH) && a_traits.harms && !a_traits.recovers ? Route::kBoth : Route::kRunner;
		// An absorb gives to its caster: our player, here (put on in the runner's game it would give to the stand-in).
		case kAbsorb:
		// What makes or moves something in this world, or fills our player's soul gem: ours.
		case kCommandSummoned:
		case kLock:
		case kOpen:
		case kBoundWeapon:
		case kSummonCreature:
		case kTelekinesis:
		case kReanimate:
		case kSoulTrap:
		case kSpawnHazard:
		case kSpawnScriptedRef:
		case kLight:
		case kArchNone:
			return Route::kHere;
		// What only shows on it (and hides it from its runner's NPCs there).
		case kInvisibility:
		case kDarkness:
		case kNightEye:
		case kDetectLife:
		case kEtherealize:
		case kDisguise:
			return Route::kBoth;
		default:
			// Stagger, push, paralysis, fear, calm, frenzy, disarm, turn undead, banish, a grab (Vampiric Grip: the copy is
			// put where its runner's NPC is every frame, so the pull is that NPC's), a script (Dragonrend, Soul Tear, Bend Will),
			// a cure, a dispel, a rally, a werewolf's or a vampire lord's: what its NPC does is its runner's.
			return Route::kRunner;
		}
	}

	// Whether this game tells the NPC's scripts of an effect of our player's it held back from a copy (OnMagicEffectApply; the
	// engine tells them from AddTarget, before it asks the effect's conditions, and the hook is before that). Told here, for
	// here the caster is the real player, which most such scripts ask: in the runner's game it is a stand-in, and in a third
	// game nothing happened. Once: of one taken here too (kBoth) the engine has told; one put on here after all, the NPC ours
	// by now (a_runner is a_ourId, or kTake), it tells as that is done. The dead are told nothing, as by the engine.
	[[nodiscard]] constexpr bool TellsScripts(Route a_route, std::uint32_t a_runner, std::uint32_t a_ourId, bool a_dead)
	{
		return a_route == Route::kRunner && a_runner != a_ourId && !a_dead;
	}

	// What the scripts were told of and is on its way to the NPC's runner. If the NPC becomes ours meanwhile the effect comes back
	// to be put on here, where the engine would tell of it again: that one time is left out (Back).
	template <class Key>
	class ToldBook
	{
	public:
		// How long one may take to come back: a hand-over's few messages, with room.
		static constexpr auto        KEPT_FOR = std::chrono::seconds{ 5 };
		static constexpr std::size_t MOST = 256;

		void Told(const Key& a_npc, std::uint32_t a_base, Clock::time_point a_now)
		{
			std::erase_if(told, [&](const One& a_one) { return a_now - a_one.at >= KEPT_FOR; });
			if (told.size() < MOST) {
				told.push_back({ a_npc, a_base, a_now });
			}
		}

		// One of ours came back for a_npc: whether its scripts have been told of it. Each telling answers for one.
		[[nodiscard]] bool Back(const Key& a_npc, std::uint32_t a_base, Clock::time_point a_now)
		{
			const auto it = std::ranges::find_if(told, [&](const One& a_one) { return a_one.npc == a_npc && a_one.base == a_base && a_now - a_one.at < KEPT_FOR; });
			if (it == told.end()) {
				return false;
			}
			told.erase(it);
			return true;
		}

		void Clear() { told.clear(); }

	private:
		struct One
		{
			Key               npc;
			std::uint32_t     base = 0;
			Clock::time_point at;
		};
		std::vector<One> told;
	};

	// Our player's effects held back until this game runs their NPC (Route::kTake). They are of the world they were cast in: a load
	// ends them (Forget), or the word that the NPC is ours would put one on that NPC in the world loaded meanwhile.
	template <class One>
	class Taking
	{
	public:
		static constexpr std::size_t MOST = 128;

		[[nodiscard]] bool Full() const { return waiting.size() >= MOST; }
		void               Wait(One a_one, Clock::time_point a_until) { waiting.emplace_back(std::move(a_one), a_until); }

		// a_ours(one): this game runs its NPC now: a_put(one) then, and it waits no more. Nor does one whose time is over: a_lost(one).
		template <class Ours, class Put, class Lost>
		void Look(Clock::time_point a_now, Ours&& a_ours, Put&& a_put, Lost&& a_lost)
		{
			std::erase_if(waiting, [&](const auto& a_one) {
				if (a_ours(a_one.first)) {
					a_put(a_one.first);
					return true;
				}
				if (a_now >= a_one.second) {
					a_lost(a_one.first);
					return true;
				}
				return false;
			});
		}

		void Forget() { waiting.clear(); }

	private:
		std::vector<std::pair<One, Clock::time_point>> waiting;
	};

	// Whether a change an effect makes here is held back because the same effect took it in its caster's game, whence it
	// comes as a hit: a friend's effect (a stand-in its caster) taking health of an NPC we run, for good.
	[[nodiscard]] constexpr bool HoldsHealth(bool a_casterIsStandIn, std::int32_t a_actorValue, float a_change, bool a_recovers)
	{
		return a_casterIsStandIn && a_actorValue == AV_HEALTH && a_change < 0.0f && !a_recovers;
	}

	// ---- helping a friend ----

	// Whether a friend's effect their stand-in puts on our player here holds: one that gives (neither hostile nor
	// detrimental) and changes a value or cures. Their game cannot do it (our stand-in there is no one to heal): what is aimed or
	// cast around them (Courage, Grand Healing) their stand-in casts here too, at our real player, and it is given here,
	// once; what is delivered to a target actor (Healing Hands, Heal Other) their game sends (PlayerHitRules::JudgeOurs). a_always: one that never ends (an ability's, a worn enchantment's).
	[[nodiscard]] constexpr bool HelpsPlayer(std::int32_t a_archetype, bool a_harmful, bool a_always)
	{
		if (a_harmful || a_always) {
			return false;
		}
		switch (a_archetype) {
		case kValueModifier:
		case kDualValueModifier:
		case kValueAndParts:
		case kAccumulateMagnitude:
		case kPeakValueModifier:
		case kCureDisease:
		case kCureParalysis:
		case kCureAddiction:
		case kCurePoison:
			return true;
		default:
			return false;
		}
	}

	// An effect that is all its script's doing, and whose script turns its target into something else (a_namesCreature:
	// Changes::NamesCreature): the Wabbajack takes one point of health by itself and does the rest only for its own game's
	// player as the caster, so on a copy it is nothing and in the runner's game no more. A breath or a drain whose script calls
	// up a creature besides goes as what it is. One made as its game ran (a_spawn) can't change hands, and one in a scene under
	// way (a_scene) is not taken out of it: as before.
	inline constexpr float SCRIPT_ALONE = 1.0f;
	[[nodiscard]] constexpr bool TakesNpc(std::int32_t a_archetype, float a_magnitude, bool a_namesCreature, bool a_spawn, bool a_scene)
	{
		return a_namesCreature && !a_spawn && !a_scene && (a_archetype == kScript || a_magnitude <= SCRIPT_ALONE);
	}

	// What wins a person over (Bend Will's second word) makes them an ally of the player of the game it takes hold in: ours, or it is
	// lost. a_others: another game runs them; a_holds: its conditions do, so it does something to them at all; a_free: they can change
	// hands for it (WonFree); a_named: it can be named to be put on later; a_room: and there is room to keep it till then.
	enum class Win
	{
		kHere,     // at once: ours to run, or nobody's
		kTake,     // once our game runs them
		kNowhere,  // never on a copy: it would be the ally of nobody, or of the friend who runs them
	};
	[[nodiscard]] constexpr Win WinOver(bool a_others, bool a_holds, bool a_free, bool a_named, bool a_room)
	{
		return !a_others ? Win::kHere : a_holds && a_free && a_named && a_room ? Win::kTake : Win::kNowhere;
	}

	// Whether a person another game runs may be taken over to be won over. The game keeps such an effect off a player's follower by the
	// teammate mark, which a friend's has in the friend's game alone (a_friends): theirs stays theirs. One made as a game ran (a_spawn)
	// can't change hands, and one in a scene under way (a_scene) is not taken out of it, as in TakesNpc.
	[[nodiscard]] constexpr bool WonFree(bool a_friends, bool a_spawn, bool a_scene) { return !a_friends && !a_spawn && !a_scene; }

	[[nodiscard]] constexpr std::string_view RouteName(Route a_route)
	{
		switch (a_route) {
		case Route::kTake:
			return "take";
		case Route::kHere:
			return "here";
		case Route::kRunner:
			return "runner";
		case Route::kBoth:
			return "both";
		}
		return "?";
	}

	// ---- Slow Time ----

	// Our player's effect on themselves that every player near shares: Slow Time, the shout's alone (a_fromShout: its spell
	// is a shout's, a voice power), not a perk's, a potion's or a mod's slow-time effect, which stay their player's own
	// (decided: the shout is the group's moment; a slow on every aim or every sneak attack would slow everyone's game at
	// one player's whim). The game slows the world but the
	// player who shouted, in that player's game only; the NPCs another game runs are drawn at their runner's pace, its
	// own world's (unslowed), so a world slowed in one game only leaves half the fight at full speed. Every other game
	// whose player is in the same space and within SLOW_TIME_WITHIN of the shouter's stand-in puts the same effect on its
	// own player: the world slows everywhere and every player near has the edge, as if each had shouted (a co-op
	// choice: the shout is the group's moment).
	[[nodiscard]] constexpr bool SharedWithPlayers(std::int32_t a_archetype, bool a_fromShout)
	{
		return a_archetype == kSlowTime && a_fromShout;
	}

	inline constexpr float SLOW_TIME_WITHIN = 8000.0f;

	[[nodiscard]] inline bool SharesSlowTime(bool a_sameSpace, std::optional<float> a_fromShouter)
	{
		return a_sameSpace && a_fromShouter && *a_fromShouter <= SLOW_TIME_WITHIN;
	}

	// ---- how often ----

	// The same effect of the same item on the same NPC is sent once per this (a concentration spell puts its effects on
	// again several times a second, each a refresh of the one already there; a cone or an explosion puts each on once).
	inline constexpr auto RESEND_AFTER = 250ms;

	// ---- the look of an effect (kLooks) ----

	// How long a look shows: the effect's own time, an instant one's a second (as long as a hit's flash), a long one's in
	// pieces of a_most at most.
	[[nodiscard]] constexpr float LookSeconds(float a_effectSeconds, float a_most)
	{
		return a_effectSeconds < 1.0f ? 1.0f : a_effectSeconds > a_most ? a_most : a_effectSeconds;
	}

	// Which looks are said: one effect's on one actor once, and again only as the one said nears its end (a stream puts its
	// effect on several times a second), so they never pile up on the actor in the other games.
	class LookBook
	{
	public:
		static constexpr auto        EARLY = 200ms;
		static constexpr std::size_t MAX_KEPT = 256;

		[[nodiscard]] bool Due(std::uint32_t a_on, std::uint32_t a_base, float a_seconds, Clock::time_point a_now)
		{
			const auto key = std::pair{ a_on, a_base };
			if (const auto it = until.find(key); it != until.end() && a_now + EARLY < it->second) {
				return false;
			}
			if (until.size() >= MAX_KEPT) {
				std::erase_if(until, [&](const auto& a_entry) { return a_entry.second <= a_now; });
				if (until.size() >= MAX_KEPT && !until.contains(key)) {
					return false;
				}
			}
			until[key] = a_now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(a_seconds));
			return true;
		}

		void Clear() { until.clear(); }
		[[nodiscard]] std::size_t Size() const { return until.size(); }

	private:
		std::map<std::pair<std::uint32_t, std::uint32_t>, Clock::time_point> until;
	};

	template <class Target>
	class Repeats
	{
	public:
		// Whether this one goes (and from now, counts as sent).
		bool Due(const Target& a_target, std::uint32_t a_item, std::uint8_t a_index, Clock::time_point a_now)
		{
			const auto key = std::tuple{ a_target, a_item, a_index };
			const auto it = sent.find(key);
			if (it != sent.end() && a_now - it->second < RESEND_AFTER) {
				return false;
			}
			sent[key] = a_now;
			if (sent.size() > MAX_KEPT) {
				std::erase_if(sent, [&](const auto& a_entry) { return a_now - a_entry.second >= RESEND_AFTER; });
			}
			return true;
		}

		void Clear() { sent.clear(); }
		[[nodiscard]] std::size_t Size() const { return sent.size(); }

	private:
		static constexpr std::size_t                                                    MAX_KEPT = 256;
		std::map<std::tuple<Target, std::uint32_t, std::uint8_t>, Clock::time_point> sent;
	};
}
