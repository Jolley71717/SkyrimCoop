#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <map>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

// What is on NPCs' minds, as the server keeps it (kNpcMinds, protocol 49; docs/DESIGN.md, "Magic on NPCs", "In every
// game"): the last word of each NPC's runner on what calms, frightens, enrages, heartens or paralyses it, and how long
// that still holds. It outlives the runner's hold on the NPC, so the next game to run it goes on with it, and a joiner
// hears it. The game that ran the NPC until a moment ago has a last word: what took hold there as it changed hands (a
// friend's spell that crossed the hand-over). It never undoes what the new runner has said since.
// No game and no network here: tests/MindTests.cpp.
namespace MindBook
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// NPCs kept at once (a mass frenzy in a city is a few dozen). Past it the word is still passed on, not kept.
	inline constexpr std::size_t MAX_KEPT = 512;
	// An NPC nothing is on any more is kept this long, for a last runner's word that is on its way (NpcFates::DEATH_GRACE
	// is 3 s).
	inline constexpr auto EMPTY_KEPT = 5s;

	enum class Taken
	{
		kRefused,  // neither its runner nor the one before it: passed to nobody
		kSaid,     // its runner's word
		kLast,     // the last runner's, for the new one to go on with
	};

	// What of a_effects still holds a_age after it was said.
	[[nodiscard]] inline std::vector<Protocol::MindEffect> Aged(std::vector<Protocol::MindEffect> a_effects, Clock::duration a_age)
	{
		const auto age = std::chrono::duration<float>(a_age).count();
		for (auto& effect : a_effects) {
			effect.left -= age > 0.0f ? age : 0.0f;
		}
		std::erase_if(a_effects, [](const Protocol::MindEffect& a_effect) { return a_effect.left <= 0.0f; });
		return a_effects;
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

	// ---- what holds on one NPC ----

	struct Word
	{
		std::vector<Protocol::MindEffect> effects;
		Clock::time_point                 at{};
		std::uint32_t                     by = 0;  // who said it
		std::vector<Id>                   before;  // of those, the ones a runner before said and this one's game lacks

		[[nodiscard]] std::vector<Protocol::MindEffect> Now(Clock::time_point a_now) const { return Aged(effects, a_now - at); }

		// a_by's word. a_lacks: its game was told of effects it does not have (a mod's), so its silence on one it never said
		// ends nothing: that one goes on for the games that have it, until its time is over. What ended is returned.
		std::vector<Id> Take(std::vector<Protocol::MindEffect> a_effects, std::uint32_t a_by, bool a_lacks, Clock::time_point a_now)
		{
			std::vector<Id> gone;
			std::vector<Id> kept;
			for (const auto& effect : Now(a_now)) {
				const auto id = IdOf(effect);
				if (Find(a_effects, id)) {
					continue;
				}
				if (a_lacks && (by != a_by || std::ranges::find(before, id) != before.end())) {
					a_effects.push_back(effect);
					kept.push_back(id);
				} else {
					gone.push_back(id);
				}
			}
			effects = Once(std::move(a_effects));
			at = a_now;
			by = a_by;
			before = std::move(kept);
			return gone;
		}
	};

	class Book
	{
	public:
		// a_player's own effect goes to the NPC's runner: from now on that runner may name them as the caster of one there.
		void Cast(std::uint32_t a_player, const Protocol::NpcKey& a_key)
		{
			if (!casters.contains(a_key) && casters.size() >= MAX_KEPT) {
				std::erase_if(casters, [&](const auto& a_entry) { return !kept.contains(a_entry.first); });
				if (casters.size() >= MAX_KEPT) {
					return;
				}
			}
			casters[a_key].insert(a_player);
		}

		// Who cast each effect, as far as a_player may say it: themselves, or someone whose effect went to that NPC through
		// this server. Any other name is taken out: a friend is never blamed (crime, a grudge) on another game's word alone.
		void CheckCasters(std::uint32_t a_player, Protocol::NpcMind& a_mind)
		{
			for (auto& effect : a_mind.effects) {
				if (effect.caster == a_player) {
					Cast(a_player, a_mind.key);
				} else if (const auto it = casters.find(a_mind.key); effect.caster != 0 && (it == casters.end() || !it->second.contains(effect.caster))) {
					effect.caster = 0;
				}
			}
		}

		// a_owner: who runs the NPC now (0: nobody); a_ranLately: a_player ran it until a moment ago.
		Taken Said(std::uint32_t a_player, std::uint32_t a_owner, bool a_ranLately, const Protocol::NpcMind& a_mind, Clock::time_point a_now)
		{
			const bool runs = a_player != 0 && a_player == a_owner;
			if (!runs && !a_ranLately) {
				return Taken::kRefused;
			}
			const auto it = kept.find(a_mind.key);
			// The new runner spoke first: its word stands, and it says the rest once it has taken it over.
			if (!runs && it != kept.end() && a_owner != 0 && it->second.by == a_owner) {
				return Taken::kLast;
			}
			if (it == kept.end() && kept.size() >= MAX_KEPT) {
				Prune(a_now);
			}
			if (it != kept.end() || kept.size() < MAX_KEPT) {
				(void)kept[a_mind.key].Take(a_mind.effects, a_player, a_mind.lacks, a_now);
			}
			return runs ? Taken::kSaid : Taken::kLast;
		}

		// It died, or is gone from its spawner's world.
		void Gone(const Protocol::NpcKey& a_key)
		{
			kept.erase(a_key);
			casters.erase(a_key);
		}

		// It is another key's from now (common/MadeBook.h, Rename).
		void Rename(const Protocol::NpcKey& a_from, const Protocol::NpcKey& a_to)
		{
			if (auto node = kept.extract(a_from)) {
				node.key() = a_to;
				kept.insert(std::move(node));
			}
			if (auto node = casters.extract(a_from)) {
				node.key() = a_to;
				casters.insert(std::move(node));
			}
		}

		// a_player left, and what its game made as it ran with it, but for a_keep (run on by the game that tamed it).
		void Leave(std::uint32_t a_player, const std::set<Protocol::NpcKey>& a_keep = {})
		{
			const auto theirs = [&](const auto& a_entry) { return a_entry.first.IsSpawn() && a_entry.first.spawner == a_player && !a_keep.contains(a_entry.first); };
			std::erase_if(kept, theirs);
			std::erase_if(casters, theirs);
			for (auto& [key, players] : casters) {
				players.erase(a_player);  // the id is another's when it is given again
			}
			for (auto& [key, entry] : kept) {
				for (auto& effect : entry.effects) {
					effect.caster = effect.caster == a_player ? 0 : effect.caster;
				}
			}
		}

		// Everything that still holds, for a joiner.
		[[nodiscard]] std::vector<Protocol::NpcMind> All(Clock::time_point a_now) const
		{
			std::vector<Protocol::NpcMind> out;
			for (const auto& [key, entry] : kept) {
				if (auto effects = entry.Now(a_now); !effects.empty()) {
					out.push_back({ key, std::move(effects) });
				}
			}
			return out;
		}

		void Prune(Clock::time_point a_now)
		{
			std::erase_if(kept, [&](const auto& a_entry) { return a_now - a_entry.second.at > EMPTY_KEPT && a_entry.second.Now(a_now).empty(); });
		}

		[[nodiscard]] std::size_t Size() const { return kept.size(); }
		void                      Clear()
		{
			kept.clear();
			casters.clear();
		}

	private:
		std::map<Protocol::NpcKey, Word>                    kept;
		std::map<Protocol::NpcKey, std::set<std::uint32_t>> casters;
	};
}
