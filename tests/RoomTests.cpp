#include "Test.h"

#include "RoomBook.h"
#include "ServerFixture.h"
#include "game/MenuModel.h"
#include "game/RoomRules.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

// Start new with friends (docs/DESIGN.md, "Start new with friends"): the waiting room as the server keeps it
// (common/RoomBook.h, common/Server.cpp), its messages (common/Protocol.h), what our own player asked of it
// (src/game/RoomRules.h) and the menu's room page (src/game/MenuModel.h). What becomes of a game in its own opening is in
// ApartTests.cpp. What starts the game itself (src/game/NewGame.cpp) is tested in a game: tools/fastlane/startnew.lane.

namespace
{
	using MT = Protocol::MessageType;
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
		CHECK((book.Word(1, { true, false }, true)));
		return book;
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
}

// ---- the messages ----------------------------------------------------------------------------------------------------

TEST("new game together: the room's words come back as they went, and nothing cut or longer is read")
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
}

// ---- the room --------------------------------------------------------------------------------------------------------

TEST("new game together: the host opens the room; it starts once every other player is ready, for 2, 4, 10 and 16 players")
{
	for (const std::uint32_t count : { 2u, 4u, 10u, 16u }) {
		auto book = OpenRoom(count);
		CHECK(!book.CanStart());
		CHECK(!book.Start(true));
		for (std::uint32_t id = 2; id < count; ++id) {
			CHECK((book.Word(id, { false, true }, false)));
		}
		CHECK(!book.CanStart());  // the last one is not ready yet
		CHECK((book.Word(count, { false, true }, false)));
		CHECK(book.CanStart());
		CHECK(!book.Start(false));  // a friend can't start it
		const auto run = book.Start(true);
		REQUIRE(run);
		CHECK(*run == 1u);
		const auto room = book.Room();
		CHECK(room.started && !room.open && room.run == 1u && room.members.size() == count);
		CHECK(!book.Start(true));  // once
		// Its members in id order, the host marked.
		for (std::size_t i = 0; i < room.members.size(); ++i) {
			CHECK(room.members[i].playerId == i + 1);
			CHECK(room.members[i].host == (i == 0));
		}
	}
}

TEST("new game together: only the host opens and closes the room; closing takes every ready back; opened again after a start it is a new room")
{
	RoomBook::Book book;
	book.Joined(1, "Host", true);
	book.Joined(2, "Friend", false);
	CHECK(!book.Known());
	CHECK((!book.Word(2, { true, true }, false)));  // a friend opens nothing, and is not ready in a closed room
	CHECK(!book.Room().open);
	CHECK((!book.Word(9, { true, false }, true)));  // nobody we know
	CHECK((book.Word(1, { true, false }, true)));
	CHECK((book.Word(2, { false, true }, false)));
	CHECK(book.CanStart());
	CHECK((book.Word(1, { false, false }, true)));  // closed
	CHECK(!book.Known());
	CHECK(!book.Room().members[1].ready);
	CHECK((book.Word(1, { true, false }, true)));
	CHECK(!book.CanStart());
	CHECK((book.Word(2, { false, true }, false)));
	REQUIRE(book.Start(true));
	CHECK(book.Known());  // a joiner hears that it started
	CHECK((!book.Word(2, { false, true }, false)));
	CHECK((!book.Word(1, { false, false }, true)));
	CHECK(book.Room().started);
	CHECK((book.Word(1, { true, false }, true)));  // another one
	CHECK(book.Room().open && !book.Room().started && book.Room().run == 0);
	CHECK(!book.CanStart());  // everyone says ready again
	CHECK((book.Word(2, { false, true }, false)));
	const auto second = book.Start(true);
	REQUIRE(second);
	CHECK(*second == 2u);
	// A host alone may start: nobody to wait for.
	auto alone = OpenRoom(1);
	CHECK(alone.CanStart());
}

TEST("new game together: a player who is not ready leaves and the rest may start; the host gone shuts the room; a joiner holds the start until ready")
{
	auto book = OpenRoom(3);
	CHECK((book.Word(2, { false, true }, false)));
	CHECK(!book.CanStart());
	book.Left(3);
	CHECK(book.CanStart());
	book.Joined(4, "P4", false);
	CHECK(!book.CanStart());
	book.Left(1);
	CHECK(!book.Known());
	CHECK(!book.Room().members[0].ready);
}

// ---- our side --------------------------------------------------------------------------------------------------------

TEST("new game together: our game says its word when it changes, only at the main menu; a room shut takes back what was asked for")
{
	RoomRules::Wants wants;
	CHECK(!wants.Say(true));
	wants.Ready(true);
	CHECK((wants.Say(true) == Protocol::RoomWord{ false, true }));
	CHECK(!wants.Say(true));  // once
	CHECK((wants.Say(false) == Protocol::RoomWord{ false, false }));  // a save loads: no longer
	wants.Ready(true);
	CHECK(!wants.Say(false));  // in a world: not ready, and nothing new to say
	CHECK(!wants.Say(true));   // ... nor remembered
	wants.Ready(true);
	CHECK(wants.Say(true));
	wants.Heard({ .open = true }, true);
	CHECK(!wants.Say(true));
	wants.Heard({ .open = false, .started = true }, false);
	CHECK(!wants.Say(true));  // started: nothing to take back by a word of ours
	wants.Heard({ .open = true }, false);
	wants.Ready(true);
	CHECK((wants.Say(true) == Protocol::RoomWord{ false, true }));  // another room: said again

	RoomRules::Wants host;
	host.Open();
	CHECK((host.Say(true) == Protocol::RoomWord{ true, false }));
	host.Heard({ .open = true }, false);
	CHECK(!host.Say(true));
	CHECK((host.Say(false) == Protocol::RoomWord{ false, false }));  // the host loads a save: the room closes
}

TEST("new game together: a friend whose host is gone is told what becomes of their game and what to do")
{
	CHECK(RoomRules::LostKey(true, false) == "notice.lost_opening");
	CHECK(RoomRules::LostKey(true, true) == "notice.lost_opening");
	CHECK(RoomRules::LostKey(false, true) == "notice.lost_room");
	CHECK(RoomRules::LostKey(false, false) == "notice.lost");
	for (const auto key : { "notice.lost_opening", "notice.lost_room" }) {
		CHECK((Text::Format(key, { { "join", Text::Get("menu.join") } }).find(Text::Get("menu.join")) != std::string::npos));
	}
}

TEST("new game together: a room that started offers a new game of one's own at the main menu alone, once")
{
	CHECK(RoomRules::MayBegin(true, true, false));
	CHECK(!RoomRules::MayBegin(false, true, false));
	CHECK(!RoomRules::MayBegin(true, false, false));
	CHECK(!RoomRules::MayBegin(true, true, true));
}

// ---- the server ------------------------------------------------------------------------------------------------------

TEST("new game together server: the room heard by everyone, started by the host's word once all are ready; one who joins after hears that it started")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto host = f.Join(1, Fixture::MakeHello("Host", 0x4057));
	REQUIRE(host);
	REQUIRE(host->hostId == host->playerId);
	REQUIRE(f.Join(2, Fixture::MakeHello("Friend", 0x2222)));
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
	for (const PeerId peer : { 1u, 2u }) {
		const auto packet = f.fake->WaitFor(peer, Fixture::Type(MT::kRoomStart));
		REQUIRE(packet);
		CHECK(Protocol::DecodeRoomStart(*packet) == Protocol::RoomStart{ 1 });
	}
	CHECK(f.LoggedSoon("started a new game together (run 1, 2 player(s))"));
	// A third comes after: the room as it is, started, and themselves in it; no start of theirs is forced.
	REQUIRE(f.Join(3, Fixture::MakeHello("Late", 0x3333)));
	const auto late = Room(3);
	REQUIRE(late);
	CHECK(late->started && !late->open && late->members.size() == 3u);
	CHECK(!f.fake->WaitFor(3, Fixture::Type(MT::kRoomStart), 300ms));
}

TEST("new game together server: a character made after joining gives its player their name, in the room and to who joins later, in the opening too")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	const auto bo = f.Join(2, Fixture::MakeHello("SteamUser", 0x2222));
	REQUIRE(bo);
	f.fake->Deliver(1, Protocol::Encode(Protocol::RoomWord{ true, false }));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kRoom)));
	f.fake->Deliver(2, Protocol::Encode(Protocol::Apart{ 0, true, 1 }));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kApart)));

	const auto Named = [&](PeerId a_peer) -> std::optional<Protocol::PlayerJoined> {
		const auto packet = f.fake->WaitFor(a_peer, Fixture::Type(MT::kName), 300ms);
		return packet ? Protocol::DecodePlayerJoined(*packet) : std::nullopt;
	};
	f.fake->Deliver(2, Protocol::EncodeName({ 99, "Ly<b>dia" }));  // whoever it says it is, it is the sender's
	const auto heard = Named(1);
	REQUIRE(heard);
	CHECK(heard->playerId == bo->playerId && heard->name == "Lybdia");
	const auto room = f.fake->WaitFor(1, Fixture::Type(MT::kRoom));
	REQUIRE(room);
	CHECK(Protocol::DecodeRoom(*room)->members[1].name == "Lybdia");
	// The same again is no news.
	f.fake->Deliver(2, Protocol::EncodeName({ 0, "Lybdia" }));
	CHECK(!Named(1));
	// One who joins later hears the new name.
	REQUIRE(f.Join(3, Fixture::MakeHello("Late", 0x3333)));
	std::vector<std::string> names;
	while (const auto packet = f.fake->WaitFor(3, Fixture::Type(MT::kPlayerJoined), 300ms)) {
		names.push_back(Protocol::DecodePlayerJoined(*packet)->name);
	}
	CHECK(std::ranges::find(names, "Lybdia") != names.end());
	CHECK(std::ranges::find(names, "SteamUser") == names.end());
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
	CHECK((!has(model.Show(MenuModel::World{ .inWorld = true }), "together")));  // in a world: hosting it is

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
	// Who may come in: the host's invite and password are here too, a friend's page has neither.
	CHECK(has(view, "invite") && has(view, "set:sPassword"));
	(void)Select(model, world, "set:sPassword");
	REQUIRE(model.Typing());
	model.Type("sweetroll");
	const auto password = model.Press(MenuModel::Key::kSelect, world);
	REQUIRE(password);
	CHECK(password->kind == Command::Kind::kWrite && password->key == "sPassword" && password->value == "sweetroll");
	CHECK(model.At() == MenuModel::Page::kRoom);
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
	CHECK(has(view, "ready") && !has(view, "start") && !has(view, "invite") && !has(view, "set:sPassword"));
	const auto ready = Select(friendModel, friendWorld, "ready");
	REQUIRE(ready);
	CHECK(ready->kind == Command::Kind::kReady && ready->value == "true");
	CHECK(view.body == Text::Get("menu.room.body") + "\n" + Text::Get("menu.room.intro") + "\n" + Text::Get("menu.room.sound"));  // what friends see of each other before they meet
	friendWorld.room.members[1].ready = true;
	const auto unready = Select(friendModel, friendWorld, "ready");
	REQUIRE(unready);
	CHECK(unready->value == "false");
	// Started without a new game of ours to begin: nothing to press but back.
	friendWorld.room.open = false;
	friendWorld.room.started = true;
	view = friendModel.Show(friendWorld);
	CHECK(!has(view, "ready") && !has(view, "start") && !has(view, "begin") && has(view, "back"));
	CHECK(view.body == Text::Get("menu.room.started") + "\n" + Text::Get("menu.room.intro"));

	// One who came after the start, at the main menu: their own new game, from the room's page.
	Model late;
	friendWorld.room.canBegin = true;
	REQUIRE(has(late.Show(friendWorld), "room"));
	(void)Select(late, friendWorld, "room");
	CHECK(late.Show(friendWorld).body.ends_with(Text::Get("menu.room.sound")));  // their own start is still before them
	const auto begin = Select(late, friendWorld, "begin");
	REQUIRE(begin);
	CHECK(begin->kind == Command::Kind::kBegin);
	friendWorld.inWorld = true;
	Model inWorld;
	CHECK(!has(inWorld.Show(friendWorld), "room"));
	// One who comes from a loaded save while the room is open is told how to get to it.
	friendWorld.room = { .open = true };
	REQUIRE(has(inWorld.Show(friendWorld), "room"));
	CHECK(!row(inWorld.Show(friendWorld), "room").enabled);
	// The host may open another room once back at the main menu.
	MenuModel::World again{ .role = MenuModel::Role::kHost, .welcomed = true };
	again.room.started = true;
	Model hostModel;
	CHECK(has(hostModel.Show(again), "together"));
	again.room.open = true;
	CHECK(!has(hostModel.Show(again), "together") && has(hostModel.Show(again), "room"));
}

TEST("menu: a player in their own opening is told so and asks nobody to come; the others see who is still in theirs")
{
	MenuModel::World world{ .role = MenuModel::Role::kFriend, .welcomed = true, .others = { { .id = 1, .name = "Ada" }, { .id = 3, .name = "Bo" } }, .inWorld = true };
	MenuModel::Model model;
	const auto       bring = [&] {
		const auto view = model.Show(world);
		return *std::ranges::find(view.rows, "bring", &MenuModel::Row::id);
	};
	CHECK(bring().enabled);
	world.opening = "Bo";
	CHECK(bring().enabled);
	CHECK((model.Show(world).body.find(Text::Format("apart.still", { { "names", "Bo" } })) != std::string::npos));
	CHECK(model.Show(world).body.find(Text::Get("menu.apart")) == std::string::npos);
	world.apart = true;
	CHECK(!bring().enabled);
	CHECK(model.Show(world).body.find(Text::Get("menu.apart")) != std::string::npos);
}
