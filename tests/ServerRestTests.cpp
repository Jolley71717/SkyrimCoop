// The clock, the weather and what is passed on and kept in no book, handler by handler (common/server/Clock.cpp, PassedOn.cpp), without a
// server round it (WorldFixture.h).

#include "WorldFixture.h"

namespace
{
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using MT = Protocol::MessageType;
	using Protocol::Bring;
	using Protocol::OpeningPart;
	using ProtocolSamples::BASE;
	using ProtocolSamples::WORLD;

	std::vector<std::uint8_t> Clock(float a_hour) { return Protocol::Encode(Protocol::ClockState{ 0, a_hour, 20.5f, 20.0f, WORLD, BASE }, MT::kClock); }
	std::vector<std::uint8_t> Weather() { return Protocol::Encode(Protocol::WeatherAsk{ 0, WORLD, BASE, true, false }, MT::kWeatherAsk); }
	std::vector<std::uint8_t> Part(std::uint8_t a_place, std::uint32_t a_sequence)
	{
		return Protocol::Encode(OpeningPart{ 0, a_place, Protocol::Encode(ProtocolSamples::State(a_sequence)) });
	}
}

TEST("server rest: the host's clock alone goes out, the newest again once there is room, and a friend's weather magic goes to the host alone")
{
	WorldFixture f;
	CHECK(f.Hear(2, &World::onClock, Clock(9.0f)).empty());
	CHECK(!f.world.sessionClock);
	for (int i = 0; i < 4; ++i) {
		CHECK(f.To(f.Hear(1, &World::onClock, Clock(10.0f))) == (Peers{ 2, 3 }));
	}
	CHECK(f.Hear(1, &World::onClock, Clock(11.0f)).empty());  // past its budget
	CHECK(f.Tend(1, &World::owedClock).empty());
	f.passed = std::chrono::seconds(2);
	const auto owed = f.Tend(1, &World::owedClock);
	REQUIRE(f.To(owed) == (Peers{ 2, 3 }));
	const auto clock = Protocol::DecodeClockState(owed[0].packet);
	REQUIRE(clock);
	CHECK(clock->gameHour == 11.0f);
	CHECK(clock->playerId == 1u);

	const auto ask = f.Hear(3, &World::onWeatherAsk, Weather());
	REQUIRE(f.To(ask) == Peers{ 1 });
	const auto asked = Protocol::DecodeWeatherAsk(ask[0].packet);
	REQUIRE(asked);
	CHECK(asked->playerId == 3u);
	CHECK(f.Hear(1, &World::onWeatherAsk, Weather()).empty());
}

TEST("server rest: an ask to come goes to the others, and its answer to who asked alone, with who gave it")
{
	WorldFixture f;
	CHECK(f.To(f.Hear(2, &World::onBring, Protocol::Encode(Bring{ .kind = Bring::kAsk, .world = WORLD, .x = 1000.0f }))) == (Peers{ 1, 3 }));
	const auto answer = f.Hear(3, &World::onBring, Protocol::Encode(Bring{ .kind = Bring::kAnswer, .to = 2 }));
	REQUIRE(f.To(answer) == Peers{ 2 });
	const auto said = Protocol::DecodeBring(answer[0].packet);
	REQUIRE(said);
	CHECK(said->from == 3u);
	CHECK(f.Hear(3, &World::onBring, Protocol::Encode(Bring{ .kind = Bring::kAnswer, .to = 3 })).empty());  // to itself
}

TEST("server rest: what is said of an opening goes between those in theirs alone, and a place to who is elsewhere only now and then")
{
	WorldFixture f{ 4 };
	CHECK(f.Hear(2, &World::onOpening, Part(OpeningPart::kRiding, 1)).empty());  // it is in the world
	f.Player(2).apart = f.Player(3).apart = f.Player(4).apart = true;
	f.Player(3).openingPlace = OpeningPart::kRiding;
	f.Player(4).openingPlace = OpeningPart::kKeep;
	const auto first = f.Hear(2, &World::onOpening, Part(OpeningPart::kRiding, 2));
	REQUIRE(f.To(first) == (Peers{ 3, 4 }));
	CHECK(!first[0].reliable);
	const auto part = Protocol::DecodeOpeningPart(first[0].packet);
	REQUIRE(part);
	CHECK(part->playerId == 2u);
	f.Hear(2, &World::onOpening, Part(OpeningPart::kRiding, 3));
	CHECK(f.To(f.Hear(2, &World::onOpening, Part(OpeningPart::kRiding, 4))) == Peers{ 3 });
}
