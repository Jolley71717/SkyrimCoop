#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <map>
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

	class Book
	{
	public:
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
				kept.insert_or_assign(a_mind.key, Entry{ a_mind.effects, a_now, a_player });
			}
			return runs ? Taken::kSaid : Taken::kLast;
		}

		// It died, or is gone from its spawner's world.
		void Gone(const Protocol::NpcKey& a_key) { kept.erase(a_key); }

		// a_player left, and what its game made as it ran with it.
		void Leave(std::uint32_t a_player)
		{
			std::erase_if(kept, [&](const auto& a_entry) { return a_entry.first.IsSpawn() && a_entry.first.spawner == a_player; });
		}

		// Everything that still holds, for a joiner.
		[[nodiscard]] std::vector<Protocol::NpcMind> All(Clock::time_point a_now) const
		{
			std::vector<Protocol::NpcMind> out;
			for (const auto& [key, entry] : kept) {
				if (auto effects = Aged(entry.effects, a_now - entry.at); !effects.empty()) {
					out.push_back({ key, std::move(effects) });
				}
			}
			return out;
		}

		void Prune(Clock::time_point a_now)
		{
			std::erase_if(kept, [&](const auto& a_entry) { return a_now - a_entry.second.at > EMPTY_KEPT && Aged(a_entry.second.effects, a_now - a_entry.second.at).empty(); });
		}

		[[nodiscard]] std::size_t Size() const { return kept.size(); }
		void                      Clear() { kept.clear(); }

	private:
		struct Entry
		{
			std::vector<Protocol::MindEffect> effects;
			Clock::time_point                 at{};
			std::uint32_t                     by = 0;  // who said it
		};
		std::map<Protocol::NpcKey, Entry> kept;
	};
}
