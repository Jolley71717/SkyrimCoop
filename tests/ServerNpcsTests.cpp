// The NPCs, handler by handler (common/server/Npcs.cpp, NpcFights.cpp), without a server round it (WorldFixture.h): who runs one, and what
// only its runner may say.

#include "WorldFixture.h"

namespace
{
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using MT = Protocol::MessageType;
	using Protocol::HitVerdict;
	using Protocol::NpcOwner;
	using ProtocolSamples::BASE;
	using ProtocolSamples::CELL;
	using ProtocolSamples::NPC;

	std::vector<std::uint8_t> Claim() { return Protocol::Encode(Protocol::NpcClaims{ { { .key = NPC } } }); }
	std::vector<std::uint8_t> Hit(std::uint32_t a_seq) { return Protocol::Encode(Protocol::NpcHits{ .hits = { { .key = NPC, .seq = a_seq, .share = 0.25f } } }); }
	std::vector<std::uint8_t> Death() { return Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = NPC } } }); }
}

TEST("server npcs: the first to claim one runs it, who comes second hears whose it is, and only its runner's word of it goes out")
{
	WorldFixture f;
	const auto   granted = f.Hear(2, &World::onNpcClaims, Claim());
	REQUIRE(f.To(granted) == (Peers{ 1, 2, 3 }));
	const auto owners = Protocol::DecodeNpcOwners(granted[0].packet);
	REQUIRE(owners);
	CHECK(owners->owners == (std::vector{ NpcOwner{ NPC, 2 } }));
	const auto refused = f.Hear(3, &World::onNpcClaims, Claim());
	REQUIRE(f.To(refused) == Peers{ 3 });
	const auto whose = Protocol::DecodeNpcOwners(refused[0].packet);
	REQUIRE(whose);
	CHECK(whose->owners == (std::vector{ NpcOwner{ NPC, 2 } }));

	const auto states = Protocol::Encode(Protocol::NpcStates{ .npcs = { { NPC, BASE, ProtocolSamples::State(), {} } } });
	CHECK(f.Hear(3, &World::onNpcStates, states).empty());
	const auto moved = f.Hear(2, &World::onNpcStates, states);
	REQUIRE(f.To(moved) == (Peers{ 1, 3 }));
	CHECK(!moved[0].reliable);
	const auto heard = Protocol::DecodeNpcStates(moved[0].packet);
	REQUIRE(heard);
	CHECK(heard->runner == 2u);
}

TEST("server npcs: a hit goes to the runner alone with who dealt it, and one on the dead is answered to who dealt it")
{
	WorldFixture f;
	f.Hear(2, &World::onNpcClaims, Claim());
	const auto hit = f.Hear(3, &World::onNpcHits, Hit(1));
	REQUIRE(f.To(hit) == Peers{ 2 });
	const auto dealt = Protocol::DecodeNpcHits(hit[0].packet);
	REQUIRE(dealt);
	CHECK(dealt->hitter == 3u);
	CHECK(f.Hear(3, &World::onNpcDeaths, Death()).empty());  // not theirs to say
	CHECK(f.To(f.Hear(2, &World::onNpcDeaths, Death())) == (Peers{ 1, 3 }));
	const auto late = f.Hear(3, &World::onNpcHits, Hit(2));
	REQUIRE(f.To(late) == Peers{ 3 });
	const auto answer = Protocol::DecodeNpcHitAnswers(late[0].packet);
	REQUIRE(answer && answer->answers.size() == 1);
	CHECK(answer->answers[0].seq == 2u);
	CHECK(answer->answers[0].verdict == HitVerdict::kDead);
}

TEST("server npcs: how a body lies is kept once it is dead, and told whole to a game that loaded, after the loose objects")
{
	WorldFixture f;
	f.Hear(2, &World::onNpcClaims, Claim());
	const auto rest = Protocol::Encode(Protocol::Bodies{ .bodies = { { .key = NPC, .cell = CELL, .x = 100.0f, .bones = { { .name = 1, .x = 100.0f } } } } });
	CHECK(f.Hear(2, &World::onBodies, rest).empty());  // the session has it alive
	f.Hear(2, &World::onNpcDeaths, Death());
	CHECK(f.To(f.Hear(2, &World::onBodies, rest)) == (Peers{ 1, 3 }));
	const auto all = f.Hear(3, &World::onAskObjectRests, Protocol::EncodeAskObjectRests());
	REQUIRE(f.To(all) == (Peers{ 3, 3 }));
	CHECK(Protocol::PeekType(all[0].packet) == MT::kObjectRests);
	const auto bodies = Protocol::DecodeBodies(all[1].packet);
	REQUIRE(bodies && bodies->bodies.size() == 1);
	CHECK(bodies->full);
	CHECK(bodies->bodies[0].key == NPC);
}
