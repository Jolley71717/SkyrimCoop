#include "Test.h"

#include "ChatText.h"
#include "FormTranslate.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/ChatRules.h"
#include "game/MenuModel.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <vector>

// Text chat (docs/DESIGN.md, "Text chat"): what a line may hold (common/ChatText.h), its messages (common/Protocol.h), what
// the server passes on and refuses (common/Server.cpp), and each game's rules (src/game/ChatRules.h) and pages
// (src/game/MenuModel.h). What draws the lines and takes the keys (src/game/Chat.cpp, Menu.cpp) runs in a game only.

namespace
{
	using MT = Protocol::MessageType;
	using MenuModel::Command;
	using MenuModel::Key;
	using MenuModel::Model;
	using MenuModel::Page;
	using MenuModel::Role;
	using MenuModel::World;
	using Protocol::ChatLine;
	using Protocol::ChatRefusal;
	using Protocol::ChatSay;
	using namespace std::chrono_literals;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	const ChatRules::Clock::time_point START{ 1000s };

	std::string Utf8(char32_t a_point)
	{
		std::string out;
		if (a_point < 0x80) {
			out += static_cast<char>(a_point);
		} else if (a_point < 0x800) {
			out += static_cast<char>(0xC0 | (a_point >> 6));
			out += static_cast<char>(0x80 | (a_point & 0x3F));
		} else if (a_point < 0x10000) {
			out += static_cast<char>(0xE0 | (a_point >> 12));
			out += static_cast<char>(0x80 | ((a_point >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (a_point & 0x3F));
		} else {
			out += static_cast<char>(0xF0 | (a_point >> 18));
			out += static_cast<char>(0x80 | ((a_point >> 12) & 0x3F));
			out += static_cast<char>(0x80 | ((a_point >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (a_point & 0x3F));
		}
		return out;
	}

	std::string Times(std::string_view a_text, std::size_t a_count)
	{
		std::string out;
		for (std::size_t i = 0; i < a_count; ++i) {
			out += a_text;
		}
		return out;
	}

	// Every chat line and refusal among the packets, in order.
	struct Got
	{
		std::vector<ChatLine>    lines;
		std::vector<ChatRefusal> refusals;
	};

	Got Take(Fixture& a_f, PeerId a_peer)
	{
		Got got;
		for (const auto& packet : a_f.fake->Take(a_peer)) {
			if (const auto line = Protocol::DecodeChatLine(packet)) {
				got.lines.push_back(*line);
			} else if (const auto refusal = Protocol::DecodeChatRefusal(packet)) {
				got.refusals.push_back(*refusal);
			}
		}
		return got;
	}

	void Say(Fixture& a_f, PeerId a_peer, std::uint32_t a_number, std::string a_text)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(ChatSay{ a_number, std::move(a_text) }));
	}

	World InSession()
	{
		World world;
		world.inWorld = true;
		world.role = Role::kFriend;
		world.welcomed = true;
		world.others = { { .id = 1, .name = "Lydia" }, { .id = 3, .name = "Serana", .muted = true } };
		return world;
	}

	std::vector<ChatRules::Line> Said(std::size_t a_count)
	{
		std::vector<ChatRules::Line> lines;
		for (std::size_t i = 1; i <= a_count; ++i) {
			lines.push_back({ .number = i, .playerId = 1, .name = "Lydia", .text = std::format("line {}", i) });
		}
		return lines;
	}
}

// ---- what a line may hold --------------------------------------------------------------------------------------------

TEST("chat: words of any script pass as they are")
{
	for (const std::string_view text : { "Hello, is anyone there?", "Où es-tu ?", "Привет, ты где?", "こんにちは", "Đi đâu thế?", "שלום", "50% off & more; 1/2", "\xF0\x9F\x90\x89" }) {
		CHECK(ChatText::Clean(text) == text);
		CHECK(ChatText::Passes(text));
	}
	CHECK(!ChatText::Passes(""));
	CHECK(!ChatText::Passes(" "));
}

TEST("chat: a line is 200 characters at most, whatever their bytes")
{
	for (const char32_t point : { U'a', char32_t{ 0xE9 }, char32_t{ 0x3042 }, char32_t{ 0x1F409 } }) {
		const auto most = Times(Utf8(point), ChatText::MAX_CHARACTERS);
		CHECK(ChatText::Passes(most));
		CHECK(most.size() <= Protocol::MAX_CHAT_TEXT);
		CHECK(!ChatText::Passes(most + Utf8(point)));
		CHECK(ChatText::Clean(most + Utf8(point)) == most);
	}
	// A blank the limit falls on is not left at the end.
	const auto words = std::string(ChatText::MAX_CHARACTERS - 1, 'a');
	CHECK(ChatText::Clean(words + " b") == words);
}

TEST("chat: bytes that are no UTF-8 are dropped, and a line with some does not pass")
{
	for (const std::string_view bad : { "\x80", "\xC3", "\xC0\xAF", "\xE0\x80\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xFF" }) {
		const auto text = "a" + std::string{ bad } + "b";
		CHECK(ChatText::Clean(text) == "ab");
		CHECK(!ChatText::Passes(text));
	}
}

TEST("chat: no control character, line break, markup, bidirectional or invisible character is in a line")
{
	const auto dropped = [](char32_t a_from, char32_t a_to) {
		for (auto point = a_from; point <= a_to; ++point) {
			const auto text = "a" + Utf8(point) + "b";
			if (ChatText::Clean(text) != "ab" || ChatText::Passes(text)) {
				Test::Fail(__FILE__, __LINE__, std::format("U+{:04X} is let through", static_cast<std::uint32_t>(point)));
			}
		}
	};
	dropped(0x01, 0x1F);  // the tab, line feed and carriage return with them
	dropped(0x7F, 0x9F);
	dropped(U'<', U'<');
	dropped(U'>', U'>');
	dropped(0x00AD, 0x00AD);
	dropped(0x034F, 0x034F);
	dropped(0x061C, 0x061C);
	dropped(0x115F, 0x1160);
	dropped(0x17B4, 0x17B5);
	dropped(0x180B, 0x180F);
	dropped(0x200B, 0x200F);
	dropped(0x2028, 0x202E);
	dropped(0x2060, 0x206F);
	dropped(0x2800, 0x2800);
	dropped(0x3164, 0x3164);
	dropped(0xE000, 0xE010);
	dropped(0xF8FF, 0xF8FF);
	dropped(0xFDD0, 0xFDEF);
	dropped(0xFE00, 0xFE0F);
	dropped(0xFEFF, 0xFEFF);
	dropped(0xFFA0, 0xFFA0);
	dropped(0xFFF9, 0xFFFC);
	dropped(0xFFFE, 0xFFFF);
	dropped(0x1FFFE, 0x1FFFF);
	dropped(0xE0000, 0xE007F);
	dropped(0x10FFFD, 0x10FFFF);

	CHECK(ChatText::Clean("<b>big</b> <img src='x'>") == "bbig/b img src='x'");
}

TEST("chat: blanks are plain spaces, one at a time, and none at either end")
{
	for (const char32_t blank : { char32_t{ 0xA0 }, char32_t{ 0x1680 }, char32_t{ 0x2000 }, char32_t{ 0x2003 }, char32_t{ 0x200A }, char32_t{ 0x202F }, char32_t{ 0x205F }, char32_t{ 0x3000 } }) {
		CHECK(ChatText::Clean("a" + Utf8(blank) + "b") == "a b");
		CHECK(!ChatText::Passes("a" + Utf8(blank) + "b"));
	}
	CHECK(ChatText::Clean("  Hi      Lydia: all lost  ") == "Hi Lydia: all lost");
	CHECK(!ChatText::Passes("Hi  Lydia"));
	CHECK(!ChatText::Passes(" Hi"));
	CHECK(!ChatText::Passes("Hi "));
	CHECK(ChatText::Clean(" \xE3\x80\x80 ").empty());
	// Blanks with something dropped between them are still one.
	CHECK(ChatText::Clean("a \xE2\x80\x8B b") == "a b");
}

TEST("chat: accents pile up three high at most")
{
	const auto accent = Utf8(0x0301);
	CHECK(ChatText::Passes("e" + Times(accent, 3)));
	CHECK(ChatText::Clean("e" + Times(accent, 40) + "f" + accent) == "e" + Times(accent, 3) + "f" + accent);
	CHECK(!ChatText::Passes("e" + Times(accent, 4)));
}

TEST("chat: what is cleaned once stays as it is")
{
	for (const auto& text : { std::string{ "  a \t <b>  c\xFF " }, "x" + Times(Utf8(0x0300), 9) + "  y", std::string(500, 'a') + " b", Times(" a", 300) }) {
		const auto once = ChatText::Clean(text);
		CHECK(ChatText::Clean(once) == once);
		CHECK(ChatText::Passes(once));
	}
}

TEST("chat: a text the game would translate is kept from it, and a name is held to what a line is")
{
	CHECK(ChatText::Literal("$Continue") == " $Continue");
	CHECK(ChatText::Literal("5$") == "5$");
	CHECK(ChatText::ShownName("Lydia", 4) == "Lydia");
	CHECK(ChatText::ShownName("Ly" + Utf8(0x061C) + "dia", 4) == "Lydia");
	CHECK(ChatText::ShownName("$Quit", 4) == " $Quit");
	CHECK(ChatText::ShownName(Utf8(0x3164), 4) == "Player 4");
	CHECK(Name::Characters(ChatText::ShownName(std::string(100, 'a'), 4)) == Name::MAX_CHARACTERS);
}

// ---- the messages ----------------------------------------------------------------------------------------------------

TEST("chat: the messages go there and back, carry no forms, and a broken one is none")
{
	CHECK(Type(MT::kChat) == 210);
	CHECK(Type(MT::kRemoteChat) == 211);
	CHECK(Type(MT::kChatRefused) == 212);
	for (const auto type : { MT::kChat, MT::kRemoteChat, MT::kChatRefused }) {
		CHECK(!FormTranslate::CarriesForms(type));
	}
	const ChatSay     say{ 7, "Hello" };
	const ChatLine    line{ 3, Times(Utf8(0x1F409), ChatText::MAX_CHARACTERS) };
	const ChatRefusal refusal{ 7, ChatRefusal::kNotAllowed };
	CHECK(Protocol::DecodeChatSay(Protocol::Encode(say)) == say);
	CHECK(Protocol::DecodeChatLine(Protocol::Encode(line)) == line);
	CHECK(Protocol::DecodeChatRefusal(Protocol::Encode(refusal)) == refusal);

	CHECK(!Protocol::DecodeChatSay(Protocol::Encode(ChatSay{ 0, "Hello" })));
	CHECK(!Protocol::DecodeChatSay(Protocol::Encode(ChatSay{ 1, "" })));
	CHECK(!Protocol::DecodeChatLine(Protocol::Encode(ChatLine{ 0, "Hello" })));
	CHECK(!Protocol::DecodeChatLine(Protocol::Encode(ChatLine{ 1, "" })));
	CHECK(!Protocol::DecodeChatRefusal(Protocol::Encode(ChatRefusal{ 0, 0 })));
	CHECK(!Protocol::DecodeChatRefusal(Protocol::Encode(ChatRefusal{ 1, 2 })));

	const auto broken = [](std::vector<std::uint8_t> a_packet, const auto& a_decode) {
		auto longer = a_packet;
		longer.push_back(0);
		CHECK(!a_decode(longer));
		while (!a_packet.empty()) {
			a_packet.pop_back();
			CHECK(!a_decode(a_packet));
		}
	};
	broken(Protocol::Encode(say), Protocol::DecodeChatSay);
	broken(Protocol::Encode(line), Protocol::DecodeChatLine);
	broken(Protocol::Encode(refusal), Protocol::DecodeChatRefusal);
	CHECK(!Protocol::DecodeChatSay(Protocol::Encode(line)));

	// A text that says it is longer than one may be is refused whole, though its bytes are all there.
	Protocol::Writer w{ MT::kChat };
	w.U32(1);
	w.LongStr(std::string(Protocol::MAX_CHAT_TEXT + 1, 'a'), 2000);
	CHECK(!Protocol::DecodeChatSay(w.Data()));
}

// ---- the server ------------------------------------------------------------------------------------------------------

TEST("chat: a line goes to every player in the session, its sender too, under the sender's number")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada", 11));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo", 12));
	REQUIRE(ada);
	REQUIRE(bo);
	f.fake->Connect(3);  // connected, and never let in
	Say(f, 1, 1, "Over here");
	Say(f, 2, 1, "Coming");
	Say(f, 3, 1, "Let me in");
	REQUIRE(f.fake->Settle());
	const std::vector<ChatLine> want{ { ada->playerId, "Over here" }, { bo->playerId, "Coming" } };
	for (const PeerId peer : { 1, 2 }) {
		const auto got = Take(f, peer);
		CHECK(got.lines == want);
		CHECK(got.refusals.empty());
	}
	CHECK(Take(f, 3).lines.empty());
}

TEST("chat: a joiner hears nothing that was said before")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 11)));
	Say(f, 1, 1, "Nobody is here yet");
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo", 12)));
	REQUIRE(f.fake->Settle());
	CHECK(Take(f, 2).lines.empty());
	Say(f, 1, 2, "Now you are");
	REQUIRE(f.fake->Settle());
	CHECK(Take(f, 2).lines.size() == 1u);
}

TEST("chat: a line that breaks the rules goes to nobody, and its sender alone is told")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 11)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo", 12)));
	Say(f, 1, 1, "<font size='99'>HUGE</font>");
	Say(f, 1, 2, "a" + Utf8(0x202E) + "b");
	Say(f, 1, 3, std::string(ChatText::MAX_CHARACTERS + 1, 'a'));
	Say(f, 1, 4, "a\xFF" "b");
	REQUIRE(f.fake->Settle());
	const auto got = Take(f, 1);
	CHECK(got.lines.empty());
	REQUIRE(got.refusals.size() == 4u);
	for (std::uint32_t i = 0; i < 4; ++i) {
		CHECK(got.refusals[i] == (ChatRefusal{ i + 1, ChatRefusal::kNotAllowed }));
	}
	const auto other = Take(f, 2);
	CHECK(other.lines.empty());
	CHECK(other.refusals.empty());
	CHECK(f.Logged("sent a chat line that breaks the rules for one; refused (counted after this)"));
}

TEST("chat: a flood is five lines, then refusals its sender is told of, themselves not without end; another player types on")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada", 11)));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo", 12));
	REQUIRE(bo);
	constexpr std::uint32_t SENT = 60;
	for (std::uint32_t i = 1; i <= SENT; ++i) {
		Say(f, 1, i, std::format("spam {}", i));
	}
	Say(f, 2, 1, "Stop it");
	REQUIRE(f.fake->Settle());
	const auto got = Take(f, 1);
	// Room comes back while this runs, one line every 2 s: a slow machine passes one or two more.
	const auto spam = std::ranges::count_if(got.lines, [&](const ChatLine& a_line) { return a_line.playerId != bo->playerId; });
	CHECK(spam >= 5 && spam <= 8);
	CHECK(got.refusals.size() >= 5u && got.refusals.size() <= 8u);
	REQUIRE(!got.refusals.empty());
	CHECK(got.refusals.front().number >= 6u);
	CHECK(std::ranges::all_of(got.refusals, [](const ChatRefusal& a_refusal) { return a_refusal.reason == ChatRefusal::kTooFast; }));
	CHECK(std::ranges::count(got.lines, ChatLine{ bo->playerId, "Stop it" }) == 1);
	CHECK(Take(f, 2).refusals.empty());
	const auto lines = f.LogLines();
	CHECK(std::ranges::count_if(lines, [](const std::string& a_line) { return a_line.find("chat lines faster") != std::string::npos; }) == 1);
}

TEST("chat: no text and no name of who said it is in the server's log")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Quillathe", 11)));
	Say(f, 1, 1, "<zebrafish>");  // refused for what it holds, while there is room
	for (std::uint32_t i = 2; i <= 13; ++i) {
		Say(f, 1, i, "zebrafish");
	}
	REQUIRE(f.fake->Settle());
	CHECK(f.Logged("breaks the rules"));
	CHECK(f.Logged("chat lines faster"));
	CHECK(!Take(f, 1).lines.empty());
	CHECK(!f.Logged("zebrafish"));
	CHECK(!f.Logged("Quillathe"));
}

TEST("chat: the game's side logs no line, no name and no length")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	std::size_t logs = 0;
	for (const auto& [name, code] : SourceTree::Code(*root, "src")) {
		if (name != "src/game/Chat.cpp" && name != "src/game/Menu.cpp") {
			continue;
		}
		for (auto at = code.find("logs::"); at != std::string::npos; at = code.find("logs::", at + 1)) {
			++logs;
			const auto call = code.substr(at, code.find(";\n", at) - at);
			for (const std::string_view word : { "text", "name", "value", "draft", "Draft", "line->", "a_line", "book", "Characters" }) {
				if (call.find(word) != std::string::npos) {
					Test::Fail(__FILE__, __LINE__, std::format("{} logs '{}'", name, call));
				}
			}
		}
	}
	CHECK(logs >= 5u);
}

// ---- the lines a game keeps ------------------------------------------------------------------------------------------

TEST("chat: the last hundred lines are kept, and six are on the screen for twelve seconds")
{
	ChatRules::Log log;
	log.Welcomed(2, 77);
	CHECK(log.Lines("You").empty());
	for (int i = 1; i <= 105; ++i) {
		CHECK(log.Heard(1, "Lydia", std::format("line {}", i), START + 1s * i));
	}
	const auto lines = log.Lines("You");
	REQUIRE(lines.size() == ChatRules::KEPT);
	CHECK(lines.front().text == "line 6");
	CHECK(lines.back().text == "line 105");
	CHECK(lines.back().number == 105u);
	CHECK(lines.back().name == "Lydia");
	CHECK(!lines.back().own);
	const auto recent = log.Recent(START + 105s, "You");
	REQUIRE(recent.size() == ChatRules::ON_SCREEN);
	CHECK(recent.front().text == "line 100");
	CHECK(recent.back().text == "line 105");
	CHECK(log.Recent(START + 105s + 11s, "You").size() == 1u);
	CHECK(log.Recent(START + 105s + 12s, "You").empty());
	CHECK(log.Heard(2, "You", "mine", START));
	CHECK(log.Lines("You").back().own);
}

TEST("chat: a line that is none by the rules is not shown, whatever server sent it")
{
	ChatRules::Log log;
	log.Welcomed(2, 77);
	for (const std::string_view text : { "", " ", "<b>x</b>", "a  b", "\xFF" }) {
		CHECK(!log.Heard(1, "Lydia", text, START));
	}
	CHECK(log.Lines("You").empty());
}

TEST("chat: a muted player's lines go from the screen and stay away, for this session and through a lost connection")
{
	ChatRules::Log log;
	log.Welcomed(2, 77);
	CHECK(log.Heard(1, "Lydia", "before", START));
	CHECK(log.Heard(3, "Serana", "hers", START));
	log.Mute(1, true);
	CHECK(log.Muted(1));
	CHECK(log.MutedCount() == 1u);
	CHECK(!log.Heard(1, "Lydia", "while muted", START));
	REQUIRE(log.Lines("You").size() == 1u);
	CHECK(log.Lines("You").front().text == "hers");
	CHECK(log.Recent(START, "You").size() == 1u);

	log.Welcomed(2, 77);  // the connection came back
	CHECK(log.Muted(1));
	CHECK(!log.Heard(1, "Lydia", "still", START));
	log.Mute(1, false);
	CHECK(log.Heard(1, "Lydia", "after", START));
	const auto lines = log.Lines("You");
	REQUIRE(lines.size() == 3u);  // what was said while muted is not among them
	CHECK(lines[0].text == "before");
	CHECK(lines[2].text == "after");

	log.Mute(2, true);  // ourselves
	CHECK(!log.Muted(2));

	log.Mute(1, true);
	log.Welcomed(1, 78);  // another session: its player 1 is somebody else
	CHECK(!log.Muted(1));
	CHECK(log.Lines("You").empty());
}

TEST("chat: a line the server refused waits to be sent again, once, and never over a newer one")
{
	ChatRules::Log log;
	log.Welcomed(2, 77);
	const auto first = log.Sending("first");
	const auto second = log.Sending("second");
	const auto third = log.Sending("third");
	CHECK(first == 1u);
	CHECK(third == 3u);
	CHECK(log.Heard(2, "You", "first", START));
	CHECK(!log.Refused(first));  // it was passed on
	CHECK(log.Refused(second));
	CHECK(!log.Refused(second));
	CHECK(log.Refused(third));
	CHECK(log.TakeDraft() == "second");
	CHECK(log.TakeDraft().empty());
	CHECK(!log.Refused(99));
	const auto lost = log.Sending("lost");
	log.Welcomed(2, 77);
	CHECK(!log.Refused(lost));
}

TEST("chat: our own lines are of another color than a friend's, whatever the friend is named")
{
	ChatRules::Log log;
	log.Welcomed(2, 77);
	CHECK(log.Heard(1, "You", "not you", START));
	CHECK(log.Heard(2, "You", "me", START));
	const auto lines = log.Lines("You");
	REQUIRE(lines.size() == 2u);
	CHECK(lines[0].name == lines[1].name);
	CHECK(ChatRules::NameColor(lines[0].own) != ChatRules::NameColor(lines[1].own));
}

TEST("chat: our own lines have the word for us of the language the player reads now, a friend's their name")
{
	ChatRules::Log log;
	log.Welcomed(2, 77);
	CHECK(log.Heard(2, "Ysolda", "mine", START));  // whatever name comes with it
	CHECK(log.Heard(1, "You", "a friend's", START));
	const auto names = [&] {
		std::vector<std::string> out;
		for (const auto& line : log.Lines(Text::Get("chat.you"))) {
			out.push_back(line.name);
		}
		for (const auto& line : log.Recent(START, Text::Get("chat.you"))) {
			out.push_back(line.name);
		}
		return out;
	};
	CHECK((names() == std::vector<std::string>{ "You", "You", "You", "You" }));
	Text::Use("de", Text::Parse("chat.you = Du\n"));
	const auto german = names();
	Text::Use("en", {});
	CHECK((german == std::vector<std::string>{ "Du", "You", "Du", "You" }));
	CHECK((names() == std::vector<std::string>{ "You", "You", "You", "You" }));
}

TEST("chat: the HUD's lines are clear of the subtitles and of the middle of the screen")
{
	constexpr float STAGE_HEIGHT = 720, STAGE_MIDDLE = 640, SUBTITLES_TOP = 534;
	CHECK(STAGE_HEIGHT - ChatRules::ABOVE_BOTTOM + ChatRules::MARGIN < SUBTITLES_TOP);
	CHECK(ChatRules::LEFT + ChatRules::WIDTH < STAGE_MIDDLE);
	CHECK(STAGE_HEIGHT - ChatRules::ABOVE_BOTTOM - ChatRules::TALLEST > 0);
}

TEST("chat: a line that does not fit is not drawn, but the newest is, cut to the room")
{
	CHECK(ChatRules::Height(40, 300, false) == 40.0f);
	CHECK(ChatRules::Height(300, 300, false) == 300.0f);
	CHECK(!ChatRules::Height(301, 300, false));
	CHECK(ChatRules::Height(40, 300, true) == 40.0f);
	CHECK(ChatRules::Height(420, 300, true) == 300.0f);
}

// ---- the key ---------------------------------------------------------------------------------------------------------

TEST("chat: its key opens it only where the keys are the player's")
{
	const ChatRules::Place playing{ .inSession = true, .inWorld = true, .gameplay = true };
	CHECK(ChatRules::CanOpen(playing));
	const auto without = [&](auto a_change) {
		auto place = playing;
		a_change(place);
		return !ChatRules::CanOpen(place);
	};
	CHECK(without([](ChatRules::Place& a_p) { a_p.inSession = false; }));
	CHECK(without([](ChatRules::Place& a_p) { a_p.inWorld = false; }));
	CHECK(without([](ChatRules::Place& a_p) { a_p.modal = true; }));
	CHECK(without([](ChatRules::Place& a_p) { a_p.textField = true; }));
	CHECK(without([](ChatRules::Place& a_p) { a_p.paused = true; }));
	CHECK(without([](ChatRules::Place& a_p) { a_p.loading = true; }));
	CHECK(without([](ChatRules::Place& a_p) { a_p.gameplay = false; }));
	CHECK(without([](ChatRules::Place& a_p) { a_p.attacking = true; }));
}

TEST("chat: an attack is held until it is let go, or is told of no more")
{
	ChatRules::HeldAttack attack;
	CHECK(!attack.Held(START));
	attack.Down(START);
	CHECK(attack.Held(START));
	CHECK(attack.Held(START + 400ms));
	attack.Down(START + 400ms);
	CHECK(attack.Held(START + 800ms));
	CHECK(!attack.Held(START + 900ms));  // its release was missed
	attack.Down(START + 1s);
	attack.Up();
	CHECK(!attack.Held(START + 1s));
}

TEST("chat: the key that opened it types nothing until it is let go or another goes down")
{
	ChatRules::Opener opener;
	CHECK(opener.Takes());
	opener.Opened();
	CHECK(!opener.Takes());
	opener.KeyUp();
	CHECK(opener.Takes());
	opener.Opened();
	opener.KeyDown();
	CHECK(opener.Takes());
}

// ---- the menu's pages ------------------------------------------------------------------------------------------------

TEST("chat page: from its key a line is typed at once, cleaned as it goes, sent with Enter, and the menu is done")
{
	Model model;
	auto  world = InSession();
	model.OpenChat();
	CHECK(model.At() == Page::kChat);
	CHECK(model.Typing());
	CHECK(model.WantsDraft());
	CHECK(model.Show(world).page == Page::kChat);
	CHECK(model.Show(world).body == Text::Get("chat.none"));
	model.Type("Hello");
	model.Type(" ");  // the space stays while the next word is to come
	model.Type("  <i>Lydia");
	CHECK(!model.WantsDraft());
	auto view = model.Show(world);
	REQUIRE(view.rows.size() == 1u);
	CHECK(view.rows[0].value == "Hello iLydia_");
	CHECK(view.rows[0].personal);  // the developer channel leaves it out
	CHECK(view.rows[0].what == "12/200");
	CHECK(!model.Press(Key::kErase, world));
	CHECK(model.Draft() == "Hello iLydi");
	model.Type("\xC3\xA9");
	CHECK(!model.Press(Key::kErase, world));  // a whole character
	CHECK(model.Draft() == "Hello iLydi");
	const auto say = model.Press(Key::kSelect, world);
	REQUIRE(say);
	CHECK(*say == (Command{ .kind = Command::Kind::kSay, .value = "Hello iLydi", .close = true }));
	CHECK(model.Draft().empty());

	model.OpenChat();
	for (const std::string_view key : { "H", "i", " ", "y", "o", "u" }) {  // as a keyboard gives them
		model.Type(key);
	}
	CHECK(model.Draft() == "Hi you");

	model.OpenChat();
	model.Type(std::string(300, 'a'));
	CHECK(model.Draft().size() == ChatText::MAX_CHARACTERS);
	model.Type("b");
	CHECK(model.Draft().size() == ChatText::MAX_CHARACTERS);
	model.OpenChat();
	model.Type("$Continue");
	CHECK(model.Show(world).rows[0].value == " $Continue_");
}

TEST("chat page: Enter on nothing and Esc close it, sending nothing")
{
	Model      model;
	const auto world = InSession();
	model.OpenChat();
	model.Type(" ");
	CHECK(model.Press(Key::kSelect, world) == Command{ Command::Kind::kClose });
	model.OpenChat();
	model.Type("never mind");
	CHECK(model.Press(Key::kBack, world) == Command{ Command::Kind::kClose });
	CHECK(model.Draft().empty());
	// Keys that come after are nothing to it.
	CHECK(!model.Press(Key::kErase, world));
	CHECK(model.Press(Key::kSelect, world) == Command{ Command::Kind::kClose });
}

TEST("chat page: from the menu it stays open after a line, and Esc goes back")
{
	Model      model;
	const auto world = InSession();
	REQUIRE(!model.Press(Key::kEnd, world));
	while (model.Show(world).rows.at(model.Show(world).focus).id != "chat") {
		(void)model.Press(Key::kUp, world);
	}
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(model.At() == Page::kChat);
	model.Type("Hello");
	CHECK(model.Press(Key::kSelect, world) == (Command{ .kind = Command::Kind::kSay, .value = "Hello", .close = false }));
	CHECK(model.Typing());
	CHECK(!model.Press(Key::kBack, world));
	CHECK(model.At() == Page::kMain);
	CHECK(!model.Typing());
	// Out of a session there is neither page.
	World alone;
	alone.inWorld = true;
	for (const auto& row : model.Show(alone).rows) {
		CHECK(row.id != "chat" && row.id != "players");
	}
}

TEST("chat page: older lines come with Up, Page Up and the wheel, stay put as new ones come, and End of them follows again")
{
	Model model;
	auto  world = InSession();
	model.OpenChat();
	CHECK(!model.Press(Key::kUp, world));  // nothing to go to
	world.chat = Said(30);
	auto view = model.Show(world);
	REQUIRE(view.chat.size() == MenuModel::CHAT_DRAWN);
	CHECK(view.chat.back().number == 30u);
	CHECK(!model.Press(Key::kUp, world));
	CHECK(model.Show(world).chat.back().number == 29u);
	CHECK(!model.Press(Key::kPageUp, world));
	CHECK(model.Show(world).chat.back().number == 24u);
	world.chat = Said(34);
	CHECK(model.Show(world).chat.back().number == 24u);
	model.Scroll(-3, world);
	CHECK(model.Show(world).chat.back().number == 21u);
	model.Scroll(-300, world);
	CHECK(model.Show(world).chat.size() == 1u);
	CHECK(model.Show(world).chat.back().number == 1u);
	world.chat.erase(world.chat.begin(), world.chat.begin() + 3);  // the one it was on is no longer kept
	CHECK(model.Show(world).chat.size() == 1u);
	CHECK(model.Show(world).chat.back().number == 4u);
	model.Scroll(300, world);
	CHECK(model.Show(world).chat.back().number == 34u);
	world.chat = Said(35);
	CHECK(model.Show(world).chat.back().number == 35u);
	// A line sent goes back to the newest.
	(void)model.Press(Key::kPageUp, world);
	model.Type("Hi");
	(void)model.Press(Key::kSelect, world);
	CHECK(model.Show(world).chat.back().number == 35u);
	// A new line is something to draw.
	const auto before = model.Show(world);
	world.chat = Said(36);
	CHECK(!(model.Show(world) == before));
}

TEST("players page: one row each, and on its page a row that mutes that player or lets them speak again")
{
	Model      model;
	const auto world = InSession();
	while (model.Show(world).rows.at(model.Show(world).focus).id != "players") {
		(void)model.Press(Key::kDown, world);
	}
	CHECK(!model.Press(Key::kSelect, world));
	REQUIRE(model.At() == Page::kPlayers);
	const auto view = model.Show(world);
	REQUIRE(view.rows.size() == 3u);
	CHECK(view.rows[0].label == "Lydia");
	CHECK(view.rows[0].value.empty());
	CHECK(view.rows[0].personal);
	CHECK(view.rows[1].value == Text::Get("players.muted"));
	CHECK(!model.Press(Key::kSelect, world));
	REQUIRE(model.At() == Page::kPlayer);
	CHECK(model.Show(world).rows.at(0).id == "mute");
	CHECK(model.Show(world).rows.at(0).value == Text::Get("value.off"));
	CHECK(model.Press(Key::kSelect, world) == (Command{ .kind = Command::Kind::kMute, .id = 1 }));
	CHECK(model.At() == Page::kPlayer);  // it shows what became of it
	CHECK(!model.Press(Key::kBack, world));
	REQUIRE(model.At() == Page::kPlayers);
	(void)model.Press(Key::kDown, world);
	CHECK(!model.Press(Key::kSelect, world));
	CHECK(model.Show(world).rows.at(0).value == Text::Get("value.on"));
	CHECK(model.Press(Key::kSelect, world) == (Command{ .kind = Command::Kind::kMute, .id = 3 }));
}

TEST("chat page: a message box or a load closes it, the text kept; the rest of the menu stays under a box")
{
	Model model;
	CHECK(!model.GoesFor(false, true));
	CHECK(model.GoesFor(true, false));
	model.OpenChat();
	model.Type("half a line");
	CHECK(!model.GoesFor(false, false));
	CHECK(model.GoesFor(true, false));
	CHECK(model.GoesFor(false, true));
	CHECK(model.Draft() == "half a line");
}

TEST("chat page: what is typed for a setting is no line of the chat")
{
	Model model;
	World alone;
	alone.inWorld = true;
	while (model.Show(alone).rows.at(model.Show(alone).focus).id != "address") {
		(void)model.Press(Key::kDown, alone);
	}
	(void)model.Press(Key::kSelect, alone);
	CHECK(!model.WantsDraft());
	model.Type("host.example");
	REQUIRE(model.Typing());
	CHECK(model.Draft().empty());
}

TEST("chat page: a session that ends takes it and the players' page along")
{
	Model      model;
	const auto world = InSession();
	model.OpenChat();
	CHECK(model.SessionChanged(world.now) == Command{ Command::Kind::kClose });
	model.Open();
	while (model.Show(world).rows.at(model.Show(world).focus).id != "players") {
		(void)model.Press(Key::kDown, world);
	}
	(void)model.Press(Key::kSelect, world);
	CHECK(!model.SessionChanged(world.now));
	CHECK(model.At() == Page::kMain);
}
