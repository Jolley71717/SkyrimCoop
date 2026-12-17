#pragma once

#include "Settings.h"

// The plugin's settings as read from Data/SKSE/Plugins/SkyrimCoop.ini when the plugin loads (Settings.h has the
// keys and their defaults).
namespace Config
{
	// Reads the file (the defaults when there is none) and says in the log what was read. Sets the log's level.
	void Load();

	[[nodiscard]] const Settings::Values& Get();

	// The settings as the file has them. The same as Get() but for those that count only when the game starts (bHost,
	// bSteam, the developer channel): Get() keeps what this game started with, this has what the menu has changed since.
	[[nodiscard]] const Settings::Values& Saved();

	// The menu's change of one setting: that line of the file is rewritten, the rest of it left as it is (IniFile.h), and
	// the settings are read again. False when the file can't be written; nothing is changed then.
	bool Write(std::string_view a_key, std::string_view a_value);
}
