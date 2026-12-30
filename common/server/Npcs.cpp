// The NPCs: who runs each, and what goes with one as another game comes to run it or it is gone; what its runner alone says of it; the ones a
// game made, what levelled ones were rolled as, dragons and followers (common/NpcBook.h, MadeBook.h, RollBook.h, MindBook.h, DragonBook.h,
// FollowerBook.h). What happens to them is NpcFights.cpp's.

#include "server/World.h"

#include "SessionLevel.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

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

	void World::onNpcClaims(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each claim as NpcBook rules: everyone hears who runs an NPC that changed hands (the claimant too: its
		// answer), and a refused claimant hears who runs it instead.
		if (const auto msg = Protocol::DecodeNpcClaims(a_data)) {
			const auto          now = timeNow();
			Protocol::NpcOwners changes;
			Protocol::NpcOwners refused;
			std::vector<Protocol::Ride> ridesEnded;  // of the spawns deleted, and their sits
			std::vector<Protocol::Sit>  sitsEnded;
			std::vector<Protocol::NpcKey> racesEnded;  // of those that were of another race
			Unsaid unsaid;
			for (auto claim : msg->claims) {
				// One that follows two players goes with its owner alone (FollowerBook): the other's game has it, no more. Nor
				// does a crime seen take a follower from their owner's game, one told to wait either.
				const auto follows = claim.key.IsSpawn() ? 0 : followers.Owner(claim.key.id);
				if ((claim.why == Protocol::ClaimWhy::kFollower || claim.why == Protocol::ClaimWhy::kCrime) && follows != 0 && follows != a_peer.playerId) {
					claim.why = Protocol::ClaimWhy::kHave;
				}
				// Who ran it: a death in that game a moment after it lost the NPC still counts (NpcFates::DEATH_GRACE).
				const auto was = npcs.Owner(claim.key);
				if (!claim.key.IsSpawn() && FormIds::IsRuntime(claim.key.id)) {
					continue;  // a number one game made as it ran, with no game named: in another it is somebody else
				}
				// One that is something else in its runner's game is that game's until it is itself again, whoever wants it.
				if (was != a_peer.playerId && claim.why != Protocol::ClaimWhy::kRelease && claim.why != Protocol::ClaimWhy::kGone &&
					(npcsChanged.contains(claim.key) || (claim.why == Protocol::ClaimWhy::kChange && !a_peer.changeBudget.Take(now)))) {
					refused.owners.push_back({ claim.key, was });
					continue;
				}
				// One of a scene's cast stays with the game that leads it, whoever fights it or has it follow them.
				if (const auto leader = scenes.HeldBy(claim.key, now); leader != 0 && leader != a_peer.playerId && claim.why != Protocol::ClaimWhy::kRelease &&
																	   claim.why != Protocol::ClaimWhy::kGone) {
					refused.owners.push_back({ claim.key, was });
					continue;
				}
				// A body a player's spell has up is their game's until it falls, loaded there or on its way through a door.
				if (ups.Has(claim.key) && claim.why != Protocol::ClaimWhy::kGone) {
					if (was != a_peer.playerId && claim.why != Protocol::ClaimWhy::kRelease) {
						refused.owners.push_back({ claim.key, was });
					}
					continue;
				}
				switch (npcs.Claim(a_peer.playerId, claim, now)) {
				case NpcBook::Outcome::kGranted:
					handOver(a_peer.playerId, claim.key, was, now, changes, unsaid);
					break;
				case NpcBook::Outcome::kReleased:
					changes.owners.push_back({ claim.key, 0 });
					npcGear.erase(claim.key);
					endChange(claim.key);
					fates.Released(claim.key);
					fates.HandedOver(claim.key, was, now);
					rides.Left(claim.key, now);
					sits.Left(claim.key, now);
					made.Erase(claim.key);  // its maker let go of it: said again if it loads there again
					break;
				case NpcBook::Outcome::kGone:
					// Its spawner's engine deleted it (protocol 45): run by nobody, and the copies go at once, a body too.
					changes.owners.push_back({ claim.key, 0 });
					if (changes.gone.size() < Protocol::MAX_NPC_CLAIMS) {
						changes.gone.push_back(claim.key);
					}
					endNpc(claim.key, ridesEnded, sitsEnded, racesEnded);
					break;
				case NpcBook::Outcome::kRefused:
					refused.owners.push_back({ claim.key, npcs.Owner(claim.key) });
					break;
				case NpcBook::Outcome::kKept:
				case NpcBook::Outcome::kIgnored:
					break;
				}
			}
			if (!changes.owners.empty()) {
				broadcast(Protocol::Encode(changes), true, nullptr);
			}
			sendRides(nullptr, nullptr, std::move(ridesEnded), false);
			sendSits(nullptr, nullptr, std::move(sitsEnded), false);
			sendRacesEnded(racesEnded);
			sendUnsaid(a_key, a_peer.playerId, unsaid);
			if (!refused.owners.empty()) {
				send(a_key, Protocol::Encode(refused), true);
			}
		}
	}

	void World::onNpcStates(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Only the states of NPCs the sender runs, the sender named as their runner.
		if (auto msg = Protocol::DecodeNpcStates(a_data)) {
			std::erase_if(msg->npcs, [&](const Protocol::NpcState& a_npc) { return !npcs.Runs(a_peer.playerId, a_npc.key); });
			if (!msg->npcs.empty()) {
				for (const auto& npc : msg->npcs) {
					if (npc.key.IsSpawn()) {
						made.Moved(npc.key, npc.state);  // where a made NPC stands now, for its merges and twins
					}
				}
				msg->runner = a_peer.playerId;
				if (std::ranges::none_of(msg->npcs, [&](const Protocol::NpcState& a_npc) { return ups.Has(a_npc.key); })) {
					broadcast(Protocol::Encode(*msg), false, &a_key);
				} else {
					// Of a raised body only to the games that read of those: another would show it alive where it has no body.
					auto less = *msg;
					std::erase_if(less.npcs, [&](const Protocol::NpcState& a_npc) { return ups.Has(a_npc.key); });
					const auto whole = Protocol::Encode(*msg);
					const auto rest = Protocol::Encode(less);
					for (const auto& [key, peer] : peers) {
						if (peer.joined && !peer.apart && key != a_key && (peer.readsUps || !less.npcs.empty())) {
							send(key, peer.readsUps ? whole : rest, false);
						}
					}
				}
			}
			mergeMade(timeNow());
		}
	}

	void World::onNpcMades(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each made NPC as MadeBook rules (only the maker's own spawns): shared ones are granted to their maker at once
		// (everyone hears who runs it before the maker hears its answer) and passed on to the others, the maker named; a
		// twin's maker hears which NPC its own shows; each one is answered.
		if (const auto msg = Protocol::DecodeNpcMades(a_data)) {
			const auto               now = timeNow();
			Protocol::NpcMades       shared{ .sender = a_peer.playerId };
			Protocol::NpcMadeAnswers answers;
			Protocol::NpcOwners      granted;
			std::vector<Protocol::Ride> ridesEnded;  // of the ones gone, and their sits
			std::vector<Protocol::Sit>  sitsEnded;
			std::vector<Protocol::NpcKey> racesEnded;  // of those that were of another race
			for (const auto& said : msg->mades) {
				if (said.source.Gone()) {
					// gone from its maker's world: the others' copies go with it (passed on), nothing to answer
					if (made.Gone(a_peer.playerId, said)) {
						shared.mades.push_back(said);
					}
					if (said.key.IsSpawn() && said.key.spawner == a_peer.playerId) {
						endNpc(said.key, ridesEnded, sitsEnded, racesEnded);
					}
					continue;
				}
				const auto answer = made.Report(a_peer.playerId, said);
				if (answer.verdict == Protocol::MadeVerdict::kShared) {
					loot.Born(said.key);  // the claim below is no news while its maker still runs the one before
					if (npcs.Claim(a_peer.playerId, Protocol::NpcClaim{ said.key, Protocol::ClaimWhy::kHave }, now) == NpcBook::Outcome::kGranted) {
						granted.owners.push_back({ said.key, a_peer.playerId });
						rides.Granted(said.key, now);
						sits.Granted(said.key, now);
					}
					shared.mades.push_back(said);
				} else if (answer.verdict == Protocol::MadeVerdict::kTwin) {
					log(std::format("server: player {}'s made NPC {:08X} is the twin of player {}'s {:08X}", a_peer.playerId, said.key.id, answer.twin.spawner, answer.twin.id));
				}
				answers.answers.push_back({ said.key, answer.verdict, answer.twin });
			}
			if (!granted.owners.empty()) {
				broadcast(Protocol::Encode(granted), true, nullptr);
			}
			if (!shared.mades.empty()) {
				broadcast(Protocol::Encode(shared), true, &a_key);
			}
			sendRides(nullptr, nullptr, std::move(ridesEnded), false);
			sendSits(nullptr, nullptr, std::move(sitsEnded), false);
			sendRacesEnded(racesEnded);
			if (!answers.answers.empty()) {
				send(a_key, Protocol::Encode(answers), true);
			}
		}
	}

	// Two of one quest's alias, shared by two games, that came to stand as twins (MadeBook::Merges): the later one's maker
	// lets it go (everyone hears it is nobody's: their copies of it go) and shows the earlier through it.
	void World::mergeMade(Clock::time_point a_now)
	{
		if (a_now < nextMerge || made.Size() < 2) {
			return;
		}
		nextMerge = a_now + MadeBook::MERGE_EVERY;
		for (const auto& merge : made.Merges()) {
			const auto maker = merge.later.spawner;
			// The maker hears it first (so it never claims it back as its own on hearing it is nobody's), then everyone.
			if (const auto to = peerOf(maker)) {
				send(*to, Protocol::Encode(Protocol::NpcMadeAnswers{ .answers = { { merge.later, Protocol::MadeVerdict::kTwin, merge.earlier } } }), true);
			}
			if (npcs.Claim(maker, Protocol::NpcClaim{ merge.later, Protocol::ClaimWhy::kRelease }, a_now) == NpcBook::Outcome::kReleased) {
				npcGear.erase(merge.later);
				npcRaces.erase(merge.later);
				npcHovers.erase(merge.later);
				fates.Released(merge.later);
				fates.HandedOver(merge.later, maker, a_now);
				rides.Left(merge.later, a_now);
				sits.Left(merge.later, a_now);
				broadcast(Protocol::Encode(Protocol::NpcOwners{ .owners = { { merge.later, 0 } } }), true, nullptr);
			}
			log(std::format("server: player {}'s made NPC {:08X} stands as the twin of player {}'s {:08X}: it shows that one now", maker, merge.later.id, merge.earlier.spawner,
				merge.earlier.id));
		}
	}

	void World::sendMade(const PeerKey& a_key)
	{
		if (auto all = made.All(); !all.empty()) {
			for (std::size_t first = 0; first < all.size(); first += Protocol::MAX_NPC_MADES) {
				Protocol::NpcMades msg{ .full = first == 0 };
				const auto         end = (std::min)(all.size(), first + Protocol::MAX_NPC_MADES);
				msg.mades.assign(all.begin() + static_cast<std::ptrdiff_t>(first), all.begin() + static_cast<std::ptrdiff_t>(end));
				send(a_key, Protocol::Encode(msg), true);
			}
		}
	}

	// A spawn's end: its spawner's game deleted it, or its maker says it is gone from its world. Everything kept under its
	// key goes, in every book, for the key may be the spawner's next spawn's: the engine gives its run-time form ids out
	// again. A book kept by NPC keys is cleared here. The ends of its ride, its sit and its other race are the caller's to
	// send, after its word of who runs what: the games keep a race by key too, and the next one under the key says none.
	// (Let go of, it only unloaded there: what is kept of it stays.)
	// Everything but its loot and what made it: a levelled NPC in its next life is another too (nextLives).
	void World::endLife(const Protocol::NpcKey& a_key, std::vector<Protocol::Ride>& a_ridesEnded, std::vector<Protocol::Sit>& a_sitsEnded, std::vector<Protocol::NpcKey>& a_racesEnded)
	{
		npcGear.erase(a_key);
		if (npcRaces.erase(a_key) != 0) {
			a_racesEnded.push_back(a_key);
		}
		npcHovers.erase(a_key);
		guards.Gone(a_key);
		fates.Gone(a_key);
		ups.Gone(a_key);
		minds.Gone(a_key);
		dragons.Gone(a_key);
		bodies.Forget(a_key);
		endChange(a_key);  // something else in its place: not so of the next one
		std::ranges::move(rides.Gone(a_key), std::back_inserter(a_ridesEnded));
		std::ranges::move(sits.Gone(a_key), std::back_inserter(a_sitsEnded));
	}

	void World::endNpc(const Protocol::NpcKey& a_key, std::vector<Protocol::Ride>& a_ridesEnded, std::vector<Protocol::Sit>& a_sitsEnded, std::vector<Protocol::NpcKey>& a_racesEnded)
	{
		endLife(a_key, a_ridesEnded, a_sitsEnded, a_racesEnded);
		made.Erase(a_key);
		loot.Ended(a_key);
	}

	void World::onNpcActions(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (auto msg = Protocol::DecodeNpcActions(a_data)) {
			std::erase_if(msg->actions, [&](const Protocol::NpcAction& a_action) { return !npcs.Runs(a_peer.playerId, a_action.key); });
			if (!msg->actions.empty()) {
				msg->runner = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
		}
	}

	void World::onNpcGear(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Kept for whoever joins later while it has this runner.
		if (auto msg = Protocol::DecodeNpcGear(a_data); msg && npcs.Runs(a_peer.playerId, msg->key)) {
			msg->runner = a_peer.playerId;
			npcGear[msg->key] = *msg;
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}

	void World::onNpcChanged(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// From its runner, of an NPC every game has (a spawn that goes is its runner's to say gone), to the others.
		if (auto msg = Protocol::DecodeNpcChanged(a_data); msg && !msg->key.IsSpawn() && npcs.Runs(a_peer.playerId, msg->key)) {
			if (msg->changed ? npcsChanged.size() >= Protocol::MAX_CHANGED || !npcsChanged.insert(msg->key).second : npcsChanged.erase(msg->key) == 0) {
				return;
			}
			msg->runner = a_peer.playerId;
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}

	void World::onNpcRace(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, from the game that runs the NPC. The last word is the session's; the same again goes nowhere.
		// One that does not run it is answered with the word there is: it has taken its own for the session's.
		if (auto msg = Protocol::DecodeNpcRace(a_data); msg && a_peer.beastBudget.Take(timeNow())) {
			const auto known = npcRaces.find(msg->key);
			if (!npcs.Runs(a_peer.playerId, msg->key)) {
				// No player named: the word may be their own from before, which they would take for an echo.
				send(a_key, Protocol::Encode(Protocol::NpcRace{ .key = msg->key, .race = known != npcRaces.end() ? known->second.race : 0 }), true);
				return;
			}
			if ((known != npcRaces.end() ? known->second.race : 0) == msg->race || (known == npcRaces.end() && npcRaces.size() >= MAX_NPC_FORMS)) {
				return;
			}
			if (msg->race == 0) {
				npcRaces.erase(known);
			} else {
				npcRaces[msg->key] = { msg->race, a_peer.playerId };
			}
			msg->player = a_peer.playerId;
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}

	void World::sendRacesEnded(const std::vector<Protocol::NpcKey>& a_npcs)
	{
		for (const auto& npc : a_npcs) {
			broadcast(Protocol::Encode(Protocol::NpcRace{ .key = npc, .race = 0 }), true, nullptr);
		}
	}

	void World::onHover(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others: the sender's own player, or an NPC its game runs.
		if (auto msg = Protocol::DecodeHover(a_data); msg && a_peer.beastBudget.Take(timeNow())) {
			if (msg->key.id == 0) {
				msg->player = a_peer.playerId;
				a_peer.hovers = msg->hovers;
			} else if (!npcs.Runs(a_peer.playerId, msg->key)) {
				return;
			} else if (!msg->hovers) {
				npcHovers.erase(msg->key);
			} else if (npcHovers.size() < MAX_NPC_FORMS) {
				npcHovers.insert(msg->key);
			}
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}

	void World::onLooks(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the sender named: on its own player, or on any NPC somebody runs (its player's spell took hold on
		// its copy there). It only shows, so it goes unreliably.
		if (auto msg = Protocol::DecodeLooks(a_data)) {
			const auto now = timeNow();
			std::erase_if(msg->looks, [&](const Protocol::Look& a_look) {
				const bool holds = a_look.player != 0 ? a_look.player == a_peer.playerId : npcs.Owner(a_look.key) != 0;
				return !holds || !a_peer.lookBudget.Take(now);
			});
			if (!msg->looks.empty()) {
				msg->sender = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), false, &a_key);
			}
		}
	}

	void World::onMyLevel(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto msg = Protocol::DecodeMyLevel(a_data)) {
			if (a_peer.rollLevel == 0) {
				log(std::format("server: player {} is level {} and {}", a_peer.playerId, msg->level,
					msg->ourWay ? "rolls the session's way" : "can't roll the session's way: its game takes the others' rolls"));
			}
			if (a_peer.rollLevel != msg->level) {
				a_peer.rollLevel = msg->level;
				updateLevel();
			}
		}
	}

	// The session's enemy level after who is here now (but a_except, on their way out) and what they said, to everyone when
	// it changed. It counts for rolls from here on: what the books hold stays.
	void World::updateLevel(std::uint32_t a_except)
	{
		std::vector<SessionLevel::Player> here;
		for (const auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart && peer.playerId != a_except) {
				here.push_back({ peer.rollLevel, peer.playerId == hostId });
			}
		}
		const auto next = SessionLevel::Next(options.npcLevel, sessionLevel, here, options.hostIdentity != 0);
		if (next == sessionLevel) {
			return;
		}
		sessionLevel = next;
		log(std::format("server: levelled NPCs are rolled at level {} from now on ({} of {} player(s))", sessionLevel, SessionLevel::Name(options.npcLevel), here.size()));
		broadcast(Protocol::Encode(Protocol::SessionLevelIs{ sessionLevel, options.npcLevel }), true, nullptr);
	}

	void World::onZoneLevels(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Zones first met in a game, or locked in the host's save: each new one goes to everyone, and a game that says
		// another level than the one that stands hears that one.
		if (const auto msg = Protocol::DecodeZoneLevels(a_data)) {
			const bool host = hostId != 0 && a_peer.playerId == hostId;
			if (options.npcLevel == Protocol::NpcLevelRule::kOwn || (msg->saved && !host)) {
				return;  // nobody's level counts, or a friend's save, which is not the session's world
			}
			if (!a_peer.rollBudget.Take(timeNow())) {
				if (a_peer.rollsDropped++ == 0) {
					log(std::format("server: player {} says rolls past their budget; those are dropped", a_peer.playerId));
				}
				return;
			}
			std::vector<Protocol::ZoneLevel> fresh;
			std::vector<Protocol::ZoneLevel> answers;
			for (const auto& zone : msg->zones) {
				switch (zoneLevels.Take(zone, msg->saved)) {
				case RollBook::Taken::kReplaced:
					answers.push_back(zone);  // its sender may have heard the one it replaces
					[[fallthrough]];
				case RollBook::Taken::kNew:
					fresh.push_back(zone);
					break;
				case RollBook::Taken::kStands:
					answers.push_back({ zone.zone, zoneLevels.Of(zone.zone) });
					break;
				case RollBook::Taken::kSame:
				case RollBook::Taken::kRefused:
					break;
				}
			}
			for (const auto& packet : Protocol::ZoneBatches(fresh, false)) {
				broadcast(packet, true, &a_key);
			}
			for (const auto& packet : Protocol::ZoneBatches(answers, false)) {
				send(a_key, packet, true);
			}
		}
	}

	void World::onRolls(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// What levelled NPCs were rolled as in a game: each that stands goes to the others, and a game that says another
		// than the one that stands hears that one (common/RollBook.h).
		if (const auto msg = Protocol::DecodeRolls(a_data)) {
			const auto now = timeNow();
			if (options.npcLevel == Protocol::NpcLevelRule::kOwn) {
				return;
			}
			if (!a_peer.rollBudget.Take(now)) {
				if (a_peer.rollsDropped++ == 0) {
					log(std::format("server: player {} says rolls past their budget; those are dropped", a_peer.playerId));
				}
				return;
			}
			std::vector<Protocol::Roll> fresh;
			std::vector<Protocol::Roll> answers;
			std::size_t                 others = 0;  // of the answers, those that tell it of another
			Protocol::NpcDeaths         stand{ .full = true };
			const auto                  day = sessionDays.Of(a_peer.playerId, msg->day);
			for (const auto& roll : msg->rolls) {
				// A next life ends a death only once it is as old as the engine's wait (DeathAge.h). A younger one stands: nobody hears
				// of that life, and the game that rolled it hears which one the session has, and that it is dead.
				if (const auto* was = rolls.Of(roll.ref); was && (was->flags & Protocol::kRollDead) != 0 && roll.life == was->life + 1 &&
					!fates.MayEnd({ roll.ref, 0 }, roll.life, day, roll.wait)) {
					answers.push_back(*was);
					if (const auto death = fates.DeathOf({ roll.ref, 0 }, day)) {
						stand.deaths.push_back(*death);
					}
					continue;
				}
				switch (rolls.Take(roll, hostId != 0 && a_peer.playerId == hostId, now)) {
				case RollBook::Taken::kReplaced:
					answers.push_back(*rolls.Of(roll.ref));  // its sender may have heard the one it replaces, and holds that
					[[fallthrough]];
				case RollBook::Taken::kNew:
					fresh.push_back(*rolls.Of(roll.ref));
					break;
				case RollBook::Taken::kStands:
					++others;
					answers.push_back(*rolls.Of(roll.ref));
					break;
				case RollBook::Taken::kSame:
					break;
				case RollBook::Taken::kRefused:
					if (rolls.Size() >= RollBook::MAX_ROLLS && !rollsFullSaid) {
						rollsFullSaid = true;
						log("server: the book of levelled NPCs is full; the rest are each game's own (said once)");
					}
					break;
				}
			}
			for (const auto& packet : Protocol::RollBatches(fresh, MT::kSessionRolls)) {
				broadcast(packet, true, &a_key);
			}
			nextLives(a_peer.playerId, fresh, now);
			if (others != 0) {
				log(std::format("server: {} levelled NPC(s) of player {} rolled otherwise than the session has them: told", others, a_peer.playerId));
			}
			for (const auto& packet : Protocol::RollBatches(answers, MT::kSessionRolls)) {
				send(a_key, packet, true);
			}
			if (!stand.deaths.empty()) {
				log(std::format("server: {} levelled NPC(s) came back with their cell in player {}'s game, and died too lately in the session: they stay dead", stand.deaths.size(), a_peer.playerId));
				send(a_key, Protocol::Encode(stand), true);
			}
		}
	}

	// Levelled NPCs whose cell brought them back in a_player's game, after their rolls went out: those the session had dead of
	// a life before live again, and nothing kept of the dead one is the new one's. A game that still ran the old body runs it no
	// more (it would hold the living one still), so the next claim takes it. The moves of loot stay in the log: each says its life.
	void World::nextLives(std::uint32_t a_player, const std::vector<Protocol::Roll>& a_rolls, Clock::time_point a_now)
	{
		std::vector<Protocol::Ride>   ridesEnded;
		std::vector<Protocol::Sit>    sitsEnded;
		std::vector<Protocol::NpcKey> racesEnded;
		Protocol::NpcOwners           free;
		std::size_t                   back = 0;
		for (const auto& roll : a_rolls) {
			const Protocol::NpcKey key{ roll.ref, 0 };
			if (!fates.NextLife(key, roll.life)) {
				continue;
			}
			++back;
			// A body of the last life that a spell has up is one in its caster's world alone from now: everywhere else it is down.
			if (const auto caster = ups.Whose(key); caster != 0) {
				const auto to = peerOf(caster);
				sendDowns({ key }, caster, Protocol::UpEnd::kLeft, to ? &*to : nullptr);
				if (to && caster != a_player) {
					send(*to, Protocol::Encode(Protocol::NpcUp{ .player = a_player, .key = key, .what = Protocol::UpWhat::kLives }), true);
				}
			}
			endLife(key, ridesEnded, sitsEnded, racesEnded);
			const auto owner = npcs.Owner(key);
			if (owner != 0 && owner != a_player && npcs.Claim(owner, { key, Protocol::ClaimWhy::kRelease }, a_now) == NpcBook::Outcome::kReleased) {
				free.owners.push_back({ key, 0 });
			}
		}
		if (back == 0) {
			return;
		}
		log(std::format("server: {} levelled NPC(s) the session had dead came back with their cell in player {}'s game: they live", back, a_player));
		if (!free.owners.empty()) {
			broadcast(Protocol::Encode(free), true, nullptr);
		}
		sendRides(nullptr, nullptr, std::move(ridesEnded), false);
		sendSits(nullptr, nullptr, std::move(sitsEnded), false);
		sendRacesEnded(racesEnded);
	}

	// The life a levelled NPC is in (0: any other).
	std::uint32_t World::lifeOf(const Protocol::NpcKey& a_npc)
	{
		const auto* roll = a_npc.IsSpawn() ? nullptr : rolls.Of(a_npc.id);
		return roll ? roll->life : 0u;
	}

	void World::onNpcMinds(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each NPC's, from its runner or the game that ran it until a moment ago (MindBook::Book::Said), to the others, the
		// sender named; kept for the next runner and for joiners.
		if (auto msg = Protocol::DecodeNpcMinds(a_data)) {
			const auto                     now = timeNow();
			std::vector<Protocol::NpcMind> said;
			std::vector<Protocol::NpcMind> last;
			bool                           dropped = false;
			for (auto& npc : msg->npcs) {
				const auto runner = npcs.Owner(npc.key);
				const bool lately = fates.RanLately(npc.key, a_peer.playerId, now);
				if (fates.IsDead(npc.key) || (runner != a_peer.playerId && !lately)) {
					continue;
				}
				if (!a_peer.mindBudget.Take(now)) {
					dropped = true;
					continue;
				}
				minds.CheckCasters(a_peer.playerId, npc);
				npc.leftOut = false;  // the reader's own to say (FormTranslate)
				const auto taken = minds.Said(a_peer.playerId, runner, lately, npc, now);
				if (taken != MindBook::Taken::kRefused) {
					(taken == MindBook::Taken::kSaid ? said : last).push_back(std::move(npc));
				}
			}
			if (dropped && !a_peer.toldMindsDropped) {
				a_peer.toldMindsDropped = true;
				log(std::format("server: player {} says what is on NPCs' minds faster than it is passed on: the rest is dropped (said once)", a_peer.playerId));
			}
			for (const bool isLast : { false, true }) {
				for (const auto& packet : Protocol::MindMessages(isLast ? last : said, a_peer.playerId, isLast)) {
					broadcast(packet, true, &a_key);
				}
			}
		}
	}

	void World::onDragonAttacks(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// By the server's book: one that stands goes to the others, the player named; the game of one that began where
		// another player's is on is told to end it.
		if (const auto msg = Protocol::DecodeDragonAttacks(a_data); msg && a_peer.dragonBudget.Take(timeNow())) {
			Protocol::DragonAttacks passed;
			for (auto attack : msg->attacks) {
				attack.player = a_peer.playerId;
				std::uint32_t by = 0;
				if (attack.over) {
					dragons.Ended(a_peer.playerId, attack);  // forgotten already when its dragon died: said all the same
					passed.attacks.push_back(attack);
					continue;
				}
				switch (dragons.Began(a_peer.playerId, attack, by)) {
				case DragonBook::Verdict::kStands:
					passed.attacks.push_back(attack);
					break;
				case DragonBook::Verdict::kStandDown:
					log(std::format("server: player {}'s dragon attack began where player {}'s is on: it is told to end its own", a_peer.playerId, by));
					send(a_key, Protocol::Encode(Protocol::DragonStandDown{ .by = by, .quest = attack.quest, .key = attack.key }), true);
					break;
				case DragonBook::Verdict::kRefused:
				case DragonBook::Verdict::kKnown:
					break;
				}
			}
			if (!passed.attacks.empty()) {
				broadcast(Protocol::Encode(passed), true, &a_key);
			}
		}
	}

	void World::onDragonWait(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (auto msg = Protocol::DecodeDragonWait(a_data); msg && a_peer.dragonBudget.Take(timeNow())) {
			msg->player = a_peer.playerId;
			dragonWait.Said(*msg);
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}

	void World::onDragonsUp(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each from its runner alone, by the server's own book; that its mound raises one, from any game it does so in.
		if (auto msg = Protocol::DecodeDragonsUp(a_data); msg && a_peer.dragonBudget.Take(timeNow())) {
			msg->runner = a_peer.playerId;
			std::erase_if(msg->dragons, [&](auto& a_up) {
				const bool theirs = npcs.Owner(a_up.key) == a_peer.playerId;
				const bool raised = std::exchange(a_up.raised, a_up.raised && !theirs);
				return (!theirs && !raised) || fates.IsDead(a_up.key);
			});
			if (!msg->dragons.empty()) {
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
		}
	}

	void World::onAllies(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the player named: those its game runs, all of them each time, none too (none follows it now).
		if (auto msg = Protocol::DecodeAllies(a_data); msg && a_peer.allyBudget.Take(timeNow())) {
			std::erase_if(msg->npcs, [&](const Protocol::NpcKey& a_npc) { return !npcs.Runs(a_peer.playerId, a_npc); });
			msg->player = a_peer.playerId;
			broadcast(Protocol::Encode(*msg), true, &a_key);
		}
	}

	void World::onFollowers(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each game says all of its player's; everyone hears whose each is when that changed (the sayer too: its answer).
		if (const auto msg = Protocol::DecodeFollowers(a_data); msg && a_peer.followerBudget.Take(timeNow()) && followers.Say(a_peer.playerId, msg->ids)) {
			broadcast(Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true, nullptr);
		}
	}

	// A player's followers as that player leaves: without a goodbye they are kept for them a while yet, if they come back.
	void World::partFollowers(const PeerKey& a_key, const Peer& a_peer, bool a_goodbye)
	{
		if (followers.Left(a_peer.playerId, timeNow(), a_goodbye)) {
			broadcast(Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true, &a_key);
		}
	}
}
