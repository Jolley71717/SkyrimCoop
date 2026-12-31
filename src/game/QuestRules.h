#pragma once

#include "FormIds.h"
#include "Protocol.h"
#include "QuestAudit.h"
#include "QuestBook.h"
#include "HandedRows.h"
#include "StageRows.h"
#include "StageSwitches.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Shared quests (docs/DESIGN.md, "Quests"): which quests a session shares, what a game reports, and how the session's
// word is made in a game that is behind: a stage at a time, in order, forward only. Kept free of the game so every rule
// is tested (tests/QuestTests.cpp); src/game/QuestSync.cpp reads the game and makes what these decide.
//
// A quest is judged by what its record says, never by a name list alone, so a mod's quest is shared as the base game's
// are and the load order does not matter: its type (the journal's tab: the main quest, the guilds, the Daedric quests,
// side quests, the Civil War, Dawnguard and Dragonborn are shared), what it does when it is in the misc tab or has none (most of those are the
// game's machinery, but whole stories are filed so too, the base game's own Heart of Dibella and nearly every Creation's:
// one with an objective, that tells the player something, is a story), and whether the Story Manager starts it for an event
// again and again, or it can run again and its objectives name who and where it picked this time (a radiant job: shared while it runs as the host's run, with the host's targets, QuestRunRules.h; a friend's own job
// stays its own). A short list names the quests that are each player's own anyway (the Helgen opening). Every game judges
// again by its own record before it makes anything.
namespace QuestRules
{
	using Clock = std::chrono::steady_clock;
	using Entry = Protocol::QuestEntry;

	// ---- which quests are shared ----------------------------------------------------------------------------------

	// What the game knows of a quest (QuestSync reads it from TESQuest).
	struct Facts
	{
		std::uint8_t  type = 0;     // QUEST_DATA::Type: 0 none, 1 main, 2 College, 3 Thieves Guild, 4 Dark Brotherhood,
		                            // 5 Companions, 6 misc, 7 Daedric, 8 side, 9 Civil War, 10 Dawnguard, 11 Dragonborn
		std::int32_t  event = -1;   // QuestEvent: the Story Manager event that starts it, -1 none
		std::uint16_t flags = 0;    // QuestFlag
		std::string   editorId;     // its editor ID (quests keep theirs in the game)
		bool          objective = false;  // it has an objective
		bool          told = false;       // ... and tells the player of it: a stage writes in the journal, or the player has a line in it
		bool          named = false;      // half its objectives or more name one of its aliases ("for <Alias=Innkeeper>"): it picks them anew
	};

	inline constexpr std::uint16_t FLAG_STARTS_WITH_GAME = 1 << 0;  // QuestFlag::kStartGameEnabled
	inline constexpr std::uint16_t FLAG_REPEATS_STAGES = 1 << 3;    // QuestFlag::kRepeatStages
	inline constexpr std::uint16_t FLAG_RUN_ONCE = 1 << 8;          // QuestFlag::kRunOnce

	enum class Class : std::uint8_t
	{
		kShared,   // its stages, objectives and end are the session's
		kOwn,      // a quest each player plays for themselves (OWN_QUESTS)
		kRadiant,  // a job, started for an event or by a script again and again: a run of the host's is shared (QuestRunRules.h)
		kMisc,     // the misc tab, and nothing a session can share by what it does (WhyMisc)
		kUntyped,  // no journal tab, and no story by what it does (WhyNotShared): the game's machinery, mostly
		kNoName,   // no editor ID: nothing to name it by when it is made here (QuestSync makes stages by the console)
	};

	[[nodiscard]] constexpr std::string_view ClassName(Class a_class)
	{
		switch (a_class) {
		case Class::kShared:
			return "shared";
		case Class::kOwn:
			return "own";
		case Class::kRadiant:
			return "radiant";
		case Class::kMisc:
			return "misc";
		case Class::kUntyped:
			return "untyped";
		case Class::kNoName:
			return "noname";
		}
		return "?";
	}

	// Quests that are each player's own, by editor ID (any case), each for a reason the record does not show.
	// The audit of every quest (docs/QUEST-AUDIT.md, QUEST_AUDIT) lists the base game's as ownList; a mod's quest is judged
	// by its record like any other, but for one named here (extra).
	struct OwnQuest
	{
		std::string_view editorId;
		std::string_view why;
		bool             extra = false;  // a Creation's, not the base game's: not in the audit
		// It only offers: begun, it does nothing until its own player takes it up, and the story begins it for everyone once. So a
		// friend's stage may begin it here too (OnlyItsPlayerBegins).
		bool             offers = false;
		// ... and the story's quest and stage that begins it, by whatever way: once that is done here it is due (OfferStarter).
		std::string_view with{};
		std::uint16_t    withStage = 0;
	};
	inline constexpr std::array OWN_QUESTS{
		OwnQuest{ "MQ101", "the Helgen opening: each player plays it alone, and joins after it" },
		// MQ101's fragments start and move these three, and its own stages by them (MQ101DragonAttack 190 sets MQ101 180; MQ101
		// 700 and 800 set MQ102A's and MQ102B's): each game has them from its own opening.
		OwnQuest{ "MQ101DragonAttack", "the dragon over Helgen: a part of each player's own opening" },
		OwnQuest{ "MQ102A", "the way to Riverwood with whom the player fled Helgen with: the choice is each player's own" },
		OwnQuest{ "MQ102B", "the way to Riverwood with whom the player fled Helgen with: the choice is each player's own" },
		OwnQuest{ "RelationshipMarriage", "marriage is a character's own" },
		OwnQuest{ "BYOHRelationshipAdoption", "adoption is a character's own" },
		OwnQuest{ "VC01", "the cure for vampirism is a character's own: shared, one player's cure would cure every vampire" },
		OwnQuest{ "DialogueTutorial", "the game's first steps are shown to each new player" },
		OwnQuest{ "C00VilkasTrainingQuest", "Vilkas tries out the one who fights him" },
		OwnQuest{ "JailQuest", "a jail sentence is the prisoner's own" },
		OwnQuest{ "DialogueCidhnaMine", "a term in Cidhna Mine is the prisoner's own" },
		OwnQuest{ "FreeformCidhnaMineA", "a term in Cidhna Mine is the prisoner's own" },
		OwnQuest{ "DialogueFollower", "who follows a player is that player's own" },
		// The stewards' offers. MQ102's start-up stage 5 sets MQ00 5, which starts it, and nothing else does: not begun once a
		// story made here is past that, no steward ever sells our player a house. Buying one is its stage 10, set by their own talk.
		OwnQuest{ "HousePurchase", "a house is bought and furnished by its owner", false, true, "MQ102", 5 },
		OwnQuest{ "BYOHHouseBuilding", "a homestead is built by its owner" },
		OwnQuest{ "BYOHHouseFalkreath", "a homestead is built by its owner" },
		OwnQuest{ "BYOHHouseHjaalmarch", "a homestead is built by its owner" },
		OwnQuest{ "BYOHHousePale", "a homestead is built by its owner" },
		OwnQuest{ "BYOHHouseBanditAttack2", "an attack on a homestead is its owner's" },
		OwnQuest{ "BYOHRelationshipAdoptable", "adoption is a character's own" },
		OwnQuest{ "RelationshipMarriageFIN", "marriage is a character's own" },
		OwnQuest{ "DLC1Surgery", "a new face is a character's own" },
		OwnQuest{ "DLC1VampireTutorial", "a lesson for the one who became a vampire lord" },
		OwnQuest{ "TutorialAlchemy", "a lesson for the one who asked for it" },
		OwnQuest{ "TutorialBlacksmithing", "a lesson for the one who asked for it" },
		OwnQuest{ "TutorialEnchanting", "a lesson for the one who asked for it" },
		OwnQuest{ "WIAddItem07", "a chance encounter is of the one who meets it" },
		OwnQuest{ "WIAssault02", "a chance encounter is of the one who meets it" },
		OwnQuest{ "WICastMagic03", "a chance encounter is of the one who meets it" },
		OwnQuest{ "WIChangeLocation03", "a chance encounter is of the one who meets it" },
		OwnQuest{ "WIChangeLocation04", "a chance encounter is of the one who meets it" },
		OwnQuest{ "WIGamesHideAndSeek", "a chance encounter is of the one who meets it" },
		OwnQuest{ "WIGamesTag", "a chance encounter is of the one who meets it" },
		OwnQuest{ "WIKill04", "a chance encounter is of the one who meets it" },
		OwnQuest{ "DLC2WE06", "a chance encounter is of the one who meets it" },
		OwnQuest{ "DLC2WE09", "a chance encounter is of the one who meets it" },
		// "A Dying Wish". Its stage 7 waits 3 s, takes the controls, waits 6 s and sets 40, which jails the player and is the only
		// one to give the controls back. Stages made here one after another (the host's world said to a friend behind in it) set 40
		// before 7 has taken them; set again, a stage that is done does nothing (+3E19B0): the friend could not move any more.
		OwnQuest{ "ccKRTSSE001_zQuest", "its scripts take the controls after a wait, and a stage made meanwhile would leave them taken", true },
	};

	[[nodiscard]] inline bool SameName(std::string_view a_a, std::string_view a_b)
	{
		return a_a.size() == a_b.size() &&
		       std::equal(a_a.begin(), a_a.end(), a_b.begin(), [](char a_x, char a_y) { return std::tolower(static_cast<unsigned char>(a_x)) == std::tolower(static_cast<unsigned char>(a_y)); });
	}

	[[nodiscard]] inline const OwnQuest* OwnQuestOf(std::string_view a_editorId)
	{
		const auto it = std::ranges::find_if(OWN_QUESTS, [&](const OwnQuest& a_own) { return SameName(a_own.editorId, a_editorId); });
		return it == OWN_QUESTS.end() ? nullptr : &*it;
	}

	// A quest's flags as its record has them, from those of the quest in the game. There bit 0 says that it runs now: at
	// start-up the game moves the record's "starts with the game" to bit 4 (QuestFlag::kStartsEnabled).
	inline constexpr std::uint16_t FLAG_LIVE_STARTS_WITH_GAME = 1 << 4;
	[[nodiscard]] constexpr std::uint16_t RecordFlags(std::uint16_t a_live)
	{
		const auto rest = static_cast<std::uint16_t>(a_live & ~(FLAG_STARTS_WITH_GAME | FLAG_LIVE_STARTS_WITH_GAME));
		return static_cast<std::uint16_t>(rest | ((a_live & FLAG_LIVE_STARTS_WITH_GAME) != 0 ? FLAG_STARTS_WITH_GAME : 0));
	}

	// Whether an objective's text names an alias of its quest (the engine puts the name in when it is shown).
	[[nodiscard]] inline bool NamesAlias(const char* a_text)
	{
		constexpr std::string_view TAG = "<alias";
		const std::string_view     text = a_text ? a_text : "";
		return !std::ranges::search(text, TAG, [](char a_a, char a_b) { return (a_a >= 'A' && a_a <= 'Z' ? a_a + ('a' - 'A') : a_a) == a_b; }).empty();
	}

	// The host's game has its world to say (a_due): its reset goes first, except where it adds its world to what the
	// session has (a_adds: AddsWorld), and sends none.
	[[nodiscard]] constexpr bool ResetDue(bool a_host, bool a_due, bool a_adds) { return a_host && a_due && !a_adds; }
	// Until that reset is back (a_out: those on their way) what the others are heard to have done was in the world before.
	[[nodiscard]] constexpr bool AwaitsReset(bool a_host, bool a_due, bool a_adds, std::uint32_t a_out) { return ResetDue(a_host, a_due, a_adds) || (a_host && a_out != 0); }
	// Whether the host's game adds its world to what the session has: after a new game started together (a_together), and when it
	// comes back into the session whose connection it lost (a_back) and that has this world (a_has: SessionWorld). The session went
	// on in that same world, so its friends' stages of the meantime stand, and their games drop nothing.
	[[nodiscard]] constexpr bool AddsWorld(bool a_host, bool a_together, bool a_back, bool a_has) { return a_host && (a_together || (a_back && a_has)); }

	// The host's game: whether the session has its world as it is now. Only the server's own answer says so: a reset sent may
	// have gone into a line that was dead already, however long ago.
	class SessionWorld
	{
	public:
		// A load or a new game, in a session or not: the session does not have this world till it is said and answered.
		void Loaded()
		{
			has = false;
			due = true;
		}
		// Let into a session (a_adds: AddsWorld).
		void Welcomed(bool a_adds)
		{
			out = 0;
			has = has && a_adds;
		}
		void ResetSent()
		{
			due = false;
			++out;
		}
		// The server came back with a reset: the last one out, and no load since it went.
		void ResetBack()
		{
			if (out != 0 && --out == 0) {
				has = !due;
			}
		}
		// Added to the session's, which is of this world.
		void Added()
		{
			has = true;
			due = false;
		}
		[[nodiscard]] bool Has() const { return has; }

	private:
		bool          has = false;
		bool          due = false;  // loaded, and no reset sent since
		std::uint32_t out = 0;      // resets the server has not come back with
	};
	// Whether a friend's reward or quest start heard now is of a world that is gone: heard while the host's reset is not back
	// (a_awaits), and the host's world did change (a_changed: a load, a new game).
	[[nodiscard]] constexpr bool OfAWorldGone(bool a_awaits, bool a_changed) { return a_awaits && a_changed; }

	// Whether a quest runs once: marked so, or started with the game and not one that sets its stages again.
	[[nodiscard]] constexpr bool RunsOnce(std::uint16_t a_flags)
	{
		return (a_flags & FLAG_RUN_ONCE) != 0 || ((a_flags & FLAG_STARTS_WITH_GAME) != 0 && (a_flags & FLAG_REPEATS_STAGES) == 0);
	}

	// Whether it can be started again: neither run once nor started with the game, which runs on or never.
	[[nodiscard]] constexpr bool RunsAgain(std::uint16_t a_flags) { return (a_flags & (FLAG_RUN_ONCE | FLAG_STARTS_WITH_GAME)) == 0; }

	// Why a quest with no tab in the journal is not shared; empty: it is one (the sister project's rule, by which it shares
	// the stories other mods file so: an objective, something told to the player, and either run once or able to run
	// again). Trackers, settings, dialogue and encounters have none, or tell nothing.
	[[nodiscard]] constexpr std::string_view WhyUntyped(const Facts& a_facts)
	{
		if (!a_facts.objective) {
			return "it has no journal tab and no objective";
		}
		if (!a_facts.told) {
			return "it has an objective, but no journal entry and no line for the player";
		}
		if (!RunsOnce(a_facts.flags) && !RunsAgain(a_facts.flags)) {
			return "it runs from the start of the game and sets its stages again, as one that keeps track of something does";
		}
		return {};
	}

	// Why a quest of the misc tab is not shared; empty: it is. Its objective is all most of them ever say, so that is enough
	// here; what is left out is what keeps track of something for one player, and the chance encounters: started by an event
	// again and again, with nothing told of them.
	[[nodiscard]] constexpr std::string_view WhyMisc(const Facts& a_facts)
	{
		if (!a_facts.objective) {
			return "it is in the misc tab with no objective";
		}
		if (!RunsOnce(a_facts.flags) && !RunsAgain(a_facts.flags)) {
			return "it runs from the start of the game and sets its stages again, as one that keeps track of something does";
		}
		if (a_facts.event >= 0 && (a_facts.flags & FLAG_RUN_ONCE) == 0 && !a_facts.told) {
			return "an event starts it again and again and it tells the player nothing, as a chance encounter does";
		}
		return {};
	}

	[[nodiscard]] inline Class Classify(const Facts& a_facts)
	{
		if (a_facts.type > 11) {
			return Class::kUntyped;
		}
		if (a_facts.type == 6 && !WhyMisc(a_facts).empty()) {
			return OwnQuestOf(a_facts.editorId) ? Class::kOwn : Class::kMisc;
		}
		if (a_facts.type == 0 && !WhyUntyped(a_facts).empty()) {
			return OwnQuestOf(a_facts.editorId) ? Class::kOwn : Class::kUntyped;
		}
		if (a_facts.editorId.empty()) {
			return Class::kNoName;
		}
		if (OwnQuestOf(a_facts.editorId)) {
			return Class::kOwn;
		}
		// Started by the Story Manager for an event and not once only: a job each game's Story Manager picks for itself
		// (its targets come from the event), so the same quest is a different job in each game. One a script starts tells the
		// same by its objectives (the Fishing Creation's "for <Alias=Innkeeper> in <Alias=Town>"). Being able to run again
		// says nothing by itself: Forbidden Legend and that Creation's own story are not marked to run once either.
		if (a_facts.event >= 0 && (a_facts.flags & FLAG_RUN_ONCE) == 0) {
			return Class::kRadiant;
		}
		if ((a_facts.type == 0 || a_facts.type == 6) && a_facts.named && RunsAgain(a_facts.flags)) {
			return Class::kRadiant;
		}
		return Class::kShared;
	}

	// Why this game does not share a quest, for its log (docs/QUEST-AUDIT.md has the base game's); empty: it does.
	[[nodiscard]] inline std::string_view WhyNotShared(const Facts& a_facts)
	{
		switch (Classify(a_facts)) {
		case Class::kOwn:
			return OwnQuestOf(a_facts.editorId)->why;
		case Class::kMisc:
			return WhyMisc(a_facts);
		case Class::kUntyped:
			return a_facts.type == 0 ? WhyUntyped(a_facts) : "its journal tab is none the game has";
		case Class::kNoName:
			return "it has no editor ID to make its stages by";
		default:
			return {};
		}
	}

	// ---- stages that are not made as they are ---------------------------------------------------------------------

	// The stages known to move the player (StageVerdict::kMoves) or to be each game's own (kOwn), StageRule.h's rows in
	// StageRows.h: written by tools/questscan.ps1 -Write from a scan of the game's own quest fragments (every stage of a
	// typed quest whose fragment moves the player, fades the screen out or takes their controls away, itself or through
	// the scripts it calls and the stages it sets, as the sister project's quest scan finds its stages that move the
	// player), sorted (RuleLess). Every stage the session's word made here that moved our player is still said in the
	// log (MoveGuard): one the scan did not see (a scene's or a magic effect's move) is a row to add by hand there.
	[[nodiscard]] inline const StageRule* StageRowOf(std::span<const StageRule> a_rules, std::string_view a_editorId, std::uint16_t a_stage)
	{
		const StageRule key{ a_editorId, a_stage };
		const auto      it = std::lower_bound(a_rules.begin(), a_rules.end(), key, RuleLess);
		if (it != a_rules.end() && it->stage == a_stage && CompareName(it->editorId, a_editorId) == 0) {
			return &*it;
		}
		return nullptr;
	}

	[[nodiscard]] inline std::optional<StageVerdict> StageRuleOf(std::span<const StageRule> a_rules, std::string_view a_editorId, std::uint16_t a_stage)
	{
		if (const auto row = StageRowOf(a_rules, a_editorId, a_stage)) {
			return row->verdict;
		}
		return std::nullopt;
	}

	// The row of a quest's start-up stage, if it has one (StageRule::startUp). Any stage made of a quest not started here
	// starts it (setstage), and the engine then runs its start-up stage unjudged: so a stage made while the quest is not
	// started is judged by this row too (StageRowHere).
	[[nodiscard]] inline const StageRule* StartUpRowOf(std::span<const StageRule> a_rules, std::string_view a_editorId)
	{
		const StageRule key{ a_editorId, 0 };
		for (auto it = std::lower_bound(a_rules.begin(), a_rules.end(), key, RuleLess); it != a_rules.end() && CompareName(it->editorId, a_editorId) == 0; ++it) {
			if (it->startUp) {
				return &*it;
			}
		}
		return nullptr;
	}

	// Whether a row's effect cannot happen in this game now (StageRule::clear). a_stageOf: a quest's current stage here, by
	// its editor ID. a_cell: the cell our player is in, 0 when not known (then not clear of any).
	[[nodiscard]] inline bool ClearHere(const StageRule& a_row, const std::function<std::uint16_t(std::string_view)>& a_stageOf, std::uint32_t a_cell)
	{
		if (!a_row.clear.quest.empty()) {
			return a_stageOf && a_stageOf(a_row.clear.quest) >= a_row.clear.stage;
		}
		return a_row.clear.cell != 0 && a_cell != 0 && a_cell != a_row.clear.cell;
	}

	// The row a stage is judged by here: its own, or, while its quest is not started here, its quest's start-up stage's.
	// a_clear: whether a row's effect cannot happen here now (ClearHere), so it is no row now; none given, every row counts.
	[[nodiscard]] inline const StageRule* StageRowHere(std::span<const StageRule> a_rules, std::string_view a_editorId, std::uint16_t a_stage, bool a_started,
		const std::function<bool(const StageRule&)>& a_clear = {})
	{
		const auto counts = [&](const StageRule* a_row) { return a_row && !(a_clear && a_clear(*a_row)); };
		if (const auto row = StageRowOf(a_rules, a_editorId, a_stage); counts(row)) {
			return row;
		}
		const auto startUp = a_started ? nullptr : StartUpRowOf(a_rules, a_editorId);
		return counts(startUp) ? startUp : nullptr;
	}

	// ---- the audit: every quest of the base game, shared or not, with the reason ------------------------------------

	// How many of a quest's stages STAGE_RULES has.
	[[nodiscard]] inline std::uint16_t NearStagesOf(std::span<const StageRule> a_rules, std::string_view a_editorId)
	{
		const StageRule key{ a_editorId, 0 };
		std::uint16_t   n = 0;
		for (auto it = std::lower_bound(a_rules.begin(), a_rules.end(), key, RuleLess); it != a_rules.end() && CompareName(it->editorId, a_editorId) == 0; ++it) {
			++n;
		}
		return n;
	}

	// What a quest's class and its stage rows make it: the audit's verdict and reason (AuditRule.h).
	struct Audited
	{
		AuditVerdict verdict = AuditVerdict::kNotShared;
		AuditWhy     why = AuditWhy::kUntyped;
		bool         operator==(const Audited&) const = default;
	};

	[[nodiscard]] constexpr Audited AuditOfClass(Class a_class, std::uint16_t a_nearStages)
	{
		switch (a_class) {
		case Class::kShared:
			return a_nearStages != 0 ? Audited{ AuditVerdict::kLimited, AuditWhy::kNearStages } : Audited{ AuditVerdict::kShared, AuditWhy::kWhole };
		case Class::kRadiant:
			return { AuditVerdict::kLimited, AuditWhy::kHostRun };
		case Class::kOwn:
			return { AuditVerdict::kNotShared, AuditWhy::kOwnList };
		case Class::kMisc:
			return { AuditVerdict::kNotShared, AuditWhy::kMisc };
		case Class::kUntyped:
			return { AuditVerdict::kNotShared, AuditWhy::kUntyped };
		case Class::kNoName:
			return { AuditVerdict::kNotShared, AuditWhy::kNoName };
		}
		return {};
	}

	// The class an audit row's reason stands for.
	[[nodiscard]] constexpr Class ClassOfAudit(const AuditRow& a_row)
	{
		switch (a_row.why) {
		case AuditWhy::kWhole:
		case AuditWhy::kNearStages:
			return Class::kShared;
		case AuditWhy::kHostRun:
			return Class::kRadiant;
		case AuditWhy::kOwnList:
			return Class::kOwn;
		case AuditWhy::kMisc:
			return Class::kMisc;
		case AuditWhy::kUntyped:
			return Class::kUntyped;
		case AuditWhy::kNoName:
			return Class::kNoName;
		}
		return Class::kUntyped;
	}

	// The facts an audit row keeps, as QuestSync reads them from the game (which event it is does not matter).
	[[nodiscard]] inline Facts FactsOf(const AuditRow& a_row)
	{
		return { a_row.type, a_row.event ? 0 : -1, a_row.flags, std::string{ a_row.editorId }, a_row.told != AuditTold::kNoObjective, a_row.told == AuditTold::kTold, a_row.named };
	}

	// A base game quest's row (QUEST_AUDIT, sorted by form ID), by its form ID as the game loads it; none for any other.
	[[nodiscard]] inline const AuditRow* AuditOf(std::span<const AuditRow> a_audit, std::uint32_t a_formId)
	{
		const auto it = std::lower_bound(a_audit.begin(), a_audit.end(), a_formId, [](const AuditRow& a_row, std::uint32_t a_id) { return a_row.formId < a_id; });
		return it != a_audit.end() && it->formId == a_formId ? &*it : nullptr;
	}

	[[nodiscard]] inline const AuditRow* AuditOf(std::uint32_t a_formId) { return AuditOf(QUEST_AUDIT, a_formId); }

	// The masters the audit covers: their quests' form IDs have these indices on top (Skyrim.esm 00 ... Dragonborn.esm 04,
	// which the game always loads first, in that order).
	inline constexpr std::uint32_t AUDIT_MASTERS = 5;
	[[nodiscard]] constexpr bool OfAuditedMaster(std::uint32_t a_formId) { return (a_formId >> 24) < AUDIT_MASTERS; }

	// This game's own judgement of a base game quest against the audit's: the same, or apart (a mod changed its record, or
	// the audit is out of date), or not in the audit at all. The game's own record always wins; this is for the log.
	enum class AuditCheck : std::uint8_t
	{
		kSame,
		kApart,
		kMissing,
		kNotAudited,  // not a quest of the masters (a mod's, the Creation Club's): judged by its record alone
	};

	[[nodiscard]] inline AuditCheck CheckAudit(std::span<const AuditRow> a_audit, std::uint32_t a_formId, Class a_class, std::uint16_t a_nearStages)
	{
		if (!OfAuditedMaster(a_formId)) {
			return AuditCheck::kNotAudited;
		}
		const auto row = AuditOf(a_audit, a_formId);
		if (!row) {
			return AuditCheck::kMissing;
		}
		return AuditOfClass(a_class, a_nearStages) == Audited{ row->verdict, row->why } ? AuditCheck::kSame : AuditCheck::kApart;
	}

	// ---- reading the game's stages: can the done bit be trusted? ---------------------------------------------------

	// The game keeps, for each of a quest's stages, whether it is done: bit 0 of the stage's flags as the engine holds
	// them (the record's own flags use bits 1-3). That is read from the engine, not documented, so each game checks it
	// against what it must be before it says its world from it (the host's snapshot) or skips a stage as done: a quest
	// never started has no stage done, and a running quest's current stage (the last one set) is done.
	struct BitSample
	{
		bool          neverRun = false;   // not running, never run, not completed
		bool          running = false;    // enabled
		std::uint16_t current = 0;        // its current stage
		bool          currentDone = false;  // ... read done by the bit
		std::size_t   doneCount = 0;      // its stages read done
	};

	struct BitVerdict
	{
		bool        trusted = false;
		std::size_t neverRunWithDone = 0;  // quests never run with a stage read done (must be 0)
		std::size_t currentChecked = 0;    // running quests past stage 0
		std::size_t currentDone = 0;       // ... whose current stage reads done
	};

	// Trusted when no quest never run reads a stage done, and at least 9 in 10 of the running quests past stage 0 read
	// their current stage done (a stage set by a script waits a frame or so before it is done; a game that runs no such
	// quest yet, a new game, says nothing against it).
	[[nodiscard]] inline BitVerdict JudgeBit(std::span<const BitSample> a_samples)
	{
		BitVerdict out;
		for (const auto& s : a_samples) {
			if (s.neverRun && s.doneCount != 0) {
				++out.neverRunWithDone;
			}
			if (s.running && s.current != 0) {
				++out.currentChecked;
				out.currentDone += s.currentDone ? 1 : 0;
			}
		}
		out.trusted = out.neverRunWithDone == 0 && out.currentDone * 10 >= out.currentChecked * 9;
		return out;
	}


	// ---- what a game reports ---------------------------------------------------------------------------------------

	// What this game knows of the session's quests: the session's word as heard (a QuestBook, unlimited); the reports of
	// ours still out (sent, not answered), so a change is reported once, not again with every poll; what this game held
	// when the session's word was last new to it (its base: a welcome, the host's reset, a load), which is this game's
	// own past and never reported; and what the session would not take of ours (refused, or its book full), which stays
	// this game's own.
	class View
	{
	public:
		// Our game reads a_read (a stage done, an objective's state, an end): whether to report it. It is reported when
		// it is ahead of the session's word, of this game's base and of what the session would not take, and no report
		// of the same is out; it then counts as out until answered.
		bool Offer(const Entry& a_read)
		{
			if (a_read.kind == Entry::kObjective && a_read.value == 0) {
				return false;  // dormant says nothing
			}
			for (const auto* book : { &session, &base, &own }) {
				if (const auto known = book->Find(a_read); known && !QuestBook::Ahead(a_read, *known)) {
					return false;
				}
			}
			if (IsOut(a_read)) {
				return false;
			}
			out.push_back(a_read);
			return true;
		}

		// The session's word (kRemoteQuests): true when it is new to this game's view. a_ours: it is our own report,
		// which it answers.
		bool Heard(const Entry& a_entry, bool a_ours)
		{
			if (a_ours) {
				TakeOut(a_entry);
			}
			Entry merged;
			return session.Report(a_entry, merged) == QuestBook::Take::kNews;
		}

		// The server's answer to the oldest report of ours out on that thing (kQuestAnswer; its value says why it was
		// not news): the session has it (learnt as the session's), it is refused or the book is full (kept as this game's
		// own: not offered again unless it moves on), or busy (the caller sends it again). The report it answers, if one
		// was out.
		std::optional<Entry> Answered(const Entry& a_answer)
		{
			auto mine = TakeOut(a_answer);
			if (!mine) {
				return std::nullopt;
			}
			Entry merged;
			switch (a_answer.value) {
			case Entry::kSame:
				session.Report(*mine, merged);
				break;
			case Entry::kRefused:
			case Entry::kFull:
				own.Report(*mine, merged);
				break;
			default:
				break;
			}
			return mine;
		}

		// A report sent again that was never offered (one of the host's snapshot answered busy): out until answered.
		void MarkOut(const Entry& a_entry)
		{
			if (!IsOut(a_entry)) {
				out.push_back(a_entry);
			}
		}

		// What this game holds now, taken as its base (a welcome, the host's reset, a load): none of it is reported, only
		// what moves on from it. The session's word on it is still made here where this game is behind.
		void Rebase(std::span<const Entry> a_held)
		{
			base.Clear();
			Entry merged;
			for (const auto& e : a_held) {
				base.Report(e, merged);
			}
		}

		// ... of a few quests alone, the others' base as it was (they became the session's while it was on).
		void AddBase(std::span<const Entry> a_held)
		{
			Entry merged;
			for (const auto& e : a_held) {
				base.Report(e, merged);
			}
		}

		[[nodiscard]] const Entry* Known(const Entry& a_what) const { return session.Find(a_what); }
		[[nodiscard]] bool         Reached(std::uint32_t a_questId, std::uint16_t a_stage) const { return session.Reached(a_questId, a_stage); }
		[[nodiscard]] std::size_t  Quests() const { return session.Quests(); }
		[[nodiscard]] std::size_t  Entries() const { return session.Entries(); }
		[[nodiscard]] std::size_t  Outstanding() const { return out.size(); }
		[[nodiscard]] std::size_t  Based() const { return base.Entries(); }
		[[nodiscard]] std::size_t  Kept() const { return own.Entries(); }
		[[nodiscard]] std::vector<Entry> All() const { return session.All(); }

		// The session's word forgotten (a welcome, a load, the host's world new), and with it what it would not take;
		// reports out stay out until answered.
		void Clear()
		{
			session.Clear();
			own.Clear();
		}
		void ClearAll()
		{
			Clear();
			base.Clear();
			out.clear();
		}

		// Every report of ours out forgotten, unanswered (a friend's game at the host's reset): the server drops what it
		// hears of the world before the reset without an answer, and the answers to the reports it handled before arrived
		// ahead of the reset; an entry left out would take the answer to a later report on the same thing. How many.
		std::size_t DropOut() { return std::exchange(out, {}).size(); }

		// Everything of one quest forgotten (a radiant job begun again or stopped: its earlier run's word is not this
		// run's): the session's word on it, this game's base and own, and its reports out (their answers, when they come,
		// answer nothing).
		void Forget(std::uint32_t a_questId)
		{
			session.Forget(a_questId);
			base.Forget(a_questId);
			own.Forget(a_questId);
			std::erase_if(out, [&](const Entry& a_out) { return a_out.questId == a_questId; });
		}

	private:
		[[nodiscard]] bool IsOut(const Entry& a_entry) const
		{
			return std::ranges::any_of(out, [&](const Entry& a_out) { return a_out.SameThing(a_entry) && !QuestBook::Ahead(a_entry, a_out); });
		}

		// The oldest report of ours out on that thing, taken out (answers come in the order the reports went).
		std::optional<Entry> TakeOut(const Entry& a_entry)
		{
			const auto it = std::ranges::find_if(out, [&](const Entry& a_out) { return a_out.SameThing(a_entry); });
			if (it == out.end()) {
				return std::nullopt;
			}
			auto mine = *it;
			out.erase(it);
			return mine;
		}

		QuestBook          session{ SIZE_MAX, SIZE_MAX };
		QuestBook          base{ SIZE_MAX, SIZE_MAX };
		QuestBook          own{ SIZE_MAX, SIZE_MAX };
		std::vector<Entry> out;
	};

	// A quest further on in this game than in the session when the session's word was last new to it (a friend that
	// joins with a save ahead of the host's, or whose host loaded an older save): its stages and objectives here are
	// this game's own until the session reaches the stage this game was at, so a friend's world apart from the host's
	// never runs on in the host's. Judged a while after the base is taken (APART_WAIT: the session's word comes right
	// behind the welcome or the reset); the host's game is never apart, its world is the session's.
	inline constexpr auto APART_WAIT = std::chrono::seconds{ 5 };

	class Apart
	{
	public:
		// The base taken at a_now: each quest started here and the stage it is at.
		void Rebase(std::span<const std::pair<std::uint32_t, std::uint16_t>> a_at, Clock::time_point a_now)
		{
			at.clear();
			for (const auto& [quest, stage] : a_at) {
				if (stage != 0) {
					at[quest] = Quest{ stage, false };
				}
			}
			since = a_now;
		}

		// ... of a few quests alone, which became the session's while it was on.
		void Add(std::span<const std::pair<std::uint32_t, std::uint16_t>> a_at, Clock::time_point a_now)
		{
			for (const auto& [quest, stage] : a_at) {
				if (stage != 0) {
					at[quest] = Quest{ stage, false };
				}
			}
			since = a_now;
		}

		enum class Say : std::uint8_t
		{
			kReport,  // the quest is with the session: report what moves on here
			kWait,    // the session's word on it may still be coming: hold the report
			kOwn,     // this game is further on than the session: what moves on here is its own
		};

		// What moves on here in a_questId: whether to report it.
		Say Judge(std::uint32_t a_questId, const View& a_view, Clock::time_point a_now)
		{
			const auto it = at.find(a_questId);
			if (it == at.end()) {
				return Say::kReport;
			}
			if (a_view.Reached(a_questId, it->second.stage)) {
				at.erase(it);  // the session came this far: with it from now on
				return Say::kReport;
			}
			if (a_now - since < APART_WAIT) {
				return Say::kWait;
			}
			if (!it->second.said) {
				it->second.said = true;
				++quests;
				lastQuest = a_questId;
			}
			return Say::kOwn;
		}

		// The stage this game was at in a quest still apart (0 when it is not).
		[[nodiscard]] std::uint16_t StageOf(std::uint32_t a_questId) const
		{
			const auto it = at.find(a_questId);
			return it == at.end() ? 0 : it->second.stage;
		}

		[[nodiscard]] std::uint64_t Quests() const { return quests; }  // quests found apart (each once a base)
		[[nodiscard]] std::uint32_t LastQuest() const { return lastQuest; }
		void Clear() { at.clear(); }
		// A radiant job begun again or stopped: where this game was in its earlier run says nothing of this one.
		void Forget(std::uint32_t a_questId) { at.erase(a_questId); }

	private:
		struct Quest
		{
			std::uint16_t stage = 0;
			bool          said = false;
		};
		std::unordered_map<std::uint32_t, Quest> at;
		Clock::time_point                        since{};
		std::uint64_t                            quests = 0;
		std::uint32_t                            lastQuest = 0;
	};


	// Reports the server answered busy, to send again after AGAIN_AFTER.
	inline constexpr auto AGAIN_AFTER = std::chrono::seconds{ 2 };

	// ---- making the session's word here ---------------------------------------------------------------------------

	// How long a stage made here may take to read done before the next stage of its quest goes anyway (counted stuck).
	inline constexpr auto STAGE_WAIT = std::chrono::seconds{ 5 };
	// Between two things made here (each is a console command, and a stage runs its fragment): a burst of catching up
	// runs a few a second, not a frame's worth.
	inline constexpr auto MAKE_EVERY = std::chrono::milliseconds{ 250 };
	// After a quest's last stage was made here, how long its objectives and its end are left to its own fragments before
	// the session's word on them is made directly.
	inline constexpr auto SETTLE = std::chrono::seconds{ 5 };
	// The session's past (a join, a load, the host's world) comes in batches, a quest's end after its stages, and a
	// quest's entries may span two of them. A quest not started here is not started from it until no word of the past
	// has come for PAST_SETTLE: its end is known by then, and one the session ended is put aside (kParked), not begun.
	inline constexpr auto PAST_SETTLE = std::chrono::seconds{ 3 };
	// The most entries waiting to be made: past it a new one is dropped (counted).
	inline constexpr std::size_t MAX_WANTS = 8192;
	// A friend this near (in one space) is "near" for a stage that moves the player.
	inline constexpr float NEAR_FRIEND = 4096.0f;
	// Nearness for such a stage is decided when its word is heard, not when it is made: the stage has moved its doer by
	// then (its fragment runs in the frame it is set), so their stand-in may already be at the destination. A friend
	// read near within NEAR_LATELY before the word came was near at the step.
	inline constexpr auto NEAR_LATELY = std::chrono::seconds{ 5 };
	// A stage held for a far friend (kFar) is given up (made the past: not made, later stages go on) after FAR_WAIT, or
	// at once when that friend leaves the session: a held stage holds its quest's later stages, and no friend is left
	// stuck behind one.
	inline constexpr auto FAR_WAIT = std::chrono::seconds{ 60 };

	// The time between two frames that was no play: the game paused by a menu, or no frame at all (a load, a window put aside).
	// The waits that count what players do (NEAR_LATELY, FAR_WAIT, StageEnding::quiet, QuestRunRules::START_FAR_WAIT) leave it
	// out: their beginnings move on by it (NotPlayed), never past now.
	class PlayTime
	{
	public:
		// A frame that comes later than this after the last one: the rest was no play.
		static constexpr auto LONGEST_FRAME = std::chrono::seconds{ 2 };

		Clock::duration Frame(Clock::time_point a_now, bool a_paused)
		{
			const auto step = last ? a_now - *last : Clock::duration{ 0 };
			last = a_now;
			return a_paused ? step : std::max<Clock::duration>(step - LONGEST_FRAME, Clock::duration{ 0 });
		}

	private:
		std::optional<Clock::time_point> last;
	};

	// The friends in the session, each with when they were last read near ours, by time of play. A word is handled before the
	// frame's own work, and in a load too, so Count comes first wherever a word is judged; and near lately is measured to the
	// moment counted last, not to now, so what was not counted yet never makes a near friend a far one.
	class NearFriends
	{
	public:
		// The time since the last call that was no play (PlayTime; a_away: a load, a pause), for the other waits to move on by.
		Clock::duration Count(Clock::time_point a_now, bool a_away)
		{
			const auto idle = play.Frame(a_now, a_away);
			counted = a_now;
			for (auto& [id, seen] : friends) {
				if (seen) {
					*seen = (std::min)(*seen + idle, a_now);
				}
			}
			return idle;
		}

		void Join(std::uint32_t a_playerId) { friends.try_emplace(a_playerId); }
		void Leave(std::uint32_t a_playerId) { friends.erase(a_playerId); }
		void Clear() { *this = {}; }
		[[nodiscard]] bool Any() const { return !friends.empty(); }

		// Each frame in the world: who is near ours now.
		template <class Near>
		void See(Near&& a_near)
		{
			for (auto& [id, seen] : friends) {
				if (a_near(id)) {
					seen = counted;
				}
			}
		}

		// Whether a friend was read near within NEAR_LATELY of play.
		[[nodiscard]] bool Lately(std::uint32_t a_playerId) const
		{
			const auto it = friends.find(a_playerId);
			return it != friends.end() && it->second && counted - *it->second <= NEAR_LATELY;
		}

	private:
		PlayTime                                                            play;
		Clock::time_point                                                   counted{};
		std::unordered_map<std::uint32_t, std::optional<Clock::time_point>> friends;
	};

	// A stage that moves the player and is also the only one that ends what an earlier stage of its quest began: controls
	// taken, a dream or a vision, an effect on the screen. Given up here for a far friend, or as the session's past, it
	// left a player who had the beginning in it for good. For a player whose own quest has the beginning done and not the
	// end (its stages say so, a loaded save's too) it is made after all, once the quest has not moved on here for
	// StageEnding::quiet of play and they still cannot move: their own scene may be on yet, and ends itself. So it waits
	// with the friend near too: made in the middle of our player's own scene, begun a little later than the friend's, the
	// scene goes on after it and takes the screen with nothing left to give it back (TG05SP's black frame, which only
	// TG05 60's fade takes off; a stage done once does nothing again). For anyone else it is as any other. Not here, as
	// their ends put the player where only later stages let them out: MQ201 95 and 100 (100
	// takes all they carry and shuts them in the embassy), DA01 75 and 85 (into Azura's Star). There ControlsBack gives the
	// controls back alone (ControlsRule::ROWS).
	struct StageEnding
	{
		std::string_view editorId;
		std::uint16_t    begin = 0;
		std::uint16_t    end = 0;
		std::chrono::seconds quiet{ 120 };  // longer than its scene goes without a stage of the quest
		// Never made for a player whose own quest has not the beginning done, a friend near or not: their scene may still
		// begin (a box walked into sets it whatever stage the quest is at), and its own end would then do nothing, as done.
		bool             onlyBegun = false;
	};
	// An ending of a friend near ours waits so long, though our player can move: their own scene may have begun this
	// moment and not have taken the controls yet (TG05SP 10 first changes a werewolf or a Vampire Lord back).
	inline constexpr auto ENDING_SETTLE = std::chrono::seconds{ 10 };
	inline constexpr std::array ENDINGS{
		StageEnding{ "DA16", 145, 155 },   // the dream: back to the temple
		StageEnding{ "MQ206", 20, 100 },   // the Elder Scroll's vision: back to the mountain
		StageEnding{ "MQ305", 250, 260 },  // the farewell in Sovngarde: back to the mountain
		// Mercer and Karliah in Snow Veil Sanctum, a quest of its own (TG05SP) that TG05 has no stage in: 165 s
		StageEnding{ "TG05", 50, 60, std::chrono::seconds{ 240 }, true },
	};

	[[nodiscard]] constexpr const StageEnding* EndingOf(std::string_view a_editorId, std::uint16_t a_stage)
	{
		for (const auto& e : ENDINGS) {
			if (e.end == a_stage && CompareName(e.editorId, a_editorId) == 0) {
				return &e;
			}
		}
		return nullptr;
	}

	// The scene of a_editorId's own our player may be in, by its stages here (a_done): its beginning done and its end not. What
	// the session says of a stage past that end waits while our player cannot move, as long as the end itself would: made in
	// the middle of it, a quest's last stage stops the quest, and the scene's own end then starts it again (TG05 200, then 60).
	template <class Done>
	[[nodiscard]] const StageEnding* SceneOn(std::string_view a_editorId, Done&& a_done)
	{
		for (const auto& e : ENDINGS) {
			if (CompareName(e.editorId, a_editorId) == 0 && a_done(e.begin) && !a_done(e.end)) {
				return &e;
			}
		}
		return nullptr;
	}

	// Untyped quests, which no session shares, that change the very player who begins them, whoever that is: begun here by a
	// friend's stand-in, it would be ours.
	inline constexpr std::array<std::string_view, 1> CHANGES_ITS_PLAYER{
		"C03Rampage",  // the first night as a werewolf: race, controls, gear and crimes, begun by the blood font's script
	};

	// Whether only its own player's doing begins a quest: one each player plays for themselves, but for those that only offer.
	[[nodiscard]] inline bool OnlyItsPlayerBegins(const Facts& a_facts)
	{
		return std::ranges::any_of(CHANGES_ITS_PLAYER, [&](std::string_view a_name) { return CompareName(a_name, a_facts.editorId) == 0; }) ||
		       (Classify(a_facts) == Class::kOwn && !OwnQuestOf(a_facts.editorId)->offers);
	}

	// What this game reads of a quest a script is about to set a stage of, for SetsOffAgain.
	struct EndedQuest
	{
		bool          shared = false;  // one for the whole session by its record (Class::kShared), no job that comes again
		bool          runs = false;
		bool          ended = false;  // completed or failed
		std::uint16_t current = 0;
		bool          stageDone = false;
	};

	// Whether a script's own setstage would set off again a quest that is over here, for a stage this game left out: the
	// game starts a quest that does not run before it sets its stage (+A5FB50, +3D0CB0; not one that runs once). A friend
	// finished "Speaking With Silence"; its stage 50 was not made here, so the box in the ruin that sets it, whatever stage
	// the quest is at, waits for our player yet: walked into, the scene, the quest's end and all it pays would come again.
	// Only a stage with a row: every other one below the end was made here, or is of a branch not taken.
	[[nodiscard]] inline bool SetsOffAgain(std::span<const StageRule> a_rules, std::string_view a_editorId, std::uint16_t a_stage, const EndedQuest& a_quest)
	{
		return a_quest.shared && a_quest.ended && !a_quest.runs && !a_quest.stageDone && a_stage < a_quest.current && StageRowOf(a_rules, a_editorId, a_stage);
	}

	// A stage by which a quest says that the player has left a place, set by its script at any change of their location that ends
	// elsewhere. Played alone, they can only come from there. A friend far away has the quest's stages too: their next step from
	// one town to another would say it, and end the place for those who are still in it.
	struct LeavingStage
	{
		std::string_view editorId;
		std::uint16_t    stage = 0;
		std::uint32_t    location = 0;  // of Skyrim.esm
	};
	inline constexpr std::array LEAVINGS{
		LeavingStage{ "MQ201", 230, 0x00018C92 },  // the Thalmor Embassy: every room of it, the cave below and the grounds are that one location
	};

	// Whether the script's word that our player has left is not theirs to say: a_from, the location they come from, is another.
	// Only with others in the session (a_others): alone, nobody else would ever say it.
	[[nodiscard]] constexpr bool LeftNothing(std::string_view a_editorId, std::uint16_t a_stage, std::string_view a_function, std::uint32_t a_from, bool a_others)
	{
		return a_others && CompareName(a_function, "OnLocationChange") == 0 && std::ranges::any_of(LEAVINGS, [&](const LeavingStage& a_row) {
			return a_row.stage == a_stage && a_row.location != a_from && CompareName(a_row.editorId, a_editorId) == 0;
		});
	}

	// A stage that takes the player home from a place nothing else leads out of, and after which the quest ends for all: made for
	// whoever is still there, the friend who did it near or not, and as the session's past too. Left out as any other move, our
	// player stayed in a place whose way home belongs to a quest that is over.
	struct HomeStage
	{
		std::string_view editorId;
		std::uint16_t    stage = 0;
		std::uint32_t    world = 0;  // of Skyrim.esm
		std::uint32_t    cell = 0;
	};
	inline constexpr std::array HOMES{
		HomeStage{ "MQ305", 260, 0x0002EE41, 0x00095C44 },  // Sovngarde, and the Hall of Valor in it
	};

	[[nodiscard]] constexpr bool TakesHome(std::string_view a_editorId, std::uint16_t a_stage, std::uint32_t a_space)
	{
		return a_space != 0 && std::ranges::any_of(HOMES, [&](const HomeStage& a_row) {
			return a_row.stage == a_stage && (a_row.world == a_space || a_row.cell == a_space) && CompareName(a_row.editorId, a_editorId) == 0;
		});
	}

	// A row's stage that only the player who did it is to be held by, and whose other effects every game needs: made at once for
	// every friend, near or far, and as the session's past, with the calls that hold our player left out (StageMoves.h). It is a
	// row still: our player's own is as ever.
	struct FreeStage
	{
		std::string_view editorId;
		std::uint16_t    stage = 0;
	};
	inline constexpr std::array FREES{
		// The ride to Miraak: 330 takes movement and activating from who sits on the dragon, and 335, seconds later in the rider's
		// game alone, gives them back. A friend who stood near was held too, for good when the rider died, loaded or left before it.
		FreeStage{ "DLC2MQ06", 330 },
	};

	[[nodiscard]] constexpr bool HoldsItsDoerOnly(std::string_view a_editorId, std::uint16_t a_stage)
	{
		return std::ranges::any_of(FREES, [&](const FreeStage& a_row) { return a_row.stage == a_stage && CompareName(a_row.editorId, a_editorId) == 0; });
	}

	// A row's stage that shuts a room behind whoever walked in, holds them there, and is set by a box each player walks through inside
	// it: for a player who is not in that room yet it is not made, near its doer or not. They would stand outside a door locked for a
	// key nobody has, held as if they were in. The door stays open to them, and their own walk sets the stage in their game.
	struct RoomStage
	{
		std::string_view editorId;
		std::uint16_t    stage = 0;
		std::string_view plugin;     // the room's
		std::uint32_t    cell = 0;   // ... without that plugin's place in the load order
	};
	inline constexpr std::array ROOMS{
		// "Bloodline": the box 0201039B, a few steps into Harkon's hall, sets 8, which takes fighting and sneaking and locks the hall's door until
		// 200. The door outside has the same lock (+301360, ID 20223). Of all stages that lock a door for a key and hold the player
		// (questscan.ps1 -Locks, and STAGE_RULES) it is the only one set by walking in
		RoomStage{ "DLC1VQ02", 8, "Dawnguard.esm", 0x000803 },
	};

	[[nodiscard]] constexpr const RoomStage* RoomOf(std::string_view a_editorId, std::uint16_t a_stage)
	{
		for (const auto& row : ROOMS) {
			if (row.stage == a_stage && CompareName(row.editorId, a_editorId) == 0) {
				return &row;
			}
		}
		return nullptr;
	}

	// A stage whose script waits, looking ten times a second, for somebody's body in one room, whoever is there or not. Made for a
	// player who is elsewhere it waits until they come, and for ever once the quest has ended, as it asks an alias that is empty by
	// then; the save keeps it. So it waits here instead (Verdict::kHold), and is passed over once the session has the stage that ends
	// what it began. Their own talk sets it as ever.
	struct RoomWait
	{
		RoomStage     at;
		std::uint16_t until = 0;
	};
	inline constexpr std::array ROOM_WAITS{
		// "The Eye of Magnus": 50 brings Quaranir into the Hall of the Elements and waits until he is drawn; 200 ends the quest
		RoomWait{ { "MG08", 50, "Skyrim.esm", 0x01380E }, 200 },
	};

	[[nodiscard]] constexpr const RoomWait* RoomWaitOf(std::string_view a_editorId, std::uint16_t a_stage)
	{
		for (const auto& row : ROOM_WAITS) {
			if (row.at.stage == a_stage && CompareName(row.at.editorId, a_editorId) == 0) {
				return &row;
			}
		}
		return nullptr;
	}

	enum class WaitNow
	{
		kMake,
		kWait,
		kPass,
	};

	// a_over: the session has the stage that ends it (or it is done here).
	[[nodiscard]] constexpr WaitNow WaitIn(bool a_inRoom, bool a_over) { return a_over ? WaitNow::kPass : a_inRoom ? WaitNow::kMake : WaitNow::kWait; }

	// Whether a row's stage begins a scene that plays on by itself: it takes the controls, the screen, saving or what the
	// player carries, or ENDINGS has it as a beginning. Such a stage is made as the friend does it, with them near, or not
	// at all: made late, for a friend who comes up within FAR_WAIT, our player's scene would run behind the session's,
	// whose next stages land in the middle of it. One whose row says it moves the player is held: it brings a late friend
	// along. The row says one effect, the first the scan met, so a move that does more is held too (DA09 200's flight,
	// DA15 55, which takes what they carry), as before.
	// a_startWaits: the quest is not started here and its start-up stage is a row (StageRowHere judges every stage by it):
	// held, for a later stage made would start the quest and run that stage all the same.
	[[nodiscard]] constexpr bool BeginsScene(std::string_view a_editorId, std::uint16_t a_stage, StageEffect a_effect, bool a_startWaits)
	{
		return !a_startWaits && (a_effect != StageEffect::kMove ||
			std::ranges::any_of(ENDINGS, [&](const StageEnding& e) { return e.begin == a_stage && CompareName(e.editorId, a_editorId) == 0; }));
	}

	// What this game reads of one thing the session says, for Judge.
	struct Here
	{
		bool                        exists = false;   // the quest is in this game
		Class                       cls = Class::kUntyped;
		bool                        has = false;      // the stage is done here, the objective as far on, the end so
		bool                        started = false;  // the quest runs here, or has ended here
		std::uint16_t               current = 0;      // its current stage here (the highest set: +3D0DC0 only raises it)
		std::optional<StageVerdict> rule;             // a stage's row in STAGE_RULES
		bool                        reporterNear = false;  // the player who did it is near ours
		bool                        outOfRoom = false;      // the stage shuts a room (ROOMS) our player is not in
		bool                        holdsDoerOnly = false;  // made for every friend without what holds them (FREES)
		bool                        begins = false;        // the stage begins a scene that plays on by itself (BeginsScene)
		const StageEnding*          ending = nullptr;      // the stage ends what this game's own quest began and has not ended
		const StageEnding*          scene = nullptr;       // our player may be in this scene of the quest's, and this is past its end (SceneOn)
		bool                        notBegun = false;      // the stage ends what was never begun here (StageEnding::onlyBegun)
		bool                        canMove = true;        // our player's movement controls are on
		bool                        otherEnd = false;      // the stage ends the quest, which this game's world ended another way (EndsAnotherWay)
		bool                        waitOver = false;      // what the stage would wait for has ended (ROOM_WAITS)
		// The quest's run is heard and this game has not started the quest for it yet (QuestRunRules::Follower::Hold):
		// everything of it waits, so its stages are made in the quest started with the host's references.
		bool                        hold = false;
		// The session's word has the quest ended (completed or failed): one the host's world finished, before the session
		// or in it.
		bool                        sessionEnded = false;
		// ... and this game brings our player's story through it now (StoryStarter): its past is made, not put aside.
		bool                        caughtUp = false;
		// It is a stage from before the oath of a side our player is brought to (SideRules::SideWatch::Brings): the oath alone
		// is made, as they never walked the way there.
		bool                        beforeOath = false;

		// This game ran the quest: it runs, has ended, or was stopped part way (it has a current stage). The one notion of
		// "started here" the rules use (kParked, PAST_SETTLE, kPassed, kStopped).
		[[nodiscard]] bool Ran() const { return started || current != 0; }
	};

	// What of an objective's word this game is to make: show it, and end it (1 completed, 2 failed; 0 nothing). Its end
	// is made whatever stage the quest is at here (an end stays). Its shown part only while the quest here is at the
	// stage the word was read at: a later stage's own script may have withdrawn it (SetObjectiveDisplayed(n, false)),
	// and the game at that stage did so here too, so it is not shown again from an older word.
	// The game shows an ended objective by opening it again (SetObjectiveDisplayed sets the state to displayed, +A5F8F0 and
	// +361D40), so one shown after its end here has that end made again.
	// Of a completed quest (a_over) nothing is made: the console's commands do nothing to it (+361C70, +361D40).
	struct ObjectiveMake
	{
		bool         show = false;
		std::uint8_t end = 0;
		[[nodiscard]] bool Any() const { return show || end != 0; }
	};

	[[nodiscard]] inline ObjectiveMake ObjectiveToMake(const Entry& a_said, std::uint8_t a_ours, std::uint16_t a_current, bool a_over)
	{
		ObjectiveMake make;
		if (a_over) {
			return make;
		}
		make.show = QuestBook::Shown(a_said.value) && !QuestBook::Shown(a_ours) && a_said.stage == a_current;
		if (QuestBook::End(a_ours) == 0) {
			make.end = QuestBook::End(a_said.value);
		} else if (make.show) {
			make.end = QuestBook::End(a_ours);
		}
		return make;
	}

	enum class Verdict : std::uint8_t
	{
		kMake,        // make it here now
		kHas,         // this game has it already: done
		kMissing,     // no such quest here (a mod this game lacks, or a form of another kind): dropped
		kNotHere,     // the quest is not shared by this game's own record: dropped
		kOwn,         // a stage the rules keep each game's own: dropped
		kFar,         // a stage that moves the player, said by a friend who was not near when they set it: held until
		              // they are near (Maker gives it up after FAR_WAIT, or when they leave: kFarPast)
		kFarPast,     // ... said as the session's word (a join, a load: no friend did it now), or given up: dropped, not made
		kPassed,      // a stage below the current one of a quest that ran here (Here::Ran: stopped part way too): this game
		              // went past it (done, or a branch it did not take), so it is never set again (its fragment would run
		              // twice), or another end than the one it came to (Here::otherEnd): dropped
		kNotStarted,  // an objective or end of a quest not started here (its stages bring it, or were not made): dropped
		kHold,        // the quest's run is heard and not started here yet (its fills, its start): held, its later wants too
		kParked,      // the session's past (a join, a load) on a quest it has ended that this game never started: put aside,
		              // not made and not dropped, until the quest starts here (its own play, or a quest made here starts it)
		kStopped,     // a quest this game stopped part way without ending it (another branch, its own stop): its stages from
		              // there on, objectives and end are not made (setstage would start it again): dropped
	};

	[[nodiscard]] constexpr std::string_view VerdictName(Verdict a_verdict)
	{
		switch (a_verdict) {
		case Verdict::kMake:
			return "make";
		case Verdict::kHas:
			return "has";
		case Verdict::kMissing:
			return "missing";
		case Verdict::kNotHere:
			return "nothere";
		case Verdict::kOwn:
			return "own";
		case Verdict::kFar:
			return "far";
		case Verdict::kFarPast:
			return "farpast";
		case Verdict::kPassed:
			return "passed";
		case Verdict::kNotStarted:
			return "notstarted";
		case Verdict::kHold:
			return "hold";
		case Verdict::kParked:
			return "parked";
		case Verdict::kStopped:
			return "stopped";
		}
		return "?";
	}

	// A stage that completes or fails its quest (by its log entry), as it is here and in the session's word.
	struct EndStage
	{
		std::uint16_t index = 0;
		bool          done = false;     // done in this game's world
		bool          session = false;  // the session's word has it
	};

	// Whether a_stage is another end than the one this game's world came to, in a quest that is over here (a_over): one of
	// its ends is done here and the session knows of none of those. A quest that ends twice over (a second such stage after
	// the first) has the first in the session's word too, and goes on.
	[[nodiscard]] inline bool EndsAnotherWay(std::span<const EndStage> a_ends, std::uint16_t a_stage, bool a_over)
	{
		const auto end = std::ranges::find(a_ends, a_stage, &EndStage::index);
		return a_over && end != a_ends.end() && !end->done && std::ranges::any_of(a_ends, &EndStage::done) &&
		       std::ranges::none_of(a_ends, [](const EndStage& a_e) { return a_e.done && a_e.session; });
	}

	// One thing the session said, to be made here; a_reporter 0 is the session's word sent again (a join, a load).
	[[nodiscard]] inline Verdict Judge(const Entry& a_entry, std::uint32_t a_reporter, const Here& a_here)
	{
		if (!a_here.exists) {
			return Verdict::kMissing;
		}
		if (a_here.hold) {
			return Verdict::kHold;  // judged again once the quest is started here for its run (or the run is given up)
		}
		if (a_here.cls != Class::kShared) {
			return Verdict::kNotHere;
		}
		if (a_here.has) {
			return Verdict::kHas;
		}
		if (a_entry.kind == Entry::kStage && (a_here.otherEnd || a_here.waitOver)) {
			return Verdict::kPassed;  // the Black Star is not for who has Azura's: made, it would give it, and start the quest again
		}
		// A quest the host's world finished that this game never started (the host played it before the session, or the
		// friend's save is from before it): the friend's world is not walked through every quest the host ever ended, one
		// after another, at a join. Its word waits until the quest starts here, and is made then; a quest started here, a
		// stage or end said live, are made as ever.
		if (!a_here.Ran() && a_reporter == 0 && a_here.sessionEnded && !a_here.caughtUp) {
			return Verdict::kParked;
		}
		if (a_here.beforeOath) {
			return Verdict::kPassed;
		}
		// Stopped here part way (ran, not running, not ended): the session's word does not start it again. Its stages below
		// where it stopped are passed (below), the rest dropped.
		if (a_here.Ran() && !a_here.started && !(a_entry.kind == Entry::kStage && a_entry.index < a_here.current)) {
			return Verdict::kStopped;
		}
		if (a_entry.kind != Entry::kStage) {
			return a_here.started ? Verdict::kMake : Verdict::kNotStarted;
		}
		if (a_here.Ran() && a_entry.index < a_here.current) {
			return Verdict::kPassed;
		}
		if (a_here.rule) {
			if (*a_here.rule == StageVerdict::kOwn) {
				return Verdict::kOwn;
			}
			if (a_here.holdsDoerOnly) {
				return Verdict::kMake;
			}
			if (a_here.notBegun || a_here.outOfRoom) {
				return Verdict::kFarPast;
			}
			if (a_here.ending && !a_here.canMove) {
				return Verdict::kFar;  // our player's own scene may be on: it ends itself (Maker gives it StageEnding::quiet)
			}
			if (!a_here.reporterNear) {
				return a_reporter == 0 && !a_here.ending ? Verdict::kFarPast : Verdict::kFar;
			}
		}
		return Verdict::kMake;
	}

	// ---- what a dropped stage still owes ------------------------------------------------------------------------------

	// Whether a verdict leaves a stage's fragment never run here though the session has it: dropped as it moves our player
	// (kFarPast), or below the stage its quest is at here (kPassed: also a game that dropped it before this rule was).
	[[nodiscard]] constexpr bool LeavesOwed(Verdict a_verdict)
	{
		return a_verdict == Verdict::kFarPast || a_verdict == Verdict::kPassed;
	}

	// What a stage owes when it is dropped (STAGE_OWED).
	[[nodiscard]] inline std::vector<StageOwed> OwedOf(std::span<const StageOwed> a_owed, std::string_view a_editorId, std::uint16_t a_stage)
	{
		std::vector<StageOwed> out;
		std::ranges::copy_if(a_owed, std::back_inserter(out), [&](const StageOwed& a_o) { return a_o.stage == a_stage && CompareName(a_o.editorId, a_editorId) == 0; });
		return out;
	}

	// What a stage left out here switches in the world now (STAGE_SWITCHES). a_later: whether a stage of that quest is done here or
	// the session has it. A friend may hear of the stage long after, at a join or a load, when a later one has switched the same
	// thing again, by its own fragment or as left out too: the last word counts, so an earlier one is left be then.
	// a_ran: whether another quest has run here or is the session's (StageSwitch::over).
	template <class Later, class Ran>
	[[nodiscard]] std::vector<StageSwitch> SwitchesOf(std::span<const StageSwitch> a_switches, std::string_view a_editorId, std::uint16_t a_stage, Later&& a_later, Ran&& a_ran)
	{
		std::vector<StageSwitch> out;
		std::ranges::copy_if(a_switches, std::back_inserter(out), [&](const StageSwitch& a_s) {
			return a_s.stage == a_stage && CompareName(a_s.editorId, a_editorId) == 0 &&
			       std::ranges::none_of(a_s.until, [&](std::uint16_t a_u) { return a_u != 0 && a_later(a_u); }) &&
			       (a_s.over.empty() || !a_ran(a_s.over));
		});
		return out;
	}

	// Whether what an object of a quest gives (HANDED_THINGS) is given to our player as that quest is made here to its end.
	// Only the session's past does that without them: they never came to the object, and once the quest is over it gives
	// nothing any more (its alias is empty, or what opens the way to it is gone).
	struct HandingHere
	{
		bool past = false;         // the session's past, not what a friend does now
		bool needDone = false;     // the later quest had the thing used here already
		bool sessionPast = false;  // ... or the session is past that: its word brings our player past it too
		bool has = false;          // they carry one
		bool given = false;        // given to them once already
	};

	[[nodiscard]] constexpr bool HandsOver(const HandingHere& a_here) { return a_here.past && !a_here.needDone && !a_here.sessionPast && !a_here.has && !a_here.given; }

	// What is given of it. While a quest starts, an alias the game fills with a thing it makes, or with one not loaded,
	// holds a stand-in: a temporary reference with the right base, which no lookup by id finds and which is thrown away
	// when the start is done, the real one put in its place or the alias emptied (+3D5EF0 ID 25063, +1E6260 ID 14642,
	// +1E6BD0 ID 14666; +3D9200 ID 25083). A stand-in is never handed to a player: one of its kind is.
	enum class Hand
	{
		kNothing,  // the alias holds nothing
		kThing,    // the quest's own reference
		kKind,     // one of its base
	};

	[[nodiscard]] constexpr Hand HandOf(bool a_holds, bool a_standIn) { return !a_holds ? Hand::kNothing : a_standIn ? Hand::kKind : Hand::kThing; }

	// The things lost with an entry of the session's word made here: a stage at or past the one that ends their quest, or its
	// end itself.
	[[nodiscard]] inline std::vector<HandedThing> HandedBy(std::span<const HandedThing> a_things, std::string_view a_editorId, const Entry& a_entry)
	{
		std::vector<HandedThing> out;
		std::ranges::copy_if(a_things, std::back_inserter(out), [&](const HandedThing& a_t) {
			const bool ends = a_entry.kind == Entry::kCompleted || a_entry.kind == Entry::kFailed || (a_entry.kind == Entry::kStage && a_entry.index >= a_t.ends);
			return ends && CompareName(a_t.editorId, a_editorId) == 0;
		});
		return out;
	}

	// What is done next about an owed word of power: taught first (that gives the shout), unlocked once the game reads it
	// known; each asked once, nothing of what the player has.
	enum class WordStep : std::uint8_t
	{
		kDone,
		kTeach,
		kUnlock,
		kWait,
	};

	[[nodiscard]] constexpr WordStep NextWordStep(bool a_known, bool a_unlocked, bool a_teachAsked, bool a_unlockAsked, bool a_unlock = true)
	{
		if (!a_known) {
			return a_teachAsked ? WordStep::kWait : WordStep::kTeach;
		}
		if (!a_unlocked && a_unlock) {
			return a_unlockAsked ? WordStep::kWait : WordStep::kUnlock;
		}
		return WordStep::kDone;
	}

	// Whether an owed next quest is started here: one a session shares, that never ran here (runs, ended, or stopped part
	// way: Here::Ran), that no run of the host's is about to start (Here::hold), and whose own start-up stage would not
	// move our player (Here::rule).
	[[nodiscard]] inline bool StartsOwed(const Here& a_here)
	{
		return a_here.exists && a_here.cls == Class::kShared && !a_here.Ran() && !a_here.hold && !a_here.rule;
	}

	// The most wants put aside for quests not started here (kParked); past it a new one is dropped (counted).
	inline constexpr std::size_t MAX_PARKED = 8192;

	// The session's entries waiting to be made here, in the order heard, and the pace they are made at: one thing at a
	// time; one stage of a quest at a time (its fragment runs, and may set the next stage itself); a quest's objectives
	// and end only once its stages are made and SETTLE has passed (its fragments set most of them); a stage held for a
	// far friend holds nothing else. A want judged kParked is put aside by its quest until Unpark.
	class Maker
	{
	public:
		struct Want
		{
			Entry             entry;
			std::uint32_t     reporter = 0;
			Clock::time_point heard{};             // of play (NotPlayed)
			bool              nearAtStep = false;  // the friend who did it was near ours when its word was heard
			Clock::time_point came{};              // when it was first heard, never moved on: what else was heard before or after it (CopyHealth::Raises)
			bool              gone = false;        // ... and has left the session since
			bool              held = false;        // judged kFar once (said once, TakeHeld)
			Clock::time_point quiet{};             // an ending stage (ENDINGS), or one behind a scene: since when its quest has not moved on here
			std::uint16_t     current = 0;         // ... from this stage
			bool              behind = false;      // held behind our own running scene (Here::scene)
		};

		// Why a held stage (kFar) was given up.
		enum class Release : std::uint8_t
		{
			kNone,
			kLeft,    // the friend who did it left the session
			kWaited,  // FAR_WAIT passed with them not near
			kEnds,    // made (kMake): it ends what holds our player (ENDINGS)
			kBegins,  // it begins a scene, and they were not near as they did it: at once (BeginsScene)
			kNotBegun,  // it ends a scene never begun here: at once, a friend near or not (StageEnding::onlyBegun)
			kOutOfRoom,  // it shuts a room our player is not in: at once, a friend near or not (ROOMS)
		};

		// What Next decided, for the caller to make (kMake) or count.
		struct Step
		{
			Want    want;
			Verdict verdict = Verdict::kMake;
			Release release = Release::kNone;  // a kFarPast given up from a hold
		};

		using Look = std::function<Here(const Entry&, std::uint32_t)>;

		// a_entry heard from the session (new to this game's view). False when the queue is full (dropped). a_nearAtStep:
		// the friend who did it (a_reporter) was near ours as the word came (NEAR_LATELY), for a stage that moves them.
		bool Add(const Entry& a_entry, std::uint32_t a_reporter, Clock::time_point a_now, bool a_nearAtStep = false)
		{
			if (a_reporter == 0) {
				lastPast = a_now;
			}
			if (wants.size() >= MAX_WANTS) {
				++dropped;
				return false;
			}
			// a newer word on the same objective replaces the older one waiting
			for (auto& w : wants) {
				if (w.entry.SameThing(a_entry)) {
					w.entry = a_entry.kind == Entry::kObjective ? QuestBook::Merge(w.entry, a_entry) : a_entry;
					if (w.reporter != a_reporter) {
						w.nearAtStep = false;
						w.gone = false;
					}
					w.reporter = a_reporter;
					w.nearAtStep = w.nearAtStep || a_nearAtStep;
					return true;
				}
			}
			wants.push_back({ a_entry, a_reporter, a_now, a_nearAtStep, a_now });
			return true;
		}

		// A friend left the session: the stages held for them are given up at the next Next.
		void Left(std::uint32_t a_playerId)
		{
			if (a_playerId == 0) {
				return;
			}
			for (auto& w : wants) {
				if (w.reporter == a_playerId) {
					w.gone = true;
				}
			}
		}

		// So long was no play (PlayTime): what waits for a friend to come near, or for a scene to move on, waits on.
		void NotPlayed(Clock::duration a_time, Clock::time_point a_now)
		{
			for (auto& w : wants) {
				w.heard = (std::min)(w.heard + a_time, a_now);
				if (w.quiet != Clock::time_point{}) {
					w.quiet = (std::min)(w.quiet + a_time, a_now);
				}
			}
		}

		// The wants newly held for a far friend since the last call (each said once in the log).
		[[nodiscard]] std::vector<Want> TakeHeld() { return std::exchange(newlyHeld, {}); }

		// Our game read a stage of a quest done (its event): a stage made here and waited for is done.
		void Done(std::uint32_t a_questId, std::uint16_t a_stage, Clock::time_point a_now)
		{
			const auto it = flight.find(a_questId);
			if (it != flight.end() && it->second.stage == a_stage) {
				flight.erase(it);
				lastStage[a_questId] = a_now;
			}
		}

		// The next thing to do now: every want judged in order until one is to be made (returned, kMake, taken out and,
		// for a stage, waited for) or none is due. Wants judged dropped (has, missing, not here, own, far past) are taken
		// out and returned one at a time too, so the caller counts them; one held (far) stays.
		std::optional<Step> Next(Clock::time_point a_now, const Look& a_look)
		{
			// stages made and never read done: their quests go on anyway
			for (auto it = flight.begin(); it != flight.end();) {
				if (a_now - it->second.since >= STAGE_WAIT) {
					++stuck;
					lastStuck = Entry{ it->first, Entry::kStage, it->second.stage, 0 };
					lastStage[it->first] = a_now;
					it = flight.erase(it);
				} else {
					++it;
				}
			}
			const bool paced = a_now - lastMade < MAKE_EVERY;
			std::unordered_set<std::uint32_t> blocked;  // quests with a stage before this want still to make
			for (auto it = wants.begin(); it != wants.end(); ++it) {
				const auto& e = it->entry;
				if (flight.contains(e.questId) || blocked.contains(e.questId)) {
					continue;
				}
				if (e.kind != Entry::kStage) {
					// objectives and ends: after the quest's stages, and SETTLE after the last one made here
					const auto last = lastStage.find(e.questId);
					if (HasStageWaiting(e.questId) || (last != lastStage.end() && a_now - last->second < SETTLE)) {
						continue;
					}
				}
				auto release = Release::kNone;
				Here       here;
				const auto verdict = JudgeWant(*it, a_now, a_look, release, here);
				if (verdict == Verdict::kFar && !it->held) {
					it->held = true;
					newlyHeld.push_back(*it);
				}
				if (verdict == Verdict::kFar || verdict == Verdict::kHold) {
					blocked.insert(e.questId);  // its later stages wait behind it
					continue;
				}
				if ((verdict == Verdict::kMake || verdict == Verdict::kNotStarted) && it->reporter == 0 && !here.Ran() && a_now - lastPast < PAST_SETTLE) {
					blocked.insert(e.questId);  // the past may still say it ended (PAST_SETTLE)
					continue;
				}
				if (verdict == Verdict::kMake) {
					if (paced) {
						return std::nullopt;
					}
					lastMade = a_now;
					if (e.kind == Entry::kStage) {
						flight[e.questId] = Flight{ e.index, a_now };
					}
				}
				Step step{ *it, verdict, release };
				wants.erase(it);
				if (verdict == Verdict::kParked) {
					Park(step.want);
				}
				return step;
			}
			return std::nullopt;
		}

		// The wants held for a far friend (kFar), for the dev command: not one that waits for our player's own scene to end.
		[[nodiscard]] std::size_t Held(const Look& a_look, Clock::time_point a_now) const
		{
			std::size_t n = 0;
			for (const auto& w : wants) {
				auto release = Release::kNone;
				Here here;
				auto want = w;
				if (w.entry.kind == Entry::kStage && JudgeWant(want, a_now, a_look, release, here) == Verdict::kFar && !want.behind) {
					++n;
				}
			}
			return n;
		}

		// The wants, in order (the dev command shows the first few).
		[[nodiscard]] const std::deque<Want>& Wants() const { return wants; }

		// Whether the session's word still has a stage of the quest to make here, waiting or in flight (one put aside for
		// a quest not started here is not: it waits for that quest to start). For a quest's reward (RewardRules).
		[[nodiscard]] bool StagesPending(std::uint32_t a_questId) const { return HasStageWaiting(a_questId) || flight.contains(a_questId); }

		// When a stage of the quest made here from the session's word last read done (or was given up stuck), if one did.
		[[nodiscard]] std::optional<Clock::time_point> LastStageMade(std::uint32_t a_questId) const
		{
			const auto it = lastStage.find(a_questId);
			return it != lastStage.end() ? std::optional{ it->second } : std::nullopt;
		}

		[[nodiscard]] std::size_t Size() const { return wants.size(); }
		[[nodiscard]] std::size_t InFlight() const { return flight.size(); }
		[[nodiscard]] std::uint64_t Dropped() const { return dropped; }
		[[nodiscard]] std::uint64_t Stuck() const { return stuck; }
		[[nodiscard]] std::optional<Entry> LastStuck() const { return lastStuck; }

		// What waits is no longer the session's word (a load, the host's world new, the session's end).
		void Clear()
		{
			wants.clear();
			flight.clear();
			lastStage.clear();
			parked.clear();
			parkedCount = 0;
		}

		// The quest started here: what was put aside for it is judged again, in the order it was heard, before anything
		// heard later of it. The number of wants given back.
		std::size_t Unpark(std::uint32_t a_questId, Clock::time_point a_now)
		{
			const auto it = parked.find(a_questId);
			if (it == parked.end()) {
				return 0;
			}
			auto back = std::move(it->second);
			parked.erase(it);
			parkedCount -= back.size();
			// ahead of the quest's own wants heard since (none, nearly always: its word came whole with the join)
			const auto first = std::ranges::find_if(wants, [&](const Want& a_w) { return a_w.entry.questId == a_questId; });
			std::size_t n = 0;
			auto        at = first;
			for (auto& w : back) {
				if (wants.size() >= MAX_WANTS) {
					dropped += back.size() - n;
					break;
				}
				w.heard = a_now;
				at = std::next(wants.insert(at, w));
				++n;
			}
			unparked += n;
			return n;
		}

		// The quests put aside.
		[[nodiscard]] std::vector<std::uint32_t> ParkedIds() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [id, list] : parked) {
				out.push_back(id);
			}
			return out;
		}

		// Whether nothing is to be judged or waited for: every step heard was made, dropped or put aside.
		[[nodiscard]] bool Idle() const { return wants.empty() && flight.empty(); }

		[[nodiscard]] std::size_t   Parked() const { return parkedCount; }
		[[nodiscard]] std::size_t   ParkedQuests() const { return parked.size(); }
		[[nodiscard]] std::uint64_t Unparked() const { return unparked; }

		// Whether anything of a_questId waits here: a want to judge, or a stage made and not read done yet (a radiant job's
		// stop waits for it, QuestRunRules::Follower::Due).
		[[nodiscard]] bool Has(std::uint32_t a_questId) const
		{
			return flight.contains(a_questId) || std::ranges::any_of(wants, [&](const Want& a_w) { return a_w.entry.questId == a_questId; });
		}

		// What waits of one quest is no longer the session's word (a radiant job begun again or stopped).
		void Forget(std::uint32_t a_questId)
		{
			std::erase_if(wants, [&](const Want& a_w) { return a_w.entry.questId == a_questId; });
			flight.erase(a_questId);
			lastStage.erase(a_questId);
			if (const auto it = parked.find(a_questId); it != parked.end()) {
				parkedCount -= it->second.size();
				parked.erase(it);
			}
		}

		// The wants held for their quest's run (kHold), for the dev command.
		[[nodiscard]] std::size_t HeldForRun(const Look& a_look) const
		{
			std::size_t n = 0;
			for (const auto& w : wants) {
				if (Judge(w.entry, w.reporter, a_look(w.entry, w.reporter)) == Verdict::kHold) {
					++n;
				}
			}
			return n;
		}

	private:
		struct Flight
		{
			std::uint16_t     stage = 0;
			Clock::time_point since{};
		};

		// A want judged as it stands now: near at its step counts as near; a hold whose friend left, or that waited
		// FAR_WAIT, is given up (kFarPast, a_release says why). One that ends what holds our player is made instead (ENDINGS).
		[[nodiscard]] static Verdict JudgeWant(Want& a_want, Clock::time_point a_now, const Look& a_look, Release& a_release, Here& a_here)
		{
			a_here = a_look(a_want.entry, a_want.reporter);
			a_here.reporterNear = a_here.reporterNear || a_want.nearAtStep;
			a_want.behind = false;
			const auto verdict = QuestRules::Judge(a_want.entry, a_want.reporter, a_here);
			a_release = Release::kNone;
			if (verdict == Verdict::kFarPast && a_here.notBegun) {
				a_release = Release::kNotBegun;
			} else if (verdict == Verdict::kFarPast && a_here.outOfRoom) {
				a_release = Release::kOutOfRoom;
			}
			const auto moved = [&] {
				if (a_want.quiet == Clock::time_point{} || a_here.current != a_want.current) {
					a_want.quiet = a_now;
					a_want.current = a_here.current;
				}
			};
			if (verdict == Verdict::kMake && a_here.scene && !a_here.canMove) {
				moved();
				a_want.behind = a_now - a_want.quiet < a_here.scene->quiet;
				return a_want.behind ? Verdict::kFar : verdict;
			}
			if ((verdict == Verdict::kFar || verdict == Verdict::kMake) && a_here.ending) {
				moved();
				if (verdict == Verdict::kMake) {  // the friend near, our player can move
					return a_now - a_want.quiet < ENDING_SETTLE ? Verdict::kFar : Verdict::kMake;
				}
				if (a_now - a_want.quiet < a_here.ending->quiet) {
					return Verdict::kFar;
				}
				a_release = a_here.canMove ? Release::kWaited : Release::kEnds;
				return a_here.canMove ? Verdict::kFarPast : Verdict::kMake;
			}
			if (verdict == Verdict::kFar) {
				if (a_here.begins) {
					a_release = Release::kBegins;
				} else if (a_want.gone) {
					a_release = Release::kLeft;
				} else if (a_now - a_want.heard >= FAR_WAIT) {
					a_release = Release::kWaited;
				}
				if (a_release != Release::kNone) {
					return Verdict::kFarPast;
				}
			}
			return verdict;
		}

		void Park(const Want& a_want)
		{
			if (parkedCount >= MAX_PARKED) {
				++dropped;
				return;
			}
			auto& list = parked[a_want.entry.questId];
			// a newer word on the same thing replaces the one put aside (as Add does)
			for (auto& w : list) {
				if (w.entry.SameThing(a_want.entry)) {
					w.entry = a_want.entry.kind == Entry::kObjective ? QuestBook::Merge(w.entry, a_want.entry) : a_want.entry;
					return;
				}
			}
			list.push_back(a_want);
			++parkedCount;
		}

		[[nodiscard]] bool HasStageWaiting(std::uint32_t a_questId) const
		{
			return std::ranges::any_of(wants, [&](const Want& a_w) { return a_w.entry.questId == a_questId && a_w.entry.kind == Entry::kStage; });
		}

		std::deque<Want>                                         wants;
		std::unordered_map<std::uint32_t, Flight>                flight;
		std::unordered_map<std::uint32_t, Clock::time_point>     lastStage;
		Clock::time_point                                        lastMade{};
		Clock::time_point                                        lastPast{};  // the last word of the session's past heard
		std::uint64_t                                            dropped = 0;
		std::uint64_t                                            stuck = 0;
		std::optional<Entry>                                     lastStuck;
		std::vector<Want>                                        newlyHeld;
		std::unordered_map<std::uint32_t, std::vector<Want>>     parked;  // by quest, in the order put aside
		std::size_t                                              parkedCount = 0;
		std::uint64_t                                            unparked = 0;
	};

	// ---- the story a session has finished ---------------------------------------------------------------------------

	// Whether a quest is one of the three stories' own (main quest, Dawnguard, Dragonborn), whose quests follow each other
	// and open the world to those after: its tab, and its name, a story's prefix and its number in it (MQ204, DLC1VQ05,
	// DLC2MQ02). A side quest filed under a story's tab is not (dunPinewatchQST, MQPaarthurnax: a choice).
	[[nodiscard]] constexpr bool StoryQuest(std::uint8_t a_type, std::string_view a_editorId)
	{
		const auto named = [&](std::string_view a_prefix) {
			return a_editorId.size() > a_prefix.size() && SameName(a_editorId.substr(0, a_prefix.size()), a_prefix) && a_editorId[a_prefix.size()] >= '0' && a_editorId[a_prefix.size()] <= '9';
		};
		return (a_type == 1 && named("MQ")) || (a_type == 10 && named("DLC1VQ")) || (a_type == 11 && named("DLC2MQ"));
	}

	// Brings the story of a friend's character to where the session is. The quests the session has ended that never ran here
	// are put aside (kParked), and each is made once it starts here, by the end of the one before, as in play. But a
	// character from another start never has the first, or one whose game lacks a link. So once all that was heard is made
	// (Maker::Idle) and nothing new came for QUIET, the first story quest put aside, in the stories' order, is begun: one at
	// a time, since its end mostly starts the next.
	class StoryStarter
	{
	public:
		static constexpr auto QUIET = std::chrono::seconds{ 10 };

		struct Aside
		{
			std::uint32_t id = 0;
			std::uint8_t  type = 0;
			std::string   editorId;
		};

		// The quest to begin now, if any. a_aside: the quests put aside.
		[[nodiscard]] std::optional<std::uint32_t> Next(bool a_idle, const std::vector<Aside>& a_aside, Clock::time_point a_now)
		{
			if (!a_idle || a_aside.empty()) {
				quietSince.reset();
				return std::nullopt;
			}
			if (!quietSince) {
				quietSince = a_now;
			}
			if (a_now - *quietSince < QUIET) {
				return std::nullopt;
			}
			const Aside* first = nullptr;
			for (const auto& quest : a_aside) {
				if (StoryQuest(quest.type, quest.editorId) && !begun.contains(quest.id) &&
					(!first || quest.type < first->type || (quest.type == first->type && CompareName(quest.editorId, first->editorId) < 0))) {
					first = &quest;
				}
			}
			if (!first) {
				return std::nullopt;
			}
			quietSince.reset();
			begun.insert(first->id);
			return first->id;
		}

		[[nodiscard]] bool        Begun(std::uint32_t a_quest) const { return begun.contains(a_quest); }
		[[nodiscard]] std::size_t Count() const { return begun.size(); }

		void Clear() { *this = {}; }

	private:
		std::optional<Clock::time_point>  quietSince;
		std::unordered_set<std::uint32_t> begun;
	};

	// Begins an offer (OwnQuest::offers) the game itself did not, though the stage that begins it is done here: seen with MQ102
	// brought to its end within seconds, where MQ102 5 was set and HousePurchase did not run after (where its scripts ended is
	// not known; the lane story-start reads it). The game has SETTLE to do it; then the engine's own start is asked, and again a few times, as an alias may not fill yet.
	class OfferStarter
	{
	public:
		static constexpr auto SETTLE = std::chrono::seconds{ 15 };
		static constexpr auto AGAIN = std::chrono::minutes{ 1 };
		static constexpr int  TRIES = 3;

		// Whether to start it now. a_passed: the stage that begins it is done here. a_ran: it runs, has ended or ran once.
		[[nodiscard]] bool Next(std::string_view a_offer, bool a_passed, bool a_ran, Clock::time_point a_now)
		{
			if (!a_passed || a_ran) {
				asked.erase(a_offer);
				return false;
			}
			const auto [it, first] = asked.try_emplace(a_offer, Asked{ a_now + SETTLE, 0 });
			if (first || it->second.tries >= TRIES || a_now < it->second.due) {
				return false;
			}
			it->second = { a_now + AGAIN, it->second.tries + 1 };
			return true;
		}

		void Clear() { asked.clear(); }

	private:
		struct Asked
		{
			Clock::time_point due;
			int               tries = 0;
		};
		std::map<std::string_view, Asked> asked;  // by the names in OWN_QUESTS
	};

	// The quests the session had finished before our player ever began them, caught up here since: what the session's past
	// makes in them gives only what the story needs (KeepRules). Theirs for good: a session left half way through one and
	// joined again finds it started here, and it is no quest our player began for that. So it is kept over a leave, and in
	// the co-save; a load has its own.
	class CaughtUp
	{
	public:
		// What was put aside of a quest is made here from now, as it started here. Only a story's own quest, and one
		// that such a quest's stage started (a_byPast: DLC1VQElder, no story's by its name). A guild's or a side quest is one
		// our player began, and gives what it gives: MG05's keystone opens MG07's door for no one who has it not.
		void Started(std::uint32_t a_quest, std::uint8_t a_type, std::string_view a_editorId, bool a_byPast)
		{
			if (a_byPast || StoryQuest(a_type, a_editorId)) {
				quests.insert(a_quest);
			}
		}
		[[nodiscard]] bool Withholds(std::uint32_t a_quest, std::uint32_t a_reporter) const { return a_reporter == 0 && quests.contains(a_quest); }

		[[nodiscard]] std::vector<std::uint32_t> Rows() const { return { quests.begin(), quests.end() }; }
		void                                     Load(const std::vector<std::uint32_t>& a_rows) { quests = { a_rows.begin(), a_rows.end() }; }

	private:
		std::set<std::uint32_t> quests;
	};

	// ---- a stage that moved our player ------------------------------------------------------------------------------

	// Where our player is: a space (an interior cell's or a worldspace's form ID) and a point in it.
	struct Place
	{
		std::uint32_t space = 0;
		float         x = 0.0f;
		float         y = 0.0f;
		float         z = 0.0f;
	};

	// How long after a stage is made here a jump of our player is laid at its door, and how far a jump is.
	inline constexpr auto        MOVE_WATCH = std::chrono::seconds{ 3 };
	inline constexpr float       MOVE_FAR = 4096.0f;

	// Watches our player for a while after each stage the session's word made here: a change of space or a jump of
	// MOVE_FAR is that stage moving the player (its fragment's MoveTo), said once per stage so the stage rules get the
	// row. Our own load door in that window is taken for it too (a "may have" in the log).
	class MoveGuard
	{
	public:
		void Made(const Entry& a_stage, const Place& a_where, Clock::time_point a_now)
		{
			watching = Watch{ a_stage, a_where, a_now + MOVE_WATCH };
		}

		// Our player is at a_where now: the stage that moved them, once, when one did.
		std::optional<Entry> Check(const Place& a_where, Clock::time_point a_now)
		{
			if (!watching) {
				return std::nullopt;
			}
			const auto& w = *watching;
			const bool moved = a_where.space != w.from.space ||
			                   std::hypot(a_where.x - w.from.x, a_where.y - w.from.y, a_where.z - w.from.z) > MOVE_FAR;
			if (moved) {
				const auto stage = w.stage;
				watching.reset();
				++moves;
				return stage;
			}
			if (a_now >= w.until) {
				watching.reset();
			}
			return std::nullopt;
		}

		[[nodiscard]] std::uint64_t Moves() const { return moves; }
		void Clear() { watching.reset(); }

	private:
		struct Watch
		{
			Entry             stage;
			Place             from;
			Clock::time_point until;
		};
		std::optional<Watch> watching;
		std::uint64_t        moves = 0;
	};

	// ---- the host's world ------------------------------------------------------------------------------------------

	// One quest as the host's game says it (its snapshot): its done stages, its objectives, its end.
	struct QuestRead
	{
		std::uint32_t                                         questId = 0;
		std::uint16_t                                         current = 0;  // its current stage (objectives are read at it)
		std::vector<std::uint16_t>                            done;        // stages done
		std::vector<std::pair<std::uint16_t, std::uint8_t>>   objectives;  // index, state
		bool                                                  completed = false;
		bool                                                  failed = false;
	};

	// A quest's objectives that are not dormant (by index, each with the stage it is at), then its end: what a game
	// polls, takes as its base and says in a snapshot.
	[[nodiscard]] inline std::vector<Entry> ObjectivesAndEnd(QuestRead a_quest)
	{
		std::vector<Entry> out;
		std::ranges::sort(a_quest.objectives);
		for (const auto& [index, state] : a_quest.objectives) {
			if (state != 0 && state <= Entry::OBJECTIVE_STATE_MAX) {
				out.push_back({ a_quest.questId, Entry::kObjective, index, state, a_quest.current });
			}
		}
		// Failed before completed: the engine marks a failed quest both (SetFailed +3D03D0 sets 0x42), and never fails one
		// completed, so the failed mark alone says which end it was.
		if (a_quest.failed) {
			out.push_back({ a_quest.questId, Entry::kFailed, 0, 0 });
		} else if (a_quest.completed) {
			out.push_back({ a_quest.questId, Entry::kCompleted, 0, 0 });
		}
		return out;
	}

	// A friend's game in the Helgen opening (ClockRules::OpeningHolds) makes nothing of the session's quests: caught up
	// there, a new character bound on the cart would be told of dragons, handed quests and moved on in a story they have
	// not begun. What it hears is let go, and once it is out it asks the session for its quests, as after a load. Out only
	// after OPENING_OUT without a break: the scripts give the player's movement back for a moment between two scenes.
	inline constexpr auto OPENING_OUT = std::chrono::seconds{ 5 };

	class OpeningGate
	{
	public:
		enum class Step
		{
			kNone,
			kIn,   // it holds from now: what is waiting is let go
			kOut,  // over: ask the session again
		};

		Step See(bool a_opening, std::chrono::steady_clock::time_point a_now)
		{
			if (a_opening) {
				lastIn = a_now;
				return std::exchange(holds, true) ? Step::kNone : Step::kIn;
			}
			if (holds && a_now - lastIn >= OPENING_OUT) {
				holds = false;
				return Step::kOut;
			}
			return Step::kNone;
		}

		[[nodiscard]] bool Holds() const { return holds; }
		void               Clear() { holds = false; }

	private:
		bool                                  holds = false;
		std::chrono::steady_clock::time_point lastIn{};
	};

	// How many polls (one a second) look at a quest that is off for its end: more than APART_WAIT, which can hold its report.
	// Polls, not time: none is made in a loading screen, which often comes right after a quest's end.
	inline constexpr int ENDED_POLLS = 10;

	// The quests that went off between two polls. The poll reads quests that run, so one that ends and stops within a
	// stage was never read with its end, and the session kept its stage alone.
	class WentOff
	{
	public:
		// A stage of it was set here, or it stopped: it may have started and gone off since the last poll.
		void Touched(std::uint32_t a_questId) { left[a_questId] = ENDED_POLLS; }

		// A poll that found these running: the quests to read for their end though they do not run (by id).
		std::vector<std::uint32_t> Poll(std::vector<std::uint32_t> a_running)
		{
			std::ranges::sort(a_running);
			for (const auto id : ran) {
				if (!std::ranges::binary_search(a_running, id)) {
					left[id] = ENDED_POLLS;
				}
			}
			ran = std::move(a_running);
			std::vector<std::uint32_t> out;
			for (auto& [id, polls] : left) {
				--polls;
				if (!std::ranges::binary_search(ran, id)) {
					out.push_back(id);
				}
			}
			std::erase_if(left, [](const auto& a_one) { return a_one.second <= 0; });
			std::ranges::sort(out);
			return out;
		}

		// A new base (a welcome, the host's reset, a load): what ended before it is no news.
		void Clear()
		{
			ran.clear();
			left.clear();
		}

	private:
		std::vector<std::uint32_t>             ran;  // running at the last poll, sorted
		std::unordered_map<std::uint32_t, int> left;  // polls each is still looked at in
	};

	// How the session's word that a quest failed is made here.
	enum class FailWay : std::uint8_t
	{
		kKept,   // it ended here already: its end stands
		kTold,   // a friend failed it now: the engine's own SetFailed, with its "failed" notice
		kQuiet,  // the session's past (a join, a load, a quest that waited for its start): the same marks, no notice, so a
		         // game catching up is not told of every quest the session ever failed, one after another
	};

	// a_reporter 0 is the session's word sent again (Judge).
	[[nodiscard]] constexpr FailWay HowToFail(bool a_completed, bool a_failed, std::uint32_t a_reporter)
	{
		if (a_completed || a_failed) {
			return FailWay::kKept;
		}
		return a_reporter != 0 ? FailWay::kTold : FailWay::kQuiet;
	}

	// The entries of a snapshot, in the order a game behind makes them: quest by quest (by form ID), each one's stages
	// in ascending order (the order a quest's own scripts set them, nearly always), then its objectives that are not
	// dormant, then its end.
	[[nodiscard]] inline std::vector<Entry> Snapshot(std::vector<QuestRead> a_quests)
	{
		std::ranges::sort(a_quests, {}, &QuestRead::questId);
		std::vector<Entry> out;
		for (auto& q : a_quests) {
			if (q.questId == 0 || FormIds::IsRuntime(q.questId)) {
				continue;
			}
			std::ranges::sort(q.done);
			const auto [first, last] = std::ranges::unique(q.done);
			q.done.erase(first, last);
			for (const auto stage : q.done) {
				out.push_back({ q.questId, Entry::kStage, stage, 0 });
			}
			const auto rest = ObjectivesAndEnd(std::move(q));
			out.insert(out.end(), rest.begin(), rest.end());
		}
		return out;
	}
}
