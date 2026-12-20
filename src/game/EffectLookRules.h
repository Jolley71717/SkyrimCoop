#pragma once

#include "Protocol.h"
#include "RideBook.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Lasting effects seen (docs/DESIGN.md, "Lasting effects seen"): the rules, free of the game (src/game/EffectLooks.h is the
// game's side; tests/EffectLookTests.cpp).
//
// The class is every lasting magic effect that shows on an actor, on every actor one game runs and another shows (a
// player's stand-in, every NPC's copy: a person, a creature, a dragon, a follower, a summon), whatever put it there: a
// spell cast (Oakflesh, a cloak, a ward held, Invisibility), a potion, a power or a shout (Become Ethereal), a scroll, a
// worn enchantment, an ability, another actor's spell or a trap (a burn, a frost, a poison). The engine shows such an
// effect only in the game that has it, and that is the game that runs the actor: a friend's potion, an enchantment's
// glow or a cloak cast before the other joined is never seen there, and a copy shows nothing of its runner's effects.
// So:
// - Said: the game that runs an actor reads its active effects (Visible: what the engine shows for as long as it lasts:
//   a shader or an art kept on, or Invisibility), picks at most Protocol::MAX_LOOK_EFFECTS of them (Pick), and says the
//   set whenever it changes or an effect is cast again (Said), its end when nothing shows any more or the actor goes.
// - Shown: every other game shows that set on the actor that shows it there, looks only (the effect shader, the art,
//   Invisibility's refraction), each for as long as it has left plus END_GRACE (Wanted) unless its runner says it ended
//   first. An effect the engine shows there already (the stand-in cast it too, from its friend's replayed cast) is the
//   engine's: nothing more is put on (Judge).
// - Ended: an effect the engine put on a stand-in or a copy from a replayed cast that its runner's set does not have (a
//   cast that failed there, or dispelled there) is ended after NATIVE_AGE (EndNative): the look follows its runner.
namespace EffectLookRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;
	using Rider = RideBook::Rider;
	using Protocol::LookEffect;

	// How often a game reads the effects of the actors it runs.
	inline constexpr auto SAY_EVERY = 250ms;
	// How often the looks it shows are tended (put on, kept, taken off).
	inline constexpr auto TEND_EVERY = 100ms;
	// How often the effects of the stand-ins and copies are read for ones their runner does not have.
	inline constexpr auto NATIVE_EVERY = 500ms;
	// A look is shown this long past the time its runner said it had left (its end comes as a new set before that).
	inline constexpr auto END_GRACE = 3s;
	// What the engine is told a look we put on lasts; renewed each tend while it is wanted: one left over (a save, a crash
	// of the tend) is gone by itself this long after.
	inline constexpr float LEASE = 20.0f;
	// A look put on that the engine dropped (a 3D change, a cell's) is put on again at most this often.
	inline constexpr auto REAPPLY_COOL = 1s;
	// An effect cast again: its time left grew by more than this past what its runner said before, less the time since.
	inline constexpr float REFRESH_SLACK = 2.0f;
	// A stand-in's or a copy's own effect is ended once this old (s) when its runner's set lacks it: the set said after a
	// cast reaches the other game later than the replayed cast.
	inline constexpr float NATIVE_AGE = 2.0f;
	// And not in the first this long of a session (the sets of everyone are still coming).
	inline constexpr auto START_QUIET = 3s;
	// Invisibility's refraction on the actor that shows it (the engine's own invisibility sets the same; not checked in a
	// game yet).
	inline constexpr float INVISIBLE_REFRACTION = 1.0f;
	// Tenths of a second a time left on the wire counts in.
	inline constexpr float TENTHS = 10.0f;

	// What the game reads of one active effect on an actor.
	struct Facts
	{
		std::uint32_t effect = 0;        // its magic effect record (0: none)
		std::uint32_t source = 0;        // its spell, potion, scroll or enchantment (0: none, or one made as the game ran)
		bool          runtime = false;   // its effect record was made as the game ran (0xFF): no other game has it
		bool          inactive = false;  // its conditions keep it off
		bool          dispelled = false;
		bool          invisibility = false;  // the Invisibility archetype: it shows by the actor's refraction
		bool          persist = false;       // the record's FX Persist: its shader and art stay while it lasts
		bool          noHitEffect = false;   // the record's No Hit Effect: nothing of it shows
		bool          shader = false;        // the record has an effect shader
		bool          art = false;           // the record has a hit art
		float         elapsed = 0.0f;        // s since it began
		float         duration = 0.0f;       // s it lasts (0 or less: none of its own)
	};

	// Whether an effect shows on the actor for as long as it lasts (and is to be said): on, not over, a record every game
	// can have, and either Invisibility or a kept shader or art. A flash on a hit (no FX Persist) is the hit's, not a look.
	[[nodiscard]] inline bool Visible(const Facts& a_facts)
	{
		if (a_facts.effect == 0 || a_facts.runtime || a_facts.inactive || a_facts.dispelled) {
			return false;
		}
		if (a_facts.duration > 0.0f && !(a_facts.elapsed < a_facts.duration)) {
			return false;
		}
		return a_facts.invisibility || (a_facts.persist && !a_facts.noHitEffect && (a_facts.shader || a_facts.art));
	}

	// Its time left on the wire: tenths of a second, at least 1; none of its own is Protocol::LOOK_LASTING.
	[[nodiscard]] inline std::uint16_t LeftOf(const Facts& a_facts)
	{
		if (!(a_facts.duration > 0.0f) || !std::isfinite(a_facts.duration)) {
			return Protocol::LOOK_LASTING;
		}
		const float left = (a_facts.duration - (std::max)(a_facts.elapsed, 0.0f)) * TENTHS;
		if (!std::isfinite(left)) {
			return Protocol::LOOK_LASTING;
		}
		return static_cast<std::uint16_t>(std::clamp(std::ceil(left), 1.0f, static_cast<float>(Protocol::LOOK_LASTING - 1)));
	}

	// Whether a has longer left than b (lasting is longest).
	[[nodiscard]] inline bool Longer(std::uint16_t a_left, std::uint16_t a_than)
	{
		return a_left == Protocol::LOOK_LASTING ? a_than != Protocol::LOOK_LASTING : a_than != Protocol::LOOK_LASTING && a_left > a_than;
	}

	// An actor's set from its active effects: the visible ones, each record once (the one with the longest left; its
	// source), at most MAX_LOOK_EFFECTS (Invisibility first, then the longest left), sorted by record.
	[[nodiscard]] inline std::vector<LookEffect> Pick(const std::vector<Facts>& a_effects)
	{
		struct One
		{
			LookEffect effect;
			bool       invisibility = false;
		};
		std::map<std::uint32_t, One> byEffect;
		for (const auto& facts : a_effects) {
			if (!Visible(facts)) {
				continue;
			}
			const LookEffect effect{ .effect = facts.effect, .source = (facts.source >> 24) == 0xFF ? 0u : facts.source, .left = LeftOf(facts) };
			const auto       it = byEffect.find(facts.effect);
			if (it == byEffect.end()) {
				byEffect.emplace(facts.effect, One{ effect, facts.invisibility });
			} else if (Longer(effect.left, it->second.effect.left)) {
				it->second = One{ effect, it->second.invisibility || facts.invisibility };
			}
		}
		std::vector<One> all;
		all.reserve(byEffect.size());
		for (auto& [id, one] : byEffect) {
			all.push_back(one);
		}
		if (all.size() > Protocol::MAX_LOOK_EFFECTS) {
			std::stable_sort(all.begin(), all.end(), [](const One& a_one, const One& a_other) {
				if (a_one.invisibility != a_other.invisibility) {
					return a_one.invisibility;
				}
				return Longer(a_one.effect.left, a_other.effect.left);
			});
			all.resize(Protocol::MAX_LOOK_EFFECTS);
		}
		std::vector<LookEffect> out;
		out.reserve(all.size());
		for (const auto& one : all) {
			out.push_back(one.effect);
		}
		std::ranges::sort(out, {}, &LookEffect::effect);
		return out;
	}

	// The set on the wire for a rider: on with its effects, or its end when none shows.
	[[nodiscard]] inline Protocol::EffectLook LookOf(const Rider& a_rider, std::vector<LookEffect> a_effects)
	{
		if (a_effects.empty()) {
			return RideBook::EndOf<Protocol::EffectLook>(a_rider);
		}
		Protocol::EffectLook look = RideBook::EndOf<Protocol::EffectLook>(a_rider);
		look.on = true;
		look.effects = std::move(a_effects);
		return look;
	}

	// What a game said of the actors it runs: a set is said when it differs from the last said (no set said is none), or
	// when an effect's time left grew past what was said less the time since (cast again).
	class Said
	{
	public:
		[[nodiscard]] bool Due(const Rider& a_rider, const std::vector<LookEffect>& a_effects, Clock::time_point a_now) const
		{
			const auto it = said.find(a_rider);
			if (it == said.end()) {
				return !a_effects.empty();
			}
			const auto& before = it->second.effects;
			if (before.size() != a_effects.size()) {
				return true;
			}
			const float since = std::chrono::duration<float>(a_now - it->second.at).count() * TENTHS;
			for (std::size_t i = 0; i < a_effects.size(); ++i) {
				const auto& now = a_effects[i];
				const auto& then = before[i];
				if (now.effect != then.effect || (now.left == Protocol::LOOK_LASTING) != (then.left == Protocol::LOOK_LASTING)) {
					return true;
				}
				if (now.left != Protocol::LOOK_LASTING && static_cast<float>(now.left) > static_cast<float>(then.left) - since + REFRESH_SLACK * TENTHS) {
					return true;  // cast again
				}
			}
			return false;
		}

		// a_effects said for a_rider at a_now (none: its end, nothing kept).
		void Note(const Rider& a_rider, const std::vector<LookEffect>& a_effects, Clock::time_point a_now)
		{
			if (a_effects.empty()) {
				said.erase(a_rider);
			} else {
				said[a_rider] = One{ a_effects, a_now };
			}
		}

		// The riders said before that are not among a_seen (no longer ours, or gone): forgotten, returned to say their end.
		std::vector<Rider> Gone(const std::set<Rider>& a_seen)
		{
			std::vector<Rider> out;
			for (auto it = said.begin(); it != said.end();) {
				if (!a_seen.contains(it->first)) {
					out.push_back(it->first);
					it = said.erase(it);
				} else {
					++it;
				}
			}
			return out;
		}

		void Clear() { said.clear(); }
		[[nodiscard]] std::size_t Count() const { return said.size(); }

	private:
		struct One
		{
			std::vector<LookEffect> effects;
			Clock::time_point       at;
		};
		std::map<Rider, One> said;
	};

	// Batches of at most MAX_EFFECT_LOOKS sets, to send.
	[[nodiscard]] inline std::vector<Protocol::EffectLooks> Batch(std::vector<Protocol::EffectLook> a_looks)
	{
		std::vector<Protocol::EffectLooks> out;
		for (std::size_t i = 0; i < a_looks.size(); i += Protocol::MAX_EFFECT_LOOKS) {
			Protocol::EffectLooks msg;
			const auto            end = (std::min)(a_looks.size(), i + Protocol::MAX_EFFECT_LOOKS);
			msg.looks.assign(a_looks.begin() + static_cast<std::ptrdiff_t>(i), a_looks.begin() + static_cast<std::ptrdiff_t>(end));
			out.push_back(std::move(msg));
		}
		return out;
	}

	// ---- the other games' sets, shown here ----

	// One effect wanted on an actor here: until when (none: as long as its runner says it).
	struct Want
	{
		std::uint32_t                    effect = 0;
		std::uint32_t                    source = 0;
		std::optional<Clock::time_point> until;
	};

	// The sets heard, by rider, with who said each.
	class Wanted
	{
	public:
		// A message heard at a_now: a full list (a joiner's) replaces every set known; each set replaces its rider's, an end
		// takes it away. A set with no effects (the reader lacks them all) is kept, empty.
		void Heard(const Protocol::EffectLooks& a_msg, Clock::time_point a_now)
		{
			if (a_msg.full) {
				sets.clear();
			}
			for (const auto& look : a_msg.looks) {
				const auto rider = RideBook::RiderOf(look);
				if (!look.on) {
					sets.erase(rider);
					continue;
				}
				Set set{ .sender = a_msg.sender };
				for (const auto& effect : look.effects) {
					Want want{ .effect = effect.effect, .source = effect.source };
					if (effect.left != Protocol::LOOK_LASTING) {
						want.until = a_now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(static_cast<float>(effect.left) / TENTHS)) + END_GRACE;
					}
					set.effects.push_back(want);
				}
				sets[rider] = std::move(set);
			}
		}

		// A player left: their own set and every set their game said go (their NPCs' new runners say theirs).
		void Left(std::uint32_t a_player)
		{
			std::erase_if(sets, [&](const auto& a_entry) { return a_entry.first.player == a_player || a_entry.second.sender == a_player; });
		}

		// The effects wanted on a rider now (those whose time is not up).
		[[nodiscard]] std::vector<Want> Of(const Rider& a_rider, Clock::time_point a_now) const
		{
			std::vector<Want> out;
			const auto        it = sets.find(a_rider);
			if (it == sets.end()) {
				return out;
			}
			for (const auto& want : it->second.effects) {
				if (!want.until || *want.until > a_now) {
					out.push_back(want);
				}
			}
			return out;
		}

		// Whether a_effect is wanted on a rider now.
		[[nodiscard]] bool Has(const Rider& a_rider, std::uint32_t a_effect, Clock::time_point a_now) const
		{
			const auto wanted = Of(a_rider, a_now);
			return std::ranges::any_of(wanted, [&](const Want& a_want) { return a_want.effect == a_effect; });
		}

		[[nodiscard]] std::vector<Rider> Riders() const
		{
			std::vector<Rider> out;
			out.reserve(sets.size());
			for (const auto& [rider, set] : sets) {
				out.push_back(rider);
			}
			return out;
		}

		[[nodiscard]] std::uint32_t SenderOf(const Rider& a_rider) const
		{
			const auto it = sets.find(a_rider);
			return it == sets.end() ? 0u : it->second.sender;
		}

		void Clear() { sets.clear(); }
		[[nodiscard]] std::size_t Count() const { return sets.size(); }

	private:
		struct Set
		{
			std::uint32_t     sender = 0;
			std::vector<Want> effects;
		};
		std::map<Rider, Set> sets;
	};

	// Where a set is shown: on a stand-in or a copy only; our own player and the NPCs we run are ours to say.
	enum class Where : std::uint8_t
	{
		kNone,     // no actor shows it here (or not loaded)
		kOurs,     // our player or an NPC this game runs: never shown from another game's word
		kStandIn,  // a friend's stand-in
		kCopy,     // a copy of an NPC another game runs
	};

	[[nodiscard]] inline bool Shows(Where a_where) { return a_where == Where::kStandIn || a_where == Where::kCopy; }

	// One look we put on an actor: alive while the engine still has it; when put on.
	struct Shown
	{
		bool              alive = false;
		Clock::time_point at;
	};

	// What to do with an actor's looks this tend.
	struct Plan
	{
		std::vector<std::uint32_t> apply;   // put on (wanted, not shown by the engine, ours not alive and not put on lately)
		std::vector<std::uint32_t> keep;    // ours, alive and wanted: its lease renewed
		std::vector<std::uint32_t> stop;    // ours, no longer wanted or the engine shows it itself
		std::vector<std::uint32_t> native;  // wanted and the engine shows it already (the actor has that effect)
	};

	// The plan for one actor: a_wanted (its runner's set), a_natives (the visible effects the engine has on it), a_ours
	// (the looks we put on it). Where it shows nothing (not a stand-in or a copy) everything of ours stops.
	[[nodiscard]] inline Plan Judge(Where a_where, const std::vector<Want>& a_wanted, const std::set<std::uint32_t>& a_natives, const std::map<std::uint32_t, Shown>& a_ours, Clock::time_point a_now)
	{
		Plan                    plan;
		std::set<std::uint32_t> wanted;
		if (Shows(a_where)) {
			for (const auto& want : a_wanted) {
				if (a_natives.contains(want.effect)) {
					plan.native.push_back(want.effect);
					continue;
				}
				wanted.insert(want.effect);
				const auto it = a_ours.find(want.effect);
				if (it == a_ours.end()) {
					plan.apply.push_back(want.effect);
				} else if (it->second.alive) {
					plan.keep.push_back(want.effect);
				} else if (a_now - it->second.at >= REAPPLY_COOL) {
					plan.apply.push_back(want.effect);  // the engine dropped it: again
				}
			}
		}
		for (const auto& [effect, shown] : a_ours) {
			if (!wanted.contains(effect)) {
				plan.stop.push_back(effect);
			}
		}
		return plan;
	}

	// Whether Invisibility's refraction is wanted on an actor: one of its wanted effects is Invisibility and the engine
	// does not show it there itself.
	[[nodiscard]] inline bool Refract(Where a_where, bool a_wantedInvisible, bool a_nativeInvisible)
	{
		return Shows(a_where) && a_wantedInvisible && !a_nativeInvisible;
	}

	// Whether an effect the engine has on a stand-in or a copy is ended: visible, cast by the actor itself (a replayed
	// cast; another's spell on it is its runner's word too, but not ours to end), not in its runner's set, at least
	// NATIVE_AGE old, and the session at least START_QUIET old.
	struct NativeFacts
	{
		Facts             facts;
		bool              selfCast = false;
		bool              wanted = false;
		Clock::duration   session{};
	};

	[[nodiscard]] inline bool EndNative(Where a_where, const NativeFacts& a_native)
	{
		return Shows(a_where) && Visible(a_native.facts) && a_native.selfCast && !a_native.wanted && a_native.facts.elapsed >= NATIVE_AGE && a_native.session >= START_QUIET;
	}

	// A set for the developer channel: "<effect>@<left tenths|lasting>,...".
	[[nodiscard]] inline std::string Text(const std::vector<LookEffect>& a_effects)
	{
		if (a_effects.empty()) {
			return "none";
		}
		std::string out;
		for (const auto& effect : a_effects) {
			out += out.empty() ? "" : ",";
			out += effect.left == Protocol::LOOK_LASTING ? std::format("{:08X}@lasting", effect.effect) : std::format("{:08X}@{}", effect.effect, effect.left);
		}
		return out;
	}

	// A rider for the developer channel: "player:<id>" or "npc:<id>[@<spawner>]".
	[[nodiscard]] inline std::string RiderText(const Rider& a_rider)
	{
		if (a_rider.player != 0) {
			return std::format("player:{}", a_rider.player);
		}
		return a_rider.npc.IsSpawn() ? std::format("npc:{:08X}@{}", a_rider.npc.id, a_rider.npc.spawner) : std::format("npc:{:08X}", a_rider.npc.id);
	}
}
