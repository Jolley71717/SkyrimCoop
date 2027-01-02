#pragma once

#include "IniFile.h"
#include "PasswordStore.h"
#include "PoolRules.h"
#include "Protocol.h"
#include "SessionLevel.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The plugin's settings (Data/SKSE/Plugins/SkyrimCoop.ini) read from the file's text. No game code here: Config.cpp
// reads the file and logs, the unit tests check the reading.
namespace Settings
{
	// 7791, not F4Multiplayer's 7790: the rig's tunnels and tools for the two games never reach the wrong one.
	inline constexpr std::uint16_t DEV_CHANNEL_PORT = 7791;
	// F1, as DirectInput numbers the keyboard's keys (and as the game and the input events do).
	inline constexpr std::uint32_t MENU_KEY = 0x3B;
	// iHangSeconds' largest: an hour.
	inline constexpr std::uint32_t HANG_SECONDS_MAX = 3600;

	// sDifficulty's names, in the game's own order (0 to 5).
	inline constexpr std::array<std::string_view, Protocol::Rules::MAX_DIFFICULTY + 1> DIFFICULTIES{ "novice", "apprentice", "adept", "expert", "master", "legendary" };

	// sHouses's names, in Protocol::HouseRule's order; sHouseDefault has the second and the last.
	inline constexpr std::array<std::string_view, Protocol::HOUSE_RULES> HOUSE_RULES{ "session", "everyone", "chosen", "owner" };

	struct Values
	{
		// Name shown to the other players: "character" (the character's name), empty (the Steam name) or any name.
		std::string playerName = "character";
		// This game hosts the session.
		bool host = false;
		// "auto", "steam" or "enet" (direct UDP).
		std::string transport = "auto";
		// For joining over direct UDP: "ip" or "ip:port". Empty joins through Steam.
		std::string serverAddress;
		std::uint16_t port = Protocol::DEFAULT_PORT;
		// When hosting: players in the session at once, the host included.
		std::uint32_t maxPlayers = 4;
		std::string   password;
		bool          passwordLost = false;  // the file has one, protected, that can't be opened here (PasswordStore.h)
		// When hosting: we are asked before a player is let in (Protocol::JoinRule).
		bool askBeforeJoin = false;
		// When hosting: in a story with two sides the group takes one (docs/DESIGN.md, "One side for the group").
		bool oneSide = true;
		// When hosting: whose level the session's levelled enemies are rolled at (common/SessionLevel.h): "average",
		// "highest", "host" or "own".
		std::string   npcLevel = "average";
		// The plugin uses the game's Steam library (lobbies, invites, relay). Off: it leaves Steam alone, for
		// finding out whether a start-up problem is Steam's; only direct UDP is left.
		bool steam = true;
		// The language of the mod's texts: empty for the game's own, or a language file's code ("de", "pt-br") or name.
		std::string language;
		// "info" or "debug".
		std::string logLevel = "info";
		// While in a session, the game keeps running when its window is not focused (the game's own bAlwaysActive,
		// put back as it was after the session; src/Background.h).
		bool runInBackground = true;
		// The key that opens the mod's menu (game/Menu.h), a DirectInput scan code; 0 for none.
		std::uint32_t menuKey = MENU_KEY;
		// Map markers a friend discovers in the session go on our map, ready for fast travel, and ours go on theirs
		// (src/game/MapShare.h). Off: neither.
		bool shareMap = true;
		// Hosting: the rules for everyone (Protocol::Rules, src/game/HostRules.h). difficulty: "own" (each player's) or one of
		// DIFFICULTIES.
		bool          friendlyFire = false;
		bool          duels = false;
		std::uint32_t downSeconds = 45;
		bool          groupUp = true;
		std::string   difficulty = "own";
		// The shapes a player gave body and clothes with a tool like BodySlide (src/game/WornShapes.h): ours sent to friends who
		// have the same meshes, theirs shown. Off: neither.
		bool shareBodyShapes = true;
		// Trigger areas a friend walks into are set off in our game too, and ours in theirs (src/game/TriggerRules.h).
		// Off: each game's triggers are its own player's.
		bool shareTriggers = true;
		// Levelled NPCs this game's save already holds are said to the session, and turned into the session's where they differ,
		// as their cell comes in (src/game/RollRules.h, JudgeTurn). What was put on one before the session is lost then, and
		// the save keeps the change, the host's too. Off until tested in a game: such an NPC stays as each save has it.
		bool turnEnemies = false;
		// How a puzzle stands in the session is written into its scripts here (src/game/PuzzleStates.h). Off until the write, a save, its
		// load and a use of the puzzle after it are proven in a game: a puzzle that stands otherwise is left as it is.
		bool writePuzzles = false;
		// The key that follows a friend's fast travel or carriage ride (src/game/TravelRules.h): a keyboard scan code, F7
		// unless set; 0: none (no offers shown).
		std::uint32_t followKey = 0x41;
		// The hang watch (HangWatch.h): a main thread stalled this many seconds (four times that while saving, loading or
		// on a loading screen) is logged with a short report and a bug report; 0: off. At most HANG_SECONDS_MAX.
		std::uint32_t hangSeconds = 15;
		// With a hang's report, a minidump of the game too (large, and full of this PC's paths: never for a public issue).
		bool hangDump = false;
		// The crash report (CrashWatch.h): a crash to desktop writes a short report next to the log, and a bug report at
		// the next start. Off: the plugin puts in no exception filter.
		bool crashReport = true;
		// When hosting, for everyone in the session (common/CatchUpXp.h): percent more skill XP a player gets for each level
		// they are behind the players' average (0: off), and percent of the others' combat skill XP each player gets too (0: off).
		std::uint8_t catchUpXp = Protocol::SessionRules{}.catchUpXp;
		std::uint8_t shareCombatXp = Protocol::SessionRules{}.shareCombatXp;
		// When hosting: who may use the chests of a house whose owner set nothing. Everyone, or the owner alone (kOwner).
		Protocol::HouseRule houseDefault = Protocol::HouseRule::kEveryone;
		// Who may use the chests of our own houses (common/HouseBook.h).
		Protocol::HouseRule houses = Protocol::HouseRule::kSession;
		// The key that asks every other player in the session to come to ours (src/game/BringRules.h): a keyboard scan
		// code, F8 unless set; 0: none (the menu's row still asks).
		std::uint32_t bringKey = 0x42;
		// The key that opens the text chat's line (src/game/Chat.h): a keyboard scan code, Y unless set; 0: none (the menu
		// opens it still).
		std::uint32_t chatKey = 0x15;
		// The key that points out what our player looks at to the others (src/game/Pings.h): a keyboard scan code, V unless set
		// (the game itself binds nothing to it); 0: none.
		std::uint32_t pingKey = 0x2F;
		// Friends' pings, and the markers they put on their own maps, are shown here. Off: not to us; ours still go to them.
		bool showPings = true;
		bool showWaypoints = true;
		// The marker our player puts on their own map is shown to friends. Off: nothing of it is sent.
		bool shareWaypoint = true;
		// Sleep and wait together (src/game/Rest.h): the key that agrees to a friend's ask, a keyboard scan code, F6 unless
		// set; 0: none (the menu has the answers).
		std::uint32_t restKey = 0x40;
		// Our player agrees to a friend's ask by themselves (the hours still wait until they are free). Off: always asked.
		bool agreeToRest = false;
		// The game's own texture leak is fixed while this plugin is loaded (src/game/TextureRelease.h). Counts when the game
		// starts.
		bool fixTextureLeak = true;
		// The developer channel (DevChannel.h): test tools on this PC drive the game through it. Off for players.
		bool          devChannel = false;
		std::uint16_t devChannelPort = DEV_CHANNEL_PORT;
		// The memory guard of test runs (src/game/MemoryGuard.h): nothing without the developer channel. The size is for the
		// mode that gives the blocks of one size a page each. Both count when the game starts.
		PoolRules::Mode memoryGuard = PoolRules::Mode::kCopy;
		std::uint32_t   memoryGuardSize = 176;

		friend bool operator==(const Values&, const Values&) = default;
	};

	namespace detail
	{
		inline bool ParseBool(std::string_view a_value, bool a_current)
		{
			if (a_value == "1" || a_value == "true" || a_value == "True" || a_value == "TRUE") {
				return true;
			}
			if (a_value == "0" || a_value == "false" || a_value == "False" || a_value == "FALSE") {
				return false;
			}
			return a_current;
		}

		// The whole value as a number, or nothing.
		inline bool ParseNumber(std::string_view a_value, std::uint32_t& a_out)
		{
			std::uint32_t value = 0;
			const auto [end, error] = std::from_chars(a_value.data(), a_value.data() + a_value.size(), value);
			if (error != std::errc{} || end != a_value.data() + a_value.size()) {
				return false;
			}
			a_out = value;
			return true;
		}
	}

	// The settings a_text holds; a key that is missing, or whose value can't be used, keeps its default. What could
	// not be used is said in a_notes, one line each, for the log (never a password's value). a_vault: what opens a protected
	// password; without one it can't be read.
	[[nodiscard]] inline Values Parse(std::string_view a_text, std::vector<std::string>* a_notes = nullptr, const PasswordStore::Vault* a_vault = nullptr)
	{
		Values     values;
		const auto note = [&](std::string a_line) {
			if (a_notes) {
				a_notes->push_back(std::move(a_line));
			}
		};

		if (const auto name = IniFile::GetValue(a_text, "sPlayerName")) {
			values.playerName = Protocol::Utf8Prefix(*name, Protocol::MAX_NAME_LENGTH);
		}
		if (const auto host = IniFile::GetValue(a_text, "bHost")) {
			values.host = detail::ParseBool(*host, values.host);
		}
		if (const auto transport = IniFile::GetValue(a_text, "sTransport")) {
			if (*transport == "auto" || *transport == "steam" || *transport == "enet") {
				values.transport = *transport;
			} else {
				note("sTransport = " + *transport + " is not auto, steam or enet; it is auto");
			}
		}
		if (const auto address = IniFile::GetValue(a_text, "sServerAddress")) {
			values.serverAddress = *address;
		}
		if (const auto port = IniFile::GetValue(a_text, "iPort")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*port, number) && number >= 1 && number <= 65535) {
				values.port = static_cast<std::uint16_t>(number);
			} else {
				note("iPort = " + *port + " is not a port (1 to 65535); it is " + std::to_string(values.port));
			}
		}
		if (const auto players = IniFile::GetValue(a_text, "iMaxPlayers")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*players, number) && number >= 2 && number <= Protocol::MAX_PLAYERS) {
				values.maxPlayers = number;
			} else {
				note("iMaxPlayers = " + *players + " is not 2 to " + std::to_string(Protocol::MAX_PLAYERS) + "; it is " + std::to_string(values.maxPlayers));
			}
		}
		if (const auto written = IniFile::GetValue(a_text, "sPassword")) {
			const auto password = a_vault || !PasswordStore::IsProtected(*written) ? PasswordStore::Read(*written, a_vault ? *a_vault : PasswordStore::Vault{}) : std::nullopt;
			if (!password) {
				values.passwordLost = true;
				note("sPassword was protected on another PC or by another Windows user and can't be read here; it has to be entered again");
			} else if (password->size() <= Protocol::MAX_PASSWORD_LENGTH) {
				values.password = *password;
			} else {
				note("sPassword is longer than " + std::to_string(Protocol::MAX_PASSWORD_LENGTH) + " characters; no password is used");
			}
		}
		if (const auto ask = IniFile::GetValue(a_text, "bAskBeforeJoin")) {
			values.askBeforeJoin = detail::ParseBool(*ask, values.askBeforeJoin);
		}
		if (const auto one = IniFile::GetValue(a_text, "bOneSide")) {
			values.oneSide = detail::ParseBool(*one, values.oneSide);
		}
		if (const auto level = IniFile::GetValue(a_text, "sNpcLevel")) {
			if (const auto rule = SessionLevel::Parse(*level)) {
				values.npcLevel = SessionLevel::Name(*rule);
			} else {
				note("sNpcLevel = " + *level + " is not average, highest, host or own; it is " + values.npcLevel);
			}
		}
		if (const auto key = IniFile::GetValue(a_text, "iKeyMenu")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*key, number) && number <= 255) {
				values.menuKey = number;
			} else {
				note("iKeyMenu = " + *key + " is not a key's number (0 to 255); it is " + std::to_string(values.menuKey));
			}
		}
		if (const auto language = IniFile::GetValue(a_text, "sLanguage")) {
			values.language = *language;
		}
		if (const auto steam = IniFile::GetValue(a_text, "bSteam")) {
			values.steam = detail::ParseBool(*steam, values.steam);
		}
		if (const auto background = IniFile::GetValue(a_text, "bRunInBackground")) {
			values.runInBackground = detail::ParseBool(*background, values.runInBackground);
		}
		if (const auto share = IniFile::GetValue(a_text, "bShareMap")) {
			values.shareMap = detail::ParseBool(*share, values.shareMap);
		}
		if (const auto fire = IniFile::GetValue(a_text, "bFriendlyFire")) {
			values.friendlyFire = detail::ParseBool(*fire, values.friendlyFire);
		}
		if (const auto duels = IniFile::GetValue(a_text, "bDuels")) {
			values.duels = detail::ParseBool(*duels, values.duels);
		}
		if (const auto group = IniFile::GetValue(a_text, "bGroupRestart")) {
			values.groupUp = detail::ParseBool(*group, values.groupUp);
		}
		if (const auto down = IniFile::GetValue(a_text, "iDownSeconds")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*down, number) && number >= Protocol::Rules::MIN_DOWN && number <= Protocol::Rules::MAX_DOWN) {
				values.downSeconds = number;
			} else {
				note("iDownSeconds = " + *down + " is not " + std::to_string(Protocol::Rules::MIN_DOWN) + " to " + std::to_string(Protocol::Rules::MAX_DOWN) + "; it is " +
					 std::to_string(values.downSeconds));
			}
		}
		if (const auto difficulty = IniFile::GetValue(a_text, "sDifficulty")) {
			if (*difficulty == "own" || std::ranges::find(DIFFICULTIES, *difficulty) != DIFFICULTIES.end()) {
				values.difficulty = *difficulty;
			} else {
				note("sDifficulty = " + *difficulty + " is not own, novice, apprentice, adept, expert, master or legendary; it is own");
			}
		}
		if (const auto share = IniFile::GetValue(a_text, "bShareBodyShapes")) {
			values.shareBodyShapes = detail::ParseBool(*share, values.shareBodyShapes);
		}
		if (const auto share = IniFile::GetValue(a_text, "bShareTriggerAreas")) {
			values.shareTriggers = detail::ParseBool(*share, values.shareTriggers);
		}
		// Its name up to 0.11.1. The files of 0.2.0 to 0.3.3 came with it off, before it was tested, and a file kept over an update
		// has that line still: nobody's choice, so it counts for nothing.
		constexpr std::string_view OLD_SHARE_TRIGGERS = "bShareTriggers";  // no setting of today's, so in no menu and not in the ini we ship
		if (const auto old = IniFile::GetValue(a_text, OLD_SHARE_TRIGGERS); old && !detail::ParseBool(*old, true)) {
			note("bShareTriggers = false is an older version's line and is not used any more; to turn shared trigger areas off, set bShareTriggerAreas = false");
		}
		if (const auto write = IniFile::GetValue(a_text, "bWritePuzzles")) {
			values.writePuzzles = detail::ParseBool(*write, values.writePuzzles);
		}
		if (const auto turn = IniFile::GetValue(a_text, "bTurnEnemies")) {
			values.turnEnemies = detail::ParseBool(*turn, values.turnEnemies);
		}
		if (const auto key = IniFile::GetValue(a_text, "iFollowKey")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*key, number) && number <= 255) {
				values.followKey = number;
			} else {
				note("iFollowKey = " + *key + " is not a key's scan code (0 to 255); it is " + std::to_string(values.followKey));
			}
		}
		if (const auto hang = IniFile::GetValue(a_text, "iHangSeconds")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*hang, number) && number <= HANG_SECONDS_MAX) {
				values.hangSeconds = number;
			} else {
				note("iHangSeconds = " + *hang + " is not 0 to " + std::to_string(HANG_SECONDS_MAX) + "; it is " + std::to_string(values.hangSeconds));
			}
		}
		if (const auto dump = IniFile::GetValue(a_text, "bHangDump")) {
			values.hangDump = detail::ParseBool(*dump, values.hangDump);
		}
		if (const auto crash = IniFile::GetValue(a_text, "bCrashReport")) {
			values.crashReport = detail::ParseBool(*crash, values.crashReport);
		}
		if (const auto percent = IniFile::GetValue(a_text, "iCatchUpXp")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*percent, number) && number <= Protocol::MAX_CATCH_UP_XP) {
				values.catchUpXp = static_cast<std::uint8_t>(number);
			} else {
				note("iCatchUpXp = " + *percent + " is not 0 to " + std::to_string(Protocol::MAX_CATCH_UP_XP) + "; it is " + std::to_string(values.catchUpXp));
			}
		}
		if (const auto percent = IniFile::GetValue(a_text, "iShareCombatXp")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*percent, number) && number <= Protocol::MAX_SHARE_COMBAT_XP) {
				values.shareCombatXp = static_cast<std::uint8_t>(number);
			} else {
				note("iShareCombatXp = " + *percent + " is not 0 to " + std::to_string(Protocol::MAX_SHARE_COMBAT_XP) + "; it is " + std::to_string(values.shareCombatXp));
			}
		}
		if (const auto rule = IniFile::GetValue(a_text, "sHouseDefault")) {
			if (*rule == "everyone" || *rule == "owner") {
				values.houseDefault = *rule == "owner" ? Protocol::HouseRule::kOwner : Protocol::HouseRule::kEveryone;
			} else {
				note("sHouseDefault = " + *rule + " is not everyone or owner; it is everyone");
			}
		}
		if (const auto rule = IniFile::GetValue(a_text, "sHouses")) {
			if (const auto it = std::ranges::find(HOUSE_RULES, *rule); it != HOUSE_RULES.end()) {
				values.houses = static_cast<Protocol::HouseRule>(it - HOUSE_RULES.begin());
			} else {
				note("sHouses = " + *rule + " is not session, everyone, chosen or owner; it is session");
			}
		}

		if (const auto key = IniFile::GetValue(a_text, "iBringKey")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*key, number) && number <= 255) {
				values.bringKey = number;
			} else {
				note("iBringKey = " + *key + " is not a key's scan code (0 to 255); it is " + std::to_string(values.bringKey));
			}
		}

		if (const auto key = IniFile::GetValue(a_text, "iChatKey")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*key, number) && number <= 255) {
				values.chatKey = number;
			} else {
				note("iChatKey = " + *key + " is not a key's scan code (0 to 255); it is " + std::to_string(values.chatKey));
			}
		}
		if (const auto key = IniFile::GetValue(a_text, "iPingKey")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*key, number) && number <= 255) {
				values.pingKey = number;
			} else {
				note("iPingKey = " + *key + " is not a key's scan code (0 to 255); it is " + std::to_string(values.pingKey));
			}
		}
		if (const auto show = IniFile::GetValue(a_text, "bShowPings")) {
			values.showPings = detail::ParseBool(*show, values.showPings);
		}
		if (const auto show = IniFile::GetValue(a_text, "bShowWaypoints")) {
			values.showWaypoints = detail::ParseBool(*show, values.showWaypoints);
		}
		if (const auto share = IniFile::GetValue(a_text, "bShareWaypoint")) {
			values.shareWaypoint = detail::ParseBool(*share, values.shareWaypoint);
		}
		if (const auto key = IniFile::GetValue(a_text, "iRestKey")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*key, number) && number <= 255) {
				values.restKey = number;
			} else {
				note("iRestKey = " + *key + " is not a key's scan code (0 to 255); it is " + std::to_string(values.restKey));
			}
		}
		if (const auto agree = IniFile::GetValue(a_text, "bAgreeToRest")) {
			values.agreeToRest = detail::ParseBool(*agree, values.agreeToRest);
		}
		if (const auto fix = IniFile::GetValue(a_text, "bFixTextureLeak")) {
			values.fixTextureLeak = detail::ParseBool(*fix, values.fixTextureLeak);
		}
		if (const auto dev = IniFile::GetValue(a_text, "bDevChannel")) {
			values.devChannel = detail::ParseBool(*dev, values.devChannel);
		}
		if (const auto port = IniFile::GetValue(a_text, "iDevChannelPort")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*port, number) && number >= 1024 && number <= 65535) {
				values.devChannelPort = static_cast<std::uint16_t>(number);
			} else {
				note("iDevChannelPort = " + *port + " is not a port (1024 to 65535); it is " + std::to_string(values.devChannelPort));
			}
		}
		if (const auto guard = IniFile::GetValue(a_text, "sMemoryGuard")) {
			if (const auto mode = PoolRules::ModeOf(*guard)) {
				values.memoryGuard = *mode;
			} else {
				note("sMemoryGuard = " + *guard + " is not off, copy, mark or page; it is " + std::string{ PoolRules::Name(values.memoryGuard) });
			}
		}
		if (const auto size = IniFile::GetValue(a_text, "iMemoryGuardSize")) {
			std::uint32_t number = 0;
			if (detail::ParseNumber(*size, number) && number >= 8 && number <= PoolRules::LARGEST && number % 8 == 0) {
				values.memoryGuardSize = number;
			} else {
				note("iMemoryGuardSize = " + *size + " is not a size of the game's pool (8 to 512, by eights); it is " + std::to_string(values.memoryGuardSize));
			}
		}
		if (const auto level = IniFile::GetValue(a_text, "sLogLevel")) {
			if (*level == "info" || *level == "debug") {
				values.logLevel = *level;
			} else {
				note("sLogLevel = " + *level + " is not info or debug; it is info");
			}
		}
		return values;
	}

	// The host's rules as these settings have them.
	[[nodiscard]] inline Protocol::Rules RulesOf(const Values& a_values)
	{
		const auto at = std::ranges::find(DIFFICULTIES, a_values.difficulty);
		return { .friendlyFire = a_values.friendlyFire,
			.duels = a_values.duels,
			.downSeconds = static_cast<std::uint16_t>(a_values.downSeconds),
			.groupUp = a_values.groupUp,
			.difficulty = at == DIFFICULTIES.end() ? Protocol::Rules::OWN_DIFFICULTY : static_cast<std::uint8_t>(at - DIFFICULTIES.begin()) };
	}

	// What a running game goes by once the file holds a_saved: all of it, but for the settings that are read as the game
	// starts, which stay as they were (a_running).
	[[nodiscard]] inline Values AtRun(const Values& a_saved, const Values& a_running)
	{
		auto values = a_saved;
		values.host = a_running.host;
		values.steam = a_running.steam;
		values.devChannel = a_running.devChannel;
		values.devChannelPort = a_running.devChannelPort;
		values.memoryGuard = a_running.memoryGuard;
		values.memoryGuardSize = a_running.memoryGuardSize;
		return values;
	}
}
