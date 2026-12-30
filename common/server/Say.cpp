// What the server says (common/server/World.h): to one connection, to everybody, to one it turns away, and to the host's game about its bans.

#include "server/World.h"

#include <exception>
#include <format>
#include <utility>

namespace SessionServer
{
	void World::send(const PeerKey& a_to, const std::vector<std::uint8_t>& a_packet, bool a_reliable)
	{
		try {
			transports[a_to.first]->Send(a_to.second, a_packet, a_reliable);
		} catch (...) {
			unheard = a_to;
			throw;
		}
	}

	// One it can't be sent to does not take it from the others: it fails once they all have it.
	void World::broadcast(const std::vector<std::uint8_t>& a_packet, bool a_reliable, const PeerKey* a_except)
	{
		const auto type = Protocol::PeekType(a_packet);
		const bool everyone = type && ApartRules::OfTheSession(*type);  // the world's goes to those in it
		std::exception_ptr failed;
		for (const auto& [key, peer] : peers) {
			if (peer.joined && (everyone || !peer.apart) && (!a_except || key != *a_except)) {
				try {
					send(key, a_packet, a_reliable);
				} catch (...) {
					failed = std::current_exception();
				}
			}
		}
		if (failed) {
			std::rethrow_exception(failed);
		}
	}

	void World::refuse(const PeerKey& a_key, std::string a_reason, std::string_view a_logged)
	{
		// Never fails: the others have no part in it.
		try {
			log(std::format("server: refused {}: {}", transports[a_key.first]->Describe(a_key.second), a_logged));
			send(a_key, Protocol::Encode(Protocol::Reject{ std::move(a_reason) }), true);
		} catch (...) {
			log("server: a connection turned away could not be told why");
		}
		bool closing = false;
		try {
			transports[a_key.first]->Disconnect(a_key.second);
			closing = true;
		} catch (...) {
			log("server: a connection turned away could not be closed; tried again later");
		}
		if (const auto it = peers.find(a_key); it != peers.end()) {
			it->second.refused = true;
			it->second.request = 0;
			it->second.hello = {};
			it->second.connectedAt = closing ? Clock::time_point::max() : timeNow();  // it said hello: not dropped again for saying none
		}
	}

	// The host's bans for the host's own game: its menu lists them, the newest first.
	void World::tellHost(const PeerKey& a_key, Protocol::HostResult a_result)
	{
		Protocol::HostInfo info{ .result = a_result };
		for (auto it = bans.Entries().rbegin(); it != bans.Entries().rend() && info.bans.size() < Protocol::MAX_BANS_SENT; ++it) {
			info.bans.push_back({ it->Id(), it->bannedAt, it->name });
		}
		send(a_key, Protocol::Encode(info), true);
	}

	// The connection of a player in the session (none: not in it).
	std::optional<PeerKey> World::peerOf(std::uint32_t a_playerId)
	{
		for (const auto& [key, peer] : peers) {
			if (peer.joined && peer.playerId == a_playerId) {
				return key;
			}
		}
		return std::nullopt;
	}
}
