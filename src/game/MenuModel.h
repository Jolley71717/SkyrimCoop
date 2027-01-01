#pragma once

#include "game/ChatRules.h"
#include "game/ClaimRules.h"
#include "game/MenuRows.h"
#include "net/ModDiff.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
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

	// Another player in the session. mods: our mods against theirs (none: their list is not known).
	struct Player
	{
		std::uint32_t                              id = 0;
		std::string                                name;
		std::shared_ptr<const ModDiff::Difference> mods;
		bool                                       muted = false;  // what they type is not shown here
		bool                                       houseFriend = false;  // chosen for the chests of our player's houses
	};

	struct Ban
	{
		std::uint64_t id = 0;
		std::string   name;   // or its code
		std::string   since;  // the day
	};

	// Hosting: one who wants to join, and waits for the host's word.
	struct Request
	{
		std::uint32_t number = 0;
		std::string   name;           // as their game says it
		std::string   account;        // their Steam account's; "": not known
		bool          steam = false;  // else by address, and nothing says who they are
		std::optional<bool> steamFriend;  // on the host's Steam friends list; none: not known yet
		bool                away = false;  // their connection dropped: they come in once they are back
	};

	// A player in the waiting room of a new game together (docs/DESIGN.md, "Start new with friends").
	struct RoomMember
	{
		std::string name;
		bool        ready = false;
		bool        host = false;
		bool        us = false;
	};

	// The waiting room as the session has it (src/game/NewGame.h).
	struct Room
	{
		bool                    open = false;     // the host opened it: the page is there
		bool                    started = false;  // the new game was started: each player is in their own opening, or out of it
		bool                    canStart = false;  // every other player is ready (the host's start row)
		bool                    canBegin = false;  // it started without us, and our game is at its main menu
		std::vector<RoomMember> members;
	};

	// Sleep and wait together (src/game/Rest.h), as the menu needs it.
	struct Rest
	{
		bool               can = false;         // there is somebody to ask, and no ask stands
		bool               answerable = false;  // one stands, and our yes or no still counts
		bool               ours = false;        // it is our player's own
		Protocol::RestWord word = Protocol::RestWord::kNone;  // our player's answer to it
		std::string        lines;               // the ask in words, "" with none
	};

	// What the menu shows of the game and the session.
	// A quest took a friend, or our player, where no road leads (src/game/Crossings.h).
	struct Crossing
	{
		bool        go = false;
		bool        leave = false;
		std::string place;
		std::string who;  // go: the friend who is there, or nobody
		bool        landing = false;  // go: the end of a ride, where no follower comes along
		bool        later = false;    // ... of a later part of the story than our player's
		bool        book = false;     // ... whose way home is a book there, not this menu
	};

	// The container our player opened last, and who can use it (HouseChests::Last).
	struct Chest
	{
		std::uint32_t    id = 0;  // 0: none to show
		std::string      name;
		ClaimRules::Can  can = ClaimRules::Can::kNone;
		ClaimRules::Rule rule = ClaimRules::Rule::kEveryone;  // kSession: as the chests of our player's houses
		bool             ourHouse = false;
		bool             refills = false;
		std::string      owner;  // kTheirs: whose; kBoth: who else decides
	};

	struct World
	{
		Role                     role = Role::kNone;
		bool                     welcomed = false;  // in the session (else still joining)
		bool                     trying = false;    // the session was lost, and is tried again by itself
		std::vector<Player>      others;            // the other players
		std::vector<Ban>         bans;              // hosting: whom the host banned
		std::vector<Request>     requests;          // hosting: who wants to join
		bool                     waiting = false;   // joining: the host is asked
		std::vector<ChatRules::Line> chat;          // the lines to look back over, oldest first
		int                      pingMs = -1;
		bool                     apart = false;     // our player is in their own opening, apart from the others' world
		std::string              opening;           // the others who are in theirs
		bool                     inWorld = false;  // a save is loaded
		bool                     steam = false;    // Steam can be used
		bool                     lobby = false;    // our lobby is open: friends can be invited
		bool                     looked = false;   // Steam has answered about the friends
		std::vector<Friend>      friends;          // those who host now
		bool                     asking = false;   // Steam is asked to put us in a friend's session
		bool                     wrongPassword = false;  // the last host asked turned us away for the password
		std::string              notice;           // the last thing that went wrong, "" for nothing
		bool                     duels = false;    // the host allows them
		std::uint32_t            duelWith = 0;     // the player ours fights (0: none)
		std::uint32_t            duelAsks = 0;     // who asks ours for a duel
		std::uint32_t            duelAsked = 0;    // whom ours asked
		Chest                    chest;
		bool                     chosenChests = false;  // a container our player claims is for the friends chosen
		Settings::Values         settings;         // as the file has them (Config::Saved)
		std::string              version;          // the plugin's, for the About page
		std::string              report;           // the last bug report's file name; "" for none
		bool                     reportFailed = false;  // the last bug report could not be written
		Room                     room;             // the waiting room of a new game together
		Rest                     rest;
		Crossing                 crossing;
		bool                     horseLent = false;  // a friend rides a horse of our player's
		std::chrono::steady_clock::time_point now{};  // when this was looked at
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
			kKick,   // id: the player
			kBan,    // id: the player
			kUnban,  // id: the ban
			kDuelAsk,   // id: the player
			kDuelYes,   // id: who asked
			kDuelNo,    // id: who asked
			kDuelStop,  // the duel, or what was asked
			kLetIn,     // id: the request
			kTurnAway,  // id: the request
			kBanAsker,  // id: the request
			kReport,  // write a bug report (BugReport.h)
			kSay,    // value: a line for the chat; close: the chat was opened for it alone, and is done
			kMute,   // id: the player; or no longer
			kHouseFriend,  // id: the player; or no longer
			kChestRule,  // id: the container; value: its rule, as sHouses has them
			kClose,
			kTogether,       // host from the main menu and open the waiting room of a new game together
			kReady,          // value "true" or "false": our player is ready in the waiting room, or no longer
			kStartTogether,  // the host starts the new game in every game of the room
			kGoTo,   // id: the player to go to (src/game/GoTo.h), then close
			kCross,  // to where a quest took a friend, or home from there (src/game/Crossings.h), then close
			kHorseBack,  // call back what friends ride of our player's horses (src/game/Horses.h), then close
			kBring,  // ask every other player to come to ours (src/game/Bring.h), then close
			kBegin,  // our own new game, in a room that started without us (src/game/NewGame.h)
			kRestAsk,  // value: hours
			kRestNo,   // refuse, take a yes back, or give our own ask up
			kRestYes,
			kRestToo,  // yes, and our player sleeps or waits as well
		};
		Kind          kind = Kind::kClose;
		std::string   key;
		std::string   value;
		std::uint64_t lobby = 0;
		std::uint64_t id = 0;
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
		kRest,     // how many hours to ask for
		kCrossing, // whether our player goes after a friend whom a quest took away
		kAbout,    // the version, and the bug report
		kMods,     // the other players, and how many mods differ from each one's
		kModsOf,   // the mods that differ from one player's
		kPlayers,  // the other players, and for the host the banned ones' page
		kPlayer,   // one player: to mute, ask for a duel, and for the host to remove or ban
		kSure,     // hosting: "remove them?" or "ban them?"
		kBans,     // hosting: the banned players, to unban
		kRequests,  // hosting: who wants to join
		kRequest,   // hosting: one of them, to let in, turn away or ban
		kRoom,     // the waiting room of a new game together
		kChat,     // the last lines, and one being typed
	};

	inline constexpr Page LAST_PAGE = Page::kChat;

	// The page as the developer channel names it.
	[[nodiscard]] constexpr std::string_view PageName(Page a_page)
	{
		switch (a_page) {
		case Page::kMain:
			return "main";
		case Page::kFriends:
			return "friends";
		case Page::kStop:
			return "stop";
		case Page::kSettings:
			return "settings";
		case Page::kOptions:
			return "options";
		case Page::kAbout:
			return "about";
		case Page::kMods:
			return "mods";
		case Page::kModsOf:
			return "modsof";
		case Page::kPlayers:
			return "players";
		case Page::kPlayer:
			return "player";
		case Page::kSure:
			return "sure";
		case Page::kBans:
			return "bans";
		case Page::kRequests:
			return "requests";
		case Page::kRequest:
			return "request";
		case Page::kRoom:
			return "room";
		case Page::kChat:
			return "chat";
		case Page::kRest:
			return "rest";
		case Page::kCrossing:
			return "crossing";
		}
		return "unknown";
	}

	// One row as the screen has it.
	struct Row
	{
		std::string id;  // for the tests and the developer channel; never a name
		std::string label;
		std::string value;
		std::string what;
		bool        enabled = true;
		bool        personal = false;  // the label or the value may name somebody: the developer channel leaves it out
		std::uint64_t which = 0;       // what the id alone doesn't say: whose row it is, or which of two things it does now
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

	// After the rows changed: a key or a click meant for what was there before does nothing to what is there now.
	inline constexpr auto        SETTLE = std::chrono::milliseconds{ 500 };
	inline constexpr std::size_t ROWS_SHOWN = 11;
	inline constexpr std::size_t MODS_LISTED = 200;  // of one player's; the log names them all
	inline constexpr std::size_t CHAT_PAGE = 5;    // lines a Page Up goes back
	inline constexpr std::size_t CHAT_DRAWN = 20;  // more never fit
	inline constexpr std::size_t REST_HOURS_FIRST = 8;  // where the hours' page starts

	// Where things are on the menu's own 1280 by 720 stage, which the game fits in the middle of any screen.
	namespace Layout
	{
		inline constexpr float WIDTH = 1280, HEIGHT = 720;
		inline constexpr float LEFT = 260, TOP = 50, RIGHT = 1020, BOTTOM = 670;
		inline constexpr float INSET = 28;
		inline constexpr float ROWS_TOP = 232, ROW = 27;

		// Between the title and the rows, from TOP: the page's text, and under it the notice.
		inline constexpr float BODY_TOP = 72, NOTICE_TOP = 138, HEAD_END = ROWS_TOP - TOP;
		inline constexpr float BODY_HEIGHT = 68, NOTICE_HEIGHT = 44;
		inline constexpr float FIELD_MARGIN = 5;  // a field's own, above and below its text
		inline constexpr int   BODY_SIZES[] = { 18, 16, 14 };

		struct Head
		{
			int   size = BODY_SIZES[0];
			float body = BODY_HEIGHT;
			float noticeTop = NOTICE_TOP;

			friend bool operator==(const Head&, const Head&) = default;
		};

		// How the page's text and the notice share their place. a_body(size) is how high the text is at that size, a_notice how
		// high the notice is (0: none). A text of more lines than its place has takes what the notice leaves free, then smaller
		// letters; only one that is too long even so is cut.
		template <class F>
		[[nodiscard]] Head FitHead(F&& a_body, float a_notice)
		{
			const float notice = a_notice > 0 ? (std::min)(a_notice + FIELD_MARGIN, NOTICE_HEIGHT) : 0;
			const float room = HEAD_END - BODY_TOP - notice;
			for (const int size : BODY_SIZES) {
				const float needed = a_body(size) + FIELD_MARGIN;
				if (needed <= BODY_HEIGHT) {
					return { .size = size };
				}
				if (needed <= room) {
					return { size, needed, (std::max)(NOTICE_TOP, BODY_TOP + needed) };
				}
			}
			return { *std::rbegin(BODY_SIZES), room, BODY_TOP + room };
		}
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
			drawn.clear();
			editor.reset();
			waitingFor = {};
			came.reset();
		}

		// The chat alone, with a line to type at once: from its key.
		void OpenChat()
		{
			Open();
			pages.assign(1, { Page::kChat });
			editor = Editor{ .chat = true };
		}

		// On the page that asks for hours (our player opened the game's own Sleep/Wait menu with nobody asked).
		void OpenRest()
		{
			Open();
			Go(Page::kRest, {}, REST_HOURS_FIRST - 1);
		}

		// On the question whether our player goes after a friend; the mark on "not now".
		void OpenCrossing()
		{
			Open();
			Go(Page::kCrossing, {}, 1);
		}

		// The rows the mark may be moved onto on a page the player hasn't touched. A row not named here never is, so a new one is
		// safe until somebody has thought about it.
		[[nodiscard]] static bool TakesMark(std::string_view a_id)
		{
			using namespace std::string_view_literals;
			constexpr std::array ROW_IDS{ "mute"sv, "host"sv, "together"sv, "room"sv, "begin"sv, "bring"sv, "set:sPassword"sv, "again"sv, "back"sv };
			constexpr std::array LISTS{ "friend:"sv, "member:"sv, "player:"sv, "request:"sv, "mods:"sv, "mod:"sv };
			return std::ranges::find(ROW_IDS, a_id) != ROW_IDS.end() || std::ranges::any_of(LISTS, [&](auto a_list) { return a_id.starts_with(a_list); });
		}

		// The rows that end something, or send somebody away. (tests/MenuTests.cpp names every row there is, those that aren't
		// here too.)
		[[nodiscard]] static bool Ends(std::string_view a_id)
		{
			using namespace std::string_view_literals;
			constexpr std::array ROW_IDS{ "leave"sv, "yes"sv, "yes:kick"sv, "yes:ban"sv, "kick"sv, "ban"sv, "banasker"sv, "turnaway"sv, "duel:stop"sv, "duel:no"sv, "rest_no"sv };
			return std::ranges::find(ROW_IDS, a_id) != ROW_IDS.end() || a_id.starts_with("unban:");
		}

		// The rows on which neither a click nor Enter does anything for half a second after one brought their page: those that
		// Ends, the one that lets somebody in, and the one that takes our player to a friend.
		[[nodiscard]] static bool Waits(std::string_view a_id) { return Ends(a_id) || a_id == "letin" || a_id == "goto" || a_id == "cross"; }

		// The next key comes from no hand that could have pressed twice by mistake (the developer channel's).
		void Unhurried() { came.reset(); }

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
			Settle(view.rows, a_world.now);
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
			if (drawn.empty() || drawn.back().rows != at.seen || drawn.back().top != at.top) {
				drawn.push_back({ a_world.now, at.seen, at.top });
			}
			while (drawn.size() > 1 && drawn[1].since + SETTLE <= a_world.now) {
				drawn.erase(drawn.begin());
			}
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
			const auto depth = pages.size();
			auto       command = PressOn(a_key, a_world);
			if (pages.size() != depth) {
				drawn.clear();  // they went to this page themselves: nothing moved under them
				if (a_key == Key::kSelect) {
					came = Came{ a_world.now, command && command->kind == Command::Kind::kJoinFriend };
				}
			}
			return command;
		}

		// The mouse is over a row (counted from the first on the screen).
		void Point(std::size_t a_shown, const World& a_world)
		{
			const auto rows = Rows(a_world);
			if (!editor && !WaitingForKey() && pages.back().top + a_shown < rows.size()) {
				Settle(rows, a_world.now);
				if (Aimed(a_shown, a_world.now)) {
					pages.back().focus = pages.back().top + a_shown;
					pages.back().touched = true;
				}
			}
		}

		[[nodiscard]] std::optional<Command> Click(std::size_t a_shown, const World& a_world)
		{
			const auto rows = Rows(a_world);
			auto&      at = pages.back();
			if (editor || WaitingForKey() || at.top + a_shown >= rows.size()) {
				return std::nullopt;
			}
			Settle(rows, a_world.now);
			if (!Aimed(a_shown, a_world.now)) {
				return std::nullopt;
			}
			if (TooSoon(rows[at.top + a_shown].id, a_world.now)) {
				return std::nullopt;
			}
			at.focus = at.top + a_shown;
			at.quiet = {};
			return Press(Key::kSelect, a_world);
		}

		// The wheel moves the list, and the row the player is on with it.
		void Scroll(int a_rows, const World& a_world)
		{
			if (At() == Page::kChat) {
				ScrollChat(a_rows, a_world);
				return;
			}
			const auto rows = Rows(a_world);
			const auto count = rows.size();
			if (editor || WaitingForKey() || count <= ROWS_SHOWN) {
				return;
			}
			Settle(rows, a_world.now);
			auto&      at = pages.back();
			const auto most = static_cast<int>(count - ROWS_SHOWN);
			const auto by = std::clamp(static_cast<int>(at.top) + a_rows, 0, most) - static_cast<int>(at.top);
			at.top = static_cast<std::size_t>(static_cast<int>(at.top) + by);
			for (auto& was : drawn) {  // they moved the list themselves: each row is looked for where it went
				was.top = static_cast<std::size_t>((std::max)(static_cast<int>(was.top) + by, 0));
			}
			at.touched = true;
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
		[[nodiscard]] std::optional<Command> SessionChanged(std::chrono::steady_clock::time_point a_now)
		{
			if (At() == Page::kChat) {
				editor.reset();
				return Back();
			}
			switch (At()) {
			case Page::kFriends:
			case Page::kStop:
			case Page::kMods:
			case Page::kModsOf:
			case Page::kPlayers:
			case Page::kPlayer:
			case Page::kSure:
			case Page::kBans:
			case Page::kRequests:
			case Page::kRequest:
			case Page::kRest:
			case Page::kCrossing:
				break;
			default:
				return std::nullopt;
			}
			if (!editor) {
				pages.assign(1, { Page::kMain });
				came = Came{ a_now, true };  // a key meant for the page that went lands on the first one
			}
			return std::nullopt;
		}

	private:
		// What a row is, wherever it stands.
		struct Mark
		{
			Mark() = default;
			explicit Mark(const Row& a_row) :
				id(a_row.id), which(a_row.which)
			{
				while (which != 0 && !id.empty() && id.back() >= '0' && id.back() <= '9') {
					id.pop_back();  // only its place in the list
				}
			}

			std::string   id;
			std::uint64_t which = 0;

			friend bool operator==(const Mark&, const Mark&) = default;
		};
		struct Place
		{
			Page             page = Page::kMain;
			std::size_t      focus = 0;
			std::size_t      top = 0;
			std::string_view key;         // kOptions: the setting's; kSure: "kick" or "ban"
			std::uint32_t    player = 0;  // kModsOf, kPlayer, kSure: whose; kRequest: which
			std::uint64_t    line = 0;    // kChat: the last line shown, by its number; 0: the newest there is
			std::vector<Mark> seen{};     // the rows focus and top are about
			std::chrono::steady_clock::time_point quiet{};    // Enter does nothing until then: they are on another row than before
			std::size_t       opens = 0;        // the row the page comes up on
			bool              touched = false;  // they have pressed a key, pointed or scrolled here
		};
		struct Drawn
		{
			std::chrono::steady_clock::time_point since{};
			std::vector<Mark>                     rows;
			std::size_t                           top = 0;
		};
		// When a click or Enter, or the session's change, last brought another page.
		struct Came
		{
			std::chrono::steady_clock::time_point at{};
			bool                                  joined = false;  // it was a friend picked from the list, or the session's change: no row of the first page answers
		};
		struct Editor
		{
			std::string key;
			std::string text;
			bool        wrong = false;  // Enter was pressed on what can't be the setting
			bool        join = false;   // the address: join it
			bool        chat = false;   // a line of the chat
		};

		void Go(Page a_page, std::string_view a_key = {}, std::size_t a_focus = 0)
		{
			pages.push_back({ a_page, a_focus, 0, a_key });
			pages.back().opens = a_focus;
		}

		std::optional<Command> PressOn(Key a_key, const World& a_world)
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
			Settle(rows, a_world.now);
			at.touched = true;
			if (a_key != Key::kSelect && a_key != Key::kLeft && a_key != Key::kRight) {
				at.quiet = {};  // they go to a row themselves
			}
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
				if (at.focus < rows.size() && rows[at.focus].enabled && a_world.now >= at.quiet && !TooSoon(rows[at.focus].id, a_world.now)) {
					return Choose(rows[at.focus].id, a_key, a_world);
				}
				return std::nullopt;
			default:
				return std::nullopt;
			}
		}

		// The second click of a double click, or an Enter pressed twice, lands on the page the first one brought, on whatever is
		// there. After a friend was picked to join, or the session changed, that is the first page, where each row would start
		// something else. A question's Back waits too, or the question would only flash.
		[[nodiscard]] bool TooSoon(std::string_view a_id, std::chrono::steady_clock::time_point a_now) const
		{
			return came && a_now < came->at + SETTLE && (came->joined || At() == Page::kStop || At() == Page::kSure || Waits(a_id));
		}

		// Whether the row at this place on the screen now is the one that was drawn there all through the last half second: a hand
		// on the mouse is slower than a list that moves. Call after Settle.
		[[nodiscard]] bool Aimed(std::size_t a_shown, std::chrono::steady_clock::time_point a_now) const
		{
			const auto& at = pages.back();
			for (std::size_t i = 0; i < drawn.size(); ++i) {
				const bool over = i + 1 < drawn.size() && drawn[i + 1].since + SETTLE <= a_now;
				const auto row = drawn[i].top + a_shown;
				if (!over && (row >= drawn[i].rows.size() || drawn[i].rows[row] != at.seen[at.top + a_shown])) {
					return false;
				}
			}
			return true;
		}

		// The rows of a page can change while the player looks at them (another player leaves, an ask runs out). They stay on
		// the row they were on, wherever it is now. One that is gone leaves them on a row that does no harm, never on the one
		// that moved up into its place, and an Enter meant for it does nothing. Until they touch the page they are on the row it
		// would come up on now (the first friend, once Steam has said who plays), if that is one of the rows that TakesMark.
		void Settle(const std::vector<Row>& a_rows, std::chrono::steady_clock::time_point a_now)
		{
			auto&             at = pages.back();
			std::vector<Mark> marks;
			marks.reserve(a_rows.size());
			for (const auto& row : a_rows) {
				marks.emplace_back(row);
			}
			if (at.seen.empty()) {  // the page has just come up
				at.focus = marks.empty() ? 0 : (std::min)(at.focus, marks.size() - 1);
			} else if (marks != at.seen) {
				const auto was = at.focus < at.seen.size() ? at.seen[at.focus] : Mark{};
				const auto now = std::ranges::find(marks, was);
				if (!at.touched && at.opens < marks.size() && TakesMark(marks[at.opens].id)) {
					at.focus = at.opens;
				} else {
					at.focus = now != marks.end() ? static_cast<std::size_t>(now - marks.begin()) : Harmless(a_rows);
				}
				if (at.focus >= marks.size() || marks[at.focus] != was) {
					at.quiet = a_now + SETTLE;
				}
			}
			at.seen = std::move(marks);
		}

		// "Back"; on the first page, which has none, the password to type again after a wrong one, else the settings.
		[[nodiscard]] static std::size_t Harmless(const std::vector<Row>& a_rows)
		{
			for (const std::string_view id : { "back", "set:sPassword", "settings" }) {
				if (const auto it = std::ranges::find(a_rows, id, &Row::id); it != a_rows.end()) {
					return static_cast<std::size_t>(it - a_rows.begin());
				}
			}
			return a_rows.empty() ? 0 : a_rows.size() - 1;
		}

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
			if (a_id == "chest") {
				const auto next = ClaimRules::Next(a_world.chest.rule, a_world.chest.ourHouse, a_key == Key::kLeft, a_world.chest.can == ClaimRules::Can::kBoth);
				return Command{ .kind = Command::Kind::kChestRule, .value = std::string{ Settings::HOUSE_RULES[static_cast<std::size_t>(next)] }, .id = a_world.chest.id };
			}
			if (!select) {
				return std::nullopt;
			}
			if (a_id == "host") {
				return Command{ Command::Kind::kHost };
			}
			if (a_id == "together") {
				Go(Page::kRoom);
				return Command{ Command::Kind::kTogether };
			}
			if (a_id == "room") {
				Go(Page::kRoom);
				return std::nullopt;
			}
			if (a_id.starts_with("member:")) {
				return std::nullopt;  // a name to read, nothing to do
			}
			if (a_id == "ready") {
				const bool ready = std::ranges::any_of(a_world.room.members, [](const RoomMember& a_member) { return a_member.us && a_member.ready; });
				return Command{ .kind = Command::Kind::kReady, .value = ready ? "false" : "true" };
			}
			if (a_id == "start") {
				return Command{ Command::Kind::kStartTogether };
			}
			if (a_id == "invite") {
				return Command{ Command::Kind::kInvite };
			}
			if (a_id == "begin") {
				return Command{ Command::Kind::kBegin };
			}
			if (a_id == "bring") {
				return Command{ Command::Kind::kBring };
			}
			if (a_id == "stay") {
				return Command{ Command::Kind::kClose };
			}
			if (a_id == "cross") {
				return Command{ Command::Kind::kCross };
			}
			if (a_id == "horse") {
				return Command{ Command::Kind::kHorseBack };
			}
			if (a_id == "friends") {
				Go(Page::kFriends);
				return Command{ Command::Kind::kLookForFriends };
			}
			if (a_id == "again") {
				return Command{ Command::Kind::kLookForFriends };
			}
			if (a_id.starts_with("friend:")) {
				const auto lobby = a_world.friends.at(pages.back().focus).lobby;
				pages.assign(1, { Page::kMain });  // which says how the joining goes
				return Command{ .kind = Command::Kind::kJoinFriend, .lobby = lobby };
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
			if (a_id == "settings") {
				Go(Page::kSettings);
				return std::nullopt;
			}
			if (a_id == "mods") {
				Go(Page::kMods);
				return std::nullopt;
			}
			if (a_id.starts_with("mods:")) {
				const auto id = a_world.others.at(pages.back().focus).id;
				Go(Page::kModsOf);
				pages.back().player = id;
				return std::nullopt;
			}
			if (a_id.starts_with("mod:")) {
				return std::nullopt;  // a row to read
			}
			if (a_id == "players") {
				Go(Page::kPlayers);
				return std::nullopt;
			}
			if (a_id.starts_with("player:")) {
				const auto id = a_world.others.at(pages.back().focus).id;
				Go(Page::kPlayer);
				pages.back().player = id;
				return std::nullopt;
			}
			if (a_id == "mute") {
				return Command{ .kind = Command::Kind::kMute, .id = pages.back().player };
			}
			if (a_id == "housefriend") {
				return Command{ .kind = Command::Kind::kHouseFriend, .id = pages.back().player };
			}
			if (a_id == "goto") {
				const auto who = std::ranges::find(a_world.others, pages.back().player, &Player::id);
				if (who == a_world.others.end()) {
					return std::nullopt;
				}
				return Command{ .kind = Command::Kind::kGoTo, .id = who->id };
			}
			if (a_id == "kick" || a_id == "ban") {
				const auto id = pages.back().player;
				Go(Page::kSure, a_id == "kick" ? "kick" : "ban", 1);  // on "no"
				pages.back().player = id;
				return std::nullopt;
			}
			if (a_id == "yes:kick" || a_id == "yes:ban") {
				const auto id = pages.back().player;
				pages.resize(pages.size() - 2);  // back to the list: their own page goes with them
				return Command{ .kind = a_id == "yes:kick" ? Command::Kind::kKick : Command::Kind::kBan, .id = id };
			}
			if (a_id == "duelasked") {
				Go(Page::kPlayer);
				pages.back().player = a_world.duelAsks;
				return std::nullopt;
			}
			if (a_id.starts_with("duel:")) {
				const auto id = pages.back().player;
				if (At() == Page::kPlayer) {
					pages.pop_back();
				}
				return Command{ .kind = a_id == "duel:ask" ? Command::Kind::kDuelAsk : a_id == "duel:yes" ? Command::Kind::kDuelYes : a_id == "duel:no" ? Command::Kind::kDuelNo : Command::Kind::kDuelStop,
					.id = a_id == "duel:stop" ? 0 : id };
			}
			if (a_id == "requests") {
				Go(Page::kRequests);
				return std::nullopt;
			}
			if (a_id.starts_with("request:")) {
				const auto number = a_world.requests.at(pages.back().focus).number;
				Go(Page::kRequest);
				pages.back().player = number;
				return std::nullopt;
			}
			if (a_id == "letin" || a_id == "turnaway" || a_id == "banasker") {
				const auto number = pages.back().player;
				pages.pop_back();
				return Command{ .kind = a_id == "letin" ? Command::Kind::kLetIn : a_id == "turnaway" ? Command::Kind::kTurnAway : Command::Kind::kBanAsker, .id = number };
			}
			if (a_id == "bans") {
				Go(Page::kBans);
				return std::nullopt;
			}
			if (a_id.starts_with("unban:")) {
				return Command{ .kind = Command::Kind::kUnban, .id = a_world.bans.at(pages.back().focus).id };
			}
			if (a_id == "about") {
				Go(Page::kAbout);
				return std::nullopt;
			}
			if (a_id == "report") {
				return Command{ Command::Kind::kReport };
			}
			if (a_id == "close") {
				return Command{ Command::Kind::kClose };
			}
			if (a_id == "rest") {
				Go(Page::kRest, {}, REST_HOURS_FIRST - 1);
				return std::nullopt;
			}
			if (a_id.starts_with("hours:")) {
				pages.pop_back();
				return Command{ .kind = Command::Kind::kRestAsk, .value = std::string{ a_id.substr(6) } };
			}
			if (a_id == "rest_no") {
				return Command{ Command::Kind::kRestNo };
			}
			if (a_id == "rest_yes") {
				return Command{ Command::Kind::kRestYes };
			}
			if (a_id == "rest_too") {
				return Command{ Command::Kind::kRestToo };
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
				const auto next = MenuRows::Step(a_row, options, now, a_key == Key::kLeft);
				return Command{ .kind = Command::Kind::kWrite, .key = std::string{ a_row.key }, .value = options[next].value };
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

		// Who can use the container our player opened last. What can't be claimed is there as well, and says why.
		static void ShowChest(Row& a_row, const Chest& a_chest)
		{
			using ClaimRules::Can;
			constexpr std::array<std::string_view, Protocol::HOUSE_RULES> VALUES{ "value.as_my_houses", "value.everyone", "value.friends_chosen", "value.only_me" };
			const bool theirs = a_chest.can == Can::kTheirs;
			const bool both = a_chest.can == Can::kBoth;
			const auto what = theirs                            ? "set.chest.theirs.what" :
			                  both                              ? "set.chest.both.what" :
			                  a_chest.can == Can::kQuest        ? "set.chest.quest.what" :
			                  a_chest.can == Can::kFull         ? "set.chest.full.what" :
			                  a_chest.refills                   ? "set.chest.refills.what" :
			                                                      "set.chest.what";
			a_row.label = Text::Format("set.chest", { { "item", a_chest.name } });
			a_row.value = theirs ? a_chest.owner : Text::Get(VALUES[static_cast<std::size_t>(a_chest.rule)]);
			a_row.what = theirs || both ? Text::Format(what, { { "name", a_chest.owner } }) : Text::Get(what);
			a_row.enabled = a_chest.can == Can::kYes || both;
			a_row.personal = theirs;
			a_row.which = a_chest.id;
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
			if (at < 0) {
				return MenuRows::IsPercent(a_row.key) ? now + " %" : now;
			}
			return options[static_cast<std::size_t>(at)].label;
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
			const auto setting = [&](const MenuRows::Row& row) {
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
			};
			const auto cross = [&] {
				const auto& one = a_world.crossing;
				if (!one.go && !one.leave) {
					return;
				}
				auto& row = add("cross", one.go ? "crossing.go" : "crossing.leave", !one.go ? "crossing.leave.what" : one.book ? "crossing.go.book" : one.landing ? "crossing.go.alone" : "crossing.go.what", a_world.inWorld);
				row.label = Text::Format(one.go ? "crossing.go" : "crossing.leave", { { "place", one.place } });
				row.which = one.go ? 1 : 2;
			};
			const auto& at = pages.back();
			switch (at.page) {
			case Page::kMain:
				if (a_world.role == Role::kNone && !a_world.trying && a_world.wrongPassword) {
					setting(*MenuRows::Find("sPassword"));  // typed here, and joined again below
				}
				if (a_world.trying) {
					add("leave", "menu.stop_trying", "menu.leave.what").which = 1;
				} else if (a_world.role == Role::kNone) {
					add("host", "menu.host", "menu.host.what", a_world.inWorld);
					if (!a_world.inWorld) {
						add("together", "menu.together", "menu.together.what");
					}
					add("friends", "menu.join", a_world.steam ? "menu.join.what" : "menu.no_steam", a_world.steam);
					auto& address = add("address", "menu.address", editor && editor->wrong ? "menu.wrong" : "menu.address.what");
					address.personal = true;
					if (editor && editor->join) {
						address.value = editor->text + "_";
					}
				} else {
					if ((a_world.room.open || a_world.room.canBegin) && !a_world.inWorld) {
						add("room", "menu.room", "menu.room.what");
					} else if (a_world.room.open) {
						add("room", "menu.room", "menu.room.in_world", false);  // a new game waits for them: how to get to it
					}
					if (a_world.role == Role::kHost && !a_world.room.open && !a_world.inWorld) {
						add("together", "menu.together", "menu.together.what", a_world.welcomed);
					}
					add("bring", "menu.bring", "menu.bring.what", a_world.welcomed && a_world.inWorld && !a_world.apart && !a_world.others.empty());
					if (a_world.horseLent) {
						add("horse", "menu.horse", "menu.horse.what");
					}
					if (a_world.role == Role::kHost) {
						add("invite", "menu.invite", a_world.steam ? "menu.invite.what" : "menu.no_steam", a_world.lobby);
						add("leave", "menu.stop", "menu.stop.what");
					} else {
						add("leave", "menu.leave", "menu.leave.what");
					}
				}
				if (a_world.duelWith != 0) {
					add("duel:stop", "menu.duel.stop", "menu.duel.stop.what");
				} else if (const auto asker = std::ranges::find(a_world.others, a_world.duelAsks, &Player::id); a_world.duelAsks != 0 && asker != a_world.others.end()) {
					rows.push_back({ "duelasked", Text::Get("menu.duel.asked"), asker->name, Text::Get("menu.duel.what"), true, true, a_world.duelAsks });
				}
				if (a_world.role == Role::kHost && a_world.welcomed) {
					add("players", "menu.players", "menu.players.what");
					if (!a_world.requests.empty()) {
						add("requests", "menu.requests", "menu.requests.what").value = std::to_string(a_world.requests.size());
					}
				} else if (a_world.role == Role::kFriend && a_world.welcomed && !a_world.others.empty()) {
					add("players", "menu.players", a_world.duels ? "menu.players.duel" : "players.what");
				}
				if (a_world.role != Role::kNone && a_world.welcomed && !a_world.trying) {
					add("chat", "chat.title", "chat.what");
				}
				if (!a_world.others.empty()) {
					add("mods", "menu.mods", "menu.mods.what");
				}
				add("settings", "menu.settings", "menu.settings.what");
				add("about", "menu.about", "menu.about.what");
				add("close", "menu.close");
				// Below the rest, so an ask that comes or goes moves no other row; and the refusal first, where the row that asks was.
				if (a_world.rest.can) {
					add("rest", "rest.menu", "rest.menu.what");
				} else if (a_world.rest.answerable) {
					add("rest_no", a_world.rest.ours ? "rest.stop" : "rest.no", a_world.rest.ours ? "rest.stop.what" : "rest.no.what").which = a_world.rest.ours ? 1 : 0;
					if (!a_world.rest.ours) {
						const auto chosen = [&](Row& a_row, Protocol::RestWord a_word) {
							if (a_world.rest.word == a_word) {
								a_row.value = Text::Get("value.chosen");
							}
						};
						chosen(add("rest_yes", "rest.yes", "rest.yes.what"), Protocol::RestWord::kYes);
						chosen(add("rest_too", "rest.too", "rest.too.what"), Protocol::RestWord::kYesRest);
					}
				}
				cross();
				break;
			case Page::kCrossing:
				cross();
				add("stay", "crossing.not_now");
				break;
			case Page::kRest:
				for (int hours = 1; hours <= Protocol::MAX_REST_HOURS; ++hours) {
					rows.push_back({ "hours:" + std::to_string(hours), Text::Format("rest.hours", { { "hours", hours } }), {}, Text::Get("rest.hours.what") });
				}
				add("back", "menu.back");
				break;
			case Page::kFriends:
				for (std::size_t i = 0; i < a_world.friends.size(); ++i) {
					rows.push_back({ "friend:" + std::to_string(i), a_world.friends[i].name, {}, Text::Get("menu.friend.what"), true, true, a_world.friends[i].lobby });
				}
				add("again", "menu.again");
				add("back", "menu.back");
				break;
			case Page::kChat:
				rows.push_back({ .id = "say", .label = Text::Get("chat.say"), .value = ChatText::Literal(editor ? editor->text : std::string{}) + "_",
					.what = std::format("{}/{}", editor ? Name::Characters(editor->text) : 0, ChatText::MAX_CHARACTERS), .personal = true });
				break;
			case Page::kStop:
				add("yes", "menu.stop");
				add("back", "menu.back");
				break;
			case Page::kAbout:
				add("report", "menu.bug_report", "menu.bug_report.what");
				add("back", "menu.back");
				break;
			case Page::kPlayers:
				for (const auto& other : a_world.others) {
					rows.push_back({ "player:" + std::to_string(other.id), ChatText::ShownName(other.name, other.id), other.muted ? Text::Get("players.muted") : std::string{}, {}, true, true });
				}
				if (a_world.role == Role::kHost) {
					add("bans", "menu.bans", "menu.bans.what").enabled = !a_world.bans.empty();
				}
				add("back", "menu.back");
				break;
			case Page::kPlayer:
				if (const auto who = std::ranges::find(a_world.others, at.player, &Player::id); who != a_world.others.end()) {
					add("mute", "players.muted", "players.mute.what").value = Text::Get(who->muted ? "value.on" : "value.off");
					if (a_world.settings.houses == Protocol::HouseRule::kChosen || a_world.chosenChests) {
						add("housefriend", "players.house", "players.house.what").value = Text::Get(who->houseFriend ? "value.on" : "value.off");
					}
					auto& go = add("goto", "menu.goto", "menu.goto.what", a_world.inWorld && !a_world.apart);
					go.label = Text::Format("menu.goto", { { "name", ChatText::ShownName(who->name, who->id) } });
					go.personal = true;
					if (a_world.crossing.go && a_world.crossing.who == who->name) {
						cross();
					}
					if (a_world.duelWith == at.player) {
						add("duel:stop", "menu.duel.stop", "menu.duel.stop.what");
					} else if (a_world.duelAsks == at.player) {
						add("duel:yes", "menu.duel.yes", "menu.duel.what");
						add("duel:no", "menu.duel.no");
					} else if (a_world.duelAsked == at.player) {
						add("duel:stop", "menu.duel.take_back").which = 1;
					} else if (a_world.duels) {
						add("duel:ask", "menu.duel.ask", "menu.duel.what", a_world.duelWith == 0 && a_world.inWorld);
					}
					if (a_world.role == Role::kHost) {
						add("kick", "menu.kick", "menu.kick.what");
						add("ban", "menu.ban", "menu.ban.what");
					}
				}
				add("back", "menu.back");
				break;
			case Page::kSure:
				if (std::ranges::find(a_world.others, at.player, &Player::id) == a_world.others.end()) {
					// they left meanwhile
				} else if (at.key == "kick") {
					add("yes:kick", "menu.kick");
				} else {
					add("yes:ban", "menu.ban");
				}
				add("back", "menu.back");
				break;
			case Page::kBans:
				for (std::size_t i = 0; i < a_world.bans.size(); ++i) {
					rows.push_back({ "unban:" + std::to_string(i), a_world.bans[i].name, a_world.bans[i].since, Text::Get("menu.unban.what"), true, true, a_world.bans[i].id });
				}
				add("back", "menu.back");
				break;
			case Page::kRequests:
				for (const auto& request : a_world.requests) {
					rows.push_back({ "request:" + std::to_string(request.number), request.name, request.away ? Text::Get("menu.request.away") : request.steam ? request.account : Text::Get("menu.request.by_address"),
						Text::Get("menu.requests.what"), true, true });
				}
				add("back", "menu.back");
				break;
			case Page::kRequest:
				if (std::ranges::find(a_world.requests, at.player, &Request::number) != a_world.requests.end()) {
					add("letin", "menu.let_in", "menu.let_in.what");
					add("turnaway", "menu.turn_away", "menu.turn_away.what");
					add("banasker", "menu.ban", "menu.ban_asker.what");
				}
				add("back", "menu.back");
				break;
			case Page::kMods:
				for (const auto& other : a_world.others) {
					const auto known = other.mods.get();
					const bool differ = known && known->Count() != 0;
					rows.push_back({ "mods:" + std::to_string(other.id), other.name,
						!known ? Text::Get("menu.mods.unknown") : differ ? Text::Format("menu.mods.differ", { { "n", known->Count() } }) : Text::Get("menu.mods.same"),
						{}, differ, true });
				}
				add("back", "menu.back");
				break;
			case Page::kModsOf:
				{
					const auto  who = std::ranges::find(a_world.others, at.player, &Player::id);
					const auto  known = who != a_world.others.end() ? who->mods.get() : nullptr;
					std::size_t left = known ? known->Count() : 0;
					if (known) {
						for (const auto* list : { &known->theirs, &known->yours }) {
							const bool ours = list == &known->yours;
							for (const auto& name : *list) {
								if (rows.size() == MODS_LISTED) {
									break;
								}
								rows.push_back({ "mod:" + std::to_string(rows.size()), name, Text::Get(ours ? "menu.mods.yours" : "menu.mods.theirs"),
									Text::Get(ours ? "menu.mods.yours.what" : "menu.mods.theirs.what"), true, true });
								--left;
							}
						}
					}
					if (left != 0) {
						rows.push_back({ "mod:more", Text::Format("menu.mods.more", { { "n", left } }), {}, Text::Get("menu.mods.more.what") });
					}
					add("back", "menu.back");
				}
				break;
			case Page::kSettings:
				for (const auto& row : MenuRows::ROWS) {
					setting(row);
					if (row.key == "sHouses" && a_world.chest.id != 0) {
						rows.push_back({ .id = "chest" });
						ShowChest(rows.back(), a_world.chest);
					}
				}
				add("back", "menu.back");
				break;
			case Page::kRoom:
				if (a_world.room.open) {
					for (std::size_t i = 0; i < a_world.room.members.size(); ++i) {
						const auto& member = a_world.room.members[i];
						const auto  state = Text::Get(member.host ? "value.host" : member.ready ? "value.ready" : "value.waiting");
						rows.push_back({ "member:" + std::to_string(i), member.name, state, Text::Get("menu.room.member"), true, true });
					}
					if (a_world.role == Role::kHost) {
						add("start", "menu.start", a_world.room.canStart ? "menu.start.what" : "menu.start.wait", a_world.room.canStart);
						add("invite", "menu.invite", a_world.steam ? "menu.invite.what" : "menu.no_steam", a_world.lobby);
						setting(*MenuRows::Find("sPassword"));  // who may come in
					} else {
						auto& ready = add("ready", "menu.ready", "menu.ready.what");
						const bool us = std::ranges::any_of(a_world.room.members, [](const RoomMember& a_member) { return a_member.us && a_member.ready; });
						ready.value = Text::Get(us ? "value.ready" : "value.waiting");
					}
				} else if (a_world.room.canBegin) {
					add("begin", "menu.begin", "menu.begin.what");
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
			case Page::kRoom:
				return Text::Get("menu.room");
			case Page::kSettings:
				return Text::Get("menu.settings");
			case Page::kOptions:
				return Text::Get(MenuRows::Find(pages.back().key)->name);
			case Page::kAbout:
				return Text::Get("menu.about");
			case Page::kMods:
			case Page::kModsOf:
				return Text::Get("menu.mods");
			case Page::kPlayers:
			case Page::kPlayer:
				return Text::Get("menu.players");
			case Page::kSure:
				return Text::Get(pages.back().key == "kick" ? "menu.kick" : "menu.ban");
			case Page::kBans:
				return Text::Get("menu.bans");
			case Page::kRequests:
			case Page::kRequest:
				return Text::Get("menu.requests");
			case Page::kChat:
				return Text::Get("chat.title");
			case Page::kRest:
				return Text::Get("rest.menu");
			case Page::kCrossing:
				return "SkyrimCoop";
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
			case Page::kAbout:
				{
					auto about = Text::Format("menu.about.body", { { "version", a_world.version } });
					if (!a_world.report.empty()) {
						about += "\n" + Text::Format("menu.report_written", { { "file", a_world.report } });
					} else if (a_world.reportFailed) {
						about += "\n" + Text::Get("menu.report_failed");
					}
					return about;
				}
			case Page::kMods:
			case Page::kModsOf:
				return Text::Get("menu.mods.body");
			case Page::kBans:
				return Text::Get("menu.bans.body");
			case Page::kRequests:
				return Text::Get("menu.requests.body");
			case Page::kRequest:
				{
					const auto who = std::ranges::find(a_world.requests, pages.back().player, &Request::number);
					if (who == a_world.requests.end()) {
						return {};
					}
					return who->name + "\n" +
					       (!who->steam           ? Text::Get("menu.request.address") :
						    who->account.empty() ? Text::Get("menu.request.steam_unnamed") :
						                           Text::Format("menu.request.steam", { { "name", who->account } })) +
					       (!who->steamFriend ? std::string{} : "\n" + Text::Get(*who->steamFriend ? "menu.request.friend" : "menu.request.not_friend")) +
					       (who->away ? "\n" + Text::Get("menu.request.away.what") : std::string{});
				}
			case Page::kPlayer:
				{
					const auto who = std::ranges::find(a_world.others, pages.back().player, &Player::id);
					return who != a_world.others.end() ? who->name : std::string{};
				}
			case Page::kSure:
				{
					const auto who = std::ranges::find(a_world.others, pages.back().player, &Player::id);
					if (who == a_world.others.end()) {
						return {};
					}
					const auto name = ChatText::ShownName(who->name, who->id);
					return pages.back().key == "kick" ? Text::Format("menu.kick.ask", { { "name", name } }) :
					                                    Text::Format("menu.ban.ask", { { "name", name }, { "bans", Text::Get("menu.bans") } });
				}
			case Page::kRoom:
				if (a_world.role == Role::kNone || !a_world.welcomed) {
					return Text::Get(a_world.role == Role::kHost ? "menu.starting" : "menu.joining");
				}
				// Without sound the ride's talk never ends, in the game alone too: said to whoever has their own start before them.
				return Text::Get(a_world.room.started ? "menu.room.started" : "menu.room.body") + "\n" + Text::Get("menu.room.intro") +
				       (!a_world.room.started || a_world.room.canBegin ? "\n" + Text::Get("menu.room.sound") : std::string{});
			case Page::kChat:
				return a_world.chat.empty() ? Text::Get("chat.none") : std::string{};
			case Page::kPlayers:
				return Text::Get("players.what");
			case Page::kCrossing:
				return a_world.crossing.go ? Text::Format(a_world.crossing.later ? "crossing.later.body" : "crossing.ask.body", { { "player", a_world.crossing.who }, { "place", a_world.crossing.place } }) : Text::Get("crossing.leave.what");
			case Page::kRest:
				return Text::Get("rest.menu.what");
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
				return Text::Get(a_world.role == Role::kHost ? "menu.starting" : a_world.waiting ? "menu.waiting" : "menu.joining");
			}
			if (!a_world.rest.lines.empty()) {
				return a_world.rest.lines;
			}
			body = Text::Get(a_world.role == Role::kHost ? "menu.hosting" : "menu.joined");
			if (a_world.pingMs >= 0 && a_world.role == Role::kFriend) {
				body += " " + Text::Format("menu.ping", { { "ms", a_world.pingMs } });
			}
			std::string names;
			for (const auto& other : a_world.others) {
				names += (names.empty() ? "" : ", ") + other.name;
			}
			body += "\n" + (names.empty() ? Text::Get("menu.nobody") : Text::Format("menu.with", { { "players", names } }));
			if (a_world.apart) {
				body += "\n" + Text::Get("menu.apart");
			}
			if (!a_world.opening.empty()) {
				body += "\n" + Text::Format("apart.still", { { "names", a_world.opening } });
			} else if (!a_world.apart && a_world.settings.pingKey != 0) {
				body += "\n" + Text::Format("menu.pings", { { "key", NameOfKey(a_world.settings.pingKey) } });
			}
			return body;
		}

		KeyName               keyName;
		std::vector<Place>    pages{ { Page::kMain } };
		std::vector<Drawn>    drawn;  // what was on the screen in the last half second, oldest first
		std::optional<Came>   came;
		std::optional<Editor> editor;
		std::string_view      waitingFor;  // the key of the setting whose new key is waited for (empty: none)
	};
}
