#include "game/Rest.h"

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

		// Our own Sleep/Wait menu.
		bool                                   open = false;
		Gate                                   gate = Gate::kAlone;  // as it was let up
		double                                 openDays = 0.0;       // the day count then
		std::uint32_t                          begun = 0;            // the ask it runs by, 0 none
		Clock::time_point                      begunAt{};
		std::uint8_t                           begunHours = 0;
		std::uint32_t                          done = 0;             // the ask we have rested by
		RestRules::Shutter                     shutter;
		std::optional<Clock::time_point>       menuUntil;            // our menu is to come up, until then

		// The clock.
		RestRules::Passing                     passing;
		RestRules::Hold                        hold;
		std::optional<State>                   toPass;   // hours our game, the clock's owner, is to move by
		bool                                   passingOn = false;
		bool                                   loaded = false;

		std::uint64_t                          shut = 0;
		std::uint64_t                          rests = 0;
		std::uint64_t                          takenBack = 0;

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

		// Our own Sleep/Wait menu has just come up.
		void Opened(double a_days, Clock::time_point a_now, const SendFn& a_send)
		{
			gate = RestRules::GateOf(others, state, ourId, state && done == state->ask);
			openDays = a_days;
			begun = 0;
			shutter.Reset();
			if (gate == Gate::kAgreed) {
				begun = state->ask;
				begunAt = a_now;
				begunHours = state->hours;
				passing.Began(a_days);
				a_send(Protocol::Encode(Do{ begun, Do::kBegun, 0.0f }));
				logs::info("Rest: our player sleeps or waits by ask {} (up to {} hours)", begun, begunHours);
			} else if (gate == Gate::kShut) {
				++shut;
				if (RestRules::Stands(state)) {
					Tell({ .key = "rest.wait" });
				} else {
					menuUntil = a_now + OPEN_MENU_WITHIN;
				}
				logs::info("Rest: our Sleep/Wait menu is shut again: the others have not agreed ({})", RestRules::Stands(state) ? "an ask stands" : "nobody was asked");
			}
		}

		void Closed(double a_days, const SendFn& a_send)
		{
			const auto hours = (a_days - openDays) * 24.0;
			if (gate == Gate::kAlone) {
				return;
			}
			const auto agreed = begun != 0 ? static_cast<double>(begunHours) : 0.0;
			if (begun != 0) {
				a_send(Protocol::Encode(Do{ begun, Do::kDone, static_cast<float>(std::clamp(hours, 0.0, agreed)) }));
				logs::info("Rest: our sleep or wait by ask {} is over: {:.2f} hours", begun, hours);
				if (hours >= RestRules::NO_HOURS) {
					++rests;
					done = begun;
					hold.Rested();
				}
				begun = 0;
			}
			if (hours - agreed > ClockRules::MAX_HOUR_DRIFT) {
				++takenBack;
				if (WorldClock::TakeBack(hours - agreed)) {
					Tell({ .key = "rest.taken_back" });
				}
			}
		}

		void WatchOwnMenu(double a_days, Clock::time_point a_now, const SendFn& a_send)
		{
			const bool now = SleepWaitOpen();
			if (now && !open) {
				Opened(a_days, a_now, a_send);
			}
			if (now && gate != Gate::kAlone) {
				const bool over = begun == 0 || !RestRules::MayStay(state, begun, a_now - begunAt) || (a_days - openDays) * 24.0 >= begunHours - RestRules::NO_HOURS;
				if (over && shutter.Due(a_now)) {
					HideSleepWait();
				}
			}
			if (!now && open) {
				Closed(a_days, a_send);
			}
			open = now;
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
		void PassOn(double a_days, const SendFn& a_send)
		{
			if (!toPass || open) {
				return;
			}
			if (!std::exchange(passingOn, true)) {
				WorldClock::Pass(passing.Left(toPass->passed, a_days));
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
			WatchOwnMenu(*days, now, a_send);
			if (state && state->phase == State::kResting) {
				passing.Began(*days);
			} else if (RestRules::Answerable(state) && begun == 0) {
				passing.Reset();
			}
			PassOn(*days, a_send);
			says.hold = hold.Holds(state, WorldClock::Ahead(), now);
			says.quiet = open && gate == Gate::kShut;
		}
		says.agreed = state && (state->phase == State::kResting || (state->phase == State::kPassed && now - heardAt < KNOWN_FOR));
		WorldClock::Rest(says);
		ShowNotices(block);
	}

	void Heard(const State& a_state)
	{
		const auto& config = Config::Get();
		if (const auto notice = RestRules::NoticeOf(state, a_state, ourId, config.agreeToRest, config.restKey != 0)) {
			Tell(*notice);
		}
		if (a_state.end == State::kTooSoon) {
			return;  // to us alone, of an ask that never stood
		}
		if (!state || state->ask != a_state.ask || state->phase != a_state.phase) {
			logs::info("Rest: ask {}: player {}, {} hours, phase {}, end {}, {:.2f} hours passed, by player {}", a_state.ask, a_state.asker, a_state.hours, a_state.phase, a_state.end,
				a_state.passed, a_state.by);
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
		begun = 0;
		hold.Reset();
		menuUntil.reset();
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
		// A menu that is up as the session ends is the game's own business from here.
		gate = Gate::kAlone;
		begun = 0;
		done = 0;
		menuUntil.reset();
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
		return std::format("key={} installed={} others={} block={} ask={} asker={} hours={} phase={} end={} passed={:.2f} by={} players={} menuOpen={} gate={} begun={} shut={} rests={} takenBack={} toPass={} passLeft={:.3f}",
			TravelRules::KeyName(Config::Get().restKey), installed ? 1 : 0, others, static_cast<int>(ReadBlock()), state ? state->ask : 0, state ? state->asker : 0, state ? state->hours : 0,
			state ? std::to_string(state->phase) : std::string{ "-" }, state ? state->end : 0, state ? state->passed : 0.0f, state ? state->by : 0, players.empty() ? std::string{ "-" } : players, open ? 1 : 0,
			static_cast<int>(gate), begun, shut, rests, takenBack, toPass ? 1 : 0, WorldClock::PassLeft());
	}
}
