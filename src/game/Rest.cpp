#include "game/Rest.h"

#include "ActionLog.h"
#include "Config.h"
#include "DevLine.h"
#include "Text.h"
#include "game/LocalPlayer.h"
#include "game/Menu.h"
#include "game/RemotePlayers.h"
#include "game/RestRules.h"
#include "game/TravelRules.h"
#include "game/WorldClock.h"

#include <atomic>
#include <deque>
#include <format>
#include <mutex>

namespace Rest
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using RestRules::Block;
		using RestRules::Gate;
		using RestRules::State;
		using RestRules::Word;
		using Do = Protocol::RestDo;

		constexpr auto OPEN_MENU_WITHIN = 5s;  // our own menu, once the game's has gone
		constexpr auto KNOWN_FOR = 30s;        // after agreed hours, a jump of the clock is them

		std::atomic<bool>                      pressed{ false };  // the rest key, since the last frame
		bool                                   installed = false;
		std::uint32_t                          ourId = 0;
		std::size_t                            others = 0;
		std::optional<State>                   state;  // the ask as last heard, over or not
		Clock::time_point                      heardAt{};
		std::vector<std::vector<std::uint8_t>> outbox;  // what the menu's rows asked for, sent on the next frame
		std::deque<RestRules::Notice>          notices;  // not shown yet: the player could not see them
		RestRules::SelfSayer                   self;
		std::uint32_t                          agreedSelf = 0;  // the ask bAgreeToRest answered
		std::uint32_t                          openSaid = 0;    // the ask said to be agreed by all

		// Our own Sleep/Wait menu.
		bool                                   open = false;
		Gate                                   gate = Gate::kAlone;  // as it was let up
		double                                 openDays = 0.0;       // the day count then
		RestRules::OwnMenu                     own;
		std::uint32_t                          done = 0;             // the ask we have rested by
		RestRules::Shutter                     shutter;
		bool                                   waitSaid = false;     // told why it was shut as they chose the hours
		std::optional<Clock::time_point>       menuUntil;            // our menu is to come up, until then
		std::atomic<bool>                      startHeard{ false };  // the game's own events, since the last frame: a sleep or wait began
		std::atomic<bool>                      stopHeard{ false };   // ... and is over

		// The sleep or wait our player tried before all had agreed.
		RestRules::Reopen                      reopen;
		RE::ObjectRefHandle                    triedBed;
		std::optional<Clock::time_point>       reopening;  // it is to be up again by then
		std::mutex                             bedLock;    // the activation's thread writes these two
		RE::ObjectRefHandle                    bed;        // the bed our player activated last
		Clock::time_point                      bedAt{};

		// The clock.
		RestRules::Passing                     passing;
		RestRules::Hold                        hold;
		std::optional<State>                   toPass;   // hours our game, the clock's owner, is to move by
		bool                                   passingOn = false;
		bool                                   loaded = false;

		std::uint64_t                          shut = 0;
		std::uint64_t                          rests = 0;
		std::uint64_t                          takenBack = 0;
		std::uint64_t                          reopened = 0;

		std::string NameOf(std::uint32_t a_playerId)
		{
			for (const auto& friendOf : RemotePlayers::Friends()) {
				if (friendOf.id == a_playerId) {
					return friendOf.name;
				}
			}
			return Text::Get("talk.another");
		}

		class KeySink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				const auto key = Config::Get().restKey;
				for (auto event = a_event ? *a_event : nullptr; key != 0 && event; event = event->next) {
					if (event->GetEventType() != RE::INPUT_EVENT_TYPE::kButton || event->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
						continue;
					}
					const auto button = event->AsButtonEvent();
					if (button && button->GetIDCode() == key && button->IsDown()) {
						pressed = true;
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// The game's own word that a sleep or wait begins (sent as its OK is taken, before the first hour) and is over (after the
		// last one). CommonLib declares the start events and does not say what is in them: that they come is all that is read.
		template <class T, std::atomic<bool>& HEARD>
		class HoursSink final : public RE::BSTEventSink<T>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const T*, RE::BSTEventSource<T>*) override
			{
				HEARD = true;
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class BedSink final : public RE::BSTEventSink<RE::TESActivateEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override
			{
				if (!a_event || !a_event->objectActivated || !a_event->actionRef || !a_event->actionRef->IsPlayerRef()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto base = a_event->objectActivated->GetBaseObject();
				const auto furniture = base ? base->As<RE::TESFurniture>() : nullptr;
				if (furniture && furniture->furnFlags.all(RE::TESFurniture::ActiveMarker::kCanSleep)) {
					std::lock_guard guard{ bedLock };
					bed = a_event->objectActivated->GetHandle();
					bedAt = Clock::now();
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		RestRules::Place Here()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return {};
			}
			const auto world = player->GetWorldspace();
			const auto cell = player->GetParentCell();
			const auto at = player->GetPosition();
			return { world ? world->GetFormID() : cell ? cell->GetFormID() : 0, at.x, at.y, at.z };
		}

		bool SleepWaitOpen()
		{
			const auto ui = RE::UI::GetSingleton();
			return ui && ui->IsMenuOpen(RE::SleepWaitMenu::MENU_NAME);
		}

		Block ReadBlock()
		{
			const auto       player = RE::PlayerCharacter::GetSingleton();
			const auto       ui = RE::UI::GetSingleton();
			const auto       controls = RE::ControlMap::GetSingleton();
			RestRules::Facts facts;
			facts.world = player && ui && LocalPlayer::InWorld() && !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
			if (!facts.world) {
				return RestRules::BlockOf(facts);
			}
			const auto life = player->AsActorState();
			facts.down = player->IsDead() || (life && life->IsBleedingOut());
			facts.fight = player->IsInCombat();
			facts.talk = ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME);
			facts.menu = !SleepWaitOpen() && (ui->GameIsPaused() || (controls && !controls->IsMovementControlsEnabled()));
			return RestRules::BlockOf(facts);
		}

		// Whether the game's scripts run: no pausing menu, no loading screen.
		bool GameRuns()
		{
			const auto ui = RE::UI::GetSingleton();
			return ui && LocalPlayer::InWorld() && !ui->GameIsPaused() && !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		void Tell(RestRules::Notice a_notice)
		{
			if (notices.size() >= 4) {
				notices.pop_front();
			}
			notices.push_back(a_notice);
		}

		// Shown once the player can see them; one about an ask that is over by then is left out.
		void ShowNotices(Block a_block)
		{
			while (RestRules::Sees(a_block) && !notices.empty()) {
				const auto notice = notices.front();
				notices.pop_front();
				if (notice.ask != 0 && !(RestRules::Stands(state) && state->ask == notice.ask)) {
					continue;
				}
				RE::SendHUDMessage::ShowHUDMessage(RestRules::Said(notice, NameOf, TravelRules::KeyName(Config::Get().restKey)).c_str());
			}
		}

		void HideSleepWait()
		{
			if (const auto queue = RE::UIMessageQueue::GetSingleton()) {
				queue->AddMessage(RE::SleepWaitMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide, nullptr);
			}
		}

		// The menu that just came up is to be shut: what our player was about to do is kept, to be opened again once all agreed.
		void KeepTried(Clock::time_point a_now)
		{
			const auto ui = RE::UI::GetSingleton();
			const auto menu = ui ? ui->GetMenu<RE::SleepWaitMenu>() : nullptr;
			if (!menu) {
				return;
			}
			if (!menu->GetRuntimeData().isSleeping) {
				reopen.Try(RestRules::Tried::kWait, Here(), a_now);
				return;
			}
			std::lock_guard guard{ bedLock };
			const bool known = bed && a_now - bedAt <= RestRules::BED_FOR;  // else a sleep some script or mod began: not to be repeated
			triedBed = known ? bed : RE::ObjectRefHandle{};
			reopen.Try(known ? RestRules::Tried::kBed : RestRules::Tried::kNone, Here(), a_now);
		}

		// Nothing of the ask is left for our player to rest: they have already, or its hours reached our clock before our menu.
		bool NothingLeft(double a_days)
		{
			return state && (done == state->ask || passing.Left(state->ask, state->hours, a_days) < RestRules::NO_HOURS);
		}

		// All have agreed: the bed our player tried is activated again, or the Wait menu opened, while they are free and still there.
		void OpenAgain(Block a_block, double a_days, Clock::time_point a_now)
		{
			const bool free = a_block == Block::kFree && !open && !SleepWaitOpen() && !Menu::IsOpen();
			const auto what = reopen.Due(state, ourId, free, NothingLeft(a_days), Here(), a_now);
			if (what != RestRules::Tried::kNone) {
				const auto ref = triedBed.get();
				const auto player = RE::PlayerCharacter::GetSingleton();
				if (what == RestRules::Tried::kWait) {
					// Asks the game itself whether waiting is allowed, and says why not; it would shut a menu that is up (free: none is).
					RE::SleepWaitMenu::ToggleOpenMenu(false);
				} else if (ref && ref->Is3DLoaded() && !ref->IsDisabled() && !ref->IsDeleted()) {
					ActionLog::Did("use", ref);
					ref->ActivateRef(player, 0, nullptr, 0, false);
				} else {
					return;  // told to do it themselves, as anyone is
				}
				++reopened;
				reopening = a_now + RestRules::REOPEN_WITHIN;
				std::erase_if(notices, [](const auto& a_notice) { return a_notice.key == "rest.open_us"; });
				logs::info("Rest: everyone agreed to ask {}: {}", state->ask, what == RestRules::Tried::kWait ? "our Wait menu is opened again" : "the bed our player tried is activated again");
			}
			if (reopening && free && a_now >= *reopening) {  // a question of the game's (a jail bed's) is waited for
				reopening.reset();
				if (RestRules::Answerable(state)) {
					Tell({ .key = "rest.open_us", .player = state->asker, .hours = state->hours, .ask = state->ask });
				}
				logs::info("Rest: no Sleep/Wait menu came up: our player is told that all agreed");
			}
		}

		// Our own Sleep/Wait menu has just come up.
		void Opened(double a_days, Clock::time_point a_now)
		{
			gate = RestRules::GateOf(others, state, ourId, NothingLeft(a_days));
			openDays = a_days;
			own.Open(gate == Gate::kAgreed ? state->ask : 0, gate == Gate::kAgreed ? state->hours : 0);
			shutter.Reset();
			reopening.reset();
			startHeard = false;
			stopHeard = false;
			if (gate == Gate::kAgreed) {
				logs::info("Rest: our Sleep/Wait menu may stay: ask {}, up to {} hours", state->ask, state->hours);
			} else if (gate == Gate::kShut) {
				++shut;
				KeepTried(a_now);
				if (RestRules::Stands(state)) {
					Tell({ .key = state->phase == State::kResting ? "rest.running" : "rest.wait" });
				} else {
					menuUntil = a_now + OPEN_MENU_WITHIN;
				}
				logs::info("Rest: our Sleep/Wait menu is shut again: the others have not agreed ({})", RestRules::Stands(state) ? "an ask stands" : "nobody was asked");
			}
		}

		// The game begins the hours of our own menu.
		void Began(const SendFn& a_send)
		{
			shutter.Reset();  // whatever was asked of the menu before: hours that run are shut anew
			if (own.Started()) {
				passing.Began(own.Ask(), openDays);
				a_send(Protocol::Encode(Do{ own.Ask(), Do::kBegun, 0.0f }));
				logs::info("Rest: our player sleeps or waits by ask {}", own.Ask());
			} else if (gate != Gate::kAlone) {
				logs::info("Rest: our player's sleep or wait began as its menu was shut: nobody agreed to it");
			}
		}

		// Our own hours are over: the game's stop event, or the menu gone.
		void Ended(double a_days, Clock::time_point a_now, const SendFn& a_send)
		{
			if (gate == Gate::kAlone) {
				return;
			}
			const auto hours = (a_days - openDays) * 24.0;
			const auto end = own.Ended(hours, passing.Since(own.Ask(), a_days));
			if (end.ask != 0) {
				a_send(Protocol::Encode(Do{ end.ask, Do::kDone, static_cast<float>(end.done) }));
				logs::info("Rest: our sleep or wait by ask {} is over: {:.2f} hours", end.ask, hours);
				if (end.done > 0.0) {
					++rests;
					done = end.ask;
					hold.Rested(end.ask, hours, a_now);
				} else {
					passing.Reset();
				}
			}
			if (end.excess > ClockRules::MAX_HOUR_DRIFT) {
				++takenBack;
				if (end.ask == 0 && WorldClock::Follows()) {
					hold.Rested(0, hours, a_now);
				}
				Tell({ .key = WorldClock::TakeBack(end.excess) ? "rest.taken_back" : "rest.kept" });
			}
		}

		void WatchOwnMenu(double a_days, Clock::time_point a_now, const SendFn& a_send)
		{
			const bool now = SleepWaitOpen();
			if (now && !open) {
				Opened(a_days, a_now);
			}
			if (now || open) {
				// Hours that run with no start event heard have begun all the same.
				if ((startHeard.exchange(false) || (a_days - openDays) * 24.0 >= RestRules::NO_HOURS) && !own.HasStarted()) {
					Began(a_send);
				}
				if (now && gate != Gate::kAlone && !own.HasEnded()) {
					const bool ran = own.HasStarted();
					const bool wasOurs = own.Ask() != 0;
					if (own.Over(state, passing.Since(own.Ask(), a_days), a_now) && shutter.Due(a_now)) {
						HideSleepWait();
						if (wasOurs && !ran && RestRules::Stands(state) && !std::exchange(waitSaid, true)) {
							Tell({ .key = "rest.wait" });
						}
					}
				}
				if (stopHeard.exchange(false) || !now) {
					Ended(a_days, a_now, a_send);
				}
			}
			open = now;
			if (!now) {
				waitSaid = false;
			}
			if (menuUntil && !now) {
				if (Menu::OpenRest()) {
					menuUntil.reset();
				} else if (a_now >= *menuUntil) {
					menuUntil.reset();
					Tell({ .key = "rest.first" });
				}
			}
		}

		// The hours that passed, as the clock's owner: ours moves by what is left of them, then the server hears that it did.
		void PassOn(double a_days, Clock::time_point a_now, const SendFn& a_send)
		{
			if (!toPass || open || hold.Settling(a_now)) {
				return;
			}
			if (!std::exchange(passingOn, true)) {
				WorldClock::Pass(passing.Left(toPass->ask, toPass->passed, a_days));
				return;
			}
			if (WorldClock::PassLeft() <= 0.0) {
				a_send(Protocol::Encode(Do{ toPass->ask, Do::kPassed, 0.0f }));
				toPass.reset();
			}
		}
	}

	void Install()
	{
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			static HoursSink<RE::TESSleepStartEvent, startHeard> sleepStart;
			static HoursSink<RE::TESWaitStartEvent, startHeard>  waitStart;
			static HoursSink<RE::TESSleepStopEvent, stopHeard>   sleepStop;
			static HoursSink<RE::TESWaitStopEvent, stopHeard>    waitStop;
			static BedSink                                       beds;
			events->AddEventSink<RE::TESSleepStartEvent>(&sleepStart);
			events->AddEventSink<RE::TESWaitStartEvent>(&waitStart);
			events->AddEventSink<RE::TESSleepStopEvent>(&sleepStop);
			events->AddEventSink<RE::TESWaitStopEvent>(&waitStop);
			events->AddEventSink<RE::TESActivateEvent>(&beds);
		} else {
			logs::warn("Rest: no event source: a sleep's or wait's beginning and end are read from the menu and the clock");
		}
		const auto input = RE::BSInputDeviceManager::GetSingleton();
		if (!input) {
			logs::warn("Rest: no input manager: the rest key does nothing (the mod's menu still answers)");
			return;
		}
		static KeySink sink;
		input->AddEventSink(&sink);
		installed = true;
		logs::info("Rest: the key that agrees to a friend's sleep or wait is {}", Config::Get().restKey == 0 ? std::string{ "off" } : TravelRules::KeyName(Config::Get().restKey));
	}

	void Started(std::uint32_t a_playerId)
	{
		Clear();
		ourId = a_playerId;
	}

	void Frame(std::size_t a_others, const SendFn& a_send)
	{
		const auto now = Clock::now();
		others = a_others;
		const auto block = ReadBlock();
		hold.Tick(GameRuns(), now);
		for (auto& packet : std::exchange(outbox, {})) {
			a_send(std::move(packet));
		}
		if (RestRules::Stands(state)) {
			if (self.Due(state->ask, block, now)) {
				a_send(Protocol::Encode(Protocol::RestSelf{ block }));
			}
		} else {
			self.Reset();
		}
		const bool asked = RestRules::Answerable(state) && state->asker != ourId && RestRules::WordOf(*state, ourId) == Word::kNone;
		const bool key = pressed.exchange(false) && RestRules::Sees(block) && !Menu::IsOpen();
		if (asked && (key || (Config::Get().agreeToRest && std::exchange(agreedSelf, state->ask) != state->ask))) {
			a_send(Protocol::Encode(Protocol::RestAnswer{ state->ask, Word::kYes }));
			logs::info("Rest: our player agrees to ask {} ({})", state->ask, key ? "the key" : "bAgreeToRest");
		}
		WorldClock::RestSays says;
		if (const auto days = WorldClock::Days()) {
			if (std::exchange(loaded, false)) {
				passing.Loaded(*days);
				passingOn = false;
			}
			if (state && state->phase == State::kResting) {
				passing.Began(state->ask, *days);  // before our own menu is looked at: it is held to the hours since then
			}
			OpenAgain(block, *days, now);
			WatchOwnMenu(*days, now, a_send);
			PassOn(*days, now, a_send);
			says.hold = hold.Holds(state, ourId, WorldClock::Hour(), WorldClock::Ahead(hold.Hours()), now);
			says.quiet = open && gate != Gate::kAlone && own.HasStarted() && own.Ask() == 0 && !own.HasEnded();
		}
		says.agreed = state && (state->phase == State::kResting || (state->phase == State::kPassed && now - heardAt < KNOWN_FOR));
		WorldClock::Rest(says);
		ShowNotices(block);
	}

	void Heard(const State& a_state)
	{
		const auto& config = Config::Get();
		if (const auto notice = RestRules::NoticeOf(state, a_state, ourId, config.agreeToRest, config.restKey != 0, openSaid)) {
			Tell(*notice);
		}
		if (a_state.end == State::kTooSoon) {
			return;  // to us alone, of an ask that never stood
		}
		if (!state || state->ask != a_state.ask || state->phase != a_state.phase) {
			logs::info("Rest: ask {}: player {}, {} hours, phase {}, end {}, {:.2f} hours passed, by player {}", a_state.ask, a_state.asker, a_state.hours, a_state.phase, a_state.end,
				a_state.passed, a_state.by);
		}
		if (state && state->ask == a_state.ask && state->phase == State::kResting && a_state.phase <= State::kOpen && !own.Runs()) {
			passing.Reset();  // a menu shut again with nothing passed: the hours begin with the next one
		}
		state = a_state;
		heardAt = Clock::now();
		if (a_state.phase == State::kPassed && a_state.by == ourId) {
			toPass = a_state;
			passingOn = false;
		}
	}

	void AfterLoad()
	{
		loaded = true;
		open = false;
		own = {};
		hold.Reset();
		menuUntil.reset();
		reopen.Reset();
		reopening.reset();
	}

	void Clear()
	{
		pressed = false;
		ourId = 0;
		others = 0;
		state.reset();
		outbox.clear();
		notices.clear();
		self.Reset();
		agreedSelf = 0;
		openSaid = 0;
		// A menu that is up as the session ends is the game's own business from here.
		gate = Gate::kAlone;
		own = {};
		done = 0;
		menuUntil.reset();
		reopen.Reset();
		reopening.reset();
		passing.Reset();
		hold.Reset();
		toPass.reset();
		passingOn = false;
		loaded = false;
	}

	MenuModel::Rest ForMenu()
	{
		MenuModel::Rest out;
		out.can = ourId != 0 && others != 0 && !RestRules::Stands(state);
		out.answerable = ourId != 0 && RestRules::Answerable(state);
		if (ourId != 0 && RestRules::Stands(state)) {
			const auto age = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - heardAt).count();
			out.ours = state->asker == ourId;
			out.word = RestRules::WordOf(*state, ourId);
			out.lines = RestRules::Lines(*state, ourId, NameOf, static_cast<int>(state->seconds - age));
		}
		return out;
	}

	void Ask(std::uint8_t a_hours)
	{
		if (ourId != 0 && a_hours >= 1 && a_hours <= Protocol::MAX_REST_HOURS) {
			outbox.push_back(Protocol::Encode(Protocol::RestAsk{ a_hours }));
		}
	}

	void Answer(Word a_word)
	{
		if (ourId != 0 && RestRules::Answerable(state) && a_word != Word::kNone) {
			outbox.push_back(Protocol::Encode(Protocol::RestAnswer{ state->ask, a_word }));
		}
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty()) {
			const auto hours = words[0] == "ask" && words.size() == 2 ? DevLine::Number(words[1]) : std::nullopt;
			if (hours && *hours >= 1 && *hours <= Protocol::MAX_REST_HOURS) {
				Ask(static_cast<std::uint8_t>(*hours));
				return "asking (on the next frame)";
			}
			if (words[0] == "yes" || words[0] == "too" || words[0] == "no") {
				if (!RestRules::Answerable(state)) {
					return "error: no ask stands";
				}
				Answer(words[0] == "yes" ? Word::kYes : words[0] == "too" ? Word::kYesRest : Word::kNo);
				return "answering (on the next frame)";
			}
			if (words[0] == "key") {
				pressed = true;
				return "rest key pressed (taken next frame)";
			}
			return "error: usage: rest [ask <hours 1-24> | yes | too | no | key]";
		}
		std::string players;
		if (state) {
			for (const auto& entry : state->players) {
				players += std::format("{}{}:{}/{}", players.empty() ? "" : ",", entry.player, static_cast<int>(entry.word), static_cast<int>(entry.block));
			}
		}
		return std::format("key={} installed={} others={} block={} ask={} asker={} hours={} phase={} end={} passed={:.2f} by={} players={} menuOpen={} gate={} begun={} shut={} rests={} takenBack={} reopened={} toPass={} passLeft={:.3f}",
			TravelRules::KeyName(Config::Get().restKey), installed ? 1 : 0, others, static_cast<int>(ReadBlock()), state ? state->ask : 0, state ? state->asker : 0, state ? state->hours : 0,
			state ? std::to_string(state->phase) : std::string{ "-" }, state ? state->end : 0, state ? state->passed : 0.0f, state ? state->by : 0, players.empty() ? std::string{ "-" } : players, open ? 1 : 0,
			static_cast<int>(gate), own.Runs() ? own.Ask() : 0, shut, rests, takenBack, reopened, toPass ? 1 : 0, WorldClock::PassLeft());
	}
}
