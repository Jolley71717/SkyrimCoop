#pragma once

#include "MindBook.h"
#include "Protocol.h"
#include "game/EffectRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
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
	// While it isn't 0 a dragon can't fly (the engine's bit for that is set with the value, +6C6F80 ID 38506, and asked by its
	// own question whether an actor may fly, +673BB0 ID 37220; SE +5D0AD0 ID 36238), and Alduin can be hurt: an ability of his that needs him able to
	// fly ends, and its script takes the mark off his record that nothing hurts him; able to fly again, he has both back. That
	// is done in each game for the actor there, so each has the effect.
	inline constexpr std::int32_t AV_DRAGONREND = 153;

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
		       ((a_archetype == EffectRules::kValueModifier || a_archetype == EffectRules::kPeakValueModifier) && (a_value == AV_AGGRESSION || a_value == AV_CONFIDENCE || a_value == AV_DRAGONREND));
	}

	// ---- one effect ----

	using MindBook::Find;
	using MindBook::Id;
	using MindBook::IdOf;
	using MindBook::Once;

	// What this game's own data says of a word's effect: its kind, the value it changes, whether it is an ability's or a worn
	// thing's, and how strong and long its item makes it.
	struct Own
	{
		std::int32_t archetype = 0;
		std::int32_t value = 0;
		bool         always = false;
		float        magnitude = 0.0f;
		float        seconds = 0.0f;
		bool         strengthless = false;  // its magic effect takes no strength (EffectSetting's flag kNoMagnitude)
	};

	// What the engine gives an effect that takes no strength as it makes it, whatever its item says: such an item says 0, as
	// each paralysis of the game's own does (ValueModifierEffect's constructor, AE +5E6DD0, SE +5671F0).
	inline constexpr float STRENGTHLESS = 1.0f;

	// Of an effect no item here has (a player's own poison), at most this long at once: set anew while the word holds.
	inline constexpr float MADE_SECONDS = 30.0f;

	// The effect as this game may put it on: only one of the mind by this game's own data, whatever the word calls it, and
	// never stronger or longer than its item makes it here. One that lasts longer where it was cast (both hands, a perk) is
	// not cut short by that: its time is set anew as long as the word holds.
	[[nodiscard]] inline std::optional<Protocol::MindEffect> Bounded(Protocol::MindEffect a_effect, const Own& a_own)
	{
		if (!Carried(a_own.archetype, a_own.value, a_own.seconds, a_own.always)) {
			return std::nullopt;
		}
		a_effect.magnitude = a_own.strengthless ? STRENGTHLESS : (std::min)(a_effect.magnitude, std::fabs(a_own.magnitude));
		a_effect.seconds = (std::min)(a_effect.seconds, a_own.seconds);
		a_effect.left = (std::min)(a_effect.left, a_effect.seconds);
		return a_effect;
	}

	// ---- what a runner says ----

	// Two games' clocks and a tick's delay: a time left this far from the one expected is another cast of the spell.
	inline constexpr float SLIP = 1.5f;
	// An NPC's is said at most this often, and what still holds is said again after AGAIN (a word dropped on the way).
	inline constexpr auto SAY_EVERY = 500ms;
	inline constexpr auto AGAIN = 10s;
	// That nothing is on it any more is said again this many times, this far apart, for the same reason.
	inline constexpr int  END_AGAIN = 2;
	inline constexpr auto END_EVERY = 3s;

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
	// long on an actor that is loaded. One whose copy is not loaded is kept in mind till it is, for ENDED_KEPT at most.
	inline constexpr int  MAX_TRIES = 3;
	inline constexpr auto TRY_EVERY = 1s;
	inline constexpr auto ENDS_FOR = 5s;
	inline constexpr auto ENDED_KEPT = 10min;

	struct Npc
	{
		MindBook::Word                   word;   // the session's last, by its runner or by us
		bool                             lacks = false;  // effects this game does not have were left out of it
		std::vector<Id>                  ended;  // what words before had and this one has not, till taken off here
		Clock::time_point                endedAt{};
		std::optional<Clock::time_point> endsFrom;  // when they were first looked for on a loaded actor
		int                              ends = 0;  // times left to say that nothing is on it
		bool                             ran = false;      // this game ran it at the last look
		bool                             takeOver = false;  // ours now, the word not yet made so here: nothing is said till then
		int                              tries = 0;
		Clock::time_point                nextTry{};
		Clock::time_point                nextSay{};

		[[nodiscard]] std::vector<Protocol::MindEffect> Word(Clock::time_point a_now) const { return word.Now(a_now); }

		// A word heard of a_by: its runner's; or a_last: that of the game that ran it before, which only adds (what the new
		// runner has not said is not over). a_ours: this game runs the NPC now, and what it has by now is this game's to say.
		void Heard(const Protocol::NpcMind& a_mind, std::uint32_t a_by, bool a_last, bool a_ours, Clock::time_point a_now)
		{
			if (a_ours || a_last) {
				auto effects = Once(a_mind.effects);
				for (const auto& effect : Word(a_now)) {
					if (!a_ours || !Find(effects, IdOf(effect))) {
						effects.push_back(effect);
					}
				}
				word.effects = Once(std::move(effects));
				word.at = a_now;
				takeOver = takeOver || a_ours;
				lacks = lacks || a_mind.leftOut;
			} else {
				const auto gone = word.Take(Once(a_mind.effects), a_by, a_mind.lacks, a_now);
				if (!gone.empty()) {
					ended.insert(ended.end(), gone.begin(), gone.end());
					endedAt = a_now;
					endsFrom.reset();
				}
				lacks = a_mind.leftOut || (lacks && a_mind.lacks);
			}
			std::erase_if(ended, [&](const Id& a_id) { return Find(word.effects, a_id) != nullptr; });
			tries = 0;
			nextTry = {};
		}

		// Its copy here is loaded and was looked at: what ended is off it once that was so for ENDS_FOR.
		void Looked(Clock::time_point a_now)
		{
			if (ended.empty()) {
				return;
			}
			if (!endsFrom) {
				endsFrom = a_now;
			} else if (a_now - *endsFrom > ENDS_FOR) {
				ended.clear();
				endsFrom.reset();
			}
		}

		// Whether this game says a_has now, which it does of an NPC it runs: it changed, or it still holds and was said long
		// ago, or its end is due to be said again.
		[[nodiscard]] bool Says(std::span<const Protocol::MindEffect> a_has, Clock::time_point a_now)
		{
			if (takeOver || a_now < nextSay) {
				return false;
			}
			const bool again = a_has.empty() ? ends > 0 && a_now - word.at >= END_EVERY : a_now - word.at >= AGAIN;
			if (!again && !Differs(Word(a_now), a_has)) {
				return false;
			}
			Told(a_has, a_now);
			return true;
		}

		void Told(std::span<const Protocol::MindEffect> a_has, Clock::time_point a_now)
		{
			ends = !a_has.empty() ? 0 : !word.effects.empty() ? END_AGAIN : (std::max)(0, ends - 1);
			word = { .effects = { a_has.begin(), a_has.end() }, .at = a_now };
			ended.clear();
			endsFrom.reset();
			nextSay = a_now + SAY_EVERY;
		}

		// Nothing is on it and nothing is to be ended: forgotten.
		[[nodiscard]] bool Done(Clock::time_point a_now) const
		{
			return !takeOver && (!ran || ends == 0) && Word(a_now).empty() && a_now - (std::max)(word.at, endedAt) > (ended.empty() && !lacks ? Clock::duration{ ENDS_FOR } : Clock::duration{ ENDED_KEPT });
		}
	};

	// ---- our own calm, fear or fury that comes back to us ----

	// The highest level it works on goes out with our player's perks in it. When the NPC turns out to be our own game's, the
	// engine here asks those perks again (its check, AE +5BA950, entry point 0x1D of the caster), so it is given the level
	// without them. Remembered for the while a word takes to the server and back.
	class Levels
	{
	public:
		static constexpr std::size_t MAX = 128;
		static constexpr auto        KEPT = 15s;
		static constexpr std::uint8_t MADE = 0xFF;  // the index of one of an item our player made: a_item is its magic effect

		void Sent(const Protocol::NpcKey& a_key, std::uint32_t a_item, std::uint8_t a_index, float a_plain, Clock::time_point a_now)
		{
			std::erase_if(sent, [&](const One& a_one) { return a_now - a_one.at > KEPT || (a_one.key == a_key && a_one.item == a_item && a_one.index == a_index); });
			if (sent.size() >= MAX) {
				sent.erase(sent.begin());
			}
			sent.push_back({ a_key, a_item, a_index, a_plain, a_now });
		}

		// The level without perks; none: not one of ours.
		[[nodiscard]] std::optional<float> Plain(const Protocol::NpcKey& a_key, std::uint32_t a_item, std::uint8_t a_index, Clock::time_point a_now) const
		{
			for (const auto& one : sent) {
				if (one.key == a_key && one.item == a_item && one.index == a_index && a_now - one.at <= KEPT) {
					return one.plain;
				}
			}
			return std::nullopt;
		}

		void Clear() { sent.clear(); }

	private:
		struct One
		{
			Protocol::NpcKey  key;
			std::uint32_t     item = 0;
			std::uint8_t      index = 0;
			float             plain = 0.0f;
			Clock::time_point at{};
		};
		std::vector<One> sent;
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
