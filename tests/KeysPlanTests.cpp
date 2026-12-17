// The dev channel's scripted keyboard and mouse (src/game/KeysPlan.h): the keys command's parsing, and what each poll of
// the game's input is told of presses, holds, releases, the wheel, the mouse's movement and typed text.

#include "Test.h"

#include "game/KeysPlan.h"

using namespace std::chrono_literals;
using KeysPlan::Clock;
using KeysPlan::Device;
using KeysPlan::Edge;
using KeysPlan::Key;
using Kind = KeysPlan::Command::Kind;

namespace
{
	const auto START = Clock::time_point{} + 1h;

	constexpr Key W{ Device::kKeyboard, 0x11 };
	constexpr Key SHIFT{ Device::kKeyboard, 0x2A };
	constexpr Key LMB{ Device::kMouse, 0 };

	KeysPlan::Command ParseOk(std::string_view a_line)
	{
		auto parsed = KeysPlan::Parse(a_line);
		if (const auto error = std::get_if<std::string>(&parsed)) {
			Test::Fail(__FILE__, __LINE__, std::format("'{}' did not parse: {}", a_line, *error));
			throw Test::Abort{};
		}
		return std::get<KeysPlan::Command>(parsed);
	}

	bool Refused(std::string_view a_line)
	{
		const auto parsed = KeysPlan::Parse(a_line);
		return std::holds_alternative<std::string>(parsed) && std::get<std::string>(parsed).starts_with("error: ");
	}

	using Edges = std::vector<Edge>;
}

TEST("keys: every name is its own key")
{
	for (std::size_t i = 0; i < KeysPlan::KEYS.size(); ++i) {
		for (std::size_t j = i + 1; j < KeysPlan::KEYS.size(); ++j) {
			CHECK(KeysPlan::KEYS[i].name != KeysPlan::KEYS[j].name);
			CHECK(!(KeysPlan::KEYS[i].key == KeysPlan::KEYS[j].key));
		}
	}
	CHECK(KeysPlan::Find("w") == W);
	CHECK(KeysPlan::Find("lmb") == LMB);
	CHECK(!KeysPlan::Find("W"));
	CHECK(!KeysPlan::Find(""));
	CHECK(KeysPlan::Name(W) == "w");
}

TEST("keys: the command's lines")
{
	CHECK(ParseOk("").kind == Kind::kStatus);
	CHECK(ParseOk(" status ").kind == Kind::kStatus);
	CHECK(ParseOk("off").kind == Kind::kOff);

	const auto press = ParseOk("press shift+w 1500");
	CHECK(press.kind == Kind::kPress);
	CHECK(press.keys == (std::vector<Key>{ SHIFT, W }));
	CHECK(press.hold == 1500ms);
	CHECK(!ParseOk("press f1").hold);
	CHECK(ParseOk("press w+w").keys.size() == 1);
	CHECK(ParseOk("up w").kind == Kind::kUp);

	const auto move = ParseOk("move -300 40 500");
	CHECK(move.kind == Kind::kMove);
	CHECK(move.x == -300 && move.y == 40);
	CHECK(move.hold == 500ms);

	CHECK(ParseOk("wheel up").notches == 1);
	CHECK(ParseOk("wheel down 3").notches == -3);

	CHECK(ParseOk("type two  words ").text == "two  words ");
}

TEST("keys: lines that are refused")
{
	for (const auto line : { "press", "press w+", "press +w", "press w++a", "press nokey", "press w -1", "press w 60001", "press w 1s", "press w 10 10",
			 "press q+w+e+r+t+y+u", "up", "up w 100", "off now", "status now", "move", "move 1", "move a b", "move 1.5 0", "move 20001 0", "move 1 1 1 1", "wheel",
			 "wheel left", "wheel up 0", "wheel up 51", "wheel up 1 1", "type", "type ", "type a\tb", "jump" }) {
		if (!Refused(line)) {
			Test::Fail(__FILE__, __LINE__, std::format("'{}' was taken", line));
		}
	}
	CHECK(Refused("type " + std::string(KeysPlan::MAX_TEXT + 1, 'a')));
}

TEST("keys: a press goes down once, is held, and goes up once")
{
	KeysPlan::Keys keys;
	CHECK(keys.Press(W, START + 100ms));
	CHECK(keys.Buttons(Device::kKeyboard, START, 10) == (Edges{ { W, false, true } }));
	CHECK(keys.Buttons(Device::kKeyboard, START + 50ms, 10) == (Edges{ { W, true, true } }));
	CHECK(keys.Buttons(Device::kKeyboard, START + 100ms, 10) == (Edges{ { W, true, false } }));
	CHECK(keys.Buttons(Device::kKeyboard, START + 110ms, 10).empty());
	CHECK(keys.Idle());
}

TEST("keys: a press shorter than a frame is still told, then let go")
{
	KeysPlan::Keys keys;
	keys.Press(W, START);
	CHECK(keys.Buttons(Device::kKeyboard, START + 1s, 10) == (Edges{ { W, false, true } }));
	CHECK(keys.Buttons(Device::kKeyboard, START + 2s, 10) == (Edges{ { W, true, false } }));
}

TEST("keys: each device's poll is told only its own buttons")
{
	KeysPlan::Keys keys;
	keys.Press(W, START + 1s);
	keys.Press(LMB, START + 1s);
	CHECK(keys.Buttons(Device::kMouse, START, 10) == (Edges{ { LMB, false, true } }));
	CHECK(keys.Buttons(Device::kKeyboard, START, 10) == (Edges{ { W, false, true } }));
	CHECK(keys.Buttons(Device::kMouse, START + 1s, 10) == (Edges{ { LMB, true, false } }));
	CHECK(keys.Buttons(Device::kKeyboard, START + 1s, 10) == (Edges{ { W, true, false } }));
}

TEST("keys: what doesn't fit the game's queue waits for the next poll")
{
	KeysPlan::Keys keys;
	keys.Press(W, START + 100ms);
	CHECK(keys.Buttons(Device::kKeyboard, START, 0).empty());
	CHECK(keys.Buttons(Device::kKeyboard, START, 10) == (Edges{ { W, false, true } }));
	CHECK(keys.Buttons(Device::kKeyboard, START + 1s, 0).empty());
	CHECK(!keys.Idle());
	// A release goes before a new press when only one fits.
	keys.Press(SHIFT, START + 5s);
	CHECK(keys.Buttons(Device::kKeyboard, START + 1s, 1) == (Edges{ { W, true, false } }));
	CHECK(keys.Buttons(Device::kKeyboard, START + 1s, 1) == (Edges{ { SHIFT, false, true } }));
}

TEST("keys: a key held already takes the new time, and no more than the most are held")
{
	KeysPlan::Keys keys;
	keys.Press(W, START + 100ms);
	(void)keys.Buttons(Device::kKeyboard, START, 10);
	CHECK(keys.Press(W, START + 1s));
	CHECK(keys.Buttons(Device::kKeyboard, START + 500ms, 10) == (Edges{ { W, true, true } }));
	for (std::uint32_t id = 2; id < 1 + KeysPlan::MAX_KEYS; ++id) {
		CHECK(keys.Press({ Device::kKeyboard, id }, START + 1s));
	}
	CHECK(!keys.HasRoomFor({ SHIFT }));
	CHECK(keys.HasRoomFor({ W }));
	CHECK(!keys.Press(SHIFT, START + 1s));
}

TEST("keys: up and off let go of what the game was told, and forget the rest")
{
	KeysPlan::Keys keys;
	keys.Press(W, START + 1min);
	(void)keys.Buttons(Device::kKeyboard, START, 10);
	keys.Up(W, START + 10ms);
	CHECK(keys.Buttons(Device::kKeyboard, START + 20ms, 10) == (Edges{ { W, true, false } }));

	keys.Press(W, START + 1min);
	(void)keys.Buttons(Device::kKeyboard, START, 10);
	keys.Press(SHIFT, START + 1min);  // the game never heard of it
	keys.Move(100, 0, START, 1000ms);
	keys.Wheel(3);
	keys.Type("abc");
	keys.Off(START + 10ms);
	CHECK(keys.Buttons(Device::kKeyboard, START + 20ms, 10) == (Edges{ { W, true, false } }));
	CHECK(!keys.Moved(START + 20ms));
	CHECK(!keys.Notch(10));
	CHECK(!keys.Typed(5));
	CHECK(keys.Idle());
}

TEST("keys: a move adds up to exactly what was asked, however the frames fall")
{
	KeysPlan::Keys keys;
	keys.Move(-1001, 337, START, 500ms);
	int x = 0, y = 0;
	for (auto at = START; !keys.Idle(); at += 7ms) {
		if (const auto step = keys.Moved(at)) {
			CHECK(std::abs(step->first) < 30);
			x += step->first;
			y += step->second;
		}
		REQUIRE(at < START + 2s);
	}
	CHECK(x == -1001);
	CHECK(y == 337);

	keys.Move(50, -20, START, 0ms);  // no time given: at once
	CHECK(keys.Moved(START) == (std::pair{ 50, -20 }));
	CHECK(keys.Idle());
}

TEST("keys: the wheel goes a notch a poll, when both of its events fit")
{
	KeysPlan::Keys keys;
	keys.Wheel(-2);
	CHECK(!keys.Notch(1));
	CHECK(keys.Notch(2) == (Key{ Device::kMouse, KeysPlan::WHEEL_DOWN }));
	CHECK(keys.Notch(10) == (Key{ Device::kMouse, KeysPlan::WHEEL_DOWN }));
	CHECK(!keys.Notch(10));
	keys.Wheel(1);
	CHECK(keys.Notch(10) == (Key{ Device::kMouse, KeysPlan::WHEEL_UP }));
	CHECK(keys.Idle());
}

TEST("keys: text goes a character a poll, and the status never shows it")
{
	KeysPlan::Keys keys;
	keys.Type("ab");
	CHECK(keys.Describe().find("ab") == std::string::npos);
	CHECK(!keys.Typed(0));
	CHECK(keys.Typed(5) == 'a');
	CHECK(keys.Typed(5) == 'b');
	CHECK(!keys.Typed(5));
}
