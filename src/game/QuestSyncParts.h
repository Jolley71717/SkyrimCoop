#pragma once

#include "Protocol.h"
#include "game/BranchRules.h"
#include "game/BusyRules.h"
#include "game/KeepRules.h"
#include "game/ModRules.h"
#include "game/PlanRules.h"
#include "game/QuestRules.h"
#include "game/QuestRunRules.h"
#include "game/SideRows.h"
#include "game/StoryLives.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// What the files of QuestSync share among themselves, and nobody else: another module asks QuestSync.h. What only one of
// them uses stays in that one.
namespace QuestSync
{
	inline namespace Parts
	{
		using Clock = std::chrono::steady_clock;
		using Entry = Protocol::QuestEntry;
		using QuestRules::Class;
		using Fill = Protocol::AliasFill;

		// A stage event, or a quest's start or stop, the sinks queued (one queue: read on the next frame in the order
		// the game sent them).
		struct StageEvent
		{
			enum Kind : std::uint8_t
			{
				kStage,
				kStart,
				kStop,
			};
			RE::FormID    quest = 0;
			std::uint16_t stage = 0;
			Kind          kind = kStage;
		};

		constexpr std::size_t   MAX_QUEUED = 1024;

		// Every quest of the game, judged once by its record (QuestRules::Classify), built on the first frame in the world.
		struct Known
		{
			RE::TESQuest* quest = nullptr;
			Class         cls = Class::kUntyped;     // as it counts now (Reclass)
			Class         record = Class::kUntyped;  // as its record has it
		};

		struct Again
		{
			Entry             entry;
			Clock::time_point due;
			bool              world = false;  // of the host's world (its snapshot): sent again as kQuestWorld
		};

		constexpr std::size_t MAX_HELD = 1024;
		// Things made here by the console, read again a moment later: one the game does not read so did not take.
		struct Check
		{
			Entry             entry;
			Clock::time_point due;
		};

		constexpr auto       CHECK_AFTER = std::chrono::seconds{ 2 };

		// Words of power a stage dropped here owes our player, until the game reads them unlocked (QuestRules::NextWordStep).
		struct OwedWord
		{
			std::uint32_t     form = 0;
			std::string       word;   // its record's property, for the log
			std::string       quest;
			std::uint16_t     stage = 0;
			Clock::time_point since{};
			bool              taught = false;    // Game.TeachWord asked
			bool              unlocked = false;  // Game.UnlockWord asked
			bool              unlock = true;     // ... is owed too
			bool              talk = false;      // a friend was taught it in a talk (TeachWord), no stage left out here
		};

		// Things in the world a stage dropped here would have switched, until the game has them so.
		struct OwedSwitch
		{
			QuestRules::StageSwitch row;
			std::uint32_t           quest = 0;
			Clock::time_point       since{};
			bool                    asked = false;
		};

		// A thing an object of a quest gives, given to our player as the quest was made here to its end (HANDED_THINGS).
		struct Handed
		{
			std::uint32_t        quest = 0;
			std::uint32_t        alias = 0;
			RE::TESBoundObject*  base = nullptr;
			Clock::time_point    since;
			bool                 done = false;  // they have it, or it was given up: kept, so it is given once
			bool                 kind = false;  // the alias held a stand-in (QuestRules::HandOf): one of its kind, at once
		};

		constexpr auto       POLL_EVERY = std::chrono::seconds{ 1 };

		struct FriendCounts
		{
			std::uint64_t asked = 0, taken = 0, refused = 0, started = 0, turnedDown = 0;
		};

		struct Counts
		{
			std::uint64_t events = 0;      // stage events queued by the sink
			std::uint64_t sent = 0;        // entries reported
			std::uint64_t heard = 0;       // entries of the session's word new to this game
			std::uint64_t made = 0;        // ... made here (a console command run)
			std::uint64_t has = 0;         // ... this game had already
			std::uint64_t missing = 0;     // ... about a quest this game lacks
			std::uint64_t notHere = 0;     // ... about a quest this game's record does not share
			std::uint64_t own = 0;         // ... a stage the rules keep each game's own
			std::uint64_t busyWaits = 0;   // times what the session said waited for our player's talk or scene
			std::uint64_t inOpening = 0;   // entries heard in the Helgen opening: let go, asked for again once out of it
			std::uint64_t farPast = 0;     // ... a stage that moves the player, said as the session's past: not made
			std::uint64_t farHeld = 0;     // ... said by a friend not near at its step: held (each once)
			std::uint64_t farLeft = 0;     // ... held, and given up when that friend left (counted in farPast too)
			std::uint64_t farWaited = 0;   // ... held, and given up after FAR_WAIT (counted in farPast too)
			std::uint64_t farBegins = 0;   // ... never held, as it begins a scene, or ends one not begun here (counted in farPast too)
			std::uint64_t startsHeldFar = 0;    // runs whose start here waited: start-up stage moves the player, host far
			std::uint64_t startsFarGaveUp = 0;  // ... given up after START_FAR_WAIT with the host still far
			std::uint64_t owedSwitches = 0;  // things switched here for a stage not made here (STAGE_SWITCHES)
			std::uint64_t owedWords = 0;    // words of power taught here for a stage not made here (STAGE_OWED)
			std::uint64_t owedStarts = 0;   // next quests started here for one
			std::uint64_t owedRefused = 0;  // ... the game would not start
			std::uint64_t offersBegun = 0;    // offers of the story begun here, as the game had not (OfferStarter)
			std::uint64_t offersRefused = 0;  // ... the game would not start
			std::uint64_t handed = 0;       // things an object gives, given to our player as its quest ended here (HANDED_THINGS)
			std::uint64_t handedLate = 0;   // ... not come by the script engine in OWED_WAIT, or a stand-in: one of the kind given
			std::uint64_t handedNot = 0;    // ... not there to give
			std::uint64_t passed = 0;      // ... a stage below the current one of a quest started here: not set again
			std::uint64_t notStarted = 0;  // ... an objective or end of a quest not started here
			std::uint64_t stopped = 0;     // ... of a quest this game stopped part way without ending: not started again
			std::uint64_t parked = 0;      // ... the session's past on a quest it ended and this game never started: put aside
			std::uint64_t parkedQuests = 0;  // quests started here whose word put aside was given back to be made (Unpark)
			std::uint64_t failedKept = 0;  // ... an objective failed this game has no command for, or a quest failed that completed here: not made
			std::uint64_t failedMade = 0;  // ... a quest failed: made by SetFailed's steps (its stages did not fail it here)
			std::uint64_t answered = 0;    // our entries the server answered (not news)
			std::uint64_t busy = 0;        // ... of them busy: sent again
			std::uint64_t refused = 0;     // ... refused or full: kept as this game's own, not offered again
			std::uint64_t asks = 0;        // the session's word asked for again (a load)
			std::uint64_t resets = 0;      // the host's world new (heard)
			std::uint64_t rebases = 0;     // this game's quests taken as its base (a welcome, a reset, a load)
			std::uint64_t beforeReset = 0; // the host's game: other players' words heard between its reset and the server's answer: not made
			std::uint64_t resetsSeen = 0;  // a friend's game: the host's resets it said it heard
			std::uint64_t reportsDropped = 0;  // ... its reports out or to send again at the host's reset (of the world before)
			std::uint64_t echoMissed = 0;  // the host's game: resets the server did not come back with in ECHO_WAIT
			std::uint64_t snapshots = 0;   // our world said, as the host
			std::uint64_t snapshotEntries = 0;
			std::uint64_t snapshotEnded = 0;  // ... of its quests, ended ones (EachEnded), in the last snapshot
			std::uint64_t apartStages = 0; // our stages of a quest apart from the session: this game's own
			std::uint64_t moved = 0;       // stages made here that moved our player (MoveGuard)
			std::uint64_t unmade = 0;      // objectives and ends made here that did not read so after CHECK_AFTER
			std::uint64_t noRun = 0;       // console commands the game made no script for
			// Runs (QuestRunRules.h)
			std::uint64_t runsSent = 0;      // the host's game: run words sent (a start, its fills, a radiant job's stop)
			std::uint64_t runsHeard = 0;     // a friend's game: run words heard
			std::uint64_t forced = 0;        // references forced into an alias here (a quest running as the session's run)
			std::uint64_t forcedAtStart = 0; // reference aliases a quest started here for its run filled with the host's reference
			std::uint64_t locsAtStart = 0;   // location aliases ... filled with the host's location
			std::uint64_t ownAtStart = 0;    // ... left to this game's own pick (a created actor, a form not loaded or lacking)
			std::uint64_t startFailed = 0;   // starts for a run the game would not make
			std::uint64_t cannotStart = 0;   // starts for a run not tried: an alias only the Story Manager's event fills had nothing forced
			std::uint64_t stopsMade = 0;     // radiant jobs stopped here for the host's stop
			std::uint64_t restartsMade = 0;  // quests stopped here to start again with the host's location
			std::uint64_t restartsLeft = 0;  // shared quests with another location than the host's left as they are (once a quest and reason)
			std::uint64_t restartsOwn = 0;   // ... started again with this game's own picks, as the host's would not go
			std::uint64_t rewanted = 0;      // the session's word on a quest made again when its run came to run late
			std::uint64_t locUnread = 0;     // a quest's location map held a value that is no location (not used)
			std::uint64_t stopsHeld = 0;     // the host's game: radiant jobs' stops held STOP_LINGER, said after their stages
			std::uint64_t endsSaid = 0;      // ... their ends (objectives, completed, failed) said with the stop
			std::uint64_t endedHere = 0;     // a friend's game: radiant jobs the host's run of ended that stopped here on their own
			std::uint64_t stopsOld = 0;      // ... an earlier run's job stopped here for a new run of it
			std::uint64_t orphansStopped = 0;  // ... radiant jobs started for a run that no run claimed after a reset or load
			std::uint64_t runsCaught = 0;      // the host's game: runs begun for a quest that ran with no start event heard
			std::uint64_t startsBegun = 0;     // ... start events of a quest whose run was begun already (the snapshot, a catch-up)
			std::uint64_t stagesWaited = 0;    // ... stages of a shared quest set before its start was done: said after its run's start
		};

		// Shared quests with another location than the host's: which were started again for it, or are left for good; and those
		// stopped for it that do not run again yet (Reopen), which the co-save names too.
		struct OpenRestart
		{
			Clock::time_point since{};
			Clock::time_point next{};  // the next start with this game's own picks, once one was refused
		};

		constexpr std::size_t               LOC_SLOT_BASE = sizeof(RE::BGSBaseAlias);

		// An alias's record as it was before a start for a run rewrote it to a forced fill of the host's reference or
		// location: put back once the quest runs (or the start is given up, or before a load). Records are the game's data,
		// never saved.
		struct Rewrite
		{
			RE::BGSBaseAlias*          alias = nullptr;
			std::uint16_t              fillType = 0;
			std::size_t                offset = 0;  // the fill's bytes in the record
			std::size_t                size = 0;
			std::array<std::byte, 0x18> bytes{};  // a reference alias's fill data (the largest), or a location slot
		};
		struct Rewritten
		{
			RE::FormID           quest = 0;
			std::vector<Rewrite> rewrites;
			Clock::time_point    since{};
		};

		// A quest's stages as the engine keeps them: its index, whether bit 0 (done) is set, and its record flags.
		//
		// The list is in the quest itself, at +E8: a node is a TESQuestStage* and the next node, sorted by index. So the
		// game reads it in GetStageDone (+3D0EC0) and fills it (+3CFA80, SE 1.7.104). CommonLibSSE-NG declares two pointers to
		// lists there (executedStages at E8, waitingStages at F0), which are this first node's two halves: read as declared,
		// only the first stage is found, and what follows it in memory is taken for the next node.
		struct StageNode
		{
			RE::TESQuestStage* stage;
			StageNode*         next;
		};

		constexpr std::size_t MAX_STAGES = 4096;  // a list longer than this is not one

		struct StageRead
		{
			std::uint16_t index = 0;
			bool          done = false;
			bool          startUp = false;
			bool          shutDown = false;
			bool          ends = false;  // a log entry of it completes or fails the quest
		};
		// A stage's log entries hang on it at +8, the first node of a list itself (the record's loader, +3CE9D0; SE +36E780).
		struct ItemNode
		{
			RE::TESQuestStageItem* item;
			ItemNode*              next;
		};

		// ---- QuestSync.cpp's: the session, the frame and the events (main thread; the queue under queueLock, the atomics any) ----
		extern std::mutex queueLock;
		extern std::uint64_t queueDropped;
		extern std::atomic<bool> othersIn;
		extern std::atomic<std::uint64_t> failedStarts;
		extern KeepRules::GuardWatch modsGuard;
		extern bool planSaid;
		extern std::vector<Protocol::QuestPrint> planOwed;
		extern ModRules::Set modRules;
		extern std::uint32_t ourId;
		extern bool host;
		extern std::uint32_t runsFrom;
		extern QuestRules::NearFriends friends;
		extern bool askAgain;
		extern QuestRules::OpeningGate opening;
		extern bool sayWorld;
		extern bool addsWorld;
		extern std::uint32_t resetsOut;
		extern bool worldChanged;
		extern QuestRules::SessionWorld sessionWorld;
		extern bool rebase;
		extern Counts counts;
		extern bool installed;

		RE::PlayerCharacter* Player();
		std::vector<StageEvent> TakeQueue();
		void SharedAgain(const std::vector<RE::TESQuest*>& a_quests, Clock::time_point a_now);

		// ---- QuestSyncCatalog.cpp's: the quests of the game and the class of each (main thread) ----
		extern std::vector<Known> catalog;
		extern std::unordered_map<RE::FormID, std::size_t> byId;
		extern std::array<std::size_t, 6> classCounts;
		extern PlanRules::Plan versions;
		extern std::vector<std::string> partedPlugins;
		extern std::optional<QuestRules::BitVerdict> bit;
		extern std::size_t auditSame;
		extern std::size_t auditApart;
		extern std::size_t auditMissing;

		std::string EditorId(const RE::TESQuest* a_quest);
		const ItemNode* ItemsOf(const RE::TESQuestStage* a_stage);
		std::vector<StageRead> Stages(const RE::TESQuest* a_quest);
		std::vector<std::pair<std::uint16_t, std::uint8_t>> Objectives(RE::TESQuest* a_quest);
		QuestRules::Facts FactsOf(const RE::TESQuest* a_quest);
		bool Failed(const RE::TESQuest* a_quest);
		std::uint16_t Current(RE::TESQuest* a_quest);
		bool Started(RE::TESQuest* a_quest);
		bool Ran(RE::TESQuest* a_quest);
		bool StageDone(RE::TESQuest* a_quest, std::uint16_t a_stage);
		bool DoneHere(RE::TESQuest* a_quest, std::uint16_t a_stage);
		bool EndsAnotherWay(RE::TESQuest* a_quest, std::uint16_t a_stage);
		std::uint8_t ObjectiveState(RE::TESQuest* a_quest, std::uint16_t a_index);
		RE::TESQuest* QuestOf(RE::FormID a_id);
		std::string QuestName(std::uint32_t a_questId);
		Class ClassOf(RE::TESQuest* a_quest);
		bool SharedHere(RE::TESQuest* a_quest, Class a_class);
		bool SharedHere(RE::TESQuest* a_quest);
		bool MayTouch(const RE::TESQuest* a_quest, bool a_whole);
		ModRules::Set::Stage FileRule(RE::TESQuest* a_quest, std::uint16_t a_stage);
		const QuestRules::StageRule* RowNow(RE::TESQuest* a_quest, std::uint16_t a_stage);
		const QuestRules::StageRule* StartUpRowNow(const RE::TESQuest* a_quest);
		bool StartUpMoves(RE::TESQuest* a_quest);
		std::vector<std::uint16_t> StageNumbers(RE::TESQuest* a_quest);
		void Reclass();
		void Part(const std::vector<std::uint32_t>& a_quests);
		void Unpart();
		void Catalog();

		// ---- QuestSyncRuns.cpp's: the runs, their references and records (main thread) ----
		extern QuestRunRules::FriendAsks friendAsks;
		extern QuestRunRules::FriendStarts friendStarts;
		extern FriendCounts friendCounts;
		extern QuestRunRules::Keeper keeper;
		extern QuestRunRules::Follower follower;
		extern std::string lastRun;
		extern std::string lastStartThread;
		extern std::string lastOrphan;
		extern std::unordered_map<RE::FormID, OpenRestart> restartOpen;
		extern std::optional<std::size_t> locSlot;
		extern std::unordered_set<std::uintptr_t> locations;
		extern QuestRunRules::LocCheck locCheck;
		extern std::vector<Rewritten> rewritten;

		bool StartUnderWay(const RE::TESQuest* a_quest);
		bool Running(RE::TESQuest* a_quest);
		QuestRunRules::Here HereRun(RE::TESQuest* a_quest, bool a_hostNear);
		bool IsRefAlias(const RE::BGSBaseAlias* a_alias);
		bool IsLocAlias(const RE::BGSBaseAlias* a_alias);
		QuestRunRules::FillType FillTypeOf(const RE::BGSBaseAlias* a_alias);
		std::optional<RE::BGSLocation*> LocationOf(RE::TESQuest* a_quest, std::uint32_t a_aliasId);
		void ProbeLocations(RE::TESDataHandler* a_data);
		void CheckLocations(Clock::time_point a_now);
		std::vector<Fill> ReadFills(RE::TESQuest* a_quest, std::size_t* a_locations = nullptr);
		RE::BGSLocation* LocOf(std::uint32_t a_locId);
		bool RestartForLocations(RE::TESQuest* a_quest, const std::vector<QuestRunRules::LocHere>& a_apart, Clock::time_point a_now);
		void ForceFills(RE::TESQuest* a_quest);
		void Restore(Rewritten& a_rewritten);
		void RestoreRecords(RE::FormID a_quest);
		void RestoreRecords(std::optional<Clock::time_point> a_olderThan = std::nullopt);
		void RestoreSettled(Clock::time_point a_now);
		std::vector<QuestRunRules::AliasRecord> RecordsOf(RE::TESQuest* a_quest);
		RE::BGSBaseAlias* AliasOf(RE::TESQuest* a_quest, std::uint32_t a_aliasId);
		void RewriteAlias(Rewritten& a_done, RE::BGSBaseAlias* a_alias, const QuestRunRules::PlanStep& a_step);
		void StartForRun(RE::TESQuest* a_quest, Clock::time_point a_now);
		void Reopen(bool a_mayCome, Clock::time_point a_now);
		void AskHost(const SendFn& a_send, RE::TESQuest* a_quest, Clock::time_point a_now);
		void StartForFriend(const SendFn& a_send, bool a_busy, Clock::time_point a_now);
		void Rewant(std::uint32_t a_questId, Clock::time_point a_now);
		void ForgetQuest(std::uint32_t a_questId);
		void EndRun(const SendFn& a_send, const Protocol::QuestRun& a_stop, Clock::time_point a_now, std::vector<Entry>& a_news);
		void StopOrphans(Clock::time_point a_now);
		void NoteRan();
		std::vector<RE::FormID> TakeLoadedRuns();
		void BeginRun(const SendFn& a_send, RE::TESQuest* a_quest, Class a_class, bool a_fresh, Clock::time_point a_now, std::vector<Entry>& a_news);

		// ---- QuestSyncStages.cpp's: the session's word made here (main thread; branches under branchLock) ----
		extern ModRules::Warnings warnings;
		extern std::uint64_t warned;
		extern QuestRules::Maker maker;
		extern QuestRules::MoveGuard guard;
		extern std::vector<Check> checks;
		extern std::vector<OwedWord> owedWords;
		extern std::set<std::uint32_t> wordsLost;
		extern std::vector<OwedSwitch> owedSwitches;
		extern std::mutex branchLock;
		extern BranchRules::Branches branches;
		extern std::vector<Handed> handed;
		extern QuestRules::StoryStarter story;
		extern QuestRules::OfferStarter offers;
		extern BusyRules::Watch busyWatch;
		extern bool busyHolds;
		extern std::string lastMoved;
		extern std::string lastMade;
		extern std::string lastUnmade;
		extern bool canFailObjective;

		bool FailObjectiveCommand();
		void NoteThread();
		bool Run(const std::string& a_command);
		QuestRules::Place PlaceOf(const RE::TESObjectREFR* a_ref);
		bool Near(std::uint32_t a_playerId);
		bool NearLately(std::uint32_t a_playerId);
		void CountPlay(Clock::time_point a_now);
		std::string_view EffectOf(const Entry& a_entry);
		std::string_view StartUpEffectOf(const RE::TESQuest* a_quest);
		QuestRules::Here Look(const Entry& a_entry, std::uint32_t a_reporter);
		bool PlayerBusy(Clock::time_point a_now);
		void Make(const Entry& a_entry, std::uint32_t a_reporter, bool a_nearAtStep, Clock::time_point a_came);
		RE::TESWordOfPower* WordOf(std::uint32_t a_form);
		bool WordUnlocked(const RE::TESWordOfPower* a_word);
		void StepWords(Clock::time_point a_now);
		void StepSwitches(Clock::time_point a_now);
		void PayOwed(const Entry& a_entry, std::uint32_t a_reporter, Clock::time_point a_now);
		void HandOver(RE::TESQuest* a_quest, const Entry& a_entry, std::uint32_t a_reporter, Clock::time_point a_now);
		void StepHanded(Clock::time_point a_now);
		void StepStory(Clock::time_point a_now);
		void StepOffers(Clock::time_point a_now);
		bool TellsBranch(const Entry& a_entry, bool a_did);
		void PartBranches();
		void StepBranches(Clock::time_point a_now);

		// ---- QuestSyncReports.cpp's: what this game says of its quests (main thread) ----
		extern std::vector<std::uint32_t> worldOwed;
		extern QuestRules::View view;
		extern QuestRules::Apart apart;
		extern QuestRules::WentOff wentOff;
		extern std::unordered_map<RE::FormID, std::unordered_set<std::uint16_t>> seen;
		extern std::vector<Again> again;
		extern std::vector<Entry> heldStages;
		extern std::size_t endedSaid;
		extern bool endedSkipped;

		bool Runs(RE::TESQuest* a_quest);
		QuestRules::QuestRead ReadOf(RE::TESQuest* a_quest);
		std::vector<Entry> World();
		void AddRead(RE::TESQuest* a_quest, std::vector<Entry>& a_out);
		std::vector<Entry> Polled();
		void Rebase(Clock::time_point a_now);
		QuestRules::Apart::Say ApartSay(std::uint32_t a_questId, Clock::time_point a_now);
		void Unpark(std::uint32_t a_quest, Clock::time_point a_now);
		void OfferStage(const Entry& a_entry, Clock::time_point a_now, std::vector<Entry>& a_news);
		void TakeAsPast();
		void Forget();
		void SendRun(const SendFn& a_send, const Protocol::QuestRun& a_run);
		void Flush(const SendFn& a_send, std::vector<Entry>& a_news, Protocol::MessageType a_type = Protocol::MessageType::kQuests);
		void SayWorldOwed(const SendFn& a_send, Clock::time_point a_now);

		// ---- QuestSyncSides.cpp's: one side for the group (main thread) ----
		extern SideRules::SideWatch sides;
		extern std::set<std::uint32_t> sidesApart;
		extern std::optional<bool> sidesOn;
		extern std::optional<bool> sidesAsked;
		extern StoryLives::Named leaders;
		extern std::set<std::uint32_t> guarded;
		extern std::vector<Protocol::SideAsk> sideAsks;
		extern std::vector<std::string> sideNotices;
		extern std::vector<StageEvent> sideHeld;
		extern std::size_t sideScan;

		bool OneSideOn();
		void NoteLeaders();
		void SaySideRows(const SendFn& a_send);
		bool StepSideScan();
		void SaySides(const SendFn& a_send, Clock::time_point a_now);
		std::vector<StageEvent> HoldForSides(std::vector<StageEvent> a_events);
		std::string StoryName(std::uint8_t a_story);
		void StepSideNotices(const SendFn& a_send);

		// ---- QuestSyncSave.cpp's: the co-save (under coSaveLock) ----
		extern std::mutex coSaveLock;
		extern std::vector<RE::FormID> savedRuns;
		extern std::vector<RE::FormID> loadedRuns;
		extern QuestRules::CaughtUp caughtUp;

		bool Withholds(RE::FormID a_quest, std::uint32_t a_reporter);
	}
}
