#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "SourceTree.h"
#include "game/PingRules.h"

#include <chrono>
#include <limits>
#include <regex>
#include <thread>
#include <vector>

// Pings and shared waypoints (docs/DESIGN.md, "Pings and shared waypoints"): both on the wire and through the server,
// their forms between two load orders, and the rules free of the game (src/game/PingRules.h).

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Kind = Protocol::PingKind;
	using PingRules::Vec;

	constexpr std::uint32_t TAMRIEL = 0x0000003C;
	constexpr std::uint32_t BREEZEHOME = 0x000165A3;
	constexpr auto          START = PingRules::Clock::time_point{} + 100s;

	Protocol::Ping Spot(float a_x, float a_y, float a_z = 0.0f)
	{
		return { .worldspace = TAMRIEL, .x = a_x, .y = a_y, .z = a_z };
	}

	Protocol::Waypoint Point(float a_x, float a_y, std::uint32_t a_world = TAMRIEL)
	{
		return { .worldspace = a_world, .x = a_x, .y = a_y };
	}

	// What the server sent a_peer of one type, read, with whether each went reliably.
	template <class T, class F>
	std::vector<std::pair<T, bool>> SentOf(Fixture& a_fixture, PeerId a_peer, MT a_type, F a_decode)
	{
		std::vector<std::pair<T, bool>> out;
		for (const auto& sent : a_fixture.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == a_type) {
				if (const auto msg = a_decode(sent.data)) {
					out.emplace_back(*msg, sent.reliable);
				}
			}
		}
		return out;
	}
	auto Pings(Fixture& a_fixture, PeerId a_peer) { return SentOf<Protocol::Ping>(a_fixture, a_peer, MT::kPing, Protocol::DecodePing); }
	auto Points(Fixture& a_fixture, PeerId a_peer) { return SentOf<Protocol::Waypoint>(a_fixture, a_peer, MT::kWaypoint, Protocol::DecodeWaypoint); }

	void JoinTwo(Fixture& a_fixture)
	{
		REQUIRE(a_fixture.Join(1, Fixture::MakeHello("Ada")));
		REQUIRE(a_fixture.Join(2, Fixture::MakeHello("Bo")));
		REQUIRE(a_fixture.fake->Settle());
		for (const PeerId peer : { 1u, 2u }) {
			(void)a_fixture.fake->Take(peer);
		}
	}

	// The guest has no Mine.esp.
	FormIds::Mapper GuestEdge()
	{
		const auto host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Mine.esp", "Shared.esp" }, {});
		const auto guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Shared.esp" }, {});
		std::vector<std::string> session;
		FormIds::Extend(session, host);
		FormIds::Extend(session, guest);
		return FormIds::Mapper(guest, session);
	}

	template <class T, class F>
	T AtGuest(const T& a_msg, F a_decode)
	{
		const auto translated = FormTranslate::Translate(GuestEdge(), FormTranslate::Way::kToLocal, Protocol::Encode(a_msg));
		REQUIRE(translated.kind == FormTranslate::Result::Kind::kChanged);
		const auto in = a_decode(translated.packet);
		REQUIRE(in);
		return *in;
	}
}

TEST("pings: protocol 49 has them as message 205 and waypoints as 206, both with forms")
{
	static_assert(Protocol::VERSION >= 49);
	static_assert(static_cast<int>(MT::kPing) == 205);
	static_assert(static_cast<int>(MT::kWaypoint) == 206);
	CHECK(FormTranslate::CarriesForms(MT::kPing));
	CHECK(FormTranslate::CarriesForms(MT::kWaypoint));
}

TEST("pings: a ping goes and comes back as it was; one that does not hold is not read")
{
	auto ping = Spot(100, -200, 30);
	ping.playerId = 2;
	CHECK(Protocol::DecodePing(Protocol::Encode(ping)) == std::optional{ ping });
	auto thing = ping;
	thing.kind = Kind::kThing;
	thing.target = 0x13A73;
	CHECK(Protocol::DecodePing(Protocol::Encode(thing)) == std::optional{ thing });
	auto nowhere = ping;
	nowhere.worldspace = 0;
	CHECK(Protocol::DecodePing(Protocol::Encode(nowhere)));  // somewhere the reader lacks: still told

	const auto refused = [](Protocol::Ping a_ping) { return !Protocol::DecodePing(Protocol::Encode(a_ping)); };
	auto       bad = ping;
	bad.target = 0x13A73;  // a spot is of nothing
	CHECK(refused(bad));
	bad = thing;
	bad.target = 0;
	CHECK(refused(bad));
	bad = thing;
	bad.kind = static_cast<Kind>(3);
	CHECK(refused(bad));
	bad = ping;
	bad.cell = BREEZEHOME;  // in two places
	CHECK(refused(bad));
	for (const float v : { std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), 1e9f }) {
		for (float Protocol::Ping::*axis : { &Protocol::Ping::x, &Protocol::Ping::y, &Protocol::Ping::z }) {
			bad = ping;
			bad.*axis = v;
			CHECK(refused(bad));
		}
	}
	auto cut = Protocol::Encode(ping);
	cut.pop_back();
	CHECK(!Protocol::DecodePing(cut));
	auto longer = Protocol::Encode(ping);
	longer.push_back(0);
	CHECK(!Protocol::DecodePing(longer));
}

TEST("waypoints: one goes and comes back as it was, so does none; one that does not hold is not read")
{
	auto point = Point(100, -200);
	point.playerId = 2;
	point.z = 5;
	CHECK(Protocol::DecodeWaypoint(Protocol::Encode(point)) == std::optional{ point });
	const Protocol::Waypoint none{ .playerId = 2 };
	CHECK(Protocol::DecodeWaypoint(Protocol::Encode(none)) == std::optional{ none });

	CHECK(!Protocol::DecodeWaypoint(Protocol::Encode(Point(1, 0, 0))));  // a spot in no worldspace
	for (const float v : { std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), 1e9f }) {
		for (float Protocol::Waypoint::*axis : { &Protocol::Waypoint::x, &Protocol::Waypoint::y, &Protocol::Waypoint::z }) {
			auto bad = point;
			bad.*axis = v;
			CHECK(!Protocol::DecodeWaypoint(Protocol::Encode(bad)));
		}
	}
	auto cut = Protocol::Encode(point);
	cut.pop_back();
	CHECK(!Protocol::DecodeWaypoint(cut));
	auto longer = Protocol::Encode(point);
	longer.push_back(0);
	CHECK(!Protocol::DecodeWaypoint(longer));
}

TEST("pings: what one names and where it is reach the other game as its own IDs; what it lacks is a spot, or nowhere")
{
	Protocol::Ping ping{ .playerId = 1, .kind = Kind::kThing, .target = 0x02000900, .worldspace = 0x02000901, .x = 1, .y = 2, .z = 3 };
	auto           in = AtGuest(ping, Protocol::DecodePing);
	CHECK(in.kind == Kind::kThing);
	CHECK(in.target == 0x01000900u);
	CHECK(in.worldspace == 0x01000901u);

	auto inside = ping;
	inside.worldspace = 0;
	inside.cell = 0x02000902;
	CHECK(AtGuest(inside, Protocol::DecodePing).cell == 0x01000902u);

	ping.target = 0x01000900;  // Mine.esp's
	in = AtGuest(ping, Protocol::DecodePing);
	CHECK(in.kind == Kind::kSpot);
	CHECK(in.target == 0u);
	CHECK(in.x == 1.0f && in.worldspace == 0x01000901u);

	inside.cell = 0x01000902;
	in = AtGuest(inside, Protocol::DecodePing);
	CHECK(in.cell == 0u && in.worldspace == 0u);

	// A player's number is no form, even one that reads as Mine.esp's.
	const Protocol::Ping player{ .playerId = 1, .kind = Kind::kPlayer, .target = 0x01000002, .worldspace = 0x02000901 };
	in = AtGuest(player, Protocol::DecodePing);
	CHECK(in.kind == Kind::kPlayer);
	CHECK(in.target == 0x01000002u);
}

TEST("waypoints: the worldspace reaches the other game as its own; in one it lacks there is no waypoint")
{
	auto point = Point(1, 2, 0x02000901);
	point.playerId = 3;
	CHECK(AtGuest(point, Protocol::DecodeWaypoint).worldspace == 0x01000901u);
	point.worldspace = 0x01000901;
	CHECK(AtGuest(point, Protocol::DecodeWaypoint) == Protocol::Waypoint{ .playerId = 3 });
}

TEST("server: a ping goes to the others with the player named, reliably, not back and not to who joins later")
{
	Fixture f;
	JoinTwo(f);
	auto ping = Spot(1, 2);
	ping.playerId = 7;  // a game's word on who pings is not taken
	f.fake->Deliver(2, Protocol::Encode(ping));
	REQUIRE(f.fake->Settle());
	const auto toAda = Pings(f, 1);
	REQUIRE(toAda.size() == 1);
	CHECK(toAda[0].second);
	CHECK(toAda[0].first.playerId == 2u);
	CHECK(toAda[0].first.x == 1.0f);
	CHECK(Pings(f, 2).empty());

	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	CHECK(Pings(f, 3).empty());
}

TEST("server: a ping that is nowhere or does not hold goes to nobody")
{
	Fixture f;
	JoinTwo(f);
	auto nowhere = Spot(1, 2);
	nowhere.worldspace = 0;
	f.fake->Deliver(2, Protocol::Encode(nowhere));
	f.fake->Deliver(2, Protocol::Encode(Spot(std::numeric_limits<float>::infinity(), 2)));
	f.fake->Deliver(2, Protocol::Encode(Spot(9, 9)));  // and the server still hears that player
	REQUIRE(f.fake->Settle());
	const auto sent = Pings(f, 1);
	REQUIRE(sent.size() == 1);
	CHECK(sent[0].first.x == 9.0f);
}

TEST("server: a flood of pings is cut to the burst, and said once; another player's pings still go")
{
	Fixture f;
	JoinTwo(f);
	for (int i = 0; i < 30; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Spot(static_cast<float>(i), 0)));
	}
	REQUIRE(f.fake->Settle());
	const auto flood = Pings(f, 1);
	CHECK(flood.size() >= static_cast<std::size_t>(Protocol::PING_BURST));
	CHECK(flood.size() <= static_cast<std::size_t>(Protocol::PING_BURST) + 3);  // a slow machine may earn some more
	CHECK(f.LoggedSoon("player 2 pings faster"));
	const auto lines = f.LogLines();
	CHECK(std::ranges::count_if(lines, [](const auto& a_line) { return a_line.find("pings faster") != std::string::npos; }) == 1);
	f.fake->Deliver(1, Protocol::Encode(Spot(5, 5)));
	REQUIRE(f.fake->Settle());
	CHECK(Pings(f, 2).size() == 1u);
}

TEST("server: a waypoint goes to the others, the same again does not, and its removal does, once")
{
	Fixture f;
	JoinTwo(f);
	f.fake->Deliver(2, Protocol::Encode(Protocol::Waypoint{}));  // none from who had none is no news
	REQUIRE(f.fake->Settle());
	CHECK(Points(f, 1).empty());
	auto point = Point(10, 20);
	point.playerId = 7;
	f.fake->Deliver(2, Protocol::Encode(point));
	f.fake->Deliver(2, Protocol::Encode(point));
	REQUIRE(f.fake->Settle());
	auto toAda = Points(f, 1);
	REQUIRE(toAda.size() == 1);
	CHECK(toAda[0].second);
	CHECK(toAda[0].first.playerId == 2u);
	CHECK(toAda[0].first.x == 10.0f);
	CHECK(Points(f, 2).empty());

	f.fake->Deliver(2, Protocol::Encode(Protocol::Waypoint{}));
	f.fake->Deliver(2, Protocol::Encode(Protocol::Waypoint{}));
	REQUIRE(f.fake->Settle());
	toAda = Points(f, 1);
	REQUIRE(toAda.size() == 1);
	CHECK(toAda[0].first == Protocol::Waypoint{ .playerId = 2 });
}

TEST("server: who joins later gets each waypoint there is now, and none of a player who removed theirs or left")
{
	Fixture f;
	JoinTwo(f);
	f.fake->Deliver(1, Protocol::Encode(Point(1, 1)));
	f.fake->Deliver(1, Protocol::Encode(Point(2, 2)));
	f.fake->Deliver(2, Protocol::Encode(Point(3, 3)));
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	auto toCy = Points(f, 3);
	REQUIRE(toCy.size() == 2);
	std::ranges::sort(toCy, {}, [](const auto& a_sent) { return a_sent.first.playerId; });
	CHECK(toCy[0].first.playerId == 1u && toCy[0].first.x == 2.0f);
	CHECK(toCy[1].first.playerId == 2u && toCy[1].first.x == 3.0f);

	f.fake->Deliver(1, Protocol::Encode(Protocol::Waypoint{}));
	f.fake->Disconnect(2);
	REQUIRE(f.fake->Settle());
	REQUIRE(f.Join(4, Fixture::MakeHello("Di")));
	REQUIRE(f.fake->Settle());
	CHECK(Points(f, 4).empty());
}

TEST("server: a player in their own opening has no waypoint in the world and hears of none; back, they get the others' and their own counts as new")
{
	Fixture f;
	JoinTwo(f);
	const auto apart = [&](bool a_on, std::uint32_t a_turn) { f.fake->Deliver(2, Protocol::Encode(Protocol::Apart{ 0, a_on, a_turn })); };
	f.fake->Deliver(1, Protocol::Encode(Point(1, 1)));
	f.fake->Deliver(2, Protocol::Encode(Point(3, 3)));
	REQUIRE(f.fake->Settle());
	apart(true, 1);
	REQUIRE(f.fake->Settle());
	(void)f.fake->TakeSent(1);
	(void)f.fake->TakeSent(2);

	f.fake->Deliver(2, Protocol::Encode(Point(4, 4)));  // the opening's own map
	f.fake->Deliver(2, Protocol::Encode(Spot(4, 4)));
	f.fake->Deliver(1, Protocol::Encode(Point(2, 2)));
	f.fake->Deliver(1, Protocol::Encode(Spot(2, 2)));
	REQUIRE(f.fake->Settle());
	const auto marks = [&](PeerId a_peer) {
		return std::ranges::count_if(f.fake->TakeSent(a_peer), [](const auto& a_sent) {
			const auto type = Protocol::PeekType(a_sent.data);
			return type == MT::kPing || type == MT::kWaypoint;
		});
	};
	CHECK(marks(1) == 0);
	CHECK(marks(2) == 0);
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto toCy = Points(f, 3);
	REQUIRE(toCy.size() == 1);
	CHECK(toCy[0].first.playerId == 1u);

	apart(false, 2);
	REQUIRE(f.fake->Settle());
	const auto toBo = Points(f, 2);
	REQUIRE(toBo.size() == 1);
	CHECK(toBo[0].first.playerId == 1u && toBo[0].first.x == 2.0f);
	(void)f.fake->TakeSent(1);
	f.fake->Deliver(2, Protocol::Encode(Point(3, 3)));  // where it was before: the others dropped it as their player went
	REQUIRE(f.fake->Settle());
	const auto toAda = Points(f, 1);
	REQUIRE(toAda.size() == 1);
	CHECK(toAda[0].first.playerId == 2u && toAda[0].first.x == 3.0f);
}

TEST("server: a waypoint moved past the budget is owed: the newest reaches the others, not each step")
{
	Fixture f;
	JoinTwo(f);
	for (int i = 1; i <= 30; ++i) {
		f.fake->Deliver(2, Protocol::Encode(Point(static_cast<float>(i), 0)));
	}
	std::vector<std::pair<Protocol::Waypoint, bool>> all;
	const auto                                       until = std::chrono::steady_clock::now() + 20s;
	while (std::chrono::steady_clock::now() < until && (all.empty() || all.back().first.x != 30.0f)) {
		for (auto& sent : Points(f, 1)) {
			all.push_back(sent);
		}
		std::this_thread::sleep_for(20ms);
	}
	REQUIRE(!all.empty());
	CHECK(all.back().first.x == 30.0f);
	CHECK(all.size() < 15u);
}

TEST("pings: the key counts in the world with nothing up that has the keys")
{
	PingRules::Moment now;
	CHECK(!PingRules::KeyCounts(now));
	now.inWorld = true;
	CHECK(!PingRules::KeyCounts(now));  // a conversation or a crafting station has the keys, and stops nothing
	now.gameplay = true;
	CHECK(PingRules::KeyCounts(now));
	now.inWorld = false;
	CHECK(!PingRules::KeyCounts(now));
	now.inWorld = true;
	for (bool PingRules::Moment::*up : { &PingRules::Moment::paused, &PingRules::Moment::textField, &PingRules::Moment::ownMenu, &PingRules::Moment::modal,
			 &PingRules::Moment::loading }) {
		auto busy = now;
		busy.*up = true;
		CHECK(!PingRules::KeyCounts(busy));
	}
}

TEST("pings: one of ours a second, a press sooner let go")
{
	PingRules::Limiter limiter;
	CHECK(limiter.Try(START));
	CHECK(!limiter.Try(START + PingRules::MIN_GAP - 1ms));
	CHECK(limiter.Try(START + PingRules::MIN_GAP));  // from the last that went, not the last press
	CHECK(!limiter.Try(START + PingRules::MIN_GAP + 1ms));
	limiter.Reset();
	CHECK(limiter.Try(START + PingRules::MIN_GAP + 1ms));
}

TEST("pings: the look for a surface starts past our own body, however far the camera is behind it")
{
	const PingRules::Ray ray{ { 0, 0, 0 }, { 1, 0, 0 } };
	CHECK(PingRules::StartAlong(ray, { 200, 10, 0 }) == 200.0f + PingRules::OWN_BODY);
	CHECK(PingRules::StartAlong(ray, { -5, 0, 0 }) == PingRules::OWN_BODY);  // in our own eyes
	CHECK(PingRules::StartAlong(ray, { std::numeric_limits<float>::quiet_NaN(), 0, 0 }) == PingRules::OWN_BODY);
}

TEST("pings: the crosshair is on who it passes nearest the middle of, not on one behind a wall, us, or out of reach")
{
	using PingRules::Candidate;
	const PingRules::Ray ray{ { 0, 0, 0 }, { 1, 0, 0 } };
	const auto           choose = [&](std::vector<Candidate> a_who, std::optional<float> a_surface = std::nullopt, float a_from = 50.0f) {
		return PingRules::ChooseTarget(ray, a_from, a_surface, a_who);
	};
	const std::optional<std::size_t> first{ 0 }, second{ 1 };
	CHECK(!choose({}));
	CHECK(choose({ { { 500, 20, 0 }, 45 } }) == first);
	CHECK(!choose({ { { 500, 60, 0 }, 45 } }));                                    // beside it
	CHECK(choose({ { { 5000, 100, 0 }, 45 } }) == first);                          // far: within two degrees
	CHECK(!choose({ { { 5000, 200, 0 }, 45 } }));
	CHECK(choose({ { { 500, 30, 0 }, 45 }, { { 900, 5, 0 }, 45 } }) == second);    // nearer the middle
	CHECK(choose({ { { 900, 0, 0 }, 45 }, { { 500, 0, 0 }, 45 } }) == second);     // as near: the nearer to us
	CHECK(!choose({ { { 40, 0, 0 }, 45 } }));                                      // before the look begins
	CHECK(!choose({ { { PingRules::REACH + 1, 0, 0 }, 45 } }));
	CHECK(choose({ { { 500, 0, 0 }, 45 } }, 470.0f) == first);                     // the surface is their own body
	CHECK(!choose({ { { 500, 0, 0 }, 45 } }, 300.0f));                             // behind a wall
	CHECK(!choose({ { { std::numeric_limits<float>::quiet_NaN(), 0, 0 }, 45 } }));
	CHECK(!choose({ { { 500, 0, 0 }, 0 } }));
}

TEST("pings: one at something other games know by another number, or not at all, is one at its spot for them")
{
	auto ping = Spot(1, 2, 3);
	ping.kind = Kind::kThing;
	ping.target = 0x13A73;
	CHECK(PingRules::ForOthers(ping) == ping);
	for (const std::uint32_t own : { 0xFF000801u, 0x14u }) {
		ping.target = own;
		CHECK(PingRules::ForOthers(ping) == Spot(1, 2, 3));
	}
	ping.kind = Kind::kPlayer;
	ping.target = 0x14;  // the twentieth player to join
	CHECK(PingRules::ForOthers(ping) == ping);
}

TEST("pings: a mark goes with what was pinged, and stays when that is somewhere else here")
{
	auto mark = Spot(100, 0);
	CHECK(PingRules::Follow(mark, 0, TAMRIEL, { 300, 50, 5 }));
	CHECK(mark.x == 300.0f && mark.y == 50.0f && mark.z == 5.0f);
	const auto kept = mark;
	CHECK(!PingRules::Follow(mark, 0, TAMRIEL, { 300 + PingRules::FOLLOW_STEP + 10, 50, 5 }));
	CHECK(!PingRules::Follow(mark, BREEZEHOME, 0, { 300, 50, 5 }));  // through a door
	CHECK(!PingRules::Follow(mark, 0, 0x1691D, { 300, 50, 5 }));
	CHECK(!PingRules::Follow(mark, 0, TAMRIEL, { std::numeric_limits<float>::quiet_NaN(), 50, 5 }));
	CHECK(mark == kept);
}

TEST("pings: each is up ten seconds, a player's next one takes its place, and it goes with the player")
{
	PingRules::Board board;
	auto             ping = Spot(1, 1);
	ping.playerId = 2;
	board.Add(ping, START);
	ping.x = 5;
	board.Add(ping, START + 4s);
	ping.playerId = 3;
	board.Add(ping, START + 4s);
	board.Expire(START + 13s);
	REQUIRE(board.Marks().size() == 2);
	CHECK(board.Marks().at(2).ping.x == 5.0f);
	board.Forget(3);
	CHECK(board.Marks().size() == 1u);
	board.Expire(START + 14s);
	CHECK(board.Marks().empty());
	board.Add(ping, START);
	board.Clear();
	CHECK(board.Marks().empty());
}

TEST("pings: our own is always shown to us, a friend's when our player wants them")
{
	CHECK(PingRules::ShowsPing(1, 1, false));
	CHECK(PingRules::ShowsPing(2, 1, true));
	CHECK(!PingRules::ShowsPing(2, 1, false));
}

TEST("waypoints: each friend's newest is kept until they remove it or leave; ours is never among them")
{
	PingRules::Waypoints points;
	auto                 theirs = Point(1, 1);
	theirs.playerId = 2;
	points.Hear(theirs, 1);
	theirs.x = 9;
	points.Hear(theirs, 1);
	auto mine = Point(4, 4);
	mine.playerId = 1;
	points.Hear(mine, 1);
	REQUIRE(points.All().size() == 1);
	CHECK(points.All().at(2).x == 9.0f);
	points.Hear({ .playerId = 2 }, 1);
	CHECK(points.All().empty());
	points.Hear(theirs, 1);
	points.Forget(2);
	CHECK(points.All().empty());
	points.Hear(theirs, 1);
	points.Clear();
	CHECK(points.All().empty());
}

TEST("waypoints: ours is said when it is placed, moved or gone, and again in a new session")
{
	PingRules::Ours ours;
	CHECK(!ours.News({}, true));  // none, as the session has it
	CHECK(ours.News(Point(10, 10), true) == std::optional{ Point(10, 10) });
	CHECK(!ours.News(Point(10, 10), true));
	CHECK(!ours.News(Point(10.5f, 10), true));
	CHECK(ours.News(Point(10, 500), true) == std::optional{ Point(10, 500) });  // moved: the same marker somewhere else
	auto higher = Point(10, 500);
	higher.z = 80;
	CHECK(ours.News(higher, true) == std::optional{ higher });
	CHECK(ours.News(Point(12, 10), true));
	CHECK(ours.News(Point(12, 10, 0x1691D), true));  // the same numbers in another worldspace
	CHECK(ours.News(Point(std::numeric_limits<float>::infinity(), 0), true) == std::optional{ Protocol::Waypoint{} });  // no place to say: gone
	CHECK(!ours.News({}, true));
	CHECK(ours.News(Point(12, 10), true));
	ours.Started();
	CHECK(ours.News(Point(12, 10), true));

	CHECK(ours.Due(START));
	CHECK(!ours.Due(START + PingRules::Ours::POLL_EVERY - 1ms));
	CHECK(ours.Due(START + PingRules::Ours::POLL_EVERY));
}

TEST("waypoints: ours is not said while our player keeps it to themselves; switched off it goes for the others, on it is said again")
{
	PingRules::Ours ours;
	CHECK(!ours.News(Point(10, 10), false));  // off from the start: nothing at all is sent
	CHECK(ours.News(Point(10, 10), true) == std::optional{ Point(10, 10) });
	CHECK(ours.News(Point(10, 10), false) == std::optional{ Protocol::Waypoint{} });  // taken away, once
	CHECK(!ours.News(Point(10, 10), false));
	CHECK(!ours.News(Point(50, 50), false));  // moved meanwhile: nobody hears where
	CHECK(ours.News(Point(50, 50), true) == std::optional{ Point(50, 50) });
	ours.Started();
	CHECK(!ours.News(Point(50, 50), false));  // nor does a new session
}

TEST("waypoints: our marker is the reference the game places from XMarkerHeading, and nothing else")
{
	CHECK(PingRules::IsOurMarker(0x34));
	CHECK(!PingRules::IsOurMarker(0x10));  // a place's own map marker
	CHECK(!PingRules::IsOurMarker(0x3B));  // XMarker
	CHECK(!PingRules::IsOurMarker(0));
}

TEST("pings: one at water is on its surface, from above and from under it, where the water has that height")
{
	using PingRules::Ray;
	using PingRules::WaterAlong;
	using Height = std::optional<float>;
	const auto near = [](std::optional<float> a_met, float a_wanted) { return a_met && std::fabs(*a_met - a_wanted) < 0.5f; };
	const auto lake = [](const Vec&) { return Height{ 100.0f }; };
	const auto dry = [](const Vec&) { return Height{}; };
	const Ray  down{ { 0, 0, 400 }, { 0.8f, 0, -0.6f } };
	CHECK(near(WaterAlong(down, 32, 2000, lake), 500));  // down to 100: 300 / 0.6
	CHECK(!WaterAlong(down, 32, 2000, dry));
	CHECK(!WaterAlong(down, 32, 400, lake));   // the shore is met first
	CHECK(!WaterAlong(down, 600, 2000, lake)); // under it already as the look begins
	const Ray up{ { 0, 0, -200 }, { 0.8f, 0, 0.6f } };
	CHECK(near(WaterAlong(up, 32, 2000, lake), 500));  // looking up from under it
	CHECK(!WaterAlong({ { 0, 0, 400 }, { 0.8f, 0, 0.6f } }, 32, 2000, lake));  // up and away from it
	CHECK(!WaterAlong({ { 0, 0, 400 }, { 1, 0, 0 } }, 32, 2000, lake));        // level with it
	CHECK(!WaterAlong({ { 0, 0, 100 }, { 1, 0, 0 } }, 32, 2000, lake));        // along it

	// A lake that begins 300 on, its bed met at 1200; and one that is only where the ray is over dry land at that height.
	CHECK(near(WaterAlong(down, 32, 1200, [](const Vec& a_at) { return a_at.x > 300 ? Height{ 100.0f } : Height{}; }), 500));
	CHECK(!WaterAlong(down, 32, 1200, [](const Vec& a_at) { return a_at.x > 700 ? Height{ 100.0f } : Height{}; }));
	// Water met only between the two ends: a pond on the way, seen by asking along it.
	CHECK(near(WaterAlong(down, 32, 5000, [](const Vec& a_at) { return a_at.x > 300 && a_at.x < 1000 ? Height{ 100.0f } : Height{}; }), 500));
	// A higher water farther on, whose height the ray passes while still over the lower one: not met there.
	CHECK(near(WaterAlong(down, 32, 5000, [](const Vec& a_at) { return Height{ a_at.x < 600 ? 100.0f : 300.0f }; }), 500));
	// Water only by the end of the way, short of a step.
	CHECK(near(WaterAlong(down, 32, 1000, [](const Vec& a_at) { return a_at.x > 700 ? Height{ -140.0f } : Height{}; }), 900));
	// Two waters, the higher one nearer: its height counts, whichever is asked first.
	CHECK(near(WaterAlong(down, 32, 5000, [](const Vec& a_at) { return a_at.x < 500 ? Height{ 200.0f } : Height{ -200.0f }; }), 333));
}

TEST("pings: the spot is the nearer of the surface and the water")
{
	using PingRules::Nearer;
	CHECK(Nearer(500.0f, 300.0f) == std::optional{ 300.0f });
	CHECK(Nearer(300.0f, 500.0f) == std::optional{ 300.0f });
	CHECK(Nearer(500.0f, std::nullopt) == std::optional{ 500.0f });
	CHECK(Nearer(std::nullopt, 300.0f) == std::optional{ 300.0f });  // open water, its bed out of reach
	CHECK(!Nearer(std::nullopt, std::nullopt));
}

TEST("pings command: a report, the key, our marker placed at a spot in the world, and taken off; nothing else")
{
	using PingRules::Ask;
	using PingRules::Command;
	using PingRules::ParseCommand;
	CHECK(ParseCommand("") == std::optional{ Command{} });
	CHECK((ParseCommand("press") == std::optional{ Command{ .ask = Ask::kPress } }));
	CHECK((ParseCommand("unmark") == std::optional{ Command{ .ask = Ask::kUnmark } }));
	CHECK((ParseCommand("mark 1000 -2000.5  300") == std::optional{ Command{ .ask = Ask::kMark, .at = { 1000, -2000.5f, 300 } } }));
	for (const auto bad : { "mark", "mark 1 2", "mark 1 2 3 4", "mark x 2 3", "mark 1 2x 3", "mark 1 2 3x", "mark inf 2 3", "mark 1 nan 3", "mark 1 2 1e9", "unmark 1", "press 1",
			 "place 1 2 3", "1 2 3 4" }) {
		CHECK(!ParseCommand(bad));
	}
}

TEST("pings command: our marker is placed or taken off only where the game's functions have what they need, and the reason is said")
{
	using PingRules::Ask;
	using PingRules::MarkMoment;
	using PingRules::WhyNotMark;
	const MarkMoment ready{ .inWorld = true, .cell = true, .place = true, .path = true };
	for (const auto ask : { Ask::kMark, Ask::kUnmark }) {
		CHECK(WhyNotMark(ask, ready).empty());
		auto now = ready;
		now.inWorld = false;
		CHECK(WhyNotMark(ask, now) == "no game loaded");
		now = ready;
		now.loading = true;
		CHECK(WhyNotMark(ask, now) == "a loading screen is up");
		now = ready;
		now.cell = false;
		CHECK(WhyNotMark(ask, now) == "the player is in no cell");
		now = ready;
		now.mapOpen = true;
		CHECK(WhyNotMark(ask, now) == "the map is open");
	}
	auto now = ready;
	now.place = false;
	CHECK(WhyNotMark(Ask::kMark, now) == "no worldspace to put it in");
	CHECK(WhyNotMark(Ask::kUnmark, now).empty());
	now = ready;
	now.path = false;
	CHECK(WhyNotMark(Ask::kUnmark, now) == "the player has no marker path");
	CHECK(WhyNotMark(Ask::kMark, now).empty());

	CHECK(PingRules::MarkWorld(0x1691D) == 0x1691Du);
	CHECK(PingRules::MarkWorld(0) == TAMRIEL);  // indoors
}

TEST("pings command: nothing but the command places or takes off our player's own marker")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto count = [](const std::string& a_code, std::string_view a_what) {
		std::size_t found = 0;
		for (auto at = a_code.find(a_what); at != std::string::npos; at = a_code.find(a_what, at + 1)) {
			++found;
		}
		return found;
	};
	std::size_t files = 0;
	for (const auto& [name, code] : SourceTree::Code(*root, "src")) {
		const bool here = name == "src/game/Pings.cpp";
		files += here ? 1 : 0;
		CHECK(count(code, "Pings::Command(") == (name == "src/DevCommands.cpp" ? 1u : 0u));  // the developer channel's alone
		// The game's two functions, by either version's number, are named once each, in SetMarker.
		for (const auto id : { "40535", "39458", "40536", "39459" }) {
			Test::Checked();
			if (count(code, id) != (here ? 1u : 0u)) {
				Test::Fail(name.c_str(), 0, (std::string{ id } + " is named where it may not be, or not where it should").c_str());
			}
		}
		if (here) {
			const auto mark = code.find("std::string SetMarker(");
			const auto install = code.find("void Install()");
			const auto command = code.find("std::string Command(");
			REQUIRE(mark != std::string::npos && install != std::string::npos && command != std::string::npos);
			CHECK(mark < code.find("40535") && code.find("40536") < install);
			static const std::regex any{ R"(\bSetMarker\s*\()" };  // itself and its one caller
			CHECK(std::distance(std::sregex_iterator(code.begin(), code.end(), any), std::sregex_iterator()) == 2);
			CHECK(code.find("return SetMarker(player, *asked);") > command);
		}
	}
	CHECK(files == 1u);
}
