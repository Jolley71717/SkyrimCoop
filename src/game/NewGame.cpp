#include "game/NewGame.h"

#include "Text.h"
#include "game/LocalPlayer.h"
#include "game/OpeningRules.h"
#include "game/QuestFlags.h"
#include "game/RoomRules.h"
#include "game/WorldRecord.h"
#include "net/Session.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <ranges>

namespace NewGame
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		// The main menu's "StartNewGame" callback, registered with the menu's FxDelegate (+958690 ID 52049; SE +8A1900): it
		// readies a new world, looks up MQ101 (0003372B) and starts it (EnsureQuestStarted +3D0CB0 ID 25003; SE +370910), as
		// the New button does. It reads no argument. Matched on 1.5.97 by the string it is registered under and its body.
		using StartNewGameFn = void (*)(const void*);

		constexpr RE::FormID OPENING_QUEST = 0x0003372B;  // Skyrim.esm's MQ101

		std::uint32_t       ourId = 0;
		Protocol::Room      room;
		RoomRules::Wants    wants;
		bool                wantStart = false;
		OpeningRules::Watch watch;
		OpeningRules::Facts facts;            // as the last look read them
		int                 saidStage = -1;   // the opening's stage the log last said
		std::uint32_t       starts = 0;       // new games we had the game start
		bool                beginning = false;  // one asked for and not in a world yet
		OpeningRules::Together together;        // the new game we are in was started from the waiting room

		RE::TESQuest* OpeningQuest()
		{
			static RE::TESQuest* const quest = [] {
				const auto data = RE::TESDataHandler::GetSingleton();
				const auto found = data ? data->LookupForm<RE::TESQuest>(OPENING_QUEST, "Skyrim.esm") : nullptr;
				if (!found) {
					logs::warn("NewGame: this load order has no MQ101: the opening is not known here, and a game in it is shared as any other");
				}
				return found;
			}();
			return quest;
		}

		bool AtMainMenu()
		{
			const auto ui = RE::UI::GetSingleton();
			return ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME) && !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) && !LocalPlayer::InWorld();
		}

		const Protocol::RoomMember* Us()
		{
			const auto it = std::ranges::find(room.members, ourId, &Protocol::RoomMember::playerId);
			return it != room.members.end() ? &*it : nullptr;
		}

		bool StartHere(std::string_view a_why)
		{
			if (!AtMainMenu()) {
				logs::warn("NewGame: {}, but our game is not at its main menu: no new game here", a_why);
				Session::Tell(Text::Note{ "room.not_at_menu" });
				return false;
			}
			logs::info("NewGame: {}: our game starts its new game (the main menu's StartNewGame)", a_why);
			++starts;
			beginning = true;
			together.Set(true);
			watch.NewGame(Clock::now());  // in the opening from now: nothing of the new world is shared, nor of the old one heard
			SKSE::GetTaskInterface()->AddUITask([] {
				if (!AtMainMenu()) {
					return;
				}
				static REL::Relocation<StartNewGameFn> start{ REL::RelocationID(51246, 52118) };  // +959160; SE +8A20E0
				start(nullptr);
			});
			return true;
		}
	}

	void Together()
	{
		if (!Session::Now().host) {
			if (std::string why; !Session::Host(why)) {
				logs::warn("NewGame: hosting for a new game together failed: {}", why);
				return;
			}
		}
		wants.Open();
		logs::info("NewGame: the waiting room of a new game together opens");
	}

	void Ready(bool a_ready)
	{
		wants.Ready(a_ready);
	}

	void StartTogether()
	{
		wantStart = true;
	}

	void Begin()
	{
		if (RoomRules::MayBegin(room.started, AtMainMenu(), beginning)) {
			(void)StartHere("a new game of our own, the others' having begun");
		}
	}

	MenuModel::Room Room()
	{
		MenuModel::Room out{ .open = room.open, .started = room.started, .canBegin = RoomRules::MayBegin(room.started, AtMainMenu(), beginning) };
		bool            everyone = true;
		for (const auto& member : room.members) {
			out.members.push_back({ member.name, member.ready, member.host, member.playerId == ourId });
			everyone = everyone && (member.host || member.ready);
		}
		out.canStart = room.open && everyone;
		return out;
	}

	void Welcomed(std::uint32_t a_playerId)
	{
		ourId = a_playerId;
	}

	void HeardRoom(const Protocol::Room& a_room)
	{
		const bool opened = a_room.open && !room.open;
		room = a_room;
		if (opened) {
			logs::info("NewGame: the waiting room of a new game together is open ({} in it)", room.members.size());
		}
		const auto us = Us();
		wants.Heard(room, us && us->ready);
	}

	void HeardStart(const Protocol::RoomStart& a_start)
	{
		if (a_start.run == 0 || !Us()) {
			return;
		}
		wants.Clear();
		wantStart = false;
		(void)StartHere(std::format("the host started new game {}", a_start.run));
	}

	void Frame(const SendFn& a_send)
	{
		if (const auto word = wants.Say(AtMainMenu())) {
			a_send(Protocol::Encode(*word), true);
		}
		if (std::exchange(wantStart, false)) {
			a_send(Protocol::Encode(Protocol::RoomStart{ 0 }), true);
			logs::info("NewGame: we start the new game together");
		}
	}

	Text::Note LostNote()
	{
		const auto key = RoomRules::LostKey(watch.In(), room.open && AtMainMenu());
		if (key == RoomRules::LostKey(false, false)) {
			return {};
		}
		logs::info("NewGame: the host is gone: our player is told {}", key);
		return Text::Note{ key, {}, { { "join", "menu.join" } } };
	}

	void Clear()
	{
		ourId = 0;
		room = {};
		wants.Clear();
		wantStart = false;
		together.Set(beginning);
	}

	void Began()
	{
		together.Set(std::exchange(beginning, false));  // else the main menu's own New
		watch.NewGame(Clock::now());
	}

	void Loading()
	{
		beginning = false;
		watch.Loading();
		WorldRecord::ForgetSaid();
	}

	void Loaded(bool a_worked)
	{
		if (together.Loaded(a_worked, a_worked ? WorldRecord::SaidNumber() : WorldRecord::World())) {
			logs::info("NewGame: {}: the session's world is not its own",
				a_worked ? "the loaded save is of another world than the new game begun together" : "the load failed, and the new game begun together is gone");
		}
	}

	bool Look()
	{
		facts = { .inWorld = LocalPlayer::InWorld(), .mainMenu = AtMainMenu() };
		if (const auto quest = OpeningQuest()) {
			facts.running = QuestFlags::Runs(*quest);
			facts.completed = quest->IsCompleted();
			facts.stage = quest->GetCurrentStageID();
		}
		const auto ui = RE::UI::GetSingleton();
		facts.making = ui && ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME);
		const auto controls = RE::ControlMap::GetSingleton();
		facts.canMove = !controls || controls->IsMovementControlsEnabled();
		const bool was = watch.In();
		const bool now = watch.Step(facts, Clock::now());
		if (facts.inWorld && together.WantsWorld()) {
			together.World(WorldRecord::World());
		}
		if (facts.inWorld && !now) {
			together.Out();
		}
		beginning = beginning && now && !facts.inWorld;
		if (now && facts.inWorld && facts.stage != saidStage) {
			saidStage = facts.stage;
			logs::info("NewGame: the opening is at stage {} (movement {})", facts.stage, facts.canMove ? "on" : "off");
		}
		if (was != now) {
			saidStage = -1;
			logs::info("NewGame: our player is {} the opening (MQ101 running={} completed={} stage {}, movement {}, {})", now ? "in" : "out of", facts.running ? 1 : 0,
				facts.completed ? 1 : 0, facts.stage, facts.canMove ? "on" : "off", facts.inWorld ? "in the world" : facts.mainMenu ? "at the main menu" : "loading");
		}
		return now;
	}

	bool InOpening()
	{
		return watch.In();
	}

	std::uint16_t Stage()
	{
		return facts.stage;
	}

	bool PlayedTogether()
	{
		return OpeningRules::JoinsSession(watch, together);
	}

	std::string Command(std::string_view a_args)
	{
		std::vector<std::string_view> words;
		for (const auto part : std::views::split(a_args, ' ')) {
			if (const std::string_view word{ part.begin(), part.end() }; !word.empty()) {
				words.push_back(word);
			}
		}
		const auto is = [&](std::size_t a_index, std::string_view a_word) { return a_index < words.size() && words[a_index] == a_word; };
		const auto ui = RE::UI::GetSingleton();
		if (is(0, "together")) {
			Together();
			return "opening";
		}
		if (is(0, "ready")) {
			Ready(!is(1, "off"));
			return "said";
		}
		if (is(0, "start")) {
			StartTogether();
			return "said";
		}
		if (is(0, "begin")) {
			Begin();
			return beginning ? "beginning" : "not now";
		}
		if (is(0, "racemenu") && is(1, "close")) {
			if (!ui || !ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME)) {
				return "not open";
			}
			if (const auto queue = RE::UIMessageQueue::GetSingleton()) {
				queue->AddMessage(RE::RaceSexMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide, nullptr);
			}
			return "closing";
		}
		std::size_t ready = 0;
		for (const auto& member : room.members) {
			ready += member.ready ? 1 : 0;
		}
		return std::format("room={} members={} ready={} run={} starts={} beginning={} opening={} running={} completed={} stage={} canMove={} inWorld={} mainMenu={} racemenu={}",
			room.open ? "open" : room.started ? "started" : "closed", room.members.size(), ready, room.run, starts, beginning ? 1 : 0, watch.In() ? 1 : 0, facts.running ? 1 : 0,
			facts.completed ? 1 : 0, facts.stage, facts.canMove ? 1 : 0, facts.inWorld ? 1 : 0, facts.mainMenu ? 1 : 0, ui && ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME) ? 1 : 0);
	}
}
