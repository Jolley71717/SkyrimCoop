#pragma once

#include "game/ChatRules.h"
#include "game/MenuRows.h"

#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The mod's menu (Menu.h) without the game: its pages, where the player is in them, what a key or a click does, and what
// the game is then asked to do. Menu.cpp gives it what there is to show (World), draws the View and carries out the
// commands. No game here, so the tests walk through all of it.
//
// After F4Multiplayer's menu (src/game/UiPages, UiPanel): the same pages and the same order.
namespace MenuModel
{
	enum class Role : std::uint8_t
	{
		kNone,
		kHost,
		kFriend,
	};

	struct Friend
	{
		std::string   name;
		std::uint64_t lobby = 0;
	};

	// Another player in the session, as the chat has them.
	struct Player
	{
		std::uint32_t id = 0;
		std::string   name;
		bool          muted = false;
	};

	// What the menu shows of the game and the session.
	struct World
	{
		Role                     role = Role::kNone;
		bool                     welcomed = false;  // in the session (else still joining)
		bool                     trying = false;    // the session was lost, and is tried again by itself
		std::vector<std::string> others;            // the other players' names
		std::vector<Player>          players;       // ... and for the page that mutes them
		std::vector<ChatRules::Line> chat;          // the lines to look back over, oldest first
		int                      pingMs = -1;
		bool                     inWorld = false;  // a save is loaded
		bool                     steam = false;    // Steam can be used
		bool                     lobby = false;    // our lobby is open: friends can be invited
		bool                     looked = false;   // Steam has answered about the friends
		std::vector<Friend>      friends;          // those who host now
		bool                     asking = false;   // Steam is asked to put us in a friend's session
		std::string              notice;           // the last thing that went wrong, "" for nothing
		Settings::Values         settings;         // as the file has them (Config::Saved)
	};

	// What the game is asked to do.
	struct Command
	{
		enum class Kind : std::uint8_t
		{
			kHost,
			kInvite,
			kLookForFriends,
			kJoinFriend,   // lobby
			kJoinAddress,  // value: written to the settings first, then joined
			kLeave,
			kWrite,  // key = value in the settings
			kSay,    // value: a line for the chat; close: the chat was opened for it alone, and is done
			kMute,   // player, or no longer
			kClose,
		};
		Kind          kind = Kind::kClose;
		std::string   key;
		std::string   value;
		std::uint64_t lobby = 0;
		std::uint32_t player = 0;
		bool          close = false;

		friend bool operator==(const Command&, const Command&) = default;
	};

	enum class Key : std::uint8_t
	{
		kUp,
		kDown,
		kLeft,
		kRight,
		kPageUp,
		kPageDown,
		kHome,
		kEnd,
		kSelect,
		kBack,
		kErase,
		kClose,  // the key that opened the menu
	};

	enum class Page : std::uint8_t
	{
		kMain,
		kFriends,
		kStop,  // "stop hosting?", when friends are in the game
		kSettings,
		kOptions,  // one setting's, as a list
		kChat,     // the last lines, and one being typed
		kPlayers,  // the others, to mute
	};

	// One row as the screen has it.
	struct Row
	{
		std::string id;  // for the tests and the developer channel; never a name
		std::string label;
		std::string value;
		std::string what;
		bool        enabled = true;
		bool        personal = false;  // the label or the value may name somebody: the developer channel leaves it out
	};

	// What is drawn.
	struct View
	{
		Page             page = Page::kMain;
		std::string      title;
		std::string      body;
		std::string      notice;
		std::vector<Row> rows;
		std::size_t      focus = 0;
		std::size_t      top = 0;  // the first row on the screen
		std::string      what;     // of the row the player is on
		std::string      keys;     // the line at the bottom
		bool             typing = false;
		std::vector<ChatRules::Line> chat;  // kChat: the lines down to the last one shown, oldest first

		friend bool operator==(const View& a_a, const View& a_b)
		{
			const auto same = [](const Row& a_x, const Row& a_y) { return a_x.label == a_y.label && a_x.value == a_y.value && a_x.enabled == a_y.enabled; };
			return a_a.page == a_b.page && a_a.title == a_b.title && a_a.body == a_b.body && a_a.notice == a_b.notice && a_a.focus == a_b.focus && a_a.top == a_b.top &&
			       a_a.what == a_b.what && a_a.keys == a_b.keys && a_a.chat == a_b.chat && std::ranges::equal(a_a.rows, a_b.rows, same);
		}
	};

	inline constexpr std::size_t ROWS_SHOWN = 11;
	inline constexpr std::size_t CHAT_PAGE = 5;    // lines a Page Up goes back
	inline constexpr std::size_t CHAT_DRAWN = 20;  // more never fit

	// Where things are on the menu's own 1280 by 720 stage, which the game fits in the middle of any screen.
	namespace Layout
	{
		inline constexpr float WIDTH = 1280, HEIGHT = 720;
		inline constexpr float LEFT = 260, TOP = 50, RIGHT = 1020, BOTTOM = 670;
		inline constexpr float INSET = 28;
		inline constexpr float ROWS_TOP = 232, ROW = 27;
	}

	// The row at a place on the stage, counted from the first on the screen.
	inline std::optional<std::size_t> RowAt(float a_x, float a_y)
	{
		if (a_x < Layout::LEFT || a_x >= Layout::RIGHT || a_y < Layout::ROWS_TOP || a_y >= Layout::ROWS_TOP + Layout::ROW * ROWS_SHOWN) {
			return std::nullopt;
		}
		return static_cast<std::size_t>((a_y - Layout::ROWS_TOP) / Layout::ROW);
	}

	// A place on a screen of a_width by a_height pixels, on the stage.
	inline std::pair<float, float> OnStage(float a_x, float a_y, float a_width, float a_height)
	{
		const auto scale = (std::min)(a_width / Layout::WIDTH, a_height / Layout::HEIGHT);
		if (!(scale > 0)) {
			return { -1.0f, -1.0f };
		}
		return { (a_x - (a_width - Layout::WIDTH * scale) / 2) / scale, (a_y - (a_height - Layout::HEIGHT * scale) / 2) / scale };
	}

	// The name of a key by its scan code, as Windows has it (Menu.cpp) or a test.
	using KeyName = std::function<std::string(std::uint32_t)>;

	class Model
	{
	public:
		explicit Model(KeyName a_keyName = {}) :
			keyName(std::move(a_keyName))
		{}

		// Back on the first page, nothing being typed.
		void Open()
		{
			pages.assign(1, { Page::kMain });
			editor.reset();
			waitingFor = {};
		}

		// The chat alone, with a line to type at once: from its key.
		void OpenChat()
		{
			Open();
			pages.assign(1, { Page::kChat });
			editor = Editor{ .chat = true };
		}

		[[nodiscard]] Page At() const { return pages.back().page; }
		[[nodiscard]] bool Typing() const { return editor.has_value(); }
		[[nodiscard]] bool WaitingForKey() const { return !waitingFor.empty(); }

		[[nodiscard]] View Show(const World& a_world, bool a_gamepad = false)
		{
			View view;
			view.page = At();
			view.rows = Rows(a_world);
			view.title = Title();
			view.body = Body(a_world);
			view.notice = a_world.notice;
			auto& at = pages.back();
			at.focus = view.rows.empty() ? 0 : (std::min)(at.focus, view.rows.size() - 1);
			at.top = (std::min)(at.top, at.focus);
			if (at.focus >= at.top + ROWS_SHOWN) {
				at.top = at.focus - ROWS_SHOWN + 1;
			}
			if (view.rows.size() > ROWS_SHOWN) {
				at.top = (std::min)(at.top, view.rows.size() - ROWS_SHOWN);
			} else {
				at.top = 0;
			}
			view.focus = at.focus;
			view.top = at.top;
			if (at.focus < view.rows.size()) {
				view.what = view.rows[at.focus].what;
			}
			view.typing = Typing();
			if (at.page == Page::kChat) {
				const auto end = ChatEnd(a_world);
				const auto first = end - (std::min)(end, CHAT_DRAWN);
				view.chat.assign(a_world.chat.begin() + static_cast<std::ptrdiff_t>(first), a_world.chat.begin() + static_cast<std::ptrdiff_t>(end));
				view.keys = Text::Get("chat.keys");
				return view;
			}
			view.keys = Text::Get(WaitingForKey() ? "menu.keys_press" : Typing() ? "menu.keys_typing" : a_gamepad ? "menu.keys_pad" : "menu.keys");
			return view;
		}

		[[nodiscard]] std::optional<Command> Press(Key a_key, const World& a_world)
		{
			if (a_key == Key::kClose) {
				return Command{ Command::Kind::kClose };
			}
			if (WaitingForKey()) {  // the key itself comes through Pressed
				if (a_key == Key::kBack) {
					waitingFor = {};
				}
				return std::nullopt;
			}
			if (At() == Page::kChat) {
				return PressChat(a_key, a_world);
			}
			if (editor) {
				return PressTyping(a_key);
			}
			const auto rows = Rows(a_world);
			auto&      at = pages.back();
			const auto last = rows.empty() ? 0 : rows.size() - 1;
			at.focus = (std::min)(at.focus, last);
			switch (a_key) {
			case Key::kUp:
				at.focus = at.focus == 0 ? last : at.focus - 1;
				return std::nullopt;
			case Key::kDown:
				at.focus = at.focus == last ? 0 : at.focus + 1;
				return std::nullopt;
			case Key::kPageUp:
				at.focus -= (std::min)(at.focus, ROWS_SHOWN - 1);
				return std::nullopt;
			case Key::kPageDown:
				at.focus = (std::min)(last, at.focus + ROWS_SHOWN - 1);
				return std::nullopt;
			case Key::kHome:
				at.focus = 0;
				return std::nullopt;
			case Key::kEnd:
				at.focus = last;
				return std::nullopt;
			case Key::kBack:
				return Back();
			case Key::kSelect:
			case Key::kLeft:
			case Key::kRight:
				if (at.focus < rows.size() && rows[at.focus].enabled) {
					return Choose(rows[at.focus].id, a_key, a_world);
				}
				return std::nullopt;
			default:
				return std::nullopt;
			}
		}

		// The mouse is over a row (counted from the first on the screen).
		void Point(std::size_t a_shown, const World& a_world)
		{
			if (!editor && !WaitingForKey() && pages.back().top + a_shown < Rows(a_world).size()) {
				pages.back().focus = pages.back().top + a_shown;
			}
		}

		[[nodiscard]] std::optional<Command> Click(std::size_t a_shown, const World& a_world)
		{
			if (editor || WaitingForKey() || pages.back().top + a_shown >= Rows(a_world).size()) {
				return std::nullopt;
			}
			Point(a_shown, a_world);
			return Press(Key::kSelect, a_world);
		}

		// The wheel moves the list, and the row the player is on with it.
		void Scroll(int a_rows, const World& a_world)
		{
			if (At() == Page::kChat) {
				ScrollChat(a_rows, a_world);
				return;
			}
			const auto count = Rows(a_world).size();
			if (editor || WaitingForKey() || count <= ROWS_SHOWN) {
				return;
			}
			auto&      at = pages.back();
			const auto most = static_cast<int>(count - ROWS_SHOWN);
			at.top = static_cast<std::size_t>(std::clamp(static_cast<int>(at.top) + a_rows, 0, most));
			at.focus = std::clamp(at.focus, at.top, at.top + ROWS_SHOWN - 1);
		}

		// A typed (or pasted) text, UTF-8.
		void Type(std::string_view a_text)
		{
			if (!editor) {
				return;
			}
			if (editor->chat) {
				editor->text = ChatText::Clean(editor->text + std::string{ a_text }, true);
				return;
			}
			const auto* row = MenuRows::Find(editor->key);
			const bool  number = row && row->kind == MenuRows::Kind::kNumber;
			std::string clean;
			for (const char c : a_text) {
				if (number ? (c >= '0' && c <= '9') : (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F)) {
					clean += c;
				}
			}
			const auto room = MenuRows::MaxLength(editor->key) - (std::min)(editor->text.size(), MenuRows::MaxLength(editor->key));
			editor->text += Protocol::Utf8Prefix(clean, room);
			editor->wrong = false;
		}

		// A keyboard key was pressed while one is waited for; nothing when it can't be the menu's.
		[[nodiscard]] std::optional<Command> Pressed(std::uint32_t a_code)
		{
			if (!WaitingForKey() || !MenuRows::CanBeMenuKey(a_code)) {
				return std::nullopt;
			}
			return Command{ .kind = Command::Kind::kWrite, .key = std::string{ std::exchange(waitingFor, {}) }, .value = std::to_string(a_code) };
		}

		// The chat's line is there and empty: a text the server refused can go back in it.
		[[nodiscard]] bool WantsDraft() const { return editor && editor->chat && editor->text.empty(); }

		// What is typed in the chat, for a menu that goes without its player's word (a load): "" for nothing.
		[[nodiscard]] std::string Draft() const { return editor && editor->chat ? ChatText::Clean(editor->text) : std::string{}; }

		// Whether the menu goes for what has come up over it: a load, and on the chat's page a message box, which would take
		// the Enter that sends a line for its answer. What was typed is kept (Draft).
		[[nodiscard]] bool GoesFor(bool a_loading, bool a_messageBox) const { return a_loading || (a_messageBox && At() == Page::kChat); }

		// The player left the session, or got in one: the page that asked about it is over. The chat opened by its key goes
		// with its menu.
		[[nodiscard]] std::optional<Command> SessionChanged()
		{
			if (At() == Page::kChat || At() == Page::kPlayers) {
				editor.reset();
				return Back();
			}
			if (!editor && (At() == Page::kFriends || At() == Page::kStop)) {
				pages.resize(1);
				pages.back().focus = 0;
			}
			return std::nullopt;
		}

	private:
		struct Place
		{
			Page             page = Page::kMain;
			std::size_t      focus = 0;
			std::size_t      top = 0;
			std::string_view key;  // kOptions: the setting's
			std::uint64_t    line = 0;  // kChat: the last line shown, by its number; 0: the newest there is
		};
		struct Editor
		{
			std::string key;
			std::string text;
			bool        wrong = false;  // Enter was pressed on what can't be the setting
			bool        join = false;   // the address: join it
			bool        chat = false;   // a line of the chat
		};

		void Go(Page a_page, std::string_view a_key = {}, std::size_t a_focus = 0) { pages.push_back({ a_page, a_focus, 0, a_key }); }

		std::optional<Command> Back()
		{
			if (pages.size() == 1) {
				return Command{ Command::Kind::kClose };
			}
			pages.pop_back();
			return std::nullopt;
		}

		// How many of the lines there are down to the last one shown.
		[[nodiscard]] std::size_t ChatEnd(const World& a_world) const
		{
			const auto shown = pages.back().line;
			if (shown == 0) {
				return a_world.chat.size();
			}
			const auto after = std::ranges::upper_bound(a_world.chat, shown, {}, &ChatRules::Line::number);
			return (std::max)(static_cast<std::size_t>(after - a_world.chat.begin()), (std::min)(a_world.chat.size(), std::size_t{ 1 }));
		}

		// Down to the newest line follows the lines as they come; anywhere else stays where it is.
		void ScrollChat(int a_lines, const World& a_world)
		{
			if (a_world.chat.empty()) {
				return;
			}
			const auto count = static_cast<int>(a_world.chat.size());
			const auto end = std::clamp(static_cast<int>(ChatEnd(a_world)) + a_lines, 1, count);
			pages.back().line = end == count ? 0 : a_world.chat[static_cast<std::size_t>(end - 1)].number;
		}

		std::optional<Command> PressChat(Key a_key, const World& a_world)
		{
			switch (a_key) {
			case Key::kUp:
				ScrollChat(-1, a_world);
				return std::nullopt;
			case Key::kDown:
				ScrollChat(1, a_world);
				return std::nullopt;
			case Key::kPageUp:
				ScrollChat(-static_cast<int>(CHAT_PAGE), a_world);
				return std::nullopt;
			case Key::kPageDown:
				ScrollChat(static_cast<int>(CHAT_PAGE), a_world);
				return std::nullopt;
			case Key::kErase:
				return editor ? PressTyping(a_key) : std::nullopt;
			case Key::kBack:
				editor.reset();
				return Back();
			case Key::kSelect:
				if (const auto text = Draft(); !text.empty()) {
					editor->text.clear();
					pages.back().line = 0;  // to see it come
					return Command{ .kind = Command::Kind::kSay, .value = text, .close = pages.size() == 1 };
				}
				editor.reset();
				return Back();
			default:
				return std::nullopt;
			}
		}

		std::optional<Command> PressTyping(Key a_key)
		{
			if (a_key == Key::kBack) {
				editor.reset();
			} else if (a_key == Key::kErase) {
				auto& text = editor->text;
				while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) {
					text.pop_back();
				}
				if (!text.empty()) {
					text.pop_back();
				}
				editor->wrong = false;
			} else if (a_key == Key::kSelect) {
				const auto value = MenuRows::Typed(editor->key, editor->text);
				if (!value || (editor->join && value->empty())) {
					editor->wrong = true;
					return std::nullopt;
				}
				const auto command = Command{ .kind = editor->join ? Command::Kind::kJoinAddress : Command::Kind::kWrite, .key = editor->key, .value = *value };
				editor.reset();
				if (At() == Page::kOptions) {
					pages.pop_back();
				}
				return command;
			}
			return std::nullopt;
		}

		std::optional<Command> Choose(std::string_view a_id, Key a_key, const World& a_world)
		{
			const bool select = a_key == Key::kSelect;
			if (a_id.starts_with("set:")) {
				return ChooseSetting(*MenuRows::Find(a_id.substr(4)), a_key, a_world);
			}
			if (!select) {
				return std::nullopt;
			}
			if (a_id == "host") {
				return Command{ Command::Kind::kHost };
			}
			if (a_id == "invite") {
				return Command{ Command::Kind::kInvite };
			}
			if (a_id == "friends") {
				Go(Page::kFriends);
				return Command{ Command::Kind::kLookForFriends };
			}
			if (a_id == "again") {
				return Command{ Command::Kind::kLookForFriends };
			}
			if (a_id.starts_with("friend:")) {
				return Command{ .kind = Command::Kind::kJoinFriend, .lobby = a_world.friends.at(pages.back().focus).lobby };
			}
			if (a_id == "address") {
				editor = Editor{ .key = "sServerAddress", .text = a_world.settings.serverAddress, .join = true };
				return std::nullopt;
			}
			if (a_id == "leave" && a_world.role == Role::kHost && !a_world.others.empty()) {
				Go(Page::kStop, {}, 1);  // on "no"
				return std::nullopt;
			}
			if (a_id == "leave" || a_id == "yes") {
				return Command{ Command::Kind::kLeave };
			}
			if (a_id == "chat") {
				Go(Page::kChat);
				editor = Editor{ .chat = true };
				return std::nullopt;
			}
			if (a_id == "players") {
				Go(Page::kPlayers);
				return std::nullopt;
			}
			if (a_id.starts_with("player:")) {
				return Command{ .kind = Command::Kind::kMute, .player = a_world.players.at(pages.back().focus).id };
			}
			if (a_id == "settings") {
				Go(Page::kSettings);
				return std::nullopt;
			}
			if (a_id == "close") {
				return Command{ Command::Kind::kClose };
			}
			if (a_id == "type") {
				const auto key = std::string{ pages.back().key };
				const auto now = MenuRows::Value(key, a_world.settings);
				editor = Editor{ .key = key, .text = MenuRows::OptionOf(MenuRows::Options(*MenuRows::Find(key)), now) < 0 ? now : std::string{} };
				return std::nullopt;
			}
			if (a_id.starts_with("option:")) {
				const auto key = std::string{ pages.back().key };
				const auto options = MenuRows::Options(*MenuRows::Find(key));
				const auto value = options.at(pages.back().focus).value;
				pages.pop_back();
				return Command{ .kind = Command::Kind::kWrite, .key = key, .value = value };
			}
			return Back();  // "back" and "no"
		}

		std::optional<Command> ChooseSetting(const MenuRows::Row& a_row, Key a_key, const World& a_world)
		{
			const auto now = MenuRows::Value(a_row.key, a_world.settings);
			const auto options = MenuRows::Options(a_row);
			if (a_row.kind == MenuRows::Kind::kChoice) {
				const auto count = static_cast<int>(options.size());
				const auto at = (std::max)(0, MenuRows::OptionOf(options, now));
				const auto next = (at + (a_key == Key::kLeft ? count - 1 : 1)) % count;
				return Command{ .kind = Command::Kind::kWrite, .key = std::string{ a_row.key }, .value = options[static_cast<std::size_t>(next)].value };
			}
			if (a_key != Key::kSelect) {
				return std::nullopt;
			}
			if (a_row.kind == MenuRows::Kind::kList) {
				const auto at = MenuRows::OptionOf(options, now);
				Go(Page::kOptions, a_row.key, at < 0 ? 0 : static_cast<std::size_t>(at));
			} else if (a_row.kind == MenuRows::Kind::kKey) {
				waitingFor = a_row.key;
			} else {
				editor = Editor{ .key = std::string{ a_row.key }, .text = now };
			}
			return std::nullopt;
		}

		// What a setting is now, in the player's words.
		[[nodiscard]] std::string Shown(const MenuRows::Row& a_row, const World& a_world) const
		{
			const auto now = MenuRows::Value(a_row.key, a_world.settings);
			if (editor && editor->key == a_row.key) {
				return editor->text + "_";
			}
			switch (a_row.kind) {
			case MenuRows::Kind::kSecret:
				return Text::Get(now.empty() ? "value.none" : "value.set");
			case MenuRows::Kind::kKey:
				return waitingFor == a_row.key ? std::string{ "..." } : NameOfKey(static_cast<std::uint32_t>(std::stoul(now)));
			default:
				break;
			}
			const auto options = MenuRows::Options(a_row);
			const auto at = MenuRows::OptionOf(options, now);
			return at < 0 ? now : options[static_cast<std::size_t>(at)].label;
		}

		[[nodiscard]] std::string NameOfKey(std::uint32_t a_code) const
		{
			if (a_code == 0) {
				return Text::Get("value.none");
			}
			auto name = keyName ? keyName(a_code) : std::string{};
			return name.empty() ? std::to_string(a_code) : name;
		}

		[[nodiscard]] std::vector<Row> Rows(const World& a_world) const
		{
			std::vector<Row> rows;
			const auto       add = [&](std::string_view a_id, std::string_view a_text, std::string_view a_what = {}, bool a_enabled = true) -> Row& {
				return rows.emplace_back(Row{ std::string{ a_id }, Text::Get(a_text), {}, a_what.empty() ? std::string{} : Text::Get(a_what), a_enabled });
			};
			const auto& at = pages.back();
			switch (at.page) {
			case Page::kMain:
				if (a_world.trying) {
					add("leave", "menu.stop_trying", "menu.leave.what");
				} else if (a_world.role == Role::kNone) {
					add("host", "menu.host", "menu.host.what", a_world.inWorld);
					add("friends", "menu.join", a_world.steam ? "menu.join.what" : "menu.no_steam", a_world.steam);
					auto& address = add("address", "menu.address", editor && editor->wrong ? "menu.wrong" : "menu.address.what");
					address.personal = true;
					if (editor && editor->join) {
						address.value = editor->text + "_";
					}
				} else {
					if (a_world.role == Role::kHost) {
						add("invite", "menu.invite", a_world.steam ? "menu.invite.what" : "menu.no_steam", a_world.lobby);
						add("leave", "menu.stop", "menu.stop.what");
					} else {
						add("leave", "menu.leave", "menu.leave.what");
					}
				}
				if (a_world.role != Role::kNone && a_world.welcomed && !a_world.trying) {
					add("chat", "chat.title", "chat.what");
					add("players", "players.title", "players.what", !a_world.players.empty());
				}
				add("settings", "menu.settings", "menu.settings.what");
				add("close", "menu.close");
				break;
			case Page::kFriends:
				for (std::size_t i = 0; i < a_world.friends.size(); ++i) {
					rows.push_back({ "friend:" + std::to_string(i), a_world.friends[i].name, {}, Text::Get("menu.friend.what"), true, true });
				}
				add("again", "menu.again");
				add("back", "menu.back");
				break;
			case Page::kChat:
				rows.push_back({ .id = "say", .label = Text::Get("chat.say"), .value = ChatText::Literal(editor ? editor->text : std::string{}) + "_",
					.what = std::format("{}/{}", editor ? Name::Characters(editor->text) : 0, ChatText::MAX_CHARACTERS), .personal = true });
				break;
			case Page::kPlayers:
				for (const auto& player : a_world.players) {
					rows.push_back({ "player:" + std::to_string(player.id), ChatText::ShownName(player.name, player.id), player.muted ? Text::Get("players.muted") : std::string{},
						Text::Get("players.mute.what"), true, true });
				}
				add("back", "menu.back");
				break;
			case Page::kStop:
				add("yes", "menu.stop");
				add("back", "menu.back");
				break;
			case Page::kSettings:
				for (const auto& row : MenuRows::ROWS) {
					auto&      made = add("set:" + std::string{ row.key }, row.name, row.what);
					const bool wrong = editor && editor->key == row.key && editor->wrong;
					made.value = Shown(row, a_world);
					// A password's row says only whether there is one, until it is typed.
					made.personal = row.key == "sPlayerName" || (row.kind == MenuRows::Kind::kSecret && editor && editor->key == row.key);
					if (wrong) {
						made.what = Text::Get("menu.wrong");
					} else if (row.applies != MenuRows::Applies::kNow) {
						made.what += "\n" + Text::Get(row.applies == MenuRows::Applies::kNextSession ? "menu.next_session" : "menu.next_start");
					}
				}
				add("back", "menu.back");
				break;
			case Page::kOptions:
				{
					const auto& row = *MenuRows::Find(at.key);
					const auto  options = MenuRows::Options(row);
					const auto  now = MenuRows::OptionOf(options, MenuRows::Value(row.key, a_world.settings));
					for (std::size_t i = 0; i < options.size(); ++i) {
						rows.push_back({ "option:" + options[i].value, options[i].label, static_cast<int>(i) == now ? Text::Get("value.chosen") : std::string{}, Text::Get(row.what) });
					}
					if (row.key == "sPlayerName") {
						auto& typed = add("type", "menu.type_name", editor && editor->wrong ? std::string_view{ "menu.wrong" } : row.what);
						typed.value = editor ? editor->text + "_" : now < 0 ? a_world.settings.playerName : std::string{};
						typed.personal = true;
					}
					add("back", "menu.back");
				}
				break;
			}
			return rows;
		}

		[[nodiscard]] std::string Title() const
		{
			switch (At()) {
			case Page::kFriends:
				return Text::Get("menu.join");
			case Page::kStop:
				return Text::Get("menu.stop");
			case Page::kSettings:
				return Text::Get("menu.settings");
			case Page::kOptions:
				return Text::Get(MenuRows::Find(pages.back().key)->name);
			case Page::kChat:
				return Text::Get("chat.title");
			case Page::kPlayers:
				return Text::Get("players.title");
			case Page::kMain:
				break;
			}
			return "SkyrimCoop";
		}

		[[nodiscard]] std::string Body(const World& a_world) const
		{
			switch (At()) {
			case Page::kFriends:
				return !a_world.friends.empty() ? std::string{} : Text::Get(a_world.looked ? "menu.no_friends" : "menu.looking");
			case Page::kStop:
				return Text::Get("menu.stop.what");
			case Page::kChat:
				return a_world.chat.empty() ? Text::Get("chat.none") : std::string{};
			case Page::kPlayers:
				return Text::Get("players.what");
			case Page::kMain:
				break;
			default:
				return {};
			}
			std::string body;
			if (a_world.trying) {
				return Text::Get("menu.trying");
			}
			if (a_world.role == Role::kNone && a_world.asking) {
				return Text::Get("menu.joining");
			}
			if (a_world.role == Role::kNone) {
				return Text::Get(a_world.inWorld ? "menu.alone" : "menu.no_save");
			}
			if (!a_world.welcomed) {
				return Text::Get(a_world.role == Role::kHost ? "menu.starting" : "menu.joining");
			}
			body = Text::Get(a_world.role == Role::kHost ? "menu.hosting" : "menu.joined");
			if (a_world.pingMs >= 0 && a_world.role == Role::kFriend) {
				body += " " + Text::Format("menu.ping", { { "ms", a_world.pingMs } });
			}
			std::string names;
			for (const auto& name : a_world.others) {
				names += (names.empty() ? "" : ", ") + name;
			}
			body += "\n" + (names.empty() ? Text::Get("menu.nobody") : Text::Format("menu.with", { { "players", names } }));
			return body;
		}

		KeyName               keyName;
		std::vector<Place>    pages{ { Page::kMain } };
		std::optional<Editor> editor;
		std::string_view      waitingFor;  // the key of the setting whose new key is waited for (empty: none)
	};
}
