#include "game/QuestSync.h"

#include "FormIds.h"
#include "Protocol.h"
#include "Text.h"
#include "game/Awaited.h"
#include "game/BeastBlood.h"
#include "game/Crossings.h"
#include "game/GiftRules.h"
#include "game/Guards.h"
#include "game/KeepRules.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/ModRules.h"
#include "game/ModRulesFiles.h"
#include "game/NpcSync.h"
#include "game/QuestGifts.h"
#include "game/QuestRules.h"
#include "game/QuestRunRules.h"
#include "game/QuestSyncParts.h"
#include "game/RewardRules.h"
#include "game/WorldClock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace QuestSync
{
	inline namespace Parts
	{
		std::mutex              queueLock;
		std::vector<StageEvent> queue;  // under queueLock
		std::uint64_t           queueDropped = 0;  // under queueLock
		std::uint64_t           droppedAtLoss = 0;  // ... as the host's game last left a session
		std::atomic<bool>          othersIn{ false };  // another player is in the session (LeftNothing, any thread)
		std::atomic<std::uint64_t> failedStarts{ 0 };  // start events of a start that failed (the sink, any thread)
		bool                     sayPlan = false;  // ours are due
		KeepRules::GuardWatch    modsGuard;        // whether the quests mods add are shared here now (LookAtGuard)
		bool                     planSaid = false;    // ours were said in this session
		std::vector<Protocol::QuestPrint> planHeard;  // the session's, heard before that
		std::vector<Protocol::QuestPrint> planOwed;   // of quests a rules file shares, to say after ours
		// The co-op rules files (ModRules.h): the host's own, or the set its game sent; empty outside a session.
		ModRules::Set      modRules;
		std::uint32_t                  ourId = 0;
		bool                           host = false;
		std::uint32_t                  runsFrom = 0;  // the player whose runs this friend's game hears (the host's)

		// The friends in the session, each with the last time it was read near ours (Near): a stage that moves the player is
		// judged near by where its doer was as the word came, not where the stage took them.
		QuestRules::NearFriends friends;
		bool                 askAgain = false;
		QuestRules::OpeningGate opening;  // a friend's game in the Helgen opening: nothing of the session's quests is made
		bool                 sayWorld = false;  // the host's game: kQuestReset and its snapshot are due
		bool                 addsWorld = false;  // ... the snapshot alone: the session's quests so far are of this same new world (Welcomed)
		// The host's game: its resets the server has not come back with yet (kQuestReset with our id); no other player's word
		// heard before then is made (it is of the world before the reset). A friend's game: the host's reset heard, to say so
		// (kQuestResetSeen) before any report of the new world.
		std::uint32_t        resetsOut = 0;
		std::uint32_t        resetsHeard = 0;
		// Our world changed (a load, a new game, in a session or not) and no reset of ours came back since: QuestRules::OfAWorldGone.
		bool                 worldChanged = false;
		QuestRules::SessionWorld sessionWorld;  // the host's game: whether the session has our world (a lost connection)
		Clock::time_point    resetSentAt{};  // the host's game: when its last reset went
		// The host's game: a reset the server has not come back with in this long (a server that ignored it) is given up:
		// others' words are made again, with a warning.
		constexpr auto       ECHO_WAIT = std::chrono::seconds{ 10 };
		bool                 rebase = false;    // this game's quests as they are now are its base (QuestRules::View)
		Clock::time_point    nextPoll{};
		constexpr int        STEPS_PER_FRAME = 16;  // things judged per frame (one made at most: Maker's pace)
		Counts      counts;

		RE::PlayerCharacter* Player() { return RE::PlayerCharacter::GetSingleton(); }

		void Queue(const StageEvent& a_event)
		{
			std::lock_guard lock{ queueLock };
			if (queue.size() >= MAX_QUEUED) {
				++queueDropped;
				return;
			}
			queue.push_back(a_event);
		}

		std::vector<StageEvent> TakeQueue()
		{
			std::lock_guard lock{ queueLock };
			return std::exchange(queue, {});
		}

		class Sink : public RE::BSTEventSink<RE::TESQuestStageEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESQuestStageEvent* a_event, RE::BSTEventSource<RE::TESQuestStageEvent>*) override
			{
				if (a_event && a_event->formID != 0) {
					NpcSync::NoteStage();
					Queue({ a_event->formID, a_event->stage, StageEvent::kStage });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		Sink sink;
		// A quest's start or stop, in the same queue as its stages (the host's game says a run before the stages of it).
		class StartStopSink : public RE::BSTEventSink<RE::TESQuestStartStopEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESQuestStartStopEvent* a_event, RE::BSTEventSource<RE::TESQuestStartStopEvent>*) override
			{
				if (a_event && a_event->formID != 0) {
					// a queued start the engine could not make is sent as started and failed (SE 1.7.104 +53A370): no start,
					// and no stop either (the quest never ran)
					if (a_event->started && a_event->failed) {
						failedStarts.fetch_add(1, std::memory_order_relaxed);
						return RE::BSEventNotifyControl::kContinue;
					}
					Queue({ a_event->formID, 0, a_event->started ? StageEvent::kStart : StageEvent::kStop });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		StartStopSink startStopSink;
		bool installed = false;

		// The quests mods add are the session's here from now on, in the middle of it (a_quests: the ones that were not a
		// moment ago). What this game holds of them is its own past, as at a welcome; what the session said of them meanwhile
		// was not made, so it is asked for again; the host's game says how they are in its world. The other quests go on.
		void SharedAgain(const std::vector<RE::TESQuest*>& a_quests, Clock::time_point a_now)
		{
			std::vector<Entry>                                   held;
			std::vector<std::pair<std::uint32_t, std::uint16_t>> at;
			for (const auto quest : a_quests) {
				const auto id = quest->GetFormID();
				ForgetQuest(id);
				follower.SharedAgain(id, a_now);
				if (!SharedHere(quest)) {
					continue;  // a radiant job: from its run on
				}
				AddRead(quest, held);
				if (!host && Started(quest) && Current(quest) != 0) {
					at.emplace_back(id, Current(quest));
				}
			}
			view.AddBase(held);
			apart.Add(at, a_now);
			if (!std::exchange(planSaid, true)) {
				planOwed = versions.Ours();
			}
			askAgain = true;
			if (host && !sayWorld) {
				for (const auto quest : a_quests) {
					worldOwed.push_back(quest->GetFormID());
				}
			}
		}

		// A game that cannot keep a far friend's stage off our player shares no quest a mod adds: which of their stages move
		// someone is not known, and not known is not harmless. Looked up anew as a session begins (a_first), and again while a
		// script is not linked yet; our player is told once that is final, or has lasted.
		void LookAtGuard(bool a_first, Clock::time_point a_now)
		{
			const auto act = [&] {
				const auto news = modsGuard.News();
				if (!news) {
					return;
				}
				std::vector<RE::TESQuest*> apartBefore;
				for (const auto& known : catalog) {
					if (known.cls == Class::kOwn) {
						apartBefore.push_back(known.quest);
					}
				}
				Reclass();
				switch (*news) {
				case KeepRules::Guard::kWaits:
					logs::info("Quests: the quests mods add are each player's own here for now ({}): looked at again", modsGuard.Why());
					break;
				case KeepRules::Guard::kBroken:
					logs::warn("Quests: the quests mods add are each player's own here in this session, as a friend's stage of one could move our player ({})",
						modsGuard.Why());
					break;
				case KeepRules::Guard::kWhole:
					std::erase_if(apartBefore, [](RE::TESQuest* a_quest) {
						const auto cls = ClassOf(a_quest);
						return cls != Class::kShared && cls != Class::kRadiant;
					});
					if (!apartBefore.empty()) {
						logs::info("Quests: a friend's stage is kept off our player: {} quests mods add are the session's here from now on", apartBefore.size());
						SharedAgain(apartBefore, a_now);
					}
					break;
				}
			};
			act();  // what a stage not made has seen (MayTouch): its quest is caught up even when the guard is whole again now
			if (modsGuard.AskNow(Keeps::Looked(), a_now) || a_first) {
				Keeps::AfterLoad();
			}
			modsGuard.See(Keeps::Looked());
			act();
			if (modsGuard.TellPlayer()) {
				logs::warn("Quests: our player is told that the quests mods add are not shared ({})", modsGuard.Why());
				NoteThread();
				RE::SendHUDMessage::ShowHUDMessage(Text::Get("quest.mods_apart").c_str(), nullptr, false);
			}
		}
	}

	RewardRules::QuestHere QuestHere(std::uint32_t a_questId)
	{
		RewardRules::QuestHere out;
		const auto quest = QuestOf(a_questId);
		if (!quest || !SharedHere(quest)) {
			return out;
		}
		out.shared = true;
		out.ran = Started(quest) || Current(quest) != 0;
		out.stagesWaiting = maker.StagesPending(a_questId);
		out.lastMade = maker.LastStageMade(a_questId);
		return out;
	}

	bool SharesOnce(std::uint32_t a_questId)
	{
		const auto quest = QuestOf(a_questId);
		return quest && ClassOf(quest) == Class::kShared;
	}

	GiftRules::StageHere StageHere(std::uint32_t a_questId, std::uint16_t a_stage)
	{
		const auto quest = QuestOf(a_questId);
		if (!quest || ClassOf(quest) != Class::kShared) {
			return {};
		}
		return { .shared = true, .withheld = Withholds(a_questId, 0), .done = StageDone(quest, a_stage) };
	}

	bool StartUpStage(const RE::TESQuest* a_quest, std::uint16_t a_stage)
	{
		return std::ranges::any_of(Stages(a_quest), [&](const StageRead& a_read) { return a_read.index == a_stage && a_read.startUp; });
	}

	bool SetsOffAgain(RE::TESQuest* a_quest, std::uint16_t a_stage)
	{
		if (!a_quest || a_quest->IsEnabled() || !(a_quest->IsCompleted() || Failed(a_quest))) {
			return false;
		}
		const bool done = std::ranges::any_of(Stages(a_quest), [&](const StageRead& a_read) { return a_read.index == a_stage && a_read.done; });
		// its class by its record, not ClassOf: that one's list is written on the main thread at the first session
		return QuestRules::SetsOffAgain(QuestRules::STAGE_RULES, EditorId(a_quest), a_stage, { QuestRules::Classify(FactsOf(a_quest)) == Class::kShared, false, true, Current(a_quest), done });
	}

	bool LeftNothing(const RE::TESQuest* a_quest, std::uint16_t a_stage, std::string_view a_function, std::uint32_t a_from)
	{
		return a_quest && QuestRules::LeftNothing(EditorId(a_quest), a_stage, a_function, a_from, othersIn);
	}

	bool Done(std::string_view a_editorId, std::uint16_t a_stage) { return DoneHere(RE::TESForm::LookupByEditorID<RE::TESQuest>(a_editorId), a_stage); }

	bool AnyDone(std::string_view a_editorId, std::span<const std::uint16_t> a_stages)
	{
		const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_editorId);
		return std::ranges::any_of(a_stages, [&](std::uint16_t a_stage) { return DoneHere(quest, a_stage); });
	}

	bool AtOrPast(std::string_view a_editorId, std::uint16_t a_stage)
	{
		const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_editorId);
		return quest && a_stage != 0 && (Current(quest) >= a_stage || DoneHere(quest, a_stage));
	}

	bool OnlyItsPlayerBegins(const RE::TESQuest* a_quest) { return a_quest && QuestRules::OnlyItsPlayerBegins(FactsOf(a_quest)); }

	bool RunsWithNone(std::string_view a_editorId, std::span<const std::uint16_t> a_stages)
	{
		const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_editorId);
		return quest && Runs(quest) && !quest->IsCompleted() && std::ranges::none_of(a_stages, [&](std::uint16_t a_stage) { return StageDone(quest, a_stage); });
	}

	bool SharesQuest(std::uint32_t a_questId)
	{
		const auto quest = QuestOf(a_questId);
		return quest && SharedHere(quest);
	}

	std::optional<TwoStages> StagesHere(std::string_view a_editorId, std::uint16_t a_first, std::uint16_t a_second)
	{
		const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_editorId);
		if (!quest) {
			return std::nullopt;
		}
		return TwoStages{ Runs(quest), DoneHere(quest, a_first), DoneHere(quest, a_second), Current(quest) };
	}

	std::string EmptyRoles(std::string_view a_editorId)
	{
		const auto  quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_editorId);
		std::string out;
		for (const auto& record : quest ? RecordsOf(quest) : std::vector<QuestRunRules::AliasRecord>{}) {
			const bool empty = record.location ? LocationOf(quest, record.aliasId) == std::optional<RE::BGSLocation*>{ nullptr } : !quest->GetAliasedRef(record.aliasId);
			if (record.optional || !empty) {
				continue;
			}
			const auto alias = AliasOf(quest, record.aliasId);
			out += std::format("{}{} ({})", out.empty() ? "" : ", ", alias && !alias->aliasName.empty() ? alias->aliasName.c_str() : "?", record.aliasId);
		}
		return out.empty() ? "none" : out;
	}

	bool SetStageHere(std::string_view a_editorId, std::uint16_t a_stage) { return Run(std::format("setstage {} {}", a_editorId, a_stage)); }

	bool HearsOthers() { return !QuestRules::OfAWorldGone(AwaitsReset(), worldChanged); }

	bool HostsWorld() { return host && ourId != 0; }
	bool ResetDue() { return QuestRules::ResetDue(host, sayWorld, addsWorld); }
	bool AwaitsReset() { return QuestRules::AwaitsReset(host, sayWorld, addsWorld, resetsOut); }
	bool FriendNear(std::uint32_t a_playerId) { return NearLately(a_playerId); }

	bool Install()
	{
		if (installed) {
			return true;
		}
		const auto events = RE::ScriptEventSourceHolder::GetSingleton();
		if (!events) {
			logs::warn("Quests: the game's event source is not there; quests are not shared");
			return false;
		}
		events->AddEventSink<RE::TESQuestStageEvent>(&sink);
		events->AddEventSink<RE::TESQuestStartStopEvent>(&startStopSink);
		canFailObjective = FailObjectiveCommand();
		installed = true;
		logs::info("Quests: watching quest stages (stage events), starts and stops (events), objectives, ends and aliases (polled)");
		return true;
	}

	void Welcomed(std::uint32_t a_playerId, bool a_host, bool a_joins, bool a_back)
	{
		ourId = a_playerId;
		host = a_host;
		runsFrom = 0;
		view.ClearAll();
		Forget();
		if (a_host) {
			follower.Forsake();  // this game's world is the session's: its jobs are its own
		} else {
			follower.Arm(Clock::now());  // a job left from another session's run stops here unless a run claims it
		}
		Unpart();
		planHeard.clear();
		sayPlan = true;
		opening.Clear();
		askAgain = false;
		sayWorld = a_host;
		addsWorld = QuestRules::AddsWorld(a_host, a_joins, a_back, sessionWorld.Has());
		sessionWorld.Welcomed(addsWorld);
		if (addsWorld && !a_joins) {
			std::lock_guard lock{ queueLock };
			if (queueDropped != droppedAtLoss) {
				keeper.AnyStoppedMeanwhile();
			}
			logs::info("Quests: back in the session with the world it knows: what the others did meanwhile stands, and this world's quests are added to it");
		} else {
			keeper.Forsake();
		}
		resetsOut = 0;
		resetsHeard = 0;
		rebase = true;
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		CountPlay(now);
		const bool inWorld = LocalPlayer::InWorld();
		modsGuard.Tick(inWorld, now);
		if (!inWorld) {
			return;  // a loading screen, the main menu: the events wait in the queue (up to MAX_QUEUED)
		}
		friends.See(Near);
		Catalog();
		LookAtGuard(sayPlan, now);
		if (std::exchange(sayPlan, false)) {
			if (host) {
				modRules.Use(ModRulesFiles::Read(StageNumbers));
			}
			Reclass();
			planOwed.clear();  // in ours below
			if (modsGuard.Shares()) {  // ... or none of them is shared: another's is then the session's, or ours follow (SharedAgain)
				planSaid = true;
				for (auto& packet : Protocol::PlanBatches(versions.Ours())) {  // before anything of these quests
					a_send(std::move(packet));
				}
			}
			if (host && !modRules.All().empty()) {
				for (auto& packet : Protocol::RuleBatches(modRules.All())) {
					a_send(std::move(packet));
				}
			}
			if (host) {
				SaySideRows(a_send);
			}
			Part(versions.Heard(std::exchange(planHeard, {})));
		}
		if (host && ourId != 0 && sidesOn) {
			const bool found = *sidesOn && StepSideScan();
			if (found || *sidesOn != OneSideOn()) {  // the host changed it in the menu
				SaySideRows(a_send);
			}
		}
		for (auto& packet : Protocol::PlanBatches(std::exchange(planOwed, {}))) {
			a_send(std::move(packet));
		}
		for (const auto& plugin : std::exchange(partedPlugins, {})) {
			NoteThread();
			RE::SendHUDMessage::ShowHUDMessage(Text::Format("quest.other_version", { { "plugin", plugin } }).c_str(), nullptr, false);
		}
		if (std::exchange(rebase, false)) {
			Rebase(now);
		}
		if (resetsOut != 0 && now - resetSentAt >= ECHO_WAIT) {
			++counts.echoMissed;
			logs::warn("Quests: the server did not come back with this game's quest reset in {} s ({} out): other players' words are made "
					   "again from now (a word of the world before may get through)",
				ECHO_WAIT.count(), resetsOut);
			resetsOut = 0;
			if (!sayWorld) {
				worldChanged = false;  // (loaded again meanwhile: the reset for that goes out below)
			}
		}
		for (auto heard = std::exchange(resetsHeard, 0u); heard != 0; --heard) {
			// before any report of the new world: the server drops ours until it hears this once for each reset (two host
			// loads may come within one loading screen of ours)
			a_send(Protocol::Writer{ Protocol::MessageType::kQuestResetSeen }.Data());
			++counts.resetsSeen;
		}
		if (!host && ourId != 0) {
			const auto step = opening.See(WorldClock::InHelgen(), now);
			if (step == QuestRules::OpeningGate::Step::kIn) {
				logs::info("Quests: our player is in the Helgen opening: nothing of the session's quests is made here until they are out");
			} else if (step == QuestRules::OpeningGate::Step::kOut) {
				logs::info("Quests: our player is out of the Helgen opening: the session's quests from now on");
				askAgain = true;
			}
			if (step != QuestRules::OpeningGate::Step::kNone) {
				Forget();  // heard before it, or done in it: this game's own past
				rebase = true;
				follower.Arm(now);
			}
			if (opening.Holds()) {
				TakeAsPast();
				return;
			}
			if (std::exchange(rebase, false)) {
				Rebase(now);
			}
		}
		if (std::exchange(askAgain, false)) {
			a_send(Protocol::Writer{ Protocol::MessageType::kAskQuests }.Data());
			++counts.asks;
			logs::info("Quests: asked the session for its quests again (a load, or what mods add is shared here now)");
		}
		if (std::exchange(sayWorld, false)) {
			if (!addsWorld) {
				a_send(Protocol::Encode(Protocol::QuestReset{}, false));
				++resetsOut;
				Guards::ResetSent();
				sessionWorld.ResetSent();
				resetSentAt = now;
			} else {
				worldChanged = false;  // the session's world is this one
				sessionWorld.Added();
			}
			SaySides(a_send, now);  // before anything of this world
			// the runs first (each shared quest and radiant job that runs, with its aliases' references), then the stages
			std::vector<Entry> none;
			std::size_t        runs = 0;
			// back in the session: the jobs that ended here meanwhile are over for it too, before one begun since is said
			for (const auto& over : keeper.OverMeanwhile([](std::uint32_t a_id) {
					 const auto quest = QuestOf(a_id);
					 return quest && quest->IsEnabled();
				 })) {
				ForgetQuest(over.questId);
				SendRun(a_send, over);
				logs::info("Quests: {} ended here while the connection was lost: run {} of the session's is over", QuestName(over.questId), over.run);
			}
			for (const auto& known : catalog) {
				if ((known.cls == Class::kShared || known.cls == Class::kRadiant) && known.quest->IsEnabled() && !FormIds::IsRuntime(known.quest->GetFormID())) {
					BeginRun(a_send, known.quest, known.cls, false, now, none);
					++runs;
				}
			}
			keeper.Said();
			const auto world = World();
			for (auto& packet : Protocol::Batches(world, Protocol::MessageType::kQuestWorld)) {
				a_send(std::move(packet));
			}
			QuestGifts::SayWorld(a_send);  // ... and what their objects gave
			++counts.snapshots;
			counts.snapshotEntries += world.size();
			counts.snapshotEnded = endedSaid;
			logs::info("Quests: said this world's quests to the session as the host's ({} runs, {} entries, {} of the quests ended here{})", runs, world.size(),
				endedSaid, endedSkipped ? "; ended quests not said: the done bit is not trusted, so their stages between would be skipped" : "");
		}

		for (const auto& over : keeper.Owed()) {
			SendRun(a_send, over);
		}
		SayWorldOwed(a_send, now);

		std::vector<Entry> news;
		// a friend's game: a quest its player starts is asked of the host's before its first stage is said, or that stage would
		// start it there with the host's own picks
		const auto startsHere = [](RE::TESQuest* a_quest) { return !host && a_quest && a_quest->IsEnabled() && StartUnderWay(a_quest) && !follower.PhaseOf(a_quest->GetFormID()); };
		for (const auto held = std::exchange(heldStages, {}); const auto& entry : held) {
			if (startsHere(QuestOf(entry.questId)) || sides.Waits(entry.questId)) {
				heldStages.push_back(entry);
				continue;
			}
			OfferStage(entry, now, news);
		}
		// the events first: a stage is done before its event is sent, so a side said now is that of every stage said below
		auto fresh = TakeQueue();
		for (const auto& event : fresh) {
			if (event.kind == StageEvent::kStage) {
				seen[event.quest].insert(event.stage);  // done, though its event may wait below: the side is read from it
			}
		}
		SaySides(a_send, now);
		for (const auto& event : HoldForSides(std::move(fresh))) {
			++counts.events;
			const auto quest = QuestOf(event.quest);
			if (event.kind == StageEvent::kStage) {
				QuestGifts::StageHad(event.quest, event.stage);  // whoever set it here: a friend at the object as our player is, too
			}
			if (event.kind == StageEvent::kStart) {
				// the host's game: a shared quest or a radiant job begun here is a run of the session's
				if (host && quest && !FormIds::IsRuntime(event.quest)) {
					const auto cls = ClassOf(quest);
					if ((cls == Class::kShared || cls == Class::kRadiant) && !keeper.Begins(event.quest)) {
						// begun already while its start was under way (the snapshot, or the catch-up below): the same start
						++counts.startsBegun;
					} else if (cls == Class::kShared || cls == Class::kRadiant) {
						BeginRun(a_send, quest, cls, true, now, news);
						logs::info("Quests: {} started here: run {} of the session's{}", QuestName(event.quest), keeper.RunOf(event.quest),
							cls == Class::kRadiant ? " (a radiant job: every game does this one, with this game's targets)" : "");
					}
				} else if (!host) {
					// restartOpen still has a quest Reopen started: this queue is read before Reopen sees it run
					const bool ask = QuestRunRules::OursToAsk(follower.PhaseOf(event.quest), restartOpen.contains(event.quest));
					follower.StartedHere(event.quest);  // one this game started on its own is its own (not left over)
					if (ask && quest) {
						AskHost(a_send, quest, now);
					}
				}
				Unpark(event.quest, now);
				continue;
			}
			if (event.kind == StageEvent::kStop) {
				seen.erase(event.quest);  // a run's stages end with it: a radiant job started again sets them anew
				wentOff.Touched(event.quest);
				if (host) {
					friendStarts.Over(event.quest);
					// a radiant job's stop is said once its stages (this batch's, and any the engine reports just after) and
					// its end are said: StopsDue, below
					if (keeper.Stopped(event.quest, now)) {
						++counts.stopsHeld;
					}
				} else if (const auto asked = friendAsks.Stopped(event.quest)) {
					Protocol::QuestRun run;
					run.questId = event.quest;
					run.run = *asked;
					run.flags = Protocol::QuestRun::kStopped;
					a_send(Protocol::Encode(run, Protocol::MessageType::kFriendRun));
					(void)follower.StoppedHere(event.quest);
				} else if (follower.StoppedHere(event.quest)) {
					logs::info("Quests: {} stopped here by its own scripts while it ran for a run of the host's (run {}): nothing of it left to stop here",
						QuestName(event.quest), follower.RunOf(event.quest));
				}
				continue;
			}
			seen[event.quest].insert(event.stage);
			wentOff.Touched(event.quest);
			maker.Done(event.quest, event.stage, now);
			Unpark(event.quest, now);
			if (quest && SharedHere(quest)) {
				if (host && ClassOf(quest) == Class::kShared && keeper.StageWaits(event.quest, quest->IsEnabled())) {
					// its start-up stage, set before the engine says the start: said after the run's start word (BeginRun)
					++counts.stagesWaited;
					continue;
				}
				if (startsHere(quest) && heldStages.size() < MAX_HELD) {
					heldStages.push_back(Entry{ event.quest, Entry::kStage, event.stage, 0 });
					continue;
				}
				OfferStage(Entry{ event.quest, Entry::kStage, event.stage, 0 }, now, news);
			}
		}

		// The runs: the host's game says its quests' aliases when first read and when they change; a friend's starts or
		// adopts the host's runs, forces their references, and stops a radiant job the host's stopped.
		CheckLocations(now);
		RestoreSettled(now);
		if (host) {
			if (now >= nextPoll) {
				// a shared quest or radiant job that runs with no run: its start event was not heard (Keeper::Unbegun); begun
				// now as the event would have (a late event of the same start then begins nothing: Keeper::Begins)
				for (const auto& known : catalog) {
					if ((known.cls == Class::kShared || known.cls == Class::kRadiant) && !FormIds::IsRuntime(known.quest->GetFormID()) &&
						!sides.Waits(known.quest->GetFormID()) && keeper.Unbegun(known.quest->GetFormID(), Running(known.quest))) {
						BeginRun(a_send, known.quest, known.cls, true, now, news);
						++counts.runsCaught;
						logs::info("Quests: {} runs here with no start of it heard (its start event did not come): run {} of the session's from now",
							QuestName(known.quest->GetFormID()), keeper.RunOf(known.quest->GetFormID()));
					}
				}
				for (const auto id : keeper.LiveQuests()) {
					const auto quest = QuestOf(id);
					if (quest && Running(quest)) {
						if (auto filled = keeper.Read(id, ReadFills(quest), now)) {
							SendRun(a_send, *filled);
						}
					}
				}
			}
		} else {
			for (const auto id : follower.Quests()) {
				const auto quest = QuestOf(id);
				if (sides.Waits(id)) {
					continue;  // whether it is run here at all is not known yet
				}
				switch (follower.Due(id, HereRun(quest, Near(runsFrom)), now, maker.Has(id))) {
				case QuestRunRules::Act::kStart:
					StartForRun(quest, now);
					break;
				case QuestRunRules::Act::kHeldFar:
					++counts.startsHeldFar;
					logs::info("Quests: {}: the host's run {} is not started here yet: its start-up stage {} and player {} was not near ours as the run "
							   "came; started if they come near, given up after {} s (its stages wait with it)",
						QuestName(id), follower.RunOf(id), quest ? StartUpEffectOf(quest) : "moves the player"sv, runsFrom,
						QuestRunRules::START_FAR_WAIT.count());
					break;
				case QuestRunRules::Act::kFarGiveUp:
					++counts.startsFarGaveUp;
					logs::info("Quests: {}: the host's run {} given up here: player {} was not near ours for {} s, so its start-up stage ({}) is not run here; "
							   "its stages are judged as they come, and it is started still if they come near while it is on",
						QuestName(id), follower.RunOf(id), runsFrom, QuestRunRules::START_FAR_WAIT.count(), quest ? StartUpEffectOf(quest) : "moves the player"sv);
					break;
				case QuestRunRules::Act::kStarted:
					RestoreRecords(id);
					restartOpen.erase(id);
					logs::info("Quests: {} runs here as the host's run {}", QuestName(id), follower.RunOf(id));
					if (follower.TakeLate(id)) {
						Rewant(id, now);
					}
					break;
				case QuestRunRules::Act::kAdopt:
					{
						lastRun = std::format("{} run {}", QuestName(id), follower.RunOf(id));
						if (friendAsks.TakeAdopted(id)) {
							// ours, asked of the host: what our player did in it before it was the session's is said now
							if (const auto it = seen.find(id); it != seen.end()) {
								std::vector<std::uint16_t> stages(it->second.begin(), it->second.end());
								std::ranges::sort(stages);
								for (const auto s : stages) {
									OfferStage(Entry{ id, Entry::kStage, s, 0 }, now, news);
								}
							}
						}
						logs::info("Quests: {} ran here already: it is the host's run {} now, with the host's references", QuestName(id), follower.RunOf(id));
						// a location is given only at a start: a quest that runs here with another location than the host's is
						// stopped and started again for the run, a shared one only while nothing was done in it here
						const auto fills = follower.Fills(id);
						if (fills && RestartForLocations(quest, QuestRunRules::Against(*fills, ReadFills(quest)).locs, now)) {
							break;
						}
						if (follower.TakeLate(id)) {
							Rewant(id, now);
						}
						break;
					}
				case QuestRunRules::Act::kGiveUp:
					RestoreRecords(id);
					logs::warn("Quests: {}: the host's run {} {} within {} s; {}", QuestName(id), follower.RunOf(id),
						follower.Fills(id) ? "did not start here" : "said no references",
						std::chrono::duration_cast<std::chrono::seconds>(QuestRunRules::START_WAIT).count(),
						quest && ClassOf(quest) == Class::kRadiant ? "the radiant job is not this game's: its stages are dropped" : "its stages are made here as they come");
					break;
				case QuestRunRules::Act::kStop:
					// what the session said of the run was made first (or STOP_WAIT passed): its word goes with it now
					if (quest && Run(std::format("stopquest {}", EditorId(quest)))) {
						++counts.stopsMade;
						logs::info("Quests: stopped {} here (the host's run {} of the radiant job is over; its last word made here first: {} left)", QuestName(id),
							follower.RunOf(id), maker.Has(id) ? "some" : "none");
					}
					ForgetQuest(id);
					break;
				case QuestRunRules::Act::kEnd:
					++counts.endedHere;
					logs::info("Quests: {} stopped here on its own at its end (the host's run {} of the radiant job is over too)", QuestName(id), follower.RunOf(id));
					ForgetQuest(id);
					break;
				case QuestRunRules::Act::kStopOld:
					if (quest && Run(std::format("stopquest {}", EditorId(quest)))) {
						++counts.stopsOld;
						logs::info("Quests: stopped {} here: its earlier run was still ending here, and the host's run {} starts it again", QuestName(id),
							follower.RunOf(id));
					}
					break;
				case QuestRunRules::Act::kNothing:
					break;
				}
				if (quest && Running(quest) && follower.ForceDue(id, now)) {
					ForceFills(quest);
				}
			}
			StopOrphans(now);
		}
		Reopen(!host, now);
		if (now >= nextPoll) {
			nextPoll = now + POLL_EVERY;
			for (const auto& entry : Polled()) {
				if (TellsBranch(entry, false) && ApartSay(entry.questId, now) == QuestRules::Apart::Say::kReport && view.Offer(entry)) {
					news.push_back(entry);
				}
			}
			NoteRan();
		}
		std::vector<Entry> worldAgain;
		for (auto it = again.begin(); it != again.end();) {
			if (it->due <= now) {
				(it->world ? worldAgain : news).push_back(it->entry);
				it = again.erase(it);
			} else {
				++it;
			}
		}
		// the radiant jobs whose stop is due: each after the stages so far and its end (EndRun says them first)
		if (host) {
			for (const auto& stop : keeper.StopsDue(now)) {
				EndRun(a_send, stop, now, news);
			}
		}
		Flush(a_send, news);
		Flush(a_send, worldAgain, Protocol::MessageType::kQuestWorld);
		StepSideNotices(a_send);

		// The session's word, made where this game is behind.
		const bool busy = PlayerBusy(now);
		if (host) {
			StartForFriend(a_send, busy, now);
		}
		for (int i = 0; i < STEPS_PER_FRAME && !busy && !busyWatch.AwaitsHolder(); ++i) {
			const auto step = maker.Next(now, Look);
			if (!step) {
				break;
			}
			if (step->want.entry.kind == Entry::kStage && QuestRules::LeavesOwed(step->verdict)) {
				PayOwed(step->want.entry, step->want.reporter, now);
			}
			const auto word = step->want.entry.kind == Entry::kStage ? GiftRules::WordOf(step->verdict) : GiftRules::Word::kNothing;
			if (word == GiftRules::Word::kHad && step->verdict == QuestRules::Verdict::kMake) {
				QuestGifts::BeforeStage(step->want.entry.questId, step->want.entry.index);
			}
			switch (step->verdict) {
			case QuestRules::Verdict::kMake:
				if (step->release == QuestRules::Maker::Release::kEnds) {
					logs::info("Quests: {} stage {} ends what holds our player since an earlier stage of it, and they still cannot move: it is made here",
						QuestName(step->want.entry.questId), step->want.entry.index);
				}
				if (const auto quest = QuestOf(step->want.entry.questId)) {
					HandOver(quest, step->want.entry, step->want.reporter, now);
				}
				Make(step->want.entry, step->want.reporter, step->want.nearAtStep, step->want.came);
				break;
			case QuestRules::Verdict::kHas:
				++counts.has;
				break;
			case QuestRules::Verdict::kMissing:
				++counts.missing;
				break;
			case QuestRules::Verdict::kNotHere:
				++counts.notHere;
				break;
			case QuestRules::Verdict::kOwn:
				++counts.own;
				break;
			case QuestRules::Verdict::kFarPast:
				++counts.farPast;
				if (step->release != QuestRules::Maker::Release::kNone) {
					const bool left = step->release == QuestRules::Maker::Release::kLeft;
					const bool begins = step->release == QuestRules::Maker::Release::kBegins;
					const bool notBegun = step->release == QuestRules::Maker::Release::kNotBegun;
					const bool outside = step->release == QuestRules::Maker::Release::kOutOfRoom;
					++(left ? counts.farLeft : begins || notBegun || outside ? counts.farBegins : counts.farWaited);
					logs::info("Quests: {} stage {} (it {}) given up here: {} {}; it is not made, the quest's later stages go on",
						QuestName(step->want.entry.questId), step->want.entry.index, EffectOf(step->want.entry),
						step->want.reporter == 0 ? "the session, which has it,"s : std::format("player {} who set it", step->want.reporter),
						left ? "left the session"s :
						begins ? "was not near ours then, and it begins a scene that is not played late"s :
						notBegun ? "is past a scene that never began here, which it ends"s :
						outside ? "is in the room it shuts, and our player is not: their own walk in sets it"s :
						step->want.quiet != Clock::time_point{} ? "was not near ours, and our player can move without it"s :
							   std::format("was not near ours for {} s", QuestRules::FAR_WAIT.count()));
				}
				break;
			case QuestRules::Verdict::kPassed:
				++counts.passed;
				break;
			case QuestRules::Verdict::kNotStarted:
				++counts.notStarted;
				break;
			case QuestRules::Verdict::kStopped:
				if (counts.stopped++ == 0) {
					logs::info("Quests: the session's word on {} is not made: this game stopped that quest part way without ending it (another "
							   "branch, or its own stop), and a stage made would start it again",
						QuestName(step->want.entry.questId));
				}
				break;
			case QuestRules::Verdict::kParked:
				if (counts.parked++ == 0) {
					logs::info("Quests: the session's word on {} (ended in the host's world) waits until it starts here; this game never started it", QuestName(step->want.entry.questId));
				}
				break;
			case QuestRules::Verdict::kFar:
			case QuestRules::Verdict::kHold:
				break;
			}
			if (word == GiftRules::Word::kHad) {
				QuestGifts::StageHad(step->want.entry.questId, step->want.entry.index);
			} else if (word == GiftRules::Word::kPassed) {
				QuestGifts::StagePassed(step->want.entry.questId, step->want.entry.index);
			}
		}
		if (!host && !busy) {
			StepStory(now);
			StepOffers(now);
		}
		StepWords(now);
		StepSwitches(now);
		StepBranches(now);
		BeastBlood::Tick();
		StepHanded(now);
		for (const auto& held : maker.TakeHeld()) {
			++counts.farHeld;
			if (held.behind) {
				logs::info("Quests: {} {} held here, as our player is in a scene of the quest's own before it: made once the scene has ended, or their quest "
						   "has not moved on for long enough",
					QuestName(held.entry.questId), held.entry.kind == Entry::kStage ? std::format("stage {}", held.entry.index) : "end"s);
				continue;
			}
			if (held.quiet != Clock::time_point{}) {
				logs::info("Quests: {} stage {} (it {}) held here, as what it ends was begun here: made if our player still cannot move once their own quest "
						   "has not moved on for long enough, or soon if they can and the friend is near",
					QuestName(held.entry.questId), held.entry.index, EffectOf(held.entry));
				continue;
			}
			logs::info("Quests: {} stage {} (it {}) held here: player {} who set it was not near ours then; made if they come near, given up "
					   "if they leave or after {} s (the quest's later stages wait behind it)",
				QuestName(held.entry.questId), held.entry.index, EffectOf(held.entry), held.reporter, QuestRules::FAR_WAIT.count());
		}
		// What was made, read again: the console runs a command it could not compile without a word.
		for (auto it = checks.begin(); it != checks.end();) {
			if (it->due > now) {
				++it;
				continue;
			}
			const auto here = Look(it->entry, 0);
			if (here.exists && !here.has) {
				lastUnmade = it->entry.kind == Entry::kObjective ? std::format("{} objective {}", QuestName(it->entry.questId), it->entry.index)
				                                                 : std::format("{} completed", QuestName(it->entry.questId));
				if (counts.unmade++ < 20) {
					logs::warn("Quests: made {} here, but the game does not read it so {} s later (the console could not compile the command, "
							   "or the game would not take it)",
						lastUnmade, std::chrono::duration_cast<std::chrono::seconds>(CHECK_AFTER).count());
				}
			}
			it = checks.erase(it);
		}
		if (const auto moved = guard.Check(PlaceOf(Player()), now)) {
			lastMoved = std::format("{} {}", QuestName(moved->questId), moved->index);
			counts.moved = guard.Moves();
			logs::warn("Quests: our player moved (another place, or {:.0f} u) within {} s of making {} stage {} here: the stage may move the player "
					   "(a row for QuestRules::STAGE_RULES), or our player took a load door at that moment",
				QuestRules::MOVE_FAR, QuestRules::MOVE_WATCH.count(), QuestName(moved->questId), moved->index);
		}
	}

	void Heard(const Protocol::QuestBatch& a_batch)
	{
		const auto now = Clock::now();
		const bool ours = a_batch.playerId != 0 && a_batch.playerId == ourId;
		if (!ours && AwaitsReset()) {
			// the host's game, between its new world (a load) and the server's answer to its reset: a word of the world
			// before, passed on before the server had the reset; the new world is the session's, the word is not made
			if (counts.beforeReset == 0) {
				logs::info("Quests: a word of the world before this game's load came after it ({} entries from player {}): not made; the loaded world is the session's",
					a_batch.entries.size(), a_batch.playerId);
			}
			counts.beforeReset += a_batch.entries.size();
			return;
		}
		CountPlay(now);
		if (opening.Holds()) {
			counts.inOpening += a_batch.entries.size();
			return;  // asked for again once out of it
		}
		// near as the word came, for a stage that moves the player (QuestRules::NEAR_LATELY)
		const bool nearAtStep = !ours && a_batch.playerId != 0 && NearLately(a_batch.playerId);
		for (const auto& entry : a_batch.entries) {
			if (entry.questId == 0 || (host && a_batch.playerId == 0 && keeper.OfARunOver(entry.questId))) {
				continue;  // ... or what the session still holds of a job that ended here while the connection was lost
			}
			if (const auto quest = entry.kind == Entry::kStage ? QuestOf(entry.questId) : nullptr) {
				std::lock_guard guard{ branchLock };
				branches.Said(EditorId(quest), entry.index);
			}
			if (!view.Heard(entry, ours)) {
				continue;
			}
			++counts.heard;
			if (const auto quest = entry.kind == Entry::kStage ? QuestOf(entry.questId) : nullptr) {
				Awaited::Heard(EditorId(quest), entry.index, a_batch.playerId, ours);
			}
			if (ours) {
				continue;  // our own report, now the session's: this game has it
			}
			if (entry.kind == Entry::kStage) {
				Crossings::Heard(entry.questId, entry.index, a_batch.playerId);
			}
			maker.Add(entry, a_batch.playerId, now, nearAtStep);
		}
	}

	void PlayerJoined(std::uint32_t a_playerId)
	{
		if (a_playerId != 0 && a_playerId != ourId) {
			friends.Join(a_playerId);
			othersIn = friends.Any();
		}
	}

	void PlayerLeft(std::uint32_t a_playerId)
	{
		friends.Leave(a_playerId);
		othersIn = friends.Any();
		maker.Left(a_playerId);  // the stages held for them are given up (their quests' later stages go on)
	}

	void Answered(const Protocol::QuestBatch& a_batch)
	{
		const auto now = Clock::now();
		for (const auto& entry : a_batch.entries) {
			const auto mine = view.Answered(entry);
			++counts.answered;
			if (entry.value == Entry::kBusy) {
				++counts.busy;
				// sent again as this game reads it then (an objective's state may have moved on); one of the host's
				// snapshot was never offered (not out), and goes again all the same
				auto resend = entry;
				resend.value = 0;
				resend.stage = 0;
				if (resend.kind == Entry::kObjective) {
					const auto quest = QuestOf(resend.questId);
					resend.value = quest ? ObjectiveState(quest, resend.index) : 0;
					resend.stage = quest ? Current(quest) : 0;
					if (resend.value == 0) {
						continue;
					}
				}
				if (!mine) {
					view.MarkOut(resend);
					again.push_back({ resend, now + QuestRules::AGAIN_AFTER, host });  // the host's world: said again as its world
				} else if (view.Offer(resend)) {
					again.push_back({ resend, now + QuestRules::AGAIN_AFTER });
				}
			} else if (entry.value == Entry::kRefused || entry.value == Entry::kFull) {
				if (counts.refused++ == 0) {
					logs::info("Quests: the session did not take our report on {} ({}); it stays this game's own and is not offered again", QuestName(entry.questId),
						entry.value == Entry::kFull ? "its book is full" : "refused");
				}
			}
		}
	}

	void ResetEchoed()
	{
		sessionWorld.ResetBack();
		if (resetsOut != 0 && --resetsOut == 0 && !sayWorld) {
			worldChanged = false;  // the session knows this world (sayWorld: loaded again meanwhile, and not said yet)
		}
	}

	void HostReset(std::uint32_t a_hostId)
	{
		++counts.resets;
		++resetsHeard;  // said in the next frame, before any report of the new world
		view.Clear();
		// our reports of the world before: the server drops those it hears now unanswered, and the answers to the ones it
		// handled before came ahead of the reset. Out, one would take a later report's answer; sent again (busy), one
		// would cross into the new world.
		const auto outDropped = view.DropOut();
		const auto againDropped = again.size();
		again.clear();
		counts.reportsDropped += outDropped + againDropped;
		maker.Clear();
		checks.clear();
		wordsLost.clear();
		owedSwitches.clear();
		PartBranches();
		owedWords.clear();
		// the host's runs come again with its world; a radiant job this game ran for a run the new world does not have is
		// stopped here once the runs had START_WAIT to come (StopOrphans)
		follower.Clear();
		if (!host) {
			follower.Arm(Clock::now());
		}
		RestoreRecords();
		rebase = true;  // what this game holds now is its own past: the host's world comes next
		logs::info("Quests: the host's world is new (player {} loaded a save or came in): its quests follow ({} job(s) this game ran for its runs wait for "
				   "a run of the new world; {} report(s) of ours out and {} to send again dropped: they were of the world before)",
			a_hostId, follower.Candidates(), outDropped, againDropped);
	}

	void HeardPlan(const Protocol::QuestPlan& a_plan)
	{
		if (catalog.empty() || sayPlan) {
			// the session's comes with the welcome, before this game has read its own quests: judged with ours in the next frame
			planHeard.insert(planHeard.end(), a_plan.entries.begin(), a_plan.entries.end());
			return;
		}
		Part(versions.Heard(a_plan.entries));
	}

	void HeardRules(const Protocol::QuestRuleSet& a_rules)
	{
		if (host) {
			return;
		}
		auto all = a_rules.first ? std::vector<Protocol::QuestRule>{} : modRules.All();
		if (all.size() + a_rules.rules.size() > Protocol::MAX_SESSION_QUEST_RULES) {
			return;
		}
		all.insert(all.end(), a_rules.rules.begin(), a_rules.rules.end());
		modRules.Use(std::move(all));
		logs::info("Quests: the host's rules files have {} rule(s) for quests of this game", modRules.All().size());
		Reclass();
	}

	void Alone()
	{
		if (!LocalPlayer::InWorld()) {
			return;
		}
		if (!restartOpen.empty()) {
			Reopen(false, Clock::now());
		}
		TakeAsPast();  // or a long time away fills the queue, and which jobs went on is not known
		StepBranches(Clock::now());  // an answer the session left out here and never gave
	}

	void Clear()
	{
		if (host) {
			keeper.Lost();  // the session goes on with its runs: this game may be back
			std::lock_guard lock{ queueLock };
			droppedAtLoss = queueDropped;
		}
		ourId = 0;
		host = false;
		runsFrom = 0;
		view.ClearAll();
		friends.Clear();  // and the play counted: the time at the main menu is no wait of the next session's
		othersIn = false;
		Forget();
		opening.Clear();
		busyWatch.Clear();
		busyHolds = false;
		askAgain = false;
		Unpart();
		planHeard.clear();
		sayPlan = false;
		sayWorld = false;
		rebase = false;
	}
}
