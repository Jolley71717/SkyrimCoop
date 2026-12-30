#pragma once

#include "Protocol.h"
#include "game/GiftRules.h"
#include "game/RewardRules.h"
#include "game/StoryLives.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace SKSE
{
	class SerializationInterface;
}

// Shared quests in a session (docs/DESIGN.md, "Quests"; the rules, free of the game, are src/game/QuestRules.h and, for
// runs and aliases, src/game/QuestRunRules.h).
// What our game does is read from the game itself: a stage done (TESQuestStageEvent), a quest started or stopped
// (TESQuestStartStopEvent), and, polled every second, the objectives and ends of the shared quests that run and the
// references and locations their aliases hold. Each is reported when the session doesn't know it yet. The session's
// word is made here where this game is behind, by the game's own console commands (setstage, SetObjectiveDisplayed,
// SetObjectiveCompleted, SetObjectiveFailed, CompleteQuest; a failed end by the quest's own flag), a stage at a time,
// so each quest's own scripts run here as they ran in the game that did the step. The host's game says its world's quests at its welcome and after each load (kQuestReset, then its
// runs and its snapshot): the host's save is the world.
//
// Runs: the host's game says each shared quest and radiant job it starts (kQuestRun) with the references and locations
// its aliases hold; a friend's game starts the quest with them (or forces the references into the quest that runs there
// already, and starts a radiant job held at another location again) before it makes the run's stages, and stops a
// radiant job the host's game stopped. Given up is not the end: a later word starts it, a later start is the run.
//
// From the tick only (GameThread), except the event sinks, which only queue.
namespace QuestSync
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// At kDataLoaded: the event sinks. False when the game's event source is not there (said in the log).
	bool Install();

	// The session let us in as a_playerId (the host's game when a_host): what this game knew of the session's quests
	// is forgotten; the host's game says its world's quests next,
	// in the place of the session's; or added to them when a_joins: it comes into a new game it started together with the
	// others, whose games have said what they did in it already; or when it is a_back in the session whose connection it
	// lost, in the world it left it in (QuestRules::AddsWorld).
	void Welcomed(std::uint32_t a_playerId, bool a_host, bool a_joins = false, bool a_back = false);

	// Once a tick while in a session and let in: reports what is new here, makes the session's word where this game is
	// behind, and says the host's world or asks for the session's word again after a load.
	void Frame(const SendFn& a_send);

	// From the session: its word (kRemoteQuests), an answer to our reports (kQuestAnswer), the host's world new
	// (kQuestReset, from the server), the host's run of a quest (kRemoteQuestRun).
	void Heard(const Protocol::QuestBatch& a_batch);
	void Answered(const Protocol::QuestBatch& a_batch);
	void HostReset(std::uint32_t a_hostId);
	// The host's game: its own reset back from the server (kQuestReset with our id), after every word the server passed
	// on before it; other players' words are made again from here.
	void ResetEchoed();
	void HeardRun(const Protocol::QuestRun& a_run);
	// What the quests of mods look like in the session (kQuestPlan): one that is another here, another version of the mod, is
	// this game's own until the session ends, and our player is told (docs/DESIGN.md, "The same quest in every game").
	void HeardPlan(const Protocol::QuestPlan& a_plan);
	// The host's co-op rules files (kQuestRules): how some quests of mods are judged for everyone (docs/COOP-RULES.md).
	void HeardRules(const Protocol::QuestRuleSet& a_rules);

	// The stories with two sides (docs/DESIGN.md, "One side for the group"): the host's, the group's side in each and how our
	// player stands, and a player who is about to choose.
	void HeardSideRows(const Protocol::SideRows& a_rows);
	void HeardSides(const Protocol::Sides& a_sides);
	void HeardSideAsk(const Protocol::SideAsk& a_ask);
	// Whose a leader of such a story is: an NPC that an alias of one of its quests holds here, or that the record of one of them
	// names. kSession for every other NPC. a_essential: whether it is essential here now, which is remembered (Hold::guarded). From the
	// tick only, and with no lock of ours held: it takes the lock of the NPC's aliases, under which the engine asks the conditions
	// of its packages and tells its aliases' scripts (+1879D0, SE +13B1B0; +187920, SE +13B100).
	[[nodiscard]] StoryLives::Hold StoryHolds(RE::Actor* a_actor, bool a_essential);
	// Whether the session has stories with two sides whose people are known here: else nobody needs to ask of every NPC.
	[[nodiscard]] bool AnyStoryPeople();

	// The host's game: a friend's started a quest, or stopped one it asked for (kFriendRun). A friend's: what became of its
	// ask (docs/DESIGN.md, "Quests", "Runs and aliases").
	void HeardFriendRun(const Protocol::QuestRun& a_run);
	void HeardFriendRunAnswer(const Protocol::FriendRunAnswer& a_answer);

	// A friend joined or left the session (kPlayerJoined, kPlayerLeft): a stage that moves the player is judged by how
	// near its doer was as its word came, and a stage held for a friend who left is given up (QuestRules::Maker).
	void PlayerJoined(std::uint32_t a_playerId);
	void PlayerLeft(std::uint32_t a_playerId);

	// Whether a quest runs in this game with none of a_stages done. Main thread.
	[[nodiscard]] bool RunsWithNone(std::string_view a_editorId, std::span<const std::uint16_t> a_stages);

	// For quest rewards (src/game/QuestRewards.h): what this game is with a quest (shared here, started, the session's
	// stages of it still to make, the last one made), whether the session shares a quest here, and whether this game
	// makes other players' words now (not while the host's game waits for its reset to come back: they are the old
	// world's).
	[[nodiscard]] RewardRules::QuestHere QuestHere(std::uint32_t a_questId);
	[[nodiscard]] bool SharesQuest(std::uint32_t a_questId);
	// For the gifts of quests' objects (src/game/QuestGifts.h): whether a session shares that quest and it is no job that
	// comes again; and what this game is with one of its stages.
	[[nodiscard]] bool SharesOnce(std::uint32_t a_questId);
	[[nodiscard]] GiftRules::StageHere StageHere(std::uint32_t a_questId, std::uint16_t a_stage);
	[[nodiscard]] bool HearsOthers();
	// Whether a stage is one the game sets when the quest starts, by its record.
	[[nodiscard]] bool StartUpStage(const RE::TESQuest* a_quest, std::uint16_t a_stage);
	// Whether a script that sets this stage would set off again a quest that is over here (QuestRules::SetsOffAgain), in a
	// session or not. Reads only the quest's record and what the game holds of it: any thread of the script engine asks.
	[[nodiscard]] bool SetsOffAgain(RE::TESQuest* a_quest, std::uint16_t a_stage);
	// Whether a script says by this stage that our player has left a place they do not come from (QuestRules::LeftNothing).
	// a_function: the script's, as the engine called it; a_from: the location it was told they leave. Any thread.
	[[nodiscard]] bool LeftNothing(const RE::TESQuest* a_quest, std::uint16_t a_stage, std::string_view a_function, std::uint32_t a_from);
	// Whether a quest's fragment may set this stage, or start this scene: not where another player's game answers what it asks (BranchRules).
	// Any thread.
	[[nodiscard]] bool MayBranch(std::string_view a_editorId, std::uint16_t a_stage);
	[[nodiscard]] bool MayBranchScene(std::uint32_t a_scene);
	// Whether a quest, by its editor ID, has done a stage here, or any of some, or has it done or is at a later one. No such quest, or
	// stage 0: no. In a session or not, and any thread asks. By the quest's own stages, as GetStageDone reads them; where their done
	// bit was judged not to say so (QuestRules::JudgeBit), by the current stage and, on the main thread, those this game saw set.
	[[nodiscard]] bool Done(std::string_view a_editorId, std::uint16_t a_stage);
	[[nodiscard]] bool AnyDone(std::string_view a_editorId, std::span<const std::uint16_t> a_stages);
	[[nodiscard]] bool AtOrPast(std::string_view a_editorId, std::uint16_t a_stage);
	// The tick: a word of power a friend was taught in a talk (QuestGifts), taught our player too, and unlocked if theirs was.
	// True: they have it so. Else it is under way, to be asked again.
	bool TeachWord(RE::TESWordOfPower* a_word, bool a_unlock, std::uint32_t a_quest, std::uint16_t a_stage);

	// QuestRules::OnlyItsPlayerBegins, by the quest's record: any thread asks, as above. A mod's quest
	// that its rules file, or what its scripts do, makes each player's own is not told here: that list is the main thread's.
	[[nodiscard]] bool OnlyItsPlayerBegins(const RE::TESQuest* a_quest);

	// Whether a quest, by its editor ID, runs in this game or ever did; none: this game has no such quest.
	[[nodiscard]] std::optional<bool> RanHere(std::string_view a_editorId);
	// Whether a quest, by its editor ID, runs here, which of two stages it has done (as Done) and its current one: for who needs
	// more than one of these at a look. None: this game has no such quest.
	struct TwoStages
	{
		bool running = false;
		bool first = false;
		bool second = false;
		std::uint16_t current = 0;  // the highest set
	};
	[[nodiscard]] std::optional<TwoStages> StagesHere(std::string_view a_editorId, std::uint16_t a_first, std::uint16_t a_second);
	// The names of that quest's aliases that must be filled and hold nothing here, for the log; "none".
	[[nodiscard]] std::string EmptyRoles(std::string_view a_editorId);
	// Sets a stage of that quest in this world, as the console does; the session hears of it as of any of ours. Main thread.
	bool SetStageHere(std::string_view a_editorId, std::uint16_t a_stage);
	// Whether this game is the session's host (its world is the session's).
	[[nodiscard]] bool HostsWorld();
	// The host's game: its world is new (its welcome, a load) and the session does not know it yet: ResetDue until its reset is
	// sent (this frame's or the next's QuestSync::Frame), AwaitsReset until that came back too. What others did, heard until
	// then, they did in the world before. Neither after a new game started together, nor back after a lost connection in the same world: the session's world is that one already.
	[[nodiscard]] bool ResetDue();
	[[nodiscard]] bool AwaitsReset();
	// Whether a friend is near our player, or was a moment ago (as a stage that moves the player is judged).
	[[nodiscard]] bool FriendNear(std::uint32_t a_playerId);

	// A save is about to load: the alias records rewritten for a run's start are put back.
	void BeforeLoad();

	// A save was loaded or a new game started: the host's game says its world again; a friend's asks for the session's
	// word again and makes what its save is behind on. A load that failed (a_worked false)
	// changes nothing: the game refuses a save before it touches the world our player is in.
	void AfterLoad(bool a_worked);

	// The co-save: the radiant jobs this game runs for the session's runs as it saves, so that a load of that save stops
	// each one no run of the session claims (a job left running for a run that is over); and the shared quests stopped to
	// start again with the host's location, so that a load of a save made in between starts them. Read before AfterLoad; a revert
	// (a new game, a save without it) leaves none.
	inline constexpr std::uint32_t COSAVE_RUNS = 0x52514B53;  // "SKQR"
	inline constexpr std::uint32_t COSAVE_RUNS_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// ... and the quests caught up here that our player never began (QuestRules::CaughtUp), taken out by the same revert.
	inline constexpr std::uint32_t COSAVE_CAUGHT_UP = 0x55434B53;  // "SKCU"
	inline constexpr std::uint32_t COSAVE_CAUGHT_UP_VERSION = 1;
	void WriteCaughtUp(SKSE::SerializationInterface* a_intf);
	void ReadCaughtUp(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);

	// A frame outside a session, or not let into one yet: a shared quest stopped for the host's location runs on as our own.
	void Alone();

	// The session ended.
	void Clear();

	// Developer channel: `quests` (counts), `quests pick [n]` (a shared quest not started here, for the rig), `quests
	// runpick <radiant|shared> [n] [plain|loc|event]` (one a console start can begin, by the kind of aliases it has),
	// `quests run <id>` (its run and its aliases' references and locations here), `quests start <id> [here | at <location>]`
	// (started by the engine's own start; with a place, given to the aliases its event fills), `quest <editor id or hex
	// id>` (one quest: its class, stages, objectives, and the session's word on it).
	[[nodiscard]] std::string Command(std::string_view a_args);
	[[nodiscard]] std::string One(std::string_view a_args);
}
