#pragma once

#include "Transport.h"
#include "net/ClientConnection.h"
#include "steam/SteamApi.h"
#include "steam/SteamLink.h"

// Steam networking (ISteamNetworkingMessages): players address each other by Steam ID and traffic
// goes through Valve's relays, so nobody opens ports and nobody sees anyone's IP address.
//
// Each direction has a data channel and a control channel. How a connection opens, stays and ends on the control
// channel (an OPEN and its ACCEPT, keepalives, goodbyes, each connection told apart by its number) is SteamLink's.
namespace SteamTransport
{
	inline constexpr int CHANNEL_TO_SERVER = 0;
	inline constexpr int CHANNEL_TO_CLIENT = 1;
	inline constexpr int CHANNEL_CONTROL_TO_SERVER = 2;
	inline constexpr int CHANNEL_CONTROL_TO_CLIENT = 3;

	// "steam:<SteamID64>" -> the Steam ID, or 0.
	[[nodiscard]] SteamApi::SteamId ParseAddress(std::string_view a_address);
	[[nodiscard]] std::string       FormatAddress(SteamApi::SteamId a_id);
}

// The host's side: the session server reaches players connected over Steam through this.
class SteamServerTransport final : public ServerTransport
{
public:
	explicit SteamServerTransport(std::size_t a_maxPeers);
	~SteamServerTransport() override;

	void Poll(std::vector<TransportEvent>& a_out, int a_waitMs) override;
	void Send(PeerId a_peer, std::span<const std::uint8_t> a_data, bool a_reliable) override;
	void Disconnect(PeerId a_peer) override;
	void Close() override;
	[[nodiscard]] std::string Describe(PeerId a_peer) const override;
	[[nodiscard]] std::uint64_t Identity(PeerId a_peer) const override;
	[[nodiscard]] std::string AccountName(PeerId a_peer) const override;

private:
	void Receive(int a_channel, SteamLink::Clock::time_point a_now, std::vector<TransportEvent>& a_out);
	// Sends the control messages and closes the sessions the link asked for.
	void Apply(SteamLink::Out& a_out);

	SteamLink::Host link;
	std::uint64_t   reported = 0;  // connections replaced by a new one from the same player, said in the log
};

// A player's side: connects to a host's Steam ID ("steam:<id>").
class SteamClient final : public ClientConnection
{
public:
	~SteamClient() override { Disconnect(); }

private:
	void Run(std::string a_address, std::uint16_t a_defaultPort) override;
};
