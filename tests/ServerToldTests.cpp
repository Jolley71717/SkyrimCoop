// What the server says once, when one of those it is for can't be told (common/server/Duels.cpp, Things.cpp, NpcFights.cpp): the others hear
// all of it, and where things and the dead lie is told anew. Without a server round it (WorldFixture.h).

#include "WorldFixture.h"

namespace
{
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using SessionServer::Again;
	using Protocol::Downed;
	using Protocol::DuelNews;
	using Protocol::DuelWhat;
	using ProtocolSamples::CELL;
	using ProtocolSamples::NPC;
	using ProtocolSamples::REF;

	bool Fails(const auto& a_run)
	{
		try {
			a_run();
		} catch (const std::runtime_error&) {
			return true;
		}
		return false;
	}

	bool RestsOwed(WorldFixture& a_fixture, PeerId a_peer) { return a_fixture.Player(a_peer).againOwed[static_cast<std::size_t>(Again::kRests)]; }
}

TEST("server told: the news of a duel goes to the next, though the one before can't be told")
{
	WorldFixture   f;
	const DuelNews news{ DuelWhat::kBegan, 2, 3 };
	f.Cut(2);
	CHECK(Fails([&] { f.world.tellDuels({ { 2u, news }, { 3u, news }, { 0u, news } }); }));
	CHECK(f.To(f.Out()) == (Peers{ 3, 1, 3 }));
}

TEST("server told: a rest's end and the next ask both go out, though one can't be told")
{
	WorldFixture f;
	const auto   now = f.world.timeNow();
	for (std::uint32_t id = 1; id <= 3; ++id) {
		f.world.rests.Joined(id, now);
	}
	f.world.rests.Ask(2, 8, now);
	f.world.sendRests(now);
	f.world.rests.Left(2, now);
	f.world.rests.Ask(3, 6, now);
	f.Cut(1);
	CHECK(Fails([&] { f.world.sendRests(now); }));
	CHECK(f.To(f.Out()) == (Peers{ 2, 3, 2, 3 }));
	CHECK(f.Logged("server: rest 1: player 2's ask for 8 hours ended with none passed"));
}

TEST("server told: with everybody down each one starts again, though the first can't be told")
{
	WorldFixture f;
	f.world.rules.groupUp = true;
	for (PeerId id = 1; id <= 3; ++id) {
		f.Player(id).downed = Downed{ .player = static_cast<std::uint32_t>(id), .state = 1, .secondsLeft = 60 };
		f.Player(id).downedAt = f.world.timeNow();
		f.world.groupDown.Offer(static_cast<std::uint32_t>(id), { .kind = Protocol::GroupDown::kOffer });
	}
	f.world.startGroupAgain(f.world.timeNow());
	f.passed = GroupBook::HOLD;
	f.Cut(1);
	CHECK(Fails([&] { f.world.startGroupAgain(f.world.timeNow()); }));
	CHECK(f.To(f.Out()) == (Peers{ 2, 3 }));
}

TEST("server told: a thing's place that waited for its turn is told anew to all once one of them can't hear it")
{
	WorldFixture f;
	f.world.objects.Owe(2, Protocol::ObjectRest{ .key = { .id = REF }, .cell = CELL, .x = 100.0f });
	f.Cut(1);
	CHECK(Fails([&] { f.Tend(2, &World::owedObjects); }));
	CHECK(f.To(f.Out()) == Peers{ 3 });
	CHECK(RestsOwed(f, 1));
	CHECK(RestsOwed(f, 3));
}

TEST("server told: how a body lies that waited for its turn is told anew to all once one of them can't hear it")
{
	WorldFixture f;
	f.Hear(2, &World::onNpcClaims, Protocol::Encode(Protocol::NpcClaims{ { { .key = NPC } } }));
	f.Hear(2, &World::onNpcDeaths, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = NPC } } }));
	f.world.bodies.Owe(2, Protocol::Body{ .key = NPC, .cell = CELL, .x = 100.0f, .bones = { { .name = 1, .x = 100.0f } } });
	f.Cut(1);
	CHECK(Fails([&] { f.Tend(2, &World::owedBodies); }));
	CHECK(f.To(f.Out()) == Peers{ 3 });
	CHECK(RestsOwed(f, 1));
	CHECK(RestsOwed(f, 3));
}
