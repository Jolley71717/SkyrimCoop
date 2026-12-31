#include "game/Apocrypha.h"
#include "game/QuestSync.h"

#include "ActionLog.h"
#include "Config.h"
#include "MainThread.h"
#include "Text.h"

#include "DevLine.h"
#include "game/Awaited.h"
#include "game/BeastBlood.h"
#include "game/BranchRules.h"
#include "game/BusyRules.h"
#include "game/Console.h"
#include "game/Crossings.h"
#include "game/GameThread.h"
#include "game/Guards.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/ModRules.h"
#include "game/ModRulesFiles.h"
#include "game/PlanRules.h"
#include "game/NpcSync.h"
#include "game/QuestGifts.h"
#include "game/PutByRules.h"
#include "game/QuestRules.h"
#include "game/QuestRunRules.h"
#include "game/RemotePlayers.h"
#include "game/SideQuests.h"
#include "game/SideRows.h"
#include "game/SideScripts.h"
#include "game/WorldClock.h"
#include "net/FormsCommand.h"

namespace QuestSync
{
	namespace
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

		std::mutex              queueLock;
		std::vector<StageEvent> queue;  // under queueLock
		constexpr std::size_t   MAX_QUEUED = 1024;
		std::uint64_t           queueDropped = 0;  // under queueLock
		std::uint64_t           droppedAtLoss = 0;  // ... as the host's game last left a session
		std::atomic<bool>          othersIn{ false };  // another player is in the session (LeftNothing, any thread)
		std::atomic<std::uint64_t> failedStarts{ 0 };  // start events of a start that failed (the sink, any thread)

		// Every quest of the game, judged once by its record (QuestRules::Classify), built on the first frame in the world.
		struct Known
		{
			RE::TESQuest* quest = nullptr;
			Class         cls = Class::kUntyped;     // as it counts now (Reclass)
			Class         record = Class::kUntyped;  // as its record has it
		};
		std::vector<Known>                               catalog;
		std::unordered_map<RE::FormID, std::size_t>      byId;
		std::array<std::size_t, 6>                       classCounts{};
		// What the quests other plugins add look like here and in the session (PlanRules.h): one that is another there is each
		// player's own here (its class in the catalog) until the session ends.
		PlanRules::Plan          versions;
		std::vector<std::string> partedPlugins;    // the plugins to tell our player of, then empty
		std::set<std::string>    partedSaid;       // ... told of in this session
		bool                     noRoomSaid = false;  // a quest the server could not compare, said once a session
		bool                     sayPlan = false;  // ours are due
		KeepRules::GuardWatch    modsGuard;        // whether the quests mods add are shared here now (LookAtGuard)
		bool                     planSaid = false;    // ours were said in this session
		std::vector<std::uint32_t> worldOwed;         // the host's game: quests that became the session's while it was on, to say
		std::vector<Protocol::QuestPrint> planHeard;  // the session's, heard before that
		std::vector<Protocol::QuestPrint> planOwed;   // of quests a rules file shares, to say after ours
		// The co-op rules files (ModRules.h): the host's own, or the set its game sent; empty outside a session.
		ModRules::Set      modRules;
		ModRules::Warnings warnings;  // the stages everyone goes along with, their warning up
		std::uint64_t      warned = 0;
		// Quests a friend's game started, asked of the host's (QuestRunRules.h): ours asked, and the host's to start.
		QuestRunRules::FriendAsks   friendAsks;
		QuestRunRules::FriendStarts friendStarts;
		struct
		{
			std::uint64_t asked = 0, taken = 0, refused = 0, started = 0, turnedDown = 0;
		} friendCounts;
		std::optional<QuestRules::BitVerdict>            bit;  // judged once, with the catalog
		std::atomic<bool>                                bitLies{ false };  // ... as not to be trusted: for the other threads
		// The base game's quests checked against the audit (QuestRules::QUEST_AUDIT) as the catalog is built: the same, apart
		// (a mod changed the record: the record wins), or not in it.
		std::size_t auditSame = 0;
		std::size_t auditApart = 0;
		std::size_t auditMissing = 0;

		// The stories with two sides (SideRows.h): the group takes one.
		SideRules::SideWatch           sides;
		std::set<std::uint32_t>        sidesApart;    // the quests that are our player's own for it now
		std::optional<bool>            sidesOn;       // the host's game: whether the rule was on as its rows were said
		std::optional<bool>            sidesAsked;    // ... the developer channel's word on that, over the setting's
		StoryLives::Named              leaders;       // whom the records of those stories' quests name (NoteLeaders)
		std::set<std::uint32_t>        guarded;       // who was essential here in this session, by their own id or their base's
		std::vector<Protocol::SideAsk> sideAsks;      // our player is about to choose: to say
		std::vector<std::string>       sideNotices;   // to show
		std::vector<StageEvent>        sideHeld;      // what our own world did in a story whose answer is not here yet (HoldForSides)
		// ... and the two-sided stories of mods, found in their quests' scripts a few quests a frame (StepSideScan)
		std::size_t                    sideScan = 0;       // how far, in the catalog
		double                         sideScanMs = 0;     // the time it took the game's own thread
		bool                           sideRead = false;   // its scripts are with the reading thread, or read
		std::vector<SideQuests::Fragment> sideFragments;
		std::vector<Protocol::SideMark>  modSides;

		std::uint32_t                  ourId = 0;
		bool                           host = false;
		std::uint32_t                  runsFrom = 0;  // the player whose runs this friend's game hears (the host's)
		QuestRules::View               view;
		QuestRules::Maker              maker;
		QuestRules::MoveGuard          guard;
		QuestRules::Apart              apart;
		QuestRules::WentOff            wentOff;  // quests to read for their end though they do not run
		// The friends in the session, each with the last time it was read near ours (Near): a stage that moves the player is
		// judged near by where its doer was as the word came, not where the stage took them.
		QuestRules::NearFriends friends;
		// The stages this game set while it ran (their events), by quest: done whatever the done bit reads.
		std::unordered_map<RE::FormID, std::unordered_set<std::uint16_t>> seen;
		struct Again
		{
			Entry             entry;
			Clock::time_point due;
			bool              world = false;  // of the host's world (its snapshot): sent again as kQuestWorld
		};
		std::vector<Again>   again;  // reports answered busy, to send again
		// Our stages of a quest whose session word may still be coming (QuestRules::Apart, kWait): judged again each frame.
		std::vector<Entry>   heldStages;
		constexpr std::size_t MAX_HELD = 1024;
		// Things made here by the console, read again a moment later: one the game does not read so did not take.
		struct Check
		{
			Entry             entry;
			Clock::time_point due;
		};
		std::vector<Check>   checks;
		constexpr auto       CHECK_AFTER = std::chrono::seconds{ 2 };
		constexpr std::size_t MAX_CHECKS = 256;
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
		std::vector<OwedWord>   owedWords;
		std::set<std::uint32_t> wordsLost;  // words the engine would not teach within OWED_WAIT: not asked for again until a load

		// Things in the world a stage dropped here would have switched, until the game has them so.
		struct OwedSwitch
		{
			QuestRules::StageSwitch row;
			std::uint32_t           quest = 0;
			Clock::time_point       since{};
			bool                    asked = false;
		};
		std::vector<OwedSwitch> owedSwitches;
		std::mutex            branchLock;  // the script engine's threads ask
		BranchRules::Branches branches;    // under it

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
		std::vector<Handed> handed;
		constexpr auto       OWED_WAIT = std::chrono::seconds{ 30 };
		bool                 askAgain = false;
		QuestRules::StoryStarter story;            // brings our player's story through the quests the session has ended
		QuestRules::OfferStarter offers;           // begins what the story offers each player, where this game did not
		Clock::time_point    nextOffers{};
		BusyRules::Watch     busyWatch;            // our player's talk or scene holds the session's steps back
		bool                 busyHolds = false;    // ... now, with something waiting (said once)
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
		constexpr auto       POLL_EVERY = std::chrono::seconds{ 1 };
		constexpr int        STEPS_PER_FRAME = 16;  // things judged per frame (one made at most: Maker's pace)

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
		Counts      counts;
		std::size_t endedSaid = 0;  // World(): the ended quests it read
		bool        endedSkipped = false;  // ... none: the done bit is not trusted
		QuestRunRules::Keeper   keeper;    // the host's game: the runs it says
		QuestRunRules::Follower follower;  // a friend's game: the host's runs, made here
		std::string lastRun = "none";
		std::string lastStartThread = "none";  // where the last start for a run ran: main or off (the tick's thread)
		std::string lastOrphan = "none";
		// ForceFills' lines said once in the session (QuestRunRules::SaidOnce): a location apart, a reference not loaded
		QuestRunRules::SaidOnce locApartSaid;
		QuestRunRules::SaidOnce notLoadedSaid;
		QuestRunRules::SaidOnce leftSaid;  // why a shared quest with another location than the host's is left (its Left as the alias)
		// Shared quests with another location than the host's: which were started again for it, or are left for good; and those
		// stopped for it that do not run again yet (Reopen), which the co-save names too.
		struct OpenRestart
		{
			Clock::time_point since{};
			Clock::time_point next{};  // the next start with this game's own picks, once one was refused
		};
		QuestRunRules::Restarts                     restarts;
		std::unordered_map<RE::FormID, OpenRestart> restartOpen;

		// The co-save (WriteCoSave, ReadCoSave): the radiant jobs this game runs, or ran, for the session's runs, so that a
		// load of a save made while one ran for a run stops it when no run claims it; and the shared quests stopped to start
		// again (restartOpen), so that a load of a save made in between starts them. Kept by the tick (savedRuns, every
		// poll) and read by the save on the main thread; the load's list is taken by AfterLoad.
		std::mutex              coSaveLock;
		std::vector<RE::FormID> savedRuns;   // under coSaveLock
		std::vector<RE::FormID> loadedRuns;  // under coSaveLock
		QuestRules::CaughtUp    caughtUp;    // under coSaveLock: what they give is kept out (KeepRules)

		bool Withholds(RE::FormID a_quest, std::uint32_t a_reporter)
		{
			std::lock_guard lock{ coSaveLock };
			return caughtUp.Withholds(a_quest, a_reporter);
		}

		// Location aliases (QuestRunRules::LocProbe, LocCheck): the slot of a location alias's record that holds its forced
		// location (found at the catalog, or none), every location of the load order (a value read from the engine is used
		// only when it is one of them: nothing unknown is ever read through), and whether the quests' location maps read as
		// they must.
		std::optional<std::size_t>          locSlot;
		std::unordered_set<std::uintptr_t>  locations;
		QuestRunRules::LocCheck             locCheck;
		std::unordered_set<std::uint64_t>   locChecked;  // quest and alias ids checked already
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
		std::vector<Rewritten> rewritten;
		std::string lastMoved = "none";
		std::string lastMade = "none";
		std::string lastUnmade = "none";

		RE::PlayerCharacter* Player() { return RE::PlayerCharacter::GetSingleton(); }

		std::string EditorId(const RE::TESQuest* a_quest)
		{
			const auto id = a_quest ? a_quest->formEditorID.c_str() : nullptr;
			return id ? std::string{ id } : std::string{};
		}

		std::string QuestName(std::uint32_t a_questId);
		void        NoteThread();
		bool        Run(const std::string& a_command);
		bool        NearLately(std::uint32_t a_playerId);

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
		static_assert(sizeof(StageNode) == 0x10);
		static_assert(offsetof(RE::TESQuest, executedStages) == 0xE8 && offsetof(RE::TESQuest, waitingStages) == 0xF0);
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
		const ItemNode* ItemsOf(const RE::TESQuestStage* a_stage) { return reinterpret_cast<const ItemNode*>(reinterpret_cast<const std::byte*>(a_stage) + sizeof(RE::TESQuestStage)); }

		// The entry's flags are its byte at +14: bit 0 completes the quest as the entry is run, bit 1 fails it (+3E1F60; SE
		// +3829B0 ID 24779).
		static_assert(offsetof(RE::TESQuestStageItem, data) == 0x14);
		bool EndsQuest(const RE::TESQuestStage* a_stage)
		{
			std::size_t walked = 0;
			for (auto at = ItemsOf(a_stage); at && walked < MAX_STAGES; at = at->next, ++walked) {
				if (at->item && (at->item->data & 3) != 0) {
					return true;
				}
			}
			return false;
		}

		std::vector<StageRead> Stages(const RE::TESQuest* a_quest)
		{
			std::vector<StageRead> out;
			if (!a_quest) {
				return out;
			}
			std::size_t walked = 0;
			for (auto node = reinterpret_cast<const StageNode*>(&a_quest->executedStages); node && walked < MAX_STAGES; node = node->next, ++walked) {
				const auto stage = node->stage;
				if (!stage) {
					continue;  // an empty list's one node
				}
				const auto flags = stage->data.flags.underlying();
				out.push_back({ stage->data.index, (flags & 1) != 0,
					stage->data.flags.any(RE::QUEST_STAGE_DATA::Flag::kStartUpStage), stage->data.flags.any(RE::QUEST_STAGE_DATA::Flag::kShutDownStage), EndsQuest(stage) });
			}
			std::ranges::sort(out, {}, &StageRead::index);
			return out;
		}

		// Whether a stage of the quest writes in the journal. The loader marks a log entry that has a text (hasLogEntry). The
		// text of a localized plugin is known by its number; any other plugin's stays in its file, and is read from there.
		bool HasJournal(const RE::TESQuest* a_quest)
		{
			std::size_t walked = 0;
			for (auto node = reinterpret_cast<const StageNode*>(&a_quest->executedStages); node && walked < MAX_STAGES; node = node->next, ++walked) {
				if (!node->stage) {
					continue;
				}
				for (auto at = ItemsOf(node->stage); at && walked < MAX_STAGES; at = at->next, ++walked) {
					if (!at->item || !at->item->hasLogEntry) {
						continue;
					}
					if (at->item->logEntry.id != 0) {
						return true;
					}
					const auto text = at->item->GetLogEntry(a_quest);
					if (text && *text) {
						return true;
					}
				}
			}
			return false;
		}

		// Whether the player has a line in the quest: a topic of theirs, in the quest's own lists since its record was
		// loaded (+3EDDF0 puts each topic there, +3DAA10; SE +37EEF0). What is said in it is read later, on demand.
		bool HasPlayerLine(const RE::TESQuest* a_quest)
		{
			for (const auto& [branch, topics] : a_quest->branchedDialogue[RE::DIALOGUE_TYPES::kPlayerDialogue]) {
				if (topics && !topics->empty()) {
					return true;
				}
			}
			return false;
		}

		std::vector<std::pair<std::uint16_t, std::uint8_t>> Objectives(RE::TESQuest* a_quest)
		{
			std::vector<std::pair<std::uint16_t, std::uint8_t>> out;
			if (!a_quest) {
				return out;
			}
			for (const auto objective : a_quest->objectives) {
				if (objective) {
					out.emplace_back(objective->index, static_cast<std::uint8_t>(objective->state.underlying()));
				}
			}
			std::ranges::sort(out);
			return out;
		}

		QuestRules::Facts FactsOf(const RE::TESQuest* a_quest)
		{
			const auto type = static_cast<std::uint8_t>(a_quest->data.questType.underlying());
			std::size_t objectives = 0;
			std::size_t named = 0;  // the text is in the objective since its record was loaded (NNAM, +39B130; SE +33BC40)
			for (const auto one : const_cast<RE::TESQuest*>(a_quest)->objectives) {  // the library's list has no const walk
				if (one) {
					++objectives;
					named += QuestRules::NamesAlias(one->displayText.c_str()) ? 1 : 0;
				}
			}
			const bool objective = objectives != 0;
			const bool asked = objective && (type == 0 || type == 6);  // a tab of its own says enough
			return {
				.type = type,
				.event = static_cast<std::int32_t>(a_quest->eventID),
				.flags = QuestRules::RecordFlags(a_quest->data.flags.underlying()),
				.editorId = EditorId(a_quest),
				.objective = objective,
				.told = asked && (HasPlayerLine(a_quest) || HasJournal(a_quest)),
				.named = named != 0 && 2 * named >= objectives,
			};
		}

		bool          Failed(const RE::TESQuest* a_quest) { return a_quest->data.flags.any(RE::QuestFlag::kFailed); }
		std::uint16_t Current(RE::TESQuest* a_quest) { return a_quest->GetCurrentStageID(); }
		// The quest runs here, or has ended here.
		bool Started(RE::TESQuest* a_quest) { return a_quest->IsEnabled() || a_quest->IsCompleted() || Failed(a_quest); }

		// Whether it runs in this game or ever did.
		bool Ran(RE::TESQuest* a_quest) { return Started(a_quest) || a_quest->alreadyRun || a_quest->GetCurrentStageID() != 0; }

		// Whether a stage is done in this game: set while it ran (its event), its current stage, or the done bit where
		// that is trusted (QuestRules::JudgeBit). A stage below the current one is judged apart (QuestRules::Judge:
		// passed, never set again).
		bool StageDone(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			if (const auto it = seen.find(a_quest->GetFormID()); it != seen.end() && it->second.contains(a_stage)) {
				return true;
			}
			if (Current(a_quest) == a_stage && a_stage != 0) {
				return true;
			}
			if (bit && bit->trusted) {
				for (const auto& s : Stages(a_quest)) {
					if (s.index == a_stage) {
						return s.done;
					}
				}
			}
			return false;
		}

		// What Done says, any thread. The done bit itself, as GetStageDone reads it (+3D0EC0): there may be no session, and so no
		// catalog to have judged it. What this game saw set is the main thread's.
		bool DoneHere(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			if (!a_quest || a_stage == 0) {
				return false;
			}
			if (Current(a_quest) == a_stage || (MainThread::IsMain() && StageDone(a_quest, a_stage))) {
				return true;
			}
			return !bitLies && std::ranges::any_of(Stages(a_quest), [&](const StageRead& a_one) { return a_one.index == a_stage && a_one.done; });
		}

		// Whether a stage of the session's word is another end of a quest our own world has ended (QuestRules::EndsAnotherWay).
		bool EndsAnotherWay(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			if (!a_quest->IsCompleted() && !Failed(a_quest)) {
				return false;
			}
			std::vector<QuestRules::EndStage> ends;
			for (const auto& s : Stages(a_quest)) {
				if (s.ends) {
					ends.push_back({ s.index, StageDone(a_quest, s.index), view.Known(Entry{ a_quest->GetFormID(), Entry::kStage, s.index, 0 }) != nullptr });
				}
			}
			return QuestRules::EndsAnotherWay(ends, a_stage, true);
		}

		std::uint8_t ObjectiveState(RE::TESQuest* a_quest, std::uint16_t a_index)
		{
			for (const auto& [index, state] : Objectives(a_quest)) {
				if (index == a_index) {
					return state;
				}
			}
			return 0;
		}

		RE::TESQuest* QuestOf(RE::FormID a_id)
		{
			return a_id != 0 ? RE::TESForm::LookupByID<RE::TESQuest>(a_id) : nullptr;
		}

		std::string QuestName(std::uint32_t a_questId)
		{
			const auto quest = QuestOf(a_questId);
			const auto name = quest ? EditorId(quest) : std::string{};
			return name.empty() ? std::format("{:08X}", a_questId) : name;
		}

		Class ClassOf(RE::TESQuest* a_quest)
		{
			const auto it = byId.find(a_quest->GetFormID());
			return it != byId.end() ? catalog[it->second].cls : QuestRules::Classify(FactsOf(a_quest));
		}

		// Whether this game shares the quest now: a shared one by its record; a radiant job while it runs as the
		// session's run (the host's game: one it runs; a friend's: one it runs for the host's run). A friend's own radiant
		// job is asked of the host (AskHost), and its own until the host's run of it is heard.
		bool SharedHere(RE::TESQuest* a_quest, Class a_class)
		{
			if (a_class == Class::kShared) {
				return true;
			}
			if (a_class != Class::kRadiant) {
				return false;
			}
			return host ? keeper.Live(a_quest->GetFormID()) : follower.Ours(a_quest->GetFormID());
		}
		bool SharedHere(RE::TESQuest* a_quest) { return SharedHere(a_quest, ClassOf(a_quest)); }

		// Whether a quest may be touched for the session, by what Keeps said before it (a_whole). What is not made for it is
		// asked of the session again once the guard is whole (LookAtGuard).
		bool MayTouch(const RE::TESQuest* a_quest, bool a_whole)
		{
			if (ModRules::MayTouch(a_quest->GetFormID(), a_whole && modsGuard.Shares())) {
				return true;
			}
			modsGuard.See(Keeps::Looked());
			return false;
		}

		// ---- runs and aliases (QuestRunRules.h) ----

		// A start (or a stop) under way: the engine's quest manager sets flag 0x80 of the quest's flags (CommonLib's
		// kStageWait) as it takes a started quest in, runs its start-up, and clears it as the start is done, the moment it
		// sends the start event (SE 1.7.104 +53AD40, +53C260 for a stop). A quest whose start-up stops it again never gets
		// that event (+53AD40 moves it to its stopping list with the flag still set). EnsureQuestStarted (+3D0CB0) reads
		// the same flag on an enabled quest.
		// The current stage of a quest named by its editor ID, 0 when this game has none of that name.
		std::uint16_t StageByName(std::string_view a_name)
		{
			const auto it = std::ranges::find_if(catalog, [&](const auto& a_known) { return QuestRules::SameName(EditorId(a_known.quest), a_name); });
			return it == catalog.end() ? std::uint16_t{ 0 } : Current(it->quest);
		}

		// Whether a stage row's effect cannot happen here now (StageRule::clear).
		bool RowClear(const QuestRules::StageRule& a_row)
		{
			const auto player = Player();
			const auto cell = player ? player->GetParentCell() : nullptr;
			return QuestRules::ClearHere(a_row, StageByName, cell ? cell->GetFormID() : 0);
		}

		std::vector<std::uint16_t> StageNumbers(RE::TESQuest* a_quest);
		std::optional<std::uint16_t> StartUpStageOf(RE::TESQuest* a_quest);

		// What the session's rules files say of a stage of a_quest set here now (its start-up stage too, when it would start).
		ModRules::Set::Stage FileRule(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			if (!modRules.Has(a_quest->GetFormID())) {
				return {};
			}
			return modRules.Of(a_quest->GetFormID(), a_stage, Started(a_quest) ? std::nullopt : StartUpStageOf(a_quest));
		}

		// The row a stage of a_quest is judged by here now, and its start-up stage's (those whose effect can happen).
		const QuestRules::StageRule* RowNow(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			return QuestRules::StageRowHere(QuestRules::STAGE_RULES, EditorId(a_quest), a_stage, Started(a_quest), RowClear);
		}

		const QuestRules::StageRule* StartUpRowNow(const RE::TESQuest* a_quest)
		{
			const auto row = QuestRules::StartUpRowOf(QuestRules::STAGE_RULES, EditorId(a_quest));
			return row && !RowClear(*row) ? row : nullptr;
		}

		// Whether a start of a_quest here waits for the friend who started it to be near: our own row, or a file's word.
		bool StartUpMoves(RE::TESQuest* a_quest)
		{
			const auto row = StartUpRowNow(a_quest);
			auto       treat = ModRules::Treat::kNone;
			if (const auto stage = modRules.Has(a_quest->GetFormID()) ? StartUpStageOf(a_quest) : std::nullopt) {
				treat = modRules.Of(a_quest->GetFormID(), *stage).treat;
			}
			return ModRules::VerdictHere(treat, row ? std::optional{ row->verdict } : std::nullopt) == QuestRules::StageVerdict::kMoves || treat == ModRules::Treat::kOwn;
		}

		bool StartUnderWay(const RE::TESQuest* a_quest) { return a_quest->data.flags.any(RE::QuestFlag::kStageWait); }

		// The quest runs: enabled, its start done (not under way, no promotion task).
		bool Running(RE::TESQuest* a_quest) { return a_quest->IsEnabled() && !a_quest->IsStarting() && !StartUnderWay(a_quest); }

		// Whether a stop is not done: the stop itself only clears the enabled flag, and the quest manager's next update empties
		// the aliases (1.7.104 +53AD40, by +3D3B20 and +3D44B0). Until then a start fills none of them anew and says it did
		// (+3D3D10 returns at once while either map holds one or the start's event is kept).
		bool StopUnderWay(RE::TESQuest* a_quest)
		{
			if (a_quest->IsEnabled()) {
				return false;
			}
			if (StartUnderWay(a_quest) || a_quest->startEventData) {
				return true;
			}
			RE::BSReadLockGuard lock{ a_quest->aliasAccessLock };
			return !a_quest->refAliasMap.empty() || !a_quest->unk0A0.empty();
		}

		// a_hostNear: the host is near ours (as the run's word comes: near lately), for a start whose start-up stage moves
		// the player (QuestRunRules::START_FAR_WAIT).
		QuestRunRules::Here HereRun(RE::TESQuest* a_quest, bool a_hostNear)
		{
			QuestRunRules::Here here;
			if (!a_quest) {
				return here;
			}
			const auto cls = ClassOf(a_quest);
			here.exists = true;
			// the quest's start-up stage is a row that moves the player (the scan's rows: StageRule::startUp), whichever
			// stage it is; a start here runs it on our player, so it waits for the host as that stage would
			here.startUpMoves = StartUpMoves(a_quest);
			here.hostNear = a_hostNear;
			here.shared = cls == Class::kShared;
			here.radiant = cls == Class::kRadiant;
			here.starting = a_quest->IsEnabled() && (a_quest->IsStarting() || StartUnderWay(a_quest));
			here.running = Running(a_quest);
			// a radiant job ends again and again: only a shared quest ended here is ended for good
			here.ended = !here.radiant && !a_quest->IsEnabled() && (a_quest->IsCompleted() || Failed(a_quest));
			here.stopping = restartOpen.contains(a_quest->GetFormID()) && StopUnderWay(a_quest);
			return here;
		}

		bool IsRefAlias(const RE::BGSBaseAlias* a_alias) { return a_alias && a_alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID; }
		bool IsLocAlias(const RE::BGSBaseAlias* a_alias) { return a_alias && a_alias->GetVMTypeID() == RE::BGSLocAlias::VMTYPEID; }
		QuestRunRules::FillType FillTypeOf(const RE::BGSBaseAlias* a_alias) { return static_cast<QuestRunRules::FillType>(a_alias->fillType.underlying()); }

		// A location alias's record: the base alias, LOC_SLOTS pointer-sized members not named yet, and its conditions.
		static_assert(sizeof(RE::BGSBaseAlias) + QuestRunRules::LOC_SLOTS * sizeof(std::uintptr_t) + sizeof(RE::TESCondition*) == sizeof(RE::BGSLocAlias));

		// Slot a_slot of a location alias's record, as a number (compared with the load order's locations, never read
		// through).
		std::uintptr_t SlotValue(const RE::BGSBaseAlias* a_alias, std::size_t a_slot)
		{
			std::uintptr_t value = 0;
			std::memcpy(&value, reinterpret_cast<const std::byte*>(a_alias) + LOC_SLOT_BASE + a_slot * sizeof(std::uintptr_t), sizeof value);
			return value;
		}

		// The location the quest's location alias holds here, read from the quest's map of filled aliases beside its
		// references' (RE::TESQuest::unk0A0: alias id -> location, as the same engine's Fallout 4 keeps its aliasedLocMap),
		// walked as the library lays it out (no hash of ours) under the quest's alias lock. A value is used only when it is
		// a location of the load order (nothing else is read through); one that is not is counted (locUnread) and none.
		// nullptr: the alias holds nothing.
		std::optional<RE::BGSLocation*> LocationOf(RE::TESQuest* a_quest, std::uint32_t a_aliasId)
		{
			RE::BSReadLockGuard lock{ a_quest->aliasAccessLock };
			for (const auto& entry : a_quest->unk0A0) {
				if (static_cast<std::uint32_t>(entry.first) != a_aliasId) {
					continue;
				}
				if (!locations.contains(entry.second)) {
					++counts.locUnread;
					return std::nullopt;
				}
				return reinterpret_cast<RE::BGSLocation*>(entry.second);
			}
			return nullptr;
		}

		// At the catalog: the load order's locations, and the slot of a location alias's record that holds the location
		// it is forced to (QuestRunRules::LocProbe over every alias the load order forces to a specific location).
		void ProbeLocations(RE::TESDataHandler* a_data)
		{
			for (const auto loc : a_data->GetFormArray<RE::BGSLocation>()) {
				if (loc) {
					locations.insert(reinterpret_cast<std::uintptr_t>(loc));
				}
			}
			QuestRunRules::LocProbe probe;
			std::size_t             none = 0;
			for (const auto& known : catalog) {
				for (const auto alias : known.quest->aliases) {
					if (!IsLocAlias(alias) || FillTypeOf(alias) != QuestRunRules::FillType::kForced) {
						continue;
					}
					std::uint8_t hits = 0;
					for (std::size_t i = 0; i < QuestRunRules::LOC_SLOTS; ++i) {
						if (locations.contains(SlotValue(alias, i))) {
							hits = static_cast<std::uint8_t>(hits | (1u << i));
						}
					}
					if (hits == 0) {
						++none;  // forced to no location (or kept where this game does not look)
						continue;
					}
					probe.Sample(hits);
				}
			}
			locSlot = probe.Slot();
			if (locSlot) {
				logs::info("Quests: {} locations; a location alias's record keeps its forced location at +0x{:X} ({} aliases forced to a location agree, {} hold none): "
						   "a run's locations are given at its start",
					locations.size(), LOC_SLOT_BASE + *locSlot * sizeof(std::uintptr_t), probe.Samples(), none);
			} else {
				logs::warn("Quests: {} locations; where a location alias's record keeps its forced location was not found ({} aliases forced to a location read, "
						   "{} hold none): a run's locations stay each game's own pick here",
					locations.size(), probe.Samples(), none);
			}
		}

		// Whether the quests' location maps read as they must (QuestRunRules::LocCheck): each running quest's location
		// alias forced by its record to a location must hold that one. Every 10 s until decided.
		Clock::time_point nextLocCheck{};
		void CheckLocations(Clock::time_point a_now)
		{
			if (!locSlot || locCheck.Now() != QuestRunRules::LocCheck::State::kUnread || a_now < nextLocCheck) {
				return;
			}
			nextLocCheck = a_now + std::chrono::seconds{ 10 };
			for (const auto& known : catalog) {
				const auto quest = known.quest;
				if (!quest->IsEnabled() || quest->IsStarting()) {
					continue;
				}
				for (const auto alias : quest->aliases) {
					if (!IsLocAlias(alias) || FillTypeOf(alias) != QuestRunRules::FillType::kForced) {
						continue;
					}
					const auto said = SlotValue(alias, *locSlot);
					if (!locations.contains(said) || !locChecked.insert((std::uint64_t{ quest->GetFormID() } << 32) | alias->aliasID).second) {
						continue;
					}
					const auto held = LocationOf(quest, alias->aliasID);
					locCheck.Sample(held && *held && reinterpret_cast<std::uintptr_t>(*held) == said);
					if (locCheck.Now() != QuestRunRules::LocCheck::State::kUnread) {
						if (locCheck.Now() == QuestRunRules::LocCheck::State::kVerified) {
							logs::info("Quests: the quests' location maps read as they must ({} of {} forced location aliases of running quests hold their location): "
									   "a run's locations are said",
								locCheck.Held(), locCheck.Samples());
						} else {
							logs::warn("Quests: the quests' location maps do not read as they must (only {} of {} forced location aliases of running quests hold "
									   "their location): a run's locations are never said, each game's own pick",
								locCheck.Held(), locCheck.Samples());
						}
						return;
					}
				}
			}
		}

		bool LocationsRead() { return locSlot && locCheck.Now() == QuestRunRules::LocCheck::State::kVerified; }

		// What the quest's aliases hold here, in this game's numbering: its reference aliases' references, and its
		// location aliases' locations (unknown while the location map is not checked: QuestRunRules::LocFillOf);
		// a_locations counts its location aliases.
		std::vector<Fill> ReadFills(RE::TESQuest* a_quest, std::size_t* a_locations = nullptr)
		{
			std::vector<Fill> out;
			if (!a_quest) {
				return out;
			}
			const bool read = LocationsRead();
			for (const auto alias : a_quest->aliases) {
				if (!alias || out.size() >= Protocol::MAX_ALIAS_FILLS) {
					continue;
				}
				if (IsLocAlias(alias)) {
					if (a_locations) {
						++*a_locations;
					}
					std::optional<RE::BGSLocation*> loc;
					if (read) {
						loc = LocationOf(a_quest, alias->aliasID);
					}
					out.push_back(QuestRunRules::LocFillOf(alias->aliasID, loc && *loc ? (*loc)->GetFormID() : 0, loc.has_value()));
					continue;
				}
				if (!IsRefAlias(alias)) {
					continue;
				}
				const auto ref = a_quest->GetAliasedRef(alias->aliasID).get();
				out.push_back(QuestRunRules::FillOf(alias->aliasID, ref ? ref->GetFormID() : 0));
			}
			return out;
		}

		RE::TESObjectREFR* RefOf(std::uint32_t a_refId)
		{
			return a_refId != 0 && !FormIds::IsRuntime(a_refId) ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refId) : nullptr;
		}

		RE::BGSLocation* LocOf(std::uint32_t a_locId)
		{
			if (a_locId == 0 || FormIds::IsRuntime(a_locId)) {
				return nullptr;
			}
			const auto loc = RE::TESForm::LookupByID<RE::BGSLocation>(a_locId);
			return loc && locations.contains(reinterpret_cast<std::uintptr_t>(loc)) ? loc : nullptr;
		}

		// Whether a script of the quest or of one of its aliases waits for a timed update, real or game time: the script
		// machine's two lists, each entry with its script's handle (1.7.104 +9D7450 walks both under their lock, the ones
		// RegisterForUpdate and RegisterForUpdateGameTime fill). None: not told, as the lists are proven in 1.7.104 alone.
		std::optional<bool> TimedUpdate(RE::TESQuest* a_quest)
		{
			const auto machine = RE::SkyrimVM::GetSingleton();
			if (!machine || REL::Module::get().version() != SKSE::RUNTIME_SSE_1_7_104) {
				return std::nullopt;
			}
			const auto id = a_quest->GetFormID();
			auto&      data = machine->GetVMRuntimeData();
			const auto waits = [&](const auto& a_list) {
				return std::ranges::any_of(a_list, [&](const auto& a_entry) { return a_entry && QuestRunRules::HandleOfQuest(a_entry->handle, id); });
			};
			RE::BSSpinLockGuard lock{ data.queuedOnUpdateEventLock };
			return waits(data.queuedOnUpdateEvents) || waits(data.queuedOnUpdateGameEvents);
		}

		// Whether our player holds a thing one of the quest's aliases holds, wherever it was picked up.
		bool HoldsThingOf(RE::TESQuest* a_quest)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto changes = player ? player->GetInventoryChanges() : nullptr;
			if (!changes || !changes->entryList) {
				return false;
			}
			for (const auto* entry : *changes->entryList) {
				if (!entry || !entry->extraLists) {
					continue;
				}
				for (const auto* extra : *entry->extraLists) {
					const auto aliases = extra ? extra->GetByType<RE::ExtraAliasInstanceArray>() : nullptr;
					if (!aliases) {
						continue;
					}
					RE::BSReadLockGuard guard{ aliases->lock };
					if (std::ranges::any_of(aliases->aliases, [&](const auto* a_one) { return a_one && a_one->quest == a_quest; })) {
						return true;
					}
				}
			}
			return false;
		}

		// Whether a book one of the quest's aliases holds, or is made of, was read here (the game keeps it by the book).
		bool ReadBookOf(RE::TESQuest* a_quest)
		{
			for (const auto alias : a_quest->aliases) {
				if (!IsRefAlias(alias)) {
					continue;
				}
				const auto ref = a_quest->GetAliasedRef(alias->aliasID).get();
				const auto held = ref ? ref->GetBaseObject() : nullptr;
				const auto made = FillTypeOf(alias) == QuestRunRules::FillType::kCreated ? static_cast<const RE::BGSRefAlias*>(alias)->fillData.created.object : nullptr;
				for (const RE::TESForm* form : { static_cast<const RE::TESForm*>(held), static_cast<const RE::TESForm*>(made) }) {
					const auto book = form ? form->As<RE::TESObjectBOOK>() : nullptr;
					if (book && book->IsRead()) {
						return true;
					}
				}
			}
			return false;
		}

		// Whether another quest that runs here fills an alias from one of the quest's.
		bool OthersLeanOn(const RE::TESQuest* a_quest)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return true;
			}
			for (const auto other : data->GetFormArray<RE::TESQuest>()) {
				if (!other || other == a_quest || !other->IsEnabled()) {
					continue;
				}
				for (const auto alias : other->aliases) {
					// a location alias's record keeps the quest it is filled from in one of its slots
					if (!alias || FillTypeOf(alias) != QuestRunRules::FillType::kFromExternal) {
						continue;
					}
					if (IsRefAlias(alias) && static_cast<const RE::BGSRefAlias*>(alias)->fillData.fromExternal.externalQuest == a_quest) {
						return true;
					}
					if (IsLocAlias(alias)) {
						for (std::size_t i = 0; i < QuestRunRules::LOC_SLOTS; ++i) {
							if (SlotValue(alias, i) == reinterpret_cast<std::uintptr_t>(a_quest)) {
								return true;
							}
						}
					}
				}
			}
			return false;
		}

		QuestRunRules::StartPlan PlanOf(RE::TESQuest* a_quest, const std::vector<Fill>* a_fills);
		bool                     ReservedHere(std::uint32_t a_formId);
		void                     NoteRan();

		// Whether another quest keeps the host's location for an alias of this one that takes no reserved one: the start would
		// fail, so the quest is not stopped for it.
		bool TakenElsewhere(const RE::TESQuest* a_quest, const QuestRunRules::LocHere& a_apart)
		{
			const auto it = std::ranges::find_if(a_quest->aliases, [&](const auto* a_a) { return a_a && a_a->aliasID == a_apart.aliasId; });
			return it != a_quest->aliases.end() && !(*it)->flags.any(RE::BGSBaseAlias::FLAGS::kAllowReserved) && ReservedHere(a_apart.refId);
		}

		QuestRunRules::RestartFacts RestartFactsOf(RE::TESQuest* a_quest, const std::vector<QuestRunRules::LocHere>& a_apart)
		{
			const auto                  id = a_quest->GetFormID();
			QuestRunRules::RestartFacts facts;
			std::vector<std::uint32_t> from;
			for (const auto alias : a_quest->aliases) {
				if (IsRefAlias(alias) && FillTypeOf(alias) == QuestRunRules::FillType::kFromAlias) {
					from.push_back(static_cast<const RE::BGSRefAlias*>(alias)->fillData.fromAlias.forcedFromAlias);
				}
			}
			facts.picks = QuestRunRules::PicksFrom(a_apart, from);
			const auto stages = Stages(a_quest);
			const auto known = seen.find(id);
			facts.stagesRead = bit && bit->trusted;
			facts.stages = Current(a_quest) != 0 || (known != seen.end() && !known->second.empty()) || std::ranges::any_of(stages, &StageRead::done);
			facts.shutDown = std::ranges::any_of(stages, &StageRead::shutDown);
			facts.objectives = std::ranges::any_of(Objectives(a_quest), [](const auto& a_o) { return a_o.second != 0; });
			facts.held = HoldsThingOf(a_quest);
			facts.read = ReadBookOf(a_quest);
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto scene = player ? player->GetCurrentScene() : nullptr;
			facts.scene = (scene && scene->parentQuest == a_quest) || std::ranges::any_of(a_quest->scenes, [](const auto* a_s) { return a_s && a_s->isPlaying; });
			facts.otherScene = scene != nullptr;
			const auto ui = RE::UI::GetSingleton();
			facts.talk = !ui || ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME);
			facts.runOnce = a_quest->data.flags.any(RE::QuestFlag::kRunOnce);
			facts.leansOn = OthersLeanOn(a_quest);
			facts.moves = StartUpMoves(a_quest);
			const auto plan = PlanOf(a_quest, follower.Fills(id));
			facts.startable = plan.CanStart() && std::ranges::all_of(a_apart, [&](const QuestRunRules::LocHere& a_l) {
				return std::ranges::any_of(plan.steps, [&](const QuestRunRules::PlanStep& a_s) { return a_s.aliasId == a_l.aliasId && a_s.way == QuestRunRules::Way::kLoc; });
			});
			facts.taken = std::ranges::any_of(a_apart, [&](const QuestRunRules::LocHere& a_l) { return TakenElsewhere(a_quest, a_l); });
			facts.timed = TimedUpdate(a_quest);
			return facts;
		}

		// A location is given only at a start: a quest this game took as the run (it ran here with its own pick) that holds
		// locations other than the host's (a_apart) is stopped, to be started again for the run (once a run; its stages made
		// again after). True when stopped. A radiant job always; a shared quest only while our player has done nothing in it
		// and nothing hangs on it (QuestRunRules::JudgeRestart), once while the game runs: else it is left, for good unless the
		// reason only puts it off (QuestRunRules::Restarts), the log says why once per reason, and ForceFills says its
		// locations apart.
		bool RestartForLocations(RE::TESQuest* a_quest, const std::vector<QuestRunRules::LocHere>& a_apart, Clock::time_point a_now)
		{
			const auto id = a_quest->GetFormID();
			const auto cls = ClassOf(a_quest);
			if (a_apart.empty() || !LocationsRead() || (cls != Class::kRadiant && cls != Class::kShared)) {
				return false;
			}
			const bool startedHere = follower.CountsOf(id).startedHere;
			if (cls == Class::kRadiant && startedHere) {
				return false;
			}
			if (cls == Class::kShared) {
				auto       left = QuestRunRules::Left::kNot;
				const auto known = restarts.Known(id);
				if (known) {
					left = *known;
				} else if (startedHere) {
					left = QuestRunRules::Left::kStartedHere;
				} else {
					left = QuestRunRules::JudgeRestart(RestartFactsOf(a_quest, a_apart));
					// asked before the stop: a start refused after it would leave the quest stopped
					if (left == QuestRunRules::Left::kNot && !MayTouch(a_quest, Keeps::BeforeStart(a_quest, follower.NearAtWord(id) || NearLately(runsFrom)))) {
						left = QuestRunRules::Left::kMayNot;
					}
					restarts.Judged(id, left);
				}
				if (left != QuestRunRules::Left::kNot) {
					if (leftSaid.First(id, static_cast<std::uint32_t>(left), 0)) {
						++counts.restartsLeft;
						logs::info("Quests: {} (the host's run {}) keeps its own location here: {} (said once)", QuestName(id), follower.RunOf(id), QuestRunRules::LeftName(left));
					}
					return false;
				}
			}
			if (!follower.Restart(id, a_now)) {
				return false;
			}
			if (cls == Class::kShared) {
				restarts.Made(id);
				restartOpen.insert_or_assign(id, OpenRestart{ .since = a_now });
				NoteRan();  // before the stop: a save made from now on names it
			}
			const auto apartCount = a_apart.size();
			if (Run(std::format("stopquest {}", EditorId(a_quest)))) {
				++counts.restartsMade;
				logs::info("Quests: {} ran here with {} location(s) other than the host's run {}: stopped, to start again with the host's", QuestName(id), apartCount,
					follower.RunOf(id));
			} else {
				logs::warn("Quests: {} runs here with {} location(s) other than the host's run {}, and the game did not take its stop: it keeps its own", QuestName(id),
					apartCount, follower.RunOf(id));
			}
			return true;
		}

		// A location for the log: its form id, and its name when it has one here.
		std::string LocName(std::uint32_t a_locId)
		{
			const auto             loc = LocOf(a_locId);
			const std::string_view name = loc && loc->GetFullName() ? loc->GetFullName() : "";
			return name.empty() ? std::format("{:08X}", a_locId) : std::format("{:08X} ({})", a_locId, name);
		}

		// The run's references forced into the quest's aliases here where they do not hold. A reference not loaded here
		// (not persistent, its cell not loaded) is tried again FORCE_EVERY, said once per run and alias; a location that
		// differs (given only at a start) is said once per run and alias. Each forcing is said once per run, alias and
		// reference (a script that fills the alias again every time is not a line every 2 s).
		void ForceFills(RE::TESQuest* a_quest)
		{
			const auto id = a_quest->GetFormID();
			const auto fills = follower.Fills(id);
			if (!fills) {
				return;
			}
			const auto  compare = QuestRunRules::Against(*fills, ReadFills(a_quest));
			if (RestartForLocations(a_quest, compare.locs, Clock::now())) {
				return;
			}
			std::size_t forcedNow = 0;
			std::size_t sayForced = 0;
			for (const auto& f : compare.force) {
				const auto ref = RefOf(f.refId);
				if (!ref) {
					// counted once a run (the follower), said once a session for the quest, alias and reference
					if (follower.NotLoaded(id, f) && notLoadedSaid.First(id, f.aliasId, f.refId)) {
						logs::info("Quests: {} (the host's run {}): the host's reference {:08X} of its alias {} is not loaded here yet: forced once it is (said once)",
							QuestName(id), follower.RunOf(id), f.refId, f.aliasId);
					}
					continue;
				}
				a_quest->ForceRefIntoAlias(f.aliasId, ref);
				++forcedNow;
				sayForced += follower.Forced(id, f) ? 1 : 0;
			}
			counts.forced += forcedNow;
			for (const auto& l : compare.locs) {
				if (follower.LocApart(id, { l.aliasId, l.refId }) && locApartSaid.First(id, l.aliasId, l.refId)) {
					logs::warn("Quests: {} (the host's run {}): its location alias {} {} here, the host's holds {}; a location is given only at a start (said once)",
						QuestName(id), follower.RunOf(id), l.aliasId, l.ours != 0 ? "holds " + LocName(l.ours) : "is empty"s, LocName(l.refId));
				}
			}
			if (sayForced != 0) {
				logs::info("Quests: {} (the host's run {}): {} of its aliases given the host's reference here, {} the same already; {} the host's game made as it ran "
						   "and {} of plugins this game lacks stay this game's own",
					QuestName(id), follower.RunOf(id), forcedNow, compare.same, compare.runtime, compare.unknown);
			}
		}

		void Restore(Rewritten& a_rewritten)
		{
			for (auto& r : a_rewritten.rewrites) {
				r.alias->fillType = static_cast<RE::BGSBaseAlias::FILL_TYPE>(r.fillType);
				std::memcpy(reinterpret_cast<std::byte*>(r.alias) + r.offset, r.bytes.data(), r.size);
			}
			a_rewritten.rewrites.clear();
		}

		// The aliases' records of a quest started for a run put back (it runs, the start was given up).
		void RestoreRecords(RE::FormID a_quest)
		{
			for (auto it = rewritten.begin(); it != rewritten.end();) {
				if (it->quest == a_quest) {
					Restore(*it);
					it = rewritten.erase(it);
				} else {
					++it;
				}
			}
		}

		// Every record rewritten put back (before a load, a welcome, the session's end), and any older than its start can
		// take (a safety: a record is never left rewritten).
		void RestoreRecords(std::optional<Clock::time_point> a_olderThan = std::nullopt)
		{
			for (auto it = rewritten.begin(); it != rewritten.end();) {
				if (!a_olderThan || it->since < *a_olderThan) {
					Restore(*it);
					it = rewritten.erase(it);
				} else {
					++it;
				}
			}
		}

		// Records of quests that run now put back (the host's dev start at a place, and a friend's start for a run), and
		// any older than a start can take.
		void RestoreSettled(Clock::time_point a_now)
		{
			for (auto it = rewritten.begin(); it != rewritten.end();) {
				const auto quest = QuestOf(it->quest);
				if (!quest || Running(quest) || it->since < a_now - QuestRunRules::START_WAIT - std::chrono::seconds{ 5 }) {
					Restore(*it);
					it = rewritten.erase(it);
				} else {
					++it;
				}
			}
		}

		// The quest's aliases as their records have them (QuestRunRules::PlanStart).
		std::vector<QuestRunRules::AliasRecord> RecordsOf(RE::TESQuest* a_quest)
		{
			std::vector<QuestRunRules::AliasRecord> out;
			for (const auto alias : a_quest->aliases) {
				const bool loc = IsLocAlias(alias);
				if (!loc && !IsRefAlias(alias)) {
					continue;
				}
				out.push_back({ alias->aliasID, loc, FillTypeOf(alias), alias->flags.any(RE::BGSBaseAlias::FLAGS::kOptional) });
			}
			return out;
		}

		RE::BGSBaseAlias* AliasOf(RE::TESQuest* a_quest, std::uint32_t a_aliasId)
		{
			for (const auto alias : a_quest->aliases) {
				if (alias && alias->aliasID == a_aliasId) {
					return alias;
				}
			}
			return nullptr;
		}

		// One alias's record made a forced fill for a start (QuestRunRules::PlanStep): of a reference (its handle), of a
		// location (in the slot LocProbe found), or of none; as it was kept in a_done, to be put back.
		void RewriteAlias(Rewritten& a_done, RE::BGSBaseAlias* a_alias, const QuestRunRules::PlanStep& a_step)
		{
			static_assert(sizeof(RE::BGSRefAlias::GenericFillData) <= sizeof(Rewrite::bytes));
			Rewrite r;
			r.alias = a_alias;
			r.fillType = a_alias->fillType.underlying();
			if (a_step.location) {
				r.offset = LOC_SLOT_BASE + *locSlot * sizeof(std::uintptr_t);
				r.size = sizeof(std::uintptr_t);
			} else {
				const auto ref = static_cast<RE::BGSRefAlias*>(a_alias);
				r.offset = static_cast<std::size_t>(reinterpret_cast<std::byte*>(&ref->fillData) - reinterpret_cast<std::byte*>(a_alias));
				r.size = sizeof(ref->fillData);
			}
			const auto bytes = reinterpret_cast<std::byte*>(a_alias) + r.offset;
			std::memcpy(r.bytes.data(), bytes, r.size);
			a_done.rewrites.push_back(r);
			a_alias->fillType = RE::BGSBaseAlias::FILL_TYPE::kForced;
			if (a_step.location) {
				const auto loc = a_step.way == QuestRunRules::Way::kLoc ? LocOf(a_step.formId) : nullptr;
				const auto value = reinterpret_cast<std::uintptr_t>(loc);
				std::memcpy(bytes, &value, sizeof value);
			} else {
				const auto alias = static_cast<RE::BGSRefAlias*>(a_alias);
				std::memset(&alias->fillData, 0, sizeof(alias->fillData));
				if (a_step.way == QuestRunRules::Way::kRef) {
					if (const auto ref = RefOf(a_step.formId)) {
						alias->fillData.forced.forcedRef = ref->GetHandle();
					}
				}
			}
		}

		// Whether another quest of this game reserves the form (a reference or a location): a forced alias that does not allow
		// reserved ones does not fill with it, and the start fails (+3D7B90, ID 25064). The engine's reservation map, only
		// read (+3D5810, ID 25058; SE +375CF0, ID 24529).
		bool ReservedHere(std::uint32_t a_formId)
		{
			using func_t = bool (*)(std::uint32_t);
			static REL::Relocation<func_t> func{ REL::RelocationID(24529, 25058) };  // +3D5810; SE +375CF0
			return func(a_formId);
		}

		// The engine's own start: whether the game took it.
		bool StartEngine(RE::TESQuest* a_quest)
		{
			bool       result = false;
			const bool started = a_quest->EnsureQuestStarted(result, true);
			NoteThread();
			// the engine writes of a start (the records, the start, the forcing after) run from the tick: which thread that
			// was is said with each start, for the rig to read (NoteThread asserts it)
			lastStartThread = MainThread::IsMain() ? "main" : "off";
			return started || result;
		}

		// The start for a run, a_plan's fills in its aliases' records: whether the game took it (the records are put back once it
		// runs, or at once when it did not).
		bool StartGiven(RE::TESQuest* a_quest, const QuestRunRules::StartPlan& a_plan, bool a_near, Clock::time_point a_now)
		{
			const auto id = a_quest->GetFormID();
			Rewritten  done{ id, {}, a_now };
			for (const auto& step : a_plan.steps) {
				if (step.way == QuestRunRules::Way::kOwn) {
					continue;
				}
				if (const auto alias = AliasOf(a_quest, step.aliasId)) {
					RewriteAlias(done, alias, step);
				}
			}
			if (!MayTouch(a_quest, Keeps::BeforeStart(a_quest, a_near))) {
				Restore(done);
				return false;  // each player's own from the next frame (LookAtGuard)
			}
			busyWatch.Made(id, a_now);
			// a radiant job that ran here before starts afresh (the Story Manager resets one it starts again)
			if (ClassOf(a_quest) == Class::kRadiant && a_quest->alreadyRun && !a_quest->IsEnabled()) {
				a_quest->Reset();
			}
			if (!StartEngine(a_quest)) {
				Restore(done);
				return false;
			}
			if (!done.rewrites.empty()) {
				rewritten.push_back(std::move(done));
			}
			return true;
		}

		std::string Reserved(const QuestRunRules::StartPlan& a_plan)
		{
			std::string out;
			for (const auto& step : a_plan.steps) {
				if (step.way != QuestRunRules::Way::kOwn && step.formId != 0 && ReservedHere(step.formId)) {
					out += std::format("{}{}:{}{:08X}", out.empty() ? "" : ",", step.aliasId, step.location ? "L" : "", step.formId);
				}
			}
			return out.empty() ? "none"s : out;
		}

		QuestRunRules::StartPlan PlanOf(RE::TESQuest* a_quest, const std::vector<Fill>* a_fills)
		{
			return QuestRunRules::PlanStart(RecordsOf(a_quest), a_fills, locSlot.has_value(),
				[](std::uint32_t a_formId, bool a_location) { return a_location ? LocOf(a_formId) != nullptr : RefOf(a_formId) != nullptr; });
		}

		// Starts the quest here for the host's run (QuestRunRules::PlanStart): each alias the host's game filled with a
		// reference or a location this game has (loaded) is made a forced fill of it for the start (an optional one the
		// host left empty, a forced fill of none), so the quest's start-up stage and scripts run with the host's references
		// and locations, whatever filled them in the host's game (its conditions, the Story Manager's event, another alias);
		// its own pick stays in the rest (an actor the host's game created, a form not loaded here or of a plugin this game
		// lacks, a location while this game cannot write one). A plan that leaves an alias only the Story Manager's event
		// fills is not tried: the start would fail. The records are put back once the quest runs. The run is told how it
		// went (Follower::StartMade or StartFailed).
		void StartForRun(RE::TESQuest* a_quest, Clock::time_point a_now)
		{
			const auto id = a_quest->GetFormID();
			const auto plan = PlanOf(a_quest, follower.Fills(id));
			lastRun = std::format("{} run {}", QuestName(id), follower.RunOf(id));
			if (!plan.CanStart()) {
				++counts.cannotStart;
				follower.StartFailed(id, a_now, false);
				std::string aliases;
				for (const auto alias : plan.needsEvent) {
					aliases += std::format("{}{}", aliases.empty() ? "" : ",", alias);
				}
				logs::warn("Quests: {}: the host's run {} cannot start here: its aliases {} are filled only by the Story Manager's event, and the host's {} not "
						   "given here ({} not loaded or lacking{}); tried again when the host's fills change, {}",
					QuestName(id), follower.RunOf(id), aliases, plan.needsEvent.size() == 1 ? "is" : "are", plan.note.notLoaded,
					locSlot ? "" : ", locations not written in this game", ClassOf(a_quest) == Class::kRadiant ? "its stages dropped meanwhile" : "its stages made as they come");
				return;
			}
			const bool took = StartGiven(a_quest, plan, follower.NearAtWord(id) || NearLately(runsFrom), a_now);
			const bool onMain = MainThread::IsMain();
			logs::info("Quests: started {} here for the host's run {} with {} of its aliases given the host's references, {} of its location aliases the host's "
					   "locations and {} made empty as the host's ({} this game's own pick, {} of them not loaded here), on {} thread: {}",
				QuestName(id), follower.RunOf(id), plan.note.refs, plan.note.locs, plan.note.nones, plan.note.own, plan.note.notLoaded,
				onMain ? "the game's main" : "a thread other than the game's main", took ? "starting" : "the game would not start it");
			if (!took) {
				++counts.startFailed;
				const bool spent = follower.StartFailed(id, a_now, true);
				logs::info("Quests: {}: the game would not start the host's run {} here (an alias that is not optional did not fill; given this "
						   "game's reservations: {}): {}",
					QuestName(id), follower.RunOf(id), Reserved(plan),
					spent ? std::format("tried {} times with these fills, it waits for the host's to change", QuestRunRules::START_TRIES) : "tried again later"s);
				return;
			}
			counts.forcedAtStart += plan.note.refs;
			counts.locsAtStart += plan.note.locs;
			counts.ownAtStart += plan.note.own;
			follower.StartMade(id, plan.note);
		}

		// The shared quests stopped for the host's location that do not run again yet, in a session or not: one no start of the
		// host's is coming for is started with this game's own picks (QuestRunRules::JudgeOpen). It is our player's own quest,
		// so no guard of the session's is asked. A start the game refuses is tried again RETRY_EVERY, said once.
		void Reopen(bool a_mayCome, Clock::time_point a_now)
		{
			const auto before = restartOpen.size();
			for (auto it = restartOpen.begin(); it != restartOpen.end();) {
				const auto id = it->first;
				auto&      open = it->second;
				const auto quest = QuestOf(id);
				const auto next = QuestRunRules::JudgeOpen(HereRun(quest, false), follower.PhaseOf(id), a_mayCome, a_now - open.since);
				if (next == QuestRunRules::Open::kOver) {
					it = restartOpen.erase(it);
					continue;
				}
				++it;
				if (next != QuestRunRules::Open::kStart || a_now < open.next) {
					continue;
				}
				const bool first = open.next == Clock::time_point{};
				open.next = a_now + QuestRunRules::RETRY_EVERY;
				if (StartEngine(quest)) {
					++counts.restartsOwn;
					logs::warn("Quests: {} was stopped for the host's location, and no start with it came: started with this game's own picks", QuestName(id));
				} else if (first) {
					logs::warn("Quests: {} was stopped for the host's location, and the game would not start it again: tried again every {} s (said once)", QuestName(id),
						QuestRunRules::RETRY_EVERY.count());
				}
			}
			if (restartOpen.size() != before) {
				NoteRan();
			}
		}

		std::string_view AnswerName(std::uint8_t a_answer)
		{
			using A = Protocol::FriendRunAnswer;
			switch (a_answer) {
			case A::kTaken:
				return "it starts it with ours: its run is the session's";
			case A::kRunsHere:
				return "it runs it already, with its own";
			case A::kNotShared:
				return "it lacks the quest or doesn't share it";
			case A::kEnded:
				return "its world has finished that story";
			case A::kFar:
				return "the start would move its player, who is elsewhere";
			case A::kCannotFill:
				return "it lacks or can't give what the aliases hold";
			case A::kGameRefused:
				return "the game would not start it there";
			default:
				return "not now";
			}
		}

		// A friend's game: a quest our player started (no run of the host's, nothing the session said) is asked of the host's
		// game with what its aliases hold, so its picks are everyone's.
		void AskHost(const SendFn& a_send, RE::TESQuest* a_quest, Clock::time_point a_now)
		{
			const auto id = a_quest->GetFormID();
			const auto cls = ClassOf(a_quest);
			if ((cls != Class::kShared && cls != Class::kRadiant) || FormIds::IsRuntime(id) || !Running(a_quest) || maker.Has(id) || story.Begun(id)) {
				return;
			}
			if (cls == Class::kShared && std::ranges::any_of(view.All(), [&](const Entry& a_e) { return a_e.questId == id; })) {
				return;  // the session has the quest: it runs in the host's game, or did
			}
			const auto number = friendAsks.Ask(id, a_now);
			if (!number) {
				return;
			}
			Protocol::QuestRun run;
			run.questId = id;
			run.run = *number;
			run.flags = Protocol::QuestRun::kFilled;
			run.fills = QuestRuns::Sorted(ReadFills(a_quest));
			++friendCounts.asked;
			logs::info("Quests: {} started here: the host's game is asked to start it so ({})", QuestName(id), QuestRunRules::Describe(run.fills));
			a_send(Protocol::Encode(run, Protocol::MessageType::kFriendRun));
		}

		// The host's game: the next friend's start, made or turned down, and answered. Its start event then begins the run.
		void StartForFriend(const SendFn& a_send, bool a_busy, Clock::time_point a_now)
		{
			bool       late = false;
			// ... none of a story while our own oath in it is not answered: which side's quests are the group's is not known yet
			const auto run = friendStarts.Next(a_busy || sides.Waits(friendStarts.First()), a_now, late);
			if (!run) {
				return;
			}
			using A = Protocol::FriendRunAnswer;
			const auto quest = QuestOf(run->questId);
			auto       answer = static_cast<std::uint8_t>(A::kNotNow);
			if (!late) {
				const bool nearOurs = NearLately(run->playerId);
				const auto plan = quest ? PlanOf(quest, &run->fills) : QuestRunRules::StartPlan{};
				answer = QuestRunRules::JudgeFriendRun(HereRun(quest, nearOurs), run->fills, plan);
				if (answer == A::kTaken) {
					friendStarts.Made(*run);  // before the start: its events may come at once
					if (!StartGiven(quest, plan, nearOurs, a_now)) {
						friendStarts.Over(run->questId);
						answer = A::kGameRefused;
						logs::info("Quests: the game would not start {} for player {} (reserved here: {})", QuestName(run->questId), run->playerId, Reserved(plan));
					}
				}
			}
			++(answer == A::kTaken ? friendCounts.started : friendCounts.turnedDown);
			logs::info("Quests: player {} started {} ({}): {}", run->playerId, QuestName(run->questId), QuestRunRules::Describe(run->fills),
				answer == A::kTaken ? "started here with their picks" : std::format("not started here, the answer is that {}", AnswerName(answer)));
			a_send(Protocol::Encode(A{ run->playerId, run->questId, run->run, answer }));
		}

		// The session's word on a quest its run came to run here late (it was given up, or stopped to start again): what was
		// dropped meanwhile is made again (the maker judges each again; what this game has is passed over).
		void Rewant(std::uint32_t a_questId, Clock::time_point a_now)
		{
			std::size_t n = 0;
			for (const auto& e : view.All()) {
				if (e.questId == a_questId) {
					maker.Add(e, 0, a_now);
					++n;
				}
			}
			counts.rewanted += n;
			logs::info("Quests: {} runs here late as the host's run {}: the session's {} entries of it are made again as they apply",
				QuestName(a_questId), follower.RunOf(a_questId), n);
		}

		// The session's word on a quest of the host's runs is forgotten here (a radiant job begun again or stopped).
		void ForgetQuest(std::uint32_t a_questId)
		{
			view.Forget(a_questId);
			maker.Forget(a_questId);
			apart.Forget(a_questId);
			std::erase_if(heldStages, [&](const Entry& a_e) { return a_e.questId == a_questId; });
			std::erase_if(again, [&](const Again& a_a) { return a_a.entry.questId == a_questId; });
			std::erase_if(checks, [&](const Check& a_c) { return a_c.entry.questId == a_questId; });
		}

		// One quest of the catalog against the audit: the first few apart or missing are said in the log.
		void CheckAudit(RE::TESQuest* a_quest, Class a_class)
		{
			const auto id = a_quest->GetFormID();
			const auto name = EditorId(a_quest);
			const auto nearStages = QuestRules::NearStagesOf(QuestRules::STAGE_RULES, name);
			constexpr std::size_t SAY = 5;
			switch (QuestRules::CheckAudit(QuestRules::QUEST_AUDIT, id, a_class, nearStages)) {
			case QuestRules::AuditCheck::kSame:
				++auditSame;
				break;
			case QuestRules::AuditCheck::kApart:
				if (auditApart++ < SAY) {
					const auto row = QuestRules::AuditOf(id);
					const auto here = QuestRules::AuditOfClass(a_class, nearStages);
					logs::info("Quests: {} ({:08X}) is {}/{} here and {}/{} in the audit (its record changed by a mod?): judged by the record here", name, id,
						QuestRules::AuditVerdictName(here.verdict), QuestRules::AuditWhyName(here.why), QuestRules::AuditVerdictName(row->verdict),
						QuestRules::AuditWhyName(row->why));
				}
				break;
			case QuestRules::AuditCheck::kMissing:
				if (auditMissing++ < SAY) {
					logs::info("Quests: {} ({:08X}) of the base game is not in the audit: judged by its record", name, id);
				}
				break;
			case QuestRules::AuditCheck::kNotAudited:
				break;
			}
		}

		// A quest another plugin adds: whether it is shared here, and why not, where a player would miss it (it has an
		// objective). The base game's are in docs/QUEST-AUDIT.md.
		std::array<std::size_t, 3> addedCounts{};  // shared, the host's runs, with an objective and not shared
		void NoteAdded(const RE::TESQuest* a_quest, const QuestRules::Facts& a_facts, Class a_class)
		{
			constexpr std::size_t SAY = 100;
			if (a_class == Class::kShared || a_class == Class::kRadiant) {
				++addedCounts[a_class == Class::kShared ? 0 : 1];
				return;
			}
			if (a_facts.objective && addedCounts[2]++ < SAY) {
				logs::info("Quests: {} ({:08X}) of another plugin is each player's own here: {}", EditorId(a_quest), a_quest->GetFormID(), QuestRules::WhyNotShared(a_facts));
			}
		}

		std::uint64_t PrintOf(RE::TESQuest* a_quest, const QuestRules::Facts& a_facts)
		{
			PlanRules::Shape shape;
			shape.editorId = a_facts.editorId;
			shape.type = a_facts.type;
			shape.flags = a_facts.flags;
			for (const auto& s : Stages(a_quest)) {
				shape.stages.push_back({ s.index, s.startUp, s.shutDown });
			}
			for (const auto& [index, state] : Objectives(a_quest)) {
				shape.objectives.push_back(index);
			}
			for (const auto alias : a_quest->aliases) {
				if (alias) {
					shape.aliases.push_back({ alias->aliasID, IsLocAlias(alias) });
				}
			}
			std::ranges::sort(shape.aliases, {}, &PlanRules::Shape::Alias::id);
			return PlanRules::PrintOf(shape);
		}

		std::vector<std::uint16_t> StageNumbers(RE::TESQuest* a_quest)
		{
			std::vector<std::uint16_t> out;
			for (const auto& s : Stages(a_quest)) {
				out.push_back(s.index);
			}
			return out;
		}

		std::optional<std::uint16_t> StartUpStageOf(RE::TESQuest* a_quest)
		{
			const auto stages = Stages(a_quest);
			const auto it = std::ranges::find_if(stages, &StageRead::startUp);
			return it != stages.end() ? std::optional{ it->index } : std::nullopt;
		}

		// How each quest counts in this session: another version's is each player's own, then as the rules files say, then as
		// its record has it. A quest a file shares that is not shared by its record owes the others what it looks like.
		void Reclass()
		{
			for (auto& known : catalog) {
				const auto id = known.quest->GetFormID();
				known.cls = ModRules::ClassHere(known.record, modRules.Shares(id), ModRules::ApartHere(id, versions.Apart(id) || sidesApart.contains(id), modsGuard.Shares()));
				if (known.cls == Class::kShared && known.record != Class::kShared && !QuestRules::OfAuditedMaster(id) && !FormIds::IsRuntime(id) && !versions.Knows(id)) {
					const auto print = PrintOf(known.quest, FactsOf(known.quest));
					versions.SetOurs(id, print);
					planOwed.push_back({ id, print });
				}
			}
		}

		// The quests that are another in the session: each player's own here until it ends.
		void Part(const std::vector<std::uint32_t>& a_quests)
		{
			for (const auto id : a_quests) {
				const auto it = byId.find(id);
				if (it == byId.end()) {
					continue;
				}
				const auto& known = catalog[it->second];
				if (versions.NoRoom(id)) {
					if (!std::exchange(noRoomSaid, true)) {
						logs::warn("Quests: {} ({:08X}) can't be compared with the session's, which has no room for more quests of mods: it and any others like it stay each player's own",
							QuestName(id), id);
					}
					continue;
				}
				const auto        file = known.quest->GetFile(0);
				const std::string plugin = file ? std::string{ file->GetFilename() } : std::string{};
				logs::warn("Quests: {} ({:08X}) of {} is another here than in the session, another version of the mod: it stays each player's own", QuestName(id), id,
					plugin.empty() ? "a mod" : plugin);
				if (!plugin.empty() && partedSaid.insert(plugin).second) {
					partedPlugins.push_back(plugin);
				}
			}
			Reclass();
		}

		// The session is over (or another begins): every quest as its record has it, and no other game's word on any.
		void Unpart()
		{
			partedPlugins.clear();
			partedSaid.clear();
			noRoomSaid = false;
			modsGuard.EndSession();
			planSaid = false;
			worldOwed.clear();
			versions.EndSession();
			modRules.Use({});
			warnings.Clear();
			sides.Clear();
			sidesApart.clear();
			leaders.Clear();
			guarded.clear();
			sidesOn.reset();
			sideAsks.clear();
			sideNotices.clear();
			sideHeld.clear();
			Reclass();
		}

		void NoteLeaders();
		void Catalog()
		{
			if (!catalog.empty()) {
				return;
			}
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return;
			}
			std::vector<QuestRules::BitSample> samples;
			for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
				if (!quest) {
					continue;
				}
				const auto facts = FactsOf(quest);
				const auto cls = QuestRules::Classify(facts);
				if (!QuestRules::OfAuditedMaster(quest->GetFormID())) {
					NoteAdded(quest, facts, cls);
					if ((cls == Class::kShared || cls == Class::kRadiant) && !FormIds::IsRuntime(quest->GetFormID())) {
						versions.SetOurs(quest->GetFormID(), PrintOf(quest, facts));
					}
				}
				byId[quest->GetFormID()] = catalog.size();
				catalog.push_back({ quest, cls, cls });
				++classCounts[static_cast<std::size_t>(cls)];
				CheckAudit(quest, cls);
				if (quest->data.questType.underlying() != 0) {
					const auto stages = Stages(quest);
					QuestRules::BitSample sample;
					sample.running = quest->IsEnabled();
					sample.neverRun = !quest->IsEnabled() && !quest->IsCompleted() && !quest->alreadyRun && quest->GetCurrentStageID() == 0;
					sample.current = quest->GetCurrentStageID();
					sample.doneCount = static_cast<std::size_t>(std::ranges::count_if(stages, &StageRead::done));
					sample.currentDone = std::ranges::any_of(stages, [&](const StageRead& a_s) { return a_s.index == sample.current && a_s.done; });
					samples.push_back(sample);
				}
			}
			bit = QuestRules::JudgeBit(samples);
			bitLies = !bit->trusted;
			logs::info("Quests: the audit says the same of {} base game quests here; {} apart, {} not in it ({} in the audit)", auditSame, auditApart, auditMissing,
				QuestRules::QUEST_AUDIT.size());
			logs::info("Quests: {} quests ({} shared, {} each player's own, {} radiant, {} misc, {} untyped, {} without an editor ID); "
					   "the stages' done bit is {} ({} of {} running quests read their current stage done, {} never run read a stage done)",
				catalog.size(), classCounts[0], classCounts[1], classCounts[2], classCounts[3], classCounts[4], classCounts[5],
				bit->trusted ? "trusted" : "NOT trusted: only stages seen set and current stages count as done", bit->currentDone, bit->currentChecked, bit->neverRunWithDone);
			logs::info("Quests: of other plugins {} are shared, {} as the host's runs; {} with an objective are each player's own", addedCounts[0], addedCounts[1], addedCounts[2]);
			ProbeLocations(data);
			NoteLeaders();  // the host's rows may have come with the welcome, before the first look at our own quests
		}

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

		// A failed objective is made by the game's own SetObjectiveFailed (the script command beside GetObjectiveFailed,
		// as SetObjectiveCompleted makes a completed one), when this game's command table has it with the parameters
		// SetObjectiveCompleted takes (a quest, an objective, a flag): read once at Install, and said in the log.
		bool canFailObjective = false;

		bool FailObjectiveCommand()
		{
			const auto fail = RE::SCRIPT_FUNCTION::LocateScriptCommand("SetObjectiveFailed");
			const auto complete = RE::SCRIPT_FUNCTION::LocateScriptCommand("SetObjectiveCompleted");
			const auto sameParams = [&] {
				if (!fail || !complete || !fail->executeFunction || fail->numParams != complete->numParams || fail->numParams != 3 || !fail->params ||
					!complete->params) {
					return false;
				}
				for (std::uint16_t i = 0; i < fail->numParams; ++i) {
					if (fail->params[i].paramType.get() != complete->params[i].paramType.get()) {
						return false;
					}
				}
				return fail->params[0].paramType.get() == RE::SCRIPT_PARAM_TYPE::kQuest;
			}();
			if (sameParams) {
				logs::info("Quests: the game's SetObjectiveFailed takes a quest, an objective and a flag: a failed objective is made here");
			} else {
				logs::warn("Quests: the game's SetObjectiveFailed is {} (parameters: {}); a failed objective is counted, not made (failedKept=)",
					fail ? "not as SetObjectiveCompleted" : "not there", fail ? fail->numParams : 0);
			}
			return sameParams;
		}

		// A failed end: the console has no command for it (a quest fails by its stage's log entry, which `setstage` runs as
		// it ran where it failed), so a quest the session's word has failed and whose stages did not fail here (one held
		// far and given up, a branch this game took another way) is failed as the stage path does it (+3E1F60): TESQuest::
		// SetFailed marks it failed and completed, saves its flags, shows the notice and takes it off the active quests
		// (a miscellaneous one: neither), then the player's list of quest targets drops it. The session's past is made
		// without the notice (QuestRules::HowToFail). Never on a quest that completed here: its end was the other way.
		// Nothing of it is said back: neither function sends a stage or start/stop event, and the poll reads the failed
		// end, which the session's word holds already.
		QuestRules::FailWay FailHere(RE::TESQuest* a_quest, std::uint32_t a_reporter)
		{
			const auto way = QuestRules::HowToFail(a_quest->IsCompleted(), Failed(a_quest), a_reporter);
			if (way == QuestRules::FailWay::kKept) {
				return way;
			}
			if (way == QuestRules::FailWay::kTold) {
				using SetFailed = void (*)(RE::TESQuest*, bool);
				static REL::Relocation<SetFailed> setFailed{ REL::RelocationID(24469, 24988) };  // +3D03D0; SE +370020
				setFailed(a_quest, true);
			} else {
				// engine-direct: SetFailed always shows its notice, not wanted for the past; its other steps, in its order, +3D03D0
				a_quest->data.flags.set(RE::QuestFlag::kFailed, RE::QuestFlag::kCompleted);
				a_quest->AddChange(RE::TESQuest::ChangeFlags::kQuestFlags);
				if (a_quest->GetType() != RE::QUEST_DATA::Type::kMiscellaneous) {
					// engine-direct: as above, +3D03D0
					a_quest->data.flags.reset(RE::QuestFlag::kActive);
				}
			}
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				using DropTargets = void (*)(RE::PlayerCharacter*, RE::TESQuest*);
				static REL::Relocation<DropTargets> dropTargets{ REL::RelocationID(39440, 40516) };  // +74B6A0; SE +6A4490
				dropTargets(player, a_quest);
			}
			return way;
		}

		// A game write made here asserts the main thread (MainThread::Assert: off it, logged once and counted, offmain=).
		void NoteThread()
		{
			MainThread::Assert("Quests: a console command run");
		}

		// False only when the game made no script to run it in (norun). A command the console could not compile is not
		// seen here: what is made is read again after CHECK_AFTER (unmade), and a stage that never reads done is stuck.
		bool Run(const std::string& a_command)
		{
			NoteThread();
			if (!Console::Run(a_command).empty()) {  // the reason it did not run; empty when it did
				++counts.noRun;
				return false;
			}
			return true;
		}

		QuestRules::Place PlaceOf(const RE::TESObjectREFR* a_ref)
		{
			QuestRules::Place place;
			const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
			if (!cell) {
				return place;
			}
			const auto world = a_ref->GetWorldspace();
			place.space = cell->IsInteriorCell() || !world ? cell->GetFormID() : world->GetFormID();
			const auto at = a_ref->GetPosition();
			place.x = at.x;
			place.y = at.y;
			place.z = at.z;
			return place;
		}

		bool Near(std::uint32_t a_playerId)
		{
			if (a_playerId == 0) {
				return false;
			}
			const auto standIn = RemotePlayers::StandInOf(a_playerId);
			const auto player = Player();
			if (!standIn || standIn->IsDisabled() || standIn->IsDeleted() || !standIn->Is3DLoaded() || !player) {
				return false;
			}
			const auto a = PlaceOf(player);
			const auto b = PlaceOf(standIn.get());
			return a.space != 0 && a.space == b.space && std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) <= QuestRules::NEAR_FRIEND;
		}

		// Whether that stage takes our player home from where they are (QuestRules::HOMES).
		bool TakesHome(const RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			const auto player = Player();
			return player && QuestRules::TakesHome(EditorId(a_quest), a_stage, PlaceOf(player).space);
		}

		// Whether our player is in the room that stage shuts (QuestRules::ROOMS). On a loading screen they are not: their own walk sets it.
		bool InRoom(const QuestRules::RoomStage& a_room)
		{
			const auto player = Player();
			const auto cell = player ? player->GetParentCell() : nullptr;
			const auto data = RE::TESDataHandler::GetSingleton();
			return cell && data && cell->GetFormID() == data->LookupFormID(a_room.cell, a_room.plugin);
		}

		// Whether a_playerId was near ours as their word came: now, or read so within NEAR_LATELY before (a stage that
		// moves its doer has moved their stand-in by the time its word is read here).
		bool NearLately(std::uint32_t a_playerId) { return Near(a_playerId) || friends.Lately(a_playerId); }

		// The time since the last call that was no play is counted out of the waits: every frame, a loading one too, and before
		// a word of the session is judged (it is handled before the frame's own work).
		void CountPlay(Clock::time_point a_now)
		{
			const auto ui = RE::UI::GetSingleton();
			const auto idle = friends.Count(a_now, !LocalPlayer::InWorld() || (ui && ui->GameIsPaused()));
			maker.NotPlayed(idle, a_now);
			follower.NotPlayed(idle, a_now);
		}

		// A stage row's effect on the player, for the log.
		std::string_view EffectOf(const Entry& a_entry)
		{
			const auto quest = QuestOf(a_entry.questId);
			const auto row = quest ? RowNow(quest, a_entry.index) : nullptr;
			return row ? QuestRules::EffectName(row->effect) : "moves the player"sv;
		}

		// The effect of a quest's start-up stage on the player, for the log.
		std::string_view StartUpEffectOf(const RE::TESQuest* a_quest)
		{
			const auto row = QuestRules::StartUpRowOf(QuestRules::STAGE_RULES, EditorId(a_quest));
			return row ? QuestRules::EffectName(row->effect) : "moves the player"sv;
		}

		std::set<std::pair<std::uint32_t, std::uint16_t>> roomWaits;  // ROOM_WAITS said to wait

		// What this game reads of one thing the session says (QuestRules::Judge).
		QuestRules::Here Look(const Entry& a_entry, std::uint32_t a_reporter)
		{
			QuestRules::Here here;
			const auto quest = QuestOf(a_entry.questId);
			if (!quest) {
				return here;
			}
			here.exists = true;
			here.cls = ClassOf(quest);
			if (SharedHere(quest, here.cls)) {
				here.cls = Class::kShared;  // a radiant job this game runs as the session's run
			}
			// ... or, in the host's game, a friend's start of it waits or is under way
			here.hold = host ? friendStarts.Waits(quest->GetFormID()) || (friendStarts.StarterOf(quest->GetFormID()) != 0 && quest->IsEnabled() && StartUnderWay(quest)) :
			                   follower.Hold(quest->GetFormID());
			// ... or how our player stands in its story is not known yet, or its side is the group's since a moment only
			here.hold = here.hold || sides.Waits(quest->GetFormID()) || sides.Settles(quest->GetFormID(), Clock::now());
			here.started = Started(quest);
			const bool brings = sides.Brings(quest->GetFormID());
			here.caughtUp = brings || story.Begun(quest->GetFormID());
			here.beforeOath = brings && a_reporter == 0 && !here.started && Current(quest) == 0 && a_entry.kind == Entry::kStage && !sides.Oath(quest->GetFormID(), a_entry.index);
			here.beforeOath = here.beforeOath || (a_entry.kind == Entry::kStage && !here.started && Current(quest) == 0 && sides.Already(quest->GetFormID(), a_entry.index));
			here.sessionEnded = view.Known(Entry{ a_entry.questId, Entry::kCompleted, 0, 0 }) || view.Known(Entry{ a_entry.questId, Entry::kFailed, 0, 0 });
			here.current = Current(quest);
			switch (a_entry.kind) {
			case Entry::kStage:
				here.has = StageDone(quest, a_entry.index);
				here.hold = here.hold || Apocrypha::WaitsTillLeft(EditorId(quest), a_entry.index);  // what a friend's leaving ends there
				if (const auto wait = here.started && !here.has ? QuestRules::RoomWaitOf(EditorId(quest), a_entry.index) : nullptr) {
					const auto now = QuestRules::WaitIn(InRoom(wait->at), StageDone(quest, wait->until) || view.Known(Entry{ a_entry.questId, Entry::kStage, wait->until, 0 }));
					here.waitOver = now == QuestRules::WaitNow::kPass;
					here.hold = here.hold || now == QuestRules::WaitNow::kWait;
					if (now == QuestRules::WaitNow::kWait && roomWaits.insert({ a_entry.questId, a_entry.index }).second) {
						logs::info("Quests: {} stage {} waits here until our player is in the room it needs", QuestName(a_entry.questId), a_entry.index);
					}
				}
				here.otherEnd = !here.has && (EndsAnotherWay(quest, a_entry.index) || BranchRules::OtherAnswer(EditorId(quest), a_entry.index, Done));
				{
					const auto row = RowNow(quest, a_entry.index);
					const auto file = FileRule(quest, a_entry.index);
					here.rule = ModRules::VerdictHere(file.treat, row ? std::optional{ row->verdict } : std::nullopt);
					here.begins = row && here.rule && QuestRules::BeginsScene(EditorId(quest), a_entry.index, row->effect, !here.started && StartUpRowNow(quest));
					here.holdsDoerOnly = here.rule && row && QuestRules::HoldsItsDoerOnly(EditorId(quest), a_entry.index);
					if (const auto room = here.rule ? QuestRules::RoomOf(EditorId(quest), a_entry.index) : nullptr) {
						here.outOfRoom = !InRoom(*room);
					}
					here.reporterNear = here.rule && (Near(a_reporter) || TakesHome(quest, a_entry.index));
					if (const auto ending = here.rule && !here.has ? QuestRules::EndingOf(EditorId(quest), a_entry.index) : nullptr; ending && !StageDone(quest, ending->begin)) {
						here.notBegun = ending->onlyBegun;
					} else if (ending && here.started) {
						const auto map = RE::ControlMap::GetSingleton();
						here.ending = ending;
						here.canMove = !map || map->IsMovementControlsEnabled();
					}
					if (file.treat == ModRules::Treat::kEveryone && a_reporter != 0 && !here.hold && QuestRules::Judge(a_entry, a_reporter, here) == QuestRules::Verdict::kMake) {
						bool fresh = false;
						here.hold = warnings.Holds(a_entry.questId, a_entry.index, file.warn, Clock::now(), fresh);
						if (fresh) {
							++warned;
							logs::info("Quests: {} stage {} takes our player along in {} s, by its plugin's rules file", QuestName(a_entry.questId), a_entry.index, file.warn);
							NoteThread();
							RE::SendHUDMessage::ShowHUDMessage(Text::Format("quest.everyone_moves", { { "seconds", std::to_string(file.warn) } }).c_str(), nullptr, false);
						}
					}
				}
				break;
			case Entry::kObjective:
				here.has = !QuestRules::ObjectiveToMake(a_entry, ObjectiveState(quest, a_entry.index), here.current, quest->IsCompleted()).Any();
				break;
			case Entry::kCompleted:
				here.has = quest->IsCompleted();
				break;
			case Entry::kFailed:
				here.has = Failed(quest);
				break;
			default:
				break;
			}
			if (here.started && a_entry.kind != Entry::kObjective) {
				const auto scene = QuestRules::SceneOn(EditorId(quest), [&](std::uint16_t a_stage) { return StageDone(quest, a_stage); });
				if (scene && (a_entry.kind != Entry::kStage || a_entry.index > scene->end)) {
					const auto map = RE::ControlMap::GetSingleton();
					here.scene = scene;
					here.canMove = !map || map->IsMovementControlsEnabled();
				}
			}
			return here;
		}

		void CheckLater(const Entry& a_entry)
		{
			if (checks.size() < MAX_CHECKS) {
				checks.push_back({ a_entry, Clock::now() + CHECK_AFTER });
			}
		}

		// Whether the session's steps wait for what our player is in the middle of (BusyRules).
		bool PlayerBusy(Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto ui = RE::UI::GetSingleton();
			const auto scene = player ? player->GetCurrentScene() : nullptr;
			const auto quest = scene && scene->parentQuest ? scene->parentQuest->GetFormID() : 0u;
			const auto container = ui && ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME) ? RE::TESObjectREFR::LookupByHandle(RE::ContainerMenu::GetTargetRefHandle()) : nullptr;
			const bool holder = container && PutByRules::IsHolder(container->GetFormID());
			const bool holds = busyWatch.Holds({ .talking = ui && ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME),
												   .holder = holder,
												   .scene = scene ? scene->GetFormID() : 0u,
												   .sceneQuest = quest,
												   .sceneQuestWaiting = quest != 0 && maker.Has(quest) },
				a_now);
			const bool waits = holds && maker.Size() != 0;
			if (waits != busyHolds) {
				busyHolds = waits;
				if (waits) {
					++counts.busyWaits;
					logs::info("Quests: our player is in a {}: what the session said ({} waiting) is made after it",
						holder || busyWatch.AwaitsHolder() ? "container a quest opened for them" : scene ? "scene" : "talk", maker.Size());
				} else {
					logs::info("Quests: our player's talk, scene or container no longer holds what the session said back ({} waiting)", maker.Size());
				}
			}
			return holds;
		}

		// Makes one thing of the session's word here, by the game's own console command (a failed end: FailHere). a_reporter:
		// who did it now, 0 for the session's past. a_nearAtStep: they were near ours as they did it. a_came: when its word was heard.
		void Make(const Entry& a_entry, std::uint32_t a_reporter, bool a_nearAtStep, Clock::time_point a_came)
		{
			const auto quest = QuestOf(a_entry.questId);
			if (!quest) {
				return;
			}
			const auto name = EditorId(quest);
			switch (a_entry.kind) {
			case Entry::kStage:
				if (!MayTouch(quest, Keeps::BeforeStage(quest, a_entry.index, Withholds(quest->GetFormID(), a_reporter),
										 !QuestRules::HoldsItsDoerOnly(name, a_entry.index) &&
											 (a_nearAtStep || Near(a_reporter) || TakesHome(quest, a_entry.index) || ModRules::TakesAlong(FileRule(quest, a_entry.index).treat, a_reporter == 0)),
										 a_reporter != 0, a_came))) {  // what its fragment would take from our player stays theirs
					return;  // each player's own from the next frame (LookAtGuard)
				}
				guard.Made(a_entry, PlaceOf(Player()), Clock::now());
				busyWatch.Made(quest->GetFormID(), Clock::now());
				warnings.Made(a_entry.questId, a_entry.index);
				if (Run(std::format("setstage {} {}", name, a_entry.index))) {
					if (PutByRules::Opens(name, a_entry.index)) {
						busyWatch.Opens(Clock::now());
					}
					++counts.made;
					{
						std::lock_guard guard{ branchLock };
						branches.Made(name, a_entry.index);
					}
					lastMade = std::format("{} {}", name, a_entry.index);
					logs::info("Quests: made {} stage {} here (the session's word)", name, a_entry.index);
					Crossings::Made(a_entry.questId, a_entry.index, a_reporter);
				}
				break;
			case Entry::kObjective:
				{
					const auto ours = ObjectiveState(quest, a_entry.index);
					const auto make = QuestRules::ObjectiveToMake(a_entry, ours, Current(quest), quest->IsCompleted());
					bool       ran = false;
					if (make.show && (make.end != 2 || canFailObjective || QuestBook::End(ours) == 0)) {  // a failed one we could not fail again stays as it is
						ran = Run(std::format("setobjectivedisplayed {} {} 1", name, a_entry.index)) || ran;
					}
					if (make.end == 1) {
						ran = Run(std::format("setobjectivecompleted {} {} 1", name, a_entry.index)) || ran;
					} else if (make.end == 2) {
						if (canFailObjective) {
							ran = Run(std::format("setobjectivefailed {} {} 1", name, a_entry.index)) || ran;
						} else {
							++counts.failedKept;  // this game's command table has no SetObjectiveFailed as expected (said at Install)
						}
					}
					if (ran) {
						++counts.made;
						lastMade = std::format("{} objective {}", name, a_entry.index);
						logs::info("Quests: made {} objective {} state {} here (the session's word, read at stage {}; it was {})", name, a_entry.index,
							QuestBook::MergeObjective(ours, a_entry.value), a_entry.stage, ours);
						CheckLater(a_entry);
					}
					break;
				}
			case Entry::kCompleted:
				if (Run(std::format("completequest {}", name))) {
					++counts.made;
					lastMade = std::format("{} completed", name);
					logs::info("Quests: completed {} here (the session's word)", name);
					CheckLater(a_entry);
				}
				break;
			case Entry::kFailed:
				NoteThread();
				if (const auto way = FailHere(quest, a_reporter); way != QuestRules::FailWay::kKept) {
					++counts.made;
					++counts.failedMade;
					lastMade = std::format("{} failed", name);
					logs::info("Quests: failed {} here (the session's word; its stages did not fail it here; {})", name,
						way == QuestRules::FailWay::kTold ? "with the game's notice" : "the session's past, no notice");
					CheckLater(a_entry);
				} else {
					++counts.failedKept;
					logs::info("Quests: {} failed in the session's word but completed here: kept as it is", name);
				}
				break;
			default:
				break;
			}
		}

		// ---- what a dropped stage still owes (QuestRules::STAGE_OWED) ----

		RE::TESWordOfPower* WordOf(std::uint32_t a_form) { return RE::TESForm::LookupByID<RE::TESWordOfPower>(a_form); }

		// Known and unlocked are form flags the game saves with the player's: 0x40 (+1E6150, read by GetKnown) and 0x10000
		// (+1E6190; Game.IsWordUnlocked, +A25940, reads it).
		bool WordUnlocked(const RE::TESWordOfPower* a_word) { return (a_word->formFlags & 0x10000) != 0; }

		// A word owed: Game.TeachWord (+A25690: known, its shout given to the player) then Game.UnlockWord (+A257E0), the
		// calls the stage's own fragment makes, by the script engine.
		bool AskWord(const char* a_function, RE::TESWordOfPower* a_word)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			return vm && vm->DispatchStaticCall("Game", a_function, RE::MakeFunctionArguments(static_cast<RE::TESWordOfPower*>(a_word)), none);
		}

		void StepWords(Clock::time_point a_now)
		{
			for (auto it = owedWords.begin(); it != owedWords.end();) {
				const auto word = WordOf(it->form);
				const auto step = word ? QuestRules::NextWordStep(word->GetKnown(), WordUnlocked(word), it->taught, it->unlocked, it->unlock) : QuestRules::WordStep::kDone;
				if (step == QuestRules::WordStep::kTeach) {
					it->taught = AskWord("TeachWord", word);
				} else if (step == QuestRules::WordStep::kUnlock) {
					it->unlocked = AskWord("UnlockWord", word);
				} else if (step == QuestRules::WordStep::kDone) {
					if (word) {
						++counts.owedWords;
						logs::info("Quests: the word {} ({:08X}) is taught{} here: {} stage {} {}", it->word, it->form, it->unlock ? " and unlocked" : "", it->quest, it->stage,
							it->talk ? "came with it in a friend's talk" : "teaches it, and was not made here");
					}
					it = owedWords.erase(it);
					continue;
				}
				if (a_now - it->since >= OWED_WAIT) {
					logs::warn("Quests: the word {} ({:08X}) that {} stage {} teaches could not be taught here in {} s (known={} unlocked={})", it->word, it->form,
						it->quest, it->stage, OWED_WAIT.count(), word->GetKnown() ? 1 : 0, WordUnlocked(word) ? 1 : 0);
					wordsLost.insert(it->form);
					it = owedWords.erase(it);
					continue;
				}
				++it;
			}
		}

		// A thing a stage left out here switches (QuestRules::STAGE_SWITCHES), by the script engine's own Enable and Disable, as the
		// fragment does: asked for until the game says it is so.
		std::vector<QuestRules::StageSwitch> SwitchesNow(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			return QuestRules::SwitchesOf(QuestRules::STAGE_SWITCHES, EditorId(a_quest), a_stage, [&](std::uint16_t a_later) {
				return StageDone(a_quest, a_later) || view.Known(Entry{ a_quest->GetFormID(), Entry::kStage, a_later, 0 }) != nullptr;
			}, [](std::string_view a_other) {
				const auto other = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_other);
				return other && (Ran(other) || view.Reached(other->GetFormID(), 0));
			});
		}

		void StepSwitches(Clock::time_point a_now)
		{
			std::erase_if(owedSwitches, [&](OwedSwitch& a_o) {
				const auto& row = a_o.row;
				const auto  quest = QuestOf(a_o.quest);
				const auto  still = quest ? SwitchesNow(quest, row.stage) : std::vector<QuestRules::StageSwitch>{};
				if (std::ranges::none_of(still, [&](const auto& a_s) { return a_s.ref == row.ref; })) {
					return true;  // a later stage has the word now
				}
				const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(row.ref);
				if (ref && ref->IsDeleted()) {
					return true;
				}
				if (ref && ref->IsDisabled() != row.on) {
					++counts.owedSwitches;
					logs::info("Quests: {:08X}{} is {} here: {} stage {} does that, and was not made here", row.ref, row.what.empty() ? "" : std::format(" ({})", row.what), row.on ? "on" : "off",
						row.editorId, row.stage);
					return true;
				}
				if (!a_o.asked) {
					if (const auto to = ref && row.on && row.to != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(row.to) : nullptr) {
						ActionLog::Did("move to a reference", ref);
						ref->MoveTo(to);  // as the fragment does, while it is off still
					}
					a_o.asked = ref && (row.on ? Keeps::Enable(ref) : Keeps::Disable(ref));
				}
				if (a_now - a_o.since < OWED_WAIT) {
					return false;
				}
				logs::warn("Quests: {:08X}, which {} stage {} switches {}, could not be switched here in {} s ({})", row.ref, row.editorId, row.stage, row.on ? "on" : "off", OWED_WAIT.count(),
					ref ? "the game would not" : "it is not in this game");
				return true;
			});
		}

		// A stage of the session's that was dropped here, or is below the one its quest is at here: what its fragment would
		// have done for good is done without it. Asked again with every word of that stage (a join, a load): what the player
		// has, and a quest that ran, are left as they are.
		void PayOwed(const Entry& a_entry, std::uint32_t a_reporter, Clock::time_point a_now)
		{
			const auto quest = QuestOf(a_entry.questId);
			if (!quest) {
				return;
			}
			for (const auto& row : SwitchesNow(quest, a_entry.index)) {
				std::erase_if(owedSwitches, [&](const OwedSwitch& a_o) { return a_o.row.ref == row.ref; });
				const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(row.ref);
				if (!ref || (!ref->IsDeleted() && ref->IsDisabled() == row.on)) {  // one picked up since is gone for good
					owedSwitches.push_back({ .row = row, .quest = a_entry.questId, .since = a_now });
				}
			}
			for (const auto& owed : QuestRules::OwedOf(QuestRules::STAGE_OWED, EditorId(quest), a_entry.index)) {
				if (owed.kind == QuestRules::OwedKind::kWord) {
					const auto word = WordOf(owed.form);
					if (word && !(word->GetKnown() && WordUnlocked(word)) && std::ranges::none_of(owedWords, [&](OwedWord& a_w) { return a_w.form == owed.form && (a_w.unlock = true); })) {
						owedWords.push_back({ owed.form, std::string{ owed.what }, EditorId(quest), a_entry.index, a_now });
					}
					continue;
				}
				if (owed.kind == QuestRules::OwedKind::kItem) {
					if (!Withholds(a_entry.questId, a_reporter)) {
						QuestGifts::Owe(a_entry.questId, a_entry.index, owed.form, owed.count, owed.instead);  // once: known by its co-save
					}
					continue;
				}
				const auto next = QuestOf(owed.form);
				if (!next || !QuestRules::SameName(EditorId(next), owed.what) || !QuestRules::StartsOwed(Look(Entry{ owed.form, Entry::kStage, 0, 0 }, 0))) {
					continue;
				}
				NoteThread();
				// the engine's own start: nothing on a quest that runs, refused for one that runs once and has (+3D0CB0)
				bool       result = false;
				if (!MayTouch(next, Keeps::BeforeStart(next, false))) {  // owed by a stage not made here: its player is elsewhere
					continue;
				}
				const bool took = next->EnsureQuestStarted(result, true) || result;
				++(took ? counts.owedStarts : counts.owedRefused);
				logs::info("Quests: {} here: {} stage {} starts it, and was not made here: {}", took ? "started " + std::string{ owed.what } : std::string{ owed.what } + " not started",
					QuestName(a_entry.questId), a_entry.index, took ? "its own stages follow as they come" : "the game would not (an alias it needs did not fill)");
			}
		}

		std::int64_t Carried(RE::TESBoundObject* a_base)
		{
			const auto player = Player();
			if (!player || !a_base) {
				return 0;
			}
			const auto held = player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == a_base; });
			const auto it = held.find(a_base);
			return it != held.end() ? it->second : 0;
		}

		RE::TESQuest* QuestNamed(std::string_view a_editorId)
		{
			const auto it = std::ranges::find_if(catalog, [&](const auto& a_known) { return QuestRules::SameName(EditorId(a_known.quest), a_editorId); });
			return it != catalog.end() ? it->quest : nullptr;
		}

		// Before an entry of the session's past that ends a quest is made here: what the quest's object would have given our
		// player, and a later quest needs (QuestRules::HandsOver). The alias still holds it: its own reference is given.
		void HandOver(RE::TESQuest* a_quest, const Entry& a_entry, std::uint32_t a_reporter, Clock::time_point a_now)
		{
			for (const auto& thing : QuestRules::HandedBy(QuestRules::HANDED_THINGS, EditorId(a_quest), a_entry)) {
				const auto needs = QuestNamed(thing.needs);
				if (!needs) {
					continue;
				}
				const auto ref = a_quest->GetAliasedRef(thing.alias).get();
				const auto base = ref ? ref->GetBaseObject() : nullptr;
				const auto known = [&](Entry::Kind a_kind, std::uint16_t a_index) { return view.Known(Entry{ needs->GetFormID(), a_kind, a_index, 0 }) != nullptr; };
				if (!QuestRules::HandsOver({ .past = a_reporter == 0,
						.needDone = StageDone(needs, thing.until) || needs->IsCompleted(),
						.sessionPast = known(Entry::kStage, thing.until) || known(Entry::kCompleted, 0) || known(Entry::kFailed, 0),
						.has = Carried(base) > 0,
						.given = std::ranges::any_of(handed, [&](const Handed& a_h) { return a_h.quest == a_quest->GetFormID() && a_h.alias == thing.alias; }) })) {
					continue;
				}
				const auto what = QuestRules::HandOf(base != nullptr, ref && (ref->GetFormFlags() & RE::TESForm::RecordFlags::kTemporary) != 0);
				const bool kind = what == QuestRules::Hand::kKind;
				const bool asked = kind || (what == QuestRules::Hand::kThing && Keeps::HandOver(ref.get()));
				counts.handedNot += asked ? 0 : 1;
				handed.push_back({ a_quest->GetFormID(), thing.alias, base, a_now, !asked, kind });
				if (kind) {
					logs::info("Quests: {} ends here as the session's past while it still starts, and {} needs what our player never took in it ({}): one of its kind is given",
						EditorId(a_quest), thing.needs, base->GetName());
				} else if (asked) {
					logs::info("Quests: {} ends here as the session's past, and {} needs what our player never took in it ({}): given to them", EditorId(a_quest), thing.needs, base->GetName());
				} else {
					logs::warn("Quests: {} ends here as the session's past, and {} needs what our player never took in it: its alias {} holds nothing to give", EditorId(a_quest), thing.needs, thing.alias);
				}
			}
		}

		// Whether what was handed over came; if not, one of its kind, which the later quest takes as well (it asks for the kind).
		void StepHanded(Clock::time_point a_now)
		{
			for (auto& thing : handed) {
				if (thing.done) {
					continue;
				}
				if (Carried(thing.base) > 0) {
					thing.done = true;
					++counts.handed;
				} else if (thing.kind || a_now - thing.since >= OWED_WAIT) {
					thing.done = true;
					if (const auto player = Player()) {
						NoteThread();
						ActionLog::Did("give an item to", player);
						player->AddObjectToContainer(thing.base, nullptr, 1, nullptr);
						++counts.handedLate;
						if (!thing.kind) {
							logs::warn("Quests: {} did not come to our player in {} s: one of its kind given", thing.base->GetName(), OWED_WAIT.count());
						}
					}
				}
			}
		}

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

		// The next story quest the session has ended and this game never started (QuestRules::StoryStarter).
		void StepStory(Clock::time_point a_now)
		{
			std::vector<QuestRules::StoryStarter::Aside> aside;
			if (maker.Idle()) {
				for (const auto id : maker.ParkedIds()) {
					if (const auto quest = QuestOf(id)) {
						aside.push_back({ id, static_cast<std::uint8_t>(quest->GetType()), EditorId(quest) });
					}
				}
			}
			if (const auto id = story.Next(maker.Idle(), aside, a_now)) {
				logs::info("Quests: {} is of the story the session has finished and never started here: our player's story is brought through it now", QuestName(*id));
				Unpark(*id, a_now);
			}
		}

		// What only offers something, and the story begins for everyone (QuestRules::OfferStarter): begun here when our game has
		// passed the stage that does so and did not begin it. Asked by what this game has, so a character whose story was
		// brought through in an earlier session has it too.
		void StepOffers(Clock::time_point a_now)
		{
			if (a_now < nextOffers) {
				return;
			}
			nextOffers = a_now + POLL_EVERY;
			for (const auto& own : QuestRules::OWN_QUESTS) {
				if (!own.offers) {
					continue;
				}
				const auto offer = QuestNamed(own.editorId);
				const auto with = QuestNamed(own.with);
				if (!offer || !with) {
					continue;
				}
				const bool ran = Started(offer) || Current(offer) != 0 || offer->alreadyRun;
				if (!offers.Next(own.editorId, StageDone(with, own.withStage) || with->IsCompleted(), ran, a_now) || !MayTouch(offer, Keeps::BeforeStart(offer, false))) {
					continue;
				}
				NoteThread();
				bool       result = false;
				const bool took = offer->EnsureQuestStarted(result, true) || result;
				++(took ? counts.offersBegun : counts.offersRefused);
				logs::info("Quests: {} is past {} here, which begins {}, and this game had not begun it: {}", own.with, own.withStage, own.editorId,
					took ? "started now" : "the game would not start it (an alias it needs did not fill)");
			}
		}

		// Whether a stage done here is ours to say, and not an answer another player's game gives (BranchRules).
		bool TellsBranch(const Entry& a_entry, bool a_did)
		{
			const auto quest = a_entry.kind == Entry::kStage ? QuestOf(a_entry.questId) : nullptr;
			if (!quest) {
				return true;
			}
			std::lock_guard guard{ branchLock };
			if (a_did) {
				branches.Did(EditorId(quest), a_entry.index);
			}
			return branches.Tells(EditorId(quest), a_entry.index, othersIn);
		}

		void PartBranches()
		{
			std::lock_guard guard{ branchLock };
			branches.Parted();
		}

		// What a fragment was kept from here is made as the session has it, or by our own world when nobody says.
		void StepBranches(Clock::time_point a_now)
		{
			std::vector<BranchRules::Due> due;
			{
				std::lock_guard guard{ branchLock };
				due = branches.Take(othersIn, host, a_now, [](std::string_view a_editorId, std::uint16_t a_stage) { return Done(a_editorId, a_stage); });
			}
			for (const auto& one : due) {
				if (one.stage != 0) {
					const bool ran = Run(std::format("setstage {} {}", one.editorId, one.stage));
					logs::info("Quests: {} {} is set here by our own world: nobody in the session answered{}", one.editorId, one.stage, ran ? "" : " (the game did not take it)");
				}
				if (one.scene != 0) {
					const bool begun = Keeps::BeginScene(RE::TESForm::LookupByID<RE::BGSScene>(one.scene));
					logs::info("Quests: {}: the scene {:08X} begins here, as the session has it{}", one.editorId, one.scene, begun ? "" : " (the game did not take it)");
				}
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
		void Flush(const SendFn& a_send, std::vector<Entry>& a_news, Protocol::MessageType a_type = Protocol::MessageType::kQuests)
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

		// The host's game: a radiant job's run is over (its stop held STOP_LINGER, or it began again). Its end as the quest
		// holds it now (its objectives, completed or failed: the poll reads only quests that run) is offered, the stages and
		// end so far are said, then the stop: the server and every friend hear the run's last word before its end.
		void EndRun(const SendFn& a_send, const Protocol::QuestRun& a_stop, Clock::time_point a_now, std::vector<Entry>& a_news)
		{
			const auto id = a_stop.questId;
			std::size_t ends = 0;
			if (const auto quest = QuestOf(id)) {
				for (const auto& entry : QuestRules::ObjectivesAndEnd(ReadOf(quest))) {
					if (ApartSay(entry.questId, a_now) == QuestRules::Apart::Say::kReport && view.Offer(entry)) {
						a_news.push_back(entry);
						++ends;
					}
				}
			}
			counts.endsSaid += ends;
			Flush(a_send, a_news);
			SendRun(a_send, a_stop);
			ForgetQuest(id);
			logs::info("Quests: the radiant job {} stopped here: its run {} is over in every game (said after its stages and {} of its end)", QuestName(id),
				a_stop.run, ends);
		}

		// A friend's game: the radiant jobs it started or took for runs that the session's runs no longer claim (the host's
		// world new, this game's load), stopped here. A shared quest is never stopped (forward only).
		void StopOrphans(Clock::time_point a_now)
		{
			for (const auto id : follower.Orphans(a_now)) {
				const auto quest = QuestOf(id);
				if (!quest || ClassOf(quest) != Class::kRadiant || !quest->IsEnabled()) {
					continue;
				}
				if (Run(std::format("stopquest {}", EditorId(quest)))) {
					++counts.orphansStopped;
					lastOrphan = QuestName(id);
					logs::info("Quests: stopped {} here: it ran for a run of the host's that the host's world does not have now (a load, or the host's world new)",
						QuestName(id));
				}
			}
		}

		// The radiant jobs this game runs, or ran, for the session's runs and that run now, and the shared quests stopped to
		// start again: what the next save's co-save names (read on the main thread as the game saves).
		void NoteRan()
		{
			std::vector<RE::FormID> ran;
			if (!host) {
				for (const auto id : follower.Ran()) {
					const auto quest = QuestOf(id);
					if (quest && ClassOf(quest) == Class::kRadiant && quest->IsEnabled()) {
						ran.push_back(id);
					}
				}
			}
			for (const auto& entry : restartOpen) {
				ran.push_back(entry.first);
			}
			std::lock_guard lock{ coSaveLock };
			savedRuns = std::move(ran);
		}

		std::vector<RE::FormID> TakeLoadedRuns()
		{
			std::lock_guard lock{ coSaveLock };
			return std::exchange(loadedRuns, {});
		}

		// The host's game: a run of a_quest begun (its start, or its snapshot), said; a radiant job's earlier run's word
		// forgotten here as at the server, and this run's stages seen so far said again (the start event may come after
		// the start-up stage's), its objectives polled anew. An earlier run's stop still held is said first.
		void BeginRun(const SendFn& a_send, RE::TESQuest* a_quest, Class a_class, bool a_fresh, Clock::time_point a_now, std::vector<Entry>& a_news)
		{
			const auto id = a_quest->GetFormID();
			if (const auto stop = keeper.StopNow(id)) {
				EndRun(a_send, *stop, a_now, a_news);
			}
			const auto run = keeper.Started(id, a_class == Class::kRadiant, a_fresh);
			SendRun(a_send, run);
			lastRun = std::format("{} run {}", QuestName(id), run.run);
			// a fresh run's stages so far go after its start word: a radiant job's were not the session's before it; a shared
			// quest's set while its start was under way waited for it (Keeper::StageWaits)
			if (a_fresh) {
				if (a_class == Class::kRadiant) {
					ForgetQuest(id);
				}
				std::vector<std::uint16_t> stages;
				if (const auto it = seen.find(id); it != seen.end()) {
					stages.assign(it->second.begin(), it->second.end());
				}
				if (Current(a_quest) != 0) {
					stages.push_back(Current(a_quest));
				}
				std::ranges::sort(stages);
				const auto [first, last] = std::ranges::unique(stages);
				stages.erase(first, last);
				for (const auto s : stages) {
					OfferStage(Entry{ id, Entry::kStage, s, 0 }, a_now, a_news);
				}
			}
			if (Running(a_quest)) {
				if (auto filled = keeper.Read(id, ReadFills(a_quest), a_now)) {
					SendRun(a_send, *filled);
				}
			}
		}

		std::uint32_t Counted(std::uint64_t a_n) { return static_cast<std::uint32_t>((std::min<std::uint64_t>)(a_n, 0xFFFFFFFF)); }

		std::string Joined(const std::vector<std::string>& a_parts)
		{
			std::string out;
			for (const auto& p : a_parts) {
				out += out.empty() ? p : "," + p;
			}
			return out.empty() ? "-" : out;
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

	bool TeachWord(RE::TESWordOfPower* a_word, bool a_unlock, std::uint32_t a_quest, std::uint16_t a_stage)
	{
		if (GiftRules::WordHad(a_unlock ? GiftRules::WORD_UNLOCKED : GiftRules::WORD_KNOWN, a_word->GetKnown(), WordUnlocked(a_word))) {
			return true;
		}
		const auto form = a_word->GetFormID();
		if (const auto it = std::ranges::find(owedWords, form, &OwedWord::form); it != owedWords.end()) {
			it->unlock = it->unlock || a_unlock;
		} else if (!wordsLost.contains(form)) {
			owedWords.push_back({ .form = form, .word = std::format("{:08X}", form), .quest = QuestName(a_quest), .stage = a_stage, .since = Clock::now(), .unlock = a_unlock, .talk = true });
		}
		return false;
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

	bool MayBranch(std::string_view a_editorId, std::uint16_t a_stage)
	{
		std::lock_guard guard{ branchLock };
		return branches.MayStage(a_editorId, a_stage, othersIn, Clock::now());
	}

	bool MayBranchScene(std::uint32_t a_scene)
	{
		std::lock_guard guard{ branchLock };
		return branches.MayScene(a_scene, othersIn, Clock::now());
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

	std::optional<bool> RanHere(std::string_view a_editorId)
	{
		const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(a_editorId);
		return quest ? std::optional{ Ran(quest) } : std::nullopt;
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

	namespace
	{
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

		// ---- one side for the group (SideRows.h) ----

		bool OneSideOn() { return sidesAsked.value_or(Config::Get().oneSide); }

		// Whom the quests of the stories name as theirs in their records (StoryLives.h): a reference forced into an alias, or the unique
		// actor an alias is of. Not a job that runs again and again (a siege, whose aliases name half a hold's court): it
		// holds its people only while it runs, which StoryHolds sees. A set of no stories leaves the last one's be, for who stands apart then.
		void NoteLeaders()
		{
			if (sides.Marks().empty()) {
				return;
			}
			leaders.Clear();
			std::set<std::uint32_t> done;
			for (const auto& mark : sides.Marks()) {
				const auto it = byId.find(mark.questId);
				if (it == byId.end() || catalog[it->second].record != Class::kShared || !done.insert(mark.questId).second) {
					continue;
				}
				const auto quest = catalog[it->second].quest;
				RE::BSReadLockGuard l{ quest->aliasAccessLock };
				for (const auto* alias : quest->aliases) {
					if (!alias || !IsRefAlias(alias)) {
						continue;
					}
					const auto& fill = static_cast<const RE::BGSRefAlias*>(alias)->fillData;
					if (FillTypeOf(alias) == QuestRunRules::FillType::kForced) {
						const auto ref = fill.forced.forcedRef.get();
						if (const auto actor = ref ? ref->As<RE::Actor>() : nullptr) {
							leaders.Add(actor->GetFormID(), mark.questId);
							if (const auto base = actor->GetActorBase(); base && base->IsEssential()) {
								guarded.insert(actor->GetFormID());  // also of one our player has not met yet
							}
						}
					} else if (FillTypeOf(alias) == QuestRunRules::FillType::kUniqueActor && fill.uniqueActor.uniqueActor) {
						leaders.Add(fill.uniqueActor.uniqueActor->GetFormID(), mark.questId);
						if (fill.uniqueActor.uniqueActor->IsEssential()) {
							guarded.insert(fill.uniqueActor.uniqueActor->GetFormID());
						}
					}
				}
			}
			logs::info("Quests: the records of the stories with two sides name {} people of theirs", leaders.Size());
		}

		// The host's game: the stories with two sides, those of the game and its add-ons and those found in mods.
		void SaySideRows(const SendFn& a_send)
		{
			sidesOn = OneSideOn();
			std::vector<Protocol::SideMark> marks;
			if (*sidesOn) {
				std::vector<std::pair<std::string, std::uint32_t>> names;
				for (const auto& known : catalog) {
					if ((known.record == Class::kShared || known.record == Class::kRadiant) && QuestRules::OfAuditedMaster(known.quest->GetFormID())) {
						names.emplace_back(EditorId(known.quest), known.quest->GetFormID());
					}
				}
				std::vector<std::pair<std::string_view, std::uint32_t>> quests;
				for (const auto& [name, id] : names) {
					quests.emplace_back(name, id);
				}
				marks = SideRules::MarksOf(quests);
				marks.insert(marks.end(), modSides.begin(), modSides.end());
			}
			sides.Rows({ true, marks });
			NoteLeaders();
			for (auto& packet : Protocol::SideRowBatches(marks)) {
				a_send(std::move(packet));
			}
			logs::info("Quests: one side for the group is {}: {} stories with two sides ({} of mods)", *sidesOn ? "on" : "off", SideRules::Stories(marks),
				*sidesOn && !modSides.empty() ? SideRules::Stories(marks) - SideRules::kStories : 0);
		}

		// Two quests of a mod that shut each other are a story with two sides too (SideScripts.h). Looked for once in a game: a few
		// quests a frame are asked which scripts their stages run, the thread that reads ahead reads those from their files, and
		// then the quests they speak of are looked up. True: some stories were found, now that all are read.
		bool StepSideScan()
		{
			constexpr int A_FRAME = 4;
			const auto    began = Clock::now();
			const auto    spent = [&] { sideScanMs += std::chrono::duration<double, std::milli>(Clock::now() - began).count(); };
			if (sideScan < catalog.size()) {
				for (int n = 0; sideScan < catalog.size() && n < A_FRAME; ++sideScan) {
					const auto& known = catalog[sideScan];
					const auto  id = known.quest->GetFormID();
					// ... and one the game may start again is no choice for good: two such that end each other take turns
					if (known.record != Class::kShared || QuestRules::OfAuditedMaster(id) || FormIds::IsRuntime(id) || !SideScripts::ForGood(known.quest->data.flags.underlying())) {
						continue;
					}
					++n;
					std::size_t walked = 0;
					for (auto node = reinterpret_cast<const StageNode*>(&known.quest->executedStages); node && walked < MAX_STAGES; node = node->next, ++walked) {
						// a quest's start-up stage is no choice: two quests of which one runs at a time are not two sides
						if (!node->stage || node->stage->data.flags.any(RE::QUEST_STAGE_DATA::Flag::kStartUpStage)) {
							continue;
						}
						std::uint8_t items = 0;
						for (auto at = ItemsOf(node->stage); at && items < 32; at = at->next) {
							++items;
						}
						std::ranges::move(SideQuests::FragmentsOf(id, node->stage->data.index, items), std::back_inserter(sideFragments));
					}
				}
				spent();
				return false;
			}
			if (!std::exchange(sideRead, true)) {
				SideQuests::Read(std::exchange(sideFragments, {}));
			}
			const auto read = SideQuests::Take();
			if (!read) {
				return false;
			}
			std::vector<SideScripts::Shuts> shuts;
			for (const auto& one : read->found) {
				const auto quest = QuestOf(one.fragment.quest);
				for (const auto& set : one.sets) {
					const auto to = quest ? QuestOf(SideQuests::QuestIn(*quest, one.fragment.script, set.property)) : nullptr;
					if (!to || to == quest) {
						continue;
					}
					const auto stages = Stages(to);
					const auto it = std::ranges::find(stages, set.stage, &StageRead::index);
					if (it != stages.end() && (it->ends || it->shutDown)) {
						shuts.push_back({ one.fragment.quest, one.fragment.stage, to->GetFormID() });
					}
				}
			}
			modSides = SideScripts::Stories(shuts, SideRules::kStories);
			spent();
			logs::info("Quests: looked for mods' stories with two sides: {} marks; {} scripts read in {:.1f} ms on the reading thread, {:.1f} ms of the game's own in all",
				modSides.size(), read->scripts, read->ms, sideScanMs);
			for (const auto& mark : modSides) {
				if (mark.kind == Protocol::SideMark::kCommitA || mark.kind == Protocol::SideMark::kCommitB) {
					logs::info("Quests: {} stage {} is a choice of side {} in a mod's story with two (it shuts the other's quest, and that one this)", QuestName(mark.questId), mark.stage,
						mark.kind == Protocol::SideMark::kCommitA ? "A" : "B");
				}
			}
			return !modSides.empty();
		}

		// What our world is on, said when it is another or an oath was made: before any word of ours on a quest that follows it.
		void SaySides(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto said = sides.Step([](std::uint32_t a_quest, std::uint16_t a_stage) {
				const auto quest = QuestOf(a_quest);
				return quest && StageDone(quest, a_stage);
			}, a_now);
			if (!said) {
				return;
			}
			a_send(Protocol::Encode(*said));
			// ... and the stages that make it so, right behind it: the server takes a side only with them
			std::vector<Entry> made;
			for (const auto& mark : sides.Proof()) {
				made.push_back({ mark.questId, Entry::kStage, mark.stage, 0 });
				(void)view.Offer(made.back());  // its event, read next, says it no second time
			}
			for (auto& packet : Protocol::Batches(made, Protocol::MessageType::kQuests)) {
				a_send(std::move(packet));
			}
		}

		// The events to read now: those of a story whose answer is still to come wait for it. An oath starts its side's next
		// quest within its own stage, and in a tie with another player's that quest is our player's own: nothing of it is said
		// or asked of the host's game before it is known.
		std::vector<StageEvent> HoldForSides(std::vector<StageEvent> a_events)
		{
			auto all = std::exchange(sideHeld, {});
			std::ranges::move(a_events, std::back_inserter(all));
			std::vector<StageEvent> now;
			for (const auto& event : all) {
				if (sides.Waits(event.quest) && sideHeld.size() < MAX_QUEUED) {
					sideHeld.push_back(event);
				} else {
					now.push_back(event);
				}
			}
			return now;
		}

		// The quests of a story whose other side the group took are our player's own, all of them, those both sides have too:
		// here they are neither made nor said nor stopped, and go on as in play alone. On one side again, they are the session's.
		void ApplySides(Clock::time_point a_now)
		{
			if (host || sides.Waits()) {
				return;  // the host's world is the session's; not known yet: as it was
			}
			auto now = sides.ApartQuests();
			if (now == sidesApart) {
				return;
			}
			const auto before = std::exchange(sidesApart, std::move(now));
			Reclass();
			std::size_t own = 0;
			for (const auto id : sidesApart) {
				if (!before.contains(id)) {
					ForgetQuest(id);
					follower.OwnNow(id);
					++own;
				}
			}
			std::vector<RE::TESQuest*> back;
			for (const auto id : before) {
				const auto quest = sidesApart.contains(id) ? nullptr : QuestOf(id);
				if (quest && (ClassOf(quest) == Class::kShared || ClassOf(quest) == Class::kRadiant)) {
					back.push_back(quest);
				}
			}
			logs::info("Quests: the group's side in a story: {} quests are our player's own from now on, {} are the session's again", own, back.size());
			if (!back.empty()) {
				SharedAgain(back, a_now);
			}
		}

		// The names our player reads.
		std::string SideName(std::uint8_t a_story, std::uint8_t a_side)
		{
			const bool a = a_side == Protocol::kSideA;
			switch (a_story) {
			case SideRules::kCivilWar:
				return Text::Get(a ? "side.legion" : "side.stormcloaks");
			case SideRules::kDawnguard:
				return Text::Get(a ? "side.vampires" : "side.dawnguard");
			case SideRules::kThirsk:
				return Text::Get(a ? "side.nords" : "side.rieklings");
			default:
				break;
			}
			const auto quest = QuestOf(sides.QuestOf(a_story, a_side));
			const auto name = quest ? quest->GetFullName() : nullptr;
			return name && *name ? std::string{ name } : quest ? EditorId(quest) : std::string{ "?" };
		}
		std::string StoryName(std::uint8_t a_story) { return std::format("{} / {}", SideName(a_story, Protocol::kSideA), SideName(a_story, Protocol::kSideB)); }

		// Our player's asks said, and what there is to tell them shown.
		void StepSideNotices(const SendFn& a_send)
		{
			for (const auto& ask : std::exchange(sideAsks, {})) {
				a_send(Protocol::Encode(ask));
			}
			for (const auto& text : std::exchange(sideNotices, {})) {
				NoteThread();
				RE::SendHUDMessage::ShowHUDMessage(text.c_str(), nullptr, false);
				logs::info("Quests: our player is told about the sides of a story");
			}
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

	void HeardSideRows(const Protocol::SideRows& a_rows)
	{
		if (host) {
			return;
		}
		sides.Rows(a_rows);
		NoteLeaders();
		logs::info("Quests: the host's game has {} stories with two sides, of which the group takes one", SideRules::Stories(sides.Marks()));
		ApplySides(Clock::now());  // none: every quest is as without the rule
	}

	void HeardSides(const Protocol::Sides& a_sides)
	{
		const auto now = Clock::now();
		const auto news = sides.Heard(a_sides, now);
		if (host) {
			if (sides.AnyApart()) {
				// a friend's oath was heard a moment before our player's own, the other way. This game's world is the session's: it
				// says all of it anew, its side with it, as after a load
				logs::info("Quests: a friend took the other side in the moment our player took theirs: the host's world is the session's, so its quests are said again");
				Forget();
				keeper.Forsake();
				rebase = true;
				sayWorld = true;
				addsWorld = false;
				return;
			}
		}
		ApplySides(now);
		for (const auto& one : news.chosen) {
			sideNotices.push_back(Text::Format("side.chosen", { { "side", SideName(one.story, one.side) } }));
		}
		for (const auto& one : news.sworn) {
			sideNotices.push_back(Text::Format("side.sworn", { { "side", SideName(one.story, one.side) } }));
			logs::info("Quests: our player has come to the group's side {} in story {}", one.side, one.story);
		}
		for (const auto& one : news.alone) {
			sideNotices.push_back(Text::Format("side.alone", { { "sides", StoryName(one.story) } }));
			logs::info("Quests: the group is on no side in story {} and our player on one: that story is their own until the group has theirs", one.story);
		}
		for (const auto& one : news.apart) {
			sideNotices.push_back(Text::Format("side.apart", { { "side", SideName(one.story, one.side) } }));
			logs::info("Quests: the group is on side {} in story {} and our player on the other: that story is their own", one.side, one.story);
		}
	}

	bool AnyStoryPeople()
	{
		return ourId != 0 && leaders.Size() != 0;
	}

	StoryLives::Hold StoryHolds(RE::Actor* a_actor, bool a_essential)
	{
		StoryLives::Hold out;
		if (!a_actor || !AnyStoryPeople()) {
			return out;
		}
		const auto id = a_actor->GetFormID();
		const auto base = a_actor->GetActorBase();
		const auto baseId = base ? base->GetFormID() : 0;
		if (a_essential) {
			guarded.insert(id);
		}
		out.guarded = guarded.contains(id) || guarded.contains(baseId);
		out.together = sidesApart.empty();
		const auto by = [&](std::uint32_t a_quest) { out.By(sides.WhoseIs(a_quest), sides.Together(a_quest)); };
		leaders.Each(id, baseId, by);
		if (const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
			RE::BSReadLockGuard l{ held->lock };
			for (const auto* instance : held->aliases) {
				if (instance && instance->quest) {
					by(instance->quest->GetFormID());
				}
			}
		}
		return out;
	}

	void HeardSideAsk(const Protocol::SideAsk& a_ask)
	{
		const auto name = a_ask.playerId == ourId ? LocalPlayer::CharacterName() : RemotePlayers::NameOf(a_ask.playerId);
		if (name.empty()) {
			return;  // no name for them (gone already): the line would say nobody
		}
		sideNotices.push_back(Text::Format(a_ask.crown ? "side.crown" : "side.ask", { { "player", name }, { "sides", StoryName(a_ask.story) } }));
	}

	void HeardRun(const Protocol::QuestRun& a_run)
	{
		if (host && a_run.playerId == 0) {
			keeper.SessionHas(a_run.questId, a_run.run);  // back after a lost connection: which run of ours reached it last
		}
		if (host || ourId == 0 || opening.Holds()) {
			return;  // the host's game says the runs; it never takes one. In the Helgen opening: asked for again once out of it
		}
		const auto now = Clock::now();
		const auto quest = QuestOf(a_run.questId);
		if (a_run.playerId != 0) {
			runsFrom = a_run.playerId;  // the host's (the server says whose run it passes on)
		}
		CountPlay(now);
		// near as the word came: the host's step that started the quest may have moved its stand-in already
		const auto here = HereRun(quest, NearLately(runsFrom));
		const bool forget = follower.Hear(a_run, here, now);
		if (forget) {
			ForgetQuest(a_run.questId);
		}
		++counts.runsHeard;
		if ((a_run.flags & Protocol::QuestRun::kStopped) != 0) {
			const auto phase = follower.PhaseOf(a_run.questId);
			logs::info("Quests: the host's run {} of {} is over{}", a_run.run, QuestName(a_run.questId),
				phase == QuestRunRules::Phase::kStopping ? ": what the session said of it is made here first, then it is stopped here" :
				here.radiant                             ? ": what the session said of it is forgotten here" :
				                                           "");
		} else if ((a_run.flags & Protocol::QuestRun::kFilled) != 0) {
			logs::info("Quests: the host's run {} of {}: its aliases hold {}", a_run.run, QuestName(a_run.questId), QuestRunRules::Describe(a_run.fills));
		} else {
			logs::info("Quests: the host's game runs {} (run {}{}){}", QuestName(a_run.questId), a_run.run,
				(a_run.flags & Protocol::QuestRun::kFresh) != 0 ? ", begun afresh" : "", quest ? "" : "; this game lacks the quest");
		}
	}

	void HeardFriendRun(const Protocol::QuestRun& a_run)
	{
		if (!host || !HearsOthers()) {
			return;  // of the world before our load: the server passed it on before it had our reset
		}
		if ((a_run.flags & Protocol::QuestRun::kStopped) == 0) {
			friendStarts.Hear(a_run, Clock::now());
			return;
		}
		const auto quest = QuestOf(a_run.questId);
		if (friendStarts.Stopped(a_run) && quest && ClassOf(quest) == Class::kRadiant && Running(quest) && Run(std::format("stopquest {}", EditorId(quest)))) {
			logs::info("Quests: stopped {} here: player {} who started it was done with it before it was the session's", QuestName(a_run.questId), a_run.playerId);
		}
	}

	void HeardFriendRunAnswer(const Protocol::FriendRunAnswer& a_answer)
	{
		if (host || !friendAsks.Answered(a_answer)) {
			return;
		}
		++(a_answer.answer == Protocol::FriendRunAnswer::kTaken ? friendCounts.taken : friendCounts.refused);
		logs::info("Quests: the host's game on {}: {}", QuestName(a_answer.questId), AnswerName(a_answer.answer));
	}

	void BeforeLoad()
	{
		RestoreRecords();  // a record is never left rewritten into a load
	}

	void AfterLoad(bool a_worked)
	{
		// A load that failed: the world our player is in, its quests and what the session has of them are as they were. Said again as a new
		// world, every friend would drop the rewards that wait there and stop the jobs it runs.
		if (!a_worked) {
			return;
		}
		worldChanged = true;
		sessionWorld.Loaded();
		keeper.Forsake();
		Forget();
		{
			std::lock_guard guard{ branchLock };
			branches.Clear();  // what the world before owed
		}
		seen.clear();  // the loaded world's stages are its own
		// the jobs that ran for the session's runs in the loaded world (its co-save; none for a new game): stopped here
		// when no run claims them once the session's runs are asked for again
		// ... and the shared quests that save was made in the middle of starting again, which run again soon (Reopen)
		auto saved = TakeLoadedRuns();
		restartOpen.clear();
		if (!saved.empty()) {
			Catalog();
			std::erase_if(saved, [&](RE::FormID a_id) {
				const auto it = byId.find(a_id);
				if (it == byId.end() || catalog[it->second].record == Class::kRadiant) {
					return false;
				}
				restartOpen.insert_or_assign(a_id, OpenRestart{ .since = Clock::now() });
				logs::info("Quests: the loaded save was made while {} was stopped for the host's location: it is started again", QuestName(a_id));
				return true;
			});
		}
		follower.Loaded(saved);
		if (!saved.empty()) {
			logs::info("Quests: the loaded save ran {} radiant job(s) for the session's runs when it was saved: each stops here unless a run of the host's claims it",
				saved.size());
		}
		if (ourId != 0) {
			view.Clear();
			rebase = true;
			if (host) {
				sayWorld = true;
				addsWorld = false;
				follower.Forsake();  // the host's world is the session's: its jobs are its own
			} else {
				askAgain = true;
				follower.Arm(Clock::now());
			}
		}
		NoteRan();
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::vector<RE::FormID> ran;
		{
			std::lock_guard lock{ coSaveLock };
			ran = savedRuns;
		}
		if (ran.empty()) {
			return;  // no job ran for a run here
		}
		if (!a_intf->OpenRecord(COSAVE_RUNS, COSAVE_RUNS_VERSION)) {
			logs::warn("Co-save: could not open the quest runs record");
			GameThread::SaveFailed();
			return;
		}
		const auto count = static_cast<std::uint32_t>(ran.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		a_intf->WriteRecordData(ran.data(), static_cast<std::uint32_t>(ran.size() * sizeof(RE::FormID)));
		logs::info("Co-save: quest runs record written ({} quest(s): the radiant jobs running for the session's runs, and those stopped to start again)", ran.size());
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::uint32_t MAX_RUNS = 4096;
		std::uint32_t           count = 0;
		if (a_version != COSAVE_RUNS_VERSION || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) || count > MAX_RUNS ||
			a_length != sizeof(count) + count * sizeof(RE::FormID)) {
			logs::warn("Co-save: a quest runs record that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<RE::FormID> ran;
		for (std::uint32_t i = 0; i < count; ++i) {
			RE::FormID id = 0;
			if (a_intf->ReadRecordData(&id, sizeof(id)) != sizeof(id)) {
				logs::warn("Co-save: the quest runs record ended early: {} of {} read", i, count);
				break;
			}
			RE::FormID resolved = 0;
			if (a_intf->ResolveFormID(id, resolved) && resolved != 0) {
				ran.push_back(resolved);  // a quest of a plugin this load order lacks is gone
			}
		}
		std::lock_guard lock{ coSaveLock };
		loadedRuns = std::move(ran);
	}

	void RevertCoSave()
	{
		std::lock_guard lock{ coSaveLock };
		loadedRuns.clear();
		caughtUp.Load({});
	}

	void WriteCaughtUp(SKSE::SerializationInterface* a_intf)
	{
		std::vector<std::uint32_t> rows;
		{
			std::lock_guard lock{ coSaveLock };
			rows = caughtUp.Rows();
		}
		if (rows.empty()) {
			return;
		}
		if (!a_intf->OpenRecord(COSAVE_CAUGHT_UP, COSAVE_CAUGHT_UP_VERSION)) {
			logs::warn("Co-save: could not open the record of the quests caught up");
			GameThread::SaveFailed();
			return;
		}
		const auto count = static_cast<std::uint32_t>(rows.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		a_intf->WriteRecordData(rows.data(), static_cast<std::uint32_t>(rows.size() * sizeof(rows[0])));
		logs::info("Co-save: {} quest(s) caught up that our player never began", rows.size());
	}

	void ReadCaughtUp(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::uint32_t MAX_QUESTS = 4096;
		std::uint32_t           count = 0;
		if (a_version != COSAVE_CAUGHT_UP_VERSION || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) || count > MAX_QUESTS ||
			a_length != sizeof(count) + count * sizeof(std::uint32_t)) {
			logs::warn("Co-save: a record of the quests caught up that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<std::uint32_t> rows;
		for (std::uint32_t i = 0; i < count; ++i) {
			RE::FormID id = 0;
			if (a_intf->ReadRecordData(&id, sizeof(id)) != sizeof(id)) {
				logs::warn("Co-save: the record of the quests caught up ended early");
				break;
			}
			RE::FormID resolved = 0;
			if (a_intf->ResolveFormID(id, resolved) && resolved != 0) {
				rows.push_back(resolved);
			}
		}
		std::lock_guard lock{ coSaveLock };
		caughtUp.Load(rows);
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

	namespace
	{
		// A quest by editor ID or hex form ID.
		RE::TESQuest* FindQuest(std::string_view a_arg)
		{
			Catalog();
			for (const auto& known : catalog) {
				if (QuestRules::SameName(EditorId(known.quest), a_arg)) {
					return known.quest;
				}
			}
			if (const auto id = FormsCommand::ParseHex(a_arg)) {
				return QuestOf(*id);
			}
			return nullptr;
		}

		// `quests sides [on | off | setting]`: the stories with two sides (SideRows.h), our world's side and the group's in each;
		// on, off: the host's switch for this run of the game, over the menu's.
		std::string SidesCommand(const std::vector<std::string_view>& a_words)
		{
			if (a_words.size() == 2 && (a_words[1] == "on" || a_words[1] == "off")) {
				sidesAsked = a_words[1] == "on";
			} else if (a_words.size() == 2 && a_words[1] == "setting") {
				sidesAsked.reset();
			} else if (a_words.size() != 1) {
				return "error: usage: quests sides [on | off | setting]";
			}
			const auto name = [](std::uint8_t a_side) {
				return a_side == Protocol::kSideA ? "a" : a_side == Protocol::kSideB ? "b" : a_side == Protocol::kBothSides ? "both" : "none";
			};
			std::string out = std::format("sides={} marks={} stories={} waits={} own quests={} modscan={}/{}", !host ? "friend" : OneSideOn() ? "on" : "off", sides.Marks().size(),
				sides.Own().size(), sides.Waits() ? 1 : 0, sidesApart.size(), sideScan, catalog.size());
			for (std::size_t story = 0; story < sides.Own().size(); ++story) {
				const auto number = static_cast<std::uint8_t>(story);
				const auto it = std::ranges::find(sides.Group(), number, &Protocol::GroupSide::story);
				out += std::format(" | {} ({}): ours={} group={} {}", story, StoryName(number), name(sides.Own()[story]), name(sides.SideOf(number)),
					it != sides.Group().end() && it->apart ? "apart" : "with");
				out += it != sides.Group().end() && it->split ? " split" : "";
			}
			return out;
		}

		// `quests start <id> [here | at <location hex>]`: the quest started here by the engine's own start (the Story
		// Manager's way, as a radiant job starts). With a place, each of its location aliases the Story Manager's event
		// fills is made a forced fill of that location for the start (the player's location for `here`), as the event
		// would have filled it: a job that needs its event can be begun from the console (the rig's event leg). The
		// records are put back once it runs.
		std::string StartCommand(RE::TESQuest* a_quest, const std::vector<std::string_view>& a_words)
		{
			const auto id = a_quest->GetFormID();
			if (a_quest->IsEnabled()) {
				return std::format("error: {} runs here already", QuestName(id));
			}
			RE::BGSLocation* at = nullptr;
			Rewritten        done{ id, {}, Clock::now() };
			if (a_words.size() > 2) {
				if (!locSlot) {
					return "error: where a location alias's record keeps its location is not known in this game (quests: locSlot=none)";
				}
				if (a_words[2] == "here") {
					at = Player() ? Player()->GetCurrentLocation() : nullptr;
				} else if (const auto hex = FormsCommand::ParseHex(a_words[3])) {
					at = LocOf(*hex);
				}
				if (!at) {
					return a_words[2] == "here" ? "error: our player stands in no location" : "error: no such location (a hex form id of a location)";
				}
				for (const auto alias : a_quest->aliases) {
					if (IsLocAlias(alias) && FillTypeOf(alias) == QuestRunRules::FillType::kFromEvent) {
						RewriteAlias(done, alias, { alias->aliasID, true, QuestRunRules::Way::kLoc, at->GetFormID() });
					}
				}
				if (done.rewrites.empty()) {
					return std::format("error: {} has no location alias the Story Manager's event fills", QuestName(id));
				}
			}
			if (ClassOf(a_quest) == Class::kRadiant && a_quest->alreadyRun) {
				a_quest->Reset();
			}
			bool       result = false;
			const bool started = a_quest->EnsureQuestStarted(result, true);
			NoteThread();
			const auto given = done.rewrites.size();
			if (!started && !result) {
				Restore(done);
			} else if (!done.rewrites.empty()) {
				rewritten.push_back(std::move(done));
			}
			return std::format("quest={} id={:08X} started={} result={} at={} given={}", QuestName(id), id, started ? 1 : 0, result ? 1 : 0,
				at ? std::format("{:08X}", at->GetFormID()) : "-"s, given);
		}

		// `quests run <id>`: a quest's run as this game has it (the rig compares the two games' fills), and `quests start`.
		std::string RunCommand(const std::vector<std::string_view>& a_words)
		{
			const bool start = a_words[0] == "start";
			const bool shape = a_words.size() == 2 || (start && a_words.size() == 3 && a_words[2] == "here") || (start && a_words.size() == 4 && a_words[2] == "at");
			if (!shape) {
				return start ? "error: usage: quests start <editor id or hex form id> [here | at <location hex form id>]"s
				             : "error: usage: quests run <editor id or hex form id>"s;
			}
			if (!LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			const auto quest = FindQuest(a_words[1]);
			if (!quest) {
				return "error: no such quest here";
			}
			if (start) {
				return StartCommand(quest, a_words);
			}
			const auto  id = quest->GetFormID();
			std::size_t locations = 0;
			const auto  fills = ReadFills(quest, &locations);
			const auto  here = QuestRunRules::Describe(fills);
			const auto  cls = QuestRules::ClassName(ClassOf(quest));
			if (host) {
				const auto said = keeper.Fills(id);
				return std::format("quest={} id={:08X} class={} role=host run={} live={} fills={} refs={} locs={} here={} running={} locations={} startUnderWay={}", QuestName(id), id,
					cls, keeper.RunOf(id), keeper.Live(id) ? 1 : 0, said ? QuestRunRules::Describe(*said) : "-"s,
					said ? QuestRunRules::CountOf(*said, Fill::kRef) : 0, said ? QuestRunRules::CountOf(*said, Fill::kLoc) : 0, here, Running(quest) ? 1 : 0,
					locations, StartUnderWay(quest) ? 1 : 0);
			}
			const auto said = follower.Fills(id);
			const auto compare = said ? QuestRunRules::Against(*said, fills) : QuestRunRules::Compare{};
			const auto phase = follower.PhaseOf(id);
			const auto c = follower.CountsOf(id);
			return std::format("quest={} id={:08X} class={} role=friend run={} phase={} heard={} here={} running={} same={} refSame={} locSame={} force={} locsApart={} "
							   "matched={} runtime={} unknown={} unread={} extra={} locations={} wasOurs={} startedHere={} atStart={} locAtStart={} noneAtStart={} "
							   "ownAtStart={} notLoadedAtStart={} missed={} later={} notLoaded={} locApart={} retries={} restarted={} startUnderWay={} startHeldFar={} startFarGaveUp={}",
				QuestName(id), id, cls, follower.RunOf(id), phase ? QuestRunRules::PhaseName(*phase) : "none", said ? QuestRunRules::Describe(*said) : "-"s, here,
				Running(quest) ? 1 : 0, said && compare.Same() ? 1 : 0, said && compare.RefsSame() ? 1 : 0, said && compare.LocsSame() ? 1 : 0, compare.force.size(),
				compare.locs.size(), compare.same,
				compare.runtime, compare.unknown, compare.unread, compare.extra, locations, follower.WasOurs(id) ? 1 : 0, c.startedHere ? 1 : 0, c.start.refs, c.start.locs,
				c.start.nones, c.start.own, c.start.notLoaded, c.missed, c.later, c.notLoaded, c.locApart, c.retries, c.restarted ? 1 : 0, StartUnderWay(quest) ? 1 : 0,
				c.heldFar ? 1 : 0, c.farGaveUp ? 1 : 0);
		}

		// `quests runpick <radiant|shared> [n] [plain|loc|event]`: the n-th quest of the class (from 0) with an editor ID
		// that does not run here and has not ended, and whose start-up stage has no row that moves the player, for the
		// rig's legs:
		// - plain: a reference alias the game fills by its conditions, and no alias (reference or location) that needs the
		//   Story Manager's event (a quest a console start can begin);
		// - loc: a location alias the game fills by its conditions (find a matching location: two games may pick apart),
		//   and none that needs the event;
		// - event: a location alias that needs the event (begun with `quests start <id> here`), no reference alias that
		//   does.
		std::string RunPick(const std::vector<std::string_view>& a_words)
		{
			const auto usage = "error: usage: quests runpick <radiant|shared> [n 0-4096] [plain|loc|event]";
			if (a_words.size() < 2 || a_words.size() > 4 || (a_words[1] != "radiant" && a_words[1] != "shared")) {
				return usage;
			}
			const auto skip = a_words.size() >= 3 ? DevLine::Number(a_words[2]) : std::optional<std::uint64_t>{ 0 };
			const auto mode = a_words.size() == 4 ? a_words[3] : std::string_view{ "plain" };
			if (!skip || *skip > 4096 || (mode != "plain" && mode != "loc" && mode != "event")) {
				return usage;
			}
			if (!LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			Catalog();
			const auto    want = a_words[1] == "radiant" ? Class::kRadiant : Class::kShared;
			std::uint64_t n = 0;
			for (const auto& known : catalog) {
				const auto quest = known.quest;
				if (known.cls != want || quest->IsEnabled() || quest->IsCompleted() || Failed(quest) || FormIds::IsRuntime(quest->GetFormID()) ||
					EditorId(quest).empty()) {
					continue;
				}
				// a start-up stage that moves the player, takes the screen or the controls: its start would do that to the
				// host's player, and a far friend's start of the run waits for the host (QuestRunRules::START_FAR_WAIT)
				if (StartUpMoves(quest)) {
					continue;
				}
				std::size_t refs = 0, byConditions = 0, refEvent = 0, locs = 0, locByConditions = 0, locEvent = 0;
				for (const auto& alias : RecordsOf(quest)) {
					const bool byEvent = alias.fill == QuestRunRules::FillType::kFromEvent && !alias.optional;
					const bool byConds = alias.fill == QuestRunRules::FillType::kConditions;
					if (alias.location) {
						++locs;
						locByConditions += byConds ? 1 : 0;
						locEvent += byEvent ? 1 : 0;
					} else {
						++refs;
						byConditions += byConds ? 1 : 0;
						refEvent += byEvent ? 1 : 0;
					}
				}
				const bool fits = mode == "plain" ? byConditions != 0 && refEvent == 0 && locEvent == 0 :
				                  mode == "loc"   ? locByConditions != 0 && refEvent == 0 && locEvent == 0 :
				                                    locEvent != 0 && refEvent == 0;
				if (!fits || n++ < *skip) {
					continue;
				}
				return std::format("quest={} id={:08X} class={} refs={} byConditions={} locs={} locByConditions={} locEvent={}", EditorId(quest), quest->GetFormID(),
					QuestRules::ClassName(known.cls), refs, byConditions, locs, locByConditions, locEvent);
			}
			return std::format("error: no {}-th {} quest ({}) that a console start can begin here", *skip, a_words[1], mode);
		}
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty()) {
			std::uint64_t dropped = 0;
			{
				std::lock_guard lock{ queueLock };
				dropped = queueDropped;
			}
			const auto look = [](const Entry& a_e, std::uint32_t a_r) { return Look(a_e, a_r); };
			return std::format("installed={} host={} quests={} shared={} own={} radiant={} misc={} untyped={} noname={} audit={}/{}/{} doneBit={} session={}/{} outstanding={} "
							   "based={} kept={} wants={} inflight={} held={} events={} sent={} heard={} made={} has={} missing={} nothere={} ownStages={} opening={} inOpening={} talkHolds={} busyWaits={} farPast={} farHeld={} farLeft={} farWaited={} farBegins={} "
							   "passed={} notStarted={} stopped={} parked={}/{} parkedNow={}/{} unparked={} storyBegun={} failedKept={} failedMade={} failObjective={} answered={} busy={} refused={} stuck={} lastStuck={} asks={} "
							   "resets={} resetsSeen={} reportsDropped={} rebases={} beforeReset={} resetsOut={} echoMissed={} snapshots={}/{} snapshotEnded={} "
							   "apart={} lastApart={} apartStages={} apartHeld={} moved={} lastMoved={} lastMade={} unmade={} lastUnmade={} wantsDropped={} "
							   "eventsDropped={} offmain={} norun={} runs={} runsSent={} runsHeard={} runsStarted={} runsAdopted={} runsGaveUp={} forced={} "
							   "forcedAtStart={} locsAtStart={} ownAtStart={} startFailed={} cannotStart={} runsRetried={} runsRefusedOut={} stopsMade={} restarts={} rewanted={} "
							   "notLoaded={} locApart={} rewritten={} locSlot={} locMap={} locChecked={}/{} locUnread={} stopsHeld={} endsSaid={} endedHere={} "
							   "stopsOld={} orphansStopped={} candidates={} lastOrphan={} lastStartThread={} lastRun={} runsCaught={} startsBegun={} stagesWaited={} failedStarts={} startsHeldFar={} startsFarGaveUp={} "
							   "owedWords={} owedWaiting={} owedSwitches={}/{} owedStarts={} owedRefused={} offersBegun={} offersRefused={} handed={}/{}/{} versions={}/{} rules={} warned={} friendRuns={}/{}/{} friendStarts={}/{} restartsLeft={} restartsOwn={}",
				installed ? 1 : 0, host ? 1 : 0, catalog.size(), classCounts[0], classCounts[1], classCounts[2], classCounts[3], classCounts[4], classCounts[5],
				auditSame, auditApart, auditMissing, !bit ? "unread" : bit->trusted ? "trusted" : "untrusted", view.Quests(), view.Entries(), view.Outstanding(), view.Based(), view.Kept(), maker.Size(),
				maker.InFlight(), maker.Held(look, Clock::now()), Counted(counts.events), Counted(counts.sent), Counted(counts.heard), Counted(counts.made), Counted(counts.has),
				Counted(counts.missing), Counted(counts.notHere), Counted(counts.own), opening.Holds() ? 1 : 0, Counted(counts.inOpening), busyHolds ? 1 : 0, Counted(counts.busyWaits), Counted(counts.farPast), Counted(counts.farHeld), Counted(counts.farLeft), Counted(counts.farWaited), Counted(counts.farBegins), Counted(counts.passed), Counted(counts.notStarted), Counted(counts.stopped),
				Counted(counts.parked), Counted(counts.parkedQuests), maker.Parked(), maker.ParkedQuests(), Counted(maker.Unparked()), story.Count(), Counted(counts.failedKept), Counted(counts.failedMade), canFailObjective ? 1 : 0, Counted(counts.answered), Counted(counts.busy), Counted(counts.refused), Counted(maker.Stuck()),
				maker.LastStuck() ? std::format("{:08X}:{}", maker.LastStuck()->questId, maker.LastStuck()->index) : "none"s, Counted(counts.asks),
				Counted(counts.resets), Counted(counts.resetsSeen), Counted(counts.reportsDropped), Counted(counts.rebases), Counted(counts.beforeReset), resetsOut, Counted(counts.echoMissed), Counted(counts.snapshots), Counted(counts.snapshotEntries), Counted(counts.snapshotEnded),
				Counted(apart.Quests()),
				apart.Quests() ? QuestName(apart.LastQuest()) : "none"s, Counted(counts.apartStages), heldStages.size(), Counted(guard.Moves()), lastMoved, lastMade,
				Counted(counts.unmade), lastUnmade, Counted(maker.Dropped()), Counted(dropped), Counted(MainThread::OffThread()), Counted(counts.noRun),
				host ? keeper.LiveQuests().size() : follower.Live(), Counted(counts.runsSent), Counted(counts.runsHeard), Counted(follower.Started()),
				Counted(follower.Adopted()), Counted(follower.GaveUp()), Counted(counts.forced), Counted(counts.forcedAtStart), Counted(counts.locsAtStart),
				Counted(counts.ownAtStart), Counted(counts.startFailed), Counted(counts.cannotStart), Counted(follower.Retried()), Counted(follower.RefusedOut()), Counted(counts.stopsMade),
				Counted(counts.restartsMade), Counted(counts.rewanted), Counted(follower.NotLoadedCount()), Counted(follower.LocApartCount()), rewritten.size(),
				locSlot ? std::format("+0x{:X}", LOC_SLOT_BASE + *locSlot * sizeof(std::uintptr_t)) : "none"s, QuestRunRules::LocStateName(locCheck.Now()),
				locCheck.Held(), locCheck.Samples(), Counted(counts.locUnread), Counted(counts.stopsHeld), Counted(counts.endsSaid), Counted(counts.endedHere),
				Counted(counts.stopsOld), Counted(counts.orphansStopped), follower.Candidates(), lastOrphan, lastStartThread, lastRun,
				Counted(counts.runsCaught), Counted(counts.startsBegun), Counted(counts.stagesWaited), Counted(failedStarts.load(std::memory_order_relaxed)),
				Counted(counts.startsHeldFar), Counted(counts.startsFarGaveUp), Counted(counts.owedWords), owedWords.size(), Counted(counts.owedSwitches), owedSwitches.size(),
				Counted(counts.owedStarts), Counted(counts.owedRefused), Counted(counts.offersBegun), Counted(counts.offersRefused), Counted(counts.handed), Counted(counts.handedLate), Counted(counts.handedNot), versions.ApartCount(), versions.Size(), modRules.All().size(), Counted(warned), Counted(friendCounts.asked), Counted(friendCounts.taken), Counted(friendCounts.refused),
				Counted(friendCounts.started), Counted(friendCounts.turnedDown), Counted(counts.restartsLeft), Counted(counts.restartsOwn));
		}
		// `quests word <hex>`: a word of power as the game has it for our player, and whether they have its shout.
		if (words[0] == "word") {
			const auto id = words.size() == 2 ? FormsCommand::ParseHex(words[1]) : std::nullopt;
			const auto word = id ? WordOf(*id) : nullptr;
			if (!word) {
				return "error: usage: quests word <hex form id of a word of power>";
			}
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto player = Player();
			bool       shout = false;
			for (const auto s : data->GetFormArray<RE::TESShout>()) {
				shout = shout || (s && player && std::ranges::any_of(s->variations, [&](const auto& a_v) { return a_v.word == word; }) && player->HasShout(s));
			}
			return std::format("word={:08X} known={} unlocked={} shout={}", *id, word->GetKnown() ? 1 : 0, WordUnlocked(word) ? 1 : 0, shout ? 1 : 0);
		}
		if (words[0] == "run" || words[0] == "start") {
			return RunCommand(words);
		}
		if (words[0] == "sides") {
			return SidesCommand(words);
		}
		if (words[0] == "runpick") {
			return RunPick(words);
		}
		if (words[0] != "pick" || words.size() > 2) {
			return "error: usage: quests [pick [n] | sides [on | off | setting] | runpick <radiant|shared> [n] [plain|loc|event] | run <id> | start <id> [here | at <location>] | word <hex>]";
		}
		// The n-th shared quest (from 0) that has not started here and has at least six stages past its start-up stage,
		// for the rig to step through (it sets four or five of them, and passes over any its fragments set themselves):
		// its editor ID, its form ID and those stages.
		const auto skip = words.size() == 2 ? DevLine::Number(words[1]) : std::optional<std::uint64_t>{ 0 };
		if (!skip || *skip > 4096) {
			return "error: usage: quests pick [n 0-4096]";
		}
		if (!LocalPlayer::InWorld()) {
			return "error: not in the world";
		}
		Catalog();
		std::uint64_t n = 0;
		for (const auto& known : catalog) {
			const auto quest = known.quest;
			if (known.cls != Class::kShared || quest->IsEnabled() || quest->IsCompleted() || quest->alreadyRun || quest->GetCurrentStageID() != 0 ||
				FormIds::IsRuntime(quest->GetFormID())) {
				continue;
			}
			std::vector<std::string> steps;
			for (const auto& s : Stages(quest)) {
				if (s.index != 0 && !s.startUp && !s.shutDown && !s.done) {
					steps.push_back(std::to_string(s.index));
				}
			}
			if (steps.size() < 6 || n++ < *skip) {
				continue;
			}
			return std::format("quest={} id={:08X} type={} stages={}", EditorId(quest), quest->GetFormID(), quest->data.questType.underlying(), Joined(steps));
		}
		return std::format("error: no {}-th shared quest not started here with six stages", *skip);
	}

	std::string One(std::string_view a_args)
	{
		std::string_view arg = a_args;
		while (!arg.empty() && arg.front() == ' ') {
			arg.remove_prefix(1);
		}
		while (!arg.empty() && arg.back() == ' ') {
			arg.remove_suffix(1);
		}
		if (arg.empty()) {
			return "error: usage: quest <editor id or hex form id>";
		}
		Catalog();
		RE::TESQuest* quest = nullptr;
		for (const auto& known : catalog) {
			if (QuestRules::SameName(EditorId(known.quest), arg)) {
				quest = known.quest;
				break;
			}
		}
		if (!quest) {
			if (const auto id = FormsCommand::ParseHex(arg)) {
				quest = QuestOf(*id);
			}
		}
		if (!quest) {
			return "error: no such quest here";
		}
		const auto id = quest->GetFormID();
		std::vector<std::string> all;
		std::vector<std::string> done;
		for (const auto& s : Stages(quest)) {
			all.push_back(std::to_string(s.index));
			if (s.done) {
				done.push_back(std::to_string(s.index));
			}
		}
		std::vector<std::string> seenHere;
		if (const auto it = seen.find(id); it != seen.end()) {
			std::vector<std::uint16_t> sorted(it->second.begin(), it->second.end());
			std::ranges::sort(sorted);
			for (const auto s : sorted) {
				seenHere.push_back(std::to_string(s));
			}
		}
		std::vector<std::string> objectives;
		for (const auto& [index, state] : Objectives(quest)) {
			objectives.push_back(std::format("{}:{}", index, state));
		}
		std::vector<std::string> session;
		std::vector<std::string> sessionObjectives;
		std::string              sessionEnd = "-";
		for (const auto& e : view.All()) {
			if (e.questId != id) {
				continue;
			}
			switch (e.kind) {
			case Entry::kStage:
				session.push_back(std::to_string(e.index));
				break;
			case Entry::kObjective:
				sessionObjectives.push_back(std::format("{}:{}@{}", e.index, e.value, e.stage));
				break;
			case Entry::kCompleted:
				sessionEnd = "completed";
				break;
			case Entry::kFailed:
				sessionEnd = "failed";
				break;
			default:
				break;
			}
		}
		std::ranges::sort(session, {}, [](const std::string& a_s) { return std::stoi(a_s); });
		const auto  row = QuestRules::AuditOf(id);
		const auto  audit = row ? std::format("{}/{}", QuestRules::AuditVerdictName(row->verdict), QuestRules::AuditWhyName(row->why)) : std::string{ "-" };
		return std::format("quest={} id={:08X} type={} class={} enabled={} completed={} failed={} current={} stages={} done={} seen={} objectives={} "
						   "session={} sessionObjectives={} sessionEnd={} apart={} audit={} why=\"{}\"",
			EditorId(quest).empty() ? "-" : EditorId(quest), id, quest->data.questType.underlying(), QuestRules::ClassName(ClassOf(quest)),
			quest->IsEnabled() ? 1 : 0, quest->IsCompleted() ? 1 : 0, Failed(quest) ? 1 : 0, quest->GetCurrentStageID(), Joined(all), Joined(done),
			Joined(seenHere), Joined(objectives), Joined(session), Joined(sessionObjectives), sessionEnd, apart.StageOf(id), audit, QuestRules::WhyNotShared(FactsOf(quest)));
	}
}
