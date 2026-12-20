#include "Test.h"

#include "RoomBook.h"
#include "ServerFixture.h"
#include "game/GatherRules.h"
#include "game/MenuModel.h"
#include "game/SeatRules.h"

#include <chrono>
#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Start new with friends (docs/DESIGN.md, "Start new with friends"): the waiting room and the gathering points as the
// server keeps them (common/RoomBook.h, common/Server.cpp), their messages (common/Protocol.h), each game's run
// (src/game/GatherRules.h), the seats for every rider (src/game/SeatRules.h) and the menu's room page
// (src/game/MenuModel.h). The rig has two games: the room, the run and the seats for 4 and 10 players are tested here with
// fakes. What reads and holds the game itself (src/game/NewGame.cpp) is tested in a game: tools/rig/steps/newgame.sh.

namespace
{
	using MT = Protocol::MessageType;
	using Clock = RoomBook::Clock;
	using namespace std::chrono_literals;

	template <class Decode>
	void CheckStrict(const std::vector<std::uint8_t>& a_packet, Decode a_decode)
	{
		CHECK(a_decode(a_packet).has_value());
		for (std::size_t length = 0; length < a_packet.size(); ++length) {
			if (a_decode(std::span<const std::uint8_t>{ a_packet.data(), length }).has_value()) {
				Test::Fail(__FILE__, __LINE__, std::format("a packet cut to {} of {} bytes was read", length, a_packet.size()));
			}
		}
		auto longer = a_packet;
		longer.push_back(0);
		CHECK(!a_decode(longer).has_value());
	}

	// A book with players 1 (the host) to a_count in it, the room opened by the host.
	RoomBook::Book OpenRoom(std::uint32_t a_count)
	{
		RoomBook::Book book;
		for (std::uint32_t id = 1; id <= a_count; ++id) {
			book.Joined(id, std::format("P{}", id), id == 1);
		}
		CHECK(book.Word(1, { true, false }, true));
		return book;
	}

	void AllReady(RoomBook::Book& a_book, std::uint32_t a_count)
	{
		for (std::uint32_t id = 2; id <= a_count; ++id) {
			CHECK(a_book.Word(id, { false, true }, false));
		}
	}

	// Moves to a row with the arrow key and selects it, as a player does.
	std::optional<MenuModel::Command> Select(MenuModel::Model& a_model, const MenuModel::World& a_world, std::string_view a_id)
	{
		for (std::size_t i = 0; i < 64; ++i) {
			const auto view = a_model.Show(a_world);
			if (view.rows.at(view.focus).id == a_id) {
				return a_model.Press(MenuModel::Key::kSelect, a_world);
			}
			(void)a_model.Press(MenuModel::Key::kDown, a_world);
		}
		return std::nullopt;
	}

	const GatherRules::Point& Cart() { return *GatherRules::Find(1); }
	const GatherRules::Point& Character() { return *GatherRules::Find(2); }

	// The carts of the opening as the game's data has them, near enough: a bed about 140 wide and 260 long.
	SeatRules::Vehicle CartShape(std::uint32_t a_id, std::vector<SeatRules::Spot> a_riders)
	{
		return { a_id, { { -70, -130, 0 }, { 70, 130, 110 } }, std::move(a_riders) };
	}
}

// ---- the messages ----------------------------------------------------------------------------------------------------

TEST("new game together: the room, its start and the gathering points' words come back as they went, and nothing cut or longer is read")
{
	const Protocol::RoomWord word{ true, false };
	CHECK(Protocol::DecodeRoomWord(Protocol::Encode(word)) == word);
	CheckStrict(Protocol::Encode(word), [](std::span<const std::uint8_t> a_data) { return Protocol::DecodeRoomWord(a_data); });

	Protocol::Room room{ .open = true, .started = false, .run = 0 };
	for (std::uint32_t id = 1; id <= 10; ++id) {
		room.members.push_back({ id, id % 2 == 0, id == 1, std::format("Player {}", id) });
	}
	CHECK(Protocol::DecodeRoom(Protocol::Encode(room)) == room);
	CheckStrict(Protocol::Encode(room), [](std::span<const std::uint8_t> a_data) { return Protocol::DecodeRoom(a_data); });

	const Protocol::RoomStart start{ 3 };
	CHECK(Protocol::DecodeRoomStart(Protocol::Encode(start)) == start);
	CheckStrict(Protocol::Encode(start), [](std::span<const std::uint8_t> a_data) { return Protocol::DecodeRoomStart(a_data); });

	const Protocol::GatherArrived arrived{ 3, 1, 180 };
	CHECK(Protocol::DecodeGatherArrived(Protocol::Encode(arrived)) == arrived);
	CheckStrict(Protocol::Encode(arrived), [](std::span<const std::uint8_t> a_data) { return Protocol::DecodeGatherArrived(a_data); });

	const Protocol::GatherState state{ 3, 2, true, { 1, 2, 5, 9 } };
	CHECK(Protocol::DecodeGatherState(Protocol::Encode(state)) == state);
	CheckStrict(Protocol::Encode(state), [](std::span<const std::uint8_t> a_data) { return Protocol::DecodeGatherState(a_data); });

	// A point or a run of 0 is no point: not read.
	CHECK(!Protocol::DecodeGatherArrived(Protocol::Encode(Protocol::GatherArrived{ 0, 1, 0 })));
	CHECK(!Protocol::DecodeGatherArrived(Protocol::Encode(Protocol::GatherArrived{ 1, 0, 0 })));
	CHECK(!Protocol::DecodeGatherState(Protocol::Encode(Protocol::GatherState{ 1, 0, false, {} })));
	CHECK(Protocol::PeekType(Protocol::Encode(state)) == MT::kGatherState);
}

// ---- the room --------------------------------------------------------------------------------------------------------

TEST("new game together: the host opens the room; it starts once every other player is ready, for 2, 4, 10 and 16 players")
{
	for (const std::uint32_t count : { 2u, 4u, 10u, 16u }) {
		auto book = OpenRoom(count);
		CHECK(book.Open());
		CHECK(!book.CanStart());
		CHECK(!book.Start(true));
		for (std::uint32_t id = 2; id < count; ++id) {
			CHECK(book.Word(id, { false, true }, false));
		}
		CHECK(!book.CanStart());  // the last one is not ready yet
		CHECK(book.Word(count, { false, true }, false));
		CHECK(book.CanStart());
		CHECK(!book.Start(false));  // a friend can't start it
		const auto run = book.Start(true);
		REQUIRE(run);
		CHECK(*run == 1u);
		CHECK(book.Runners() == count);
		const auto room = book.Room();
		CHECK(room.started && room.run == 1u && room.members.size() == count);
		// Its members in id order, the host marked.
		for (std::size_t i = 0; i < room.members.size(); ++i) {
			CHECK(room.members[i].playerId == i + 1);
			CHECK(room.members[i].host == (i == 0));
		}
	}
}

TEST("new game together: only the host opens and closes the room; closing takes every ready back; a started room hears no word")
{
	RoomBook::Book book;
	book.Joined(1, "Host", true);
	book.Joined(2, "Friend", false);
	CHECK(!book.Word(2, { true, true }, false));  // a friend opens nothing, and is not ready in a closed room
	CHECK(!book.Open());
	CHECK(!book.Word(9, { true, false }, true));  // nobody we know
	CHECK(book.Word(1, { true, false }, true));
	CHECK(book.Word(2, { false, true }, false));
	CHECK(book.CanStart());
	CHECK(book.Word(1, { false, false }, true));  // closed
	CHECK(!book.Room().members[1].ready);
	CHECK(book.Word(1, { true, false }, true));
	CHECK(!book.CanStart());
	CHECK(book.Word(2, { false, true }, false));
	REQUIRE(book.Start(true));
	CHECK(!book.Word(2, { false, false }, false));
	CHECK(!book.Word(1, { false, false }, true));
	CHECK(book.Started());
	// A host alone may start: nobody to wait for.
	auto alone = OpenRoom(1);
	CHECK(alone.CanStart());
}

TEST("new game together: a point is let go when every player of the run is there, for 2, 4, 10 and 16 players; each arrival is said once")
{
	for (const std::uint32_t count : { 2u, 4u, 10u, 16u }) {
		auto book = OpenRoom(count);
		AllReady(book, count);
		const auto run = book.Start(true);
		REQUIRE(run);
		const auto now = Clock::now();
		for (std::uint32_t id = count; id >= 1; --id) {
			const auto state = book.Arrive(id, { *run, 1, 180 }, now);
			REQUIRE(state);
			CHECK(state->arrived.size() == count - id + 1);
			CHECK(state->released == (id == 1));
			CHECK(!book.Arrive(id, { *run, 1, 180 }, now));  // said again: nothing new
		}
		// The other point is on its own.
		CHECK(!book.State(2));
		const auto first = book.Arrive(1, { *run, 2, 0 }, now);
		REQUIRE(first);
		CHECK(!first->released || count == 1);
	}
}

TEST("new game together: a player who leaves is not waited for; one not in the run, another run's word and a let-go point change nothing")
{
	auto book = OpenRoom(4);
	AllReady(book, 4);
	const auto run = book.Start(true);
	REQUIRE(run);
	const auto now = Clock::now();
	REQUIRE(book.Arrive(1, { *run, 1, 180 }, now));
	REQUIRE(book.Arrive(2, { *run, 1, 180 }, now));
	REQUIRE(book.Arrive(3, { *run, 1, 180 }, now));
	CHECK(!book.State(1)->released);
	// Player 4 leaves: the point is complete without it, let go now and said.
	const auto released = book.Left(4);
	REQUIRE(released.size() == 1u);
	CHECK(released[0].released && released[0].point == 1 && released[0].arrived.size() == 3u);
	// One who came in after the start is not of the run.
	book.Joined(5, "Late", false);
	CHECK(!book.Arrive(5, { *run, 2, 0 }, now));
	CHECK(!book.Arrive(1, { *run + 1, 2, 0 }, now));
	CHECK(!book.Arrive(1, { *run, 1, 180 }, now));  // let go already
	CHECK(book.State(1)->released);
	// Everyone gone: the book is new.
	for (const std::uint32_t id : { 1u, 2u, 3u, 5u }) {
		(void)book.Left(id);
	}
	CHECK(!book.Started() && !book.Open() && book.Room().members.empty());
}

TEST("new game together: a held point lets go without those not there after GIVE_UP from its first arrival, the same word for every game")
{
	auto book = OpenRoom(3);
	AllReady(book, 3);
	const auto run = book.Start(true);
	REQUIRE(run);
	const auto now = Clock::now();
	REQUIRE(book.Arrive(2, { *run, 1, 180 }, now));
	REQUIRE(book.Arrive(1, { *run, 2, 0 }, now));
	// A point's own wait no longer lets it go: only everyone there, the host, or GIVE_UP.
	CHECK(book.Tick(now + 180s).empty());
	CHECK(book.Tick(now + RoomBook::GIVE_UP - 1s).empty());
	const auto over = book.Tick(now + RoomBook::GIVE_UP);
	REQUIRE(over.size() == 2u);
	CHECK(over[0].point == 1 && over[0].released && over[0].arrived == std::vector<std::uint32_t>{ 2 });
	CHECK(over[0].dropped == (std::vector<std::uint32_t>{ 1, 3 }));
	CHECK(over[1].point == 2 && over[1].released);
	CHECK(book.Tick(now + 1h).empty());  // let go once
	CHECK(book.Dropped(1) && book.Dropped(2) && book.Dropped(3));  // each point let go without those not at it
}

TEST("new game together: the host's go on without them drops the missing ones from this point and every later one; they go on alone")
{
	auto book = OpenRoom(3);
	AllReady(book, 3);
	const auto run = book.Start(true);
	REQUIRE(run);
	const auto now = Clock::now();
	REQUIRE(book.Arrive(1, { *run, 2, 0 }, now));
	REQUIRE(book.Arrive(2, { *run, 2, 0 }, now));
	CHECK(!book.State(2)->released);
	CHECK(!book.LetGo(false, { *run, 2 }));     // a friend's word: nothing
	CHECK(!book.LetGo(true, { *run + 1, 2 }));  // another run's
	CHECK(!book.LetGo(true, { *run, 3 }));      // a point nobody reached
	const auto let = book.LetGo(true, { *run, 2 });
	REQUIRE(let);
	CHECK(let->released && let->dropped == std::vector<std::uint32_t>{ 3 });
	CHECK(book.Dropped(3) && !book.Dropped(1));
	CHECK(!book.LetGo(true, { *run, 2 }));  // let go already
	// Player 3 gets there later: let go at once (to them alone, Alone), holding nobody.
	CHECK(!book.Arrive(3, { *run, 2, 0 }, now));
	REQUIRE(book.Alone(2));
	CHECK(book.Alone(2)->released);
	// A later point does not wait for player 3: the others there let it go.
	REQUIRE(book.Arrive(1, { *run, 4, 0 }, now));
	const auto later = book.Arrive(2, { *run, 4, 0 }, now);
	REQUIRE(later);
	CHECK(later->released);
	// And player 3 reaching a later point before the others holds nobody: it is not let go for them by it.
	CHECK(!book.Arrive(3, { *run, 5, 0 }, now));
	CHECK(!book.State(5)->released);
	CHECK(book.Alone(5)->released);
}

TEST("new game together: a hold says whom it waits for after NOTICE_AFTER; the host alone is offered go on without them, while held and someone is missing")
{
	using GatherRules::Missing;
	CHECK(Missing({ 1, 2, 3 }, { 1, 2 }, {}) == std::vector<std::uint32_t>{ 3 });
	CHECK(Missing({ 1, 2, 3 }, { 1 }, { 3 }) == std::vector<std::uint32_t>{ 2 });
	CHECK(Missing({ 1, 2, 3 }, { 1, 2 }, { 3 }).empty());
	CHECK(!GatherRules::SaysWaiting(GatherRules::NOTICE_AFTER - 1s, true));
	CHECK(GatherRules::SaysWaiting(GatherRules::NOTICE_AFTER, true));
	CHECK(!GatherRules::SaysWaiting(1h, false));
	CHECK(GatherRules::NOTICE_AFTER < RoomBook::GIVE_UP);
	CHECK(GatherRules::OffersGoOn(true, true, true));
	CHECK(!GatherRules::OffersGoOn(false, true, true));
	CHECK(!GatherRules::OffersGoOn(true, false, true));
	CHECK(!GatherRules::OffersGoOn(true, true, false));
	// The run keeps who was let go without, from the server's word; another run's word is not ours.
	GatherRules::Run run;
	run.Start(6);
	run.Heard({ 6, Character().id, true, { 1, 2 }, { 3 } });
	CHECK(run.Dropped() == std::vector<std::uint32_t>{ 3 });
	CHECK(run.MissingAt(Character().id, { 1, 2, 3 }).empty());
	run.Heard({ 7, Character().id, true, { 1 }, { 2, 3 } });
	CHECK(run.Dropped() == std::vector<std::uint32_t>{ 3 });
	// The word on the wire keeps both lists.
	const Protocol::GatherState state{ 6, 2, true, { 1, 2 }, { 3 } };
	CHECK(Protocol::DecodeGatherState(Protocol::Encode(state)) == state);
	CHECK(Protocol::DecodeGatherLetGo(Protocol::Encode(Protocol::GatherLetGo{ 6, 2 })) == (Protocol::GatherLetGo{ 6, 2 }));
	CHECK(!Protocol::DecodeGatherLetGo(Protocol::Encode(Protocol::GatherLetGo{ 0, 2 })));
}

// ---- the server ------------------------------------------------------------------------------------------------------

TEST("new game together server: the room heard by everyone, started by the host's word for the room's players, its points let go when all are there")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
	REQUIRE(host);
	REQUIRE(host->hostId == host->playerId);
	const auto other = f.Join(2, Fixture::MakeHello("Friend", 0x2222));
	REQUIRE(other);
	const auto Room = [&](PeerId a_peer) -> std::optional<Protocol::Room> {
		const auto packet = f.fake->WaitFor(a_peer, Fixture::Type(MT::kRoom));
		return packet ? Protocol::DecodeRoom(*packet) : std::nullopt;
	};
	// A friend's open is not heard: nobody hears a room.
	f.fake->Deliver(2, Protocol::Encode(Protocol::RoomWord{ true, true }));
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kRoom), 300ms));
	// The host opens it: both hear it, the host marked.
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomWord{ true, false }));
	for (const PeerId peer : { 1u, 2u }) {
		const auto room = Room(peer);
		REQUIRE(room);
		CHECK(room->open && !room->started && room->members.size() == 2u);
		CHECK(room->members[0].playerId == host->playerId && room->members[0].host);
	}
	// A start before the friend is ready is nothing.
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomStart{ 0 }));
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kRoomStart), 300ms));
	f.fake->Deliver(2, Protocol::Encode(Protocol::RoomWord{ false, true }));
	REQUIRE(Room(1));
	REQUIRE(Room(2));
	// A friend's start is nothing; the host's starts run 1 for both.
	f.fake->Deliver(2, Protocol::Encode(Protocol::RoomStart{ 0 }));
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kRoomStart), 300ms));
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomStart{ 0 }));
	std::uint32_t run = 0;
	for (const PeerId peer : { 1u, 2u }) {
		const auto packet = f.fake->WaitFor(peer, Fixture::Type(MT::kRoomStart));
		REQUIRE(packet);
		const auto start = Protocol::DecodeRoomStart(*packet);
		REQUIRE(start);
		CHECK(start->run != 0u);
		run = start->run;
	}
	CHECK(f.LoggedSoon("started a new game together"));
	// The cart: the host there first, then the friend; the second word lets it go for both.
	f.fake->Deliver(1, Protocol::Encode(Protocol::GatherArrived{ run, 1, 180 }));
	for (const PeerId peer : { 1u, 2u }) {
		const auto packet = f.fake->WaitFor(peer, Fixture::Type(MT::kGatherState));
		REQUIRE(packet);
		const auto state = Protocol::DecodeGatherState(*packet);
		REQUIRE(state);
		CHECK(!state->released && state->arrived.size() == 1u);
	}
	f.fake->Deliver(2, Protocol::Encode(Protocol::GatherArrived{ run, 1, 180 }));
	for (const PeerId peer : { 1u, 2u }) {
		const auto packet = f.fake->WaitFor(peer, Fixture::Type(MT::kGatherState));
		REQUIRE(packet);
		const auto state = Protocol::DecodeGatherState(*packet);
		REQUIRE(state);
		CHECK(state->released && state->arrived.size() == 2u);
	}
	// Said again late: the state goes back to the sayer alone.
	f.fake->Deliver(2, Protocol::Encode(Protocol::GatherArrived{ run, 1, 180 }));
	CHECK(f.fake->WaitFor(2, Fixture::Type(MT::kGatherState)).has_value());
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kGatherState), 300ms));
	// The character point: the friend leaves while the host waits there; the host is let go.
	f.fake->Deliver(1, Protocol::Encode(Protocol::GatherArrived{ run, 2, 0 }));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kGatherState)));
	f.fake->Drop(2);
	const auto packet = f.fake->WaitFor(1, Fixture::Type(MT::kGatherState));
	REQUIRE(packet);
	const auto state = Protocol::DecodeGatherState(*packet);
	REQUIRE(state);
	CHECK(state->point == 2 && state->released);
}

// ---- each game's run -------------------------------------------------------------------------------------------------

TEST("new game together: the opening's gathering points are data: the cart (stage done, seats in its carts) and the character (the race menu closed)")
{
	std::set<std::uint8_t> ids;
	for (const auto& point : GatherRules::OPENING) {
		CHECK(point.id != 0);
		CHECK(ids.insert(point.id).second);
		CHECK(!point.plugin.empty() && point.quest != 0 && point.scene != 0 && point.stage != 0);
		CHECK((point.arrival == GatherRules::Arrival::kMenuClosed) == !point.menu.empty());
	}
	CHECK(Cart().arrival == GatherRules::Arrival::kStageDone);
	CHECK(!Cart().vehicles[0].empty() && Cart().leaveStage > Cart().stage);
	CHECK(Character().arrival == GatherRules::Arrival::kMenuClosed);
	CHECK(Character().vehicles[0].empty());
	// The character point is never let go by time: nobody's character is made for them.
	CHECK(Character().waitSeconds == 0);
	CHECK(!GatherRules::Find(0) && !GatherRules::Find(99));
}

TEST("new game together: arriving where a menu closes takes the stage done, then the menu seen open, then closed; a stage point the stage alone")
{
	GatherRules::ArrivalWatch character;
	CHECK(!character.Step(Character(), false, true));  // a menu open before the stage counts for nothing
	CHECK(!character.Step(Character(), true, false));  // the stage done, the menu not opened yet
	CHECK(!character.Step(Character(), true, true));
	CHECK(character.MenuSeen());
	CHECK(!character.Step(Character(), true, true));
	CHECK(character.Step(Character(), true, false));  // closed: there
	CHECK(character.Step(Character(), true, true));   // and from then on
	GatherRules::ArrivalWatch cart;
	CHECK(!cart.Step(Cart(), false, false));
	CHECK(cart.Step(Cart(), true, false));
}

TEST("new game together: a game's run holds each point's scene phase until the server lets it go, says each arrival once, and hears only its own run")
{
	GatherRules::Run run;
	const auto sceneOf = [](const GatherRules::Point& a_point) { return 0x1000u + a_point.id; };
	CHECK(!run.Holds(0x1001, Cart().holdPhase, sceneOf));  // no run: nothing held
	run.Start(7);
	CHECK(run.On() && run.Number() == 7u);
	CHECK(run.Holds(0x1001, Cart().holdPhase, sceneOf));
	CHECK(!run.Holds(0x1001, Cart().holdPhase + 1, sceneOf));  // another phase of the scene runs on
	CHECK(!run.Holds(0x1003, Cart().holdPhase, sceneOf));      // another scene too
	CHECK(run.Holds(0x1002, Character().holdPhase, sceneOf));

	bool stage12 = false, stage75 = false, menu = false;
	const auto shows = [&](const GatherRules::Point& a_point) { return std::pair{ a_point.id == 1 ? stage12 : stage75, a_point.id == 2 && menu }; };
	CHECK(run.Step(shows).empty());
	stage12 = true;
	auto said = run.Step(shows);
	REQUIRE(said.size() == 1u);
	CHECK(said[0].run == 7u && said[0].point == 1 && said[0].waitSeconds == Cart().waitSeconds);
	CHECK(run.Step(shows).empty());  // once
	CHECK(run.Arrived(1) && !run.Released(1));

	run.Heard({ 6, 1, true, { 1, 2 } });  // another run's
	CHECK(!run.Released(1));
	run.Heard({ 7, 1, false, { 1 } });
	CHECK(run.ArrivedCount(1) == 1u && !run.Released(1));
	run.Heard({ 7, 1, true, { 1, 2 } });
	CHECK(run.Released(1) && run.ArrivedCount(1) == 2u);
	CHECK(!run.Holds(0x1001, Cart().holdPhase, sceneOf));
	run.Heard({ 7, 1, false, { 1, 2 } });  // a let-go point stays let go
	CHECK(run.Released(1));

	stage75 = true;
	menu = true;
	CHECK(run.Step(shows).empty());
	menu = false;
	said = run.Step(shows);
	REQUIRE(said.size() == 1u);
	CHECK(said[0].point == 2);
	CHECK(run.Holds(0x1002, Character().holdPhase, sceneOf));  // held until every race menu closed
	run.Heard({ 7, 2, true, { 1, 2 } });
	CHECK(!run.Holds(0x1002, Character().holdPhase, sceneOf));

	run.Clear();
	CHECK(!run.On() && !run.Arrived(1));
	CHECK(run.Step(shows).empty());
}

// ---- seats for every rider ------------------------------------------------------------------------------------------

TEST("seats: a cart's free seats keep clear of its own riders and are each SEAT_GAP apart; 2, 4, 10 and 15 riders each get one, in two carts and extra carts behind")
{
	// Cart 2 of the opening: the driver at the front, four prisoners on the benches (our player among them).
	const auto cart2 = CartShape(2, { { 0, 110, 60 }, { -45, -20, 50 }, { 45, -20, 50 }, { -45, 40, 50 }, { 45, 40, 50 } });
	const auto cart1 = CartShape(1, { { 0, 110, 60 }, { -45, -20, 50 }, { 45, -20, 50 }, { -45, 40, 50 }, { 45, 40, 50 } });
	const auto seats = SeatRules::Seats(cart2);
	CHECK(!seats.empty());
	for (const auto& seat : seats) {
		CHECK(seat.x >= cart2.bounds.min.x + SeatRules::EDGE - 0.01f && seat.x <= cart2.bounds.max.x - SeatRules::EDGE + 0.01f);
		CHECK(seat.y >= cart2.bounds.min.y + SeatRules::EDGE - 0.01f && seat.y <= cart2.bounds.max.y - SeatRules::EDGE + 0.01f);
		CHECK(std::fabs(seat.z - 52.0f) < 0.01f);  // as high as its riders sit (their middle)
		for (const auto& rider : cart2.riders) {
			CHECK(std::fabs(rider.x - seat.x) >= SeatRules::CLEAR || std::fabs(rider.y - seat.y) >= SeatRules::CLEAR);
			CHECK(std::hypot(rider.x - seat.x, rider.y - seat.y) >= SeatRules::RIDER_CLEAR);
		}
		for (const auto& otherSeat : seats) {
			if (&otherSeat != &seat) {
				CHECK(std::hypot(otherSeat.x - seat.x, otherSeat.y - seat.y) >= SeatRules::SEAT_GAP - 0.01f);
			}
		}
	}
	const auto capacity = SeatRules::Capacity({ cart2, cart1 });
	CHECK(capacity >= 2u);  // a seat in each cart at least; the rest ride in extra carts behind
	for (const std::uint32_t count : { 2u, 4u, 10u, 15u }) {  // 15: the friends of a session of Protocol::MAX_PLAYERS
		std::vector<std::uint32_t> riders;
		for (std::uint32_t id = 1; id <= count; ++id) {
			riders.push_back(id);
		}
		const auto plan = SeatRules::Seat({ cart2, cart1 }, riders);
		CHECK(plan.places.size() == count);
		CHECK((plan.convoys == 0u) == (count <= capacity));  // past both carts' seats: extra carts behind
		std::set<std::pair<std::size_t, std::pair<float, float>>> used;
		std::set<std::pair<std::size_t, std::pair<float, float>>> usedInConvoy;
		std::size_t                                               inside = 0;
		for (const auto& place : plan.places) {
			if (!place.vehicle) {
				CHECK(place.convoy < plan.convoys);
				CHECK(usedInConvoy.insert({ place.convoy, { place.spot.x, place.spot.y } }).second);
				continue;
			}
			++inside;
			CHECK(used.insert({ *place.vehicle, { place.spot.x, place.spot.y } }).second);  // no seat twice
		}
		CHECK(inside == (std::min<std::size_t>)(count, capacity));
		// The first cart fills before the second.
		CHECK(plan.places.front().vehicle == 0u);
	}
}

TEST("seats: across from our player first, clear of every sitter, in the bed and not the yoke; the second cart once the first is full")
{
	// The live game's first cart: 178 x 551 (the bed, the yoke and the horse), our player on the back of the left bench,
	// a prisoner beside it, two across, the driver in front. The old pick put every stand-in at (+-20, -238): on our player.
	SeatRules::Vehicle cart{ 1, { { -89, -275, 0 }, { 89, 276, 187 } }, {} };
	const SeatRules::Spot ours{ -45, -200, 50 };
	cart.riders = { ours, { -45, -140, 50 }, { 45, -200, 50 }, { 45, -140, 50 }, { 0, -40, 70 } };
	cart.ours = ours;
	const auto seats = SeatRules::Seats(cart);
	REQUIRE(!seats.empty());
	for (const auto& seat : seats) {
		for (const auto& rider : cart.riders) {
			CHECK(std::hypot(rider.x - seat.x, rider.y - seat.y) >= SeatRules::RIDER_CLEAR);
		}
		CHECK(seat.y >= -200 - SeatRules::SEAT_GAP && seat.y <= -40);  // where the riders sit: not over the horse
	}
	// The first is across the bed from our player (its right side), in the row nearest it.
	CHECK(seats.front().x > 0.0f);
	CHECK(std::fabs(seats.front().y - ours.y) <= std::fabs(seats.back().y - ours.y));
	// The same in every game: each game's own player sits in this same seat, so each plans the same seats.
	auto again = cart;
	CHECK(SeatRules::Seats(again) == seats);
	// Two stand-ins never share a place, nor sit within SEAT_GAP of each other.
	const auto plan = SeatRules::Seat({ cart }, { 2, 3 });
	REQUIRE(plan.places.size() == 2u);
	CHECK(plan.places[0].vehicle && plan.places[1].vehicle);
	CHECK(std::hypot(plan.places[0].spot.x - plan.places[1].spot.x, plan.places[0].spot.y - plan.places[1].spot.y) >= SeatRules::SEAT_GAP - 0.01f);
	// A cart with no free place: the next cart's seats are used.
	SeatRules::Vehicle full{ 1, { { -50, -60, 0 }, { 50, 60, 100 } }, { { -30, -30, 50 }, { 30, -30, 50 }, { -30, 30, 50 }, { 30, 30, 50 } } };
	REQUIRE(SeatRules::Seats(full).empty());
	const auto second = SeatRules::Seat({ full, cart }, { 2 });
	REQUIRE(second.places.size() == 1u);
	CHECK(second.places[0].vehicle == 1u);
}

TEST("seats: no list yet means no seat: nobody is seated while a rider's place is unknown or none is seen, never at a guess")
{
	// The live game: at arrival every rider read at the vehicle's origin (not placed yet), and the old pick seated both
	// stand-ins at (+-20, -238), on our player's own place.
	SeatRules::Vehicle cart{ 1, { { -89, -275, 0 }, { 89, 276, 187 } }, {} };
	CHECK(!SeatRules::Ready(cart));  // no rider seen at all
	auto plan = SeatRules::Seat({ cart }, { 2, 3 });
	CHECK(plan.waiting);
	CHECK(plan.places.empty());
	CHECK(plan.convoys == 0u);
	cart.riders = { { -45, -200, 5 }, { 45, -200, 5 }, { 0, -40, 20 } };
	cart.unknown = 2;  // two more in it whose places are not drawn yet
	CHECK(!SeatRules::Ready(cart));
	plan = SeatRules::Seat({ cart }, { 2, 3 });
	CHECK(plan.waiting && plan.places.empty());
	// One cart ready and the other not: still nobody (the plan is the same in every game only from both lists).
	auto ready = cart;
	ready.unknown = 0;
	CHECK(SeatRules::Ready(ready));
	CHECK(SeatRules::Seat({ ready, cart }, { 2 }).waiting);
	plan = SeatRules::Seat({ ready }, { 2, 3 });
	CHECK(!plan.waiting);
	REQUIRE(plan.places.size() == 2u);
	for (const auto& place : plan.places) {
		CHECK(place.vehicle == 0u);
		CHECK(!(std::fabs(place.spot.y + 238.0f) < 1.0f && std::fabs(std::fabs(place.spot.x) - 20.0f) < 1.0f));  // never the old fallback
		CHECK(!SeatRules::Crowded(ready, place.spot));
	}
	// A stand-in seated before the list existed, on a rider's place, is crowded: placed anew.
	CHECK(SeatRules::Crowded(ready, { -40, -210, 5 }));
	CHECK(SeatRules::Crowded(ready, { -45 + SeatRules::RIDER_CLEAR - 1.0f, -200, 5 }));
	CHECK(!SeatRules::Crowded(ready, { -45 + SeatRules::RIDER_CLEAR + 1.0f, -200 - SeatRules::RIDER_CLEAR, 5 }));
}

TEST("seats: a stand-in stays in our cart until its friend's own ride is over, then is set down clear of every cart")
{
	// Our riders ride: kept. Off, while the friend's cart (out of step) is still on its way: kept. Both over: let off.
	CHECK(SeatRules::KeepsSeat(false, false));
	CHECK(SeatRules::KeepsSeat(false, true));
	CHECK(SeatRules::KeepsSeat(true, false));
	CHECK(!SeatRules::KeepsSeat(true, true));
	// The friend's ride is over once the server has them at the next point (the race menu's).
	GatherRules::Run run;
	run.Start(4);
	CHECK(GatherRules::Run::NextPoint(Cart().id) == Character().id);
	CHECK(GatherRules::Run::NextPoint(Character().id) == 0);
	CHECK(!run.PlayerArrived(Character().id, 3));
	run.Heard({ 4, Character().id, false, { 2, 3 } });
	CHECK(run.PlayerArrived(Character().id, 3));
	CHECK(!run.PlayerArrived(Character().id, 5));
	run.Heard({ 9, Character().id, false, { 5 } });  // another run's word: not ours
	CHECK(!run.PlayerArrived(Character().id, 5));
	// Set down: never inside a cart's bounds (with a gap), anywhere out of them.
	const SeatRules::Bounds cart{ { -89, -275, 0 }, { 89, 276, 187 } };
	CHECK(!SeatRules::ClearOf(cart, { 0, -238, 0 }));                 // in the back of the cart (the stuck wheel)
	CHECK(!SeatRules::ClearOf(cart, { 89 + 10, 0, 0 }));             // against its side
	CHECK(SeatRules::ClearOf(cart, { 89 + SeatRules::SEAT_GAP + 1, 0, 0 }));
	CHECK(SeatRules::ClearOf(cart, { 0, -275 - SeatRules::SEAT_GAP - 1, 0 }));
}

TEST("seats: every game plans the same seats for the same riders, whatever order it lists them in; its own player is left out of it")
{
	const auto cart = CartShape(2, { { 0, 110, 60 } });
	const auto a = SeatRules::Seat({ cart }, { 9, 3, 7, 1, 3, 0 });
	const auto b = SeatRules::Seat({ cart }, { 1, 7, 9, 3 });
	CHECK(a.places == b.places);
	REQUIRE(a.places.size() == 4u);
	CHECK(a.places[0].rider == 1u && a.places[3].rider == 9u);
	// Game 3 seats everyone but its player: the others sit where they do in every game.
	const auto here = SeatRules::Seat({ cart }, { 1, 7, 9 });
	for (const auto& place : here.places) {
		REQUIRE(a.Of(place.rider));
	}
	CHECK(here.Of(1)->spot == a.Of(1)->spot);  // the first rider's seat is the same either way
	CHECK(!here.Of(3));
}

TEST("seats: riders past every seat go to extra vehicles behind, shaped as the first; with no vehicle nobody is seated")
{
	// A narrow carriage: one lane, three rows (as a fast-travel carriage's bench).
	const SeatRules::Vehicle carriage{ 5, { { -30, -80, 0 }, { 30, 80, 100 } }, { { 0, 60, 50 } } };
	const auto capacity = SeatRules::Capacity({ carriage });
	CHECK(capacity >= 1u);
	std::vector<std::uint32_t> riders;
	for (std::uint32_t id = 1; id <= 10; ++id) {
		riders.push_back(id);
	}
	const auto plan = SeatRules::Seat({ carriage }, riders, SeatRules::Spot{ 0, 60, 50 });
	CHECK(plan.places.size() == 10u);
	std::size_t inside = 0;
	for (const auto& place : plan.places) {
		inside += place.vehicle ? 1 : 0;
	}
	CHECK(inside == capacity);
	CHECK(plan.convoys >= 1u);
	CHECK(!plan.places.back().vehicle);
	CHECK(SeatRules::Seat({}, riders).places.empty());
	// The convoy stands behind the first vehicle, a length and two gaps apart each.
	CHECK(SeatRules::ConvoyPlace(carriage.bounds, 0).y == -(160 + 2 * SeatRules::SEAT_GAP));
	CHECK(SeatRules::ConvoyPlace(carriage.bounds, 1).y == -2 * (160 + 2 * SeatRules::SEAT_GAP));
}

TEST("seats: a seat in a vehicle's frame goes to the world by its heading the game's way (y ahead is (sin, cos)) and back")
{
	const SeatRules::Spot origin{ 1000, -500, 200 };
	const float           quarter = 1.5707964f;
	const auto            ahead = SeatRules::ToWorld({ 0, 100, 10 }, origin, quarter);  // facing east
	CHECK(std::fabs(ahead.x - 1100) < 0.01f && std::fabs(ahead.y + 500) < 0.01f && std::fabs(ahead.z - 210) < 0.01f);
	const auto right = SeatRules::ToWorld({ 100, 0, 0 }, origin, quarter);  // its right is south
	CHECK(std::fabs(right.x - 1000) < 0.01f && std::fabs(right.y + 600) < 0.01f);
	for (const float heading : { 0.0f, 0.7f, 2.5f, -1.2f }) {
		const SeatRules::Spot local{ 33, -71, 12 };
		const auto            back = SeatRules::ToLocal(SeatRules::ToWorld(local, origin, heading), origin, heading);
		CHECK(std::fabs(back.x - local.x) < 0.01f && std::fabs(back.y - local.y) < 0.01f && std::fabs(back.z - local.z) < 0.01f);
	}
}

// ---- the menu --------------------------------------------------------------------------------------------------------

TEST("menu: a new game together is offered at the main menu; its room lists everyone, the host starts once all are ready, a friend says ready")
{
	using MenuModel::Command;
	using MenuModel::Model;
	MenuModel::World world;  // at the main menu: no world
	Model            model;
	const auto       has = [](const MenuModel::View& a_view, std::string_view a_id) {
        return std::ranges::find(a_view.rows, a_id, &MenuModel::Row::id) != a_view.rows.end();
	};
	const auto row = [](const MenuModel::View& a_view, std::string_view a_id) { return *std::ranges::find(a_view.rows, a_id, &MenuModel::Row::id); };
	auto view = model.Show(world);
	REQUIRE(has(view, "together"));
	CHECK(row(view, "together").enabled);
	CHECK(!has(model.Show(MenuModel::World{ .inWorld = true }), "together"));  // in a world: hosting it is

	const auto together = Select(model, world, "together");
	REQUIRE(together);
	CHECK(together->kind == Command::Kind::kTogether);
	CHECK(model.At() == MenuModel::Page::kRoom);

	// The host, with a friend not ready: start is there but off.
	world.role = MenuModel::Role::kHost;
	world.welcomed = true;
	world.room = { .open = true, .started = false, .canStart = false, .members = { { "Host", false, true, true }, { "Friend", false, false, false } } };
	view = model.Show(world);
	CHECK(has(view, "member:0") && has(view, "member:1"));
	CHECK(row(view, "member:1").value == Text::Get("value.waiting"));
	CHECK(row(view, "member:0").value == Text::Get("value.host"));
	CHECK(!row(view, "start").enabled);
	CHECK(!has(view, "ready"));
	world.room.canStart = true;
	world.room.members[1].ready = true;
	view = model.Show(world);
	CHECK(row(view, "start").enabled);
	CHECK(row(view, "member:1").value == Text::Get("value.ready"));
	const auto start = Select(model, world, "start");
	REQUIRE(start);
	CHECK(start->kind == Command::Kind::kStartTogether);

	// A friend in the room: ready, and not ready again; no start.
	Model friendModel;
	MenuModel::World friendWorld{ .role = MenuModel::Role::kFriend, .welcomed = true };
	friendWorld.room = { .open = true, .started = false, .canStart = false, .members = { { "Host", false, true, false }, { "Friend", false, false, true } } };
	REQUIRE(has(friendModel.Show(friendWorld), "room"));
	(void)Select(friendModel, friendWorld, "room");
	CHECK(friendModel.At() == MenuModel::Page::kRoom);
	view = friendModel.Show(friendWorld);
	CHECK(has(view, "ready") && !has(view, "start"));
	const auto ready = Select(friendModel, friendWorld, "ready");
	REQUIRE(ready);
	CHECK(ready->kind == Command::Kind::kReady && ready->value == "true");
	friendWorld.room.members[1].ready = true;
	const auto unready = Select(friendModel, friendWorld, "ready");
	REQUIRE(unready);
	CHECK(unready->value == "false");
	// Started: nothing to press but back.
	friendWorld.room.started = true;
	view = friendModel.Show(friendWorld);
	CHECK(!has(view, "ready") && !has(view, "start") && has(view, "back"));
	CHECK(view.body == Text::Get("menu.room.started"));
}
