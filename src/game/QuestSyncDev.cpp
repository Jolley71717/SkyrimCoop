#include "game/QuestSync.h"

#include "DevLine.h"
#include "FormIds.h"
#include "MainThread.h"
#include "Protocol.h"
#include "game/LocalPlayer.h"
#include "game/QuestRules.h"
#include "game/QuestRunRules.h"
#include "game/QuestSyncParts.h"
#include "net/FormsCommand.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What the developer channel asks of the quests and is told of them. The main thread.
namespace QuestSync
{
	inline namespace Parts
	{
		std::uint32_t Counted(std::uint64_t a_n) { return static_cast<std::uint32_t>((std::min<std::uint64_t>)(a_n, 0xFFFFFFFF)); }

		std::string Joined(const std::vector<std::string>& a_parts)
		{
			std::string out;
			for (const auto& p : a_parts) {
				out += out.empty() ? p : "," + p;
			}
			return out.empty() ? "-" : out;
		}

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
