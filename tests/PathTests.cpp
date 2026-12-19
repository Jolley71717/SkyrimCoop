// The dev channel's pathto (src/game/PathPlan.h): the command's words, the package's speed, how a walk on the navmesh
// goes (arrived, stuck, out of time, let go for a while and driven again, ended for good), its line, and which of the
// game's keys hand the player back to the person playing.

#include "Test.h"

#include "game/PathPlan.h"

using namespace std::chrono_literals;
using PathPlan::Action;
using PathPlan::Clock;
using PathPlan::Path;

namespace
{
	const auto START = Clock::time_point{} + 1h;

	PathPlan::Command ParseOk(std::string_view a_line)
	{
		auto parsed = PathPlan::Parse(a_line);
		if (const auto error = std::get_if<std::string>(&parsed)) {
			Test::Fail(__FILE__, __LINE__, std::format("'{}' did not parse: {}", a_line, *error));
			throw Test::Abort{};
		}
		return std::get<PathPlan::Command>(parsed);
	}

	bool Refused(std::string_view a_line)
	{
		const auto parsed = PathPlan::Parse(a_line);
		return std::holds_alternative<std::string>(parsed) && std::get<std::string>(parsed).starts_with("error: ");
	}

	// A frame where all is well: in game, the target there, a_flat away, our player at (a_x, 0, 0).
	PathPlan::Facts Fine(float a_flat, float a_x = 0.0f)
	{
		PathPlan::Facts facts;
		facts.inGame = true;
		facts.targetHere = true;
		facts.flat = a_flat;
		facts.at = { a_x, 0.0f, 0.0f };
		return facts;
	}

	Path Started(const PathPlan::Command& a_command = {})
	{
		Path path{ START, a_command };
		const auto first = path.Step(START, Fine(2000.0f));
		CHECK(first.action == Action::kDrive);
		return path;
	}
}

TEST("pathto command: a reference, a point, stop and the status read, with speed, radius and timeout")
{
	CHECK(ParseOk("").kind == PathPlan::Command::Kind::kStatus);
	CHECK(ParseOk("   ").kind == PathPlan::Command::Kind::kStatus);
	CHECK(ParseOk("stop").kind == PathPlan::Command::Kind::kStop);

	const auto ref = ParseOk("0001A2B3");
	CHECK(ref.kind == PathPlan::Command::Kind::kRef);
	CHECK(ref.ref == 0x0001A2B3u);
	CHECK(ref.speed == 1.0f);
	CHECK(ref.radius == 100.0f);
	CHECK(ref.timeout == 120s);
	CHECK(ParseOk("0x14").ref == 0x14u);
	CHECK(ParseOk("FF000801").ref == 0xFF000801u);

	const auto all = ParseOk("0001A2B3 0.3 70 20");
	CHECK(all.speed == 0.3f);
	CHECK(all.radius == 70.0f);
	CHECK(all.timeout == 20s);

	const auto point = ParseOk("100 -250.5 32 0.5 60 15");
	CHECK(point.kind == PathPlan::Command::Kind::kPoint);
	CHECK(point.x == 100.0f);
	CHECK(point.y == -250.5f);
	CHECK(point.z == 32.0f);
	CHECK(point.speed == 0.5f);
	CHECK(point.radius == 60.0f);
	CHECK(point.timeout == 15s);
}

TEST("pathto command: a point needs three numbers; bad speeds, radii, timeouts and extra words are refused")
{
	CHECK(Refused("100 200"));
	CHECK(Refused("100"));
	CHECK(Refused("north"));
	CHECK(Refused("0x0"));
	CHECK(Refused("stop now"));
	CHECK(Refused("0001A2B3 1.5"));
	CHECK(Refused("0001A2B3 -0.1"));
	CHECK(Refused("0001A2B3 1 0"));
	CHECK(Refused("0001A2B3 1 5000"));
	CHECK(Refused("0001A2B3 1 80 0"));
	CHECK(Refused("0001A2B3 1 80 601"));
	CHECK(Refused("0001A2B3 1 80 20 9"));
	CHECK(Refused("1 2 3 1 80 20 9"));
	CHECK(std::get<std::string>(PathPlan::Parse("north")).find("usage: pathto") != std::string::npos);
}

TEST("pathto speed: up to 0.4 walks, up to 0.75 jogs, above that runs (the package's preferred speed)")
{
	CHECK(PathPlan::Speed(0.0f) == 0);
	CHECK(PathPlan::Speed(0.3f) == 0);
	CHECK(PathPlan::Speed(0.4f) == 0);
	CHECK(PathPlan::Speed(0.5f) == 1);
	CHECK(PathPlan::Speed(0.75f) == 1);
	CHECK(PathPlan::Speed(0.8f) == 2);
	CHECK(PathPlan::Speed(1.0f) == 2);
}

TEST("pathto walk: the first frame drives; within the radius on the same level it has arrived and lets go")
{
	PathPlan::Command command;
	command.radius = 80.0f;
	auto path = Started(command);
	CHECK(path.Packages() == 1);
	CHECK(path.Step(START + 1s, Fine(500.0f, 100.0f)).action == Action::kNone);

	// Within the radius, but a floor up: not there.
	auto above = Fine(50.0f, 400.0f);
	above.dz = 300.0f;
	CHECK(path.Step(START + 2s, above).action == Action::kNone);

	const auto end = path.Step(START + 3s, Fine(70.0f, 500.0f));
	CHECK(end.action == Action::kEnd);
	CHECK(path.Now() == Path::State::kArrived);
	CHECK(path.Over());
	CHECK(path.Closest() == 50.0f);
	CHECK(path.Step(START + 4s, Fine(70.0f)).action == Action::kNone);
}

TEST("pathto walk: out of time is timed out; a stop is stopped, said once")
{
	PathPlan::Command command;
	command.timeout = 10s;
	auto path = Started(command);
	for (int s = 1; s < 10; ++s) {
		CHECK(path.Step(START + std::chrono::seconds(s), Fine(2000.0f - s * 100.0f, s * 100.0f)).action == Action::kNone);
	}
	CHECK(path.Step(START + 10s, Fine(900.0f, 1000.0f)).action == Action::kEnd);
	CHECK(path.Now() == Path::State::kTimedOut);

	auto other = Started();
	CHECK(other.Stop("stop").action == Action::kEnd);
	CHECK(other.Now() == Path::State::kStopped);
	CHECK(other.Why() == "stop");
	CHECK(other.Stop("again").action == Action::kNone);
	CHECK(other.Why() == "stop");
}

TEST("pathto walk: stuck when it moves too little after the start's grace, not while it builds its path")
{
	auto path = Started();
	// Standing still while the engine builds the path: no stuck before the grace is over.
	for (int s = 1; s < 8; ++s) {
		CHECK(path.Step(START + std::chrono::seconds(s), Fine(2000.0f)).action == Action::kNone);
	}
	CHECK(path.Step(START + 8s, Fine(2000.0f)).action == Action::kEnd);
	CHECK(path.Now() == Path::State::kStuck);
	CHECK(path.Why().starts_with("moved 0"));
}

TEST("pathto walk: a path round a house goes away from the target and is not stuck; no nearer for 20 s is")
{
	auto path = Started();
	// Away from the target for 15 s, moving all the while.
	int s = 1;
	for (; s <= 15; ++s) {
		CHECK(path.Step(START + std::chrono::seconds(s), Fine(2000.0f + s * 20.0f, s * 100.0f)).action == Action::kNone);
	}
	// Then nearer: not stuck.
	for (; s <= 30; ++s) {
		CHECK(path.Step(START + std::chrono::seconds(s), Fine(2300.0f - (s - 15) * 100.0f, s * 100.0f)).action == Action::kNone);
	}
	CHECK(!path.Over());

	// Running about, never nearer than 800: stuck 20 s on.
	for (; s < 50; ++s) {
		CHECK(path.Step(START + std::chrono::seconds(s), Fine(900.0f, (s % 2) * 300.0f)).action == Action::kNone);
	}
	CHECK(path.Step(START + 50s, Fine(900.0f, 0.0f)).action == Action::kEnd);
	CHECK(path.Now() == Path::State::kStuck);
	CHECK(path.Why().starts_with("no nearer"));
}

TEST("pathto walk: a dropped package is made again after 2 s, not past 30 of them")
{
	auto path = Started();
	auto dropped = Fine(1500.0f, 10.0f);
	dropped.driven = false;
	CHECK(path.Step(START + 1s, dropped).action == Action::kNone);
	const auto again = path.Step(START + 2s, dropped);
	CHECK(again.action == Action::kDrive);
	CHECK(again.log.find("another") != std::string::npos);
	CHECK(path.Packages() == 2);
	CHECK(path.Step(START + 3s, dropped).action == Action::kNone);

	// Moving and coming nearer, but every package dropped: at the 30th, stuck.
	Path many{ START, {} };
	CHECK(many.Step(START, Fine(5000.0f)).action == Action::kDrive);
	int drives = 1;
	auto t = START;
	for (int k = 1; k <= 200 && !many.Over(); ++k) {
		t += 1s;
		auto f = Fine(5000.0f - k * 20.0f, k * 60.0f);
		f.driven = false;
		if (many.Step(t, f).action == Action::kDrive) {
			++drives;
		}
	}
	CHECK(many.Now() == Path::State::kStuck);
	CHECK(drives == Path::MAX_PACKAGES);
	CHECK(many.Why().find("dropped 30") != std::string::npos);
}

TEST("pathto walk: a menu or a loading screen lets go once, and the walk is driven again after, its stuck clock new")
{
	auto path = Started();
	auto menu = Fine(1500.0f, 50.0f);
	menu.menu = "InventoryMenu";
	const auto let = path.Step(START + 1s, menu);
	CHECK(let.action == Action::kRelease);
	CHECK(let.log.find("InventoryMenu") != std::string::npos);
	CHECK(path.Now() == Path::State::kHeld);
	// Long in the menu: no second let-go, no stuck, no time out before the deadline.
	for (int s = 2; s < 60; ++s) {
		CHECK(path.Step(START + std::chrono::seconds(s), menu).action == Action::kNone);
	}
	const auto back = path.Step(START + 60s, Fine(1500.0f, 50.0f));
	CHECK(back.action == Action::kDrive);
	CHECK(path.Now() == Path::State::kPathing);
	CHECK(path.Packages() == 2);
	// Its stuck clock starts again: standing a moment is fine.
	CHECK(path.Step(START + 63s, Fine(1500.0f, 50.0f)).action == Action::kNone);

	auto loading = Fine(1400.0f, 50.0f);
	loading.loading = true;
	CHECK(path.Step(START + 64s, loading).action == Action::kRelease);
	CHECK(PathPlan::Describe(path, "0001A2B3", START + 64s).starts_with("held (a loading screen) to 0001A2B3"));
}

TEST("pathto walk: a save lets go for a second, then the walk goes on")
{
	auto path = Started();
	CHECK(path.Step(START + 1s, Fine(1900.0f, 100.0f)).action == Action::kNone);
	path.HoldForSave(START + 2s);
	CHECK(path.Now() == Path::State::kHeld);
	CHECK(path.Step(START + 2s + 500ms, Fine(1900.0f, 100.0f)).action == Action::kNone);
	CHECK(path.Step(START + 3s + 100ms, Fine(1900.0f, 100.0f)).action == Action::kDrive);
	CHECK(path.Now() == Path::State::kPathing);
}

TEST("pathto walk: not in game, our player dead, the session left, a key or the target gone end it, said why")
{
	struct Case
	{
		std::function<void(PathPlan::Facts&)> set;
		std::string_view                       why;
	};
	const Case cases[] = {
		{ [](auto& f) { f.inGame = false; }, "not in game" },
		{ [](auto& f) { f.dead = true; }, "our player is dead" },
		{ [](auto& f) { f.sessionLeft = true; }, "the session was left" },
		{ [](auto& f) { f.key = "Forward (key 0x11)"; }, "the player took over: Forward (key 0x11)" },
		{ [](auto& f) { f.targetHere = false; }, "the target is gone" },
	};
	for (const auto& c : cases) {
		auto path = Started();
		auto facts = Fine(1000.0f, 50.0f);
		c.set(facts);
		CHECK(path.Step(START + 1s, facts).action == Action::kEnd);
		CHECK(path.Now() == Path::State::kStopped);
		CHECK(path.Why() == c.why);
	}
	// A key ends it in a menu's hold too: the person is back.
	auto path = Started();
	auto menu = Fine(1000.0f);
	menu.menu = "MapMenu";
	CHECK(path.Step(START + 1s, menu).action == Action::kRelease);
	menu.key = "Jump (key 0x39)";
	CHECK(path.Step(START + 2s, menu).action == Action::kEnd);
}

TEST("pathto line: as walkto's (state, target, distance, closest, where, how long), and the packages it took")
{
	PathPlan::Command command;
	command.radius = 80.0f;
	auto path = Started(command);
	path.Step(START + 1s, Fine(900.0f, 120.0f));
	CHECK(PathPlan::Describe(path, "0001A2B3", START + 1s) == "pathing to 0001A2B3 dist=900 closest=900 at=(120,0,0) after 1.0 s packages=1");
	path.Step(START + 2s, Fine(40.0f, 980.0f));
	CHECK(PathPlan::Describe(path, "(10,20,30)", START + 2s) == "arrived to (10,20,30) dist=40 closest=40 at=(980,0,0) after 2.0 s packages=1");

	auto stopped = Started();
	stopped.Stop("stop");
	CHECK(PathPlan::Describe(stopped, "0001A2B3", START).starts_with("stopped (stop) to 0001A2B3"));
}

TEST("pathto keys: the game's play keys take over; saves, loads, menus, the console and screenshots never do")
{
	CHECK(PathPlan::TakesOver("Forward"));
	CHECK(PathPlan::TakesOver("Jump"));
	CHECK(PathPlan::TakesOver("Activate"));
	CHECK(PathPlan::TakesOver("Left Attack/Block"));
	CHECK(!PathPlan::TakesOver(""));
	CHECK(!PathPlan::TakesOver("Quicksave"));
	CHECK(!PathPlan::TakesOver("Quickload"));
	CHECK(!PathPlan::TakesOver("Tween Menu"));
	CHECK(!PathPlan::TakesOver("Console"));
	CHECK(!PathPlan::TakesOver("Screenshot"));
	CHECK(!PathPlan::TakesOver("Pause"));
	CHECK(!PathPlan::TakesOver("Some Mod Menu", PathPlan::GROUP_MENU));
	CHECK(!PathPlan::TakesOver("Some Console Thing", PathPlan::GROUP_CONSOLE));
}

TEST("pathto keys: keyboard scan codes and mouse buttons as Windows keys; a key a kept event shares is not watched")
{
	using PathPlan::KeyDevice;
	CHECK(PathPlan::WatchKey(KeyDevice::kKeyboard, 0x11)->code == 0x11u);
	CHECK(!PathPlan::WatchKey(KeyDevice::kKeyboard, 0));
	CHECK(!PathPlan::WatchKey(KeyDevice::kKeyboard, -1));
	CHECK(!PathPlan::WatchKey(KeyDevice::kKeyboard, 0xFF));
	CHECK(PathPlan::WatchKey(KeyDevice::kMouse, 0)->code == 0x01u);
	CHECK(PathPlan::WatchKey(KeyDevice::kMouse, 1)->code == 0x02u);
	CHECK(PathPlan::WatchKey(KeyDevice::kMouse, 4)->code == 0x06u);
	CHECK(!PathPlan::WatchKey(KeyDevice::kMouse, 8));
	CHECK(PathPlan::ScanForWindows(0x11) == 0x11u);
	CHECK(PathPlan::ScanForWindows(0xC8) == 0xE048u);  // up arrow

	const std::vector<PathPlan::Binding> bindings = {
		{ "Forward", KeyDevice::kKeyboard, 0x11, 0 },
		{ "Jump", KeyDevice::kKeyboard, 0x39, 0 },
		{ "Quicksave", KeyDevice::kKeyboard, 0x3F, 0 },
		{ "Some Mod Action", KeyDevice::kKeyboard, 0x3F, 0 },  // F5 is a save's too: never watched
		{ "Run", KeyDevice::kKeyboard, 0x11, 0 },              // W twice: watched once
		{ "Left Attack/Block", KeyDevice::kMouse, 0, 0 },
		{ "Zoom In", KeyDevice::kMouse, 8, 0 },                // the wheel: no key
	};
	const auto watched = PathPlan::KeysToWatch(bindings);
	REQUIRE(watched.size() == 3);
	CHECK(watched[0].userEvent == "Forward");
	CHECK(watched[1].userEvent == "Jump");
	CHECK(watched[2].userEvent == "Left Attack/Block");
	CHECK(watched[2].key.device == KeyDevice::kMouse);
}

TEST("pathto keys: a key counts only once seen up while watched; a reset forgets what was seen")
{
	PathPlan::KeyEdges edges;
	// Enter held from the console command: not a press.
	CHECK(!edges.Poll({ { 0x0D, true }, { 0x57, false } }));
	CHECK(!edges.Poll({ { 0x0D, true }, { 0x57, false } }));
	CHECK(edges.Poll({ { 0x0D, true }, { 0x57, true } }) == 0x57u);
	// Held: not again.
	CHECK(!edges.Poll({ { 0x0D, true }, { 0x57, true } }));
	CHECK(!edges.Poll({ { 0x0D, false }, { 0x57, false } }));
	CHECK(edges.Poll({ { 0x0D, true }, { 0x57, false } }) == 0x0Du);

	edges.Reset();
	CHECK(!edges.Poll({ { 0x57, true } }));
}
