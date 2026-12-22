#include "game/Encounters.h"

#include "game/LocalPlayer.h"
#include "game/QuestFlags.h"

#include <set>
#include <vector>

namespace Encounters
{
	namespace
	{
		constexpr RE::FormID WE_ENABLED = 0x000B8EC1;         // WEEnabled
		constexpr RE::FormID WI_EVENTS_ENABLED = 0x00035D66;  // WIEventsEnabled

		// The node's own conditions ask for that global (GetGlobalValue).
		bool Asks(RE::BGSStoryManagerNodeBase* a_node, const RE::TESGlobal* a_switch)
		{
			for (auto item = a_node->conditions.head; item; item = item->next) {
				const auto& function = item->data.functionData;
				if (function.function.get() == RE::FUNCTION_DATA::FunctionID::kGetGlobalValue && function.params[0] == a_switch) {
					return true;
				}
			}
			return false;
		}

		// The quests under every story manager node that is reached only with a_switch on, a mod's added there with them. One that
		// starts with the game (flag "start game enabled") is no roll of the story manager.
		std::set<RE::TESQuest*> QuestsBehind(const RE::TESGlobal* a_switch)
		{
			std::set<RE::TESQuest*> out;
			const auto              data = RE::TESDataHandler::GetSingleton();
			if (!data || !a_switch) {
				return out;
			}
			for (const auto node : data->GetFormArray<RE::BGSStoryManagerQuestNode>()) {
				bool behind = false;
				for (RE::BGSStoryManagerNodeBase* at = node; at && !behind; at = at->parent) {
					behind = Asks(at, a_switch);
				}
				if (!behind) {
					continue;
				}
				for (const auto quest : node->quests) {
					if (quest && !quest->data.flags.any(RE::QuestFlag::kStartsEnabled)) {
						out.insert(quest);
					}
				}
			}
			return out;
		}

		std::string Running(const std::set<RE::TESQuest*>& a_quests)
		{
			std::string out;
			for (const auto quest : a_quests) {
				if (QuestFlags::Runs(*quest)) {
					const auto name = quest->formEditorID.c_str();
					out += out.empty() ? "" : ",";
					out += name && *name ? std::string{ name } : std::format("{:08X}", quest->GetFormID());
				}
			}
			return out.empty() ? "none" : out;
		}

		std::string Talk()
		{
			const auto ui = RE::UI::GetSingleton();
			const auto topics = RE::MenuTopicManager::GetSingleton();
			if (!ui || !topics || !ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME)) {
				return "none";
			}
			const auto speaker = topics->speaker.get();
			return speaker ? std::format("{:08X}", speaker->GetFormID()) : "nobody";
		}
	}

	std::string Command(std::string_view a_args)
	{
		if (!a_args.empty()) {
			return "error: usage: encounters";
		}
		if (!LocalPlayer::InWorld()) {
			return "error: not in the world";
		}
		const auto we = RE::TESForm::LookupByID<RE::TESGlobal>(WE_ENABLED);
		const auto wi = RE::TESForm::LookupByID<RE::TESGlobal>(WI_EVENTS_ENABLED);
		if (!we || !wi) {
			return "error: the game's switches for its encounters are not there";
		}
		const auto encounters = QuestsBehind(we);
		const auto events = QuestsBehind(wi);
		if (encounters.empty()) {
			return "error: no story manager node asks for WEEnabled here: its encounters can't be told";
		}
		return std::format("switch={:.0f} running={} of={} eventSwitch={:.0f} events={} ofEvents={} talk={}", we->value, Running(encounters), encounters.size(),
			wi->value, Running(events), events.size(), Talk());
	}
}
