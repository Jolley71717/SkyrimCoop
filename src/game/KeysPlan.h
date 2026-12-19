#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The dev channel's scripted keyboard and mouse (VirtualKeys.cpp adds its events to the game's own input queue), for
// rig tests of what the virtual gamepad (PadPlan.h) can't reach: hotkeys, menus, the mouse's look, typed text. What is
// held and for how long, the `keys` command's parsing and what each poll of the game's input is told; no game here, so it
// is unit tested. Dev channel only.
//
// New for Skyrim, after F4Multiplayer's src/game/InjectInput.h (a press and its release, each told to the game once).
namespace KeysPlan
{
	using Clock = std::chrono::steady_clock;

	enum class Device : std::uint8_t
	{
		kKeyboard,
		kMouse,
	};

	// A key or mouse button as the game's input devices number them: a DirectInput scan code, or the mouse's 0-9.
	struct Key
	{
		Device        device = Device::kKeyboard;
		std::uint32_t id = 0;

		friend bool operator==(const Key&, const Key&) = default;
	};

	inline constexpr std::uint32_t WHEEL_UP = 8;
	inline constexpr std::uint32_t WHEEL_DOWN = 9;

	struct KeyName
	{
		std::string_view name;
		Key              key;
	};
	inline constexpr std::array KEYS = std::to_array<KeyName>({
		{ "esc", { Device::kKeyboard, 0x01 } },
		{ "1", { Device::kKeyboard, 0x02 } },
		{ "2", { Device::kKeyboard, 0x03 } },
		{ "3", { Device::kKeyboard, 0x04 } },
		{ "4", { Device::kKeyboard, 0x05 } },
		{ "5", { Device::kKeyboard, 0x06 } },
		{ "6", { Device::kKeyboard, 0x07 } },
		{ "7", { Device::kKeyboard, 0x08 } },
		{ "8", { Device::kKeyboard, 0x09 } },
		{ "9", { Device::kKeyboard, 0x0A } },
		{ "0", { Device::kKeyboard, 0x0B } },
		{ "minus", { Device::kKeyboard, 0x0C } },
		{ "equals", { Device::kKeyboard, 0x0D } },
		{ "backspace", { Device::kKeyboard, 0x0E } },
		{ "tab", { Device::kKeyboard, 0x0F } },
		{ "q", { Device::kKeyboard, 0x10 } },
		{ "w", { Device::kKeyboard, 0x11 } },
		{ "e", { Device::kKeyboard, 0x12 } },
		{ "r", { Device::kKeyboard, 0x13 } },
		{ "t", { Device::kKeyboard, 0x14 } },
		{ "y", { Device::kKeyboard, 0x15 } },
		{ "u", { Device::kKeyboard, 0x16 } },
		{ "i", { Device::kKeyboard, 0x17 } },
		{ "o", { Device::kKeyboard, 0x18 } },
		{ "p", { Device::kKeyboard, 0x19 } },
		{ "enter", { Device::kKeyboard, 0x1C } },
		{ "ctrl", { Device::kKeyboard, 0x1D } },
		{ "a", { Device::kKeyboard, 0x1E } },
		{ "s", { Device::kKeyboard, 0x1F } },
		{ "d", { Device::kKeyboard, 0x20 } },
		{ "f", { Device::kKeyboard, 0x21 } },
		{ "g", { Device::kKeyboard, 0x22 } },
		{ "h", { Device::kKeyboard, 0x23 } },
		{ "j", { Device::kKeyboard, 0x24 } },
		{ "k", { Device::kKeyboard, 0x25 } },
		{ "l", { Device::kKeyboard, 0x26 } },
		{ "tilde", { Device::kKeyboard, 0x29 } },
		{ "shift", { Device::kKeyboard, 0x2A } },
		{ "z", { Device::kKeyboard, 0x2C } },
		{ "x", { Device::kKeyboard, 0x2D } },
		{ "c", { Device::kKeyboard, 0x2E } },
		{ "v", { Device::kKeyboard, 0x2F } },
		{ "b", { Device::kKeyboard, 0x30 } },
		{ "n", { Device::kKeyboard, 0x31 } },
		{ "m", { Device::kKeyboard, 0x32 } },
		{ "comma", { Device::kKeyboard, 0x33 } },
		{ "period", { Device::kKeyboard, 0x34 } },
		{ "slash", { Device::kKeyboard, 0x35 } },
		{ "alt", { Device::kKeyboard, 0x38 } },
		{ "space", { Device::kKeyboard, 0x39 } },
		{ "capslock", { Device::kKeyboard, 0x3A } },
		{ "f1", { Device::kKeyboard, 0x3B } },
		{ "f2", { Device::kKeyboard, 0x3C } },
		{ "f3", { Device::kKeyboard, 0x3D } },
		{ "f4", { Device::kKeyboard, 0x3E } },
		{ "f5", { Device::kKeyboard, 0x3F } },
		{ "f6", { Device::kKeyboard, 0x40 } },
		{ "f7", { Device::kKeyboard, 0x41 } },
		{ "f8", { Device::kKeyboard, 0x42 } },
		{ "f9", { Device::kKeyboard, 0x43 } },
		{ "f10", { Device::kKeyboard, 0x44 } },
		{ "f11", { Device::kKeyboard, 0x57 } },
		{ "f12", { Device::kKeyboard, 0x58 } },
		{ "home", { Device::kKeyboard, 0xC7 } },
		{ "up", { Device::kKeyboard, 0xC8 } },
		{ "pageup", { Device::kKeyboard, 0xC9 } },
		{ "left", { Device::kKeyboard, 0xCB } },
		{ "right", { Device::kKeyboard, 0xCD } },
		{ "end", { Device::kKeyboard, 0xCF } },
		{ "down", { Device::kKeyboard, 0xD0 } },
		{ "pagedown", { Device::kKeyboard, 0xD1 } },
		{ "insert", { Device::kKeyboard, 0xD2 } },
		{ "delete", { Device::kKeyboard, 0xD3 } },
		{ "lmb", { Device::kMouse, 0 } },
		{ "rmb", { Device::kMouse, 1 } },
		{ "mmb", { Device::kMouse, 2 } },
		{ "mb4", { Device::kMouse, 3 } },
		{ "mb5", { Device::kMouse, 4 } },
	});

	inline std::optional<Key> Find(std::string_view a_name)
	{
		for (const auto& entry : KEYS) {
			if (entry.name == a_name) {
				return entry.key;
			}
		}
		return std::nullopt;
	}

	inline std::string Name(Key a_key)
	{
		for (const auto& entry : KEYS) {
			if (entry.key == a_key) {
				return std::string{ entry.name };
			}
		}
		return std::format("{}{:02X}", a_key.device == Device::kMouse ? "mouse" : "key", a_key.id);
	}

	inline constexpr auto        TAP = std::chrono::milliseconds(100);         // a key with no time given
	inline constexpr auto        MAX_HOLD = std::chrono::milliseconds(60000);  // every hold ends by itself, so a script that dies leaves nothing down
	inline constexpr std::size_t MAX_KEYS = 6;                                 // held at once: the game's queue takes 10 button events a frame from every device
	inline constexpr int         MAX_MOVE = 20000;                             // mouse counts, each way
	inline constexpr int         MAX_NOTCHES = 50;
	inline constexpr std::size_t MAX_TEXT = 128;

	struct Command
	{
		enum class Kind : std::uint8_t
		{
			kStatus,
			kOff,
			kPress,
			kUp,
			kMove,
			kWheel,
			kType,
		};
		Kind                                     kind = Kind::kStatus;
		std::vector<Key>                         keys;
		int                                      x = 0;        // a move's counts (right and down are positive, as the mouse's are)
		int                                      y = 0;
		int                                      notches = 0;  // a wheel's: up is positive
		std::string                              text;
		std::optional<std::chrono::milliseconds> hold;
	};

	inline constexpr std::string_view USAGE =
		"usage: keys [status] | off | press <key>[+<key>...] [ms] | up <key>[+<key>...] | move <dx> <dy> [ms] | wheel up|down [notches] | type <text> "
		"(a key: a-z 0-9 f1-f12 esc enter space tab shift ctrl alt up down left right..., lmb rmb mmb mb4 mb5; ms: 0 to 60000)";

	inline std::optional<int> Whole(std::string_view a_text)
	{
		int        value = 0;
		const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value);
		if (a_text.empty() || error != std::errc{} || end != a_text.data() + a_text.size()) {
			return std::nullopt;
		}
		return value;
	}

	// A command, or what is wrong with the line ("error: ...").
	inline std::variant<Command, std::string> Parse(std::string_view a_args)
	{
		const auto error = [](std::string_view a_what) { return std::string{ "error: " } + std::string{ a_what } + "; " + std::string{ USAGE }; };

		std::vector<std::string_view> words;
		std::size_t                   textAt = std::string_view::npos;  // where the second word starts: the rest of a `type`
		for (std::size_t at = a_args.find_first_not_of(' '); at != std::string_view::npos;) {
			if (words.size() == 1) {
				textAt = at;
			}
			const auto end = a_args.find(' ', at);
			words.push_back(a_args.substr(at, end == std::string_view::npos ? end : end - at));
			at = end == std::string_view::npos ? end : a_args.find_first_not_of(' ', end);
		}

		Command command;
		if (words.empty() || (words.size() == 1 && words[0] == "status")) {
			return command;
		}
		const auto verb = words[0];
		using Kind = Command::Kind;

		// An optional hold at a_at, and nothing after it.
		const auto tail = [&](std::size_t a_at) -> std::optional<std::string> {
			if (words.size() > a_at + 1) {
				return error("too many words");
			}
			if (words.size() == a_at + 1) {
				const auto ms = Whole(words[a_at]);
				if (!ms || *ms < 0 || std::chrono::milliseconds(*ms) > MAX_HOLD) {
					return error("a time is milliseconds, 0 to 60000");
				}
				command.hold = std::chrono::milliseconds(*ms);
			}
			return std::nullopt;
		};

		if (verb == "off") {
			if (words.size() != 1) {
				return error("too many words");
			}
			command.kind = Kind::kOff;
			return command;
		}
		if (verb == "press" || verb == "up") {
			if (words.size() < 2) {
				return error(std::format("{} wants a key", verb));
			}
			for (auto names = words[1];;) {  // key+key+...: an empty one (a+, a++b) is no key
				const auto plus = names.find('+');
				const auto key = Find(names.substr(0, plus));
				if (!key) {
					return error(std::format("no key '{}'", names.substr(0, plus)));
				}
				if (std::ranges::find(command.keys, *key) == command.keys.end()) {
					command.keys.push_back(*key);
				}
				if (plus == std::string_view::npos) {
					break;
				}
				names.remove_prefix(plus + 1);
			}
			if (command.keys.size() > MAX_KEYS) {
				return error(std::format("at most {} keys at once", MAX_KEYS));
			}
			command.kind = verb == "press" ? Kind::kPress : Kind::kUp;
			if (command.kind == Kind::kUp && words.size() > 2) {
				return error("too many words");
			}
			if (auto bad = tail(2)) {
				return *bad;
			}
			return command;
		}
		if (verb == "move") {
			const auto x = words.size() > 1 ? Whole(words[1]) : std::nullopt;
			const auto y = words.size() > 2 ? Whole(words[2]) : std::nullopt;
			if (!x || !y || *x < -MAX_MOVE || *x > MAX_MOVE || *y < -MAX_MOVE || *y > MAX_MOVE) {
				return error(std::format("move wants dx and dy, whole counts up to {} each way", MAX_MOVE));
			}
			command.kind = Kind::kMove;
			command.x = *x;
			command.y = *y;
			if (auto bad = tail(3)) {
				return *bad;
			}
			return command;
		}
		if (verb == "wheel") {
			if (words.size() < 2 || (words[1] != "up" && words[1] != "down")) {
				return error("wheel wants up or down");
			}
			if (words.size() > 3) {
				return error("too many words");
			}
			const auto notches = words.size() == 3 ? Whole(words[2]) : std::optional{ 1 };
			if (!notches || *notches < 1 || *notches > MAX_NOTCHES) {
				return error(std::format("notches are 1 to {}", MAX_NOTCHES));
			}
			command.kind = Kind::kWheel;
			command.notches = words[1] == "up" ? *notches : -*notches;
			return command;
		}
		if (verb == "type") {
			if (textAt == std::string_view::npos) {
				return error("type wants a text");
			}
			const auto text = a_args.substr(textAt);  // its inner and last spaces kept
			if (text.size() > MAX_TEXT || std::ranges::any_of(text, [](char a_c) { return a_c < 0x20 || a_c > 0x7E; })) {
				return error(std::format("a text is plain ASCII, at most {} characters", MAX_TEXT));
			}
			command.kind = Kind::kType;
			command.text = text;
			return command;
		}
		return error(std::format("no keys command '{}'", verb));
	}

	// One button told to the game in one poll: what it was in the last one and is now, as the game's own devices say it.
	struct Edge
	{
		Key  key;
		bool was = false;
		bool is = false;

		friend bool operator==(const Edge&, const Edge&) = default;
	};

	// What the scripted keyboard and mouse hold, read once per poll of the game's input (a frame). The game's queue is
	// small and drops what doesn't fit without a word, so each reader is told the room left and what doesn't fit waits for
	// the next poll: a release that was lost would leave a key down for good.
	class Keys
	{
	public:
		// Holds the key until a_until. One held already stays down (a real key can't go down twice) and takes the new time.
		// false: too many held at once, nothing changed.
		bool Press(Key a_key, Clock::time_point a_until)
		{
			for (auto& entry : held) {
				if (entry.key == a_key) {
					entry.until = a_until;
					return true;
				}
			}
			if (held.size() >= MAX_KEYS) {
				return false;
			}
			held.push_back({ a_key, a_until, false });
			return true;
		}

		[[nodiscard]] bool HasRoomFor(const std::vector<Key>& a_keys) const
		{
			const auto more = std::ranges::count_if(a_keys, [&](Key a_key) { return std::ranges::find(held, a_key, &Held::key) == held.end(); });
			return held.size() + static_cast<std::size_t>(more) <= MAX_KEYS;
		}

		void Up(Key a_key, Clock::time_point a_now)
		{
			for (auto& entry : held) {
				if (entry.key == a_key) {
					entry.until = std::min(entry.until, a_now);
				}
			}
		}

		// A move spread evenly over a_over (zero: all of it in the next poll). What was left of one before it is dropped.
		void Move(int a_x, int a_y, Clock::time_point a_now, std::chrono::milliseconds a_over) { move = Moving{ a_x, a_y, 0, 0, a_now, a_over }; }

		void Wheel(int a_notches) { wheel = std::clamp(wheel + a_notches, -MAX_NOTCHES, MAX_NOTCHES); }

		void Type(std::string_view a_text) { text += a_text; }

		// Everything let go: keys the game was told of go up in the next poll, the rest is forgotten.
		void Off(Clock::time_point a_now)
		{
			std::erase_if(held, [](const Held& a_held) { return !a_held.told; });
			for (auto& entry : held) {
				entry.until = std::min(entry.until, a_now);
			}
			move.reset();
			wheel = 0;
			text.clear();
		}

		// The buttons of the device being polled to tell the game now, at most a_room: releases first, then the presses and the
		// ones still held. A press is told at least once, however short its hold and however long the frame.
		[[nodiscard]] std::vector<Edge> Buttons(Device a_device, Clock::time_point a_now, std::size_t a_room)
		{
			std::vector<Edge> out;
			for (auto it = held.begin(); it != held.end() && out.size() < a_room;) {
				if (it->key.device == a_device && it->told && it->until <= a_now) {
					out.push_back({ it->key, true, false });
					it = held.erase(it);
				} else {
					++it;
				}
			}
			for (auto& entry : held) {
				if (out.size() >= a_room) {
					break;
				}
				if (entry.key.device != a_device) {
					continue;
				}
				if (!entry.told) {
					entry.told = true;
					out.push_back({ entry.key, false, true });
				} else if (entry.until > a_now) {
					out.push_back({ entry.key, true, true });
				}
			}
			return out;
		}

		// One notch of the wheel: its button, which is pressed and let go in one poll (two events), as the game's own is.
		[[nodiscard]] std::optional<Key> Notch(std::size_t a_room)
		{
			if (wheel == 0 || a_room < 2) {
				return std::nullopt;
			}
			const Key key{ Device::kMouse, wheel > 0 ? WHEEL_UP : WHEEL_DOWN };
			wheel += wheel > 0 ? -1 : 1;
			return key;
		}

		// The counts to move the mouse by now; only asked when the queue has room for a move. Nothing when it is at rest.
		[[nodiscard]] std::optional<std::pair<int, int>> Moved(Clock::time_point a_now)
		{
			if (!move) {
				return std::nullopt;
			}
			const auto passed = std::chrono::duration<double>(a_now - move->from).count();
			const auto whole = std::chrono::duration<double>(move->over).count();
			const auto part = whole > 0.0 ? std::clamp(passed / whole, 0.0, 1.0) : 1.0;
			const int  x = static_cast<int>(std::lround(move->x * part));
			const int  y = static_cast<int>(std::lround(move->y * part));
			const auto step = std::pair{ x - move->sentX, y - move->sentY };
			move->sentX = x;
			move->sentY = y;
			if (part >= 1.0) {
				move.reset();
			}
			return step == std::pair{ 0, 0 } ? std::nullopt : std::optional{ step };
		}

		// The next typed character, one a poll.
		[[nodiscard]] std::optional<char> Typed(std::size_t a_room)
		{
			if (text.empty() || a_room == 0) {
				return std::nullopt;
			}
			const char next = text.front();
			text.erase(0, 1);
			return next;
		}

		[[nodiscard]] bool Idle() const { return held.empty() && !move && wheel == 0 && text.empty(); }

		// For the status: the keys held, and whether more is under way. Never the text itself.
		[[nodiscard]] std::string Describe() const
		{
			std::string names;
			for (const auto& entry : held) {
				names += (names.empty() ? "" : "+") + Name(entry.key);
			}
			return std::format("held={} moving={} wheel={} typing={}", names.empty() ? "none" : names, move ? 1 : 0, wheel, text.size());
		}

	private:
		struct Held
		{
			Key               key;
			Clock::time_point until;
			bool              told = false;  // the game was told it is down
		};
		struct Moving
		{
			int                       x = 0;
			int                       y = 0;
			int                       sentX = 0;
			int                       sentY = 0;
			Clock::time_point         from;
			std::chrono::milliseconds over{ 0 };
		};

		std::vector<Held>     held;
		std::optional<Moving> move;
		int                   wheel = 0;
		std::string           text;
	};
}
