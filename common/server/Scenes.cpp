// The story as it is played: who leads a scene and has its cast to run (common/SceneBook.h), who talks with an NPC (common/TalkBook.h), and
// the lines said.

#include "server/World.h"

#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace SessionServer
{
	void World::onScene(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A scene of a shared quest a game plays: the first to say so leads it and is given its cast to run; the others hear
		// how far that one is (common/SceneBook.h).
		if (const auto msg = Protocol::DecodeScene(a_data); msg && a_peer.sceneBudget.Take(timeNow())) {
			using What = Protocol::SceneWhat;
			const auto now = timeNow();
			const auto player = a_peer.playerId;
			if (msg->what == What::kOver || msg->what == What::kLost) {  // played to its end, or cut off before it
				if (scenes.End(player, msg->scene)) {
					broadcast(Protocol::Encode(Protocol::Scene{ .player = player, .scene = msg->scene, .quest = msg->quest, .what = msg->what }), true, &a_key);
				}
				return;
			}
			if (msg->what != What::kPlays || msg->quest == 0) {
				return;
			}
			const auto before = scenes.Leader(msg->scene) == player ? std::optional{ scenes.At(msg->scene) } : std::nullopt;
			const auto free = [&](const Protocol::NpcKey& a_npc) {
				const auto owner = npcs.Owner(a_npc);
				if (fates.IsDead(a_npc) || (a_npc.IsSpawn() ? a_npc.spawner != player : FormIds::IsRuntime(a_npc.id))) {
					return false;
				}
				if (owner == player) {
					return true;
				}
				const auto follows = a_npc.IsSpawn() ? 0 : followers.Owner(a_npc.id);
				return (follows == 0 || follows == player) && !npcsChanged.contains(a_npc) && !ups.Has(a_npc) && !npcs.InPair(a_npc, now);
			};
			const auto together = [&](std::uint32_t a_leader) {
				using Word = SideRules::SideBook::Word;
				return sides.Judge(player, msg->quest) == Word::kTaken && sides.Judge(a_leader, msg->quest) == Word::kTaken;
			};
			const SceneBook::Place at{ msg->round, msg->phase };
			const auto             said = scenes.Say(player, msg->scene, at, msg->cast, free, together, now, msg->quest);
			Protocol::Scene        answer{ .player = said.leader, .scene = msg->scene, .quest = msg->quest, .what = What::kRefused };
			if (said.answer == SceneBook::Answer::kLeads) {
				Protocol::NpcOwners changes;
				Unsaid              unsaid;
				for (const auto& npc : said.given) {
					if (const auto was = npcs.Owner(npc); was != player && npcs.Give(player, npc, now)) {
						handOver(player, npc, was, now, changes, unsaid);
					}
				}
				if (!before) {
					log(std::format("server: player {} leads the scene {:08X} with {} of its cast", player, msg->scene, said.given.size()));
				}
				if (!changes.owners.empty()) {
					broadcast(Protocol::Encode(changes), true, nullptr);
				}
				sendUnsaid(a_key, player, unsaid);
			}
			const auto leaderAt = scenes.At(msg->scene);
			answer.round = static_cast<std::uint16_t>(leaderAt.round);
			answer.phase = static_cast<std::uint16_t>(leaderAt.phase);
			if (said.answer == SceneBook::Answer::kLeads) {
				if (before != at) {
					answer.what = What::kFollows;
					const auto packet = Protocol::Encode(answer);
					for (const auto& [key, peer] : peers) {
						if (peer.joined && !peer.apart && key != a_key && sides.Judge(peer.playerId, msg->quest) == SideRules::SideBook::Word::kTaken) {
							send(key, packet, true);
						}
					}
				}
				answer.what = What::kLeads;
				answer.cast = said.given;
			} else if (said.answer == SceneBook::Answer::kFollows) {
				answer.what = What::kFollows;
			} else if (said.answer == SceneBook::Answer::kWaits) {
				answer.what = What::kWaits;
			}
			send(a_key, Protocol::Encode(answer), true);
		}
	}

	// The game that led these scenes leads them no more: whoever still plays one asks for it.
	void World::scenesLost(const std::vector<std::uint32_t>& a_scenes, const PeerKey* a_except)
	{
		for (const auto scene : a_scenes) {
			broadcast(Protocol::Encode(Protocol::Scene{ .scene = scene, .what = Protocol::SceneWhat::kLost }), true, a_except);
		}
	}

	void World::onTalk(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// One talker for each NPC (common/TalkBook.h): every "on" is answered to the asker alone with who talks with it
		// (themselves: theirs; another player: busy, and their game ends its own talk). Past the budget it is dropped,
		// unanswered: the game says it again in a few seconds, and talks on meanwhile.
		if (const auto talk = Protocol::DecodeTalk(a_data)) {
			const auto now = timeNow();
			if (!a_peer.talkBudget.Take(now)) {
				if (a_peer.talksDropped++ == 0) {
					log(std::format("server: player {} says who it talks with faster than the server takes it; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			if (!talk->on) {
				(void)talks.Release(a_peer.playerId, talk->ref);
				return;
			}
			const auto claimed = talks.Claim(a_peer.playerId, talk->ref, now);
			if (!claimed.granted) {
				log(std::format("server: player {} would talk with {:08X}, which player {} talks with: told it is busy", a_peer.playerId, talk->ref, claimed.holder));
			}
			send(a_key, Protocol::Encode(Protocol::TalkAnswer{ talk->ref, claimed.holder }), true);
		}
	}

	void World::onLine(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A line is of the moment: passed on to the others as it comes, never kept (a joiner hears what is said after it
		// joined). An NPC's line only from the player who talks with it; one the session cannot name passes (nobody else
		// can talk with it). Past the budget it is dropped.
		if (auto line = Protocol::DecodeLine(a_data)) {
			const auto now = timeNow();
			if (line->speakerKind == Protocol::Line::kNear) {
				// A line said near the sender's player: only from the NPC's runner (or who talks with it), whom every
				// other game shows a copy of; an NPC the session cannot name has no copy anywhere, and is dropped.
				if (line->speaker == 0 || (!npcs.Runs(a_peer.playerId, Protocol::NpcKey{ line->speaker, 0 }) && !talks.Holds(a_peer.playerId, line->speaker, now))) {
					if (a_peer.nearNotRun++ == 0) {
						log(std::format("server: player {} sent a line said near them by {:08X}, which they do not run (player {} does); not passed on (counted after this)",
							a_peer.playerId, line->speaker, npcs.Owner(Protocol::NpcKey{ line->speaker, 0 })));
					}
					return;
				}
				if (!a_peer.nearBudget.Take(now)) {
					if (a_peer.nearDropped++ == 0) {
						log(std::format("server: player {} sends lines said near them faster than the server passes them on; dropped (counted after this)", a_peer.playerId));
					}
					return;
				}
				line->playerId = a_peer.playerId;
				broadcast(Protocol::Encode(*line, MT::kRemoteLine), true, &a_key);
				return;
			}
			if (line->kind == Protocol::Line::kSay && line->speakerKind == Protocol::Line::kRef && line->speaker != 0 &&
				!talks.Holds(a_peer.playerId, line->speaker, now)) {
				if (a_peer.linesNotTheirs++ == 0) {
					log(std::format("server: player {} sent a line of {:08X}, whom they do not talk with (player {} does); not passed on (counted after this)",
						a_peer.playerId, line->speaker, talks.HolderOf(line->speaker, now)));
				}
				return;
			}
			if (!a_peer.lineBudget.Take(now)) {
				if (a_peer.linesDropped++ == 0) {
					log(std::format("server: player {} sends lines faster than the server passes them on; dropped (counted after this)", a_peer.playerId));
				}
				return;
			}
			line->playerId = a_peer.playerId;
			broadcast(Protocol::Encode(*line, MT::kRemoteLine), true, &a_key);
		}
	}
}
