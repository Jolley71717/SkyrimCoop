#pragma once

// A session's World (common/server/World.h) by itself, for the tests of one topic's file: players put in by hand, one message handed to
// its handler, and what goes out looked at. No thread, no socket, and a clock that stands still until the test moves it. Who may join and
// what the loop does in which order is ServerFixture.h's, with a whole server.

#include "ProtocolSamples.h"
#include "Test.h"
#include "server/World.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct WorldFixture
{
	using MT = Protocol::MessageType;
	using World = SessionServer::World;
	using Handler = void (World::*)(const SessionServer::PeerKey&, SessionServer::Peer&, std::span<const std::uint8_t>);
	using Owed = void (World::*)(const SessionServer::PeerKey&, SessionServer::Peer&, SessionServer::Clock::time_point);

	struct Sent
	{
		PeerId                    to = 0;
		bool                      reliable = false;
		std::vector<std::uint8_t> packet;
	};

	class Wire final : public ServerTransport
	{
	public:
		void                      Poll(std::vector<TransportEvent>&, int) override {}
		void                      Send(PeerId a_peer, std::span<const std::uint8_t> a_data, bool a_reliable) override
		{
			if (a_peer == cut) {
				throw std::runtime_error("no way to this one");
			}
			sent.push_back({ a_peer, a_reliable, { a_data.begin(), a_data.end() } });
		}
		void                      Disconnect(PeerId) override {}
		void                      Close() override {}
		[[nodiscard]] std::string Describe(PeerId a_peer) const override { return std::format("fake {}", a_peer); }

		std::vector<Sent> sent;
		PeerId            cut = 0;  // sending to this one fails; 0: nobody
	};

	// Players 1 to a_players, each by the connection of the same number; the first is the host. All in the session's world.
	explicit WorldFixture(std::uint32_t a_players = 3)
	{
		world.hostId = 1;
		for (std::uint32_t id = 1; id <= a_players; ++id) {
			auto& peer = world.peers[{ 0, id }];
			peer.joined = true;
			peer.playerId = id;
		}
	}
	WorldFixture(const WorldFixture&) = delete;
	WorldFixture& operator=(const WorldFixture&) = delete;

	SessionServer::Peer& Player(PeerId a_peer) { return world.peers.at({ 0, a_peer }); }

	// What went out since it was last asked.
	std::vector<Sent> Out() { return std::exchange(wire->sent, {}); }

	// What goes out as a_peer's game says a_packet, or as the loop comes to what it is owed.
	std::vector<Sent> Hear(PeerId a_peer, Handler a_handler, const std::vector<std::uint8_t>& a_packet)
	{
		(world.*a_handler)({ 0, a_peer }, Player(a_peer), a_packet);
		return std::exchange(wire->sent, {});
	}
	std::vector<Sent> Tend(PeerId a_peer, Owed a_owed)
	{
		const SessionServer::PeerKey key{ 0, a_peer };
		(world.*a_owed)(key, Player(a_peer), world.timeNow());
		return std::exchange(wire->sent, {});
	}

	// Sending to a_peer fails from now on; 0: to nobody. What went out before is forgotten.
	void Cut(PeerId a_peer)
	{
		wire->cut = a_peer;
		wire->sent.clear();
	}

	// Whom a_sent went to, in order.
	static std::vector<PeerId> To(const std::vector<Sent>& a_sent)
	{
		std::vector<PeerId> out;
		std::ranges::transform(a_sent, std::back_inserter(out), &Sent::to);
		return out;
	}
	[[nodiscard]] bool Logged(std::string_view a_text) const
	{
		return std::ranges::any_of(lines, [&](const std::string& a_line) { return a_line.contains(a_text); });
	}

	std::chrono::milliseconds passed{ 0 };
	std::vector<std::string>  lines;

private:
	Server::LogFn                                 log{ [this](std::string_view a_line) { lines.emplace_back(a_line); } };
	Server::Options                               options{ .timeNow = [this] { return SessionServer::Clock::time_point{ std::chrono::hours(1) } + passed; } };
	std::mutex                                    passwordLock;
	Wire*                                         wire = new Wire;
	std::vector<std::unique_ptr<ServerTransport>> transports = [this] {
		std::vector<std::unique_ptr<ServerTransport>> out;
		out.emplace_back(wire);
		return out;
	}();
	std::atomic<bool>        stop{ false };
	std::atomic<std::size_t> players{ 0 };

public:
	World world{ log, options, passwordLock, transports, stop, players, [](std::string_view, std::string_view) {} };
};
