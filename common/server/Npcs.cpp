// The NPCs: who runs each, and what goes with them as another game does.

#include "server/World.h"

#include <cstdint>
#include <format>
#include <map>
#include <utility>

namespace SessionServer
{
	void World::endChange(const Protocol::NpcKey& a_key)
	{
		if (npcsChanged.erase(a_key) != 0) {
			broadcast(Protocol::Encode(Protocol::NpcChanged{ .key = a_key }), true, nullptr);
		}
	}

	// An NPC is a_player's to run from now, whoever ran it: everything kept of its runner starts over. a_unsaid: the blows the
	// last runner dealt with no health said since (NpcFates::TakeUnsaid), by hitter, for the new one after it heard a_changes.
	void World::handOver(std::uint32_t a_player, const Protocol::NpcKey& a_npc, std::uint32_t a_was, Clock::time_point a_now, Protocol::NpcOwners& a_changes, Unsaid& a_unsaid)
	{
		a_changes.owners.push_back({ a_npc, a_player });
		npcGear.erase(a_npc);  // the new runner reports its own
		loot.Born(a_npc);
		rides.Granted(a_npc, a_now);
		sits.Granted(a_npc, a_now);
		if (a_was == a_player) {
			return;
		}
		endChange(a_npc);  // in the last one's world it was
		fates.HandedOver(a_npc, a_was, a_now);
		for (const auto& blow : fates.TakeUnsaid(a_npc, a_player)) {
			auto& hits = a_unsaid[blow.hitter];
			hits.hitter = blow.hitter;
			if (hits.hits.size() < Protocol::MAX_NPC_HITS) {
				hits.hits.push_back(blow.hit);
			}
		}
	}

	// After the owners: the claimant deals them as the runner (TLA+ NpcBlow F6, F7).
	void World::sendUnsaid(const PeerKey& a_to, std::uint32_t a_player, const Unsaid& a_unsaid)
	{
		for (const auto& [hitter, hits] : a_unsaid) {
			send(a_to, Protocol::Encode(hits), true);
		}
		if (!a_unsaid.empty()) {
			log(std::format("server: blow(s) of {} hitter(s) the last runner dealt with no health said since passed on to player {}, who took the NPC(s) over", a_unsaid.size(), a_player));
		}
	}
}
