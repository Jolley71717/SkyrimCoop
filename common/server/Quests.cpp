// The shared story: quests and what they look like, their runs, rewards and gifts, the stories with two sides, and the host's world begun anew
// for them (common/QuestBook.h, QuestRuns.h, SideBook.h, GiftBook.h, PrintBook.h, GuardBook.h).

#include "server/World.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace SessionServer
{
	void World::onQuests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		const auto type = Protocol::PeekType(a_data);
		// Each entry new to the session goes to every game, the reporter's too, with who said it; the rest go back to
		// the reporter alone (kQuestAnswer), each with why: every entry is answered, so a game never waits for an
		// echo that is not coming. A batch past the budget is answered busy, all of it. The host's world (kQuestWorld,
		// its snapshot at its welcome and after a load) is the session's word, not news of play: the others hear it as
		// a joiner does (player 0), the host as its own.
		if (const auto batch = Protocol::DecodeQuestBatch(a_data)) {
			using E = Protocol::QuestEntry;
			const bool world = *type == MT::kQuestWorld;
			if (world && (a_peer.playerId != hostId || hostId == 0)) {
				if (!std::exchange(a_peer.toldWorldNotHost, true)) {
					log(std::format("server: player {} is not the host: its quest world is ignored", a_peer.playerId));
				}
				return;
			}
			if (!world && a_peer.questResetsOwed != 0) {
				// sent before its game heard the host's reset: the old world's word, not taken into the new one (its
				// game's view was cleared with the reset: nothing waits for an answer)
				if (a_peer.questsStale == 0) {
					log(std::format("server: player {} reported quests of the world before the host's reset; dropped until its game hears the reset",
						a_peer.playerId));
				}
				a_peer.questsStale += batch->entries.size();
				for (const auto& e : batch->entries) {
					if (e.kind == E::kStage) {
						sides.Keep(a_peer.playerId, e.questId, e.index);  // but for an oath given while the host loaded (heardSides)
					}
				}
				return;
			}
			std::vector<E> news;
			std::vector<E> answers;
			if (!(world ? a_peer.questWorldBudget : a_peer.questBudget).Take(timeNow())) {
				if (a_peer.questsDropped++ == 0) {
					log(std::format("server: player {} reports quests faster than the server passes them on; the rest are answered busy", a_peer.playerId));
				}
				for (auto e : batch->entries) {
					e.value = E::kBusy;
					answers.push_back(e);
				}
			} else {
				for (const auto& e : batch->entries) {
					E out;
					auto answer = e;
					if (questRuns.Stopped(e.questId)) {
						// a radiant job whose run is over: a word from that run must not start it again anywhere
						answer.value = E::kRefused;
						answers.push_back(answer);
						continue;
					}
					if (!world && e.kind == E::kStage && sides.Commit(a_peer.playerId, e.questId, e.index, a_peer.playerId == hostId && hostId != 0)) {
						saySides();  // ahead of the stage: every game knows how it stands as it hears it
					}
					if (const auto word = sides.Judge(a_peer.playerId, e.questId); word != SideRules::SideBook::Word::kTaken) {
						// a story with two sides: this player's is not the group's, or not known yet
						answer.value = word == SideRules::SideBook::Word::kWait ? E::kBusy : E::kRefused;
						answers.push_back(answer);
						continue;
					}
					switch (quests.Report(e, out)) {
					case QuestBook::Take::kNews:
						news.push_back(out);
						continue;
					case QuestBook::Take::kSame:
						answer.value = E::kSame;
						break;
					case QuestBook::Take::kFull:
						if (!std::exchange(questsFullSaid, true)) {
							log(std::format("server: the session keeps {} quests ({} entries), its most; a new one is not kept or passed on", quests.Quests(), quests.Entries()));
						}
						answer.value = E::kFull;
						break;
					case QuestBook::Take::kRefused:
						answer.value = E::kRefused;
						break;
					}
					answers.push_back(answer);
				}
			}
			if (world) {
				for (const auto& packet : Protocol::Batches(news, MT::kRemoteQuests, a_peer.playerId)) {
					send(a_key, packet, true);
				}
				for (const auto& packet : Protocol::Batches(news, MT::kRemoteQuests, 0)) {
					broadcast(packet, true, &a_key);
				}
			} else {
				for (const auto& packet : Protocol::Batches(news, MT::kRemoteQuests, a_peer.playerId)) {
					broadcast(packet, true, nullptr);
				}
			}
			for (const auto& packet : Protocol::Batches(answers, MT::kQuestAnswer)) {
				send(a_key, packet, true);
			}
		}
	}

	// Every run that is on, then every kept quest entry to one game, the session's word (player id 0), in the books'
	// order: the runs first, so a game starts a quest with the host's references in its aliases before its stages.
	void World::sendQuests(const PeerKey& a_to)
	{
		for (const auto& run : questRuns.Live()) {
			send(a_to, Protocol::Encode(run, MT::kRemoteQuestRun), true);
		}
		for (const auto& packet : Protocol::Batches(quests.All(), MT::kRemoteQuests, 0)) {
			send(a_to, packet, true);
		}
		// ... and what their objects gave: that game gives its player what they lack of it once it has made the stages
		for (const auto& packet : Protocol::GiftBatches(gifts.All(), MT::kRemoteQuestGifts, 0, true)) {
			send(a_to, packet, true);
		}
	}

	void World::onAskQuests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (a_data.size() == 1) {
			if (a_peer.questAskBudget.Take(timeNow())) {
				a_peer.questAsksOwed = false;
				sendQuests(a_key);
			} else {
				a_peer.questAsksOwed = true;  // answered from the loop once the budget has room: never dropped
			}
		}
	}

	void World::owedQuests(const PeerKey& key, Peer& peer, Clock::time_point now)
	{
		if (peer.joined && peer.questAsksOwed && peer.questAskBudget.Take(now)) {
			peer.questAsksOwed = false;
			sendQuests(key);
		}
	}

	void World::onQuestPlan(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// What the quests of mods look like in a game: the first said is the session's, and goes to the others; a game that
		// says another hears the session's, and does not share that quest.
		if (const auto plan = Protocol::DecodeQuestPlan(a_data); plan && a_peer.questPlanBudget.Take(timeNow())) {
			const auto took = prints.Report(plan->entries);
			for (const auto& packet : Protocol::PlanBatches(took.news)) {
				broadcast(packet, true, &a_key);
			}
			for (const auto& packet : Protocol::PlanBatches(took.apart)) {
				send(a_key, packet, true);
			}
			if (took.apart.size() > took.over && !std::exchange(a_peer.toldPlanApart, true)) {
				log(std::format("server: player {} has another version of a mod than the session: its quests that differ are not shared with them ({} so far)",
					a_peer.playerId, took.apart.size() - took.over));
			}
			if (took.over != 0 && !std::exchange(printsFullSaid, true)) {
				log(std::format("server: the session keeps what {} quests of mods look like, its most; {} more so far can't be compared, and are each player's own", prints.Size(), took.over));
			}
		}
	}

	void World::onQuestRules(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// The host's co-op rules files, their quests found: one set for the session.
		if (auto rules = Protocol::DecodeQuestRules(a_data)) {
			if (a_peer.playerId != hostId || hostId == 0) {
				if (!std::exchange(a_peer.toldRulesNotHost, true)) {
					log(std::format("server: player {} is not the host: its co-op rules are not the session's", a_peer.playerId));
				}
				return;
			}
			if (rules->first) {
				coopRules.clear();
			}
			if (coopRules.size() + rules->rules.size() > Protocol::MAX_SESSION_QUEST_RULES) {
				return;  // the host's game sends no more than that
			}
			coopRules.insert(coopRules.end(), rules->rules.begin(), rules->rules.end());
			broadcast(Protocol::Encode(*rules), true, &a_key);
		}
	}

	void World::onSideRows(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// The stories with two sides, as the host's game has them; none: every quest is judged as without.
		if (auto rows = Protocol::DecodeSideRows(a_data)) {
			if (a_peer.playerId != hostId || hostId == 0) {
				if (!std::exchange(a_peer.toldSidesNotHost, true)) {
					log(std::format("server: player {} is not the host: its stories with two sides are not the session's", a_peer.playerId));
				}
				return;
			}
			sides.Rows(*rows);
			broadcast(Protocol::Encode(*rows), true, &a_key);
		}
	}

	void World::onOwnSides(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (const auto said = Protocol::DecodeOwnSides(a_data); said && a_peer.sideBudget.Take(timeNow())) {
			bool changed = sides.Say(a_peer.playerId, *said, a_peer.playerId == hostId && hostId != 0, a_peer.questResetsOwed != 0,
				[&](const Protocol::SideMark& a_mark) { return quests.Find({ a_mark.questId, Protocol::QuestEntry::kStage, a_mark.stage, 0 }) != nullptr; });
			// an oath given while the host was loading, heard now that the host's world has said none
			std::vector<std::pair<std::uint32_t, Protocol::QuestEntry>> late;
			for (const auto& oath : sides.Ripe()) {
				Protocol::QuestEntry out;
				if (sides.Commit(oath.player, oath.quest, oath.stage, oath.player == hostId)) {
					changed = true;
					if (quests.Report({ oath.quest, Protocol::QuestEntry::kStage, oath.stage, 0 }, out) == QuestBook::Take::kNews) {
						late.emplace_back(oath.player, out);
					}
				}
			}
			if (changed) {
				saySides();
			} else if (const auto word = sides.For(a_peer.playerId)) {
				send(a_key, Protocol::Encode(*word), true);
			}
			for (const auto& [player, entry] : late) {
				log(std::format("server: player {}'s oath, given while the host was loading, is heard now", player));
				for (const auto& packet : Protocol::Batches({ entry }, MT::kRemoteQuests, player)) {
					broadcast(packet, true, nullptr);
				}
			}
		}
	}

	void World::onSideAsk(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (auto ask = Protocol::DecodeSideAsk(a_data); ask && a_peer.sideAskBudget.Take(timeNow()) && sides.Ask(a_peer.playerId, *ask)) {
			ask->playerId = a_peer.playerId;
			broadcast(Protocol::Encode(*ask), true, nullptr);
		}
	}

	// The group's sides are others now: every game hears them, and how it stands (common/SideBook.h).
	void World::saySides()
	{
		for (std::size_t story = 0; story < Protocol::MAX_SIDE_STORIES; ++story) {
			if (const auto group = sides.Of(story); group.side != Protocol::kNoSide) {
				log(std::format("server: in story {} the group is on side {}{}{}", story, group.side,
					group.from != Protocol::kNoSide ? std::format(", it was on {}", group.from) : std::string{},
					group.by != 0 ? std::format(" (player {} chose)", group.by) : std::string{ " (the host's world)" }));
			}
		}
		for (const auto& [key, peer] : peers) {
			if (const auto word = peer.joined && !peer.apart ? sides.For(peer.playerId) : std::nullopt) {
				send(key, Protocol::Encode(*word), true);
			}
		}
	}

	void World::onQuestReset(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// The host's world is new (its welcome, a load): the session's quests are what its game says next. Only the
		// host's game may say so; a friend's world is never the session's.
		if (Protocol::DecodeQuestReset(a_data, false)) {
			if (a_peer.playerId != hostId || hostId == 0) {
				if (!std::exchange(a_peer.toldNotHost, true)) {
					log(std::format("server: player {} is not the host: its quest reset is ignored", a_peer.playerId));
				}
				return;
			}
			quests.Clear();
			sides.NewWorld();  // its game says next which side this one is on
			questsFullSaid = false;
			questRuns.Clear();
			questRunsFullSaid = false;
			gifts.Clear();
			giftsFullSaid = false;
			guards.Clear();  // what the stages that are gone took off
			// Another world: a walk said between its number (kHostWorld) and this was the last world's too.
			const bool other = std::exchange(otherWorld, false);
			if (other) {
				triggers.Clear();
				triggersFullSaid = false;
			}
			// The reset is a line no quest word crosses: each other game's reports are dropped until it says it heard
			// the reset (kQuestResetSeen; the ones in flight were of the old world), and the host hears its reset back
			// after every word the server passed on before it (its game makes none of those in its new world).
			for (auto& [key, peer] : peers) {
				if (peer.joined && !peer.apart && key != a_key) {
					++peer.questResetsOwed;
					if (other) {
						peer.worldResetsOwed = peer.questResetsOwed;
					}
				}
			}
			broadcast(Protocol::Encode(Protocol::QuestReset{ a_peer.playerId }, true), true, &a_key);
			send(a_key, Protocol::Encode(Protocol::QuestReset{ a_peer.playerId }, true), true);
			// An older save of the same world: its game hears what the session has, for that save may lack some of it.
			sendTriggers(a_key);
		}
	}

	void World::onQuestResetSeen(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		if (a_data.size() == 1 && a_peer.questResetsOwed > 0) {
			--a_peer.questResetsOwed;
			if (a_peer.worldResetsOwed > 0) {
				--a_peer.worldResetsOwed;
			}
		}
	}

	void World::onQuestRun(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// The host's game started a quest, read its aliases or stopped a radiant job: kept, and passed on to the others
		// when new. Only the host's game says runs: a quest a friend's game started is asked of it (kFriendRun).
		if (auto run = Protocol::DecodeQuestRun(a_data)) {
			if (a_peer.playerId != hostId || hostId == 0) {
				if (!std::exchange(a_peer.toldNotRunHost, true)) {
					log(std::format("server: player {} is not the host: its quest runs are not passed on", a_peer.playerId));
				}
				return;
			}
			if (!a_peer.runBudget.Take(timeNow())) {
				if (a_peer.runsDropped++ == 0) {
					log(std::format("server: player {} says quest runs faster than the server passes them on; the rest are dropped", a_peer.playerId));
				}
				return;
			}
			const auto result = questRuns.Report(*run);
			if (result.take == QuestRuns::Take::kFull && !std::exchange(questRunsFullSaid, true)) {
				log(std::format("server: the session keeps {} quests' runs, its most; a new one is not kept or passed on", questRuns.Quests()));
			}
			if (result.take != QuestRuns::Take::kNews) {
				return;
			}
			if (result.forget) {
				quests.Forget(run->questId);  // a radiant job begun again or stopped: what the session had of it was another run's
			}
			run->playerId = a_peer.playerId;
			broadcast(Protocol::Encode(*run, MT::kRemoteQuestRun), true, &a_key);
		}
	}

	void World::onFriendRun(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A friend's game started a quest: the host's is asked to start it with what that one's aliases hold. One sent before
		// its game heard the host's reset is of the old world, as its quest reports are.
		if (auto run = Protocol::DecodeQuestRun(a_data); run && a_peer.playerId != hostId && a_peer.questResetsOwed == 0) {
			// Of a story with two sides, only from one who is with the group in it: an oath starts its side's next quest within its
			// own stage, so the second of two in a tie would start the other side's in the host's world. What was asked before
			// may be called back all the same, but not by who stands apart.
			const auto stands = sides.Judge(a_peer.playerId, run->questId);
			const bool over = (run->flags & Protocol::QuestRun::kStopped) != 0;
			if (over && stands == SideRules::SideBook::Word::kRefused) {
				return;
			}
			const auto theHost = std::ranges::find_if(peers, [&](const auto& a_p) { return hostId != 0 && a_p.second.joined && !a_p.second.apart && a_p.second.playerId == hostId; });
			if ((!over && stands != SideRules::SideBook::Word::kTaken) || theHost == peers.end() || !a_peer.friendRunBudget.Take(timeNow())) {
				send(a_key, Protocol::Encode(Protocol::FriendRunAnswer{ a_peer.playerId, run->questId, run->run, Protocol::FriendRunAnswer::kNotNow }), true);
				return;
			}
			run->playerId = a_peer.playerId;
			send(theHost->first, Protocol::Encode(*run, MT::kFriendRun), true);
		}
	}

	void World::onFriendRunAnswer(const PeerKey&, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// ... and the host's answer goes to that friend alone.
		if (const auto answer = Protocol::DecodeFriendRunAnswer(a_data); answer && a_peer.playerId == hostId && hostId != 0) {
			const auto asker = std::ranges::find_if(peers, [&](const auto& a_p) { return a_p.second.joined && a_p.second.playerId == answer->playerId; });
			if (asker != peers.end()) {
				send(asker->first, Protocol::Encode(*answer), true);
			}
		}
	}

	void World::onQuestReward(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A player got a shared quest's reward in a conversation: passed on to the others, who give it to their players
		// (docs/DESIGN.md, "Quests", "Rewards"); never kept. One sent before its game heard the host's reset is of the
		// old world (the host's game, loaded back, must not get it), and dropped as its quest reports are.
		if (auto reward = Protocol::DecodeQuestReward(a_data)) {
			if (a_peer.questResetsOwed != 0) {
				if (a_peer.rewardsStale++ == 0) {
					log(std::format("server: player {} said a quest reward of the world before the host's reset; dropped", a_peer.playerId));
				}
				return;
			}
			if (!a_peer.rewardBudget.Take(timeNow())) {
				if (a_peer.rewardsDropped++ == 0) {
					log(std::format("server: player {} says quest rewards faster than a conversation gives them; the rest are dropped", a_peer.playerId));
				}
				return;
			}
			reward->playerId = a_peer.playerId;
			broadcast(Protocol::Encode(*reward, MT::kRemoteQuestReward), true, &a_key);
		}
	}

	void World::onQuestGifts(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// What an object of a quest gave the player who used it: the first word on it is the session's, kept as the stage
		// it came with is, and goes to the others. The host's game says its world's with its quests.
		if (const auto said = Protocol::DecodeQuestGifts(a_data)) {
			if (a_peer.questResetsOwed != 0) {
				if (a_peer.giftsStale++ == 0) {
					log(std::format("server: player {} said a quest object's gift of the world before the host's reset; dropped", a_peer.playerId));
				}
				return;
			}
			if (said->past && (a_peer.playerId != hostId || hostId == 0)) {
				return;  // a friend's world is never the session's
			}
			// no budget as a talk's rewards have: one dropped here would never be said again. Each is kept and passed on
			// once, and the book has its most.
			const auto took = gifts.Report(said->gifts);
			if (took.over != 0 && !std::exchange(giftsFullSaid, true)) {
				log(std::format("server: the session keeps {} gifts of quests' objects, its most; a new one is not kept or passed on", gifts.Size()));
			}
			for (const auto& packet : Protocol::GiftBatches(took.news, MT::kRemoteQuestGifts, said->past ? 0 : a_peer.playerId, said->past)) {
				broadcast(packet, true, &a_key);
			}
		}
	}

	void World::onNpcGuard(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data)
	{
		// A script in a game took an NPC's protection off, or put it on (common/GuardBook.h). Not one said before its game heard
		// of the host's new world: it was of the last one, as its quest reports.
		if (auto msg = Protocol::DecodeNpcGuard(a_data); msg && !msg->key.IsSpawn() && !FormIds::IsRuntime(msg->key.id) && a_peer.questResetsOwed == 0 && a_peer.guardBudget.Take(timeNow())) {
			// How it stands in the host's world, whoever runs it: said after a load, of a word the reset ended.
			const bool stands = hostId != 0 && a_peer.playerId == hostId && msg->player == hostId;
			const auto took = guards.Say(a_peer.playerId, *msg, stands || npcs.Runs(a_peer.playerId, msg->key));
			if (took == GuardBook::Took::kNews) {
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			} else if (took == GuardBook::Took::kRefused) {
				send(a_key, Protocol::Encode(Protocol::NpcGuard{ .key = msg->key, .guard = msg->guard, .on = false }), true);
			}
		}
	}
}
