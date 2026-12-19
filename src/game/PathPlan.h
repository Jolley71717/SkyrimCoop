#pragma once

#include "game/PadPlan.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// The dev channel's `pathto`: our own player goes to a reference or a point on the navmesh, the way the engine moves an
// NPC, for the rig's walk-ups (the virtual pad's `walkto` steers straight at its target and stops behind a wall, a rock,
// a counter or a house). Test tooling only (bDevChannel), never a player's feature.
//
// Its movement is the engine's own: the player is made AI-driven, as Game.SetPlayerAIDriven does, and given a Travel
// package made at run time, as the engine makes one for its player (PathTo.cpp names the functions, read from
// SkyrimSE.exe 1.7.104). The package's procedure paths the player on the navmesh; nothing is placed or pushed. Carried
// from F4Multiplayer's friend bot (src/game/FriendBot.cpp, FriendBotPlan.h), cut down to one walk to one target.
//
// What it decides from what the game says each frame is here, free of the game, so it is unit tested: the command's
// words, the package's speed, when the walk has arrived, is stuck or out of time, when the player is let go for a while
// (a menu, a loading screen, a save) and driven again, when it ends for good (a load, a session left, the person playing
// pressing one of the game's keys, our player dead, the target gone), and which of the game's keys are the person's.
//
// It always hands the player back: every end lets go (AI-driven off, the package dropped), and a let-go for a while does too.
//
// Read from the engine (SkyrimSE.exe 1.7.104), unlike Fallout 4 no save asks whether the player is AI-driven: the save
// (+6227F0, id 35727) refuses on other states, and the one thing that asks (PlayerCharacter::IsAIControlled, +7517D0, id
// 40550) is asked only by package evaluation (+67F7B0, id 37401; +687CD0, id 37493: the player's packages run only while it is
// AI-controlled) and the camera (+8F47A0, +8F57C0). But a save written while the player is AI-driven keeps the flag
// (PlayerCharacter+0xBEA bit 3) and the package, and a load of it would leave the player driven by no one: so every save
// lets go first, and the walk drives again after it.
namespace PathPlan
{
	using Clock = std::chrono::steady_clock;

	inline constexpr std::string_view USAGE =
		"usage: pathto <refHex> [speed 0-1] [radius] [timeoutS] | pathto <x> <y> <z> [speed 0-1] [radius] [timeoutS] | pathto stop | pathto";

	struct Command
	{
		enum class Kind : std::uint8_t
		{
			kStatus,
			kStop,
			kRef,
			kPoint,
		};
		Kind                      kind = Kind::kStatus;
		std::uint32_t             ref = 0;
		float                     x = 0.0f, y = 0.0f, z = 0.0f;
		float                     speed = 1.0f;     // 0 walks, 1 runs (Speed says how the package takes it)
		float                     radius = 100.0f;  // units on the ground from the target that are there
		std::chrono::milliseconds timeout = std::chrono::seconds(120);
	};

	// pathto <refHex> ... | pathto <x> <y> <z> ... | pathto stop | pathto. A reference is a form id as walkto reads one
	// (PadPlan::FormId: 0x-prefixed, eight hex digits, or with a hex letter in it); anything else is x y z.
	inline std::variant<Command, std::string> Parse(std::string_view a_args)
	{
		const auto words = PadPlan::Words(a_args);
		const auto error = [](std::string_view a_what) { return std::format("error: {}; {}", a_what, USAGE); };
		Command    command;
		if (words.empty()) {
			return command;
		}
		if (words[0] == "stop") {
			if (words.size() != 1) {
				return error("too many words");
			}
			command.kind = Command::Kind::kStop;
			return command;
		}
		std::size_t next = 0;
		if (const auto id = PadPlan::FormId(words[0])) {
			if (*id == 0) {
				return error("a reference is not 0");
			}
			command.kind = Command::Kind::kRef;
			command.ref = *id;
			next = 1;
		} else {
			const auto x = PadPlan::Number(words[0]);
			const auto y = words.size() > 1 ? PadPlan::Number(words[1]) : std::nullopt;
			const auto z = words.size() > 2 ? PadPlan::Number(words[2]) : std::nullopt;
			if (!x || !y || !z) {
				return error("a target is a reference or x y z");
			}
			command.kind = Command::Kind::kPoint;
			command.x = *x;
			command.y = *y;
			command.z = *z;
			next = 3;
		}
		if (words.size() > next + 3) {
			return error("too many words");
		}
		if (words.size() > next) {
			const auto speed = PadPlan::Number(words[next]);
			if (!speed || *speed < 0.0f || *speed > 1.0f) {
				return error("speed is 0 to 1");
			}
			command.speed = *speed;
		}
		if (words.size() > next + 1) {
			const auto radius = PadPlan::Number(words[next + 1]);
			if (!radius || !(*radius > 0.0f) || *radius > 4096.0f) {
				return error("radius is above 0, up to 4096");
			}
			command.radius = *radius;
		}
		if (words.size() > next + 2) {
			const auto seconds = PadPlan::Number(words[next + 2]);
			if (!seconds || !(*seconds > 0.0f) || *seconds > 600.0f) {
				return error("timeout is seconds, up to 600");
			}
			command.timeout = std::chrono::milliseconds(static_cast<long long>(*seconds * 1000.0f));
		}
		return command;
	}

	// The package's preferred speed (TESPackage PACKAGE_DATA::maxSpeed, RE::PACKAGE_DATA::PreferredSpeed: 0 walk, 1 jog,
	// 2 run), as the engine's own Travel package for an actor sets it (+681AF0, id 37418: run, with the kPreferredSpeed flag).
	inline std::uint8_t Speed(float a_speed)
	{
		if (!(a_speed > 0.4f)) {
			return 0;
		}
		return a_speed > 0.75f ? 2 : 1;
	}

	// Arrived: within the radius on the ground, and on the same level (a target on a floor above or below is not reached
	// from under or over it; an item on a table or a shelf is).
	inline constexpr float SAME_LEVEL = 200.0f;

	inline bool Arrived(float a_flat, float a_dz, float a_radius)
	{
		return a_flat >= 0.0f && a_flat <= a_radius && std::abs(a_dz) <= SAME_LEVEL;
	}

	struct Point
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};

	inline float Distance(const Point& a_a, const Point& a_b)
	{
		return std::hypot(a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z);
	}

	// What the game says this frame.
	struct Facts
	{
		bool          inGame = false;      // a game is loaded and our player is in a cell
		bool          dead = false;        // our player is dead
		bool          loading = false;     // a loading screen is up
		std::string   menu;                // a menu that stops the game or takes the player's hands, by name ("" for none)
		bool          sessionLeft = false; // the session this walk began in is over
		std::string   key;                 // the person playing pressed one of the game's keys: its name ("" for none)
		bool          targetHere = false;  // the target is still there
		float         flat = -1.0f;        // units on the ground to the target
		float         dz = 0.0f;           // the target's height less ours
		Point         at;                  // where our player is
		bool          driven = true;       // the player is AI-driven on our package now (false: the engine dropped it)
	};

	enum class Action : std::uint8_t
	{
		kNone,
		kDrive,    // AI-driven on (if not already), and a new Travel package to the target
		kRelease,  // let go for a while (AI-driven off, the package dropped); kDrive follows when it may go on
		kEnd,      // let go for good: the walk is over (Path::Now says how)
	};

	struct Decision
	{
		Action      action = Action::kNone;
		std::string log;  // a line for the plugin log, or "" for none
	};

	// How a walk goes. The stuck check differs from walkto's (no ground gained in 4 s): a path round a house goes away
	// from the target for a while. A walk is stuck when the player has moved less than STUCK_MOVE in STUCK_AFTER, or has
	// come no nearer than it has been (by STUCK_GAIN) for NO_GAIN_AFTER. The first check waits START_GRACE: the engine
	// builds the path before the player sets off.
	class Path
	{
	public:
		enum class State : std::uint8_t
		{
			kPathing,
			kHeld,  // let go for a while (Held says why): driven again once that is over
			kArrived,
			kStuck,
			kTimedOut,
			kStopped,
		};

		static constexpr auto  START_GRACE = std::chrono::seconds(8);
		static constexpr auto  STUCK_AFTER = std::chrono::seconds(5);
		static constexpr float STUCK_MOVE = 40.0f;
		static constexpr auto  NO_GAIN_AFTER = std::chrono::seconds(20);
		static constexpr float STUCK_GAIN = 30.0f;
		// The engine drops a package now and then (it ended at its own radius, a combat or a scene took the player): made
		// again after RENEW_GAP, at most MAX_PACKAGES in one walk.
		static constexpr auto  RENEW_GAP = std::chrono::seconds(2);
		static constexpr int   MAX_PACKAGES = 30;
		// A save lets go of the player first (no save holds it AI-driven): driven again this long after.
		static constexpr auto  SAVE_HOLD = std::chrono::seconds(1);

		Path(Clock::time_point a_start, const Command& a_command) :
			command(a_command), start(a_start), deadline(a_start + a_command.timeout), checkAt(a_start + START_GRACE), gainAt(a_start) {}

		// One frame.
		Decision Step(Clock::time_point a_now, const Facts& a_facts)
		{
			if (Over()) {
				return {};
			}
			if (!a_facts.inGame) {
				return End(State::kStopped, "not in game");
			}
			if (a_facts.dead) {
				return End(State::kStopped, "our player is dead");
			}
			if (a_facts.sessionLeft) {
				return End(State::kStopped, "the session was left");
			}
			if (!a_facts.key.empty()) {
				return End(State::kStopped, std::format("the player took over: {}", a_facts.key));
			}
			if (!a_facts.targetHere) {
				return End(State::kStopped, "the target is gone");
			}
			at = a_facts.at;
			flat = a_facts.flat;
			if (!best || a_facts.flat < *best) {
				best = a_facts.flat;
			}
			if (Arrived(a_facts.flat, a_facts.dz, command.radius)) {
				return End(State::kArrived, {});
			}
			if (a_now >= deadline) {
				return End(State::kTimedOut, {});
			}

			// Let go for a while: a loading screen, a menu, a save just made.
			std::string hold;
			if (a_facts.loading) {
				hold = "a loading screen";
			} else if (!a_facts.menu.empty()) {
				hold = std::format("a menu is open ({})", a_facts.menu);
			} else if (holdUntil && a_now < *holdUntil) {
				hold = holdWhy;
			}
			if (!hold.empty()) {
				if (state == State::kHeld && heldWhy == hold) {
					return {};
				}
				state = State::kHeld;
				heldWhy = hold;
				return { Action::kRelease, std::format("let go: {}", hold) };
			}
			holdUntil.reset();
			if (state == State::kHeld) {
				state = State::kPathing;
				heldWhy.clear();
				Restart(a_now);
				return Drive(a_now, "driven again");
			}
			if (packages == 0) {
				Restart(a_now);
				checkAt = a_now + START_GRACE;
				return Drive(a_now, {});
			}

			// Progress: moved and nearer.
			if (*best < gainBest - STUCK_GAIN) {
				gainBest = *best;
				gainAt = a_now;
			}
			if (a_now >= checkAt) {
				const float moved = Distance(a_facts.at, checkFrom);
				if (moved < STUCK_MOVE) {
					return End(State::kStuck, std::format("moved {:.0f} in {} s", moved, STUCK_AFTER.count()));
				}
				checkFrom = a_facts.at;
				checkAt = a_now + STUCK_AFTER;
			}
			if (a_now - gainAt >= NO_GAIN_AFTER) {
				return End(State::kStuck, std::format("no nearer in {} s", NO_GAIN_AFTER.count()));
			}

			// The engine dropped our package: another.
			if (!a_facts.driven && a_now - issuedAt >= RENEW_GAP) {
				if (packages >= MAX_PACKAGES) {
					return End(State::kStuck, std::format("the engine dropped {} packages", packages));
				}
				return Drive(a_now, packages < 5 ? std::format("the package was dropped: another (the {})", Ordinal(packages + 1)) : std::string{});
			}
			return {};
		}

		// The walk told to stop (pathto stop, a new pathto, a load): over, the glue lets go.
		Decision Stop(std::string a_why) { return Over() ? Decision{} : End(State::kStopped, std::move(a_why)); }

		// A save is about to be written: the glue has let go; driven again SAVE_HOLD after.
		void HoldForSave(Clock::time_point a_now)
		{
			if (Over()) {
				return;
			}
			holdUntil = a_now + SAVE_HOLD;
			holdWhy = "a save";
			state = State::kHeld;
			heldWhy = holdWhy;
		}

		[[nodiscard]] bool Over() const { return state != State::kPathing && state != State::kHeld; }
		[[nodiscard]] State Now() const { return state; }
		[[nodiscard]] const Command& What() const { return command; }
		[[nodiscard]] const std::string& Why() const { return why; }
		[[nodiscard]] const std::string& Held() const { return heldWhy; }
		[[nodiscard]] float Closest() const { return best.value_or(-1.0f); }
		[[nodiscard]] float Flat() const { return flat; }
		[[nodiscard]] const Point& At() const { return at; }
		[[nodiscard]] int Packages() const { return packages; }
		[[nodiscard]] Clock::time_point Started() const { return start; }

	private:
		static std::string Ordinal(int a_n)
		{
			return std::format("{}{}", a_n, a_n == 1 ? "st" : a_n == 2 ? "nd" : a_n == 3 ? "rd" : "th");
		}

		void Restart(Clock::time_point a_now)
		{
			checkFrom = at;
			checkAt = a_now + STUCK_AFTER;
			gainAt = a_now;
			gainBest = best.value_or(flat);
		}

		Decision Drive(Clock::time_point a_now, std::string a_log)
		{
			++packages;
			issuedAt = a_now;
			return { Action::kDrive, std::move(a_log) };
		}

		Decision End(State a_state, std::string a_why)
		{
			state = a_state;
			why = std::move(a_why);
			return { Action::kEnd, {} };
		}

		Command                          command;
		Clock::time_point                start, deadline, checkAt, gainAt, issuedAt{};
		State                            state = State::kPathing;
		std::string                      why;      // the end's reason, if it has one
		std::string                      heldWhy;  // kHeld: why
		std::optional<Clock::time_point> holdUntil;
		std::string                      holdWhy;
		std::optional<float>             best;
		float                            gainBest = 0.0f;
		float                            flat = -1.0f;
		Point                            at, checkFrom;
		int                              packages = 0;
	};

	inline std::string_view Name(Path::State a_state)
	{
		switch (a_state) {
		case Path::State::kPathing:
			return "pathing";
		case Path::State::kHeld:
			return "held";
		case Path::State::kArrived:
			return "arrived";
		case Path::State::kStuck:
			return "stuck";
		case Path::State::kTimedOut:
			return "timed out";
		case Path::State::kStopped:
			return "stopped";
		}
		return "?";
	}

	// The walk in a line, as walkto says its own (VirtualPad.cpp DescribeWalk), so the rig reads both alike: its state
	// (and why), the target, how far on the ground, the closest it came, where our player is, how long, and how many
	// packages it took. a_target is how the glue names it (a form id, or a point).
	inline std::string Describe(const Path& a_path, std::string_view a_target, Clock::time_point a_now)
	{
		const auto  seconds = std::chrono::duration<float>(a_now - a_path.Started()).count();
		const auto& at = a_path.At();
		std::string state{ Name(a_path.Now()) };
		if (a_path.Now() == Path::State::kHeld && !a_path.Held().empty()) {
			state += std::format(" ({})", a_path.Held());
		} else if (!a_path.Why().empty()) {
			state += std::format(" ({})", a_path.Why());
		}
		return std::format("{} to {} dist={:.0f} closest={:.0f} at=({:.0f},{:.0f},{:.0f}) after {:.1f} s packages={}", state, a_target, a_path.Flat(),
			a_path.Closest(), at.x, at.y, at.z, seconds, a_path.Packages());
	}

	// ---- the person playing takes over: the game's own keys ----

	// The control map's user-event groups (RE::UserEvents::USER_EVENT_FLAG) that mark a menu's or the console's key.
	inline constexpr std::uint32_t GROUP_MENU = 1u << 3;
	inline constexpr std::uint32_t GROUP_CONSOLE = 1u << 4;

	// Whether a key of the game's gameplay controls (its control map's event name, a_groups its groups) hands the player
	// back to the person playing: every key the game binds in play, except those whose job is a save, a load, a menu, the
	// console, a screenshot or the free camera (by name and by group, so a menu key the game or a mod adds is kept out too).
	inline bool TakesOver(std::string_view a_userEvent, std::uint32_t a_groups = 0)
	{
		constexpr std::string_view KEPT[] = { "Quicksave", "Quickload", "Tween Menu", "Journal", "Pause", "Console", "Screenshot", "Multi-Screenshot",
			"CameraPath", "Wait", "Favorites", "Quick Inventory", "Quick Magic", "Quick Stats", "Quick Map" };
		return !a_userEvent.empty() && (a_groups & (GROUP_MENU | GROUP_CONSOLE)) == 0 && std::ranges::find(KEPT, a_userEvent) == std::end(KEPT);
	}

	enum class KeyDevice : std::uint8_t
	{
		kKeyboard,
		kMouse,
	};

	// A key's code in the game's control map as the Windows key to watch (GetAsyncKeyState), 0 for none. The keyboard's are
	// DirectInput scan codes (the control map's 0x11 is W): the glue asks Windows for their virtual key with ScanForWindows.
	// The mouse's are its buttons, 0 left to 4 the second side button; 8 and up (the wheel, movement) are no key.
	struct Key
	{
		KeyDevice     device = KeyDevice::kKeyboard;
		std::uint32_t code = 0;  // a scan code (keyboard) or a virtual key (mouse)
	};

	inline std::optional<Key> WatchKey(KeyDevice a_device, std::int32_t a_code)
	{
		if (a_device == KeyDevice::kKeyboard) {
			return a_code > 0 && a_code < 0xFF ? std::optional<Key>{ { a_device, static_cast<std::uint32_t>(a_code) } } : std::nullopt;
		}
		constexpr std::uint32_t MOUSE[] = { 0x01, 0x02, 0x04, 0x05, 0x06 };  // VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2
		return a_code >= 0 && a_code < static_cast<std::int32_t>(std::size(MOUSE)) ? std::optional<Key>{ { a_device, MOUSE[a_code] } } : std::nullopt;
	}

	// A DirectInput scan code as Windows' MapVirtualKey takes it (MAPVK_VSC_TO_VK_EX): from 0x80 on they are the extended
	// keys (the arrows, right Ctrl), which Windows asks for with the 0xE0 prefix (Menu.cpp's NameOfKey reads them so too).
	inline std::uint32_t ScanForWindows(std::uint32_t a_scan)
	{
		return (a_scan & 0x7F) | ((a_scan & 0x80) != 0 ? 0xE000u : 0u);
	}

	struct Binding
	{
		std::string   userEvent;
		KeyDevice     device = KeyDevice::kKeyboard;
		std::int32_t  code = 0;
		std::uint32_t groups = 0;
	};

	struct WatchedKey
	{
		Key         key;
		std::string userEvent;
	};

	// The keys that take over (TakesOver), one entry a key: a key that a kept event has as well is never watched.
	inline std::vector<WatchedKey> KeysToWatch(const std::vector<Binding>& a_bindings)
	{
		const auto same = [](const Key& a_a, const Key& a_b) { return a_a.device == a_b.device && a_a.code == a_b.code; };
		std::vector<Key> kept;
		for (const auto& b : a_bindings) {
			if (const auto key = WatchKey(b.device, b.code); key && !TakesOver(b.userEvent, b.groups)) {
				kept.push_back(*key);
			}
		}
		std::vector<WatchedKey> watched;
		for (const auto& b : a_bindings) {
			const auto key = WatchKey(b.device, b.code);
			if (!key || !TakesOver(b.userEvent, b.groups)) {
				continue;
			}
			if (std::ranges::any_of(kept, [&](const Key& k) { return same(k, *key); }) ||
				std::ranges::any_of(watched, [&](const WatchedKey& w) { return same(w.key, *key); })) {
				continue;
			}
			watched.push_back({ *key, b.userEvent });
		}
		return watched;
	}

	// Which watched key went down: a key counts once it has been seen up while watched, so one held as the walk began (the
	// Enter that sent a console command) never takes over until it is pressed again. Codes are the caller's (virtual keys).
	class KeyEdges
	{
	public:
		struct State
		{
			std::uint32_t code = 0;
			bool          down = false;
		};

		std::optional<std::uint32_t> Poll(const std::vector<State>& a_keys)
		{
			std::optional<std::uint32_t> pressed;
			for (const auto& key : a_keys) {
				const auto it = std::ranges::find(seenUp, key.code);
				if (!key.down) {
					if (it == seenUp.end()) {
						seenUp.push_back(key.code);
					}
				} else if (it != seenUp.end() && !pressed) {
					seenUp.erase(it);
					pressed = key.code;
				}
			}
			return pressed;
		}

		// Not watched now (a menu, the game not in front): every key must be seen up again before it counts.
		void Reset() { seenUp.clear(); }

	private:
		std::vector<std::uint32_t> seenUp;
	};
}
