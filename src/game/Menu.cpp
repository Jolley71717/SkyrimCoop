#include "game/Duels.h"
#include "game/HostRules.h"
#include "game/HouseChests.h"
#include "game/Houses.h"
#include "game/Menu.h"

#include "BugReport.h"
#include "Config.h"
#include "Text.h"
#include "game/Bring.h"
#include "game/Crossings.h"
#include "game/GoTo.h"
#include "game/Horses.h"
#include "game/Canvas.h"
#include "game/Chat.h"
#include "game/LocalPlayer.h"
#include "game/MenuModel.h"
#include "game/MenuMovie.h"
#include "game/NewGame.h"
#include "game/Rest.h"
#include "game/TextShowRules.h"
#include "net/Session.h"
#include "steam/Steam.h"

#include <Windows.h>

namespace Menu
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using MenuModel::Key;

		constexpr auto NAME = "SkyrimCoopMenu"sv;
		constexpr auto MOVIE = "SkyrimCoop/Menu";

		constexpr auto REPEAT_AFTER = 400ms;
		constexpr auto REPEAT_EVERY = 80ms;
		constexpr auto OPEN_WITHIN = 3s;
		constexpr auto CLOSE_WITHIN = 1s;  // a key whose release never comes does not keep the menu up
		constexpr auto STEAM_WITHIN = 20s;

		// --- What goes between the game's UI and the rest -------------------------------------------------------------

		// The input sink, the movie and the frame may not be on one thread: all they share is here.
		struct Input
		{
			enum class Kind
			{
				kDown,
				kHeld,
				kUp,
				kChar,
				kStick,  // value: -1 up, 1 down, 0 let go
			};
			Kind             kind = Kind::kDown;
			RE::INPUT_DEVICE device = RE::INPUT_DEVICE::kKeyboard;
			std::uint32_t    code = 0;
			int              value = 0;
		};

		std::mutex         lock;
		std::vector<Input> inputs;         // lock
		MenuModel::View    view;           // lock
		ChatRules::HeldAttack heldAttack;  // lock
		bool               dirty = false;  // lock: the movie has not drawn the view yet
		std::atomic<bool>  open = false;
		std::atomic<bool>  movieFailed = false;
		std::atomic<int>   titleWidth = -1;  // of the title as the movie drew it; 0 is a font the game did not find

		// --- The drawing ----------------------------------------------------------------------------------------------

		constexpr std::uint32_t WHITE = 0xFFFFFF;
		constexpr std::uint32_t GREY = 0x9A9A9A;
		constexpr std::uint32_t DIM = 0x5E5E5E;
		constexpr std::uint32_t BLACK = 0x000000;
		constexpr std::uint32_t WARNING = 0xE8C070;

		void Draw(RE::GFxMovieView& a_movie, const MenuModel::View& a_view)
		{
			using namespace MenuModel::Layout;
			RE::GFxValue root;
			if (!a_movie.GetVariable(&root, "_root")) {
				return;
			}
			Canvas canvas{ a_movie, root, "coop", 1 };
			if (!canvas.Ready()) {
				return;
			}
			constexpr float LINE = 1.5f;
			constexpr float IN_LEFT = LEFT + INSET, IN_RIGHT = RIGHT - INSET, IN_WIDTH = IN_RIGHT - IN_LEFT;
			constexpr float ROWS_END = ROWS_TOP + ROW * MenuModel::ROWS_SHOWN;

			canvas.Box(LEFT, TOP, RIGHT, BOTTOM, BLACK, 82);
			canvas.Box(LEFT, TOP, RIGHT, TOP + LINE, GREY, 60);
			canvas.Box(LEFT, BOTTOM - LINE, RIGHT, BOTTOM, GREY, 60);
			canvas.Box(LEFT, TOP, LEFT + LINE, BOTTOM, GREY, 60);
			canvas.Box(RIGHT - LINE, TOP, RIGHT, BOTTOM, GREY, 60);
			canvas.Box(IN_LEFT, TOP + 64, IN_RIGHT, TOP + 64 + LINE, GREY, 60);

			titleWidth = static_cast<int>(canvas.Write(a_view.title, IN_LEFT, TOP + 16, IN_WIDTH, 44, 30, WHITE));
			const auto head = FitHead([&](int a_size) { return canvas.Needs(a_view.body, IN_WIDTH, a_size); }, canvas.Needs(a_view.notice, IN_WIDTH, 16));
			canvas.Write(a_view.body, IN_LEFT, TOP + BODY_TOP, IN_WIDTH, head.body, head.size, WHITE, "left", true);
			canvas.Write(a_view.keys, IN_LEFT, BOTTOM - 32, IN_WIDTH, 26, 16, WHITE, "right");
			if (a_view.page == MenuModel::Page::kChat && !a_view.rows.empty()) {
				// The line being typed at the bottom, as many rows as it takes, and the others' above it up to the title.
				const auto& say = a_view.rows.front();
				canvas.Write(say.what, IN_LEFT, BOTTOM - 32, 120, 26, 16, GREY);
				const auto entry = canvas.Entry(say.label, GREY, say.value, IN_LEFT, BOTTOM - 42, IN_WIDTH, TOP + 200, 18, WHITE, true).value_or(TOP + 200);
				canvas.Box(IN_LEFT, entry - 6, IN_RIGHT, entry - 6 + LINE, GREY, 60);
				auto bottom = entry - 12;
				for (auto line = a_view.chat.rbegin(); line != a_view.chat.rend(); ++line) {
					const auto top = canvas.Entry(line->name, ChatRules::NameColor(line->own), ChatText::Literal(line->text), IN_LEFT, bottom, IN_WIDTH, TOP + 72, 18, WHITE,
						line == a_view.chat.rbegin());
					if (!top) {
						break;
					}
					bottom = *top - 2;
				}
				return;
			}
			canvas.Box(IN_LEFT, ROWS_END + 8, IN_RIGHT, ROWS_END + 8 + LINE, GREY, 60);
			canvas.Write(a_view.notice, IN_LEFT, TOP + head.noticeTop, IN_WIDTH, NOTICE_HEIGHT, 16, WARNING, "left", true);

			for (std::size_t shown = 0; shown < MenuModel::ROWS_SHOWN && a_view.top + shown < a_view.rows.size(); ++shown) {
				const auto& row = a_view.rows[a_view.top + shown];
				const bool  focused = a_view.top + shown == a_view.focus;
				const auto  top = ROWS_TOP + ROW * static_cast<float>(shown);
				if (focused) {
					canvas.Box(IN_LEFT - 8, top, IN_RIGHT + 8, top + ROW - 1, WHITE, row.enabled ? 90 : 25);
				}
				const auto color = focused && row.enabled ? BLACK : row.enabled ? WHITE : DIM;
				canvas.Write(row.label, IN_LEFT, top + 1, row.value.empty() ? IN_WIDTH : IN_WIDTH * 0.55f, ROW - 1, 18, color);
				if (!row.value.empty()) {
					canvas.Write(row.value, IN_LEFT + IN_WIDTH * 0.55f, top + 1, IN_WIDTH * 0.45f, ROW - 1, 18, color, "right");
				}
			}
			if (a_view.rows.size() > MenuModel::ROWS_SHOWN) {
				const auto all = static_cast<float>(a_view.rows.size());
				const auto height = ROWS_END - ROWS_TOP;
				canvas.Box(RIGHT - 12, ROWS_TOP, RIGHT - 8, ROWS_END, GREY, 25);
				canvas.Box(RIGHT - 12, ROWS_TOP + height * static_cast<float>(a_view.top) / all, RIGHT - 8,
					ROWS_TOP + height * static_cast<float>(a_view.top + MenuModel::ROWS_SHOWN) / all, WHITE, 70);
			}
			canvas.Write(a_view.what, IN_LEFT, ROWS_END + 14, IN_WIDTH, 76, 16, GREY, "left", true);
		}

		// --- The game's side of it ------------------------------------------------------------------------------------

		class CoopMenu final : public RE::IMenu
		{
		public:
			CoopMenu()
			{
				// Above the HUD (2) and the pause menu (5), under the console (12) and the cursor (13). Modal, so the menus
				// under it and MenuControls' handlers (+95F020) leave the keys to it.
				depthPriority = 10;
				menuFlags.set(Flag::kUsesCursor, Flag::kUsesMenuContext, Flag::kModal);
				inputContext = Context::kNone;
				const auto scaleform = RE::BSScaleformManager::GetSingleton();
				if (!scaleform || !scaleform->LoadMovie(this, uiMovie, MOVIE) || !uiMovie) {
					movieFailed = true;
				}
			}

			static RE::IMenu* Create() { return new CoopMenu(); }

			// The game's own (+116EE30) gives the movie the time since the last frame; the library's copy of it gives the
			// time of day instead.
			void AdvanceMovie(float a_interval, std::uint32_t) override
			{
				if (!uiMovie) {
					return;
				}
				std::optional<MenuModel::View> next;
				{
					const std::scoped_lock held{ lock };
					if (std::exchange(dirty, false)) {
						next = view;
					}
				}
				if (next) {
					Draw(*uiMovie, *next);
				}
				uiMovie->Advance(a_interval);
			}
		};

		class InputSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				const bool all = open;
				for (auto event = a_event ? *a_event : nullptr; event; event = event->next) {
					const auto device = event->device.get();
					if (const auto button = event->AsButtonEvent()) {
						const auto kind = button->IsDown() ? Input::Kind::kDown : button->IsUp() ? Input::Kind::kUp : Input::Kind::kHeld;
						const auto code = button->GetIDCode();
						Attack(*button, kind != Input::Kind::kUp);
						const auto& config = Config::Get();
						if (all || (device == RE::INPUT_DEVICE::kKeyboard && kind != Input::Kind::kHeld && code != 0 && (code == config.menuKey || code == config.chatKey))) {
							Push({ kind, device, code });
						}
					} else if (const auto typed = all ? event->AsCharEvent() : nullptr) {
						Push({ Input::Kind::kChar, device, typed->keyCode });
					} else if (const auto stick = all ? event->AsThumbstickEvent() : nullptr; stick && stick->IsLeft()) {
						Push({ Input::Kind::kStick, device, 0, stick->yValue > 0.6f ? -1 : stick->yValue < -0.6f ? 1 : 0 });
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}

		private:
			static void Attack(const RE::ButtonEvent& a_button, bool a_down)
			{
				const auto events = RE::UserEvents::GetSingleton();
				if (!events) {
					return;
				}
				const auto& what = a_button.QUserEvent();
				if (what == events->leftAttack || what == events->rightAttack || what == events->dualAttack || what == events->shout) {
					const std::scoped_lock held{ lock };
					a_down ? heldAttack.Down(Clock::now()) : heldAttack.Up();
				}
			}

			static void Push(Input a_input)
			{
				const std::scoped_lock held{ lock };
				if (inputs.size() < 256) {
					inputs.push_back(a_input);
				}
			}
		};

		std::string NameOfKey(std::uint32_t a_code)
		{
			// DirectInput's codes from 0x80 on are the extended keys, which Windows asks for with bit 24.
			wchar_t    wide[64]{};
			const auto length = ::GetKeyNameTextW(static_cast<LONG>((a_code & 0x7F) << 16 | (a_code & 0x80) << 17), wide, static_cast<int>(std::size(wide)));
			char       out[256]{};
			const auto bytes = length <= 0 ? 0 : ::WideCharToMultiByte(CP_UTF8, 0, wide, length, out, static_cast<int>(sizeof(out)), nullptr, nullptr);
			return { out, static_cast<std::size_t>((std::max)(bytes, 0)) };
		}

		std::string Clipboard()
		{
			std::string out;
			if (!::OpenClipboard(nullptr)) {
				return out;
			}
			if (const auto data = ::GetClipboardData(CF_UNICODETEXT)) {
				if (const auto text = static_cast<const wchar_t*>(::GlobalLock(data))) {
					const auto length = static_cast<int>((std::min)(::wcsnlen(text, ::GlobalSize(data) / sizeof(wchar_t)), std::size_t{ 512 }));
					if (length > 0) {
						out.resize(static_cast<std::size_t>(length) * 3);
						const auto bytes = ::WideCharToMultiByte(CP_UTF8, 0, text, length, out.data(), static_cast<int>(out.size()), nullptr, nullptr);
						out.resize(static_cast<std::size_t>((std::max)(bytes, 0)));
					}
					::GlobalUnlock(data);
				}
			}
			::CloseClipboard();
			return out.substr(0, out.find_first_of("\r\n"));
		}

		std::string Utf8(std::uint32_t a_char)
		{
			// The game hands over Windows' UTF-16 units one at a time; a character outside the first plane comes as two
			// halves, which no name needs.
			if (a_char < 0x20 || a_char == 0x7F || a_char > 0xFFFF || (a_char >= 0xD800 && a_char < 0xE000)) {
				return {};
			}
			const auto wide = static_cast<wchar_t>(a_char);
			char       out[4]{};
			const auto bytes = ::WideCharToMultiByte(CP_UTF8, 0, &wide, 1, out, static_cast<int>(sizeof(out)), nullptr, nullptr);
			return { out, static_cast<std::size_t>((std::max)(bytes, 0)) };
		}

		// --- The state, main thread only ------------------------------------------------------------------------------

		MenuModel::Model               model{ NameOfKey };
		std::optional<TextShowRules::Page> staged;  // `menu page`: a made-up session is shown, and nothing chosen is done
		bool                           installed = false;
		bool                           asked = false;  // the game was asked to show it
		Clock::time_point              askedAt{};
		bool                           closing = false;  // once the key that closed it is let go, or at closeBy
		Clock::time_point              closeBy{};
		Input                          last;  // the key that went down last
		Clock::time_point              repeatAt{};
		int                            stick = 0;
		Clock::time_point              stickAt{};
		bool                           gamepad = false;
		bool                           control = false;  // Ctrl is down
		bool                           textInput = false;
		std::pair<float, float>        cursor{ -1.0f, -1.0f };
		std::vector<MenuModel::Friend> friends;
		Clock::time_point              lookedAt{};
		Clock::time_point              nextScan{};
		Clock::time_point              steamBy{};  // Steam was asked to join a friend, and has until then
		bool                           wasInSession = false;
		ChatRules::Opener              opener;  // the chat's key, still down
		std::uint32_t                  openerKey = 0;

		MenuModel::World Look(Clock::time_point a_now)
		{
			if (staged) {
				return TextShowRules::World(*staged);
			}
			MenuModel::World world;
			world.now = a_now;
			const auto       session = Session::Now();
			world.role = session.host ? MenuModel::Role::kHost : session.joining ? MenuModel::Role::kFriend : MenuModel::Role::kNone;
			world.welcomed = session.welcomed;
			world.trying = session.trying;
			for (const auto& other : session.others) {
				world.others.push_back({ other.id, other.name, other.mods, Chat::Muted(other.id), Houses::Chosen(other.id) });
			}
			for (const auto& ban : session.bans) {
				world.bans.push_back({ ban.id, ban.name, ban.since });
			}
			world.duels = HostRules::Duels();
			world.duelWith = Duels::Ours().With();
			world.horseLent = Horses::AnyLent();
			if (const auto& crossing = Crossings::Now(); crossing.go || crossing.leave) {
				world.crossing = { crossing.go, crossing.leave, crossing.place, crossing.who, crossing.landing, crossing.later, crossing.book };
			}
			world.duelAsks = Duels::Ours().Asks();
			world.duelAsked = Duels::Ours().Asked();
			for (const auto& request : session.requests) {
				world.requests.push_back({ request.number, request.name, request.account, request.steam, request.steamFriend, request.away });
			}
			world.waiting = session.waiting;
			world.apart = session.apart;
			world.opening = session.opening;
			if (model.At() == MenuModel::Page::kChat) {
				world.chat = Chat::Lines();
			}
			if (model.At() == MenuModel::Page::kAbout) {
				BugReport::Seen();
			}
			if (const auto last = HouseChests::Last(); last.chest != 0) {
				world.chest = { last.chest, last.name, last.can, last.rule, last.ourHouse, last.refills, last.owner };
			}
			world.chosenChests = Houses::ClaimsForChosen();
			world.pingMs = session.pingMs;
			world.inWorld = LocalPlayer::InWorld();
			world.steam = Config::Get().steam && Steam::Available();
			world.lobby = world.steam && Steam::LobbyOpen();
			world.friends = friends;
			world.looked = !friends.empty() || a_now - lookedAt > 3s;
			world.asking = steamBy != Clock::time_point{};
			world.wrongPassword = Session::WrongPassword();
			world.notice = Session::Problem();
			world.settings = Config::Saved();
			world.version = BugReport::Version();
			if (const auto report = BugReport::Last()) {
				world.report = report->written ? report->file : std::string{};  // the HUD notice names the file, and this page its folder
				world.reportFailed = !report->written;
			}
			world.room = NewGame::Room();
			world.rest = Rest::ForMenu();
			return world;
		}

		void Scan()
		{
			friends.clear();
			if (Config::Get().steam && Steam::Available()) {
				for (const auto& found : Steam::JoinableFriends()) {
					friends.push_back({ found.name, found.lobby });
				}
			}
		}

		void SetTextInput(bool a_on)
		{
			if (textInput == a_on) {
				return;
			}
			if (const auto map = RE::ControlMap::GetSingleton()) {
				map->AllowTextInput(a_on);
				textInput = a_on;
			}
		}

		void HoldControls(bool a_hold)
		{
			if (const auto controls = RE::PlayerControls::GetSingleton()) {
				controls->data.remapMode = a_hold;
			}
		}

		// Whether the player is where the menu can come up: not over another menu that has the keys, a load, or the
		// console. On the main menu it can, though that one pauses.
		bool CanOpen()
		{
			const auto ui = RE::UI::GetSingleton();
			const auto map = RE::ControlMap::GetSingleton();
			if (!installed || !ui || !map || ui->modal || map->GetRuntimeData().textEntryCount != 0) {
				return false;
			}
			if (ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) || ui->IsMenuOpen(RE::Console::MENU_NAME)) {
				return false;
			}
			return ui->numPausesGame == 0 || ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
		}

		// The chat's line can come up where the game's keys are the player's, and nowhere else.
		bool CanChat()
		{
			const auto ui = RE::UI::GetSingleton();
			const auto map = RE::ControlMap::GetSingleton();
			if (!installed || !ui || !map) {
				return false;
			}
			const auto  session = Session::Now();
			// The gameplay context is always at the bottom of the stack, and alone in it while the player walks about (AE ID
			// 68543, SE ID 67243); a menu's or a conversation's stands on it.
			const auto& contexts = map->GetRuntimeData().contextPriorityStack;
			bool        attacking = false;
			{
				const std::scoped_lock held{ lock };
				attacking = heldAttack.Held(Clock::now());
			}
			return ChatRules::CanOpen({
				.inSession = session.welcomed && !session.trying,
				.inWorld = LocalPlayer::InWorld(),
				.modal = ui->modal,
				.textField = map->GetRuntimeData().textEntryCount != 0 || ui->IsMenuOpen(RE::Console::MENU_NAME),
				.paused = ui->numPausesGame != 0,
				.loading = ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME),
				.gameplay = !contexts.empty() && contexts.back() == RE::UserEvents::INPUT_CONTEXT_ID::kGameplay,
				.attacking = attacking,
			});
		}

		bool Open(bool a_chat = false)
		{
			const auto queue = RE::UIMessageQueue::GetSingleton();
			if (asked || !queue || !(a_chat ? CanChat() : CanOpen())) {
				return false;
			}
			asked = true;
			askedAt = Clock::now();
			closing = false;
			stick = 0;
			control = false;
			last = {};
			movieFailed = false;
			titleWidth = -1;
			wasInSession = Session::Active();
			opener = {};
			if (a_chat) {
				model.OpenChat();
			} else {
				model.Open();
			}
			if (const auto mouse = RE::MenuCursor::GetSingleton()) {
				cursor = { mouse->cursorPosX, mouse->cursorPosY };  // a mouse that lies still points at nothing
			}
			{
				const std::scoped_lock held{ lock };
				inputs.clear();
				view = {};
				dirty = false;
			}
			HoldControls(true);
			queue->AddMessage(NAME, RE::UI_MESSAGE_TYPE::kShow, nullptr);
			logs::info("Menu: opened{}", a_chat ? " on the chat" : "");
			return true;
		}

		// The menu is gone, whoever closed it.
		void Closed(std::string_view a_why)
		{
			asked = false;
			closing = false;
			open = false;
			staged.reset();
			SetTextInput(false);
			HoldControls(false);
			if (auto draft = model.Draft(); !draft.empty()) {
				Chat::KeepDraft(std::move(draft));  // a load or a message box took the menu in the middle of a line
			}
			model.Open();
			{
				const std::scoped_lock held{ lock };
				inputs.clear();
			}
			logs::info("Menu: closed ({})", a_why);
		}

		void Hide()
		{
			if (const auto queue = RE::UIMessageQueue::GetSingleton()) {
				queue->AddMessage(NAME, RE::UI_MESSAGE_TYPE::kHide, nullptr);
			}
		}

		void Do(const MenuModel::Command& a_command, Clock::time_point a_now)
		{
			using Kind = MenuModel::Command::Kind;
			if (staged && a_command.kind != Kind::kClose) {
				return;
			}
			switch (a_command.kind) {
			case Kind::kHost:
				if (std::string why; !Session::Host(why)) {
					logs::warn("Menu: hosting failed: {}", why);
				}
				break;
			case Kind::kTogether:
				NewGame::Together();
				break;
			case Kind::kReady:
				NewGame::Ready(a_command.value == "true");
				break;
			case Kind::kStartTogether:
				NewGame::StartTogether();
				break;
			case Kind::kBegin:
				NewGame::Begin();
				break;
			case Kind::kInvite:
				if (!Steam::OpenInviteDialog()) {
					logs::warn("Menu: Steam's invite window did not open");
				}
				break;
			case Kind::kLookForFriends:
				Steam::RefreshFriends();
				lookedAt = a_now;
				nextScan = a_now;
				break;
			case Kind::kJoinFriend:
				Steam::Join(a_command.lobby);
				steamBy = a_now + STEAM_WITHIN;
				break;
			case Kind::kJoinAddress:
				Config::Write(a_command.key, a_command.value);  // for the next time; it is joined now either way
				Session::JoinAddress(a_command.value);
				break;
			case Kind::kLeave:
				Session::Leave("from the menu");
				break;
			case Kind::kWrite:
				switch (Config::Write(a_command.key, a_command.value)) {
				case Config::Wrote::kNo:
					Session::Tell(Text::Note{ "notice.not_saved" });
					break;
				case Config::Wrote::kForNow:
					Session::PasswordChanged();
					Session::Tell(Text::Note{ "notice.password_for_now" });
					break;
				case Config::Wrote::kYes:
					if (a_command.key == "sLanguage") {
						Text::Load();
					} else if (a_command.key == PasswordStore::KEY) {
						Session::PasswordChanged();
					}
					break;
				}
				break;
			case Kind::kRestAsk:
				Rest::Ask(static_cast<std::uint8_t>(std::stoul(a_command.value)));
				break;
			case Kind::kRestNo:
				Rest::Answer(Protocol::RestWord::kNo);
				break;
			case Kind::kRestYes:
				Rest::Answer(Protocol::RestWord::kYes);
				break;
			case Kind::kRestToo:
				Rest::Answer(Protocol::RestWord::kYesRest);
				break;
			case Kind::kKick:
				Session::Command(Protocol::HostAction::kKick, static_cast<std::uint32_t>(a_command.id));
				break;
			case Kind::kBan:
				Session::Command(Protocol::HostAction::kBan, static_cast<std::uint32_t>(a_command.id));
				break;
			case Kind::kUnban:
				Session::Command(Protocol::HostAction::kUnban, 0, a_command.id);
				break;
			case Kind::kDuelAsk:
				Duels::Say(Protocol::DuelWord::kAsk, static_cast<std::uint32_t>(a_command.id));
				break;
			case Kind::kDuelYes:
				Duels::Say(Protocol::DuelWord::kYes, static_cast<std::uint32_t>(a_command.id));
				break;
			case Kind::kDuelNo:
				Duels::Say(Protocol::DuelWord::kNo, static_cast<std::uint32_t>(a_command.id));
				break;
			case Kind::kDuelStop:
				Duels::Say(Protocol::DuelWord::kStop);
				break;
			case Kind::kLetIn:
				Session::Answer(static_cast<std::uint32_t>(a_command.id), Protocol::JoinVerdict::kLetIn);
				break;
			case Kind::kTurnAway:
				Session::Answer(static_cast<std::uint32_t>(a_command.id), Protocol::JoinVerdict::kTurnAway);
				break;
			case Kind::kBanAsker:
				Session::Answer(static_cast<std::uint32_t>(a_command.id), Protocol::JoinVerdict::kBan);
				break;
			case Kind::kReport:
				BugReport::WriteSoon(BugReport::Why::kAsked);  // off the main thread: the HUD says when it is written
				break;

			case Kind::kHorseBack:
				Horses::CallBack();
				closing = true;
				closeBy = a_now + CLOSE_WITHIN;
				break;
			case Kind::kBring:
				Bring::Ask();  // the next frame of the session sends it (and says how many, or why not)
				closing = true;
				closeBy = a_now + CLOSE_WITHIN;
				break;
			case Kind::kCross:
				Crossings::Cross();  // goes once this menu is closed, or says why not
				closing = true;
				closeBy = a_now + CLOSE_WITHIN;
				break;
			case Kind::kGoTo:
				GoTo::Ask(static_cast<std::uint32_t>(a_command.id));  // goes once this menu is closed, or says why not
				closing = true;
				closeBy = a_now + CLOSE_WITHIN;
				break;
			case Kind::kMute:
				Chat::Mute(static_cast<std::uint32_t>(a_command.id), !Chat::Muted(static_cast<std::uint32_t>(a_command.id)));
				break;
			case Kind::kHouseFriend:
				Houses::Choose(static_cast<std::uint32_t>(a_command.id), !Houses::Chosen(static_cast<std::uint32_t>(a_command.id)));
				break;
			case Kind::kChestRule:
				if (const auto rule = std::ranges::find(Settings::HOUSE_RULES, a_command.value); rule != Settings::HOUSE_RULES.end()) {
					if (const auto note = HouseChests::Claim(static_cast<RE::FormID>(a_command.id), static_cast<ClaimRules::Rule>(rule - Settings::HOUSE_RULES.begin()))) {
						Session::Tell(*note);
					}
				}
				break;
			case Kind::kSay:
				if (!Chat::Say(a_command.value)) {
					Chat::KeepDraft(a_command.value);
					Session::Tell(Text::Note{ "chat.not_sent" });
				}
				if (!a_command.close) {
					break;
				}
				[[fallthrough]];
			case Kind::kClose:
				// The game's own handlers take a key as it comes up: with the menu gone by then, the Esc that closed it
				// would open the pause menu. So it stays until the key is let go.
				closing = true;
				closeBy = a_now + CLOSE_WITHIN;
				break;
			}
		}

		std::optional<Key> KeyOf(const Input& a_input)
		{
			if (a_input.device == RE::INPUT_DEVICE::kKeyboard) {
				if (a_input.code == Config::Get().menuKey && !model.Typing()) {
					return Key::kClose;
				}
				switch (a_input.code) {
				case 0x01:
					return Key::kBack;
				case 0x0F:
					return model.Typing() ? std::nullopt : std::optional{ Key::kBack };
				case 0x1C:
				case 0x9C:
					return Key::kSelect;
				case 0x0E:
					return Key::kErase;
				case 0xC8:
					return Key::kUp;
				case 0xD0:
					return Key::kDown;
				case 0xCB:
					return Key::kLeft;
				case 0xCD:
					return Key::kRight;
				case 0xC9:
					return Key::kPageUp;
				case 0xD1:
					return Key::kPageDown;
				case 0xC7:
					return Key::kHome;
				case 0xCF:
					return Key::kEnd;
				default:
					return std::nullopt;
				}
			}
			if (a_input.device == RE::INPUT_DEVICE::kGamepad) {  // XInput's buttons
				switch (a_input.code) {
				case 0x0001:
					return Key::kUp;
				case 0x0002:
					return Key::kDown;
				case 0x0004:
					return Key::kLeft;
				case 0x0008:
					return Key::kRight;
				case 0x1000:
					return Key::kSelect;
				case 0x2000:
					return Key::kBack;
				default:
					return std::nullopt;
				}
			}
			return std::nullopt;
		}

		bool Repeats(Key a_key)
		{
			return a_key == Key::kUp || a_key == Key::kDown || a_key == Key::kPageUp || a_key == Key::kPageDown || a_key == Key::kErase;
		}

		void Press(Key a_key, Clock::time_point a_now)
		{
			if (const auto command = model.Press(a_key, Look(a_now))) {
				Do(*command, a_now);
			}
		}

		std::pair<float, float> CursorOnStage()
		{
			const auto mouse = RE::MenuCursor::GetSingleton();
			return mouse ? MenuModel::OnStage(mouse->cursorPosX, mouse->cursorPosY, mouse->screenWidthX, mouse->screenWidthY) : std::pair{ -1.0f, -1.0f };
		}

		std::optional<std::size_t> RowUnderCursor()
		{
			const auto [x, y] = CursorOnStage();
			return MenuModel::RowAt(x, y);
		}

		void Take(const Input& a_input, Clock::time_point a_now)
		{
			const bool keyboard = a_input.device == RE::INPUT_DEVICE::kKeyboard;
			if (keyboard && (a_input.code == 0x1D || a_input.code == 0x9D) && a_input.kind != Input::Kind::kChar) {
				control = a_input.kind != Input::Kind::kUp;
			}
			if (a_input.kind == Input::Kind::kDown) {
				opener.KeyDown();
			} else if (keyboard && a_input.kind == Input::Kind::kUp && a_input.code == openerKey) {
				opener.KeyUp();
			}
			if (closing) {
				if (a_input.kind == Input::Kind::kUp && a_input.code == last.code && a_input.device == last.device) {
					closeBy = a_now;
				}
				return;
			}
			switch (a_input.kind) {
			case Input::Kind::kChar:
				if (!control && opener.Takes()) {
					model.Type(Utf8(a_input.code));
				}
				return;
			case Input::Kind::kStick:
				gamepad = gamepad || a_input.value != 0;
				if (stick != a_input.value) {
					stick = a_input.value;
					stickAt = a_now + REPEAT_AFTER;
					if (stick != 0) {
						Press(stick < 0 ? Key::kUp : Key::kDown, a_now);
					}
				}
				return;
			case Input::Kind::kUp:
				return;
			case Input::Kind::kHeld:
				if (const auto key = KeyOf(a_input); key && Repeats(*key) && a_input.code == last.code && a_input.device == last.device && a_now >= repeatAt) {
					repeatAt = a_now + REPEAT_EVERY;
					Press(*key, a_now);
				}
				return;
			case Input::Kind::kDown:
				break;
			}
			last = a_input;
			repeatAt = a_now + REPEAT_AFTER;
			gamepad = a_input.device == RE::INPUT_DEVICE::kGamepad;
			if (a_input.device == RE::INPUT_DEVICE::kMouse) {
				if (a_input.code == 8 || a_input.code == 9) {  // the wheel
					model.Scroll(a_input.code == 8 ? -3 : 3, Look(a_now));
				} else if (a_input.code == 1) {
					Press(Key::kBack, a_now);
				} else if (const auto row = a_input.code == 0 ? RowUnderCursor() : std::nullopt) {
					if (const auto command = model.Click(*row, Look(a_now))) {
						Do(*command, a_now);
					}
				}
				return;
			}
			if (model.WaitingForKey() && keyboard) {
				if (a_input.code == 0x01) {
					Press(Key::kBack, a_now);
				} else if (const auto command = model.Pressed(a_input.code)) {
					Do(*command, a_now);
				}
				return;
			}
			if (model.Typing() && control && keyboard && a_input.code == 0x2F) {  // Ctrl+V
				model.Type(Clipboard());
				return;
			}
			if (const auto key = KeyOf(a_input)) {
				Press(*key, a_now);
			}
		}

		void Show(Clock::time_point a_now)
		{
			auto                   next = model.Show(Look(a_now), gamepad);
			const std::scoped_lock held{ lock };
			dirty = dirty || !(next == view);
			view = std::move(next);
		}

		std::string Describe()
		{
			const auto  shown = model.Show(Look(Clock::now()), gamepad);
			std::string rows;
			for (const auto& row : shown.rows) {
				rows += std::format("{}{}{}{}", rows.empty() ? "" : ",", row.id, row.enabled ? "" : "(off)", row.personal || row.value.empty() ? std::string{} : ":" + row.value);
			}
			const auto [x, y] = CursorOnStage();
			const auto controls = RE::PlayerControls::GetSingleton();
			return std::format("open={} page={} focus={} top={} typing={} waiting={} movie={} titleWidth={} cursor={:.0f},{:.0f} held={} problem={} rows={}", open ? 1 : 0,
				MenuModel::PageName(model.At()), shown.rows.empty() ? std::string{ "-" } : shown.rows[shown.focus].id, shown.top, model.Typing() ? 1 : 0,
				model.WaitingForKey() ? 1 : 0, movieFailed ? "failed" : "ok", titleWidth.load(), x, y, controls && controls->data.remapMode ? 1 : 0,
				Session::Problem().empty() ? 0 : 1, rows);
		}
	}

	void Install()
	{
		const auto ui = RE::UI::GetSingleton();
		const auto devices = RE::BSInputDeviceManager::GetSingleton();
		if (!ui || !devices) {
			logs::warn("Menu: the game's UI or input was not found; there is no menu");
			return;
		}
		static InputSink sink;
		ui->Register(NAME, CoopMenu::Create);
		devices->AddEventSink(&sink);
		installed = true;
		const auto key = Config::Get().menuKey;
		logs::info("Menu: {}", key == 0 ? "ready, with no key to open it (iKeyMenu = 0)"s : std::format("ready, key {} opens it", key));
	}

	void SteamAnswered()
	{
		steamBy = {};
	}

	void Frame()
	{
		if (!installed) {
			return;
		}
		const auto now = Clock::now();
		if (steamBy != Clock::time_point{}) {
			if (Session::Active()) {
				steamBy = {};
			} else if (now >= steamBy && Steam::LinkDown()) {
				steamBy = {};  // asked for again once it is back (Steam)
				Session::Tell(Text::Note{ "notice.steam_down" });
			} else if (now >= steamBy) {
				steamBy = {};
				logs::warn("Menu: Steam did not put us in the friend's lobby");
				Session::Tell(Text::Note{ "notice.no_answer" });
			}
		}
		std::vector<Input> taken;
		if (!asked) {
			{
				const std::scoped_lock held{ lock };
				taken.swap(inputs);
			}
			for (const auto& input : taken) {
				const bool down = input.kind == Input::Kind::kDown && input.device == RE::INPUT_DEVICE::kKeyboard;
				if (asked) {
					if (input.kind == Input::Kind::kUp && input.code == openerKey) {
						opener.KeyUp();  // a tap: down and up in one tick
					}
				} else if (down && input.code == Config::Get().menuKey) {
					Open();
				} else if (down && input.code == Config::Get().chatKey && Open(true)) {
					openerKey = input.code;
					opener.Opened();
				}
			}
			return;
		}

		const auto ui = RE::UI::GetSingleton();
		if (!ui->IsMenuOpen(NAME)) {
			if (open) {
				Closed("hidden");
			} else if (now - askedAt > OPEN_WITHIN) {
				Closed("the game did not show it");
			}
			return;
		}
		open = true;
		if (movieFailed) {
			const auto      file = std::format("Data/Interface/{}.swf", MOVIE);
			std::error_code ec;
			const bool      there = std::filesystem::exists(file, ec);
			const auto      ini = RE::INISettingCollection::GetSingleton();
			const auto      setting = ini ? ini->GetSetting("bInvalidateOlderFiles:Archive") : nullptr;
			const auto      letIn = setting ? std::optional{ setting->GetBool() } : std::nullopt;
			logs::error("Menu: {}", MenuMovie::LogOf(file, there, letIn));
			Session::Tell(Text::Note{ std::string{ MenuMovie::NoticeOf(MenuMovie::WhyNot(there, letIn)) } });
			Hide();
			Closed("no movie");
			return;
		}
		if (model.GoesFor(ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME), ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME))) {
			Hide();
			return;
		}
		HoldControls(true);  // a load or another menu may have let go of them

		const bool inSession = Session::Active();
		if (std::exchange(wasInSession, inSession) != inSession) {
			if (const auto command = model.SessionChanged(now)) {
				Do(*command, now);
			}
		}
		if (now >= nextScan && model.At() == MenuModel::Page::kFriends) {
			nextScan = now + 1s;
			Scan();
		}
		{
			const std::scoped_lock held{ lock };
			taken.swap(inputs);
		}
		for (const auto& input : taken) {
			Take(input, now);
		}
		if (model.WantsDraft() && !closing) {
			model.Type(Chat::TakeDraft());
		}
		if (stick != 0 && now >= stickAt && !closing) {
			stickAt = now + REPEAT_EVERY;
			Press(stick < 0 ? Key::kUp : Key::kDown, now);
		}
		if (const auto mouse = RE::MenuCursor::GetSingleton(); mouse && !closing) {
			const std::pair at{ mouse->cursorPosX, mouse->cursorPosY };
			if (std::exchange(cursor, at) != at) {
				if (const auto row = RowUnderCursor()) {
					model.Point(*row, Look(now));
				}
			}
		}
		if (closing && now >= closeBy) {
			Hide();
			return;
		}
		SetTextInput(model.Typing() && !closing);
		Show(now);
	}

	bool OpenRest()
	{
		if (!Open()) {
			return false;
		}
		model.OpenRest();
		return true;
	}

	bool OpenCrossing()
	{
		if (!Open()) {
			return false;
		}
		model.OpenCrossing();
		return true;
	}

	bool IsOpen()
	{
		return open;
	}

	bool OpenChat()
	{
		return Open(true);
	}

	bool ShowsChat()
	{
		return open && model.At() == MenuModel::Page::kChat;
	}

	std::string Command(std::string_view a_args)
	{
		const auto word = [&] {
			a_args.remove_prefix((std::min)(a_args.size(), a_args.find_first_not_of(' ')));
			const auto out = a_args.substr(0, a_args.find(' '));
			a_args.remove_prefix(out.size());
			return out;
		};
		const auto what = word();
		if (what == "open") {
			return Open() ? "opening" : asked ? "open already" : "not now: a menu, a load or a text box is up";
		}
		if (what == "close") {
			if (!asked) {
				return "not open";
			}
			Hide();
			return "closing";
		}
		if (what == "page") {
			const TextShowRules::Page page{ std::string{ word() }, std::string{ word() } };
			if (!TextShowRules::IsPage(page.name) || (!page.notice.empty() && !TextShowRules::Known(page.notice))) {
				return "error: menu page <lost|opening> [<key of a notice>]";
			}
			if (!asked && !Open()) {
				return "not now: a menu, a load or a text box is up";
			}
			staged = page;
			return TextShowRules::Walk(model, page) ? "showing" : "error: no such row";
		}
		if (what == "press") {
			if (!open) {
				return "not open";
			}
			constexpr std::pair<std::string_view, Key> KEYS[] = { { "up", Key::kUp }, { "down", Key::kDown }, { "left", Key::kLeft }, { "right", Key::kRight },
				{ "pageup", Key::kPageUp }, { "pagedown", Key::kPageDown }, { "home", Key::kHome }, { "end", Key::kEnd }, { "select", Key::kSelect }, { "back", Key::kBack } };
			for (auto name = word(); !name.empty(); name = word()) {
				// to:<row id>: down until that row has the focus, as the arrow key goes; rows come and go with the session
				if (name.starts_with("to:")) {
					const auto focused = [&] {
						const auto shown = model.Show(Look(Clock::now()), gamepad);
						return shown.rows.empty() ? std::string{} : shown.rows[shown.focus].id;
					};
					for (std::size_t left = model.Show(Look(Clock::now()), gamepad).rows.size(); left != 0 && focused() != name.substr(3); --left) {
						last = {};
						Press(Key::kDown, Clock::now());
					}
					if (focused() != name.substr(3)) {
						return "error: no such row";
					}
					continue;
				}
				const auto it = std::ranges::find(KEYS, name, &std::pair<std::string_view, Key>::first);
				if (it == std::end(KEYS)) {
					return "no such key";
				}
				last = {};
				model.Unhurried();
				Press(it->second, Clock::now());
			}
			return Describe();
		}
		if (!what.empty() && what != "describe") {
			return "menu [open | close | page <lost|opening> [<notice key>] | press <up|down|left|right|pageup|pagedown|home|end|select|back|to:<row id>> [...]]";
		}
		return Describe();
	}
}
