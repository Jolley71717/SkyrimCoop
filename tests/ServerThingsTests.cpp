// The things of the world the session keeps, handler by handler (common/server/Things.cpp), without a server round it (WorldFixture.h).

#include "WorldFixture.h"

namespace
{
	using namespace std::chrono_literals;
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using Protocol::RefState;
	using ProtocolSamples::REF;
	using ProtocolSamples::REF_B;

	std::vector<std::uint8_t> Door(std::uint32_t a_ref, RefState::Value a_open) { return Protocol::Encode(RefState{ .refId = a_ref, .open = a_open }); }
}

TEST("server things: a door's news goes to everybody, the same again back to its reporter alone, and one asked for past the budget later")
{
	WorldFixture f;
	const auto   news = f.Hear(2, &World::onRefState, Door(REF, RefState::kYes));
	REQUIRE(f.To(news) == (Peers{ 1, 2, 3 }));
	CHECK((Protocol::DecodeRefState(news[0].packet) == RefState{ .refId = REF, .open = RefState::kYes, .playerId = 2 }));
	CHECK(f.To(f.Hear(3, &World::onRefState, Door(REF, RefState::kYes))) == Peers{ 3 });

	const std::vector ask{ static_cast<std::uint8_t>(Protocol::MessageType::kAskRefStates) };
	int        answered = 0;
	while (answered < 100 && !f.Hear(3, &World::onAskRefStates, ask).empty()) {
		++answered;
	}
	CHECK(answered > 0);
	REQUIRE(answered < 100);
	CHECK(f.Tend(3, &World::owedDoors).empty());
	f.passed += 60s;
	const auto late = f.Tend(3, &World::owedDoors);
	REQUIRE(f.To(late) == Peers{ 3 });
	CHECK((Protocol::DecodeRefState(late[0].packet) == RefState{ .refId = REF, .open = RefState::kYes }));
	CHECK(f.Tend(3, &World::owedDoors).empty());  // answered once
}

TEST("server things: the host's record fills in only what the session has no word on, and nobody else's does")
{
	WorldFixture f;
	f.Hear(2, &World::onRefState, Door(REF, RefState::kNo));
	const auto record = Protocol::Encode(Protocol::HostRefs{ { { .refId = REF, .open = RefState::kYes }, { .refId = REF_B, .open = RefState::kYes } } });
	CHECK(f.Hear(2, &World::onHostRecord, record).empty());
	CHECK(f.Logged("player 2 is not the host"));
	const auto filled = f.Hear(1, &World::onHostRecord, record);
	REQUIRE(f.To(filled) == (Peers{ 2, 3 }));
	CHECK((Protocol::DecodeRefState(filled[0].packet) == RefState{ .refId = REF_B, .open = RefState::kYes }));
	const auto* kept = f.world.refs.Find(REF);
	REQUIRE(kept);
	CHECK(kept->open == RefState::kNo);
}

TEST("server things: what one player holds nobody else does, and who tries hears whose it is")
{
	WorldFixture f;
	const auto   hold = [](float a_ahead) { return Protocol::Encode(Protocol::ObjectHolds{ .holds = { { .key = { .id = REF }, .ahead = a_ahead } } }); };
	const auto   first = f.Hear(2, &World::onObjectHolds, hold(50.0f));
	REQUIRE(f.To(first) == (Peers{ 1, 3 }));
	CHECK(!first[0].reliable);
	const auto second = f.Hear(3, &World::onObjectHolds, hold(70.0f));
	REQUIRE(f.To(second) == Peers{ 3 });
	CHECK(second[0].reliable);
	const auto heard = Protocol::DecodeObjectHolds(second[0].packet);
	REQUIRE(heard);
	CHECK(heard->sender == 2u);
	REQUIRE(heard->holds.size() == 1u);
	CHECK(heard->holds[0].ahead == 50.0f);
}
