#pragma once

#include "Protocol.h"
#include "Settings.h"
#include "Text.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The menu's settings (Menu.h): one row for every setting of SkyrimCoop.ini a player has a use for, with what it can be
// set to and when a change counts. No game here, so the tests hold it against the settings there are: a new key in
// Settings.h needs a row here, or a place in ELSEWHERE or INI_ONLY.
//
// After F4Multiplayer's src/game/UiSettingsRows.h.
namespace MenuRows
{
	enum class Kind : std::uint8_t
	{
		kChoice,  // one of a few: left and right, or Enter, go through them
		kList,    // one of many: Enter opens a page of them
		kText,    // typed
		kSecret,  // typed, and never shown but while it is
		kNumber,  // typed, whole
		kKey,     // the next key pressed
	};

	enum class Applies : std::uint8_t
	{
		kNow,
		kNextSession,  // read as a session starts
		kNextStart,    // read as the game starts (Settings::AtRun)
	};

	struct Row
	{
		std::string_view key;   // in the ini
		std::string_view name;  // Text keys: its name, and what it does
		std::string_view what;
		Kind             kind = Kind::kChoice;
		Applies          applies = Applies::kNow;
	};

	inline constexpr std::array ROWS = std::to_array<Row>({
		{ "sPlayerName", "set.name", "set.name.what", Kind::kList, Applies::kNextSession },
		{ "iMaxPlayers", "set.players", "set.players.what", Kind::kChoice, Applies::kNextSession },
		{ "sPassword", "set.password", "set.password.what", Kind::kSecret, Applies::kNow },
		{ "bHost", "set.autohost", "set.autohost.what", Kind::kChoice, Applies::kNextStart },
		{ "sTransport", "set.transport", "set.transport.what", Kind::kChoice, Applies::kNextSession },
		{ "iPort", "set.port", "set.port.what", Kind::kNumber, Applies::kNextSession },
		{ "bFriendlyFire", "set.friendlyfire", "set.friendlyfire.what", Kind::kChoice, Applies::kNow },
		{ "bDuels", "set.duels", "set.duels.what", Kind::kChoice, Applies::kNow },
		{ "iDownSeconds", "set.downtime", "set.downtime.what", Kind::kChoice, Applies::kNow },
		{ "bGroupRestart", "set.grouprestart", "set.grouprestart.what", Kind::kChoice, Applies::kNow },
		{ "bMenusRunOn", "set.menusrun", "set.menusrun.what", Kind::kChoice, Applies::kNow },
		{ "sDifficulty", "set.difficulty", "set.difficulty.what", Kind::kChoice, Applies::kNow },
		{ "bAskBeforeJoin", "set.askjoin", "set.askjoin.what", Kind::kChoice, Applies::kNow },
		{ "bOneSide", "set.oneside", "set.oneside.what", Kind::kChoice, Applies::kNow },
		{ "iCatchUpXp", "set.catchup", "set.catchup.what", Kind::kChoice, Applies::kNextSession },
		{ "iShareCombatXp", "set.sharexp", "set.sharexp.what", Kind::kChoice, Applies::kNextSession },
		{ "sHouseDefault", "set.housedefault", "set.housedefault.what", Kind::kChoice, Applies::kNow },
		{ "sHouses", "set.houses", "set.houses.what", Kind::kChoice, Applies::kNow },
		{ "bRunInBackground", "set.background", "set.background.what", Kind::kChoice, Applies::kNow },
		{ "bShareMap", "set.sharemap", "set.sharemap.what", Kind::kChoice, Applies::kNow },
		{ "bShowPings", "set.showpings", "set.showpings.what", Kind::kChoice, Applies::kNow },
		{ "bShowWaypoints", "set.showwaypoints", "set.showwaypoints.what", Kind::kChoice, Applies::kNow },
		{ "bShareWaypoint", "set.sharewaypoint", "set.sharewaypoint.what", Kind::kChoice, Applies::kNow },
		{ "sLanguage", "set.language", "set.language.what", Kind::kList, Applies::kNow },
		{ "iKeyMenu", "set.key", "set.key.what", Kind::kKey, Applies::kNow },
		{ "iFollowKey", "set.followkey", "set.followkey.what", Kind::kKey, Applies::kNow },
		{ "iBringKey", "set.bringkey", "set.bringkey.what", Kind::kKey, Applies::kNow },
		{ "iChatKey", "set.chatkey", "set.chatkey.what", Kind::kKey, Applies::kNow },
		{ "iPingKey", "set.pingkey", "set.pingkey.what", Kind::kKey, Applies::kNow },
		{ "iRestKey", "set.restkey", "set.restkey.what", Kind::kKey, Applies::kNow },
		{ "bAgreeToRest", "set.agreerest", "set.agreerest.what", Kind::kChoice, Applies::kNow },
		{ "bSteam", "set.steam", "set.steam.what", Kind::kChoice, Applies::kNextStart },
		{ "sLogLevel", "set.log", "set.log.what", Kind::kChoice, Applies::kNow },
	});

	// Set somewhere else in the menu ("Join by address" on its first page).
	inline constexpr std::array ELSEWHERE = std::to_array<std::string_view>({ "sServerAddress" });
	// The mod's own test machines only.
	// bShareTriggers: on; there to find out whether a problem is the sharing's.
	// iHangSeconds, bHangDump, bCrashReport: troubleshooting the bug report needs (HangWatch.h, CrashWatch.h), set by hand when
	// asked to; the defaults are right for players.
	// sNpcLevel and bTurnEnemies: the same, until shared enemy rolls are tested in a game.
	// bWritePuzzles: the same, until a written puzzle is proven through a save and a load.
	// bFixTextureLeak: for finding out whether a problem is the fix's; it needs a restart.
	inline constexpr std::array INI_ONLY = std::to_array<std::string_view>({ "bDevChannel", "iDevChannelPort", "bShareTriggers", "iHangSeconds", "bHangDump", "bCrashReport", "sNpcLevel", "bTurnEnemies", "bWritePuzzles", "bShareBodyShapes", "bFixTextureLeak", "sMemoryGuard", "iMemoryGuardSize" });

	inline const Row* Find(std::string_view a_key)
	{
		const auto it = std::ranges::find(ROWS, a_key, &Row::key);
		return it == ROWS.end() ? nullptr : &*it;
	}

	// One thing a setting can be set to: its value in the ini, and what it is called.
	struct Option
	{
		std::string value;
		std::string label;
	};

	// The languages in their own words, so a player who can't read the one that is on still finds theirs.
	inline constexpr std::array<std::pair<std::string_view, std::string_view>, 14> LANGUAGES{ {
		{ "en", "English" },
		{ "en-gb", "English (UK)" },
		{ "de", "Deutsch" },
		{ "es", "Español (España)" },
		{ "es-mx", "Español (Latinoamérica)" },
		{ "fr", "Français" },
		{ "it", "Italiano" },
		{ "ja", "日本語" },
		{ "pl", "Polski" },
		{ "pt-br", "Português (Brasil)" },
		{ "ru", "Русский" },
		{ "uk", "Українська" },
		{ "zh-cn", "简体中文" },
		{ "zh-tw", "繁體中文" },
	} };

	// A row whose value is a percent. The ini takes any from 0 to 100, the menu offers a few.
	inline bool IsPercent(std::string_view a_key)
	{
		return a_key == "iCatchUpXp" || a_key == "iShareCombatXp";
	}

	// A choice's or a list's options, in their order on the screen; none for what is typed or pressed.
	inline std::vector<Option> Options(const Row& a_row)
	{
		if (a_row.key.starts_with('b')) {
			return { { "true", Text::Get("value.on") }, { "false", Text::Get("value.off") } };
		}
		if (a_row.key == "sPlayerName") {
			return { { "character", Text::Get("value.character") }, { "", Text::Get("value.steam_name") } };
		}
		if (a_row.key == "iMaxPlayers") {
			std::vector<Option> out;
			for (std::size_t n = 2; n <= Protocol::MAX_PLAYERS; ++n) {
				out.push_back({ std::to_string(n), std::to_string(n) });
			}
			return out;
		}
		if (a_row.key == "iDownSeconds") {
			std::vector<Option> out;
			for (const int seconds : { 15, 30, 45, 60, 90, 120, 180, 300, 600 }) {
				out.push_back({ std::to_string(seconds), std::to_string(seconds) });
			}
			return out;
		}
		if (a_row.key == "sDifficulty") {
			return { { "own", Text::Get("value.each_own") }, { "novice", Text::Get("value.novice") }, { "apprentice", Text::Get("value.apprentice") },
				{ "adept", Text::Get("value.adept") }, { "expert", Text::Get("value.expert") }, { "master", Text::Get("value.master") }, { "legendary", Text::Get("value.legendary") } };
		}
		if (a_row.key == "sHouseDefault") {
			return { { "everyone", Text::Get("value.everyone") }, { "owner", Text::Get("value.only_owner") } };
		}
		if (a_row.key == "sHouses") {
			return { { "session", Text::Get("value.as_host") }, { "everyone", Text::Get("value.everyone") }, { "chosen", Text::Get("value.friends_chosen") }, { "owner", Text::Get("value.only_me") } };
		}
		if (IsPercent(a_row.key)) {
			std::vector<Option> out{ { "0", Text::Get("value.off") } };
			for (const auto percent : a_row.key == "iCatchUpXp" ? std::vector{ 5, 10, 15, 20, 30, 50 } : std::vector{ 10, 25, 50, 75, 100 }) {
				out.push_back({ std::to_string(percent), std::format("{} %", percent) });
			}
			return out;
		}
		if (a_row.key == "sTransport") {
			return { { "auto", Text::Get("value.automatic") }, { "steam", "Steam" }, { "enet", Text::Get("value.direct") } };
		}
		if (a_row.key == "sLogLevel") {
			return { { "info", Text::Get("value.normal") }, { "debug", Text::Get("value.detailed") } };
		}
		if (a_row.key == "sLanguage") {
			std::vector<Option> out{ { "", Text::Get("value.game_language") } };
			// Not one the game's font can't draw: its name and then every text would be boxes. The ini still takes it, for
			// a player with a font mod.
			for (const auto& [code, name] : LANGUAGES) {
				if (Text::GameDraws(code)) {
					out.push_back({ std::string{ code }, std::string{ name } });
				}
			}
			return out;
		}
		return {};
	}

	// What the setting is now, as the ini has it.
	inline std::string Value(std::string_view a_key, const Settings::Values& a_values)
	{
		const auto yes = [](bool a_on) { return std::string{ a_on ? "true" : "false" }; };
		if (a_key == "sPlayerName") {
			return a_values.playerName;
		}
		if (a_key == "iMaxPlayers") {
			return std::to_string(a_values.maxPlayers);
		}
		if (a_key == "iCatchUpXp") {
			return std::to_string(a_values.catchUpXp);
		}
		if (a_key == "iShareCombatXp") {
			return std::to_string(a_values.shareCombatXp);
		}
		if (a_key == "sHouseDefault") {
			return std::string{ Settings::HOUSE_RULES[static_cast<std::size_t>(a_values.houseDefault)] };
		}
		if (a_key == "sHouses") {
			return std::string{ Settings::HOUSE_RULES[static_cast<std::size_t>(a_values.houses)] };
		}
		if (a_key == "sPassword") {
			return a_values.password;
		}
		if (a_key == "bHost") {
			return yes(a_values.host);
		}
		if (a_key == "sTransport") {
			return a_values.transport;
		}
		if (a_key == "iPort") {
			return std::to_string(a_values.port);
		}
		if (a_key == "bRunInBackground") {
			return yes(a_values.runInBackground);
		}
		if (a_key == "sLanguage") {
			return a_values.language;
		}
		if (a_key == "iKeyMenu") {
			return std::to_string(a_values.menuKey);
		}
		if (a_key == "bAskBeforeJoin") {
			return yes(a_values.askBeforeJoin);
		}
		if (a_key == "bOneSide") {
			return yes(a_values.oneSide);
		}
		if (a_key == "bFriendlyFire") {
			return yes(a_values.friendlyFire);
		}
		if (a_key == "bDuels") {
			return yes(a_values.duels);
		}
		if (a_key == "iDownSeconds") {
			return std::to_string(a_values.downSeconds);
		}
		if (a_key == "bGroupRestart") {
			return yes(a_values.groupUp);
		}
		if (a_key == "bMenusRunOn") {
			return yes(a_values.menusRunOn);
		}
		if (a_key == "sDifficulty") {
			return a_values.difficulty;
		}
		if (a_key == "bShareMap") {
			return yes(a_values.shareMap);
		}
		if (a_key == "iFollowKey") {
			return std::to_string(a_values.followKey);
		}
		if (a_key == "iBringKey") {
			return std::to_string(a_values.bringKey);
		}

		if (a_key == "iChatKey") {
			return std::to_string(a_values.chatKey);
		}
		if (a_key == "iPingKey") {
			return std::to_string(a_values.pingKey);
		}
		if (a_key == "bShowPings") {
			return yes(a_values.showPings);
		}
		if (a_key == "bShowWaypoints") {
			return yes(a_values.showWaypoints);
		}
		if (a_key == "bShareWaypoint") {
			return yes(a_values.shareWaypoint);
		}
		if (a_key == "iRestKey") {
			return std::to_string(a_values.restKey);
		}
		if (a_key == "bAgreeToRest") {
			return yes(a_values.agreeToRest);
		}
		if (a_key == "bSteam") {
			return yes(a_values.steam);
		}
		if (a_key == "sLogLevel") {
			return a_values.logLevel;
		}
		if (a_key == "sServerAddress") {
			return a_values.serverAddress;
		}
		return {};
	}

	// The option that a value of the ini is, or -1 (a name the player typed, a language file of their own).
	inline int OptionOf(const std::vector<Option>& a_options, std::string_view a_value)
	{
		for (std::size_t i = 0; i < a_options.size(); ++i) {
			if (a_options[i].value == a_value) {
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	// The option a press goes to from a_value, round the ends: the next one, or with a_back the one before. From a percent that
	// is not offered, the next offered above it or below it; from any other value that is not, as from the first option.
	inline std::size_t Step(const Row& a_row, const std::vector<Option>& a_options, std::string_view a_value, bool a_back)
	{
		const auto count = a_options.size();
		const auto found = OptionOf(a_options, a_value);
		auto       at = static_cast<std::size_t>(found < 0 ? 0 : found);
		if (found < 0 && IsPercent(a_row.key)) {
			// Percents are written without leading zeros and go up, so the longer is the greater.
			const auto above = std::ranges::find_if(a_options, [&](const Option& a_option) {
				return a_option.value.size() != a_value.size() ? a_option.value.size() > a_value.size() : a_option.value > a_value;
			});
			at = static_cast<std::size_t>(above - a_options.begin());
			return (a_back ? at + count - 1 : at) % count;
		}
		return (a_back ? at + count - 1 : at + 1) % count;
	}

	// The most bytes a typed value has.
	inline std::size_t MaxLength(std::string_view a_key)
	{
		return a_key == "sPassword" ? Protocol::MAX_PASSWORD_LENGTH : a_key == "iPort" ? 5 : a_key == "sPlayerName" ? Protocol::MAX_NAME_LENGTH : 128;
	}

	// What was typed as it goes into the ini, or nothing when it can't be that setting. The ini's reader trims spaces at
	// both ends, so they are not kept here either.
	inline std::optional<std::string> Typed(std::string_view a_key, std::string_view a_text)
	{
		std::string out;
		for (const char c : a_text) {
			if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) {
				out += c;
			}
		}
		const auto first = out.find_first_not_of(' ');
		out = first == std::string::npos ? std::string{} : out.substr(first, out.find_last_not_of(' ') - first + 1);
		if (out.size() > MaxLength(a_key)) {
			return std::nullopt;
		}
		if (a_key == "iPort") {
			std::uint32_t number = 0;
			if (!Settings::detail::ParseNumber(out, number) || number < 1 || number > 65535) {
				return std::nullopt;
			}
			return std::to_string(number);
		}
		return out;
	}

	// The keys that can't open the menu: they work in it, so it could not be closed or used (the scan codes of Esc,
	// Backspace, Tab, Enter and the arrows).
	inline bool CanBeMenuKey(std::uint32_t a_code)
	{
		constexpr std::array TAKEN = std::to_array<std::uint32_t>({ 0, 0x01, 0x0E, 0x0F, 0x1C, 0x9C, 0xC8, 0xCB, 0xCD, 0xD0 });
		return a_code <= 255 && std::ranges::find(TAKEN, a_code) == TAKEN.end();
	}
}
