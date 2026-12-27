#include "Test.h"

#include "ApartRules.h"
#include "ModLooks.h"
#include "ServerFixture.h"
#include "TokenBucket.h"
#include "game/OpeningRules.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

// A game apart from the session's world while its player plays their own opening (docs/DESIGN.md, "Start new with
// friends"): when it is (src/game/OpeningRules.h), our side of going and coming back and the messages that pass
// (common/ApartRules.h), and the server's side (common/Server.cpp).

namespace
{
	using MT = Protocol::MessageType;
	using Protocol::RefState;
	using ApartRules::Door;
	using OpeningRules::Facts;
	using namespace std::chrono_literals;

	constexpr Facts MENU{ .mainMenu = true };
	constexpr Facts LOADING{};

	// In the world, MQ101 as given.
	Facts World(bool a_running, bool a_completed, std::uint16_t a_stage, bool a_canMove = true)
	{
		return { .inWorld = true, .running = a_running, .completed = a_completed, .stage = a_stage, .canMove = a_canMove };
	}

	RefState Gate(std::uint32_t a_ref) { return RefState{ .refId = a_ref, .open = RefState::kYes, .locked = RefState::kUnknown, .lockLevel = RefState::LEVEL_UNKNOWN }; }

	void Say(Fixture& a_f, PeerId a_peer, bool a_on, std::uint32_t a_turn)
	{
		a_f.fake->Deliver(a_peer, Protocol::Encode(Protocol::Apart{ 0, a_on, a_turn }));
	}

	std::optional<Protocol::Apart> Heard(Fixture& a_f, PeerId a_peer)
	{
		const auto packet = a_f.fake->WaitFor(a_peer, Fixture::Type(MT::kApart));
		return packet ? Protocol::DecodeApart(*packet) : std::nullopt;
	}

	std::size_t CountOf(const std::vector<std::vector<std::uint8_t>>& a_packets, MT a_type)
	{
		return static_cast<std::size_t>(std::ranges::count_if(a_packets, [&](const auto& a_packet) { return Protocol::PeekType(a_packet) == a_type; }));
	}
}

// ---- when a player is in their opening ------------------------------------------------------------------------------

TEST("opening: from the main menu's new game through its load, the cart, Helgen and the keep, until its quest has stopped")
{
	OpeningRules::Watch watch;
	auto                now = OpeningRules::Clock::now();
	CHECK(!watch.Step(MENU, now));
	watch.NewGame(now);
	CHECK(watch.In());
	CHECK(watch.Step(MENU, now += 1s));  // the menu still up as the new world is made
	CHECK(watch.Step(LOADING, now += 10s));
	CHECK(watch.Step(World(false, false, 0), now += 1s));  // up, MQ101 not begun yet, the player free for a moment
	CHECK(watch.Step(World(true, false, 0), now += 1s));
	CHECK(watch.Step(World(true, false, 0, false), now += 1s));  // the cart
	CHECK(watch.Step(World(true, false, 0), now += 120s));       // a moment's movement in it ends nothing
	CHECK(watch.Step(World(true, false, 75), now += 60s));       // the race menu
	CHECK(!watch.PlayedOut());
	CHECK(watch.Step(World(true, false, 700), now += 600s));
	CHECK(watch.Step(World(true, true, 900), now += 600s));  // out of the cave: its last stages run
	CHECK(watch.Step(World(true, true, 1000), now += 5s));
	CHECK(!watch.Step(World(false, true, 1000), now += 1s));
	CHECK(watch.PlayedOut());
	CHECK(!watch.Step(World(false, true, 1000), now += 600s));
}

TEST("opening: a quest that never stops is over a while after it completed")
{
	OpeningRules::Watch watch;
	auto                now = OpeningRules::Clock::now();
	CHECK(watch.Step(World(true, false, 700), now));
	CHECK(watch.Step(World(true, true, 900), now += 1s));
	CHECK(watch.Step(World(true, true, 900), now += OpeningRules::END_WITHIN - 1s));
	CHECK(!watch.Step(World(true, true, 900), now += 2s));
}

TEST("opening: a save from inside it is in it; one from after it, the coc from the main menu and an alternate start are not")
{
	auto now = OpeningRules::Clock::now();
	{
		OpeningRules::Watch watch;
		watch.Loading();
		CHECK(!watch.Step(LOADING, now));
		CHECK(watch.Step(World(true, false, 250), now += 5s));
		CHECK(!watch.PlayedOut());
		// Died there: the game loads the last save, and through it nothing of the session's world is let in.
		watch.Loading();
		CHECK(watch.Step(LOADING, now += 5s));
		CHECK(watch.Step(World(true, false, 95), now += 5s));
		// A save from after Helgen loaded from there: out of it, and not by playing it to its end.
		watch.Loading();
		CHECK(!watch.Step(World(false, true, 1000), now += 5s));
		CHECK(!watch.PlayedOut());
	}
	{
		OpeningRules::Watch watch;  // the console's coc: MQ101 runs untouched, the player free
		CHECK(!watch.Step(World(true, false, 0), now += 1s));
		CHECK(!watch.Step(World(true, false, 0, false), now += 60s));  // seated by a carriage later
	}
	{
		OpeningRules::Watch watch;  // an alternate start's new game: MQ101 never begins
		watch.NewGame(now);
		CHECK(watch.Step(World(false, false, 0), now += 5s));
		CHECK(watch.Step(World(false, false, 0), now += OpeningRules::BEGIN_WITHIN - 1s));
		CHECK(!watch.PlayedOut());
		CHECK(!watch.Step(World(false, false, 0), now += 2s));
		CHECK(watch.PlayedOut());  // the world it began with the others: the host's quests are added to theirs, not put over them
		watch.Loading();           // another save: no new game of the room's
		CHECK(!watch.Step(World(false, true, 1000), now += 5s));
		CHECK(!watch.PlayedOut());
	}
	{
		OpeningRules::Watch watch;  // one that has the character made in a cell of its own: apart until that is done
		watch.NewGame(now);
		auto making = World(false, false, 0);
		CHECK(watch.Step(making, now += 5s));
		making.making = true;
		CHECK(watch.Step(making, now += 1s));
		CHECK(watch.Step(making, now += 600s));
		CHECK(watch.Step(World(false, false, 0), now += OpeningRules::BEGIN_WITHIN - 1s));
		CHECK(!watch.Step(World(false, false, 0), now += 2s));
	}
}

TEST("opening: a character made or changed in the shared world is alone while the menu is up, and comes back to the same world")
{
	auto                now = OpeningRules::Clock::now();
	OpeningRules::Watch watch;
	auto                out = World(false, true, 1000);
	auto                making = out;
	making.making = true;
	making.canMove = false;
	CHECK(!watch.Step(out, now));
	CHECK(watch.Step(making, now += 1s));  // from the first look at it: nobody sees, hits or fights them
	CHECK(watch.Step(making, now += 300s));
	CHECK(!watch.SameWorld());
	CHECK(!watch.Step(out, now += 1s));  // closed: back at once
	CHECK(watch.SameWorld());            // ... and the host's quests are added to the others', not put over them
	watch.Loading();
	CHECK(!watch.Step(out, now += 1s));
	CHECK(!watch.SameWorld());

	// An alternate start that leaves MQ101 running untouched: the menu's hold on the player is not the cart's.
	watch.NewGame(now);
	auto start = World(true, false, 0, false);
	start.making = true;
	CHECK(watch.Step(start, now += 5s));
	CHECK(watch.Step(start, now += 60s));
	CHECK(watch.Step(World(true, false, 0), now += 1s));  // closed: 20 s more
	CHECK(!watch.Step(World(true, false, 0), now += OpeningRules::BEGIN_WITHIN + 1s));
	// Helgen's own is in the opening, and closing it ends nothing.
	watch.NewGame(now);
	CHECK(watch.Step(World(true, false, 70, false), now += 5s));
	start.stage = 75;
	CHECK(watch.Step(start, now += 1s));
	CHECK(watch.Step(World(true, false, 80), now += 1s));
	CHECK(!watch.SameWorld());
}

namespace
{
	// NewGame.cpp's own steps: its look each frame, and a load.
	struct Begun
	{
		OpeningRules::Clock::time_point now = OpeningRules::Clock::now();
		OpeningRules::Watch             watch;
		OpeningRules::Together          together;
		std::uint64_t                   world = 0;  // the number of the world our game is in

		bool Look(const OpeningRules::Facts& a_facts, std::chrono::seconds a_after)
		{
			const bool in = watch.Step(a_facts, now += a_after);
			if (a_facts.inWorld && together.WantsWorld()) {
				together.World(world);
			}
			if (a_facts.inWorld && !in) {
				together.Out();
			}
			return in;
		}
		void Begin(std::uint64_t a_world, bool a_room)
		{
			together.Set(a_room);
			watch.NewGame(now);
			world = a_world;
			CHECK(Look(World(true, false, 70, false), 5s));
		}
		// A save made inside an opening. a_said: the number it says; a_runs: the one it goes on with. Whether the game begun
		// together ended with it.
		bool Load(std::uint64_t a_said, std::uint64_t a_runs)
		{
			watch.Loading();
			world = a_runs;
			const bool over = together.Loaded(true, a_said);
			CHECK(Look(World(true, false, 80, false), 5s));
			return over;
		}
		bool Load(std::uint64_t a_world) { return Load(a_world, a_world); }
		// Out of the opening: whether what the session knows stands (NewGame::PlayedTogether).
		bool Joins()
		{
			CHECK(!Look(World(false, true, 1000), 60s));
			return OpeningRules::JoinsSession(watch, together);
		}
		// Back at the main menu: no opening any more, so the session asks (NewGame::PlayedTogether).
		void Menu()
		{
			CHECK(!Look({ .mainMenu = true }, 60s));
			CHECK(!OpeningRules::JoinsSession(watch, together));
			CHECK(!OpeningRules::JoinsSession(watch, together));  // asked twice is no different
		}
	};
}

TEST("opening: a new game begun together is the others' world while its number is the same: a death's load keeps it, another save's doesn't")
{
	Begun game;
	game.Begin(7, true);
	CHECK(game.Joins());
	game.Begin(7, true);
	CHECK(!game.Load(7));  // died in the opening: the same game
	CHECK(!game.Load(7));
	CHECK(game.Joins());
	game.Begin(7, true);
	CHECK(game.Load(8));   // another character's save, made inside its own opening
	CHECK(!game.Joins());  // the session is to be told anew: it holds the last world's quests and areas
	game.Begin(7, false);  // the main menu's own New
	CHECK(!game.Load(8));
	CHECK(!game.Load(7));
	CHECK(!game.Joins());
}

TEST("opening: the game begun together, loaded again from another save's opening, counts again, unless the session was told of the other")
{
	Begun game;
	game.Begin(7, true);
	CHECK(game.Load(8));
	CHECK(!game.Load(9));
	CHECK(!game.Load(7));  // nothing was said of the others: no reset may take the friends' quests
	CHECK(game.Joins());
	game.Begin(7, true);
	CHECK(game.Load(8));
	CHECK(!game.Joins());  // told of the other
	CHECK(!game.Load(7));
	CHECK(!game.Joins());
	// By way of the main menu, where our player is out of the opening but in no world.
	game.Begin(7, true);
	CHECK(game.Load(8));
	game.Menu();
	CHECK(!game.Load(7));
	CHECK(game.Joins());
	game.Begin(7, true);
	game.Menu();
	CHECK(!game.Load(7));
	CHECK(game.Joins());
	game.Begin(7, true);
	CHECK(game.Load(8));
	game.Menu();
	CHECK(!game.Load(8));
	CHECK(!game.Joins());  // the other again, and out in it: told of it
	CHECK(!game.Load(7));
	CHECK(!game.Joins());
	// A load that fails and drops to the menu.
	game.Begin(7, true);
	game.watch.Loading();
	CHECK(game.together.Loaded(false, 8));
	game.Menu();
	CHECK(!game.Load(7));
	CHECK(game.Joins());
	// Out in the other world by a load of a save made after its opening: told too.
	game.Begin(7, true);
	game.watch.Loading();
	CHECK(game.together.Loaded(true, 8));
	CHECK(!game.Look(World(false, true, 1000), 5s));
	CHECK(!game.Load(7));
	CHECK(!game.Joins());
	// A load that fails once the old world is gone, then the game's own save.
	game.Begin(7, true);
	game.watch.Loading();
	CHECK(game.together.Loaded(false, 8));
	CHECK(!game.together.On());
	CHECK(!game.Load(7));
	CHECK(game.Joins());
	// One that fails and leaves the world as it was.
	game.Begin(7, true);
	game.watch.Loading();
	CHECK(!game.together.Loaded(false, 7));
	CHECK(game.together.On());
	// A new game begun meanwhile is its own.
	game.Begin(7, true);
	CHECK(game.Load(8));
	game.Begin(9, true);
	CHECK(!game.Load(9));
	CHECK(game.Joins());
}

TEST("opening: a save that says no number is not the game begun together, whatever number it goes on with")
{
	Begun game;
	game.Begin(7, true);
	CHECK(game.Load(0, 7));  // another character's old save, given the number running
	CHECK(!game.Joins());
	game.Begin(7, true);
	CHECK(game.Load(0, 7));
	CHECK(!game.Load(7));  // over for good
	CHECK(!game.Joins());
}

TEST("opening: every way out of the race menu brings its player back to the others")
{
	auto                now = OpeningRules::Clock::now();
	const auto          out = World(false, true, 1000);
	auto                making = out;
	making.making = true;
	OpeningRules::Watch watch;
	Door                door;
	CHECK(door.Welcomed(watch.Step(out, now)));
	// Finished and cancelled look the same from here: the menu is gone. Twice in a row, each time gone and back.
	for (int i = 0; i < 2; ++i) {
		CHECK(door.Step(watch.Step(making, now += 1s)) == Door::Do::kLeave);
		CHECK(door.Shut());
		CHECK(door.Step(watch.Step(making, now += 60s)) == Door::Do::kNothing);
		CHECK(door.Step(watch.Step(out, now += 1s)) == Door::Do::kAsk);
		CHECK((door.Answered({ 0, false, door.Word().turn })));
		CHECK(!door.Shut());
	}
	// The connection lost with the menu open: let in again, still apart, and back once it is closed.
	CHECK(door.Step(watch.Step(making, now += 1s)) == Door::Do::kLeave);
	door = {};
	CHECK(!door.Welcomed(watch.Step(making, now += 30s)));
	CHECK(door.Step(watch.Step(out, now += 1s)) == Door::Do::kAsk);
	CHECK((door.Answered({ 0, false, door.Word().turn })));
	// ... or let in after it was closed: in the world at once.
	CHECK(watch.Step(making, now += 1s));
	CHECK(!watch.Step(out, now += 1s));
	CHECK(Door{}.Welcomed(watch.In()));
	// To the main menu, or a save loaded, from under it.
	CHECK(watch.Step(making, now += 1s));
	CHECK(!watch.Step(MENU, now += 1s));
	CHECK(watch.Step(making, now += 1s));
	watch.Loading();
	CHECK(!watch.Step(out, now += 5s));
}

TEST("opening: back at the main menu it is over; a new game that never comes is given up")
{
	OpeningRules::Watch watch;
	auto                now = OpeningRules::Clock::now();
	CHECK(watch.Step(World(true, false, 250), now));
	CHECK(watch.Step(LOADING, now += 1s));
	CHECK(!watch.Step(MENU, now += 1s));
	watch.NewGame(now);
	CHECK(watch.Step(MENU, now += OpeningRules::START_WITHIN - 1s));
	CHECK(!watch.Step(MENU, now += 2s));
}

// ---- our side -------------------------------------------------------------------------------------------------------

TEST("apart: our game leaves the world as the opening begins, asks once as it ends, and comes in at the answer to that ask")
{
	Door door;
	CHECK(door.Welcomed(false));
	CHECK(door.Passes(MT::kRefState));
	CHECK(door.Step(false) == Door::Do::kNothing);
	CHECK(door.Step(true) == Door::Do::kLeave);
	CHECK((door.Word() == Protocol::Apart{ 0, true, 1 }));
	CHECK(!door.Passes(MT::kRefState) && door.Passes(MT::kHeartbeat));
	CHECK(door.Step(true) == Door::Do::kNothing);
	CHECK((!door.Answered({ 1, true, 1 })));  // the server's echo of our going
	CHECK(door.Step(false) == Door::Do::kAsk);
	CHECK((door.Word() == Protocol::Apart{ 0, false, 2 }));
	CHECK(door.Step(false) == Door::Do::kNothing);
	CHECK(door.Shut());  // until the answer
	CHECK((door.Answered({ 1, false, 2 })));
	CHECK(!door.Shut() && door.Passes(MT::kRefState));
	CHECK((!door.Answered({ 1, false, 2 })));
}

TEST("apart: a save from inside the opening loaded before the answer keeps our game out of the world")
{
	Door door;
	CHECK(!door.Welcomed(true));  // a friend who joins from inside their opening
	CHECK((door.Word() == Protocol::Apart{ 0, true, 1 }));
	CHECK(door.Step(true) == Door::Do::kNothing);
	CHECK(door.Step(false) == Door::Do::kAsk);
	CHECK(door.Step(true) == Door::Do::kAsk);  // said again: nothing of the world to take down here
	CHECK((door.Word() == Protocol::Apart{ 0, true, 3 }));
	CHECK((!door.Answered({ 1, false, 2 })));  // the answer to the ask taken back
	CHECK(door.Shut());
	CHECK((!door.Answered({ 1, true, 3 })));
	CHECK(door.Step(false) == Door::Do::kAsk);
	CHECK((!door.Answered({ 1, false, 2 })));  // that first ask's answer, late: another ask is out now
	CHECK(door.Shut());
	CHECK((door.Answered({ 1, false, 4 })));
}

TEST("apart: the session's own messages pass, and nothing else of the protocol does")
{
	for (int value = 0; value < 256; ++value) {
		const auto type = static_cast<MT>(value);
		const bool session = type == MT::kHello || type == MT::kWelcome || type == MT::kReject || type == MT::kChallenge || type == MT::kPluginTable || type == MT::kPlayerJoined ||
		                     type == MT::kPlayerLeft || type == MT::kHeartbeat || type == MT::kHeartbeatAck || type == MT::kRoomWord || type == MT::kRoom ||
		                     type == MT::kRoomStart || type == MT::kApart || type == MT::kName || type == MT::kPlayerMods || type == MT::kHostCommand || type == MT::kHouseDefault ||
		                     type == MT::kRemoved || type == MT::kHostInfo || type == MT::kRules || type == MT::kJoinRule || type == MT::kJoinWait ||
		                     type == MT::kJoinRequests || type == MT::kJoinAnswer || type == MT::kChat || type == MT::kRemoteChat ||
		                     type == MT::kChatRefused || type == MT::kOpening;
		CHECK(ApartRules::OfTheSession(type) == session);
	}
	const Protocol::Apart word{ 7, true, 12 };
	const auto            packet = Protocol::Encode(word);
	CHECK(Protocol::DecodeApart(packet) == word);
	for (std::size_t length = 0; length < packet.size(); ++length) {
		CHECK((!Protocol::DecodeApart(std::span{ packet.data(), length })));
	}
	auto bad = packet;
	bad[5] = 2;  // neither on nor off
	CHECK(!Protocol::DecodeApart(bad));
}

// ---- the server ----------------------------------------------------------------------------------------------------

TEST("apart server: a game in its opening neither says nor hears anything of the world, and is sent all of it as it comes back")
{
	Fixture f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada && bo);
	f.fake->Deliver(1, Protocol::Encode(Gate(0x100)));
	REQUIRE(f.fake->WaitFor(2, Fixture::Type(MT::kRemoteRefState)));

	Say(f, 2, true, 1);
	CHECK((Heard(f, 2) == Protocol::Apart{ bo->playerId, true, 1 }));
	CHECK((Heard(f, 1) == Protocol::Apart{ bo->playerId, true, 1 }));
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	// Bo opens a gate of the keep in the opening: nobody hears. Ada opens a door: Bo does not hear.
	f.fake->Deliver(2, Protocol::Encode(Gate(0x200)));
	f.fake->Deliver(1, Protocol::Encode(Gate(0x101)));
	const auto toAda = f.fake->WaitFor(1, Fixture::Type(MT::kRemoteRefState));
	REQUIRE(toAda);
	CHECK(Protocol::DecodeRefState(*toAda)->refId == 0x101);
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kRemoteRefState), 200ms));
	// The connection itself goes on.
	f.fake->Deliver(2, Protocol::Encode(Protocol::Heartbeat{ 5 }, MT::kHeartbeat));
	CHECK(f.fake->WaitFor(2, Fixture::Type(MT::kHeartbeatAck)));

	// Back: the answer first, then every door of the world and none of the opening's.
	Say(f, 2, false, 2);
	CHECK((Heard(f, 1) == Protocol::Apart{ bo->playerId, false, 2 }));
	const auto answer = f.fake->TakeThrough(2, Fixture::Type(MT::kApart));
	REQUIRE(!answer.empty());
	CHECK(CountOf(answer, MT::kRemoteRefState) == 0);
	CHECK((Protocol::DecodeApart(answer.back()) == Protocol::Apart{ bo->playerId, false, 2 }));
	std::vector<std::uint32_t> doors;
	for (int i = 0; i < 2; ++i) {
		const auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kRemoteRefState));
		REQUIRE(packet);
		doors.push_back(Protocol::DecodeRefState(*packet)->refId);
	}
	std::ranges::sort(doors);
	CHECK((doors == std::vector<std::uint32_t>{ 0x100, 0x101 }));
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kRemoteRefState), 200ms));
	// And what it says is heard again.
	f.fake->Deliver(2, Protocol::Encode(Gate(0x300)));
	CHECK(f.fake->WaitFor(1, Fixture::Type(MT::kRemoteRefState)));
}

TEST("apart: what a player in their opening is like is one whole message a figure is made of, and nothing of the world")
{
	using Protocol::OpeningPart;
	const auto state = Protocol::Encode(Protocol::PlayerState{ .sequence = 4 });
	for (const auto& said : { state, Protocol::Encode(Protocol::PlayerLooks{ .race = 0x00013746 }) }) {
		const OpeningPart part{ 7, OpeningPart::kRiding, said };
		const auto        packet = Protocol::Encode(part);
		CHECK(Protocol::DecodeOpeningPart(packet) == part);
		for (std::size_t length = 0; length < packet.size(); ++length) {
			CHECK(!Protocol::DecodeOpeningPart(std::span{ packet.data(), length }));
		}
	}
	// A place a later version knows passes: it is shown nowhere here.
	CHECK(Protocol::DecodeOpeningPart(Protocol::Encode(OpeningPart{ 7, 9, state })).has_value());
	CHECK(!Protocol::DecodeOpeningPart(Protocol::Encode(OpeningPart{ 7, 0, {} })));
	CHECK(!Protocol::DecodeOpeningPart(Protocol::Encode(OpeningPart{ 7, 0, Protocol::Encode(Gate(0x100)) })));                         // a door
	CHECK(!Protocol::DecodeOpeningPart(Protocol::Encode(OpeningPart{ 7, 0, Protocol::Encode(Protocol::Apart{ 0, false, 1 }) })));     // the session's
	CHECK(!Protocol::DecodeOpeningPart(Protocol::Encode(OpeningPart{ 7, 0, Protocol::Encode(OpeningPart{ 7, 0, state }) })));  // one in another
}

TEST("apart server: what a player in their opening is like goes to the others in theirs alone, the sender named, and is not kept")
{
	using Protocol::OpeningPart;
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada", 0x1111));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo", 0x2222));
	REQUIRE(ada && bo);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy", 0x3333)));
	const auto state = Protocol::Encode(Protocol::PlayerState{ .sequence = 4 });
	const auto say = [&](PeerId a_peer) { f.fake->Deliver(a_peer, Protocol::Encode(OpeningPart{ 99, OpeningPart::kRiding, state })); };
	Say(f, 1, true, 1);
	Say(f, 2, true, 1);
	REQUIRE(f.fake->Settle());
	for (PeerId peer = 1; peer <= 3; ++peer) {
		(void)f.fake->Take(peer);
	}
	say(1);
	const auto heard = f.fake->WaitFor(2, Fixture::Type(MT::kOpening));
	REQUIRE(heard);
	CHECK((Protocol::DecodeOpeningPart(*heard) == OpeningPart{ ada->playerId, OpeningPart::kRiding, state }));
	CHECK(!f.fake->WaitFor(3, Fixture::Type(MT::kOpening), 200ms));  // in the world
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kOpening), 200ms));  // its own
	// One in the world says none, and one whose opening began later is sent none from before.
	say(3);
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kOpening), 200ms));
	Say(f, 3, true, 1);
	CHECK(!f.fake->WaitFor(3, Fixture::Type(MT::kOpening), 200ms));
	// Out of it, it is heard no more.
	Say(f, 1, false, 2);
	say(1);
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kOpening), 200ms));
}

TEST("apart: of an opening five kinds pass, each to its own size, and nothing carried in another")
{
	std::set<MT> kinds;
	for (const auto& kind : ApartRules::CARRIED) {
		kinds.insert(kind.type);
		CHECK(ApartRules::CarriedAt(kind.type, kind.most).has_value());
		CHECK(!ApartRules::CarriedAt(kind.type, kind.most + 1));
		CHECK(kind.burst >= 1.0 && kind.perSecond > 0.0);
	}
	CHECK((kinds == std::set<MT>{ MT::kPlayerState, MT::kPlayerLooks, MT::kPlayerFace, MT::kPlayerActions, MT::kModLook }));
	for (int type = 0; type < 256; ++type) {
		CHECK(ApartRules::CarriedAt(static_cast<MT>(type), 1).has_value() == kinds.contains(static_cast<MT>(type)));
	}
	// The largest of each that a game makes has room.
	CHECK(Protocol::Encode(Protocol::PlayerState{}).size() <= ApartRules::CARRIED[0].most);
	const Protocol::ModLookPart part{ .bytes = std::vector<std::uint8_t>(Protocol::MAX_MOD_LOOK_PART, 1) };
	CHECK(ApartRules::CarriedAt(MT::kModLook, Protocol::Encode(part).size()).has_value());
	// 20 places a second pass for good.
	CHECK(ApartRules::CARRIED[0].perSecond > static_cast<double>(Protocol::STATES_PER_SECOND));
}

TEST("apart: every place goes to who is in the same part of the opening, now and then one to the rest; all else to everyone in theirs")
{
	using Part = Protocol::OpeningPart;
	using ApartRules::GoesTo;
	CHECK(GoesTo(MT::kPlayerState, Part::kKeep, Part::kKeep, false));
	CHECK(!GoesTo(MT::kPlayerState, Part::kKeep, Part::kCave, false));
	CHECK(!GoesTo(MT::kPlayerState, Part::kKeep, std::nullopt, false));
	CHECK(GoesTo(MT::kPlayerState, Part::kKeep, Part::kCave, true));
	CHECK(GoesTo(MT::kPlayerState, Part::kKeep, std::nullopt, true));
	for (const auto type : { MT::kPlayerLooks, MT::kPlayerFace, MT::kPlayerActions, MT::kModLook }) {
		CHECK(GoesTo(type, Part::kKeep, Part::kCave, false));
		CHECK(GoesTo(type, Part::kKeep, std::nullopt, false));
	}
}

namespace
{
	// Three in their openings: the first two in the keep, the third on the cart.
	struct Openings
	{
		Fixture       f;
		std::uint32_t ada = 0;
		Openings()
		{
			for (PeerId peer = 1; peer <= 3; ++peer) {
				const auto in = f.Join(peer, Fixture::MakeHello("P" + std::to_string(peer), 0x1111 * peer));
				REQUIRE(in);
				ada = peer == 1 ? in->playerId : ada;
				Say(f, peer, true, 1);
			}
			const auto looks = Protocol::Encode(Protocol::PlayerLooks{ .race = 0x00013746 });
			f.fake->Deliver(2, Protocol::Encode(Protocol::OpeningPart{ 0, Protocol::OpeningPart::kKeep, looks }));
			f.fake->Deliver(3, Protocol::Encode(Protocol::OpeningPart{ 0, Protocol::OpeningPart::kRiding, looks }));
			REQUIRE(f.fake->Settle());
			for (PeerId peer = 1; peer <= 3; ++peer) {
				(void)f.fake->Take(peer);
			}
		}
		void Tell(const std::vector<std::uint8_t>& a_said) { f.fake->Deliver(1, Protocol::Encode(Protocol::OpeningPart{ 0, Protocol::OpeningPart::kKeep, a_said })); }
		// What a peer was sent of the first one's opening, by kind.
		std::map<MT, std::size_t> Got(PeerId a_peer)
		{
			std::map<MT, std::size_t> out;
			for (const auto& packet : f.fake->Take(a_peer)) {
				const auto type = Protocol::PeekType(packet);
				if (const auto part = type == MT::kOpening ? Protocol::DecodeOpeningPart(packet) : std::nullopt) {
					CHECK(part->playerId == ada);
					++out[*Protocol::PeekType(part->said)];
				} else {
					// Never as the shared world has it: that would be a friend's stand-in, not a figure.
					CHECK(type != MT::kRemoteState && type != MT::kRemoteLooks && type != MT::kRemoteFace && type != MT::kRemoteActions && type != MT::kModLook);
				}
			}
			return out;
		}
	};
}

TEST("apart server: a flood of one kind takes nothing from another, and places reach who is elsewhere only now and then")
{
	Openings o;
	for (std::uint32_t i = 1; i <= 200; ++i) {
		o.Tell(Protocol::Encode(Protocol::PlayerState{ .sequence = i }));
	}
	o.Tell(Protocol::Encode(Protocol::PlayerLooks{ .race = 0x00013746 }));
	o.Tell(Protocol::Encode(Protocol::PlayerActions{ .actions = { { .event = "attackStart" } } }));
	o.Tell(Protocol::Encode(Protocol::ModLookPart{ .bytes = { 1, 2 } }));
	REQUIRE(o.f.fake->Settle());
	auto beside = o.Got(2);
	auto elsewhere = o.Got(3);
	CHECK(beside[MT::kPlayerState] >= 30 && beside[MT::kPlayerState] <= 60);
	CHECK(elsewhere[MT::kPlayerState] >= 1 && elsewhere[MT::kPlayerState] <= 5);
	for (auto* got : { &beside, &elsewhere }) {
		CHECK((*got)[MT::kPlayerLooks] == 1);
		CHECK((*got)[MT::kPlayerActions] == 1);
		CHECK((*got)[MT::kModLook] == 1);
	}
}

TEST("apart server: a large look from mods comes whole, and whole again said at once after; a flood of it is cut off")
{
	using Kind = Protocol::ModLookKind;
	constexpr auto   PART = Protocol::MAX_MOD_LOOK_PART;
	Openings         o;
	ModLooks::Outbox out;
	// A head of 32,000 points is 6 bytes for each; the rest as large as ApartRules::LOOK_PARTS reckons with.
	const std::map<Kind, std::size_t> sizes{ { Kind::kSliders, 4 * PART }, { Kind::kOverlays, 4 * PART }, { Kind::kHead, 32000 * 6 + 200 }, { Kind::kBones, 4 * PART }, { Kind::kSkin, 2 * PART },
		{ Kind::kDyes, 2 * PART }, { Kind::kShapes, PART } };
	std::map<Kind, ModLooks::Bytes>   look;
	std::size_t                       parts = 0;
	for (const auto& [kind, size] : sizes) {
		auto& bytes = look[kind];
		for (std::size_t i = 0; i < size; ++i) {
			bytes.push_back(static_cast<std::uint8_t>(i * 31 + i / PART + static_cast<std::size_t>(kind)));
		}
		parts += ModLooks::PartsOf(size);
	}
	REQUIRE(static_cast<double>(parts) == ApartRules::LOOK_PARTS);
	for (int time = 0; time < 2; ++time) {
		for (const auto& [kind, bytes] : look) {
			out.Put(0, kind, std::make_shared<const ModLooks::Bytes>(bytes));
		}
		while (const auto part = out.Next()) {
			o.Tell(Protocol::Encode(*part));
		}
		REQUIRE(o.f.fake->Settle());
		for (const PeerId peer : { PeerId{ 2 }, PeerId{ 3 } }) {
			std::map<Kind, ModLooks::Assembler> in;
			std::map<Kind, ModLooks::Bytes>     got;
			for (const auto& packet : o.f.fake->Take(peer)) {
				const auto part = Protocol::PeekType(packet) == MT::kOpening ? Protocol::DecodeOpeningPart(packet) : std::nullopt;
				const auto said = part ? Protocol::DecodeModLookPart(part->said) : std::nullopt;
				if (auto whole = said ? in[said->kind].Add(*said) : std::nullopt) {
					got[said->kind] = std::move(*whole);
				}
			}
			CHECK((got == look));
		}
	}
	// Both are spent: of a flood only what has come back since passes.
	for (int i = 0; i < 400; ++i) {
		o.Tell(Protocol::Encode(Protocol::ModLookPart{ .bytes = std::vector<std::uint8_t>(PART, 1) }));
	}
	REQUIRE(o.f.fake->Settle());
	CHECK(o.Got(2)[MT::kModLook] < 100);
}

TEST("apart: looks from mods said without end pass at a small rate, and what our own game says is never over it")
{
	const auto carried = ApartRules::CARRIED[*ApartRules::CarriedAt(MT::kModLook, 1)];
	const auto start = TokenBucket::Clock::time_point{} + 1h;
	// The shared world's own rate, 64 a second, for a minute.
	TokenBucket server{ carried.burst, carried.perSecond };
	int         passed = 0;
	for (int i = 0; i < 64 * 60; ++i) {
		passed += server.Take(start + i * 1000ms / 64) ? 1 : 0;
	}
	CHECK(passed >= 128 + 8 * 58);
	CHECK(passed <= 128 + 8 * 60);
	// Our own game, more to say than it may, for a minute: each comes up to half a second later than it went, in bunches.
	TokenBucket whole{ carried.burst, carried.perSecond };
	TokenBucket ours{ ApartRules::OUR_MOD_LOOK_BURST, ApartRules::OUR_MOD_LOOK_PER_SECOND };
	int         said = 0, dropped = 0;
	for (auto at = 0ms; at < 60s; at += 16ms) {
		while (ours.Take(start + at)) {
			++said;
			dropped += whole.Take(start + (at / 500ms + 1) * 500ms) ? 0 : 1;
		}
	}
	CHECK(said > 500);
	CHECK(dropped == 0);
}

TEST("apart server: a stagger is not passed from one opening to another, what was done beside it is")
{
	Openings   o;
	const auto act = [](std::string a_event, bool a_stagger) {
		Protocol::PlayerAction out{ .event = std::move(a_event) };
		if (a_stagger) {
			out.stagger = Protocol::Stagger{};
		}
		return out;
	};
	o.Tell(Protocol::Encode(Protocol::PlayerActions{ .actions = { act("staggerStart", true) } }));
	CHECK(!o.f.fake->WaitFor(2, Fixture::Type(MT::kOpening), 200ms));
	o.Tell(Protocol::Encode(Protocol::PlayerActions{ .actions = { act("staggerStart", true), act("attackStart", false) } }));
	const auto packet = o.f.fake->WaitFor(2, Fixture::Type(MT::kOpening));
	REQUIRE(packet);
	const auto acts = Protocol::DecodePlayerActions(Protocol::DecodeOpeningPart(*packet)->said);
	REQUIRE(acts && acts->actions.size() == 1);
	CHECK(acts->actions[0].event == "attackStart");
}

TEST("apart server: a joiner is told who is in their opening; one of those who leaves is gone as any player")
{
	Fixture f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	REQUIRE(ada);
	Say(f, 1, true, 1);
	REQUIRE(Heard(f, 1));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto told = f.fake->TakeThrough(2, Fixture::Type(MT::kApart));
	REQUIRE(!told.empty());
	CHECK(CountOf(told, MT::kPlayerJoined) == 1);  // after who it is
	CHECK((Protocol::DecodeApart(told.back()) == Protocol::Apart{ ada->playerId, true, 0 }));
	f.fake->Drop(1);
	const auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kPlayerLeft));
	REQUIRE(packet);
	CHECK(Protocol::DecodePlayerLeft(*packet)->playerId == ada->playerId);
}

TEST("apart server: a game that falls over while it is apart is in the world when it comes back, seen and heard")
{
	Fixture f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada", 0x1111));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo", 0x2222));
	REQUIRE(ada && bo);
	Say(f, 2, true, 1);
	REQUIRE(Heard(f, 1));
	f.fake->Drop(2);
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kPlayerLeft)));
	const auto again = f.Join(3, Fixture::MakeHello("Bo", 0x2222));
	REQUIRE(again);
	CHECK(again->playerId == bo->playerId);  // the same player, by their identity
	const auto joined = f.fake->WaitFor(1, Fixture::Type(MT::kPlayerJoined));
	REQUIRE(joined);
	CHECK(Protocol::DecodePlayerJoined(*joined)->playerId == bo->playerId);
	f.fake->Deliver(3, Protocol::Encode(Gate(0x300)));
	CHECK(f.fake->WaitFor(1, Fixture::Type(MT::kRemoteRefState)));  // heard
	f.fake->Deliver(1, Protocol::Encode(Gate(0x301)));
	CHECK(f.fake->WaitFor(3, Fixture::Type(MT::kRemoteRefState)));  // ... and hears
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kApart), 200ms));   // and nobody is told they are away
}

TEST("apart server: the host's quest reset is not owed by a game in its opening; the clock is a game's that is in the world")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	Say(f, 2, true, 1);
	REQUIRE(Heard(f, 1));
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kQuestReset)));
	Say(f, 2, false, 2);
	REQUIRE(Heard(f, 1));
	// The friend's first quest word in the world is heard, no reset waited for.
	f.fake->Deliver(2, Protocol::Encode(Protocol::QuestBatch{ .entries = { { 0x1234, Protocol::QuestEntry::kStage, 10, 0 } } }, MT::kQuests));
	CHECK(f.fake->WaitFor(1, Fixture::Type(MT::kRemoteQuests)));
	// The host goes into an opening: the clock is the friend's, the longest in the world, and a third player hears it.
	REQUIRE(f.Join(3, Fixture::MakeHello("Third", 0x3333)));
	Say(f, 1, true, 1);
	REQUIRE(Heard(f, 3));
	(void)f.fake->Take(3);
	f.fake->Deliver(2, Protocol::Encode(Protocol::ClockState{ .gameHour = 14.0f, .daysPassed = 10.5f, .timeScale = 20.0f, .worldspace = 0x3C }));
	const auto clock = f.fake->WaitFor(3, Fixture::Type(MT::kRemoteClock));
	REQUIRE(clock);
	const auto said = Protocol::DecodeClockState(*clock);
	REQUIRE(said);
	CHECK(said->gameHour == 14.0f);
}

TEST("apart server: the host out last into the new game started together says its world, and the door, the area and the lever's wall a friend got to first stay")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	const auto walk = [&](std::uint32_t a_area) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::Activation{ .refId = a_area, .seq = 1, .kind = Protocol::Activation::kTrigger }));
	};
	const auto uses = [&](std::uint32_t a_wall) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::UseEffects{ .seq = 1, .mechanism = 0x50, .effects = { { .ref = a_wall, .what = Protocol::UseEffect::kDisable, .cell = 0x3C } } }));
	};
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 7 }));  // the world before
	walk(0x500);
	uses(0x700);
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomWord{ true, false }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::RoomWord{ false, true }));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kRoom)));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kRoom)));
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomStart{ 0 }));
	REQUIRE(f.fake->WaitFor(2, Fixture::Type(MT::kRoomStart)));
	Say(f, 1, true, 1);
	Say(f, 2, true, 1);
	Say(f, 2, false, 2);
	f.fake->Deliver(2, Protocol::Encode(Gate(0x400)));
	walk(0x600);
	uses(0x701);
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	Say(f, 1, false, 2);
	const auto areasOf = [](const std::vector<std::vector<std::uint8_t>>& a_packets) {
		std::vector<std::uint32_t> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kTriggersDone) {
				const auto done = Protocol::DecodeTriggersDone(packet);
				out.insert(out.end(), done->refs.begin(), done->refs.end());
			}
		}
		return out;
	};
	REQUIRE(f.fake->Settle());
	const auto toHost = f.fake->Take(1);
	const auto wallsOf = [](const std::vector<std::vector<std::uint8_t>>& a_packets) {
		std::vector<std::uint32_t> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kUseMarks) {
				const auto told = Protocol::DecodeUseMarks(packet);
				std::ranges::transform(told->marks, std::back_inserter(out), &Protocol::UseMark::ref);
			}
		}
		return out;
	};
	CHECK((areasOf(toHost) == std::vector<std::uint32_t>{ 0x600 }));  // with the world it comes into; it sends no reset
	CHECK((wallsOf(toHost) == std::vector<std::uint32_t>{ 0x701 }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostWorld{ 8 }));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto toCy = f.fake->Take(3);
	CHECK((areasOf(toCy) == std::vector<std::uint32_t>{ 0x600 }));
	CHECK((wallsOf(toCy) == std::vector<std::uint32_t>{ 0x701 }));
	CHECK(CountOf(toCy, MT::kRemoteRefState) == 1);
}

TEST("apart server: an ask to sleep waits for nobody in their opening, asks them as they come back, and ends with the world")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	const auto cy = f.Join(3, Fixture::MakeHello("Cy", 0x3333));
	REQUIRE(cy);
	using State = Protocol::RestState;
	const auto heard = [&](PeerId a_to, std::uint8_t a_phase, std::size_t a_players) {
		while (const auto packet = f.fake->WaitFor(a_to, Fixture::Type(MT::kRestState))) {
			if (auto state = Protocol::DecodeRestState(*packet); state && state->phase == a_phase && state->players.size() == a_players) {
				return state;
			}
		}
		return std::optional<State>{};
	};
	Say(f, 3, true, 1);
	f.fake->Deliver(1, Protocol::Encode(Protocol::RestAsk{ 8 }));
	const auto asked = heard(2, State::kAsking, 2);
	REQUIRE(asked);
	CHECK(std::ranges::find(asked->players, cy->playerId, &State::Entry::player) == asked->players.end());
	CHECK(!f.fake->WaitFor(3, Fixture::Type(MT::kRestState), 200ms));
	Say(f, 3, false, 2);
	const auto back = heard(3, State::kAsking, 3);
	REQUIRE(back);
	CHECK(back->ask == asked->ask);
	// The room's new game: the ask was of the old world's hours. Every game is told that it is over, and may ask anew at once.
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomWord{ true, false }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::RoomWord{ false, true }));
	f.fake->Deliver(3, Protocol::Encode(Protocol::RoomWord{ false, true }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomStart{ 0 }));
	for (const PeerId peer : { 1, 2, 3 }) {
		const auto over = heard(peer, State::kEnded, 3);
		REQUIRE(over);
		CHECK(over->ask == asked->ask);
	}
	f.fake->Deliver(1, Protocol::Encode(Protocol::RestAsk{ 3 }));
	const auto anew = heard(2, State::kAsking, 3);
	REQUIRE(anew);
	CHECK(anew->hours == 3);
}

TEST("apart server: whose each follower is comes with the way back from an opening, and is nobody's in a new world")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
	REQUIRE(host);
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	const auto owners = [&](PeerId a_to) -> std::optional<Protocol::FollowerOwners> {
		const auto packet = f.fake->WaitFor(a_to, Fixture::Type(MT::kFollowerOwners));
		return packet ? Protocol::DecodeFollowerOwners(*packet) : std::nullopt;
	};
	Say(f, 2, true, 1);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Followers{ .ids = { 0x000A2C94 } }));
	REQUIRE(owners(1));
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kFollowerOwners), 200ms));
	Say(f, 2, false, 2);
	const auto back = owners(2);
	REQUIRE(back);
	REQUIRE(back->owners.size() == 1u);
	CHECK(back->owners[0].id == 0x000A2C94u);
	CHECK(back->owners[0].player == host->playerId);
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomWord{ true, false }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::RoomWord{ false, true }));
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomStart{ 0 }));
	const auto anew = owners(2);
	REQUIRE(anew);
	CHECK(anew->owners.empty());
	REQUIRE(f.fake->WaitFor(2, Fixture::Type(MT::kRoomStart)));
}

TEST("apart server: a goodbye from one in their opening frees their followers too; one who is only gone keeps them")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	const auto cid = f.Join(3, Fixture::MakeHello("Cid"));
	REQUIRE(cid);
	const auto owners = [&](PeerId a_to) -> std::optional<Protocol::FollowerOwners> {
		const auto packet = f.fake->WaitFor(a_to, Fixture::Type(MT::kFollowerOwners));
		return packet ? Protocol::DecodeFollowerOwners(*packet) : std::nullopt;
	};
	f.fake->Deliver(2, Protocol::Encode(Protocol::Followers{ .ids = { 0x000A2C94 } }));
	REQUIRE(owners(1));
	f.fake->Deliver(3, Protocol::Encode(Protocol::Followers{ .ids = { 0x0001347E } }));
	REQUIRE(owners(1));
	Say(f, 2, true, 1);
	REQUIRE(Heard(f, 1));
	Say(f, 3, true, 1);
	REQUIRE(Heard(f, 1));
	f.fake->Drop(3);
	f.fake->Goodbye(2);
	const auto left = owners(1);
	REQUIRE(left);
	REQUIRE(left->owners.size() == 1u);
	CHECK(left->owners[0].id == 0x0001347Eu);
	CHECK(left->owners[0].player == cid->playerId);
}

TEST("apart server: a new game started together begins with nothing kept of the world before it")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	f.fake->Deliver(1, Protocol::Encode(Gate(0x100)));
	REQUIRE(f.fake->WaitFor(2, Fixture::Type(MT::kRemoteRefState)));
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomWord{ true, false }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::RoomWord{ false, true }));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kRoom)));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kRoom)));
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomStart{ 0 }));
	REQUIRE(f.fake->WaitFor(2, Fixture::Type(MT::kRoomStart)));
	// The friend is out first and opens a door of the new world; the host, second out, is sent that one alone.
	Say(f, 1, true, 1);
	Say(f, 2, true, 1);
	Say(f, 2, false, 2);
	f.fake->Deliver(2, Protocol::Encode(Gate(0x400)));
	REQUIRE(f.fake->WaitFor(2, Fixture::Type(MT::kRemoteRefState)));
	(void)f.fake->Take(1);
	Say(f, 1, false, 2);
	const auto packet = f.fake->WaitFor(1, Fixture::Type(MT::kRemoteRefState));
	REQUIRE(packet);
	CHECK(Protocol::DecodeRefState(*packet)->refId == 0x400);
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kRemoteRefState), 200ms));
}

TEST("apart server: one apart counts for no enemy level, still hears the host's rules, and is sent the level as it comes back")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
	const auto level = [&](std::uint32_t a_peer, std::uint16_t a_is) {
		while (const auto packet = f.fake->WaitFor(a_peer, Fixture::Type(MT::kSessionLevel))) {
			if (Protocol::DecodeSessionLevel(*packet)->level == a_is) {
				return true;
			}
		}
		return false;
	};
	f.fake->Deliver(1, Protocol::Encode(Protocol::MyLevel{ 10, true }));
	REQUIRE(level(1, 10));
	f.fake->Deliver(2, Protocol::Encode(Protocol::MyLevel{ 30, true }));
	REQUIRE(level(1, 20));
	REQUIRE(level(2, 20));

	Say(f, 2, true, 1);
	CHECK(level(1, 10));
	REQUIRE(Heard(f, 2));
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rules{ .friendlyFire = true }));
	const auto rules = f.fake->WaitFor(2, Fixture::Type(MT::kRules));
	REQUIRE(rules);
	CHECK(Protocol::DecodeRules(*rules)->friendlyFire);
	f.fake->Deliver(1, Protocol::Encode(Protocol::MyLevel{ 12, true }));
	CHECK(level(1, 12));
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kSessionLevel), 200ms));

	Say(f, 2, false, 2);
	CHECK(level(2, 12));
	f.fake->Deliver(2, Protocol::Encode(Protocol::MyLevel{ 30, true }));
	CHECK(level(1, 21));
}
