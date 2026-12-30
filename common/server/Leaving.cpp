// A player who leaves the session, or whose game goes apart from its world for their own opening and comes back: what they held of it.

#include "server/World.h"

#include <cstdint>
#include <format>
#include <span>
#include <string_view>
#include <utility>

namespace SessionServer
{
	// What a player holds of the session's world goes with them: as they leave the session, or their game goes apart.
	void World::leaveWorld(const PeerKey& a_key, const Peer& a_peer, bool a_goodbye)
	{
		// The NPC they talked with is free for the others.
		(void)talks.Left(a_peer.playerId);
		// Their drops still lying go with them: their game puts each back in its world as it leaves the session.
		const auto withdrawn = drops.Left(a_peer.playerId);
		for (const auto& gone : withdrawn) {
			broadcast(Protocol::Encode(gone), true, &a_key);
		}
		if (!withdrawn.empty()) {
			log(std::format("server: {} item(s) player {} dropped went with them", withdrawn.size(), a_peer.playerId));
		}
		// The dead their spells had up lie again, before they are nobody's.
		sendDowns(ups.Left(a_peer.playerId), a_peer.playerId, Protocol::UpEnd::kLeft, &a_key);
		scenesLost(scenes.Leave(a_peer.playerId), &a_key);
		guards.Left(a_peer.playerId);
		// The NPCs their game ran are nobody's now: the games that have them loaded claim them again. Their spawns go.
		if (const auto released = npcs.Leave(a_peer.playerId); !released.empty()) {
			Protocol::NpcOwners told;
			for (const auto& key : released) {
				told.owners.push_back({ key, 0 });
				npcGear.erase(key);
				npcHovers.erase(key);
				endChange(key);
				fates.Released(key);
				rides.Left(key, timeNow());
				sits.Left(key, timeNow());
			}
			broadcast(Protocol::Encode(told), true, &a_key);
			log(std::format("server: the {} NPC(s) player {} ran are nobody's now", released.size(), a_peer.playerId));
		}
		// What their game made goes from the book: a friend's game that shows one keeps its copy as its own (their twin of it
		// was its own all along) and says it again as its made NPC.
		if (const auto gone = made.Leave(a_peer.playerId); !gone.empty()) {
			log(std::format("server: the {} NPC(s) player {}'s game made are no longer shared from it", gone.size(), a_peer.playerId));
		}
		fates.Left(a_peer.playerId);
		minds.Leave(a_peer.playerId);
		dragons.Leave(a_peer.playerId);
		// What their scripts made of NPCs is over with their world; a game whose own scripts did the same says it again.
		std::erase_if(npcRaces, [&](const auto& a_npc) {
			if (a_npc.first.spawner != a_peer.playerId && a_npc.second.by != a_peer.playerId) {
				return false;
			}
			broadcast(Protocol::Encode(Protocol::NpcRace{ .key = a_npc.first }), true, &a_key);
			return true;
		});
		std::erase_if(npcHovers, [&](const auto& a_npc) { return a_npc.spawner == a_peer.playerId; });
		// Their ride, and those of the NPCs their game ran, end: the others get the riders off.
		if (auto ended = rides.Leave(a_peer.playerId); !ended.empty()) {
			sendRides(nullptr, &a_key, std::move(ended), false);
		}
		// And whatever furniture they and their NPCs were in: the others stand them up.
		if (auto ended = sits.Leave(a_peer.playerId); !ended.empty()) {
			sendSits(nullptr, &a_key, std::move(ended), false);
		}
		// What they held or threw is nobody's now (the others' games end a hold that stops coming).
		objects.Leave(a_peer.playerId);
		bodies.Leave(a_peer.playerId);
		chests.Left(a_peer.playerId);
		houseHeldLeft = houseHeld.Left(a_peer.playerId) || houseHeldLeft;
		partFollowers(a_key, a_peer, a_goodbye);
		sides.Left(a_peer.playerId);
		groupDown.Up(a_peer.playerId);
		partHorses(a_key, a_peer);
		rests.Left(a_peer.playerId, timeNow());  // their yes is not waited for any more, and their own ask ends
		updateLevel(a_peer.playerId);
	}

	// A joined player is gone: the others hear it.
	void World::left(const PeerKey& a_key, const Peer& a_peer, std::string_view a_why, bool a_goodbye)
	{
		log(std::format("server: player {} left ({})", a_peer.playerId, a_why));
		tellDuels(duels.Left(a_peer.playerId));  // before the others forget them: the notice has their name
		broadcast(Protocol::Encode(Protocol::PlayerLeft{ a_peer.playerId }), true, &a_key);
		for (auto& [key, peer] : peers) {
			peer.modLooksOut.Forget(a_peer.playerId);
		}
		room.Left(a_peer.playerId);
		if (room.Known()) {
			broadcast(Protocol::Encode(room.Room()), true, &a_key);
		}
		if (a_peer.playerId == hostId) {
			hostId = 0;  // the rules stay: the session goes on as it was played
			saidRequests = {};  // it comes back with no list
			requestsChanged = true;
			nextSaid = {};
		}
		if (!a_peer.apart) {
			leaveWorld(a_key, a_peer, a_goodbye);  // one apart holds nothing of it
		} else if (a_goodbye) {
			partFollowers(a_key, a_peer, true);  // but their followers, kept since they went apart
		}
	}

	void World::onApart(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A game goes apart for its player's own opening, or is back (common/ApartRules.h). Going, it takes what it held of
		// the world with it, as a player who leaves does; back, it is sent the world as a joiner is. Each word is
		// answered to its game with its turn (the answer to "back" comes before the world), the others hear a change.
		if (const auto word = Protocol::DecodeApart(a_data)) {
			const bool changed = word->on != a_peer.apart;
			const auto said = Protocol::Encode(Protocol::Apart{ a_peer.playerId, word->on, word->turn });
			if (word->on) {
				if (changed) {
					log(std::format("server: player {} plays their own opening: apart from the world until it is over", a_peer.playerId));
					tellDuels(duels.Left(a_peer.playerId));  // while the others still show them, and they still hear it
					a_peer.apart = true;
					a_peer.openingPlace.reset();
					broadcast(said, true, &a_key);
					for (auto& [key, peer] : peers) {
						peer.modLooksOut.Forget(a_peer.playerId);
					}
					leaveWorld(a_key, a_peer);
					// Said afresh as it comes back, as after a welcome.
					a_peer.looks.reset();
					a_peer.face.reset();
					a_peer.status.reset();
					a_peer.downed.reset();
					a_peer.blows.reset();
					a_peer.sneaks.reset();
					a_peer.sneakOwed = false;
					a_peer.hovers = false;
					a_peer.waypoint = {};
					a_peer.pingPassed = false;
					a_peer.modLooks = {};
					a_peer.modLooksIn = {};
					a_peer.modLooksOut.Clear();
					a_peer.rollLevel = 0;
					a_peer.looksOwed = a_peer.faceOwed = a_peer.statusOwed = a_peer.waypointOwed = false;
					a_peer.asksOwed = a_peer.pickupAsksOwed = a_peer.trapAsksOwed = a_peer.triggerAsksOwed = a_peer.questAsksOwed = a_peer.clockOwed = false;
					a_peer.lootAskOwed.reset();
					a_peer.altarAskOwed.reset();
					a_peer.housesOwed.reset();
					a_peer.housesHeard = false;
					a_peer.dropRecordOwed.reset();
					a_peer.dropsSavedOwed.reset();
					a_peer.questResetsOwed = a_peer.worldResetsOwed = 0;
				}
				send(a_key, said, true);
			} else {
				a_peer.apart = false;
				send(a_key, said, true);
				if (changed) {
					log(std::format("server: player {}'s opening is over: in the world with the others", a_peer.playerId));
					broadcast(said, true, &a_key);
					sendWorld(a_key, a_peer);
				}
			}
		}
	}
}
