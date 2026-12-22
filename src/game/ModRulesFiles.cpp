#include "game/ModRulesFiles.h"

#include "FormIds.h"
#include "Platform.h"
#include "game/LoadOrder.h"
#include "game/ModRules.h"
#include "game/QuestRules.h"

namespace ModRulesFiles
{
	namespace
	{
		constexpr auto AUTHORS = "Data/CoopRules"sv;
		constexpr auto OURS = "Data/SKSE/Plugins/SkyrimCoop/rules"sv;

		std::optional<std::string> TextOf(std::string_view a_folder, const std::string& a_plugin)
		{
			std::ifstream in{ Platform::GamePath(a_folder) / (a_plugin + ".txt"), std::ios::binary };
			if (!in) {
				return std::nullopt;
			}
			std::string text(CoopRules::MAX_FILE + 1, '\0');  // one more than the reader takes: it refuses the file itself
			in.read(text.data(), static_cast<std::streamsize>(text.size()));
			text.resize(static_cast<std::size_t>(in.gcount()));
			return text;
		}

		std::optional<CoopRules::File> FileOf(std::string_view a_folder, const std::string& a_plugin)
		{
			const auto text = TextOf(a_folder, a_plugin);
			if (!text) {
				return std::nullopt;
			}
			auto       file = CoopRules::Parse(*text, ModRules::GAME, a_plugin, ModRules::SUPPORT);
			const auto name = std::format("{}/{}.txt", a_folder, a_plugin);
			if (file.refused) {
				logs::warn("Rules: {} is not used: {}", name, file.why);
				return std::nullopt;
			}
			if (file.version > CoopRules::VERSION) {
				logs::info("Rules: {} is of a newer version ({}) than this mod reads ({}): what it does not know is left out", name, file.version, CoopRules::VERSION);
			}
			for (const auto& mistake : file.mistakes) {
				logs::warn("Rules: {} line {}: {}", name, mistake.line, mistake.text);
			}
			if (file.mistakeCount > file.mistakes.size()) {
				logs::warn("Rules: {} has {} more line(s) left out", name, file.mistakeCount - file.mistakes.size());
			}
			return file;
		}

		bool Is(const RE::TESFile* a_file, std::string_view a_name) { return a_file && Protocol::SamePluginName(a_file->GetFilename(), a_name); }

		// a_file's plugin has a_name as a master (the engine's own read of the list: +1CBC90).
		bool HasMaster(const RE::TESFile* a_file, std::string_view a_name)
		{
			for (std::uint32_t i = 0; a_file->masterPtrs && i < a_file->masterCount; ++i) {
				if (Is(a_file->masterPtrs[i], a_name)) {
					return true;
				}
			}
			return false;
		}

		RE::TESQuest* QuestOf(RE::TESDataHandler* a_data, const CoopRules::Record& a_record, const RE::TESFile* a_owner)
		{
			if (a_record.local) {
				if (a_owner->recordFlags.any(RE::TESFile::RecordFlag::kSmallFile) && *a_record.local > 0xFFF) {
					return nullptr;  // a light plugin has no such id: it would be the next plugin's
				}
				const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(a_data->LookupFormID(*a_record.local, a_record.plugin));
				return quest && Is(quest->GetFile(0), a_record.plugin) ? quest : nullptr;
			}
			for (const auto quest : a_data->GetFormArray<RE::TESQuest>()) {
				if (quest && quest->formEditorID.c_str() && CoopRules::Detail::Same(quest->formEditorID.c_str(), a_record.editorId) && Is(quest->GetFile(0), a_record.plugin)) {
					return quest;
				}
			}
			return nullptr;
		}

		bool Changes(const RE::TESQuest* a_quest, std::string_view a_plugin)
		{
			const auto files = a_quest->sourceFiles.array;
			return files && std::ranges::any_of(*files, [&](const RE::TESFile* f) { return Is(f, a_plugin); });
		}
	}

	std::vector<Protocol::QuestRule> Read(const std::function<std::vector<std::uint16_t>(RE::TESQuest*)>& a_stages)
	{
		std::vector<Protocol::QuestRule> out;
		const auto                       data = RE::TESDataHandler::GetSingleton();
		if (!data) {
			return out;
		}
		auto plugins = LoadOrder::Read();
		plugins.full.insert(plugins.full.end(), plugins.light.begin(), plugins.light.end());
		bool full = false;
		for (const auto& plugin : plugins.full) {
			const auto file = data->LookupModByName(plugin);
			if (!file || !CoopRules::IsPluginName(plugin)) {
				continue;
			}
			const auto ours = FileOf(OURS, plugin);
			auto       rules = FileOf(AUTHORS, plugin);
			if (rules && ours) {
				logs::info("Rules: {} has a file of its own: this mod's {} rule(s) for it are not used", plugin, ours->rules.size());
				for (const auto& rule : ours->rules) {
					logs::info("Rules: ... {} {}: {}", rule.quest.editorId.empty() ? std::format("0x{:06X}", rule.quest.local.value_or(0)) : rule.quest.editorId,
						rule.part.kind == CoopRules::PartKind::kStages ? std::format("{}-{}", rule.part.first, rule.part.last) : "*"s, CoopRules::InfoOf(rule.word).name);
				}
			} else if (ours) {
				rules = ours;
			}
			if (!rules) {
				continue;
			}
			const auto read = ModRules::Resolve(*rules, [&](const CoopRules::Record& a_record, std::string& a_why) -> std::optional<ModRules::Named> {
				const bool own = Protocol::SamePluginName(a_record.plugin, plugin);
				if (!own && !HasMaster(file, a_record.plugin)) {
					a_why = "the plugin of that quest is no master of this one";
					return std::nullopt;
				}
				const auto owner = data->LookupModByName(a_record.plugin);
				const auto quest = owner ? QuestOf(data, a_record, owner) : nullptr;
				if (!quest) {
					return std::nullopt;
				}
				if (!quest->formEditorID.c_str() || !*quest->formEditorID.c_str()) {
					a_why = "the quest has no editor id, and a session shares nothing of such a quest";
					return std::nullopt;
				}
				const bool base = QuestRules::OfAuditedMaster(quest->GetFormID());
				if (base && !Changes(quest, plugin)) {
					a_why = "a quest of the base game this plugin does not change";
					return std::nullopt;
				}
				if (!own) {
					logs::info("Rules: {} has a rule for {} of {}", plugin, quest->formEditorID.c_str(), a_record.plugin);
				}
				return ModRules::Named{ quest->GetFormID(), base, a_stages(quest) };
			});
			for (const auto& line : read.said) {
				logs::warn("Rules: {} {}", plugin, line);
			}
			if (full || out.size() + read.rules.size() > CoopRules::MAX_SESSION_RULES) {
				full = true;
				logs::warn("Rules: {}'s {} rule(s) are not used: a session has {} at most, the first plugins' first", plugin, read.rules.size(), CoopRules::MAX_SESSION_RULES);
				continue;
			}
			logs::info("Rules: {} rule(s) of {} count in this session", read.rules.size(), plugin);
			for (const auto& rule : read.rules) {
				const auto word = static_cast<CoopRules::Word>(rule.word);
				if (word == CoopRules::Word::kNoMove || word == CoopRules::Word::kOnlyDoer) {
					logs::info("Rules: {}: {:08X} {}-{} {}: what keeps a far friend from being moved is off there", plugin, rule.questId, rule.first, rule.last, CoopRules::InfoOf(word).name);
				}
			}
			out.insert(out.end(), read.rules.begin(), read.rules.end());
		}
		return out;
	}
}
