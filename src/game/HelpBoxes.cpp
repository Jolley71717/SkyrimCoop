#include "game/HelpBoxes.h"

#include "Config.h"
#include "DevLine.h"
#include "game/HelpBoxRules.h"

namespace HelpBoxes
{
	namespace
	{
		// The game's gate for every tutorial box: TutorialMenu's opener (SE 1.7.104 +987240, CommonLib's
		// TutorialMenu::OpenMenu) shows one only while the bool at +20BBA48 is set, the value of the setting object at
		// +20BBA40 (a SettingT<INISettingCollection>, added to the Skyrim.ini collection by its static start +BE250):
		// "bShowTutorials:Interface". Set in memory only, as bAlwaysActive is (main.cpp): the plugin writes no file,
		// and the rig still backs up the ini files and puts them back byte for byte.
		RE::Setting* ShowTutorials()
		{
			static RE::Setting* const found = [] {
				const auto ini = RE::INISettingCollection::GetSingleton();
				const auto setting = ini ? ini->GetSetting("bShowTutorials:Interface") : nullptr;
				if (!setting || setting->GetType() != RE::Setting::Type::kBool) {
					logs::warn("Rig: the game's bShowTutorials setting was not found; its tutorial boxes may open");
					return static_cast<RE::Setting*>(nullptr);
				}
				return setting;
			}();
			return found;
		}

		std::optional<bool> before;  // the player's own bShowTutorials, while ours is set
	}

	void Frame()
	{
		const auto setting = ShowTutorials();
		if (!setting) {
			return;
		}
		if (Config::Get().devChannel) {
			if (!before) {
				before = setting->GetBool();
				logs::info("Rig: the game's tutorial boxes are off while the developer channel is on (bShowTutorials {} -> false, in memory)", *before);
			}
			if (setting->GetBool()) {
				setting->data.b = false;
			}
		} else if (before) {
			setting->data.b = *before;
			logs::info("Rig: the game's bShowTutorials is back as it was ({})", *before);
			before.reset();
		}
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		const bool closing = words.size() == 1 && words[0] == "close";
		if (!words.empty() && !closing) {
			return "error: usage: boxes [close]";
		}
		const auto ui = RE::UI::GetSingleton();
		const auto queue = RE::UIMessageQueue::GetSingleton();
		if (!ui || !queue) {
			return "error: the game's UI is not there";
		}
		std::vector<HelpBoxRules::Open> open;
		for (const auto& [name, entry] : ui->menuMap) {
			if (entry.menu && entry.menu->OnStack()) {
				open.push_back({ std::string{ name.c_str() }, entry.menu->menuFlags.all(RE::IMenu::Flag::kModal) });
			}
		}
		if (closing) {
			for (const auto& [box, modal] : open) {
				if (HelpBoxRules::Closable(box)) {
					// As the box's own close button does (+987210): a hide message, taken in the UI's next frame.
					queue->AddMessage(box, RE::UI_MESSAGE_TYPE::kHide, nullptr);
					logs::info("Rig: {} closed (the developer channel's boxes close)", HelpBoxRules::Word(box));
				}
			}
		}
		const auto setting = ShowTutorials();
		return HelpBoxRules::Reply(open, closing, setting ? std::optional{ setting->GetBool() } : std::nullopt);
	}
}
