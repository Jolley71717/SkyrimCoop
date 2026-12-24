#pragma once

#include "Transport.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

// The opening, keeping and closing of a connection over Steam networking, free of Steam so it is unit tested
// (tests/SteamLinkTests.cpp); src/steam/SteamTransport.cpp sends and receives what it says.
//
// Steam's messages name only the sender's Steam ID, and a player who leaves and joins again is the same Steam ID on the
// same Steam session. So each connection carries a number its player picks at random: the player sends OPEN with it until
// the host answers ACCEPT with the same number, and says hello only then; a goodbye carries it too. Without the number a
// player who left and asked to join again at once (2026-12-17: 0.6 s later) took a keepalive the host had sent its old
// connection, still waiting in its queue, for the host's answer, and said hello before the host knew of the new
// connection: the hello came to a host with no connection from that Steam ID (the old one had said goodbye) and was
// dropped, the host waited 10 s for a hello that never came, and dropped the player. Now a message of an earlier
// connection never opens or ends this one, the hello goes only once the host holds this connection, and an OPEN from a
// player the host still holds (its old connection not ended yet: a crash, a goodbye lost) ends the old one first.
//
// Control messages: KEEPALIVE is one byte; OPEN, ACCEPT, BYE and LOST are the byte and the connection's number (4 bytes,
// little-endian).
namespace SteamLink
{
	using SteamId = std::uint64_t;
	using Clock = std::chrono::steady_clock;
	using Control = std::vector<std::uint8_t>;

	inline constexpr std::uint8_t CONTROL_KEEPALIVE = 1;
	inline constexpr std::uint8_t CONTROL_BYE = 2;
	inline constexpr std::uint8_t CONTROL_OPEN = 3;    // player -> host: a new connection, and its number
	inline constexpr std::uint8_t CONTROL_ACCEPT = 4;  // host -> player: that connection is open (its number back)
	inline constexpr std::uint8_t CONTROL_LOST = 5;    // player -> host: given up, as nothing came from the host any more; no goodbye

	inline constexpr auto KEEPALIVE_INTERVAL = std::chrono::seconds{ 1 };
	inline constexpr auto OPEN_INTERVAL = std::chrono::milliseconds{ 250 };  // an OPEN again until the host accepts
	inline constexpr auto TIMEOUT = std::chrono::seconds{ 20 };
	inline constexpr auto CLOSE_DELAY = std::chrono::seconds{ 2 };  // lets queued messages (a rejection) arrive before closing

	[[nodiscard]] inline Control Encode(std::uint8_t a_control, std::uint32_t a_number)
	{
		return { a_control, static_cast<std::uint8_t>(a_number), static_cast<std::uint8_t>(a_number >> 8), static_cast<std::uint8_t>(a_number >> 16),
			static_cast<std::uint8_t>(a_number >> 24) };
	}

	// The connection's number in a control message of that kind, or nothing (another kind, or no number).
	[[nodiscard]] inline std::optional<std::uint32_t> NumberOf(std::span<const std::uint8_t> a_payload, std::uint8_t a_control)
	{
		if (a_payload.size() != 5 || a_payload[0] != a_control) {
			return std::nullopt;
		}
		const auto number = static_cast<std::uint32_t>(a_payload[1]) | static_cast<std::uint32_t>(a_payload[2]) << 8 |
		                    static_cast<std::uint32_t>(a_payload[3]) << 16 | static_cast<std::uint32_t>(a_payload[4]) << 24;
		return number != 0 ? std::optional{ number } : std::nullopt;
	}

	// A connection's number: random, never 0.
	[[nodiscard]] inline std::uint32_t NewNumber()
	{
		std::random_device random;
		std::uint32_t      number = 0;
		while (number == 0) {
			number = random();
		}
		return number;
	}

	// What the host's side asks of Steam after a call.
	struct Out
	{
		std::vector<std::pair<SteamId, Control>> controls;  // to send on the player's control channel, reliably
		std::vector<SteamId>                     closes;    // sessions to close (CloseSessionWithUser)
	};

	// The host's side: which connection each Steam ID holds, and what happens to it.
	class Host
	{
	public:
		explicit Host(std::size_t a_maxPeers) :
			maxPeers(a_maxPeers)
		{}

		// A control message from a player.
		void OnControl(SteamId a_from, std::span<const std::uint8_t> a_payload, Clock::time_point a_now, std::vector<TransportEvent>& a_events, Out& a_out)
		{
			if (!a_from || a_payload.empty()) {
				return;
			}
			const auto known = ids.find(a_from);
			if (const auto number = NumberOf(a_payload, CONTROL_OPEN)) {
				if (known != ids.end()) {
					const auto it = peers.find(known->second);
					if (it->second.number == *number) {
						// This connection's OPEN again (the ACCEPT is on its way, or was lost): answered again.
						if (!it->second.closing) {
							it->second.lastHeard = a_now;
							a_out.controls.push_back({ a_from, Encode(CONTROL_ACCEPT, *number) });
						}
						return;
					}
					// A new connection from a player whose old one the host still holds: the old one ends here. Its session is
					// the new connection's now, so it is not closed.
					if (!it->second.closing) {
						a_events.push_back({ TransportEvent::Type::kDisconnect, known->second, {} });
					}
					++replaced;
					peers.erase(it);
					ids.erase(known);
				}
				if (peers.size() >= maxPeers) {
					return;
				}
				const auto id = nextId++;
				peers[id] = Peer{ a_from, *number, a_now, a_now + KEEPALIVE_INTERVAL };
				ids[a_from] = id;
				a_events.push_back({ TransportEvent::Type::kConnect, id, {} });
				a_out.controls.push_back({ a_from, Encode(CONTROL_ACCEPT, *number) });
				return;
			}
			if (known == ids.end()) {
				return;  // a keepalive or a goodbye of no connection the host holds
			}
			auto& peer = peers.at(known->second);
			if (peer.closing) {
				return;
			}
			const auto bye = NumberOf(a_payload, CONTROL_BYE);
			if (const auto number = bye ? bye : NumberOf(a_payload, CONTROL_LOST)) {
				if (*number != peer.number) {
					return;  // an earlier connection's goodbye
				}
				a_events.push_back({ TransportEvent::Type::kDisconnect, known->second, {}, bye.has_value() });
				a_out.closes.push_back(a_from);
				peers.erase(known->second);
				ids.erase(known);
				return;
			}
			if (a_payload[0] == CONTROL_KEEPALIVE) {
				peer.lastHeard = a_now;
			}
		}

		// A data message from a player: the connection it belongs to, or nothing (none open from that Steam ID).
		[[nodiscard]] std::optional<PeerId> Data(SteamId a_from, Clock::time_point a_now)
		{
			const auto known = ids.find(a_from);
			if (known == ids.end()) {
				return std::nullopt;
			}
			auto& peer = peers.at(known->second);
			if (peer.closing) {
				return std::nullopt;
			}
			peer.lastHeard = a_now;
			return known->second;
		}

		// Each poll: the disconnects the host asked for, connections gone quiet, closings due, keepalives due.
		void Tick(Clock::time_point a_now, std::vector<TransportEvent>& a_events, Out& a_out)
		{
			for (const auto id : std::exchange(pendingDisconnects, {})) {
				a_events.push_back({ TransportEvent::Type::kDisconnect, id, {} });
			}
			for (auto it = peers.begin(); it != peers.end();) {
				auto& peer = it->second;
				if (peer.closing) {
					if (a_now >= peer.closeAt) {
						it = Forget(it, a_out);
						continue;
					}
				} else if (a_now - peer.lastHeard > TIMEOUT) {
					a_events.push_back({ TransportEvent::Type::kDisconnect, it->first, {} });
					it = Forget(it, a_out);
					continue;
				} else if (a_now >= peer.nextKeepAlive) {
					a_out.controls.push_back({ peer.id, Control{ CONTROL_KEEPALIVE } });
					peer.nextKeepAlive = a_now + KEEPALIVE_INTERVAL;
				}
				++it;
			}
		}

		// The host closes a connection: a goodbye now, the session closed after CLOSE_DELAY, a kDisconnect on the next Tick.
		void Disconnect(PeerId a_peer, Clock::time_point a_now, Out& a_out)
		{
			const auto it = peers.find(a_peer);
			if (it == peers.end() || it->second.closing) {
				return;
			}
			a_out.controls.push_back({ it->second.id, Encode(CONTROL_BYE, it->second.number) });
			it->second.closing = true;
			it->second.closeAt = a_now + CLOSE_DELAY;
			pendingDisconnects.push_back(a_peer);
		}

		// Shutdown: a goodbye to every open connection, and nothing held. The sessions are left to expire, so the goodbyes
		// still go out.
		void Close(Out& a_out)
		{
			for (const auto& [id, peer] : peers) {
				if (!peer.closing) {
					a_out.controls.push_back({ peer.id, Encode(CONTROL_BYE, peer.number) });
				}
			}
			peers.clear();
			ids.clear();
			pendingDisconnects.clear();
		}

		// The Steam ID to send a connection's data to: 0 when it is not open (gone, or closing).
		[[nodiscard]] SteamId SendTo(PeerId a_peer) const
		{
			const auto it = peers.find(a_peer);
			return it != peers.end() && !it->second.closing ? it->second.id : 0;
		}

		// The Steam ID of a connection the host holds (closing too), or 0.
		[[nodiscard]] SteamId SteamIdOf(PeerId a_peer) const
		{
			const auto it = peers.find(a_peer);
			return it != peers.end() ? it->second.id : 0;
		}

		[[nodiscard]] std::size_t   Count() const { return peers.size(); }
		[[nodiscard]] std::uint64_t Replaced() const { return replaced; }

	private:
		struct Peer
		{
			SteamId           id = 0;
			std::uint32_t     number = 0;
			Clock::time_point lastHeard;
			Clock::time_point nextKeepAlive;
			bool              closing = false;
			Clock::time_point closeAt;
		};

		std::unordered_map<PeerId, Peer>::iterator Forget(std::unordered_map<PeerId, Peer>::iterator a_it, Out& a_out)
		{
			a_out.closes.push_back(a_it->second.id);
			ids.erase(a_it->second.id);
			return peers.erase(a_it);
		}

		std::size_t                            maxPeers;
		PeerId                                 nextId = 1;
		std::unordered_map<PeerId, Peer>       peers;
		std::unordered_map<SteamId, PeerId>    ids;
		std::vector<PeerId>                    pendingDisconnects;
		std::uint64_t                          replaced = 0;
	};

	// A player's side of one connection to a host.
	class Joiner
	{
	public:
		enum class Heard
		{
			kNothing,     // not this connection's (an earlier connection's message, still queued), or nothing to act on
			kAccepted,    // the host accepted this connection: say hello now
			kAlive,       // the host is there
			kHostClosed,  // the host said goodbye to this connection
		};

		explicit Joiner(std::uint32_t a_number) :
			number(a_number)
		{}

		// The control message to send now, if one is due: OPEN until the host accepts, then a keepalive each second.
		[[nodiscard]] std::optional<Control> Due(Clock::time_point a_now)
		{
			if (a_now < next) {
				return std::nullopt;
			}
			next = a_now + (accepted ? Clock::duration{ KEEPALIVE_INTERVAL } : Clock::duration{ OPEN_INTERVAL });
			return accepted ? Control{ CONTROL_KEEPALIVE } : Encode(CONTROL_OPEN, number);
		}

		// A control message from the host.
		[[nodiscard]] Heard OnControl(std::span<const std::uint8_t> a_payload)
		{
			if (a_payload.empty()) {
				return Heard::kNothing;
			}
			if (!accepted) {
				// Only this connection's ACCEPT opens it: a keepalive or goodbye now is an earlier connection's.
				if (NumberOf(a_payload, CONTROL_ACCEPT) == number) {
					accepted = true;
					return Heard::kAccepted;
				}
				return Heard::kNothing;
			}
			if (const auto bye = NumberOf(a_payload, CONTROL_BYE)) {
				return *bye == number ? Heard::kHostClosed : Heard::kNothing;
			}
			if (a_payload[0] == CONTROL_KEEPALIVE || NumberOf(a_payload, CONTROL_ACCEPT) == number) {
				return Heard::kAlive;
			}
			return Heard::kNothing;
		}

		[[nodiscard]] bool    Accepted() const { return accepted; }
		// The last word to the host: a goodbye, or that we lost it.
		[[nodiscard]] Control Bye(bool a_lost = false) const { return Encode(a_lost ? CONTROL_LOST : CONTROL_BYE, number); }

	private:
		std::uint32_t     number;
		bool              accepted = false;
		Clock::time_point next{};
	};
}
