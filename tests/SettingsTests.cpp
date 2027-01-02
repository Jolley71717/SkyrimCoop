#include "Test.h"

#include "RuntimeSupport.h"
#include "Settings.h"
#include "SourceTree.h"

#include <string>
#include <vector>

// The reading of SkyrimCoop.ini (src/Settings.h) and the game version rule (src/RuntimeSupport.h).

TEST("settings: an empty file gives the defaults")
{
	std::vector<std::string> notes;
	const auto               values = Settings::Parse("", &notes);
	CHECK(values == Settings::Values{});
	CHECK(notes.empty());
	CHECK(values.playerName == "character");
	CHECK(!values.host);
	CHECK(values.transport == "auto");
	CHECK(values.port == Protocol::DEFAULT_PORT);
	CHECK(values.maxPlayers == 4);
	CHECK(values.steam);
	CHECK(values.logLevel == "info");
}

TEST("settings: every key is read, with comments, blank lines and either line ending around it")
{
	const std::string text =
		"# SkyrimCoop settings\r\n"
		"\r\n"
		"sPlayerName = Lydia\r\n"
		"; a comment\r\n"
		"bHost = true\n"
		"sTransport=enet\n"
		"  sServerAddress =  host.example:7781  \n"
		"iPort = 7781\n"
		"iMaxPlayers = 8\n"
		"sPassword = sweetroll\n"
		"bAskBeforeJoin = true\n"
		"bOneSide = false\n"
		"bSteam = false\n"
		"sLanguage = pt-br\n"
		"sLogLevel = debug\n"
		"bRunInBackground = false\n"
		"bShareMap = false\n"
		"bShareBodyShapes = false\n"
		"bFixTextureLeak = false\n"
		"iFollowKey = 34\n"
		"iCatchUpXp = 25\n"
		"iShareCombatXp = 50\n"
		"iChatKey = 20\n"
		"iPingKey = 48\n"
		"bShowPings = false\n"
		"bShowWaypoints = false\n"
		"bShareWaypoint = false\n"
		"iRestKey = 0\n"
		"bAgreeToRest = true\n"
		"bDevChannel = true\n"
		"iKeyMenu = 0\n"
		"iDevChannelPort = 7795\n";
	std::vector<std::string> notes;
	const auto               values = Settings::Parse(text, &notes);
	CHECK(notes.empty());
	CHECK(values.playerName == "Lydia");
	CHECK(values.host);
	CHECK(values.transport == "enet");
	CHECK(values.serverAddress == "host.example:7781");
	CHECK(values.port == 7781);
	CHECK(values.maxPlayers == 8);
	CHECK(values.password == "sweetroll");
	CHECK(values.askBeforeJoin);
	CHECK(!values.oneSide);
	CHECK(Settings::Parse("").oneSide);
	CHECK(!Settings::Parse("").askBeforeJoin);  // off unless the host turns it on
	CHECK(!values.steam);
	CHECK(values.language == "pt-br");
	CHECK(values.logLevel == "debug");
	CHECK(!values.runInBackground);
	CHECK(values.devChannel);
	CHECK(values.devChannelPort == 7795);
	CHECK(values.menuKey == 0);
	CHECK(Settings::Parse("").runInBackground);  // on unless the player turns it off
	CHECK(!values.shareMap);
	CHECK(!values.shareBodyShapes);
	CHECK(Settings::Parse("").shareBodyShapes);
	CHECK(values.followKey == 34u);
	CHECK(values.catchUpXp == 25);
	CHECK(values.shareCombatXp == 50);
	CHECK(Settings::Parse("").catchUpXp == 10);  // on unless the host turns it off
	CHECK(Settings::Parse("").shareCombatXp == 0);  // off unless the host shares it
	CHECK(Settings::Parse("iCatchUpXp = 0").catchUpXp == 0);
	CHECK(Settings::Parse("").followKey == 0x41u);  // F7
	CHECK(Settings::Parse("iFollowKey = 0").followKey == 0u);
	CHECK(Settings::Parse("iFollowKey = 300").followKey == 0x41u);
	CHECK(values.chatKey == 20u);
	CHECK(Settings::Parse("").chatKey == 0x15u);  // Y
	CHECK(Settings::Parse("iChatKey = 0").chatKey == 0u);
	CHECK(Settings::Parse("iChatKey = 300").chatKey == 0x15u);
	CHECK(values.pingKey == 48u);
	CHECK(Settings::Parse("").pingKey == 0x2Fu);  // V
	CHECK(Settings::Parse("iPingKey = 0").pingKey == 0u);
	CHECK(Settings::Parse("iPingKey = 300").pingKey == 0x2Fu);
	CHECK(!values.showPings);
	CHECK(!values.showWaypoints);
	CHECK(!values.shareWaypoint);
	CHECK(Settings::Parse("").shareWaypoint);  // on unless the player turns it off
	CHECK(!Settings::Parse("bShareWaypoint = 0").shareWaypoint);
	CHECK(Settings::Parse("").showPings);  // both on unless the player turns them off
	CHECK(Settings::Parse("").showWaypoints);
	CHECK(values.restKey == 0u);
	CHECK(Settings::Parse("").restKey == 0x40u);  // F6
	CHECK(Settings::Parse("iRestKey = 300").restKey == 0x40u);
	CHECK(values.agreeToRest);
	CHECK(!Settings::Parse("").agreeToRest);  // always asked unless the player says otherwise
	CHECK(!values.fixTextureLeak);
	CHECK(Settings::Parse("").fixTextureLeak);  // on unless the player turns it off
	CHECK(Settings::Parse("").shareMap);  // on unless the player turns it off
}

TEST("settings: the host's rules, as the ini names them and as they are sent")
{
	std::vector<std::string> notes;
	CHECK((Settings::RulesOf(Settings::Values{}) == Protocol::Rules{}));  // the defaults change nothing
	const auto values = Settings::Parse("bFriendlyFire = true\nbDuels = true\niDownSeconds = 90\nsDifficulty = legendary\n", &notes);
	CHECK(notes.empty());
	CHECK((Settings::RulesOf(values) == Protocol::Rules{ .friendlyFire = true, .duels = true, .downSeconds = 90, .difficulty = 5 }));
	CHECK(Settings::RulesOf(Settings::Parse("sDifficulty = novice")).difficulty == 0);
	CHECK(!Settings::RulesOf(Settings::Parse("bGroupRestart = false")).groupUp);
	const auto wrong = Settings::Parse("iDownSeconds = 5\nsDifficulty = survival\n", &notes);
	CHECK(notes.size() == 2u);
	CHECK((Settings::RulesOf(wrong) == Protocol::Rules{}));
}

TEST("settings: a value that can't be used keeps the default and is said, without the password")
{
	const std::string text =
		"sTransport = carrier pigeon\n"
		"iPort = 70000\n"
		"iMaxPlayers = 1\n"
		"sPassword = " + std::string(Protocol::MAX_PASSWORD_LENGTH + 1, 'x') + "\n"
		"iCatchUpXp = 101\n"
		"iShareCombatXp = half\n"
		"sLogLevel = loud\n"
		"bHost = maybe\n";
	std::vector<std::string> notes;
	const auto               values = Settings::Parse(text, &notes);
	CHECK(values == Settings::Values{});
	REQUIRE(notes.size() == 7);
	CHECK(notes[0] == "sTransport = carrier pigeon is not auto, steam or enet; it is auto");
	CHECK(notes[1] == "iPort = 70000 is not a port (1 to 65535); it is 7780");
	CHECK(notes[2] == "iMaxPlayers = 1 is not 2 to 16; it is 4");
	CHECK(notes[3] == "sPassword is longer than 64 characters; no password is used");
	CHECK(notes[4] == "iCatchUpXp = 101 is not 0 to 100; it is 10");
	CHECK(notes[5] == "iShareCombatXp = half is not 0 to 100; it is 0");
	CHECK(notes[6] == "sLogLevel = loud is not info or debug; it is info");
	for (const auto& note : notes) {
		CHECK(note.find("xxxx") == std::string::npos);
	}
}

TEST("settings: the trigger areas' old line, off in the files of 0.2.0 to 0.3.3, turns nothing off and is said")
{
	std::vector<std::string> notes;
	CHECK(Settings::Parse("bShareTriggers = false\r\n", &notes).shareTriggers);
	CHECK(notes.size() == 1 && notes[0].contains("bShareTriggerAreas = false"));
	notes.clear();
	CHECK(Settings::Parse("bShareTriggers = true\n", &notes).shareTriggers);
	CHECK(notes.empty());
	// The new name is the player's own word, whatever the old line says.
	CHECK(!Settings::Parse("bShareTriggers = true\nbShareTriggerAreas = false\n", &notes).shareTriggers);
	CHECK(notes.empty());
}

TEST("settings: numbers with anything after them are not numbers")
{
	CHECK(Settings::Parse("iPort = 7781x\n").port == Protocol::DEFAULT_PORT);
	CHECK(Settings::Parse("iPort = -1\n").port == Protocol::DEFAULT_PORT);
	CHECK(Settings::Parse("iPort = 0\n").port == Protocol::DEFAULT_PORT);
	CHECK(Settings::Parse("iPort = 65535\n").port == 65535);
	CHECK(Settings::Parse("iMaxPlayers = 17\n").maxPlayers == 4);
	CHECK(Settings::Parse("iMaxPlayers = 10\n").maxPlayers == 10);
	CHECK(Settings::Parse("iMaxPlayers = 16\n").maxPlayers == 16);
	CHECK(Settings::Parse("iMaxPlayers = 2\n").maxPlayers == 2);
}

TEST("settings: a long player name is cut at the protocol's limit, and an empty one stays empty")
{
	const auto values = Settings::Parse("sPlayerName = " + std::string(300, 'a') + "\n");
	CHECK(values.playerName.size() == Protocol::MAX_NAME_LENGTH);
	// Empty means "my Steam name" (NameChoice.h).
	CHECK(Settings::Parse("sPlayerName =\n").playerName.empty());
}


TEST("runtime support: 1.7.104 is the tested build, the rest of the Anniversary line warns, 1.5.97 loads as the Special Edition, other 1.5 builds are refused")
{
	using RuntimeSupport::Judge;
	using RuntimeSupport::Verdict;
	// Skyrim VR reports 1.4.15.
	CHECK(Judge(1, 4, 15) == Verdict::kRefused);
	CHECK(Judge(1, 5, 80) == Verdict::kRefused);
	CHECK(Judge(1, 5, 39) == Verdict::kRefused);
	CHECK(Judge(1, 5, 97) == Verdict::kSpecialEdition);
	CHECK(Judge(1, 5, 98) == Verdict::kRefused);
	CHECK(Judge(1, 6, 316) == Verdict::kRefused);
	CHECK(Judge(0, 9, 9999) == Verdict::kRefused);
	CHECK(Judge(1, 6, 317) == Verdict::kOlder);
	CHECK(Judge(1, 6, 640) == Verdict::kOlder);
	CHECK(Judge(1, 6, 1170) == Verdict::kOlder);
	CHECK(Judge(1, 7, 99) == Verdict::kOlder);
	CHECK(Judge(1, 7, 104) == Verdict::kSupported);
	CHECK(Judge(1, 7, 105) == Verdict::kNewer);
	CHECK(Judge(1, 8, 0) == Verdict::kNewer);
	CHECK(Judge(2, 0, 0) == Verdict::kNewer);
}

TEST("settings: the memory guard's mode and size, and what is none")
{
	const auto defaults = Settings::Parse("");
	CHECK(defaults.memoryGuard == PoolRules::Mode::kCopy);  // which counts for nothing without the developer channel
	CHECK(defaults.memoryGuardSize == 176);
	const auto page = Settings::Parse("sMemoryGuard = page\niMemoryGuardSize = 64\n");
	CHECK(page.memoryGuard == PoolRules::Mode::kPage);
	CHECK(page.memoryGuardSize == 64);
	std::vector<std::string> notes;
	const auto               wrong = Settings::Parse("sMemoryGuard = yes\niMemoryGuardSize = 100\n", &notes);
	CHECK(wrong.memoryGuard == PoolRules::Mode::kCopy);
	CHECK(wrong.memoryGuardSize == 176);
	CHECK(notes.size() == 2);
	CHECK(Settings::AtRun(page, defaults).memoryGuard == PoolRules::Mode::kCopy);  // read as the game starts
}

TEST("settings: the developer channel is off by default, on its own port, and refuses ports below 1024")
{
	const auto defaults = Settings::Parse("");
	CHECK(!defaults.devChannel);
	CHECK(defaults.devChannelPort == 7791);
	CHECK(defaults.devChannelPort != 7790);  // F4Multiplayer's: the rig's tools for the two games never cross

	std::vector<std::string> notes;
	const auto               values = Settings::Parse("bDevChannel = 1\niDevChannelPort = 80\n", &notes);
	CHECK(values.devChannel);
	CHECK(values.devChannelPort == 7791);
	REQUIRE(notes.size() == 1);
	CHECK(notes[0] == "iDevChannelPort = 80 is not a port (1024 to 65535); it is 7791");
}

TEST("settings: the hang watch and the crash report are on by default, with no dump, and an hour is the longest limit")
{
	const auto defaults = Settings::Parse("");
	CHECK(defaults.hangSeconds == 15u);
	CHECK(!defaults.hangDump);
	CHECK(defaults.crashReport);

	std::vector<std::string> notes;
	const auto               values = Settings::Parse("iHangSeconds = 0\nbHangDump = true\nbCrashReport = false\n", &notes);
	CHECK(values.hangSeconds == 0u);
	CHECK(values.hangDump);
	CHECK(!values.crashReport);
	CHECK(notes.empty());
	CHECK(Settings::Parse("iHangSeconds = 3600").hangSeconds == 3600u);
	CHECK(Settings::Parse("iHangSeconds = 3601", &notes).hangSeconds == 15u);
	REQUIRE(notes.size() == 1);
	CHECK(notes[0] == "iHangSeconds = 3601 is not 0 to 3600; it is 15");

	// The release's SkyrimCoop.ini says them as their defaults.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto shipped = Settings::Parse(SourceTree::Read(*root / "dist" / "SkyrimCoop.ini"));
	CHECK(shipped.hangSeconds == defaults.hangSeconds);
	CHECK(shipped.hangDump == defaults.hangDump);
	CHECK(shipped.crashReport == defaults.crashReport);
	const auto ini = SourceTree::Read(*root / "dist" / "SkyrimCoop.ini");
	for (const auto* key : { "iHangSeconds", "bHangDump", "bCrashReport" }) {
		CHECK(ini.find(key) != std::string::npos);
	}
}
