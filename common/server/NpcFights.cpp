// What happens to the NPCs, and where they are then: hits, wounds, deaths, the dead a spell has up, and how bodies lie; and who rides what and
// sits where (common/NpcFates.h, NpcUps.h, BodyBook.h, RideBook.h, SitBook.h). Who runs an NPC, and so may say it, is Npcs.cpp's.

#include "server/World.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace SessionServer
{
	void World::onNpcHits(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each hit to its NPC's runner alone, by the server's own book (NpcFates.h), the hitter named; one that can go
		// nowhere (nobody runs it, the hitter does, the session has it dead, past the hitter's budget) is answered here.
		if (const auto msg = Protocol::DecodeNpcHits(a_data)) {
			const auto                                  now = timeNow();
			Protocol::NpcHitAnswers                     answers;
			std::map<std::uint32_t, Protocol::NpcHits> toRunners;
			for (const auto& hit : msg->hits) {
				auto route = fates.RouteHit(a_peer.playerId, npcs.Owner(hit.key), hit, ups.Has(hit.key));
				if (!route.refused && (npcsChanged.contains(hit.key) || !peerOf(route.runner))) {  // nobody is there to be hit
					route.refused = Protocol::HitVerdict::kNobody;
				}
				if (!route.refused && !a_peer.hitBudget.Take(now)) {
					route.refused = Protocol::HitVerdict::kBusy;
				}
				if (route.refused) {
					answers.answers.push_back({ hit.key, a_peer.playerId, hit.seq, *route.refused, 0.0f });
					continue;
				}
				auto& out = toRunners[route.runner];
				out.hitter = a_peer.playerId;
				out.hits.push_back(hit);
			}
			for (const auto& [runner, hits] : toRunners) {
				if (const auto to = peerOf(runner)) {
					send(*to, Protocol::Encode(hits), true);
				}
			}
			if (!answers.answers.empty()) {
				send(a_key, Protocol::Encode(answers), true);
			}
		}
	}

	void World::onNpcReactions(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each reaction to its NPC's runner alone, by the server's own book, the player named. One of an NPC nobody runs, the
		// sender runs (its copy was the NPC a moment ago: what it showed stands), or the session has dead goes nowhere.
		if (const auto msg = Protocol::DecodeNpcReactions(a_data)) {
			const auto                                       now = timeNow();
			std::map<std::uint32_t, Protocol::NpcReactions> toRunners;
			for (const auto& reaction : msg->reactions) {
				const auto runner = npcs.Owner(reaction.key);
				if (runner == 0 || runner == a_peer.playerId || (fates.IsDead(reaction.key) && !ups.Has(reaction.key)) || !peerOf(runner)) {
					continue;
				}
				if (!a_peer.reactionBudget.Take(now)) {
					if (!a_peer.toldReactionsDropped) {
						a_peer.toldReactionsDropped = true;
						log(std::format("server: player {} sends hit reactions faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
					}
					continue;
				}
				auto& out = toRunners[runner];
				out.player = a_peer.playerId;
				out.reactions.push_back(reaction);
			}
			for (const auto& [runner, reactions] : toRunners) {
				if (const auto to = peerOf(runner)) {
					send(*to, Protocol::Encode(reactions), true);
				}
			}
		}
	}

	void World::onNpcHitAnswers(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A runner's answers, each to its hitter alone. Only an NPC's runner answers for it, as only a runner's word
		// of its health and deaths is passed on (kNpcHealths, kNpcDeaths): the game that runs it now by the server's
		// own book, or the one that let go of it a moment ago (NpcFates::RanLately), which answers a hit sent to it
		// before the hand-over. Any other game's answer would set the copy's health in the hitter's game (a forged
		// kApplied undoes the hitter's hit, a kDead or refusal gives it back): dropped, said once a player.
		if (const auto msg = Protocol::DecodeNpcHitAnswers(a_data)) {
			const auto                                       now = timeNow();
			std::map<std::uint32_t, Protocol::NpcHitAnswers> toHitters;
			// A blow the last runner dealt after it lost the NPC, to the runner now as the hitter's hit (NpcFates::
			// RouteAnswer): by runner, then by hitter.
			std::map<std::uint32_t, std::map<std::uint32_t, Protocol::NpcHits>> passOn;
			std::size_t                                      refused = 0;
			std::size_t                                      passed = 0;
			for (const auto& answer : msg->answers) {
				const auto owner = npcs.Owner(answer.key);
				const auto route = fates.RouteAnswer(a_peer.playerId, owner, answer, now);
				if (route.refused) {
					++refused;
					continue;
				}
				fates.Dealt(a_peer.playerId, owner, answer);  // until its health with it: a takeover first passes it on
				if (route.toHitter) {
					toHitters[answer.hitter].answers.push_back(answer);
				}
				if (route.passOn && peerOf(owner)) {
					auto& hits = passOn[owner][answer.hitter];
					hits.hitter = answer.hitter;
					if (hits.hits.size() < Protocol::MAX_NPC_HITS) {
						hits.hits.push_back(*route.passOn);
						++passed;
					}
				}
			}
			for (const auto& [runner, byHitter] : passOn) {
				if (const auto to = peerOf(runner)) {
					for (const auto& [hitter, hits] : byHitter) {
						send(*to, Protocol::Encode(hits), true);
					}
				}
			}
			if (passed != 0) {
				log(std::format("server: {} blow(s) player {} dealt after it lost the NPC(s) passed on to their runner now", passed, a_peer.playerId));
			}
			if (refused != 0 && !a_peer.toldAnswersDropped) {
				a_peer.toldAnswersDropped = true;
				log(std::format("server: player {} answered {} hit(s) on NPCs it does not run: dropped (said once)", a_peer.playerId, refused));
			}
			for (const auto& [hitter, answers] : toHitters) {
				if (const auto to = peerOf(hitter)) {
					send(*to, Protocol::Encode(answers), true);
				}
			}
		}
	}

	void World::onPlayerHits(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the victim's game alone, the sender named: only hits by an NPC the sender's game runs (the server's own book) or by
		// the sender itself (a heal: the friend's game takes only what helps), on another player who is here. Each within the sender's budget (past it dropped, said once).
		if (auto msg = Protocol::DecodePlayerHits(a_data); msg && msg->victim != a_peer.playerId && peerOf(msg->victim)) {
			const auto now = timeNow();
			bool       dropped = false;
			std::erase_if(msg->hits, [&](const Protocol::PlayerHit& a_hit) {
				if (!Protocol::FromSender(a_hit) && !npcs.Runs(a_peer.playerId, a_hit.attacker)) {
					return true;
				}
				if (!a_peer.playerHitBudget.Take(now)) {
					dropped = true;
					return true;
				}
				return false;
			});
			if (dropped && !a_peer.toldPlayerHitsDropped) {
				a_peer.toldPlayerHitsDropped = true;
				log(std::format("server: player {} sends its hits and heals on players faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
			}
			if (!msg->hits.empty()) {
				msg->sender = a_peer.playerId;
				if (const auto to = peerOf(msg->victim)) {
					send(*to, Protocol::Encode(*msg), true);
				}
			}
		}
	}

	void World::onHealsRestored(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the healer's game alone, the sender named: another player who is here. No share over the most a heal has. Each
		// heal within the sender's budget (past it dropped, said once). Whether there was such a heal, the healer's game knows.
		if (auto msg = Protocol::DecodeHealsRestored(a_data); msg && msg->healer != a_peer.playerId && peerOf(msg->healer)) {
			const auto now = timeNow();
			const auto dropped = std::erase_if(msg->heals, [&](const Protocol::HealRestored&) { return !a_peer.healsRestoredBudget.Take(now); });
			if (dropped != 0 && !a_peer.toldHealsRestoredDropped) {
				a_peer.toldHealsRestoredDropped = true;
				log(std::format("server: player {} says what heals restored faster than it is passed on: the rest is dropped (said once)", a_peer.playerId));
			}
			for (auto& heal : msg->heals) {
				heal.share = (std::min)(heal.share, Protocol::MAX_HEAL_SHARE);
			}
			if (!msg->heals.empty()) {
				msg->sender = a_peer.playerId;
				if (const auto to = peerOf(msg->healer)) {
					send(*to, Protocol::Encode(*msg), true);
				}
			}
		}
	}

	void World::onShots(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the sender named: a player's own shots and those of the NPCs its game runs, each within the
		// sender's budget (past it dropped, said once).
		if (auto msg = Protocol::DecodeShots(a_data)) {
			const auto now = timeNow();
			std::erase_if(msg->shots, [&](const Protocol::Shot& a_shot) {
				return a_shot.player != 0 ? a_shot.player != a_peer.playerId : !npcs.Runs(a_peer.playerId, a_shot.npc);
			});
			const auto believed = msg->shots.size();
			std::erase_if(msg->shots, [&](const Protocol::Shot&) { return !a_peer.shotBudget.Take(now); });
			if (msg->shots.size() < believed && !a_peer.toldShotsDropped) {
				a_peer.toldShotsDropped = true;
				log(std::format("server: player {} sends shots faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
			}
			if (!msg->shots.empty()) {
				msg->sender = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
		}
	}

	void World::onNpcEffects(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Each effect to its NPC's runner alone, by the server's own book, the caster named: one on an NPC nobody runs, or
		// whose runner is gone, goes nowhere. One on an NPC the caster's own game runs by now (the hand-over crossed it on
		// its way) goes back to that game, which held it back from its copy. Each within the caster's budget (past it
		// dropped, said once).
		if (const auto msg = Protocol::DecodeNpcEffects(a_data)) {
			const auto                                     now = timeNow();
			std::map<std::uint32_t, Protocol::NpcEffects> toRunners;
			bool                                           dropped = false;
			for (const auto& effect : msg->effects) {
				const auto runner = npcs.Owner(effect.key);
				if (runner == 0 || !peerOf(runner)) {
					continue;
				}
				if (!a_peer.effectBudget.Take(now)) {
					dropped = true;
					continue;
				}
				minds.Cast(a_peer.playerId, effect.key);
				auto& out = toRunners[runner];
				out.caster = a_peer.playerId;
				out.effects.push_back(effect);
			}
			if (dropped && !a_peer.toldEffectsDropped) {
				a_peer.toldEffectsDropped = true;
				log(std::format("server: player {} sends magic effects on NPCs faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
			}
			for (const auto& [runner, effects] : toRunners) {
				if (const auto to = peerOf(runner)) {
					send(*to, Protocol::Encode(effects), true);
				}
			}
		}
	}

	void World::onMadeEffects(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// As kNpcEffects, within the same budget.
		if (const auto msg = Protocol::DecodeMadeEffects(a_data)) {
			const auto                                     now = timeNow();
			std::map<std::uint32_t, Protocol::MadeEffects> toRunners;
			for (const auto& effect : msg->effects) {
				const auto runner = npcs.Owner(effect.key);
				if (runner == 0 || !peerOf(runner) || !a_peer.effectBudget.Take(now)) {
					continue;
				}
				minds.Cast(a_peer.playerId, effect.key);
				auto& out = toRunners[runner];
				out.caster = a_peer.playerId;
				out.effects.push_back(effect);
			}
			for (const auto& [runner, effects] : toRunners) {
				if (const auto to = peerOf(runner)) {
					send(*to, Protocol::Encode(effects), true);
				}
			}
		}
	}

	void World::onKnocks(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A down or an up to the others, the sender named: its own player's, or an NPC its game runs. An ask to the NPC's
		// runner alone: a knock the sender's game gave a copy of an NPC another game runs; an ask-up too (the paralysis
		// it asked is over there). Downs and asks within the sender's budget (past it dropped, said once); an up or an
		// ask-up never dropped (an actor is held down until it comes).
		if (auto msg = Protocol::DecodeKnocks(a_data)) {
			const auto                                now = timeNow();
			Protocol::Knocks                          others;
			std::map<std::uint32_t, Protocol::Knocks> asks;
			std::size_t                               over = 0;
			for (const auto& knock : msg->knocks) {
				const bool ask = Protocol::KnockToRunner(knock.phase);
				const auto runner = knock.actor.player != 0 ? 0u : npcs.Owner(knock.actor.npc);
				if (ask) {
					if (runner == 0 || runner == a_peer.playerId || !peerOf(runner)) {
						continue;
					}
				} else if (knock.actor.player != 0 ? knock.actor.player != a_peer.playerId : runner != a_peer.playerId) {
					continue;
				}
				if (knock.phase != Protocol::KnockPhase::kUp && knock.phase != Protocol::KnockPhase::kAskUp && !a_peer.knockBudget.Take(now)) {
					++over;
					continue;
				}
				(ask ? asks[runner] : others).knocks.push_back(knock);
			}
			if (over != 0 && !a_peer.toldKnocksDropped) {
				a_peer.toldKnocksDropped = true;
				log(std::format("server: player {} sends knockdowns faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
			}
			if (!others.knocks.empty()) {
				others.sender = a_peer.playerId;
				broadcast(Protocol::Encode(others), true, &a_key);
			}
			for (auto& [runner, knocks] : asks) {
				if (const auto to = peerOf(runner)) {
					knocks.sender = a_peer.playerId;
					send(*to, Protocol::Encode(knocks), true);
				}
			}
		}
	}

	void World::onPairs(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// To the others, the sender named: a pair its own player began, or an NPC its game runs. A player on the other
		// side is the sender's own (an NPC of its game's on its player): in its game every other player is a stand-in no
		// actor fights. Each within the sender's budget (past it dropped, said once).
		if (auto msg = Protocol::DecodePairs(a_data)) {
			const auto now = timeNow();
			const auto ours = [&](const Protocol::PairSide& a_side) {
				return a_side.player != 0 ? a_side.player == a_peer.playerId : npcs.Runs(a_peer.playerId, a_side.npc);
			};
			std::erase_if(msg->pairs, [&](const Protocol::Pair& a_pair) {
				return !ours(a_pair.attacker) || (a_pair.victim.player != 0 && a_pair.victim.player != a_peer.playerId);
			});
			const auto believed = msg->pairs.size();
			std::erase_if(msg->pairs, [&](const Protocol::Pair&) { return !a_peer.pairBudget.Take(now); });
			if (msg->pairs.size() < believed && !a_peer.toldPairsDropped) {
				a_peer.toldPairsDropped = true;
				log(std::format("server: player {} sends paired animations faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
			}
			for (const auto& pair : msg->pairs) {
				for (const auto& side : { pair.attacker, pair.victim }) {
					if (side.player == 0) {
						npcs.Paired(side.npc, now);
					}
				}
			}
			if (!msg->pairs.empty()) {
				msg->sender = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
		}
	}

	void World::onNpcHealths(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Only a runner's word of its own NPCs, named as its; one it says lives that the session had dead is back.
		if (auto msg = Protocol::DecodeNpcHealths(a_data)) {
			// One said alive just after its last runner's death reached us (NpcFates::Health::kStale) is dropped.
			const auto  now = timeNow();
			std::size_t revived = 0;
			std::erase_if(msg->npcs, [&](const Protocol::NpcHealth& a_npc) {
				if (ups.Has(a_npc.key)) {
					return true;  // up by a spell is not alive: its health goes by kNpcUp
				}
				const auto taken = fates.Said(a_peer.playerId, npcs.Owner(a_npc.key), a_npc, now);
				revived += taken == NpcFates::Health::kRevived ? 1 : 0;
				return taken == NpcFates::Health::kRefused || taken == NpcFates::Health::kStale;
			});
			if (revived != 0) {
				log(std::format("server: player {} says {} NPC(s) the session had dead live again", a_peer.playerId, revived));
			}
			if (!msg->npcs.empty()) {
				msg->runner = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
		}
	}

	void World::onNpcDeaths(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Only a runner's word, once for each NPC: no game kills one twice. A death from the game that ran it a moment
		// ago (NpcFates::Death::kLate: it died there before that game heard it lost it) goes to every game as the
		// server's word, that game too: its body is a copy now, and the new runner kills the NPC it has alive.
		if (auto msg = Protocol::DecodeNpcDeaths(a_data); msg && !msg->full) {
			const auto                  now = timeNow();
			Protocol::NpcDeaths         late;
			const auto                  day = sessionDays.Now();
			const bool                  host = hostId != 0 && a_peer.playerId == hostId;
			std::vector<Protocol::Roll> over;  // levelled ones: their rolls marked dead, so their next is another life
			for (auto& death : msg->deaths) {
				const bool follower = !death.key.IsSpawn() && followers.Owner(death.key.id) != 0;
				death.flags = static_cast<std::uint8_t>((death.flags & ~Protocol::kDeathFollower) | (follower ? Protocol::kDeathFollower : 0));
				death.life = (std::min)(death.life, lifeOf(death.key));  // no life the session has not heard begin
				death.ago = host ? death.ago : 0;  // the host's world is the session's; any other death is as old as the session's word of it
			}
			std::erase_if(msg->deaths, [&](const Protocol::NpcDeath& a_death) {
				if (ups.Has(a_death.key)) {
					return true;  // it died before it was raised: its fall is no death
				}
				const auto died = day ? std::optional{ *day - a_death.ago / 24.0 } : std::nullopt;
				if (a_death.ago != 0 && died && fates.DiedBefore(a_death, *died)) {
					return true;  // the host's save had that body before a friend's game said the death
				}
				const auto taken = fates.Died(a_peer.playerId, npcs.Owner(a_death.key), a_death, now, lifeOf(a_death.key), died);
				if (taken == NpcFates::Death::kLate) {
					late.deaths.push_back(a_death);
				}
				if (taken == NpcFates::Death::kNew || taken == NpcFates::Death::kLate) {
					if (const auto roll = a_death.key.IsSpawn() ? std::nullopt : rolls.Died(a_death.key.id)) {
						over.push_back(*roll);
					}
				}
				if (taken == NpcFates::Death::kOld) {
					return true;  // the one that lives now keeps what is its own
				}
				if (taken != NpcFates::Death::kRefused && a_death.key.IsSpawn()) {
					made.Erase(a_death.key);  // a dead one is no twin of a later one made of the same
				}
				if (taken != NpcFates::Death::kRefused) {
					minds.Gone(a_death.key);
					dragons.Gone(a_death.key);
				}
				return taken != NpcFates::Death::kNew;
			});
			if (!msg->deaths.empty()) {
				msg->runner = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			if (!late.deaths.empty()) {
				log(std::format("server: player {} says {} NPC(s) it ran a moment ago died there: everyone is told", a_peer.playerId, late.deaths.size()));
				broadcast(Protocol::Encode(late), true, nullptr);
			}
			for (const auto& packet : Protocol::RollBatches(over, MT::kSessionRolls)) {
				broadcast(packet, true, nullptr);
			}
		}
	}

	void World::sendDead(const PeerKey& a_key, const Peer& a_peer)
	{
		if (auto dead = fates.Dead(sessionDays.Now()); !dead.empty()) {
			send(a_key, Protocol::Encode(Protocol::NpcDeaths{ .full = true, .deaths = std::move(dead) }), true);
		}
		// Of those dead, the ones a spell has up: to one that said so already (it was apart); a joiner's game asks (kReads).
		if (a_peer.readsUps) {
			for (const auto& up : ups.All()) {
				send(a_key, Protocol::Encode(up), true);
			}
		}
	}

	void World::onNpcUp(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A dead NPC a player's spell has up again (common/NpcUps.h), from its caster's game: that game runs it from then, and
		// everyone hears it, its health and its fall. The first to say it has it; whoever else raised the same body hears so.
		if (auto msg = Protocol::DecodeNpcUp(a_data)) {
			using What = Protocol::UpWhat;
			if (msg->what == What::kReads) {
				if (!std::exchange(a_peer.readsUps, true)) {
					send(a_key, Protocol::Encode(Protocol::NpcUp{}), true);
					for (const auto& up : ups.All()) {
						send(a_key, Protocol::Encode(up), true);
					}
				}
				return;
			}
			msg->player = a_peer.playerId;
			if (msg->what == What::kDown) {
				if (ups.Down(a_peer.playerId, msg->key)) {
					broadcast(Protocol::Encode(*msg), true, &a_key);
					log(std::format("server: the raised body {:08X} of player {} is down", msg->key.id, a_peer.playerId));
					// Dead in that player's world alone: whoever has it alive may run it again.
					if (!fates.IsDead(msg->key) && npcs.Runs(a_peer.playerId, msg->key)) {
						(void)npcs.Claim(a_peer.playerId, Protocol::NpcClaim{ msg->key, Protocol::ClaimWhy::kRelease }, timeNow());
						npcGear.erase(msg->key);
						broadcast(Protocol::Encode(Protocol::NpcOwners{ .owners = { { msg->key, 0 } } }), true, nullptr);
					}
				}
				return;
			}
			const auto now = timeNow();
			if (msg->what != What::kUp || !a_peer.upBudget.Take(now)) {
				return;
			}
			const auto was = npcs.Owner(msg->key);
			if (npcsChanged.contains(msg->key)) {
				return;
			}
			msg->life = msg->key.IsSpawn() ? 0 : msg->life;
			if (msg->life < lifeOf(msg->key)) {
				// The body of a life that is over, whatever became of the next one: up in its caster's world alone.
				send(a_key, Protocol::Encode(Protocol::NpcUp{ .player = was, .key = msg->key, .what = What::kLives }), true);
				return;
			}
			msg->life = lifeOf(msg->key);
			switch (ups.Up(a_peer.playerId, *msg, was, fates.IsDead(msg->key))) {
			case NpcUps::Took::kUp:
				if (was != a_peer.playerId) {
					if (!npcs.Give(a_peer.playerId, msg->key, now)) {
						(void)ups.Down(a_peer.playerId, msg->key);
						break;
					}
					npcGear.erase(msg->key);  // the new runner reports its own
					rides.Granted(msg->key, now);
					sits.Granted(msg->key, now);
					broadcast(Protocol::Encode(Protocol::NpcOwners{ .owners = { { msg->key, a_peer.playerId } } }), true, nullptr);
				}
				log(std::format("server: the body {:08X} is up again by a spell of player {}, whose game runs it", msg->key.id, a_peer.playerId));
				broadcast(Protocol::Encode(*msg), true, &a_key);
				break;
			case NpcUps::Took::kHealth:
				broadcast(Protocol::Encode(*msg), true, &a_key);
				break;
			case NpcUps::Took::kTaken:
				send(a_key, Protocol::Encode(Protocol::NpcUp{ .player = ups.Whose(msg->key), .key = msg->key, .what = What::kTaken }), true);
				log(std::format("server: player {} raised the body {:08X} too, which player {} has up", a_peer.playerId, msg->key.id, ups.Whose(msg->key)));
				break;
			case NpcUps::Took::kLives:
				send(a_key, Protocol::Encode(Protocol::NpcUp{ .player = was, .key = msg->key, .what = What::kLives }), true);
				break;
			case NpcUps::Took::kRefused:
				break;
			}
		}
	}

	// Raised dead that are down: said to all in the session, a_except aside.
	void World::sendDowns(const std::vector<Protocol::NpcKey>& a_npcs, std::uint32_t a_player, Protocol::UpEnd a_end, const PeerKey* a_except)
	{
		for (const auto& npc : a_npcs) {
			broadcast(Protocol::Encode(Protocol::NpcUp{ .player = a_player, .key = npc, .what = Protocol::UpWhat::kDown, .end = a_end }), true, a_except);
		}
	}

	void World::onBodies(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A body's fall and rest, only from its NPC's runner (or anyone's while nobody runs it) and while the session has
		// it dead: to the others with the sender named, a rest kept for joiners.
		if (auto msg = Protocol::DecodeBodies(a_data); msg && !msg->full) {
			const auto                  now = timeNow();
			std::vector<Protocol::Body> due;
			for (const auto& body : msg->bodies) {
				if (!bodies.Owes(a_peer.playerId) && a_peer.bodyBudget.Take(now)) {
					due.push_back(body);
				} else {
					bodies.Owe(a_peer.playerId, body);
				}
			}
			judgeBodies(a_key, a_peer, std::move(due), now);
		}
	}

	// A game's bodies within its budget: only from the NPC's runner (or anyone's while nobody runs it, or the game that said
	// its fall, for its rest) and while the session has it dead, to the others with the sender named; a rest kept.
	void World::judgeBodies(const PeerKey& a_key, const Peer& a_peer, std::vector<Protocol::Body> a_bodies, Clock::time_point a_now)
	{
		std::erase_if(a_bodies, [&](const Protocol::Body& a_body) {
			const auto owner = npcs.Owner(a_body.key);
			const bool mayTell = owner == 0 || owner == a_peer.playerId || (a_body.kind == Protocol::BodyKind::kRest && bodies.FellBy(a_body.key, a_peer.playerId));
			return bodies.Take(a_peer.playerId, a_body, mayTell, fates.IsDead(a_body.key), a_now, lifeOf(a_body.key)) != BodyBook::Verdict::kPass;
		});
		for (std::size_t first = 0; first < a_bodies.size(); first += Protocol::MAX_BODIES) {
			Protocol::Bodies msg{ .sender = a_peer.playerId };
			const auto       end = (std::min)(a_bodies.size(), first + Protocol::MAX_BODIES);
			msg.bodies.assign(a_bodies.begin() + static_cast<std::ptrdiff_t>(first), a_bodies.begin() + static_cast<std::ptrdiff_t>(end));
			broadcast(Protocol::Encode(msg), true, &a_key);
		}
	}

	void World::owedBodies(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && bodies.Owes(peer.playerId)) {
			std::vector<Protocol::Body> due;
			Protocol::Body              body;
			while (due.size() < Protocol::MAX_BODIES && bodies.Owes(peer.playerId) && peer.bodyBudget.Take(now) && bodies.NextOwed(peer.playerId, body)) {
				due.push_back(body);
			}
			if (!due.empty()) {
				try {
					judgeBodies(key, peer, std::move(due), now);
				} catch (...) {  // owed no more, and one may not have heard it: where all lies is told anew
					oweAgain({ Again::kRests });
					throw;
				}
			}
		}
	}

	std::vector<Protocol::Body> World::deadBodies()
	{
		return bodies.All([&](const Protocol::NpcKey& a_npc) { return fates.IsDead(a_npc); });
	}

	// Bodies, MAX_BODIES a message; sender 0 is the session's word. Every body the session still has dead, to a_to.
	void World::sendBodies(const PeerKey& a_to, std::vector<Protocol::Body> a_bodies, bool a_full)
	{
		for (std::size_t first = 0; first < a_bodies.size() || (a_full && first == 0); first += Protocol::MAX_BODIES) {
			Protocol::Bodies msg{ .sender = 0, .full = a_full && first == 0 };
			const auto       end = (std::min)(a_bodies.size(), first + Protocol::MAX_BODIES);
			for (auto i = first; i < end; ++i) {
				msg.bodies.push_back(std::move(a_bodies[i]));
			}
			send(a_to, Protocol::Encode(msg), true);
		}
	}

	void World::onAskObjectRests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// After a load: every kept place again, the whole list (a game forgets the places it was waiting to put).
		if (Protocol::DecodeAskObjectRests(a_data)) {
			auto& owed = a_peer.againOwed[static_cast<std::size_t>(Again::kRests)];
			owed = true;  // until it is answered: here, or from the loop
			sendObjectRests(&a_key, nullptr, objects.All(), true);
			sendBodies(a_key, deadBodies(), true);
			owed = false;
		}
	}

	void World::onRides(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A player's own ride and the rides of the NPCs its game runs (RideBook.h), each change once, the sender named;
		// past its budget a change is owed (the loop below passes it on).
		if (const auto msg = Protocol::DecodeRides(a_data)) {
			const auto                  now = timeNow();
			std::vector<Protocol::Ride> pass;
			for (auto& ride : rides.Take(a_peer.playerId, msg->rides, [&](const Protocol::NpcKey& a_npc) { return npcs.Runs(a_peer.playerId, a_npc); })) {
				if (!rides.Owes(a_peer.playerId) && a_peer.rideBudget.Take(now)) {
					pass.push_back(ride);
				} else {
					rides.Owe(a_peer.playerId, ride);
				}
			}
			if (!pass.empty()) {
				sendRides(nullptr, &a_key, std::move(pass), false, a_peer.playerId);
			}
			// An owner who was on it before a friend's asking came has it.
			for (const auto& ride : msg->rides) {
				if (ride.on && ride.player == a_peer.playerId && ride.mount.spawner == a_peer.playerId && horses.Recall({ a_peer.playerId, ride.mount.id })) {
					tellHorses();
				}
			}
		}
	}

	// Rides passed on in messages of at most MAX_RIDES each: to one player (a_to), or to everyone but a_except. a_full: a
	// joiner's list (its first message says so). a_sender: the game that said them (0: the server's own word).
	void World::sendRides(const PeerKey* a_to, const PeerKey* a_except, std::vector<Protocol::Ride> a_rides, bool a_full, std::uint32_t a_sender)
	{
		for (std::size_t first = 0; first < a_rides.size(); first += Protocol::MAX_RIDES) {
			Protocol::Rides msg{ .sender = a_sender, .full = a_full && first == 0 };
			const auto      end = (std::min)(a_rides.size(), first + Protocol::MAX_RIDES);
			msg.rides.assign(a_rides.begin() + static_cast<std::ptrdiff_t>(first), a_rides.begin() + static_cast<std::ptrdiff_t>(end));
			if (a_to) {
				send(*a_to, Protocol::Encode(msg), true);
			} else {
				broadcast(Protocol::Encode(msg), true, a_except);
			}
		}
	}

	void World::owedRides(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && rides.Owes(peer.playerId)) {
			std::vector<Protocol::Ride> pass;
			Protocol::Ride              ride;
			while (pass.size() < Protocol::MAX_RIDES && rides.Owes(peer.playerId) && peer.rideBudget.Take(now) && rides.NextOwed(peer.playerId, ride)) {
				pass.push_back(ride);
			}
			if (!pass.empty()) {
				sendRides(nullptr, &key, std::move(pass), false, peer.playerId);
			}
		}
	}

	void World::onSits(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// Who is in what furniture: a player's own and the NPCs' its game runs (SitBook.h), as the rides above.
		if (const auto msg = Protocol::DecodeSits(a_data)) {
			const auto                 now = timeNow();
			std::vector<Protocol::Sit> pass;
			for (auto& sit : sits.Take(a_peer.playerId, msg->sits, [&](const Protocol::NpcKey& a_npc) { return npcs.Runs(a_peer.playerId, a_npc); })) {
				if (!sits.Owes(a_peer.playerId) && a_peer.sitBudget.Take(now)) {
					pass.push_back(sit);
				} else {
					sits.Owe(a_peer.playerId, sit);
				}
			}
			if (!pass.empty()) {
				sendSits(nullptr, &a_key, std::move(pass), false, a_peer.playerId);
			}
		}
	}

	// Who is in what furniture, passed on as the rides are (MAX_SITS each).
	void World::sendSits(const PeerKey* a_to, const PeerKey* a_except, std::vector<Protocol::Sit> a_sits, bool a_full, std::uint32_t a_sender)
	{
		for (std::size_t first = 0; first < a_sits.size(); first += Protocol::MAX_SITS) {
			Protocol::Sits msg{ .sender = a_sender, .full = a_full && first == 0 };
			const auto     end = (std::min)(a_sits.size(), first + Protocol::MAX_SITS);
			msg.sits.assign(a_sits.begin() + static_cast<std::ptrdiff_t>(first), a_sits.begin() + static_cast<std::ptrdiff_t>(end));
			if (a_to) {
				send(*a_to, Protocol::Encode(msg), true);
			} else {
				broadcast(Protocol::Encode(msg), true, a_except);
			}
		}
	}

	void World::owedSits(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && sits.Owes(peer.playerId)) {
			std::vector<Protocol::Sit> pass;
			Protocol::Sit              sit;
			while (pass.size() < Protocol::MAX_SITS && sits.Owes(peer.playerId) && peer.sitBudget.Take(now) && sits.NextOwed(peer.playerId, sit)) {
				pass.push_back(sit);
			}
			if (!pass.empty()) {
				sendSits(nullptr, &key, std::move(pass), false, peer.playerId);
			}
		}
	}
}
