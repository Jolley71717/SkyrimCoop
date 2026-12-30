// Coming into the session, leaving it and its host's word, without a server round it (common/server/Joining.cpp, Leaving.cpp, Session.cpp;
// WorldFixture.h). Who is refused and what the loop does with a hello: ServerTests.cpp, ServerGuardTests.cpp.

#include "WorldFixture.h"

namespace
{
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using MT = Protocol::MessageType;
	using ProtocolSamples::NPC;

	// Where the first message of a kind to one of them is; past the end: none.
	std::size_t At(const std::vector<WorldFixture::Sent>& a_sent, PeerId a_to, MT a_type)
	{
		return static_cast<std::size_t>(std::ranges::find_if(a_sent, [&](const auto& a_one) { return a_one.to == a_to && Protocol::PeekType(a_one.packet) == a_type; }) - a_sent.begin());
	}
}

TEST("server session: a joiner hears its welcome, who is in, and the world; only then do the others hear of them")
{
	WorldFixture                 f{ 2 };
	const SessionServer::PeerKey key{ 0, 3 };
	auto&                        peer = f.world.peers[key];
	f.world.nextPlayerId = 3;
	f.world.hearHello(key, peer, Protocol::Encode(Protocol::Hello{ .contentHash = 1, .name = "Third" }));
	const auto out = f.Out();
	CHECK(peer.joined);
	const auto welcome = At(out, 3, MT::kWelcome);
	const auto who = At(out, 3, MT::kPlayerJoined);
	const auto world = At(out, 3, MT::kDropBook);
	const auto told = At(out, 1, MT::kPlayerJoined);
	REQUIRE(told < out.size());
	CHECK(welcome < who);
	CHECK(who < world);
	CHECK(world < told);
	const auto last = std::ranges::find_last_if(out, [](const auto& a_one) { return a_one.to == 3; });
	CHECK(static_cast<std::size_t>(last.begin() - out.begin()) < told);
	const auto joined = Protocol::DecodePlayerJoined(out[told].packet);
	REQUIRE(joined);
	CHECK(joined->playerId == 3u);
	CHECK(At(out, 2, MT::kPlayerJoined) < out.size());
}

TEST("server session: the others hear that a player left before the NPCs their game ran are nobody's, and may claim them then")
{
	WorldFixture f;
	const auto   claim = Protocol::Encode(Protocol::NpcClaims{ { { .key = NPC } } });
	f.Hear(2, &World::onNpcClaims, claim);
	const SessionServer::PeerKey key{ 0, 2 };
	const auto                   peer = std::move(f.Player(2));
	f.world.peers.erase(key);
	f.world.left(key, peer, "said goodbye", true);
	const auto out = f.Out();
	const auto gone = At(out, 3, MT::kPlayerLeft);
	const auto free = At(out, 3, MT::kNpcOwners);
	REQUIRE(free < out.size());
	CHECK(gone < free);
	CHECK(f.world.npcs.Owner(NPC) == 0u);
	f.Hear(3, &World::onNpcClaims, claim);
	CHECK(f.world.npcs.Owner(NPC) == 3u);
}

TEST("server session: one the host bans hears so first, then the others that they left, then the host how it went; nobody else can ban")
{
	WorldFixture f;
	f.Player(2).identity = 77;
	const auto ban = [](std::uint32_t a_player) { return Protocol::Encode(Protocol::HostCommand{ .action = Protocol::HostAction::kBan, .playerId = a_player }); };
	CHECK(f.Hear(3, &World::onHostCommand, ban(2)).empty());
	const auto out = f.Hear(1, &World::onHostCommand, ban(2));
	REQUIRE(!out.empty());
	CHECK(out[0].to == 2u);
	const auto removed = Protocol::DecodeRemoved(out[0].packet);
	REQUIRE(removed);
	CHECK(removed->banned);
	const auto left = At(out, 3, MT::kPlayerLeft);
	const auto told = At(out, 1, MT::kHostInfo);
	REQUIRE(told < out.size());
	CHECK(left < told);
	const auto info = Protocol::DecodeHostInfo(out[told].packet);
	REQUIRE(info);
	CHECK(info->result == Protocol::HostResult::kDone);
	CHECK(info->bans.size() == 1u);
	CHECK(!f.world.peers.contains({ 0, 2 }));
}
