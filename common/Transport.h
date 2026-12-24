#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// How the server talks to players. Each transport (ENet over UDP, Steam networking) hands out
// its own peer IDs; the server tells them apart by transport.
using PeerId = std::uint32_t;

struct TransportEvent
{
	enum class Type
	{
		kConnect,
		kDisconnect,
		kPacket,
	};

	Type                      type;
	PeerId                    peer = 0;
	std::vector<std::uint8_t> data;  // kPacket only
	bool                      goodbye = false;  // kDisconnect: the player's own game said it leaves; else the connection was lost, or ended here
};

class ServerTransport
{
public:
	virtual ~ServerTransport() = default;

	// Appends everything that happened since the last call. May wait up to a_waitMs for the first event.
	virtual void Poll(std::vector<TransportEvent>& a_out, int a_waitMs) = 0;

	virtual void Send(PeerId a_peer, std::span<const std::uint8_t> a_data, bool a_reliable) = 0;

	// Closes the connection after queued packets are delivered; a kDisconnect event follows.
	virtual void Disconnect(PeerId a_peer) = 0;

	// Drops every connection immediately (server shutdown).
	virtual void Close() = 0;

	// For log lines, e.g. "udp 1.2.3.x:5678" or "steam ~3fa2c1": masked, see Redact.
	[[nodiscard]] virtual std::string Describe(PeerId a_peer) const = 0;

	// The peer connects from this machine, as the host's own game does (the server also checks that it
	// is that game: Server::Options::hostIdentity).
	[[nodiscard]] virtual bool IsLocal(PeerId) const { return false; }

	// Who the peer is, as the transport itself knows them (a Steam ID), or 0 when it can't say (UDP). A
	// client can't choose it, so the server keeps each player's budgets under it across reconnects.
	[[nodiscard]] virtual std::uint64_t Identity(PeerId) const { return 0; }

	// Where the peer comes from, for what is limited by place (GuessPace): the account, or the address without its port. Never
	// logged. The same for everyone who comes through one tunnel or one house.
	[[nodiscard]] virtual std::uint64_t Source(PeerId a_peer) const { return Identity(a_peer); }

	// That identity's account as the transport knows it so far, for the host's own eyes: never logged. It can come late, so it
	// is asked for again.
	struct AccountInfo
	{
		std::string         name;         // a Steam name; "": not known
		std::optional<bool> steamFriend;  // on the host's friends list; none: not known
	};
	[[nodiscard]] virtual AccountInfo Account(PeerId) const { return {}; }
};
