#include "Config.h"

#include "IniFile.h"
#include "Log.h"
#include "Platform.h"

namespace Config
{
	namespace
	{
		constexpr auto PATH = "Data/SKSE/Plugins/SkyrimCoop.ini"sv;

		Settings::Values values;
		Settings::Values saved;

		std::optional<std::string> ReadFile()
		{
			std::ifstream file{ Platform::GamePath(PATH), std::ios::binary };
			if (!file) {
				return std::nullopt;
			}
			std::ostringstream text;
			text << file.rdbuf();
			return text.str();
		}
	}

	void Load()
	{
		const auto text = ReadFile();
		if (!text) {
			logs::info("Config: {} not found, using defaults", PATH);
			return;
		}

		std::vector<std::string> notes;
		values = saved = Settings::Parse(*text, &notes);
		for (const auto& note : notes) {
			logs::warn("Config: {}", note);
		}
		Log::SetLevel(values.logLevel);
		// Never the password or the address: players attach this log to public bug reports.
		logs::info("Config: host {}, transport {}, port {}, up to {} players, password {}, address {}, language {}, log level {}, run in background {}, share the map {}, follow key {}, ping key {}, friends' pings {}, friends' waypoints {}, our waypoint shared {}, dev channel {}",
			values.host ? "yes" : "no", values.transport, values.port, values.maxPlayers, values.password.empty() ? "none" : "set",
			values.serverAddress.empty() ? "none" : "set", values.language.empty() ? "the game's" : values.language, Log::Level(),
			values.runInBackground ? "yes" : "no", values.shareMap ? "yes" : "no", values.followKey, values.pingKey, values.showPings ? "yes" : "no",
			values.showWaypoints ? "yes" : "no", values.shareWaypoint ? "yes" : "no", values.devChannel ? std::format("on (port {})", values.devChannelPort) : std::string{ "off" });
	}

	const Settings::Values& Get()
	{
		return values;
	}

	const Settings::Values& Saved()
	{
		return saved;
	}

	bool Write(std::string_view a_key, std::string_view a_value)
	{
		const auto text = IniFile::SetValue(ReadFile().value_or(std::string{}), a_key, a_value);
		{
			// Written in place, not through a second file renamed over it: a mod manager's virtual folder keeps the file
			// where it is that way.
			std::ofstream file{ Platform::GamePath(PATH), std::ios::binary | std::ios::trunc };
			file << text;
			file.flush();
			if (!file) {
				logs::warn("Config: {} could not be written; {} is as it was", PATH, a_key);
				return false;
			}
		}
		saved = Settings::Parse(text);
		values = Settings::AtRun(saved, values);
		Log::SetLevel(values.logLevel);
		logs::info("Config: {} changed in the menu", a_key);  // never the value: it may be a name, a password or an address
		return true;
	}
}
