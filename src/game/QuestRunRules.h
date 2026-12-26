#pragma once

#include "FormIds.h"
#include "Protocol.h"
#include "QuestRuns.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Quest runs and their aliases (docs/DESIGN.md, "Quests", "Runs and aliases"): the rules, free of the game, by which the
// host's game says the quests it starts and the references and locations their aliases hold, and a friend's game does
// the same job: it starts the quest with the host's references and locations in its aliases, or forces the references
// into a quest that runs there already.
// Tested in tests/QuestRunTests.cpp; src/game/QuestSync.cpp reads and changes the game.
//
// The class is every quest the session shares by its record (QuestRules::Class::kShared), and every radiant job (the
// Story Manager's repeating ones, QuestRules::Class::kRadiant) the host's game starts: a radiant job is the session's
// when, and only when, the host's game runs it, with the host's targets; one a friend's game starts on its own is asked of
// the host's game (FriendAsks), which starts it with the friend's targets and says it as its own run: whoever starts it
// picks. One the host's game can't start so stays that friend's own job. Each alias is the host's: a reference alias or a location alias, filled by conditions, from the
// Story Manager's event, from another alias, a unique actor or a forced form alike. Not yet: an actor the quest creates
// for its alias (each game makes its own until NPCs are paired). A location can only be given to a quest as it starts
// (the engine has no call to force one into a running quest's alias that is known here): a radiant job running here with
// another location is stopped and started again for the run; a shared quest's is counted, said once.
namespace QuestRunRules
{
	using Clock = std::chrono::steady_clock;
	using Fill = Protocol::AliasFill;
	using Run = Protocol::QuestRun;

	// How long a friend's game waits for a run's fills, and then for the quest it starts with them to run, before it
	// gives the run up: a shared quest's stages are then made as before (its own picks), a radiant job's are dropped (it
	// is never this game's own pick of the job). A run given up is not over: fills that come later start it, a start that
	// runs later is taken as the run (its stages made then), and the host's stop stops a quest this game started for it.
	inline constexpr auto START_WAIT = std::chrono::seconds{ 10 };
	// How often a run's references are forced again into the aliases where they do not hold (a reference not loaded
	// yet, or a script that filled the alias again).
	inline constexpr auto FORCE_EVERY = std::chrono::seconds{ 2 };
	// How long after a start the game would not make (or one that never ran) it is tried again, while the run is on.
	inline constexpr auto RETRY_EVERY = std::chrono::seconds{ 30 };
	// How many times a start the game would not make is tried with the same fills: after that the run waits for the host's
	// fills to change (or for the quest to run here on its own: adopted). The engine's start (EnsureQuestStarted +3D0CB0,
	// ID 25003; SE 24481, into +3D3D10, ID 25048) fails when an alias that is not optional does not fill, and a forced
	// reference or location does not fill while another quest of this game reserves it (+3D7B90, ID 25064, asking the
	// reservation map +3D5810, ID 25058; SE 24529) unless the alias allows reserved ones: the same fills fail the same way
	// while that lasts, and the host says its fills again every RESAY_EVERY unchanged.
	inline constexpr std::size_t START_TRIES = 3;
	// The host's game says a run's fills again this often unchanged (the server takes the same word as nothing new and
	// passes nothing on): a word its budget dropped, or one lost with a start, is said again.
	inline constexpr auto RESAY_EVERY = std::chrono::seconds{ 30 };
	// How long the host's game holds a radiant job's stop after its event before it says it: the job's last stages, and a
	// stage the engine reports after the stop, are said first, and its end (completed, failed, its objectives) is read
	// and said then; the stop goes after them, so the server never takes the stop before the stages of the run it ends.
	inline constexpr auto STOP_LINGER = std::chrono::seconds{ 1 };
	// How long a friend's game makes what the session said of a run before it makes the host's stop of it: the last
	// stages heard and the end are made first (one thing per QuestRules::MAKE_EVERY, the objectives and end SETTLE after
	// the last stage), then the job is stopped here, if its own scripts did not stop it already. One left after this
	// (held for a far friend, stuck) does not keep the job running.
	inline constexpr auto STOP_WAIT = std::chrono::seconds{ 20 };
	// A friend's game starts at most one quest for a run in this time, the oldest heard first: a game that joins a long
	// game hears every run that is on at once, and each start runs the quest's alias fills, its start-up stage and
	// scripts (the pace the maker keeps for stages, QuestRules::MAKE_EVERY).
	inline constexpr auto START_PACE = std::chrono::milliseconds{ 250 };
	// How long a friend's game holds the start of a run whose quest's start-up stage moves the player (a kMoves row of
	// QuestRules::STAGE_RULES marked startUp) while the host is not near ours. A start here runs that stage on our
	// player: the start (EnsureQuestStarted, SE 1.7.104 +3D0CB0) hands the quest to the quest manager (+53AA50), whose
	// update (+53AD40) runs every stage flagged start-up (+3D0B20), as a stage made while the quest is not started here
	// would (QuestRules::StageRowHere). So the start waits for the host to come near, as such a stage does, and the run
	// is given up after this (QuestRules::FAR_WAIT, the same): its stages are then judged one by one as they come, and
	// the start is still made if the host comes near while the run is on.
	inline constexpr auto START_FAR_WAIT = std::chrono::seconds{ 60 };

	// ---- the host's game: its runs ---------------------------------------------------------------------------------

	// The quests the host's game runs as the session's: numbers each start (never twice in the game's session), and says
	// each run's fills when first read, again when they change, and again every RESAY_EVERY.
	class Keeper
	{
	public:
		// a_questId started in our game (its event, or the snapshot: a_fresh false), a radiant job when a_repeats: the word
		// to send. In the snapshot of a game that is back (Lost), a run that went on meanwhile goes on under its number, and
		// a job begun meanwhile is fresh: what the session has of it was another run's.
		Run Started(std::uint32_t a_questId, bool a_repeats, bool a_fresh = true)
		{
			const auto was = before.find(a_questId);
			const bool goesOn = lost && !a_fresh && was != before.end() && !was->second.over;
			auto&      q = quests[a_questId];
			q = Quest{};
			q.run = goesOn ? was->second.run : ++counter;
			q.live = true;
			q.repeats = a_repeats;
			// its start may never have reached the server: fresh still (which says nothing of a run the server has)
			q.fresh = a_repeats && (a_fresh || (goesOn ? was->second.fresh : lost));
			Run run;
			run.questId = a_questId;
			run.run = q.run;
			run.flags = q.fresh ? Run::kFresh : 0;
			return run;
		}

		// The references and locations our game's quest holds in its aliases now (polled while it runs): the word to send
		// when they are new to the session (the first read of the run, or a change), or RESAY_EVERY has passed. A fresh
		// run's fills are said fresh too: the server forgets nothing for a run it has (the same number), and a fills word
		// that comes without its start (the start dropped) begins the run as the start would have.
		std::optional<Run> Read(std::uint32_t a_questId, std::vector<Fill> a_fills, Clock::time_point a_now)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || !it->second.live || it->second.stopping) {
				return std::nullopt;
			}
			auto& q = it->second;
			auto  fills = QuestRuns::Sorted(std::move(a_fills));
			if (q.filled && q.fills == fills && a_now - q.saidAt < RESAY_EVERY) {
				return std::nullopt;
			}
			q.filled = true;
			q.fills = fills;
			q.saidAt = a_now;
			Run run;
			run.questId = a_questId;
			run.run = q.run;
			run.flags = static_cast<std::uint8_t>(Run::kFilled | (q.fresh ? Run::kFresh : 0));
			run.fills = std::move(fills);
			return run;
		}

		// a_questId stopped in our game (its event). A shared quest's run ends here (each game's own scripts stop it once it
		// is done: nothing is said). A radiant job's stop is held STOP_LINGER (true): its stages are still the run's
		// meanwhile (Live), and StopsDue says the stop after them.
		bool Stopped(std::uint32_t a_questId, Clock::time_point a_now)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || !it->second.live || it->second.stopping) {
				return false;
			}
			auto& q = it->second;
			if (!q.repeats) {
				q.live = false;
				return false;
			}
			q.stopping = true;
			q.stopAt = a_now + STOP_LINGER;
			return true;
		}

		// The radiant jobs whose stop is due now (STOP_LINGER after their event), oldest first: the caller says the frame's
		// stages and each one's end first, then these words. Their runs are over.
		std::vector<Run> StopsDue(Clock::time_point a_now)
		{
			std::vector<std::pair<Clock::time_point, std::uint32_t>> due;
			for (const auto& [id, q] : quests) {
				if (q.live && q.stopping && a_now >= q.stopAt) {
					due.emplace_back(q.stopAt, id);
				}
			}
			std::ranges::sort(due);
			std::vector<Run> out;
			for (const auto& [at, id] : due) {
				out.push_back(End(quests.at(id), id));
			}
			return out;
		}

		// A radiant job whose stop is held, started again before the stop was said (its new start's event): the stop to
		// say now, before the new run's start (the caller says the frame's stages first).
		std::optional<Run> StopNow(std::uint32_t a_questId)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || !it->second.live || !it->second.stopping) {
				return std::nullopt;
			}
			return End(it->second, a_questId);
		}

		// Whether a_questId's stop is held (its stages still the run's, its fills not read).
		[[nodiscard]] bool Stopping(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && it->second.live && it->second.stopping;
		}

		// Whether our game's start event of a_questId begins a run. The engine says a start only once it is done (the
		// start event goes as the quest's start-up is over, SE 1.7.104 +53AD40), so the quest can be begun before its
		// event: by the snapshot (it ran, still starting, as the world was said) or by Unbegun's catch-up. That start is
		// the same one, not a new run. A radiant job whose stop is held begins a new run (its stop said first, StopNow).
		[[nodiscard]] bool Begins(std::uint32_t a_questId) const { return !Live(a_questId) || Stopping(a_questId); }

		// Whether a stage our game set of a shared quest waits for the quest's run: the quest is enabled and its run is
		// not begun yet, so its start is under way (the engine sets the start-up stage before it says the start). Said
		// after the run's start word (BeginRun says the stages seen so far), a friend starts the quest for the run with
		// the host's references instead of by that stage (with its own picks).
		[[nodiscard]] bool StageWaits(std::uint32_t a_questId, bool a_enabled) const { return a_enabled && !Live(a_questId); }

		// Whether a quest that runs in our game (its start done) has no run: its start event was never heard (a start the
		// sink did not see). The caller begins its run, as the event would have (polled).
		[[nodiscard]] bool Unbegun(std::uint32_t a_questId, bool a_running) const { return a_running && !Live(a_questId); }

		// Whether a_questId runs as the session's here (its stages reported), a stop held included.
		[[nodiscard]] bool Live(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && it->second.live;
		}

		// The runs whose fills are read (not one whose stop is held).
		[[nodiscard]] std::vector<std::uint32_t> LiveQuests() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [id, q] : quests) {
				if (q.live && !q.stopping) {
					out.push_back(id);
				}
			}
			std::ranges::sort(out);
			return out;
		}

		// The fills last said of a run (the dev command).
		[[nodiscard]] const std::vector<Fill>* Fills(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && it->second.filled ? &it->second.fills : nullptr;
		}
		[[nodiscard]] std::uint32_t RunOf(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() ? it->second.run : 0;
		}

		// A new world (a welcome, a load): its quests that run are started again as runs (the snapshot); the numbers go
		// on, so no run is numbered twice in the game's session. A stop held is not said: the session's runs go with the
		// world (kQuestReset).
		void Clear() { quests.clear(); }

		// Our game's connection is lost: its runs are remembered, for the session goes on with them. The ones over too, and a
		// job whose stop was held is one: what we said last may have gone into a line that was dead already.
		void Lost()
		{
			for (auto& [id, was] : before) {
				was.theirs = 0;  // the server says them anew
			}
			for (const auto& [id, q] : quests) {
				before[id] = { q.run, 0, q.repeats, !q.live || q.stopping, q.fresh };
			}
			owed.clear();
			lost = true;
		}

		// a_questId stopped meanwhile (its event); whatever it runs as now is another run.
		void StoppedMeanwhile(std::uint32_t a_questId)
		{
			if (const auto it = before.find(a_questId); it != before.end()) {
				it->second.over = true;
			}
		}
		// ... or any may have: not every event was heard.
		void AnyStoppedMeanwhile()
		{
			for (auto& [id, was] : before) {
				was.over = true;
			}
		}

		// Our game is not back in that session, or in another world: the session's runs go with the world.
		void Forsake()
		{
			before.clear();
			owed.clear();
			lost = false;
		}

		// The session's own word on the run it has on of a_questId, said to a game let in ahead of the quests' stages. Another
		// than ours as the connection was lost: a job that ended here and began again, neither heard by the server. It is over:
		// said with OverMeanwhile, or (our snapshot out already) with Owed.
		void SessionHas(std::uint32_t a_questId, std::uint32_t a_run)
		{
			const auto it = before.find(a_questId);
			if (it == before.end() || !it->second.repeats) {
				return;
			}
			it->second.theirs = a_run;
			if (!lost && OfARunOver(a_questId)) {
				owed.push_back(StopOf(a_questId, a_run));
			}
		}
		[[nodiscard]] std::vector<Run> Owed() { return std::exchange(owed, {}); }

		// Back, and our snapshot is out: a run begun from now on is as in any session.
		void Said() { lost = false; }

		// Back: the radiant jobs the session still has on and our game does not (a_runs(id): whether it runs here), oldest
		// first: the words to send before the snapshot's runs.
		template <class Runs>
		std::vector<Run> OverMeanwhile(Runs a_runs)
		{
			std::vector<Run> out;
			for (auto& [id, was] : before) {
				was.over = was.over || (was.repeats && !a_runs(id));
				if (!was.repeats) {
					continue;
				}
				if (was.over) {
					out.push_back(StopOf(id, was.run));
				}
				if (was.theirs != 0 && was.theirs != was.run) {
					out.push_back(StopOf(id, was.theirs));
				}
			}
			std::ranges::sort(out, {}, &Run::run);
			return out;
		}

		// Whether the session's word on a_questId (what it holds, not a friend's news) is of a job that is over here since: the
		// server says it before it hears our stop, and made here it would set the job off again.
		[[nodiscard]] bool OfARunOver(std::uint32_t a_questId) const
		{
			const auto it = before.find(a_questId);
			if (it == before.end() || !it->second.repeats) {
				return false;
			}
			const auto& was = it->second;
			if (was.theirs == 0) {
				return was.over;
			}
			return was.theirs != (Live(a_questId) ? RunOf(a_questId) : was.over ? 0 : was.run);
		}

	private:
		// A quest's last run here as our connection was lost.
		struct Before
		{
			std::uint32_t run = 0;
			std::uint32_t theirs = 0;  // the run of it the session has on, once back (SessionHas)
			bool          repeats = false;
			bool          over = false;
			bool          fresh = false;
		};

		static Run StopOf(std::uint32_t a_questId, std::uint32_t a_run)
		{
			Run run;
			run.questId = a_questId;
			run.run = a_run;
			run.flags = Run::kStopped;
			return run;
		}

		struct Quest
		{
			std::uint32_t     run = 0;
			bool              live = false;
			bool              repeats = false;
			bool              fresh = false;
			bool              filled = false;
			bool              stopping = false;  // a radiant job's stop, held until stopAt
			Clock::time_point stopAt{};
			Clock::time_point saidAt{};
			std::vector<Fill> fills;
		};

		static Run End(Quest& a_q, std::uint32_t a_questId)
		{
			a_q.live = false;
			a_q.stopping = false;
			return StopOf(a_questId, a_q.run);
		}
		std::unordered_map<std::uint32_t, Quest>  quests;
		std::unordered_map<std::uint32_t, Before> before;
		bool                                      lost = false;  // the connection was lost, and our world is not said since
		std::vector<Run>                          owed;          // Owed
		std::uint32_t                             counter = 0;
	};

	// A line about a quest's alias and a form (a location apart from the host's, a reference not loaded) said once while
	// the game runs: the run's counts (Follower) start again with each run and each time the session's runs are heard
	// anew (a load, a rejoin, the host's world new, each giving the same quest another run number), so a line kept by
	// them alone came again and again for one quest (17 times in 37 minutes for one). The same quest, alias and form is
	// the same fact in every run and session; the counts still count each run. At MAX keys, nothing more is said.
	class SaidOnce
	{
	public:
		static constexpr std::size_t MAX = 4096;

		// True the first time in the session for that quest, alias and form.
		bool First(std::uint32_t a_questId, std::uint32_t a_aliasId, std::uint32_t a_formId)
		{
			if (keys.size() >= MAX) {
				return false;
			}
			return keys.insert({ a_questId, a_aliasId, a_formId }).second;
		}
		void                      Clear() { keys.clear(); }
		[[nodiscard]] std::size_t Size() const { return keys.size(); }

	private:
		struct Key
		{
			std::uint32_t quest = 0;
			std::uint32_t alias = 0;
			std::uint32_t form = 0;
			bool          operator==(const Key&) const = default;
		};
		struct Hash
		{
			std::size_t operator()(const Key& a_k) const noexcept
			{
				return std::hash<std::uint64_t>{}((std::uint64_t{ a_k.quest } << 32) | a_k.alias) ^ (std::hash<std::uint32_t>{}(a_k.form) * 0x9E3779B97F4A7C15ull);
			}
		};
		std::unordered_set<Key, Hash> keys;
	};

	// ---- a friend's game: the host's runs, made here ---------------------------------------------------------------

	// What this game reads of a quest a run is about.
	struct Here
	{
		bool exists = false;    // the quest is in this game
		bool shared = false;    // its record shares it (QuestRules::Class::kShared)
		bool radiant = false;   // its record makes it a radiant job (QuestRules::Class::kRadiant)
		bool running = false;   // it runs here (enabled, and not still starting)
		bool starting = false;  // it is starting here
		bool ended = false;     // it is completed or failed here
		bool stopping = false;  // a shared quest stopped to start again, its stop not done: its aliases still hold what they held
		// Its start-up stage moves the player, takes their screen or their controls (a kMoves row of the stage rules that
		// is the quest's start-up stage): a start here runs it on our player, so it is made only with the host near.
		bool startUpMoves = false;
		bool hostNear = false;  // the host (the run's sender) is near ours now; as the run's word comes, near lately
	};

	// Where a run stands in this game.
	enum class Phase : std::uint8_t
	{
		kWaiting,     // heard: waiting for its fills, or for the quest to be started with them
		kStarting,    // this game started the quest with the run's references in its aliases: waiting for it to run
		kRunning,     // the quest runs here as the session's run (started here for it, or adopted: it ran here already)
		kGaveUp,      // its fills or its start did not come within START_WAIT, or the game would not start it (tried again)
		kEnded,       // the quest is ended here already: nothing to start
		kNotHere,     // the quest is missing here, or not shared by this game's record
		kRestarting,  // a quest that ran here with another location (or an earlier run's radiant job): stopped, to be started again for the run
		kStopping,    // a radiant job the host's run of is over: what the session said of it is made first, then it is stopped here
	};

	[[nodiscard]] constexpr std::string_view PhaseName(Phase a_phase)
	{
		switch (a_phase) {
		case Phase::kWaiting:
			return "waiting";
		case Phase::kStarting:
			return "starting";
		case Phase::kRunning:
			return "running";
		case Phase::kGaveUp:
			return "gaveup";
		case Phase::kEnded:
			return "ended";
		case Phase::kNotHere:
			return "nothere";
		case Phase::kRestarting:
			return "restarting";
		case Phase::kStopping:
			return "stopping";
		}
		return "?";
	}

	// What Due decided, for the caller to do.
	enum class Act : std::uint8_t
	{
		kNothing,  // nothing now
		kStart,    // start the quest here with the run's references and locations forced into its aliases (StartPlan)
		kStarted,  // the quest started here runs: put the aliases' records back, and force what did not hold
		kAdopt,    // the quest ran here already: it is the session's run now; force the run's references into it
		kGiveUp,   // the run's fills or its start did not come: put any records back; its stages go on as Phase says
		kStop,     // a radiant job the session's run of stopped, what the session said of it made: stop it here too, and
		           // forget the session's word on it
		kEnd,      // ... and it stopped here already (its own scripts, at its last stage): forget the session's word on it
		kStopOld,  // a new run of a radiant job whose earlier run is still stopping here: stop the earlier one now (the new
		           // run is started once it has stopped; its word is the new run's and stays)
		kHeldFar,    // its start is held from now: its start-up stage moves the player and the host is not near (said once)
		kFarGiveUp,  // ... held START_FAR_WAIT with the host still far: given up as kGiveUp (its stages judged one by one as
		             // they come); started still if the host comes near while the run is on
	};

	// One reference (or location) to force into an alias here.
	struct Force
	{
		std::uint32_t aliasId = 0;
		std::uint32_t refId = 0;
		bool operator==(const Force&) const = default;
	};

	// What a start for a run gave the quest's aliases (StartPlan), kept for the run (the dev command, the rig).
	struct StartNote
	{
		std::size_t        refs = 0;       // reference aliases given the host's reference
		std::size_t        locs = 0;       // location aliases given the host's location
		std::size_t        nones = 0;      // optional aliases the host's game left empty, made empty here
		std::size_t        own = 0;        // aliases left to this game's own pick
		std::size_t        notLoaded = 0;  // ... of them, the host's form not loaded (or lacking) here
		std::vector<Force> forces;         // the references given (a forcing of one of them after the start: missed)
	};

	// One run's counts here, for the dev command and the rig.
	struct RunCounts
	{
		bool        startedHere = false;  // this game started the quest for the run (not adopted)
		StartNote   start;                // what that start gave its aliases
		std::size_t missed = 0;           // distinct references the start gave that had to be forced after it ran (the start did not take them)
		std::size_t later = 0;            // distinct references forced while it ran that the start did not give (the host's alias changed, or adopted)
		std::size_t notLoaded = 0;        // distinct references of the run not loaded here when forced (said once each)
		std::size_t locApart = 0;         // distinct location aliases holding another location than the host's while it runs (said once each)
		std::size_t retries = 0;          // starts tried again after the run was given up
		std::size_t refused = 0;          // starts the game would not make with the run's fills as they are (START_TRIES)
		bool        restarted = false;    // stopped and started again for the host's location
		bool        heldFar = false;      // its start was held: its start-up stage moves the player and the host was far
		bool        farGaveUp = false;    // ... and the run was given up after START_FAR_WAIT with the host still far
	};

	class Follower
	{
	public:
		// The server's word on a run (kRemoteQuestRun). True when what this game knows of the quest's stages,
		// objectives and end is to be forgotten now: a radiant job begun again (fresh), or the stop of one this game does
		// not run for the run (its earlier run's word is not this one's). The stop of a radiant job this game runs as the
		// session's is not forgotten yet: what the session said of the run is made first (Due: kStop or kEnd, and the
		// caller forgets it then).
		bool Hear(const Run& a_run, const Here& a_here, Clock::time_point a_now)
		{
			if ((a_run.flags & Run::kStopped) != 0) {
				const auto it = quests.find(a_run.questId);
				if (it == quests.end() || it->second.run != a_run.run || !it->second.live || it->second.phase == Phase::kStopping) {
					return false;  // not the run this game knows of (the server passes on a stop of the run on only), or again
				}
				auto& q = it->second;
				// one that ran here for the run and stopped here on its own before this stop came (its own scripts, or its
				// last stage made from the session's word: StoppedHere) ends here as the run's too, said by Due (kEnd)
				const bool endedFirst = q.selfEnded && !a_here.running && !a_here.starting;
				if (a_here.radiant && (OursPhase(q) || endedFirst)) {
					q.phase = Phase::kStopping;
					q.since = a_now;
					return false;
				}
				const auto seq = q.seq;
				q = Quest{};
				q.run = a_run.run;
				q.seq = seq;
				return a_here.radiant;
			}
			auto& q = quests[a_run.questId];
			bool  forget = false;
			if (q.run != a_run.run || !q.live) {
				forget = (a_run.flags & Run::kFresh) != 0;
				const bool wasOurs = q.live && (q.phase == Phase::kRunning || q.phase == Phase::kStarting || q.phase == Phase::kStopping);
				// the earlier run's job still stopping here (its last word being made): stopped now, the new run started after
				const bool stopFirst = q.live && q.phase == Phase::kStopping;
				q = Quest{};
				q.run = a_run.run;
				q.live = true;
				q.since = a_now;
				q.seq = ++heardSeq;
				q.nearAtWord = a_here.hostNear;
				// the quest runs here as an earlier run of the session's: this run is adopted by the next Due
				q.wasOurs = wasOurs && !stopFirst;
				if (stopFirst) {
					q.phase = Phase::kRestarting;
					q.stopFirst = true;
				}
				candidates.erase(a_run.questId);  // a run claims it: not left over from another world
			}
			if ((a_run.flags & Run::kFilled) != 0) {
				auto       fills = QuestRuns::Sorted(a_run.fills);
				const bool changed = !q.filled || fills != q.fills;
				q.filled = true;
				q.fills = std::move(fills);
				q.nextForce = a_now;  // force what changed at once
				if (changed) {
					q.counts.refused = 0;
					if (q.phase == Phase::kGaveUp) {
						q.retryAt = a_now;  // fills that came late, or changed after a start that failed: tried at once
					}
				}
			}
			return forget;
		}

		// What to do now about a_questId, its quest here being a_here; called every frame for each quest this game has
		// heard a run of (Quests, the oldest heard first), before the session's stages are made (Hold reads the phase this
		// sets). a_pending: what the session said of the quest still waits to be made here (QuestRules::Maker::Has). At
		// most one start is made per START_PACE, whatever the quest.
		Act Due(std::uint32_t a_questId, const Here& a_here, Clock::time_point a_now, bool a_pending = false)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || !it->second.live) {
				return Act::kNothing;
			}
			auto& q = it->second;
			if (q.phase == Phase::kStopping) {
				if (!a_here.running && !a_here.starting) {
					End(q);
					return Act::kEnd;  // it stopped here already (its own last stage)
				}
				if (a_pending && a_now - q.since < STOP_WAIT) {
					return Act::kNothing;  // its last word is made first
				}
				End(q);
				return Act::kStop;
			}
			if (q.stopFirst) {
				q.stopFirst = false;
				q.since = a_now;
				if (a_here.running || a_here.starting) {
					return Act::kStopOld;
				}
			}
			if (!a_here.exists || (!a_here.shared && !a_here.radiant)) {
				q.phase = Phase::kNotHere;
				return Act::kNothing;
			}
			switch (q.phase) {
			case Phase::kStopping:
				return Act::kNothing;  // made above
			case Phase::kRestarting:
				if (a_here.running || a_here.starting) {
					if (a_now - q.since >= START_WAIT) {
						return GiveUp(q, a_now);  // it never stopped: Restart's stop did not take
					}
					return Act::kNothing;
				}
				q.phase = Phase::kWaiting;
				q.since = a_now;
				[[fallthrough]];
			case Phase::kWaiting:
				if (a_here.ended) {
					q.phase = Phase::kEnded;
					return Act::kNothing;
				}
				if (a_here.running) {
					q.phase = Phase::kRunning;
					q.nextForce = a_now;
					++adopted;
					return Act::kAdopt;
				}
				if (a_here.starting) {
					// its own start is under way: adopted once it runs; one that never runs does not hold the run's stages
					if (a_now - q.since >= START_WAIT) {
						q.retryAt = a_now + RETRY_EVERY;
						return GiveUp(q, a_now);
					}
					return Act::kNothing;
				}
				if (a_here.stopping && a_now - q.since < START_WAIT) {
					return Act::kNothing;  // a start now would keep the aliases as they are, the old location with them
				}
				if (!q.filled) {
					if (a_now - q.since >= START_WAIT) {
						q.retryAt = a_now;  // fills that come later start it at once
						return GiveUp(q, a_now);
					}
					return Act::kNothing;
				}
				if (const auto held = HoldFar(q, a_here, a_now)) {
					if (*held == Act::kNothing && a_now - *q.farSince >= START_FAR_WAIT) {
						q.retryAt = a_now;  // started at once should the host come near while the run is on
						q.counts.farGaveUp = true;
						++farGaveUp;
						GiveUp(q, a_now);
						return Act::kFarGiveUp;
					}
					return *held;
				}
				if (a_now < nextStart) {
					return Act::kNothing;  // another start was made within START_PACE: its turn comes
				}
				nextStart = a_now + START_PACE;
				q.phase = Phase::kStarting;
				q.since = a_now;
				++started;
				return Act::kStart;
			case Phase::kStarting:
				if (a_here.running) {
					q.phase = Phase::kRunning;
					q.nextForce = a_now;
					return Act::kStarted;
				}
				if (a_now - q.since >= START_WAIT) {
					q.retryAt = a_now + RETRY_EVERY;
					return GiveUp(q, a_now);
				}
				return Act::kNothing;
			case Phase::kGaveUp:
				if (a_here.running) {
					// a start of ours that ran after all, or the quest started here since: the run's from now on, and the
					// stages dropped meanwhile are made again from the session's word (TakeLate)
					q.phase = Phase::kRunning;
					q.nextForce = a_now;
					q.late = true;
					if (q.counts.startedHere) {
						return Act::kStarted;
					}
					++adopted;
					return Act::kAdopt;
				}
				if (a_here.ended && !a_here.radiant) {
					q.phase = Phase::kEnded;
					return Act::kNothing;
				}
				if (a_here.starting || !q.filled || a_now < q.retryAt || a_now < nextStart) {
					return Act::kNothing;
				}
				if (const auto held = HoldFar(q, a_here, a_now)) {
					return *held;  // no second give-up: started once the host is near
				}
				nextStart = a_now + START_PACE;
				q.phase = Phase::kStarting;
				q.since = a_now;
				++q.counts.retries;
				++retried;
				return Act::kStart;
			case Phase::kRunning:
			case Phase::kEnded:
			case Phase::kNotHere:
				return Act::kNothing;
			}
			return Act::kNothing;
		}

		// The caller's start (Act::kStart) gave the quest's aliases a_note and the game took it: kept for the run.
		void StartMade(std::uint32_t a_questId, StartNote a_note)
		{
			const auto it = quests.find(a_questId);
			if (it != quests.end()) {
				it->second.counts.startedHere = true;
				it->second.counts.start = std::move(a_note);
			}
		}

		// The caller's start could not be made: the game would not start the quest (a_retry: tried again after
		// RETRY_EVERY, START_TRIES times in all with the same fills, and at once when new fills come), or the plan left an
		// alias that needs the Story Manager's event without a fill (it cannot start here: tried again only when new fills
		// come). Given up at once, not after START_WAIT: nothing will run. True when the run now waits for new fills.
		bool StartFailed(std::uint32_t a_questId, Clock::time_point a_now, bool a_retry)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || it->second.phase != Phase::kStarting) {
				return false;
			}
			auto&      q = it->second;
			const bool spent = !a_retry || ++q.counts.refused >= START_TRIES;
			q.retryAt = spent ? Clock::time_point::max() : a_now + RETRY_EVERY;
			if (spent && a_retry) {
				++refusedOut;
			}
			GiveUp(q, a_now);
			return spent;
		}

		// A quest this game runs as the run (adopted: it ran here with this game's own pick) holds another location than the
		// host's: the caller stops it, and it is started again for the run once stopped. A radiant job, or a shared quest
		// nothing was done in (JudgeRestart). Once a run: false when it was restarted already (or does not run as the run).
		bool Restart(std::uint32_t a_questId, Clock::time_point a_now)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || !it->second.live || it->second.phase != Phase::kRunning || it->second.counts.restarted) {
				return false;
			}
			auto& q = it->second;
			q.phase = Phase::kRestarting;
			q.since = a_now;
			q.late = true;  // what was made in it is undone by its stop: made again once it runs for the run
			q.counts.restarted = true;
			++restarts;
			return true;
		}

		// Whether the run's references are to be forced into a_questId's aliases now (it runs here as the session's run,
		// its fills are said, and FORCE_EVERY has passed since the last time): the caller forces what does not hold.
		bool ForceDue(std::uint32_t a_questId, Clock::time_point a_now)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || !it->second.live || it->second.phase != Phase::kRunning || !it->second.filled || a_now < it->second.nextForce) {
				return false;
			}
			it->second.nextForce = a_now + FORCE_EVERY;
			return true;
		}

		// A reference forced into a_questId's alias while it runs: one its start gave (missed: the start did not take it)
		// or another (later), each counted once a run. True the first time in the run for that alias and reference (the
		// caller says it then: a script that fills the alias again and again is not a line every FORCE_EVERY).
		bool Forced(std::uint32_t a_questId, const Force& a_force)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || std::ranges::find(it->second.forcedSaid, a_force) != it->second.forcedSaid.end()) {
				return false;
			}
			it->second.forcedSaid.push_back(a_force);
			auto& c = it->second.counts;
			if (std::ranges::find(c.start.forces, a_force) != c.start.forces.end()) {
				++c.missed;
			} else {
				++c.later;
			}
			return true;
		}

		// A reference of the run not loaded here when forced: true the first time in the run for that alias and
		// reference (the caller says it then; it is tried again every FORCE_EVERY all the same, quietly).
		bool NotLoaded(std::uint32_t a_questId, const Force& a_force)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || std::ranges::find(it->second.notLoadedSaid, a_force) != it->second.notLoadedSaid.end()) {
				return false;
			}
			it->second.notLoadedSaid.push_back(a_force);
			++it->second.counts.notLoaded;
			++notLoaded;
			return true;
		}

		// A location alias of a_questId holding another location than the host's while it runs here: true the first time
		// in the run for that alias and location.
		bool LocApart(std::uint32_t a_questId, const Force& a_force)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || std::ranges::find(it->second.locApartSaid, a_force) != it->second.locApartSaid.end()) {
				return false;
			}
			it->second.locApartSaid.push_back(a_force);
			++it->second.counts.locApart;
			++locApart;
			return true;
		}

		// a_questId was each player's own here and is the session's again: a run of it heard meanwhile is taken up now.
		void SharedAgain(std::uint32_t a_questId, Clock::time_point a_now)
		{
			const auto it = quests.find(a_questId);
			if (it != quests.end() && it->second.live && it->second.phase == Phase::kNotHere) {
				it->second.phase = Phase::kWaiting;
				it->second.since = a_now;
			}
		}

		// a_questId is our player's own from now on, in the middle of the session: the run of it is not made here, and a job that
		// runs here for it goes on as our player's, whatever becomes of the host's.
		void OwnNow(std::uint32_t a_questId)
		{
			candidates.erase(a_questId);
			if (const auto it = quests.find(a_questId); it != quests.end()) {
				Quest own;
				own.run = it->second.run;
				own.live = it->second.live;
				own.filled = it->second.filled;
				own.fills = std::move(it->second.fills);
				own.seq = it->second.seq;
				own.phase = Phase::kNotHere;
				it->second = std::move(own);
			}
		}

		// Whether a_questId came to run as the run after it was given up (its stages dropped meanwhile are to be made
		// again from the session's word): true once.
		bool TakeLate(std::uint32_t a_questId)
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && std::exchange(it->second.late, false);
		}

		// The session's stages, objectives and end of a_questId wait (QuestRules::Verdict::kHold): its run is heard and
		// this game has not started the quest for it yet (waiting for its fills, for its start to run, or for its stop to
		// start it again).
		[[nodiscard]] bool Hold(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && it->second.live &&
			       (it->second.phase == Phase::kWaiting || it->second.phase == Phase::kStarting || it->second.phase == Phase::kRestarting);
		}

		// Whether a_questId runs here as the session's run: a radiant job shared only then (its stages reported and made),
		// its last word included while the host's stop of it waits for that (kStopping).
		[[nodiscard]] bool Ours(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && it->second.live && (it->second.phase == Phase::kRunning || it->second.phase == Phase::kStopping);
		}

		// Our game stopped a_questId itself (its event): a run it ran here is not run here any more. A stop made for a
		// restart is the restart's. Nothing is left over of it to stop after a load or the host's reset. True when it ran
		// here for a run (or was kept to judge as left over) and stopped on its own: the caller says so. The host's stop of
		// that run, when it comes, ends the run here (Hear, then Due: kEnd), as when the job stops on its own after it.
		bool StoppedHere(std::uint32_t a_questId)
		{
			bool       ran = false;
			const auto it = quests.find(a_questId);
			if (it != quests.end() && it->second.phase == Phase::kRunning) {
				it->second.phase = Phase::kEnded;
				it->second.selfEnded = true;
				ran = true;
			}
			return candidates.erase(a_questId) > 0 || ran;
		}

		// Our game started a_questId by itself, for no run of the session's (its event): it is this game's own job now,
		// not one left over from another world.
		void StartedHere(std::uint32_t a_questId)
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || !it->second.live) {
				candidates.erase(a_questId);
			}
		}

		[[nodiscard]] const std::vector<Fill>* Fills(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && it->second.filled ? &it->second.fills : nullptr;
		}
		[[nodiscard]] std::optional<Phase> PhaseOf(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			if (it == quests.end() || !it->second.live) {
				return std::nullopt;
			}
			return it->second.phase;
		}
		[[nodiscard]] std::uint32_t RunOf(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() ? it->second.run : 0;
		}
		// Whether the host was near ours as the run's word came.
		[[nodiscard]] bool NearAtWord(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && it->second.nearAtWord;
		}
		[[nodiscard]] bool WasOurs(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() && it->second.wasOurs;
		}
		[[nodiscard]] RunCounts CountsOf(std::uint32_t a_questId) const
		{
			const auto it = quests.find(a_questId);
			return it != quests.end() ? it->second.counts : RunCounts{};
		}

		// The quests heard of whose run is on, for the caller's frame (each one's Due), the oldest heard first (the starts'
		// order under START_PACE).
		[[nodiscard]] std::vector<std::uint32_t> Quests() const
		{
			std::vector<std::pair<std::uint64_t, std::uint32_t>> order;
			order.reserve(quests.size());
			for (const auto& [id, q] : quests) {
				if (q.live) {
					order.emplace_back(q.seq, id);
				}
			}
			std::ranges::sort(order);
			std::vector<std::uint32_t> out;
			out.reserve(order.size());
			for (const auto& [seq, id] : order) {
				out.push_back(id);
			}
			return out;
		}
		[[nodiscard]] std::size_t Live() const
		{
			return static_cast<std::size_t>(std::ranges::count_if(quests, [](const auto& a_q) { return a_q.second.live; }));
		}
		[[nodiscard]] std::uint64_t Started() const { return started; }
		[[nodiscard]] std::uint64_t Adopted() const { return adopted; }
		[[nodiscard]] std::uint64_t GaveUp() const { return gaveUp; }
		[[nodiscard]] std::uint64_t Retried() const { return retried; }
		// Runs whose starts the game would not make START_TRIES times with the same fills: waiting for new ones.
		[[nodiscard]] std::uint64_t RefusedOut() const { return refusedOut; }
		[[nodiscard]] std::uint64_t Restarts() const { return restarts; }
		[[nodiscard]] std::uint64_t HeldFar() const { return heldFar; }      // runs whose start was held for a far host
		[[nodiscard]] std::uint64_t FarGaveUp() const { return farGaveUp; }  // ... given up after START_FAR_WAIT
		[[nodiscard]] std::uint64_t NotLoadedCount() const { return notLoaded; }  // distinct, over every run
		[[nodiscard]] std::uint64_t LocApartCount() const { return locApart; }    // distinct, over every run

		// ---- what this game ran for runs, after the runs are gone -----------------------------------------------------
		//
		// A radiant job this game started or took for a run of the session's goes on running when the session's runs are
		// no longer this game's word: the host's world new (it loaded a save from before the job, or came in again), this
		// game's own load of a save it made while the job ran for a run (its co-save names it), the session's end. Those
		// quests are kept (candidates); once this game is a friend in a session and START_WAIT has passed since the
		// session's runs were asked for again (Arm), each that no run has claimed is one to stop here (Orphans): it ran for
		// a run that the host's world does not have. A shared quest is never stopped (the caller's: forward only).

		// The session's runs are no longer this game's word (a welcome, the host's world new, a load, the session's end):
		// what this game ran for them is kept as candidates, and nothing is judged until Arm.
		void Clear()
		{
			for (const auto& [id, q] : quests) {
				if (q.live && OursPhase(q)) {
					candidates.insert(id);
				}
			}
			quests.clear();
			armedAt.reset();
		}

		// This game loaded a save (or began a new game): its quests are that world's, and the ones it ran for the
		// session's runs when it was saved are a_saved (its co-save; none for a new game). What ran in the world before
		// is gone with it.
		void Loaded(const std::vector<std::uint32_t>& a_saved)
		{
			quests.clear();
			candidates = std::unordered_set<std::uint32_t>(a_saved.begin(), a_saved.end());
			armedAt.reset();
		}

		// So long was no play (QuestRules::PlayTime): a start held for a far host waits on.
		void NotPlayed(Clock::duration a_time, Clock::time_point a_now)
		{
			for (auto& [id, q] : quests) {
				if (q.farSince) {
					*q.farSince = (std::min)(*q.farSince + a_time, a_now);
				}
			}
		}

		// This game is a friend in a session and asked for the session's runs (welcomed, the host's world new, its own
		// load): the candidates that no run claims within START_WAIT are judged then.
		void Arm(Clock::time_point a_now) { armedAt = a_now; }

		// This game is the host (its world is the session's): the jobs in it are its own, none is left over.
		void Forsake()
		{
			candidates.clear();
			armedAt.reset();
		}

		// The quests to stop here now: candidates no run claimed in START_WAIT since Arm (once each; the caller stops each
		// that is a radiant job and runs here).
		std::vector<std::uint32_t> Orphans(Clock::time_point a_now)
		{
			if (!armedAt || a_now - *armedAt < START_WAIT) {
				return {};
			}
			armedAt.reset();
			std::vector<std::uint32_t> out;
			for (const auto id : candidates) {
				const auto it = quests.find(id);
				if (it == quests.end() || !it->second.live) {
					out.push_back(id);
				}
			}
			candidates.clear();
			std::ranges::sort(out);
			orphans += out.size();
			return out;
		}

		// What this game runs, or ran, for the session's runs (the co-save's list: the caller keeps the radiant jobs that
		// run): the quests that run for a run now and the candidates not judged yet.
		[[nodiscard]] std::vector<std::uint32_t> Ran() const
		{
			std::vector<std::uint32_t> out(candidates.begin(), candidates.end());
			for (const auto& [id, q] : quests) {
				if (q.live && OursPhase(q) && !candidates.contains(id)) {
					out.push_back(id);
				}
			}
			std::ranges::sort(out);
			return out;
		}
		[[nodiscard]] std::size_t Candidates() const { return candidates.size(); }
		[[nodiscard]] std::uint64_t OrphansFound() const { return orphans; }

	private:
		struct Quest
		{
			std::uint32_t      run = 0;
			std::uint64_t      seq = 0;            // the order runs were heard in (the oldest started first)
			bool               live = false;
			bool               filled = false;
			bool               stopFirst = false;  // an earlier run's job, still stopping here, to stop before this run starts
			bool               wasOurs = false;  // an earlier run of the quest ran here as the session's
			bool               late = false;     // runs here after it was given up: its dropped stages to be made again
			bool               selfEnded = false;  // ran here for the run and stopped here on its own before the run's stop
			bool               nearAtWord = false;  // the host was near ours as the run's word came (Here::hostNear)
			std::optional<Clock::time_point> farSince;  // its start first held for a far host (HoldFar)
			Phase              phase = Phase::kWaiting;
			Clock::time_point  since{};
			Clock::time_point  nextForce{};
			Clock::time_point  retryAt = Clock::time_point::max();
			std::vector<Fill>  fills;
			RunCounts          counts;
			std::vector<Force> notLoadedSaid;
			std::vector<Force> locApartSaid;
			std::vector<Force> forcedSaid;
		};

		// Whether a start for the run is held now: the quest's start-up stage moves the player (Here::startUpMoves), and the
		// host was not near as the run's word came and is not near now. kHeldFar the first time in the run (said once),
		// kNothing after; nothing when the start may be made.
		std::optional<Act> HoldFar(Quest& a_q, const Here& a_here, Clock::time_point a_now)
		{
			if (!a_here.startUpMoves || a_here.hostNear || a_q.nearAtWord) {
				return std::nullopt;
			}
			if (a_q.farSince) {
				return Act::kNothing;
			}
			a_q.farSince = a_now;
			a_q.counts.heldFar = true;
			++heldFar;
			return Act::kHeldFar;
		}

		// Its stages are no longer held (a radiant job's dropped, a shared quest's made as they come): should the run come
		// to run here after all, what the session said of it is made again then (late).
		Act GiveUp(Quest& a_q, Clock::time_point)
		{
			a_q.phase = Phase::kGaveUp;
			a_q.late = true;
			++gaveUp;
			return Act::kGiveUp;
		}

		// A quest this game started or took for the run, even one given up before it ran (it may run yet).
		[[nodiscard]] static bool OursPhase(const Quest& a_q)
		{
			return a_q.phase == Phase::kRunning || a_q.phase == Phase::kStarting || a_q.phase == Phase::kRestarting ||
			       a_q.phase == Phase::kStopping || (a_q.phase == Phase::kGaveUp && a_q.counts.startedHere);
		}

		// The run is over here: no longer heard of.
		static void End(Quest& a_q)
		{
			const auto run = a_q.run;
			const auto seq = a_q.seq;
			a_q = Quest{};
			a_q.run = run;
			a_q.seq = seq;
		}

		std::unordered_map<std::uint32_t, Quest> quests;
		std::unordered_set<std::uint32_t>        candidates;  // ran here for runs that are no longer this game's word
		std::optional<Clock::time_point>         armedAt;
		Clock::time_point                        nextStart{};  // no start for a run before this (START_PACE)
		std::uint64_t                            heardSeq = 0;
		std::uint64_t                            orphans = 0;
		std::uint64_t                            started = 0;
		std::uint64_t                            adopted = 0;
		std::uint64_t                            gaveUp = 0;
		std::uint64_t                            retried = 0;
		std::uint64_t                            refusedOut = 0;
		std::uint64_t                            restarts = 0;
		std::uint64_t                            heldFar = 0;
		std::uint64_t                            farGaveUp = 0;
		std::uint64_t                            notLoaded = 0;
		std::uint64_t                            locApart = 0;
	};

	// ---- a start for a run: which alias gets what --------------------------------------------------------------------

	// How an alias's record says it is filled (the engine's numbering, RE::BGSBaseAlias::FILL_TYPE; a location alias uses
	// the same field and numbers: a specific location is kForced, find a matching location kConditions).
	enum class FillType : std::uint16_t
	{
		kConditions = 0,
		kForced = 1,
		kFromAlias = 2,
		kFromEvent = 3,
		kCreated = 4,
		kFromExternal = 5,
		kUniqueActor = 6,
		kNearAlias = 7,
	};

	// One alias of the quest as its record has it.
	struct AliasRecord
	{
		std::uint32_t aliasId = 0;
		bool          location = false;  // a location alias (else a reference alias)
		FillType      fill = FillType::kConditions;
		bool          optional = false;
	};

	// What a start for a run makes of one alias's record for the start.
	enum class Way : std::uint8_t
	{
		kOwn,   // left as it is: this game's own pick
		kRef,   // a forced fill of the host's reference (formId)
		kLoc,   // a forced fill of the host's location (formId)
		kNone,  // a forced fill of none (an optional alias the host's game left empty)
	};

	struct PlanStep
	{
		std::uint32_t aliasId = 0;
		bool          location = false;
		Way           way = Way::kOwn;
		std::uint32_t formId = 0;
		bool operator==(const PlanStep&) const = default;
	};

	struct StartPlan
	{
		std::vector<PlanStep>      steps;       // one per alias of the record, in its order
		StartNote                  note;        // the counts the start gives (refs, locs, nones, own, notLoaded, forces)
		std::size_t                locsKept = 0;  // location aliases left this game's own: no location can be written here
		std::vector<std::uint32_t> needsEvent;  // aliases left this game's own that only the Story Manager's event fills
		// A start without the event fails when an alias the event fills, and the quest needs, has nothing forced into it.
		[[nodiscard]] bool CanStart() const { return needsEvent.empty(); }
	};

	// The plan of a start for a run: each alias the host's game filled with a form this game has (loaded: a_have) is made
	// a forced fill of it, an optional one the host left empty a forced fill of none, and the rest keep this game's own
	// pick (a created actor, a form not loaded here or of a plugin this game lacks, or a location while a_locWritable is
	// false: the layout of a location alias's record is not known here). An alias left so that only the Story Manager's
	// event fills, and not optional, means the quest cannot start here (CanStart false).
	[[nodiscard]] inline StartPlan PlanStart(const std::vector<AliasRecord>& a_aliases, const std::vector<Fill>* a_fills, bool a_locWritable,
		const std::function<bool(std::uint32_t a_formId, bool a_location)>& a_have)
	{
		StartPlan plan;
		for (const auto& alias : a_aliases) {
			const Fill* said = nullptr;
			if (a_fills) {
				const auto it = std::ranges::find(*a_fills, alias.aliasId, &Fill::aliasId);
				said = it != a_fills->end() ? &*it : nullptr;
			}
			PlanStep step{ alias.aliasId, alias.location, Way::kOwn, 0 };
			const auto want = alias.location ? Fill::kLoc : Fill::kRef;
			if (alias.location && !a_locWritable) {
				++plan.locsKept;
			} else if (said && said->kind == want) {
				if (a_have(said->refId, alias.location)) {
					step.way = alias.location ? Way::kLoc : Way::kRef;
					step.formId = said->refId;
				} else {
					++plan.note.notLoaded;
				}
			} else if (said && said->kind == Fill::kEmpty && alias.optional) {
				step.way = Way::kNone;
			}
			switch (step.way) {
			case Way::kRef:
				++plan.note.refs;
				plan.note.forces.push_back({ step.aliasId, step.formId });
				break;
			case Way::kLoc:
				++plan.note.locs;
				break;
			case Way::kNone:
				++plan.note.nones;
				break;
			case Way::kOwn:
				++plan.note.own;
				if (alias.fill == FillType::kFromEvent && !alias.optional) {
					plan.needsEvent.push_back(alias.aliasId);
				}
				break;
			}
			plan.steps.push_back(step);
		}
		return plan;
	}

	// ---- a quest a friend's game started ------------------------------------------------------------------------------

	using RunAnswer = Protocol::FriendRunAnswer;

	// How long the host's game keeps a friend's start while its own player is in a talk or a scene, and how long the friend's
	// game waits for the answer (the host's wait and the way there and back).
	inline constexpr auto ASK_KEPT = std::chrono::seconds{ 20 };
	inline constexpr auto ASK_WAIT = std::chrono::seconds{ 30 };

	// The host's game: what becomes of a friend's start. a_here: the quest in our game, hostNear read as the friend's
	// nearness; a_plan: the start with their fills. A radiant job is about its targets alone, so one of them that can't be
	// given here makes it another job, and it is not started; a shared quest is the same story with one of ours in its place.
	[[nodiscard]] inline RunAnswer::Answer JudgeFriendRun(const Here& a_here, const std::vector<Fill>& a_fills, const StartPlan& a_plan)
	{
		if (!a_here.exists || (!a_here.shared && !a_here.radiant)) {
			return RunAnswer::kNotShared;
		}
		if (a_here.running || a_here.starting) {
			return RunAnswer::kRunsHere;
		}
		if (a_here.ended && !a_here.radiant) {
			return RunAnswer::kEnded;
		}
		if (a_here.startUpMoves && !a_here.hostNear) {
			return RunAnswer::kFar;
		}
		if (!a_plan.CanStart()) {
			return RunAnswer::kCannotFill;
		}
		if (a_here.radiant && (a_plan.locsKept != 0 || a_plan.note.notLoaded != 0 || std::ranges::any_of(a_fills, [](const Fill& a_f) { return a_f.kind == Fill::kUnknown; }))) {
			return RunAnswer::kCannotFill;
		}
		return RunAnswer::kTaken;
	}

	// A friend's game: the quests it started and asked the host's to start.
	class FriendAsks
	{
	public:
		// a_questId started here, of our player's own doing: the number to ask with; none while it is asked already.
		std::optional<std::uint32_t> Ask(std::uint32_t a_questId, Clock::time_point a_now)
		{
			const auto it = asks.find(a_questId);
			if (it != asks.end() && a_now - it->second.since < ASK_WAIT) {
				return std::nullopt;
			}
			asks[a_questId] = { ++counter, a_now, false };
			return counter;
		}

		// The host's answer. False when it is to no ask of ours that is on.
		bool Answered(const RunAnswer& a_answer)
		{
			const auto it = asks.find(a_answer.questId);
			if (it == asks.end() || it->second.run != a_answer.run) {
				return false;
			}
			if (a_answer.answer == RunAnswer::kTaken) {
				it->second.taken = true;
			} else {
				asks.erase(it);
			}
			return true;
		}

		// The host's run of a_questId is ours here now: whether it is the one we asked for, so what was done in it here before
		// is the session's. The ask is done.
		bool TakeAdopted(std::uint32_t a_questId)
		{
			const auto it = asks.find(a_questId);
			const bool ours = it != asks.end() && it->second.taken;
			if (it != asks.end()) {
				asks.erase(it);
			}
			return ours;
		}

		// a_questId stopped here before the host's run of it was ours: the number to call back.
		std::optional<std::uint32_t> Stopped(std::uint32_t a_questId)
		{
			const auto it = asks.find(a_questId);
			if (it == asks.end()) {
				return std::nullopt;
			}
			const auto run = it->second.run;
			asks.erase(it);
			return run;
		}

		void                      Clear() { asks.clear(); }
		[[nodiscard]] std::size_t Size() const { return asks.size(); }

	private:
		struct One
		{
			std::uint32_t     run = 0;
			Clock::time_point since{};
			bool              taken = false;
		};
		std::unordered_map<std::uint32_t, One> asks;
		std::uint32_t                          counter = 0;
	};

	// The host's game: friends' starts, in the order heard, one at a time.
	class FriendStarts
	{
	public:
		struct One
		{
			Run               run;
			Clock::time_point since{};
		};

		void Hear(const Run& a_run, Clock::time_point a_now)
		{
			if (waiting.size() < MAX_WAITING) {
				waiting.push_back({ a_run, a_now });
			}
		}

		// The friend's game says it is over there. True when ours started it for that ask and its run is on: it is to be
		// stopped here too. One still waiting is forgotten.
		bool Stopped(const Run& a_run)
		{
			std::erase_if(waiting, [&](const One& a_w) { return a_w.run.playerId == a_run.playerId && a_w.run.questId == a_run.questId; });
			const auto it = made.find(a_run.questId);
			return it != made.end() && it->second == std::pair{ a_run.playerId, a_run.run } && made.erase(a_run.questId) != 0;
		}

		// The next to judge; a_late: it waited too long. None while a_busy, but for one that is late.
		std::optional<Run> Next(bool a_busy, Clock::time_point a_now, bool& a_late)
		{
			a_late = !waiting.empty() && a_now - waiting.front().since >= ASK_KEPT;
			if (waiting.empty() || (a_busy && !a_late)) {
				return std::nullopt;
			}
			auto run = std::move(waiting.front().run);
			waiting.pop_front();
			return run;
		}

		// The quest the next start is of (0: none waits).
		[[nodiscard]] std::uint32_t First() const { return waiting.empty() ? 0 : waiting.front().run.questId; }

		// Whether a start of the quest is waiting: its stages wait behind it, or the first would start it with our own picks.
		[[nodiscard]] bool Waits(std::uint32_t a_questId) const
		{
			return std::ranges::any_of(waiting, [&](const One& a_w) { return a_w.run.questId == a_questId; });
		}

		void Made(const Run& a_run) { made[a_run.questId] = { a_run.playerId, a_run.run }; }
		// Whose start the run of a_questId is (0: our own player's, or the game's).
		[[nodiscard]] std::uint32_t StarterOf(std::uint32_t a_questId) const
		{
			const auto it = made.find(a_questId);
			return it != made.end() ? it->second.first : 0;
		}
		void Over(std::uint32_t a_questId) { made.erase(a_questId); }
		void Clear()
		{
			waiting.clear();
			made.clear();
		}

	private:
		static constexpr std::size_t MAX_WAITING = 64;

		std::deque<One>                                                    waiting;
		std::unordered_map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> made;  // quest -> whose, their number
	};

	// ---- a location alias's record and the quest's locations, found and checked ------------------------------------

	// Where a location alias's record keeps the location it is forced to: one of LOC_SLOTS pointer-sized slots after the
	// base alias (RE::BGSLocAlias's unknown members), found at the catalog by the aliases the load order forces to a
	// specific location: the slot that holds a known location in every one of them (LOC_PROBE_MIN at least), and in no
	// other slot in all of them. None when the records do not agree: then no location is written here (each game's own).
	inline constexpr std::size_t LOC_SLOTS = 6;
	inline constexpr std::size_t LOC_PROBE_MIN = 5;

	class LocProbe
	{
	public:
		// One location alias forced by its record to a location: a_hits bit i set when slot i holds a known location.
		void Sample(std::uint8_t a_hits)
		{
			++samples;
			for (std::size_t i = 0; i < LOC_SLOTS; ++i) {
				if ((a_hits & (1u << i)) != 0) {
					++hits[i];
				}
			}
		}
		[[nodiscard]] std::optional<std::size_t> Slot() const
		{
			if (samples < LOC_PROBE_MIN) {
				return std::nullopt;
			}
			std::optional<std::size_t> found;
			for (std::size_t i = 0; i < LOC_SLOTS; ++i) {
				if (hits[i] == samples) {
					if (found) {
						return std::nullopt;  // two slots agree: which one the engine reads is not known
					}
					found = i;
				}
			}
			return found;
		}
		[[nodiscard]] std::size_t Samples() const { return samples; }

	private:
		std::array<std::size_t, LOC_SLOTS> hits{};
		std::size_t                        samples = 0;
	};

	// Whether the quest's map of filled location aliases (RE::TESQuest's alias map beside its references', read as alias
	// id -> location) is what this game reads it as: checked on the running quests' location aliases their records force
	// to a location, each of which must hold that one. Until LOC_CHECK_MIN agree (at least LOC_CHECK_SHARE of them) the
	// locations read are said as unknown (each game's own pick); one that disagrees too often makes it bad for good.
	inline constexpr std::size_t LOC_CHECK_MIN = 5;
	inline constexpr std::size_t LOC_CHECK_SHARE = 80;  // per cent

	class LocCheck
	{
	public:
		enum class State : std::uint8_t
		{
			kUnread,    // not enough read yet
			kVerified,  // the map holds the forced locations: locations read are said
			kBad,       // it does not: locations are never said (each game's own pick)
		};

		// A forced location alias of a running quest: whether the map held its record's location.
		void Sample(bool a_held)
		{
			if (state != State::kUnread) {
				return;
			}
			++samples;
			held += a_held ? 1 : 0;
			if (samples >= LOC_CHECK_MIN) {
				state = held * 100 >= samples * LOC_CHECK_SHARE ? State::kVerified : State::kBad;
			}
		}
		[[nodiscard]] State Now() const { return state; }
		[[nodiscard]] std::size_t Samples() const { return samples; }
		[[nodiscard]] std::size_t Held() const { return held; }

	private:
		State       state = State::kUnread;
		std::size_t samples = 0;
		std::size_t held = 0;
	};

	[[nodiscard]] constexpr std::string_view LocStateName(LocCheck::State a_state)
	{
		switch (a_state) {
		case LocCheck::State::kUnread:
			return "unread";
		case LocCheck::State::kVerified:
			return "verified";
		case LocCheck::State::kBad:
			return "bad";
		}
		return "?";
	}

	// ---- the references, compared --------------------------------------------------------------------------------

	// How the session's fills of a quest stand against this game's (a_ours: what its aliases hold here, in this game's
	// numbering, as kEmpty, kRef, kLoc, kRuntime or kUnknown).
	// A location alias apart from the session's.
	struct LocHere
	{
		std::uint32_t aliasId = 0;
		std::uint32_t refId = 0;  // the location the session's alias holds
		std::uint32_t ours = 0;   // the one ours holds; 0: ours is empty
		bool operator==(const LocHere&) const = default;
	};

	struct Compare
	{
		std::vector<Force>   force;    // a reference of the load order the session's alias holds and ours does not
		std::vector<LocHere> locs;     // a location the session's alias holds and ours does not (given only at a start)
		std::size_t        same = 0;     // the session's references and locations our aliases hold already
		std::size_t        runtime = 0;  // the host's alias holds a reference its game made as it ran: ours stays our own
		std::size_t        unknown = 0;  // ... a form of a plugin this game lacks (or not read): ours stays our own
		std::size_t        extra = 0;    // the host's alias holds nothing, ours something (no alias is cleared here)
		std::size_t        unread = 0;   // the session's alias holds a form, ours cannot be read here (a location while
		                                 // this game's location map is not checked): neither same nor apart
		[[nodiscard]] bool Same() const { return force.empty() && locs.empty() && unread == 0; }
		[[nodiscard]] bool RefsSame() const { return force.empty(); }    // the references alone: what the plain legs read
		[[nodiscard]] bool LocsSame() const { return locs.empty() && unread == 0; }  // only where both games read locations
	};

	[[nodiscard]] inline Compare Against(const std::vector<Fill>& a_session, const std::vector<Fill>& a_ours)
	{
		const auto ours = QuestRuns::Sorted(a_ours);
		const auto find = [&](std::uint32_t a_alias) -> const Fill* {
			const auto it = std::ranges::lower_bound(ours, a_alias, {}, &Fill::aliasId);
			return it != ours.end() && it->aliasId == a_alias ? &*it : nullptr;
		};
		Compare out;
		for (const auto& fill : QuestRuns::Sorted(a_session)) {
			const auto here = find(fill.aliasId);
			switch (fill.kind) {
			case Fill::kRef:
			case Fill::kLoc:
				if (here && here->kind == fill.kind && here->refId == fill.refId) {
					++out.same;
				} else if (here && here->kind == Fill::kUnknown) {
					// this game cannot read what its alias holds (a location while its location map is not checked): not
					// known to be apart, so never forced, restarted for or said apart; each game's own pick
					++out.unread;
				} else if (fill.kind == Fill::kRef) {
					out.force.push_back({ fill.aliasId, fill.refId });
				} else {
					out.locs.push_back({ fill.aliasId, fill.refId, here && here->kind == Fill::kLoc ? here->refId : 0 });
				}
				break;
			case Fill::kRuntime:
				++out.runtime;
				break;
			case Fill::kUnknown:
				++out.unknown;
				break;
			case Fill::kEmpty:
				if (here && here->kind != Fill::kEmpty) {
					++out.extra;
				}
				break;
			default:
				break;
			}
		}
		return out;
	}

	// ---- a shared quest that runs here in another place than the host's ------------------------------------------------

	// Whether an alias of the quest is filled from one of the locations apart: the place matters to what the quest picked
	// here. a_from: the alias each alias is filled from by its record (FillType::kFromAlias), one entry per such alias.
	[[nodiscard]] inline bool PicksFrom(const std::vector<LocHere>& a_apart, const std::vector<std::uint32_t>& a_from)
	{
		return std::ranges::any_of(a_apart, [&](const LocHere& a_l) { return std::ranges::find(a_from, a_l.aliasId) != a_from.end(); });
	}

	// What this game reads of a shared quest that ran here before the host's run came and holds another location than the
	// host's. It may be stopped and started again with the host's only while our player has done nothing in it.
	struct RestartFacts
	{
		bool picks = false;       // PicksFrom
		bool stages = false;      // a stage of it is done or current here
		bool stagesRead = false;  // the done bit is trusted (else a stage done cannot be told)
		bool objectives = false;  // an objective of it is shown, completed or failed
		bool held = false;        // our player holds a thing of one of its aliases
		bool read = false;        // a book of one of its aliases was read
		bool scene = false;       // a scene of it plays
		bool otherScene = false;  // our player is in a scene of another quest
		bool talk = false;        // our player is in a talk
		bool shutDown = false;    // it has a stage the game runs as it stops
		bool runOnce = false;     // the game would not start it again
		bool leansOn = false;     // another quest that runs fills an alias from it
		bool moves = false;       // its start-up stage moves the player
		bool startable = false;   // a start with the host's fills can be made, every location apart given
		bool taken = false;       // another quest keeps a location apart, and the alias takes no reserved one
		std::optional<bool> timed;  // a script of it or its aliases waits for a timed update; none: not told in this game
	};

	enum class Left : std::uint8_t
	{
		kNot,  // it is started again
		kBefore,  // it was started again already while this game runs (Restarts::Made)
		kNoPicks,
		kStage,
		kStagesUnread,
		kObjective,
		kHeld,
		kRead,
		kScene,
		kOtherScene,
		kTalk,
		kShutDown,
		kRunOnce,
		kLeansOn,
		kMoves,
		kNoStart,
		kTaken,
		kTimed,
		kTimedUnread,
		kStartedHere,  // it runs as this game started it for the host's run: the host's location changed since
		kMayNot,       // a start of it is refused here now (QuestSync's MayTouch)
	};

	// Whether a reason only puts it off: it says nothing of what was done in the quest here, and passes. Every other one leaves the quest
	// alone for as long as the game runs (Restarts).
	[[nodiscard]] constexpr bool PutsOff(Left a_left)
	{
		return a_left == Left::kTalk || a_left == Left::kOtherScene || a_left == Left::kStagesUnread || a_left == Left::kNoStart || a_left == Left::kTaken ||
		       a_left == Left::kStartedHere || a_left == Left::kMayNot;
	}

	[[nodiscard]] constexpr Left JudgeRestart(const RestartFacts& a_f)
	{
		if (!a_f.picks) {
			return Left::kNoPicks;
		}
		if (a_f.stages) {
			return Left::kStage;
		}
		if (a_f.objectives) {
			return Left::kObjective;
		}
		if (a_f.held) {
			return Left::kHeld;
		}
		if (a_f.read) {
			return Left::kRead;
		}
		if (a_f.shutDown) {
			return Left::kShutDown;
		}
		if (a_f.runOnce) {
			return Left::kRunOnce;
		}
		if (a_f.leansOn) {
			return Left::kLeansOn;
		}
		if (a_f.moves) {
			return Left::kMoves;
		}
		if (!a_f.timed) {
			return Left::kTimedUnread;
		}
		if (*a_f.timed) {
			return Left::kTimed;
		}
		if (a_f.scene) {
			return Left::kScene;
		}
		// what only puts it off comes last: it hides no reason that lasts
		if (!a_f.stagesRead) {
			return Left::kStagesUnread;
		}
		if (!a_f.startable) {
			return Left::kNoStart;
		}
		if (a_f.taken) {
			return Left::kTaken;
		}
		if (a_f.otherScene) {
			return Left::kOtherScene;
		}
		if (a_f.talk) {
			return Left::kTalk;
		}
		return Left::kNot;
	}

	// For the log: why it is left as it is.
	[[nodiscard]] constexpr std::string_view LeftName(Left a_left)
	{
		switch (a_left) {
		case Left::kNot:
			return "nothing keeps it";
		case Left::kBefore:
			return "it was started again once already";
		case Left::kNoPicks:
			return "nothing in it is picked from that location";
		case Left::kStage:
			return "a stage of it is done here";
		case Left::kStagesUnread:
			return "its done stages can't be read in this game";
		case Left::kObjective:
			return "an objective of it is shown here";
		case Left::kHeld:
			return "our player holds a thing of it";
		case Left::kRead:
			return "a book of it was read here";
		case Left::kScene:
			return "a scene of it plays";
		case Left::kOtherScene:
			return "our player is in a scene";
		case Left::kTalk:
			return "our player is in a talk";
		case Left::kShutDown:
			return "it has a stage that runs as it stops";
		case Left::kRunOnce:
			return "the game starts it only once";
		case Left::kLeansOn:
			return "another quest takes a part from it";
		case Left::kMoves:
			return "its start moves the player";
		case Left::kNoStart:
			return "it can't be started with what the host's holds";
		case Left::kTaken:
			return "another quest keeps the host's location here";
		case Left::kTimed:
			return "a script of it waits for a timed update";
		case Left::kTimedUnread:
			return "timed updates can't be read in this game";
		case Left::kStartedHere:
			return "it was started here for the host's run";
		case Left::kMayNot:
			return "a start of it is not allowed here now";
		}
		return "?";
	}

	// What was judged of the shared quests in another place, for as long as the game runs (through a reconnect and a load).
	// A reason to leave a quest can pass without the quest being untouched again (the thing of it our player held is
	// dropped, the script's timer has gone off and is not set anew yet), so one left alone once stays so; only what PutsOff
	// says is judged afresh. A quest is started again once.
	class Restarts
	{
	public:
		// What holds without looking at the quest; none: it is to be judged.
		[[nodiscard]] std::optional<Left> Known(std::uint32_t a_questId) const
		{
			const auto it = settled.find(a_questId);
			return it != settled.end() ? std::optional{ it->second } : std::nullopt;
		}
		void Judged(std::uint32_t a_questId, Left a_left)
		{
			if (a_left != Left::kNot && !PutsOff(a_left)) {
				settled.try_emplace(a_questId, a_left);
			}
		}
		void Made(std::uint32_t a_questId) { settled.insert_or_assign(a_questId, Left::kBefore); }

	private:
		std::unordered_map<std::uint32_t, Left> settled;
	};

	// A shared quest stopped to start again, looked at every tick until it runs: whatever became of the host's run
	// meanwhile, it never stays stopped.
	enum class Open : std::uint8_t
	{
		kWait,   // its start is under way, or still to come from the host's run
		kOver,   // it runs (or is ended, or gone): nothing is owed
		kStart,  // no start of the host's is coming: started with this game's own picks
	};

	// Whether a quest that started in a friend's game is our player's own start, which the host's game is asked to make too: not
	// one started for a run (a_phase), nor one that only runs again after its stop for the host's location (a_open).
	[[nodiscard]] constexpr bool OursToAsk(std::optional<Phase> a_phase, bool a_open)
	{
		return !a_phase && !a_open;
	}

	// a_phase: where the follower stands with a run of it, if there is one. a_mayCome: this game is a friend in a session, so
	// the word on a run may still come. a_waited: since it was stopped (or the save it was stopped in was loaded).
	[[nodiscard]] constexpr Open JudgeOpen(const Here& a_here, std::optional<Phase> a_phase, bool a_mayCome, Clock::duration a_waited)
	{
		if (!a_here.exists || a_here.ended) {
			return Open::kOver;
		}
		if (a_phase == Phase::kRestarting) {
			return Open::kWait;  // even while it still runs: its stop may be under way (Follower::Due ends this phase)
		}
		if (a_here.running) {
			return Open::kOver;
		}
		if (a_here.starting || a_phase == Phase::kWaiting || a_phase == Phase::kStarting) {
			return Open::kWait;  // these phases end by themselves too
		}
		if ((a_here.stopping || (!a_phase && a_mayCome)) && a_waited < START_WAIT) {
			return Open::kWait;
		}
		return Open::kStart;
	}

	// The script engine's handle of a quest is its form id with FFFF above it, an alias's its form id with the alias's
	// number above it, and nothing in the top word (1.7.104 +9B9610): whether a_handle is one of a_questId's.
	[[nodiscard]] constexpr bool HandleOfQuest(std::uint64_t a_handle, std::uint32_t a_questId)
	{
		return a_questId != 0 && (a_handle >> 48) == 0 && static_cast<std::uint32_t>(a_handle) == a_questId;
	}

	// The host's game: what one reference alias holds, for the wire (a reference made as the game ran is no other game's).
	[[nodiscard]] inline Fill FillOf(std::uint32_t a_aliasId, std::uint32_t a_refId)
	{
		if (a_refId == 0) {
			return { a_aliasId, 0, Fill::kEmpty };
		}
		if (FormIds::IsRuntime(a_refId)) {
			return { a_aliasId, 0, Fill::kRuntime };
		}
		return { a_aliasId, a_refId, Fill::kRef };
	}

	// ... and one location alias: a_read false when the location could not be read (the map's layout not checked yet, or
	// bad): unknown, each game's own pick.
	[[nodiscard]] inline Fill LocFillOf(std::uint32_t a_aliasId, std::uint32_t a_locId, bool a_read)
	{
		if (!a_read) {
			return { a_aliasId, 0, Fill::kUnknown };
		}
		if (a_locId == 0) {
			return { a_aliasId, 0, Fill::kEmpty };
		}
		if (FormIds::IsRuntime(a_locId)) {
			return { a_aliasId, 0, Fill::kRuntime };
		}
		return { a_aliasId, a_locId, Fill::kLoc };
	}

	// How many of the fills are references (kRef) and locations (kLoc): what a start for the run gives, at most.
	[[nodiscard]] inline std::size_t CountOf(const std::vector<Fill>& a_fills, Fill::Kind a_kind)
	{
		return static_cast<std::size_t>(std::ranges::count(a_fills, static_cast<std::uint8_t>(a_kind), &Fill::kind));
	}

	// The fills as the dev command and the rig read them: "alias:ref" by alias id, ref in hex, "alias:Lloc" for a
	// location, "-" for empty, "rt" for a runtime form, "?" for one of a plugin this game lacks (or not read); "-" for
	// none at all.
	[[nodiscard]] inline std::string Describe(const std::vector<Fill>& a_fills)
	{
		std::string out;
		for (const auto& fill : QuestRuns::Sorted(a_fills)) {
			if (!out.empty()) {
				out += ',';
			}
			out += std::to_string(fill.aliasId);
			out += ':';
			switch (fill.kind) {
			case Fill::kRef:
			case Fill::kLoc:
				{
					char hex[9];
					std::snprintf(hex, sizeof hex, "%08X", fill.refId);
					if (fill.kind == Fill::kLoc) {
						out += 'L';
					}
					out += hex;
					break;
				}
			case Fill::kRuntime:
				out += "rt";
				break;
			case Fill::kUnknown:
				out += '?';
				break;
			default:
				out += '-';
				break;
			}
		}
		return out.empty() ? "-" : out;
	}
}
