#include "game/Chat.h"

#include "Text.h"
#include "game/Canvas.h"
#include "game/Menu.h"
#include "game/VtableHook.h"

#include <charconv>
#include <format>
#include <mutex>

namespace Chat
{
	namespace
	{
		using ChatRules::Clock;
		using AdvanceFn = void (*)(RE::IMenu*, float, std::uint32_t);

		constexpr std::size_t  ADVANCE_SLOT = 5;  // IMenu::AdvanceMovie
		constexpr const char*  HUD_BASE_PATH = "_root.HUDMovieBaseInstance";
		constexpr const char*  LAYER = "skcChat";
		constexpr std::int32_t LAYER_DEPTH = 1040001;  // beside the friends' names (FriendMarkers), which no menu of the game uses

		// On the HUD's stage, from its left edge and its bottom one: over the bars, under the middle of the screen, where
		// neither the game's notices (upper left) nor its subtitles (lower middle) are.
		constexpr float LEFT = 34.0f;
		constexpr float ABOVE_BOTTOM = 120.0f;
		constexpr float WIDTH = 400.0f;
		constexpr float HIGHEST = 300.0f;  // of all the lines together
		constexpr int   SIZE = 16;

		// --- The state, main thread only ---

		ChatRules::Log                         book;
		bool                                   in = false;
		std::vector<std::vector<std::uint8_t>> outgoing;
		struct
		{
			std::uint64_t said = 0, heard = 0, hidden = 0, refused = 0;
			std::size_t   lastLength = 0;  // characters of the last line heard
		} counts;

		// --- What the HUD draws: its advance may be on another thread ---

		std::mutex                   lock;
		std::vector<ChatRules::Line> screen;         // lock
		bool                         dirty = false;  // lock
		std::size_t                  drawn = 0;      // lock: lines the HUD has now
		AdvanceFn                    originalHud = nullptr;
		bool                         hooked = false;

		// The stage's lower left corner in the clip's own units.
		std::pair<float, float> Corner(RE::GFxMovieView& a_movie, RE::GFxValue& a_clip)
		{
			const auto   stage = a_movie.GetVisibleFrameRect();
			RE::GFxValue point;
			a_movie.CreateObject(&point);
			point.SetMember("x", RE::GFxValue{ static_cast<double>(stage.left) });
			point.SetMember("y", RE::GFxValue{ static_cast<double>(stage.bottom) });
			a_clip.Invoke("globalToLocal", nullptr, &point, 1);
			RE::GFxValue x, y;
			if (point.GetMember("x", &x) && x.IsNumber() && point.GetMember("y", &y) && y.IsNumber()) {
				return { static_cast<float>(x.GetNumber()), static_cast<float>(y.GetNumber()) };
			}
			return { stage.left, stage.bottom };
		}

		std::size_t Draw(RE::GFxMovieView& a_movie, RE::GFxValue& a_base, const std::vector<ChatRules::Line>& a_lines)
		{
			Canvas canvas{ a_movie, a_base, LAYER, LAYER_DEPTH };
			if (!canvas.Ready()) {
				return 0;
			}
			const auto [x, y] = Corner(a_movie, canvas.Clip());
			const auto  left = x + LEFT;
			const auto  lowest = y - ABOVE_BOTTOM;
			auto        bottom = lowest;
			std::size_t count = 0;
			for (auto line = a_lines.rbegin(); line != a_lines.rend(); ++line) {
				const auto top = canvas.Entry(line->name, NAME_COLOR, ChatText::Literal(line->text), left, bottom, WIDTH, lowest - HIGHEST, SIZE, 0xFFFFFF);
				if (!top) {
					break;
				}
				bottom = *top;
				++count;
			}
			if (count > 0) {
				canvas.Box(left - 6, bottom - 2, left + WIDTH + 6, lowest + 2, 0x000000, 45);
			}
			return count;
		}

		void HudAdvance(RE::IMenu* a_this, float a_interval, std::uint32_t a_time)
		{
			originalHud(a_this, a_interval, a_time);
			const auto   movie = a_this->uiMovie.get();
			RE::GFxValue base;
			if (!movie || !movie->GetVariable(&base, HUD_BASE_PATH) || !base.IsDisplayObject()) {
				return;
			}
			std::vector<ChatRules::Line> lines;
			{
				const std::scoped_lock held{ lock };
				if (!dirty && screen.empty()) {
					return;
				}
				// A HUD loaded anew (a load does it) has no layer of ours: drawn again.
				RE::GFxValue layer;
				if (!dirty && base.GetMember(LAYER, &layer) && layer.IsDisplayObject()) {
					return;
				}
				dirty = false;
				lines = screen;
			}
			const auto             count = Draw(*movie, base, lines);
			const std::scoped_lock held{ lock };
			drawn = count;
		}

		void Show(std::vector<ChatRules::Line> a_lines)
		{
			const std::scoped_lock held{ lock };
			if (screen != a_lines) {
				screen = std::move(a_lines);
				dirty = true;
			}
		}
	}

	void Install()
	{
		hooked = VtableHook::Slot<AdvanceFn>(RE::VTABLE_HUDMenu[0].address(), ADVANCE_SLOT, &HudAdvance, originalHud, "Chat", "HUD menu's advance");
		if (!hooked) {
			logs::warn("Chat: the lines are not on the screen while playing (the HUD menu is not hooked): only on the menu's chat page");
		}
	}

	void Welcomed(std::uint32_t a_ourId, std::uint64_t a_sessionId)
	{
		book.Welcomed(a_ourId, a_sessionId);
		outgoing.clear();
		in = true;
	}

	void Clear()
	{
		in = false;
		outgoing.clear();
		Show({});
	}

	void Frame(const SendFn& a_send)
	{
		for (auto& packet : std::exchange(outgoing, {})) {
			a_send(std::move(packet), true);
		}
		Show(Menu::ShowsChat() ? std::vector<ChatRules::Line>{} : book.Recent(Clock::now()));
	}

	void Heard(const Protocol::ChatLine& a_line, std::string_view a_name)
	{
		if (book.Heard(a_line.playerId, a_name, a_line.text, Clock::now())) {
			++counts.heard;
			counts.lastLength = Name::Characters(a_line.text);
		} else {
			++counts.hidden;
		}
	}

	void Refused(const Protocol::ChatRefusal& a_refusal)
	{
		++counts.refused;
		if (!book.Refused(a_refusal.number)) {
			return;  // no line of ours we know of
		}
		const auto notice = Text::Get(a_refusal.reason == Protocol::ChatRefusal::kTooFast ? "chat.too_fast" : "chat.refused");
		RE::SendHUDMessage::ShowHUDMessage(notice.c_str());
	}

	bool Say(std::string_view a_text)
	{
		const auto text = ChatText::Clean(a_text);
		if (!in || text.empty()) {
			return false;
		}
		outgoing.push_back(Protocol::Encode(Protocol::ChatSay{ book.Sending(text), text }));
		++counts.said;
		return true;
	}

	void KeepDraft(std::string a_text)
	{
		book.KeepDraft(std::move(a_text));
	}

	std::string TakeDraft()
	{
		return book.TakeDraft();
	}

	void Mute(std::uint32_t a_player, bool a_on)
	{
		book.Mute(a_player, a_on);
	}

	bool Muted(std::uint32_t a_player)
	{
		return book.Muted(a_player);
	}

	std::vector<ChatRules::Line> Lines()
	{
		return book.Lines();
	}

	std::string Command(std::string_view a_args)
	{
		constexpr auto USAGE = "error: usage: chat [open | say <characters> | mute <player id> <on|off>]";
		const auto     word = [&] {
			a_args.remove_prefix((std::min)(a_args.size(), a_args.find_first_not_of(' ')));
			const auto out = a_args.substr(0, a_args.find(' '));
			a_args.remove_prefix(out.size());
			return out;
		};
		const auto number = [&]() -> std::uint32_t {
			const auto    text = word();
			std::uint32_t out = 0;
			const auto    [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
			return error == std::errc{} && end == text.data() + text.size() ? out : 0;
		};
		const auto what = word();
		if (what == "open") {
			return Menu::OpenChat() ? "opening" : "not now: not in a session, or a menu, a load or a text box is up";
		}
		if (what == "say") {
			// The words are the command's own: a test tool's text would be one more way for a player's to get in a book.
			const auto length = number();
			if (length == 0 || length > ChatText::MAX_CHARACTERS) {
				return USAGE;
			}
			std::string text;
			for (std::uint32_t i = 0; i < length; ++i) {
				text += static_cast<char>('a' + i % 26);
			}
			return Say(text) ? std::format("said={}", length) : "error: not in a session";
		}
		if (what == "mute") {
			const auto player = number();
			const auto on = word();
			if (player == 0 || (on != "on" && on != "off")) {
				return USAGE;
			}
			Mute(player, on == "on");
			return std::format("player={} muted={}", player, Muted(player) ? 1 : 0);
		}
		if (!what.empty()) {
			return USAGE;
		}
		const std::scoped_lock held{ lock };
		return std::format("in={} hooked={} said={} heard={} hidden={} refused={} length={} kept={} shown={} drawn={} muted={}", in ? 1 : 0, hooked ? 1 : 0, counts.said, counts.heard,
			counts.hidden, counts.refused, counts.lastLength, book.Lines().size(), screen.size(), drawn, book.MutedCount());
	}
}
