#include "game/QuestMends.h"

#include "game/WorldObjects.h"

#include <format>
#include <map>
#include <string_view>
#include <vector>

namespace QuestMends
{
	namespace
	{
		using QuestMendRules::Camp;
		using QuestMendRules::Own;

		std::map<const Own*, bool> judged;
		const char*                camp = "not read";

		// What is not the game's own in it; empty: nothing.
		std::string Changed(const Own& a_own)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			for (const auto record : a_own.records) {
				if (record == 0) {
					continue;
				}
				const auto form = data ? data->LookupForm(record, a_own.plugin) : nullptr;
				const auto file = form ? form->GetFile() : nullptr;  // the last that has it: its word counts
				if (!file) {
					return std::format("{} {:06X} is not there", a_own.plugin, record);
				}
				if (!PexRead::Same(file->GetFilename(), a_own.plugin)) {
					return std::format("{:08X} is changed by {}", form->GetFormID(), file->GetFilename());
				}
			}
			for (const auto& script : a_own.scripts) {
				if (!script.script.empty() && !QuestMendRules::Reads(WorldObjects::ScriptFile(script.script), script)) {
					return std::format("the script {} reads otherwise in {}", script.script, script.function);
				}
			}
			return {};
		}

		// A condition's item as TESConditionItem::IsTrue reads it (+4A7B10, AE 29924; SE +4454C0, 29090): whom it runs on at +31,
		// its flags at +30 (bit 0 OR, bits 5 to 7 the comparison), its function at +18, what it asks about at +20.
		QuestMendRules::Term TermOf(const RE::CONDITION_ITEM_DATA& a_data)
		{
			const auto form = static_cast<const RE::TESForm*>(a_data.functionData.params[0]);
			const auto function = static_cast<std::uint16_t>(a_data.functionData.function.underlying());
			const bool ref = a_data.object == RE::CONDITIONITEMOBJECT::kRef;
			return {
				.function = function,
				.op = static_cast<std::uint8_t>(a_data.flags.opCode),
				.value = a_data.flags.global ? 0.0f : a_data.comparisonValue.f,
				.form = function == QuestMendRules::GET_STAGE && form ? form->GetFormID() : 0,  // a quest: no other function's is read through
				.onRef = ref,
				.either = a_data.flags.isOR,
				.plain = !a_data.flags.usesAliases && !a_data.flags.global && !a_data.flags.usePackData && !a_data.flags.swapTarget &&
			             (ref || a_data.object == RE::CONDITIONITEMOBJECT::kSelf),
			};
		}

		// The game's own reading of a list of conditions (+4A6FA0; SE +444920, 29078) takes items joined by OR, up to and with the
		// first that is not, as one: "the stage, and one of the three". Who runs Telrav picks his package, so every game of a session
		// has the same data and none has to be told.
		void MendCamp()
		{
			if (!Stands(QuestMendRules::CAMP)) {
				camp = "left alone";
				return;
			}
			const auto                          pack = RE::TESForm::LookupByID<RE::TESPackage>(QuestMendRules::GUARDS_ALIVE);
			std::vector<RE::TESConditionItem*>  items;
			std::vector<QuestMendRules::Term>   terms;
			for (auto item = pack ? pack->packConditions.head : nullptr; item && items.size() < 16; item = item->next) {
				items.push_back(item);
				terms.push_back(TermOf(item->data));
			}
			switch (QuestMendRules::JudgeCamp(terms)) {
			case Camp::kMend:
				for (const auto at : QuestMendRules::CAMP_EITHER) {
					items[at]->data.flags.isOR = true;
				}
				camp = "mended";
				logs::info("Mends: Telrav goes to his camp at Nilheim with one or two of its guards dead too ({:08X})", QuestMendRules::GUARDS_ALIVE);
				return;
			case Camp::kMended:
				camp = "so already";
				break;
			case Camp::kOther:
				camp = "other conditions";
				break;
			}
			logs::info("Mends: Telrav's camp is left alone: {}", camp);
		}
	}

	bool Stands(const Own& a_own)
	{
		if (const auto it = judged.find(&a_own); it != judged.end()) {
			return it->second;
		}
		const auto changed = Changed(a_own);
		if (!changed.empty()) {
			logs::info("Mends: {} is left alone: {}", a_own.what, changed);
		}
		return judged.emplace(&a_own, changed.empty()).first->second;
	}

	void Install()
	{
		MendCamp();
	}

	std::string Describe()
	{
		return std::format("camp={}", camp);
	}
}
