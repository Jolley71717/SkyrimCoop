#include "BugReport.h"

#include "Config.h"
#include "Log.h"
#include "NoticeRules.h"
#include "ReportBundle.h"
#include "ReportScrub.h"
#include "Text.h"
#include "game/LocalPlayer.h"
#include "game/TravelRules.h"
#include "steam/Steam.h"

#include <Windows.h>
#include <ShlObj.h>

#include <chrono>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

// wingdi.h defines ERROR.
#undef ERROR

namespace BugReport
{
	namespace
	{
		std::mutex            namesLock;
		ReportScrub::Known    machine;  // Install's: the user's folders and name, the computer's name
		ReportScrub::Known    seen;     // Note's
		std::size_t           players = 0;
		std::size_t           friends = 0;
		bool                  steamName = false;  // Note was told our own at Steam
		std::string           game;       // Install's: the game's and SKSE's versions
		std::filesystem::path loadOrder;  // Install's: the game's plugins.txt; empty: not found
		std::mutex            writing;    // one report at a time

		// What the HUD is to say (Write runs on any thread; the HUD is the main thread's: Frame shows it), and the last
		// Write's result, for the menu.
		std::mutex                 resultLock;
		std::optional<std::string> notice;
		bool                       noticeLonger = false;  // it is to stay for a while (NoticeRules.h)
		std::optional<Result>      last;

		std::optional<std::chrono::steady_clock::time_point> dataReadyAt;
		bool                                                 startupChecked = false;

		NoticeRules::Repeated longer;  // the main thread's: a notice that is to stay

		constexpr auto STEAM_WAIT = std::chrono::seconds{ 20 };

		void Notify(std::string a_text, bool a_longer = false)
		{
			std::scoped_lock l{ resultLock };
			notice = std::move(a_text);
			noticeLonger = a_longer;
		}

		const Result& Remember(const Result& a_result)
		{
			std::scoped_lock l{ resultLock };
			last = a_result;
			return a_result;
		}

		std::string Convert(std::wstring_view a_text, UINT a_codePage)
		{
			if (a_text.empty()) {
				return {};
			}
			const int size = WideCharToMultiByte(a_codePage, 0, a_text.data(), static_cast<int>(a_text.size()), nullptr, 0, nullptr, nullptr);
			std::string out(size > 0 ? static_cast<std::size_t>(size) : 0, '\0');
			if (size > 0) {
				WideCharToMultiByte(a_codePage, 0, a_text.data(), static_cast<int>(a_text.size()), out.data(), size, nullptr, nullptr);
			}
			return out;
		}

		std::wstring KnownFolder(const KNOWNFOLDERID& a_id)
		{
			PWSTR path = nullptr;
			std::wstring out;
			if (SUCCEEDED(SHGetKnownFolderPath(a_id, 0, nullptr, &path)) && path) {
				out = path;
			}
			CoTaskMemFree(path);
			return out;
		}

		// a_text as UTF-8 (what our log and most others write) and, when it differs, in the system's code page (what
		// a program writing plain char strings logs a non-ASCII user name in).
		void AddBoth(std::vector<ReportScrub::Known::Entry>& a_to, std::wstring_view a_text, std::string_view a_label)
		{
			for (const UINT page : { CP_UTF8, CP_ACP }) {
				auto text = Convert(a_text, page);
				if (!text.empty() && std::ranges::none_of(a_to, [&](const auto& a_entry) { return a_entry.text == text; })) {
					a_to.push_back({ std::move(text), std::string{ a_label } });
				}
			}
		}

		bool Under(std::wstring_view a_path, std::wstring_view a_folder)
		{
			return !a_folder.empty() && a_path.size() >= a_folder.size() &&
			       CompareStringOrdinal(a_path.data(), static_cast<int>(a_folder.size()), a_folder.data(), static_cast<int>(a_folder.size()), TRUE) == CSTR_EQUAL;
		}

		std::string Label(std::string_view a_kind, std::size_t a_index)
		{
			if (a_index < 26) {
				return std::format("<{} {}>", a_kind, static_cast<char>('A' + a_index));
			}
			return std::format("<{} {}>", a_kind, a_index + 1);
		}

		ReportScrub::Known Snapshot()
		{
			std::scoped_lock l{ namesLock };
			auto known = machine;
			known.names.insert(known.names.end(), seen.names.begin(), seen.names.end());
			return known;
		}

		bool KnowsSteamName()
		{
			std::scoped_lock l{ namesLock };
			return steamName;
		}

		std::string_view WhyText(Why a_why)
		{
			switch (a_why) {
			case Why::kAsked:
				return "asked for in the menu";
			case Why::kDev:
				return "asked for by the dev channel";
			case Why::kAfterCrash:
				return "at start-up, for the crash or hang of an earlier launch";
			default:
				return "right after a hang report";
			}
		}
	}

	std::string Version()
	{
		if (const auto plugin = SKSE::PluginDeclaration::GetSingleton()) {
			const auto version = plugin->GetVersion();
			return std::format("{}.{}.{}", version.major(), version.minor(), version.patch());
		}
		return "(version unknown)";
	}

	void Install(std::string_view a_game)
	{
		std::scoped_lock l{ namesLock };
		game = a_game;
		const auto profile = KnownFolder(FOLDERID_Profile);
		// The load order: the game keeps it in %LOCALAPPDATA%\Skyrim Special Edition\plugins.txt. It makes that folder from
		// CSIDL_LOCAL_APPDATA (0x1C) and its window name (1.5.97 +5B7400, ID 35623; 1.7.104 +65DB50), and reads "%sPlugins.txt"
		// there (1.7.104 +1C0550). The GOG build's name has GOG after it; Mod Organizer 2 shows the game its profile's list
		// at the same place.
		if (const auto local = KnownFolder(FOLDERID_LocalAppData); !local.empty()) {
			for (const auto* folder : { L"Skyrim Special Edition", L"Skyrim Special Edition GOG" }) {
				std::error_code ec;
				if (auto path = std::filesystem::path{ local } / folder / L"plugins.txt"; std::filesystem::is_regular_file(path, ec)) {
					loadOrder = std::move(path);
					break;
				}
			}
		}
		AddBoth(machine.paths, profile, "%USERPROFILE%");
		// Documents, OneDrive and the like moved off the profile (another drive, a folder named after the user).
		wchar_t env[MAX_PATH]{};
		if (const auto n = GetEnvironmentVariableW(L"USERPROFILE", env, MAX_PATH); n > 0 && n < MAX_PATH && !Under(env, profile)) {
			AddBoth(machine.paths, env, "%USERPROFILE%");
		}
		for (const auto& [folder, label] : { std::pair{ KnownFolder(FOLDERID_Documents), "%DOCUMENTS%" }, std::pair{ KnownFolder(FOLDERID_LocalAppData), "%LOCALAPPDATA%" },
				 std::pair{ KnownFolder(FOLDERID_RoamingAppData), "%APPDATA%" } }) {
			if (!folder.empty() && !Under(folder, profile)) {
				AddBoth(machine.paths, folder, label);
			}
		}
		wchar_t name[256]{};
		if (DWORD size = 256; GetUserNameW(name, &size) && name[0] != L'\0') {
			if (!ReportScrub::IsCommonUserName(Convert(name, CP_UTF8))) {
				AddBoth(machine.names, name, "%USERNAME%");
			}
		}
		wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
		if (DWORD size = MAX_COMPUTERNAME_LENGTH + 1; GetComputerNameW(computer, &size) && computer[0] != L'\0') {
			AddBoth(machine.names, computer, "%COMPUTERNAME%");
		}
		logs::info("Bug report: the menu's About page writes one (SkyrimCoop-report-<date>_<time>.txt next to this log); {} folder(s) and {} name(s) of this PC are taken out of it; the load order is {}",
			machine.paths.size(), machine.names.size(), loadOrder.empty() ? "not found (no plugins.txt)" : "in it");
	}

	void Note(std::string_view a_name, Name a_kind, std::string_view a_alsoAs)
	{
		// Trimmed; a one-letter name is left alone (it would take that letter out wherever it stands as a word), and so
		// is "Player 3" (the log's own "player 3" is no one's name).
		const auto usable = [](std::string_view a_text) -> std::optional<std::string_view> {
			while (!a_text.empty() && (a_text.front() == ' ' || a_text.front() == '\t')) {
				a_text.remove_prefix(1);
			}
			while (!a_text.empty() && (a_text.back() == ' ' || a_text.back() == '\t')) {
				a_text.remove_suffix(1);
			}
			if (a_text.size() < 2 || ReportScrub::IsNumberedPlayer(a_text)) {
				return std::nullopt;
			}
			return a_text;
		};
		std::vector<std::string_view> texts;
		for (const auto text : { a_name, a_alsoAs }) {
			if (const auto kept = usable(text); kept && std::ranges::find(texts, *kept) == texts.end()) {
				texts.push_back(*kept);
			}
		}
		std::scoped_lock l{ namesLock };
		steamName |= a_kind == Name::kOwnSteam && !texts.empty();  // one it can't take out is as good as unknown
		std::erase_if(texts, [&](std::string_view a_text) { return std::ranges::any_of(seen.names, [&](const auto& a_entry) { return a_entry.text == a_text; }); });
		if (texts.empty()) {
			return;
		}
		std::string label;
		switch (a_kind) {
		case Name::kOwn:
		case Name::kOwnSteam:
			label = std::string{ ReportScrub::YOU };
			break;
		case Name::kPlayer:
			label = Label("player", players++);
			break;
		case Name::kFriend:
			label = Label("friend", friends++);
			break;
		}
		for (const auto text : texts) {
			seen.names.push_back({ std::string{ text }, label });
		}
	}

	Result Write(Why a_why)
	{
		Result          result;
		std::unique_lock lock{ writing, std::try_to_lock };
		if (!lock.owns_lock()) {
			result.error = "busy: another one is being written";
			return result;
		}
		const auto& log = Log::Path();
		if (log.empty()) {
			result.error = "the log's folder is unknown";
			logs::warn("Bug report: not written: {}", result.error);
			Notify(Text::Get("report.failed"));
			return Remember(result);
		}
		Log::Flush();  // the log's last lines are in the report too
		// Asked before the names are read, never after: Steam may give the name in between on the main thread, and then the
		// log it stands in would go in with it.
		const bool steamNameKnown = KnowsSteamName();
		const auto known = Snapshot();
		SYSTEMTIME time{};
		GetLocalTime(&time);
		const ReportBundle::Facts facts{
			.version = BugReport::Version(),
			.time = std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond),
			.why = std::string{ WhyText(a_why) },
			.game = game,
			.ownSteamName = steamNameKnown,
		};
		const auto stamp = std::format("{:04}-{:02}-{:02}_{:02}-{:02}-{:02}", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
		ReportBundle::Written written;
		try {
			written = ReportBundle::Write(log.parent_path(), Convert(log.filename().wstring(), CP_UTF8), stamp, facts, known, loadOrder);
		} catch (const std::exception& e) {
			written.error = e.what();
		}
		if (written.path.empty()) {
			result.error = ReportScrub::Line(written.error, known);
			logs::warn("Bug report: not written ({}): {}", WhyText(a_why), result.error);
			Notify(Text::Get("report.failed"));
			return Remember(result);
		}
		result.written = true;
		result.file = Convert(written.path.filename().wstring(), CP_UTF8);
		result.shown = ReportScrub::Line(Convert(written.path.wstring(), CP_UTF8), known);
		logs::info("Bug report: wrote {} ({})", result.shown, WhyText(a_why));
		const bool afterProblem = a_why == Why::kAfterCrash || a_why == Why::kHang;
		if (afterProblem) {
			// Its name is on the menu's About page and in the log: with it the HUD's one line is too small to read.
			const auto key = Config::Get().menuKey;
			Notify(Text::Format("report.after_problem", { { "key", key == 0 ? std::string{} : std::format(" ({})", TravelRules::KeyName(key)) } }), true);
		} else {
			Notify(Text::Format("report.written", { { "file", result.file } }));
		}
		return Remember(result);
	}

	void OnDataReady()
	{
		dataReadyAt = std::chrono::steady_clock::now();
	}

	void WriteSoon(Why a_why)
	{
		try {
			std::thread{ [a_why] {
				try {
					Write(a_why);
				} catch (const std::exception& e) {
					logs::error("Bug report: {}", e.what());
				}
			} }.detach();
		} catch (const std::exception& e) {
			logs::error("Bug report: couldn't start writing one ({})", e.what());
		}
	}

	std::optional<Result> Last()
	{
		std::scoped_lock l{ resultLock };
		return last;
	}

	void Seen() { longer.Seen(); }

	void Frame()
	{
		// What a write on another thread has to say, on the HUD (the main thread's).
		std::optional<std::string>    say;
		bool                          sayLonger = false;
		{
			std::scoped_lock l{ resultLock };
			say.swap(notice);
			sayLonger = noticeLonger;
		}
		if (say && sayLonger) {
			longer.Start(*say);
		} else if (say) {
			RE::SendHUDMessage::ShowHUDMessage(say->c_str());
		}
		if (longer.ToSay() != 0) {
			const auto ui = RE::UI::GetSingleton();
			if (ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME)) {
				longer.Left();
			}
			const bool readable = ui && LocalPlayer::InWorld() && !ui->GameIsPaused() && ui->IsMenuOpen(RE::HUDMenu::MENU_NAME) && !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
			const bool first = !longer.Said();
			if (const auto text = longer.Next(std::chrono::steady_clock::now(), readable)) {
				RE::SendHUDMessage::ShowHUDMessage(text->c_str(), nullptr, false);  // false: the same text again within 5 s
				if (first) {
					logs::info("Bug report: the HUD says so now, and {} times more unless the player looks at the reports", longer.ToSay());
				}
			}
		}
		if (startupChecked || !dataReadyAt) {
			return;
		}
		// Our own Steam name goes into the report's scrub: wait for Steam a little (Steam.cpp notes it once it is up), unless it is turned off (a crash
		// logger's log is then left out of the report: it may hold that name).
		if (Config::Get().steam && !Steam::Available() && std::chrono::steady_clock::now() - *dataReadyAt < STEAM_WAIT) {
			return;
		}
		startupChecked = true;
		const auto& log = Log::Path();
		if (log.empty()) {
			return;
		}
		bool due = false;
		try {
			due = ReportBundle::NeedsReport(log.parent_path(), Convert(log.filename().wstring(), CP_UTF8));
		} catch (const std::exception& e) {
			logs::warn("Bug report: couldn't look for an earlier launch's crash ({})", e.what());
		}
		if (!due) {
			return;
		}
		logs::info("Bug report: an earlier launch's crash or hang is in no bug report yet; writing one");
		WriteSoon(Why::kAfterCrash);
	}
}
