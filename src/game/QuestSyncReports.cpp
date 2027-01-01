#include "game/QuestSync.h"

#include "FormIds.h"
#include "Protocol.h"
#include "game/Keeps.h"
#include "game/QuestRules.h"
#include "game/QuestSyncParts.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// What this game says of its quests: its world, what is new in it, and the entries offered, held back or sent again. The main
// thread.
namespace QuestSync
{
	inline namespace Parts
	{
		std::vector<std::uint32_t> worldOwed;         // the host's game: quests that became the session's while it was on, to say
		QuestRules::View               view;
		QuestRules::Apart              apart;
		QuestRules::WentOff            wentOff;  // quests to read for their end though they do not run

		// The stages this game set while it ran (their events), by quest: done whatever the done bit reads.
		std::unordered_map<RE::FormID, std::unordered_set<std::uint16_t>> seen;
		std::vector<Again>   again;  // reports answered busy, to send again
		// Our stages of a quest whose session word may still be coming (QuestRules::Apart, kWait): judged again each frame.
		std::vector<Entry>   heldStages;
		std::size_t endedSaid = 0;  // World(): the ended quests it read
		bool        endedSkipped = false;  // ... none: the done bit is not trusted

		// The shared quests that a_wanted.
		template <class W, class F>
		void EachShared(W&& a_wanted, F&& a_each)
		{
			for (const auto& known : catalog) {
				if (a_wanted(known.quest) && SharedHere(known.quest, known.cls)) {
					a_each(known.quest);
				}
			}
		}

		bool Runs(RE::TESQuest* a_quest) { return a_quest->IsEnabled(); }

		QuestRules::QuestRead ReadOf(RE::TESQuest* a_quest)
		{
			QuestRules::QuestRead read;
			read.questId = a_quest->GetFormID();
			read.current = Current(a_quest);
			read.objectives = Objectives(a_quest);
			read.completed = a_quest->IsCompleted();
			read.failed = Failed(a_quest);
			return read;
		}

		// The shared quests this game has ended and stopped (completed or failed, not running): the host's world finished
		// them, before the session or in it.
		template <class F>
		void EachEnded(F&& a_each)
		{
			for (const auto& known : catalog) {
				if (known.cls == Class::kShared && !known.quest->IsEnabled() && (known.quest->IsCompleted() || Failed(known.quest)) &&
					!FormIds::IsRuntime(known.quest->GetFormID())) {
					a_each(known.quest);
				}
			}
		}

		// The host's world: every shared quest that runs or has ended here, its done stages (or, with the done bit not
		// trusted, its current stage and the ones set while this game ran), objectives (with the stage each is read at)
		// and end. An ended one is said so that a friend behind in it catches up to its end; a friend that never started
		// it keeps its word aside until it does (QuestRules::Verdict::kParked).
		std::vector<Entry> World()
		{
			std::vector<QuestRules::QuestRead> reads;
			const auto add = [&](RE::TESQuest* a_quest) {
				auto read = ReadOf(a_quest);
				if (bit && bit->trusted) {
					for (const auto& s : Stages(a_quest)) {
						if (s.done) {
							read.done.push_back(s.index);
						}
					}
				}
				if (read.current != 0) {
					read.done.push_back(read.current);
				}
				if (const auto it = seen.find(read.questId); it != seen.end()) {
					read.done.insert(read.done.end(), it->second.begin(), it->second.end());
				}
				reads.push_back(std::move(read));
			};
			EachShared(Runs, add);
			const auto running = reads.size();
			// an ended quest's stages are read by the done bit alone (what this game saw set is forgotten at its stop): with
			// the bit not trusted only its last stage would be said, and a friend behind in it would be set straight to its
			// end, its stages between never run. Not said then (endedSkipped); a friend catches up on it as it was before.
			if (bit && bit->trusted) {
				EachEnded(add);
				endedSkipped = false;
			} else {
				endedSkipped = true;
			}
			endedSaid = reads.size() - running;
			return QuestRules::Snapshot(std::move(reads));
		}

		void AddRead(RE::TESQuest* a_quest, std::vector<Entry>& a_out)
		{
			const auto some = QuestRules::ObjectivesAndEnd(ReadOf(a_quest));
			a_out.insert(a_out.end(), some.begin(), some.end());
		}

		// What the poll reads now: the objectives and ends of the shared quests that run, and of those that ended and went
		// off since the last one (QuestRules::WentOff).
		std::vector<Entry> Polled()
		{
			std::vector<Entry>         out;
			std::vector<std::uint32_t> running;
			EachShared(Runs, [&](RE::TESQuest* a_quest) {
				running.push_back(a_quest->GetFormID());
				AddRead(a_quest, out);
			});
			for (const auto id : wentOff.Poll(std::move(running))) {
				const auto quest = QuestOf(id);
				// a radiant job's end goes with its run's (EndRun)
				if (quest && ClassOf(quest) == Class::kShared && !quest->IsEnabled() && (quest->IsCompleted() || Failed(quest))) {
					AddRead(quest, out);
				}
			}
			return out;
		}

		// This game's quests as they are now are its base: not reported, only what moves on from them (a welcome, the
		// host's reset, a load). A friend's quests further on than the session's are its own until the session gets there.
		void Rebase(Clock::time_point a_now)
		{
			sides.NewWorld();  // what this world is on is said again, as its past
			wentOff.Clear();
			auto held = Polled();
			EachEnded([&](RE::TESQuest* a_quest) { AddRead(a_quest, held); });
			view.Rebase(held);
			std::vector<std::pair<std::uint32_t, std::uint16_t>> at;
			if (!host) {
				for (const auto& known : catalog) {
					if (SharedHere(known.quest, known.cls) && Started(known.quest) && Current(known.quest) != 0) {
						at.emplace_back(known.quest->GetFormID(), Current(known.quest));
					}
				}
			}
			apart.Rebase(at, a_now);
			++counts.rebases;
			logs::info("Quests: this game's quests as they are now are its own past ({} objectives and ends, {} quests started), not reported; "
					   "only what moves on from here is", held.size(), at.size());
		}

		// Whether to report what moved on in a quest here (QuestRules::Apart), said once per quest found apart.
		QuestRules::Apart::Say ApartSay(std::uint32_t a_questId, Clock::time_point a_now)
		{
			const auto before = apart.Quests();
			const auto stage = apart.StageOf(a_questId);
			const auto say = apart.Judge(a_questId, view, a_now);
			if (apart.Quests() != before) {
				logs::info("Quests: {} is further on here (stage {}) than in the session: what moves on in it here is this game's own until the session "
						   "reaches stage {}",
					QuestName(a_questId), stage, stage);
			}
			return say;
		}

		// a_quest started here (its start, or a stage of it set): the session's word put aside for it is made now.
		void Unpark(std::uint32_t a_quest, Clock::time_point a_now)
		{
			if (const auto n = maker.Unpark(a_quest, a_now); n != 0) {
				++counts.parkedQuests;
				if (const auto quest = QuestOf(a_quest)) {
					const bool      byPast = Keeps::StartedByPast(a_quest);
					std::lock_guard lock{ coSaveLock };
					caughtUp.Started(a_quest, static_cast<std::uint8_t>(quest->GetType()), EditorId(quest), byPast);
				}
				logs::info("Quests: {} started here: the session's word on it ({} entries, put aside as it never ran here) is made now", QuestName(a_quest), n);
			}
		}

		// A stage done here: reported, held for the session's word, or this game's own.
		void OfferStage(const Entry& a_entry, Clock::time_point a_now, std::vector<Entry>& a_news)
		{
			if (!TellsBranch(a_entry, true)) {
				return;
			}
			switch (ApartSay(a_entry.questId, a_now)) {
			case QuestRules::Apart::Say::kReport:
				if (view.Offer(a_entry)) {
					a_news.push_back(a_entry);
					if (const auto ask = a_entry.kind == Entry::kStage ? sides.Asks(a_entry.questId, a_entry.index) : std::nullopt) {
						sideAsks.push_back(*ask);
					}
				}
				break;
			case QuestRules::Apart::Say::kWait:
				if (heldStages.size() < MAX_HELD) {
					heldStages.push_back(a_entry);
				}
				break;
			case QuestRules::Apart::Say::kOwn:
				++counts.apartStages;
				break;
			}
		}

		// The events waiting, known as set here and not reported.
		void TakeAsPast()
		{
			auto past = std::exchange(sideHeld, {});
			std::ranges::move(TakeQueue(), std::back_inserter(past));
			for (const auto& event : past) {
				if (event.kind == StageEvent::kStage) {
					seen[event.quest].insert(event.stage);
				} else if (event.kind == StageEvent::kStop) {
					seen.erase(event.quest);
					keeper.StoppedMeanwhile(event.quest);  // while the connection was lost
				}
			}
		}

		void Forget()
		{
			view.Clear();
			maker.Clear();
			story.Clear();
			offers.Clear();
			guard.Clear();
			apart.Clear();
			wentOff.Clear();
			again.clear();
			heldStages.clear();
			friendAsks.Clear();
			friendStarts.Clear();
			checks.clear();
			wordsLost.clear();
			owedSwitches.clear();
			PartBranches();
			owedWords.clear();  // the save loaded has its own words; the session's word owes them again
			handed.clear();     // ... and its own things
			// What happened before is in the world as it is, not news; its stages were set here all the same (a stop ends
			// a run's stages: a radiant job started again sets them anew).
			TakeAsPast();
			// The runs: the host's game says its world's again (its snapshot), a friend's hears the session's again (what
			// it ran for the runs kept, to stop what no run claims once it is armed again).
			keeper.Clear();
			follower.Clear();
			RestoreRecords();
		}

		void SendRun(const SendFn& a_send, const Protocol::QuestRun& a_run)
		{
			a_send(Protocol::Encode(a_run));
			++counts.runsSent;
		}

		// What this game has to report so far, said now (before a run word that must come after it).
		void Flush(const SendFn& a_send, std::vector<Entry>& a_news, Protocol::MessageType a_type)
		{
			if (a_news.empty()) {
				return;
			}
			counts.sent += a_news.size();
			for (auto& packet : Protocol::Batches(a_news, a_type)) {
				a_send(std::move(packet));
			}
			a_news.clear();
		}

		// The host's world, of the quests that became the session's while it was on: each one's run, then its stages.
		void SayWorldOwed(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto owed = std::exchange(worldOwed, {});
			if (owed.empty() || !host) {
				return;
			}
			const std::set<std::uint32_t> ids{ owed.begin(), owed.end() };
			std::vector<Entry>            none;
			for (const auto& known : catalog) {
				const auto id = known.quest->GetFormID();
				if (ids.contains(id) && (known.cls == Class::kShared || known.cls == Class::kRadiant) && known.quest->IsEnabled() && !FormIds::IsRuntime(id)) {
					BeginRun(a_send, known.quest, known.cls, false, a_now, none);
				}
			}
			auto world = World();
			std::erase_if(world, [&](const Entry& a_e) { return !ids.contains(a_e.questId); });
			for (auto& packet : Protocol::Batches(world, Protocol::MessageType::kQuestWorld)) {
				a_send(std::move(packet));
			}
			logs::info("Quests: said {} quests mods add to the session as the host's ({} entries)", ids.size(), world.size());
		}
	}
}
