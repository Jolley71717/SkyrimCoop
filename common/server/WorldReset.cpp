// The session's world as a whole (common/server/World.h): nothing kept of any, all of it told to one game, and parts of it told anew after a
// message that failed.

#include "server/World.h"

#include "SessionLevel.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <utility>

namespace SessionServer
{
	// Nothing kept of any world: a session's first player came in, or everyone starts a new game together.
	void World::newWorld()
	{
		refs.Clear();
		refsFullSaid = false;
		quests.Clear();        // the quests
		questsFullSaid = false;
		questRuns.Clear();     // their runs
		questRunsFullSaid = false;
		gifts.Clear();         // what their objects gave
		giftsFullSaid = false;
		prints.Clear();        // what they look like
		printsFullSaid = false;
		coopRules.clear();     // and how they are judged
		sides.Clear();         // and which side it was on
		sessionClock.reset();  // its clock was another world's
		sessionDays.Clear();
		dragonWait = {};       // as was its wait for a dragon
		minds.Clear();         // and what was on its NPCs' minds
		dragons = {};          // and its dragon attacks
		loot.Restart((std::uint64_t{ random() } << 32) | random());  // its loot, under a new log id
		lootFullSaid = false;
		houses.Clear();        // and who owned a house in it
		houseHeld.Clear();
		chests.Clear();
		housesLeft.clear();
		drops.Clear();         // what lay about in it (its numbers go on), under a new book's id
		dropBook = (std::uint64_t{ random() } << 32) | random() | 1;
		broadcast(Protocol::Encode(Protocol::DropBook{ dropBook }), true, nullptr);
		npcRaces.clear();      // what its NPCs had become
		npcHovers.clear();
		npcsChanged.clear();   // nor which of them were something else
		scenes.Clear();        // nor who led its scenes
		guards.Clear();        // nor whom its scripts let be hurt
		for (const auto& up : ups.All()) {
			sendDowns({ up.key }, up.player, Protocol::UpEnd::kLeft, nullptr);
		}
		ups.Clear();           // nor whom a spell had up in it
		fates.Clear();         // the deaths and wounds of the last one are not this one's
		rides.Clear();         // nor its rides
		sits.Clear();          // nor who sat where
		objects.Clear();       // nor where its loose objects lay
		bodies.Clear();        // nor how its dead lie
		talks.Clear();         // nor who talked with whom
		pickups.Clear();       // nor what was taken from its world
		pickupsFullSaid = false;
		traps.Clear();         // nor what became of its traps
		altars.Clear();        // nor what lay on its altars
		altarsFullSaid = false;
		trapsFullSaid = false;
		triggers.Clear();      // nor the areas walked into
		triggersFullSaid = false;
		marks.Clear();         // nor what uses switched and moved in it
		marksFullSaid = false;
		puzzles.Clear();       // nor how its puzzles stood
		puzzlesFullSaid = false;
		hostWorld.reset();     // nor which world the host was in
		otherWorld = false;
		if (!followers.All().empty()) {
			broadcast(Protocol::Encode(Protocol::FollowerOwners{}), true, nullptr);  // the games still in it would keep the old word
		}
		followers = {};        // nor whose its followers were
		if (!horses.Entries().empty()) {
			broadcast(Protocol::Encode(Protocol::HorseOwners{}), true, nullptr);
		}
		horses = {};           // ... and its horses
		rests.NewWorld(timeNow());  // nor who would sleep in it: an ask ends for all, and who is in the new one may ask at once
		for (const auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart) {
				rests.Joined(peer.playerId, timeNow());
			}
		}
		mapBook = {};          // nor the places found in it
		sessionLevel = 0;      // nor its enemies: their level, and what they were rolled as
		rolls.Clear();
		zoneLevels.Clear();
		rollsFullSaid = false;
	}

	// The session's world, all of it, to one game: a joiner's after its welcome, or one that was apart and is back.
	void World::sendWorld(const PeerKey& a_key, Peer& a_peer)
	{
		send(a_key, Protocol::Encode(Protocol::PingWord{ .word = Protocol::PingWord::kPassedOn }), true);  // so its game says what its pings mean
		a_peer.housesSaid.clear();
		tellRights(a_key, a_peer);  // before anything of a chest
		send(a_key, Protocol::Encode(Protocol::DropBook{ dropBook }), true);  // its game's record of drops is of this book
		for (const auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart && key != a_key) {
				if (peer.looks) {
					send(a_key, Protocol::Encode(Protocol::RemoteLooks{ peer.playerId, *peer.looks }), true);
				}
				if (peer.blows) {
					send(a_key, Protocol::Encode(*peer.blows), true);
				}
				if (peer.sneaks) {
					send(a_key, Protocol::Encode(*peer.sneaks), true);
				}
				if (peer.face) {
					send(a_key, Protocol::Encode(Protocol::RemoteFace{ peer.playerId, *peer.face }), true);
				}
				if (peer.status) {
					send(a_key, Protocol::Encode(Protocol::RemoteStatus{ peer.playerId, *peer.status }), true);
				}
				if (peer.hovers) {
					send(a_key, Protocol::Encode(Protocol::Hover{ .player = peer.playerId, .hovers = true }), true);
				}
				if (peer.waypoint.worldspace != 0) {
					send(a_key, Protocol::Encode(peer.waypoint), true);
				}
				for (std::size_t kind = 0; kind < peer.modLooks.size(); ++kind) {
					a_peer.modLooksOut.Put(peer.playerId, static_cast<Protocol::ModLookKind>(kind), peer.modLooks[kind]);
				}
			}
		}
		// The session's enemies, after the players and before anything that could bring one into the joiner's world: the level
		// (always: its game rolls its own until it hears one), the zones' and what each NPC was rolled as.
		send(a_key, Protocol::Encode(Protocol::SessionLevelIs{ sessionLevel, options.npcLevel }), true);
		for (const auto& packet : Protocol::ZoneBatches(zoneLevels.All(), false)) {
			send(a_key, packet, true);
		}
		for (const auto& packet : Protocol::RollBatches(rolls.All(), MT::kSessionRolls)) {
			send(a_key, packet, true);
		}
		// The session's doors, after the players: what was opened, closed, locked and picked before they came.
		sendRefs(a_key);
		for (const auto& packet : Protocol::PlanBatches(prints.All())) {
			send(a_key, packet, true);  // ... and what its mods' quests look like: ahead of what was done in them
		}
		if (!coopRules.empty()) {
			for (const auto& packet : Protocol::RuleBatches(coopRules)) {
				send(a_key, packet, true);  // ... and how the host's rules files have them judged
			}
		}
		if (!sides.Marks().empty()) {
			for (const auto& packet : Protocol::SideRowBatches(sides.Marks())) {
				send(a_key, packet, true);  // ... and which of them have two sides: its game says its own before it makes anything of them
			}
		}
		sendQuests(a_key);  // ... and its quests: the stages done, the objectives, the ends
		sendPickups(a_key, a_peer.playerId);  // ... and what the others took from the world (theirs is in their world)
		sendTraps(a_key, a_peer.playerId);    // ... and the traps the others set off or disarmed
		sendTriggers(a_key);                  // ... and the trigger areas the group walked into
		// ... and its clock, while the game that said it still owns it (a report is at most a few seconds old)
		if (sessionClock && sessionClock->playerId != a_peer.playerId && sessionClock->playerId == clockOwner()) {
			send(a_key, Protocol::Encode(*sessionClock, MT::kRemoteClock), true);
		}
		// What made each NPC the games made as they ran (a full list first, in the order heard, so the joiner's own made
		// NPCs are told apart from them), then who runs each NPC (a full list; a game forgets what it knew at each
		// welcome), and their gear. Nothing when there are none: there is nothing to forget.
		sendMade(a_key);
		if (auto all = followers.All(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::FollowerOwners{ std::move(all) }), true);
		}
		if (auto all = horses.Entries(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::HorseOwners{ std::move(all) }), true);
		}
		if (auto all = npcs.All(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::NpcOwners{ .full = true, .owners = std::move(all) }), true);
		}
		for (const auto& [npc, gear] : npcGear) {
			send(a_key, Protocol::Encode(gear), true);
		}
		for (const auto& [npc, form] : npcRaces) {
			send(a_key, Protocol::Encode(Protocol::NpcRace{ .key = npc, .race = form.race }), true);
		}
		for (const auto& npc : npcHovers) {
			if (npcs.Owner(npc) != 0) {
				send(a_key, Protocol::Encode(Protocol::Hover{ .key = npc, .hovers = true }), true);
			}
		}
		for (const auto& npc : npcsChanged) {
			send(a_key, Protocol::Encode(Protocol::NpcChanged{ .key = npc, .changed = true }), true);
		}
		for (const auto& word : guards.All()) {
			send(a_key, Protocol::Encode(word), true);
		}
		// The health of the NPCs run now and those the session has dead (NpcFates.h): a joiner's copies show them so (one
		// its save has dead is raised), and its game kills the dead ones it has alive. Nothing when there are none.
		if (auto said = fates.Healths(); !said.empty()) {
			send(a_key, Protocol::Encode(Protocol::NpcHealths{ .npcs = std::move(said) }), true);
		}
		sendDead(a_key, a_peer);
		// What is on the NPCs' minds, with what is left of each (after the owners: who runs an NPC goes on with it).
		for (const auto& packet : Protocol::MindMessages(minds.All(timeNow()))) {
			send(a_key, packet, true);
		}
		for (std::size_t at = 0; at < dragons.All().size(); at += Protocol::MAX_DRAGON_ATTACKS) {
			const auto begin = dragons.All().begin() + static_cast<std::ptrdiff_t>(at);
			const auto count = (std::min)(dragons.All().size() - at, Protocol::MAX_DRAGON_ATTACKS);
			send(a_key, Protocol::Encode(Protocol::DragonAttacks{ .attacks = { begin, begin + static_cast<std::ptrdiff_t>(count) } }), true);
		}
		// And the wait for the next: a host's game says it for each who joins, a dedicated server has none.
		if (const auto left = dragonWait.Left(); left && hostId == 0) {
			send(a_key, Protocol::Encode(*left), true);
		}
		// Who rides what (after the owners: an NPC rider's ride is read against its runner).
		if (auto all = rides.All(); !all.empty()) {
			sendRides(&a_key, nullptr, std::move(all), true);
		}
		// Who is in what furniture (after the owners, as the rides).
		if (auto all = sits.All(); !all.empty()) {
			sendSits(&a_key, nullptr, std::move(all), true);
		}
		// Who is down now (a joiner's game kneels their stand-ins and may help them up).
		for (const auto& [key, other] : peers) {
			if (other.joined && key != a_key && other.downed) {
				send(a_key, Protocol::Encode(*other.downed), true);
			}
		}
		// The map markers the session found, as the session's (finder 0: no notice of who found each).
		for (auto& part : mapBook.All()) {
			send(a_key, Protocol::Encode(Protocol::MapMarkers{ 0, std::move(part) }), true);
		}
		// Where the session's loose objects came to rest (the session's word: sender 0).
		if (auto all = objects.All(); !all.empty()) {
			sendObjectRests(&a_key, nullptr, all, true);
		}
		// How its dead lie (after the deaths: a copy is laid once it is dead).
		if (auto all = deadBodies(); !all.empty()) {
			sendBodies(a_key, std::move(all), true);
		}
		rests.Joined(a_peer.playerId, timeNow());  // an ask that stands is theirs to answer too: said to them with the loop's next word
	}

	// What the books say of a_what, to one game, as one that joins hears it.
	void World::sayAgain(const PeerKey& a_key, const Peer& a_peer, Again a_what)
	{
		switch (a_what) {
		case Again::kMade:
			sendMade(a_key);
			break;
		case Again::kOwners:
			send(a_key, Protocol::Encode(Protocol::NpcOwners{ .full = true, .owners = npcs.All() }), true);
			break;
		case Again::kDead:
			sendDead(a_key, a_peer);
			break;
		case Again::kLevels:
			send(a_key, Protocol::Encode(Protocol::SessionLevelIs{ sessionLevel, options.npcLevel }), true);
			for (const auto& packet : Protocol::ZoneBatches(zoneLevels.All(), false)) {
				send(a_key, packet, true);
			}
			for (const auto& packet : Protocol::RollBatches(rolls.All(), MT::kSessionRolls)) {
				send(a_key, packet, true);
			}
			break;
		case Again::kRefs:
			sendRefs(a_key);
			break;
		case Again::kTriggers:
			sendTriggers(a_key);
			break;
		case Again::kPickups:
			sendPickups(a_key, a_peer.playerId);
			break;
		case Again::kTraps:
			sendTraps(a_key, a_peer.playerId);
			break;
		case Again::kRests:
			sendObjectRests(&a_key, nullptr, objects.All(), true);
			sendBodies(a_key, deadBodies(), true);
			break;
		case Again::kFollowers:
			send(a_key, Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true);
			break;
		case Again::kHorses:
			send(a_key, Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true);
			break;
		case Again::kMarks:
			for (auto& part : mapBook.All()) {
				send(a_key, Protocol::Encode(Protocol::MapMarkers{ 0, std::move(part) }), true);
			}
			break;
		case Again::kRoom:
			send(a_key, Protocol::Encode(room.Room()), true);
			break;
		case Again::kDowns:
			for (const auto& [key, other] : peers) {
				if (other.joined && !other.apart && key != a_key) {
					send(a_key, Protocol::Encode(other.downed.value_or(Protocol::Downed{ .player = other.playerId })), true);
				}
			}
			break;
		case Again::kCount:
			break;
		}
	}

	void World::oweAgain(std::initializer_list<Again> a_what)
	{
		for (auto& [key, peer] : peers) {
			for (const auto what : a_what) {
				peer.againOwed[static_cast<std::size_t>(what)] = peer.joined && !peer.apart;  // one apart hears it all as it comes back
			}
		}
	}
}
