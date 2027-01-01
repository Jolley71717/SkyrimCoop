#include "game/QuestSync.h"

#include "FormIds.h"
#include "MainThread.h"
#include "game/Keeps.h"
#include "game/ModRules.h"
#include "game/PlanRules.h"
#include "game/QuestRules.h"
#include "game/QuestSyncParts.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The quests of the game: how one's stages and objectives are read, the class each counts as here (QuestRules::Classify, the co-op
// rules files, the plan of what mods add) and the catalog of them. The main thread.
namespace QuestSync
{
	inline namespace Parts
	{
		std::vector<Known>                               catalog;
		std::unordered_map<RE::FormID, std::size_t>      byId;
		std::array<std::size_t, 6>                       classCounts{};
		// What the quests other plugins add look like here and in the session (PlanRules.h): one that is another there is each
		// player's own here (its class in the catalog) until the session ends.
		PlanRules::Plan          versions;
		std::vector<std::string> partedPlugins;    // the plugins to tell our player of, then empty
		std::set<std::string>    partedSaid;       // ... told of in this session
		bool                     noRoomSaid = false;  // a quest the server could not compare, said once a session
		std::optional<QuestRules::BitVerdict>            bit;  // judged once, with the catalog
		std::atomic<bool>                                bitLies{ false };  // ... as not to be trusted: for the other threads
		// The base game's quests checked against the audit (QuestRules::QUEST_AUDIT) as the catalog is built: the same, apart
		// (a mod changed the record: the record wins), or not in it.
		std::size_t auditSame = 0;
		std::size_t auditApart = 0;
		std::size_t auditMissing = 0;

		std::string EditorId(const RE::TESQuest* a_quest)
		{
			const auto id = a_quest ? a_quest->formEditorID.c_str() : nullptr;
			return id ? std::string{ id } : std::string{};
		}

		static_assert(sizeof(StageNode) == 0x10);
		static_assert(offsetof(RE::TESQuest, executedStages) == 0xE8 && offsetof(RE::TESQuest, waitingStages) == 0xF0);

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
	}
}
