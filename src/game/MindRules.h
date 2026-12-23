#pragma once

#include "MindBook.h"
#include "Protocol.h"
#include "game/EffectRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <span>
#include <tuple>
#include <vector>

// What calms, frightens, enrages, heartens or paralyses an NPC, held in every game (kNpcMinds, protocol 49;
// docs/DESIGN.md, "Magic on NPCs", "In every game"). The game's side is src/game/Minds.cpp, the server's
// common/MindBook.h; no game here: tests/MindTests.cpp.
//
// Which effects is told by the game's own data (an effect's kind, the value it changes, how long), never by a list of
// spells, so a mod's spell of such a kind is held as the game's own are.
namespace MindRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// RE::ActorValue's (Minds.cpp checks them): how ready an actor is to fight, whether it flees, and its paralysis.
	inline constexpr std::int32_t AV_AGGRESSION = 0;
	inline constexpr std::int32_t AV_CONFIDENCE = 1;
	inline constexpr std::int32_t AV_PARALYSIS = 53;

	// A kind whose magnitude is the highest level it works on, not how much it changes: the engine sets the value itself as
	// the effect starts (TargetValueModifierEffect::Start, AE +5E5660, SE +565A80).
	[[nodiscard]] constexpr bool LevelCapped(std::int32_t a_archetype)
	{
		return a_archetype == EffectRules::kCalm || a_archetype == EffectRules::kDemoralize || a_archetype == EffectRules::kFrenzy || a_archetype == EffectRules::kTurnUndead ||
		       a_archetype == EffectRules::kRally;
	}

	[[nodiscard]] constexpr bool Paralyses(std::int32_t a_archetype, std::int32_t a_value)
	{
		return a_archetype == EffectRules::kParalysis ||
		       ((a_archetype == EffectRules::kValueModifier || a_archetype == EffectRules::kPeakValueModifier) && a_value == AV_PARALYSIS);
	}

	// Whether an effect is one of the mind that every game holds: of such a kind (or a change of the same values by a
	// plain one), for a time. One without an end is an ability's or a worn thing's, which each game's NPC has of its own.
	[[nodiscard]] constexpr bool Carried(std::int32_t a_archetype, std::int32_t a_value, float a_seconds, bool a_always)
	{
		if (a_always || !(a_seconds > 0.0f) || a_seconds > static_cast<float>(Protocol::MAX_EFFECT_SECONDS)) {
			return false;
		}
		return LevelCapped(a_archetype) || Paralyses(a_archetype, a_value) ||
		       ((a_archetype == EffectRules::kValueModifier || a_archetype == EffectRules::kPeakValueModifier) && (a_value == AV_AGGRESSION || a_value == AV_CONFIDENCE));
	}

	// ---- one effect ----

	// Which effect it is, in any game: of which item, and which of its effects; one of an item the others lack by its
	// magic effect.
	using Id = std::tuple<std::uint32_t, std::uint8_t, std::uint32_t>;

	[[nodiscard]] inline Id IdOf(const Protocol::MindEffect& a_effect)
	{
		return a_effect.item != 0 ? Id{ a_effect.item, a_effect.index, 0 } : Id{ 0, 0, a_effect.base };
	}

	[[nodiscard]] inline const Protocol::MindEffect* Find(std::span<const Protocol::MindEffect> a_in, const Id& a_id)
	{
		const auto it = std::ranges::find_if(a_in, [&](const Protocol::MindEffect& a_effect) { return IdOf(a_effect) == a_id; });
		return it == a_in.end() ? nullptr : &*it;
	}

	// Each effect once, the one with the most time left (two casters' of one spell), and at most as many as a message holds.
	[[nodiscard]] inline std::vector<Protocol::MindEffect> Once(std::vector<Protocol::MindEffect> a_effects)
	{
		std::ranges::sort(a_effects, [](const auto& a_l, const auto& a_r) { return std::pair{ IdOf(a_l), -a_l.left } < std::pair{ IdOf(a_r), -a_r.left }; });
		const auto same = std::ranges::unique(a_effects, [](const auto& a_l, const auto& a_r) { return IdOf(a_l) == IdOf(a_r); });
		a_effects.erase(same.begin(), same.end());
		if (a_effects.size() > Protocol::MAX_MINDS) {
			std::ranges::stable_sort(a_effects, [](const auto& a_l, const auto& a_r) { return a_l.left > a_r.left; });
			a_effects.resize(Protocol::MAX_MINDS);
		}
		return a_effects;
	}

	// ---- what a runner says ----

	// Two games' clocks and a tick's delay: a time left this far from the one expected is another cast of the spell.
	inline constexpr float SLIP = 1.5f;
	// An NPC's is said at most this often, and what still holds is said again after AGAIN (a word dropped on the way).
	inline constexpr auto SAY_EVERY = 500ms;
	inline constexpr auto AGAIN = 10s;

	// Whether a_has (the NPC's now) differs from a_said (what the session was last told, aged to now): one more, one less,
	// or one cast anew.
	[[nodiscard]] inline bool Differs(std::span<const Protocol::MindEffect> a_said, std::span<const Protocol::MindEffect> a_has)
	{
		const auto ending = [](const Protocol::MindEffect& a_effect) { return a_effect.left <= SLIP; };
		for (const auto& effect : a_has) {
			const auto said = Find(a_said, IdOf(effect));
			if (said ? std::fabs(said->left - effect.left) > SLIP : !ending(effect)) {
				return true;
			}
		}
		return std::ranges::any_of(a_said, [&](const Protocol::MindEffect& a_effect) { return !ending(a_effect) && !Find(a_has, IdOf(a_effect)); });
	}

	// ---- what is done to this game's NPC ----

	struct Plan
	{
		std::vector<Protocol::MindEffect> put;     // missing: put on with what is left of it
		std::vector<Protocol::MindEffect> retime;  // there, with another time left: set to this
		std::vector<Id>                   end;     // ended in its runner's game

		[[nodiscard]] bool Nothing() const { return put.empty() && retime.empty() && end.empty(); }
	};

	// a_word: what its runner says holds now (aged to now); a_ended: what it said before and no more; a_has: what is on the
	// actor here; a_runs: this game runs the NPC now (it takes over what the last runner said), else it shows a copy.
	// A paralysis is put on only where the NPC runs: a copy is held down by the knock its runner's game says (KnockRules).
	[[nodiscard]] inline Plan PlanFor(std::span<const Protocol::MindEffect> a_word, std::span<const Id> a_ended, std::span<const Protocol::MindEffect> a_has, bool a_runs,
		auto&& a_paralyses)
	{
		Plan plan;
		for (const auto& effect : a_word) {
			if (const auto has = Find(a_has, IdOf(effect))) {
				if (std::fabs(has->left - effect.left) > SLIP) {
					plan.retime.push_back(effect);
				}
			} else if (effect.left > SLIP && (a_runs || !a_paralyses(effect))) {
				plan.put.push_back(effect);
			}
		}
		for (const auto& id : a_ended) {
			if (!Find(a_word, id) && Find(a_has, id)) {
				plan.end.push_back(id);
			}
		}
		return plan;
	}

	// ---- one NPC, as this game knows it ----

	// A put that does not take is tried again this many times, this far apart, and an effect that ended is looked for this
	// long.
	inline constexpr int  MAX_TRIES = 3;
	inline constexpr auto TRY_EVERY = 1s;
	inline constexpr auto ENDS_FOR = 5s;

	struct Npc
	{
		std::vector<Protocol::MindEffect> word;   // the session's last, by its runner or by us
		Clock::time_point                 at{};   // when
		std::vector<Id>                   ended;  // what the word before had and this one has not
		Clock::time_point                 endedAt{};
		bool                              ran = false;      // this game ran it at the last look
		bool                              takeOver = false;  // ours now, the word not yet made so here: nothing is said till then
		int                               tries = 0;
		Clock::time_point                 nextTry{};
		Clock::time_point                 nextSay{};

		[[nodiscard]] std::vector<Protocol::MindEffect> Word(Clock::time_point a_now) const { return MindBook::Aged(word, a_now - at); }

		// A word heard: its runner's, or (a_ours: this game runs the NPC now) the last runner's, which only adds: what this
		// game's NPC has by now is this game's to say.
		void Heard(std::vector<Protocol::MindEffect> a_effects, bool a_ours, Clock::time_point a_now)
		{
			auto before = Word(a_now);
			a_effects = Once(std::move(a_effects));
			if (a_ours) {
				for (const auto& effect : before) {
					if (!Find(a_effects, IdOf(effect))) {
						a_effects.push_back(effect);
					}
				}
				takeOver = true;
			} else {
				ended.clear();
				for (const auto& effect : before) {
					if (!Find(a_effects, IdOf(effect))) {
						ended.push_back(IdOf(effect));
					}
				}
				endedAt = a_now;
			}
			word = Once(std::move(a_effects));
			at = a_now;
			tries = 0;
			nextTry = {};
		}

		// Whether this game says a_has now, which it does of an NPC it runs: it changed, or it still holds and was said long ago.
		[[nodiscard]] bool Says(std::span<const Protocol::MindEffect> a_has, Clock::time_point a_now)
		{
			if (takeOver || a_now < nextSay) {
				return false;
			}
			const auto said = Word(a_now);
			if (!Differs(said, a_has) && (a_has.empty() || a_now - at < AGAIN)) {
				return false;
			}
			Told(a_has, a_now);
			return true;
		}

		void Told(std::span<const Protocol::MindEffect> a_has, Clock::time_point a_now)
		{
			word.assign(a_has.begin(), a_has.end());
			at = a_now;
			ended.clear();
			nextSay = a_now + SAY_EVERY;
		}

		// Nothing is on it and nothing is to be ended: forgotten.
		[[nodiscard]] bool Done(Clock::time_point a_now) const { return !takeOver && Word(a_now).empty() && a_now - (std::max)(at, endedAt) > ENDS_FOR; }
	};

	// ---- whose game judges an effect's conditions ----

	// One condition of an effect, as far as this asks: whom it is asked of (CONDITIONITEMOBJECT: 0 the target the effect is
	// on, 1 its caster, 2 a reference), and which question.
	struct Condition
	{
		std::int32_t object = 0;
		bool         swapped = false;    // the game's "swap subject and target"
		bool         ofPlayer = false;   // the reference it is asked of is the player
		std::int32_t function = 0;
	};
	inline constexpr std::int32_t OF_SELF = 0;
	inline constexpr std::int32_t OF_TARGET = 1;
	inline constexpr std::int32_t OF_REFERENCE = 2;
	// FUNCTION_ID::kIsDualCasting: its runner's game has the answer already (the effect goes with it), and the engine sets
	// it on the caster for the moment it asks (+5D1C10), so ours must not ask it by itself.
	inline constexpr std::int32_t IS_DUAL_CASTING = 627;

	// Whether an effect's conditions ask something of its caster that only the caster's own game knows: a perk (Master of
	// the Mind's calm of the undead, Deep Freeze), an equipped thing, a race. The friend's stand-in in its runner's game has
	// none of them, so asked there they always failed.
	[[nodiscard]] inline bool AsksCaster(std::span<const Condition> a_conditions)
	{
		bool asks = false;
		for (const auto& one : a_conditions) {
			const bool ofCaster = one.object == OF_REFERENCE ? one.ofPlayer : one.swapped ? one.object == OF_SELF : one.object == OF_TARGET;
			if (ofCaster && one.function == IS_DUAL_CASTING) {
				return false;
			}
			asks = asks || ofCaster;
		}
		return asks;
	}
}
