#pragma once

#include <optional>
#include <string>
#include <string_view>

// The bug report a player attaches to a GitHub issue (ReportBundle.h says what it holds and why it is one text file;
// ReportScrub.h what is taken out). Written:
//   - on demand: the menu's About page ("Write a bug report") and the dev channel's `report`;
//   - right after a hang report, on the hang watch's thread (the game is frozen, not broken: files and the heap work);
//   - after a crash at the next launch, once Steam is up (Frame): the crash filter runs on a thread whose heap and
//     locks the crash may have broken, so it writes only its own short report, and a crash logger writes its log after
//     ours. A game that won't start at all has dist/SkyrimCoop-report.ps1 instead.
// Each write logs where the file is (the user's folder as %USERPROFILE%) and says so on the HUD (at the next frame).
namespace BugReport
{
	// The plugin's version ("0.4.0").
	[[nodiscard]] std::string Version();

	// At plugin load, after the log is open: the Windows user's name, folders and the computer's name, and where the
	// load order is, read now and kept (a hang may hold the locks that reading them takes). a_game: the game's and
	// SKSE's versions, for the report's first lines ("1.7.104, SKSE 2.3.1").
	void Install(std::string_view a_game);

	// A name seen this launch, to be taken out of the report: ours (shown as <you>), a session player's (<player A>,
	// <player B>, ... in the order seen) or a Steam friend's (<friend A>, ...). Kept in memory only. Any thread.
	enum class Name
	{
		kOwn,
		kOwnSteam,  // ours at Steam: shown as <you> too. Until it is said, a crash logger's log stays out of the report (ReportBundle::Facts)
		kPlayer,
		kFriend,
	};
	// a_alsoAs: the same person's name written another way (as the server cleaned it), given the same label. "Player 3",
	// what a nameless player is called, is no name and is left alone.
	void Note(std::string_view a_name, Name a_kind, std::string_view a_alsoAs = {});

	enum class Why
	{
		kAsked,       // the menu's button
		kDev,         // the dev channel
		kAfterCrash,  // at start-up, for a crash or hang of an earlier launch that has no report yet
		kHang,        // the hang watch, right after its report
	};

	struct Result
	{
		bool        written = false;
		std::string file;   // the report's file name
		std::string shown;  // its path as logged, %USERPROFILE% for the user's folder
		std::string error;  // why it wasn't written
	};

	// Writes the report now and says so in the log and on the HUD. Any thread; one at a time (a second at the same
	// moment is refused: "busy").
	Result Write(Why a_why);

	// Write on a thread of its own, for the main thread (reading and scrubbing the files takes a moment).
	void WriteSoon(Why a_why);

	// The last Write's result (none yet: nothing), for the menu's About page. Any thread.
	[[nodiscard]] std::optional<Result> Last();

	// Main thread: the player looks at the menu's page of the reports. What the HUD repeats of a crash ends with it.
	void Seen();

	// The game's data is loaded (SKSE's kDataLoaded).
	void OnDataReady();

	// Main thread, every frame: shows what a write had to say on the HUD; and once, when Steam is up or 20 s after the data was ready, writes the report a crash or
	// hang of an earlier launch left without one (ReportBundle::NeedsReport), on a thread of its own.
	void Frame();
}
