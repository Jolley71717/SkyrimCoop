#include "steam/SteamTransport.h"

#include "Protocol.h"
#include "Redact.h"
#include "steam/Steam.h"

namespace SteamTransport
{
	namespace
	{
		using Clock = SteamLink::Clock;

		constexpr auto CONNECT_TIMEOUT = 30s;    // includes waiting for the host to accept
		constexpr std::size_t MAX_MESSAGE_SIZE = Protocol::MAX_MESSAGE_SIZE;  // Steam's limit for one message
		constexpr int BATCH = 64;

		// A message Steam did not take is said in the log (at most one line every few seconds, with how many since), so a
		// join that is never answered shows whether the host's game failed to send (2026-12-19: nothing said either way).
		void SaySendFailed(SteamApi::SteamId a_to, int a_channel, std::size_t a_size, bool a_reliable, int a_result)
		{
			static std::mutex        lock;
			static Clock::time_point next{};
			static std::uint64_t     unsaid = 0;
			std::scoped_lock         l{ lock };
			const auto               now = Clock::now();
			if (now < next) {
				++unsaid;
				return;
			}
			next = now + 5s;
			logs::warn("Steam: a {} message of {} bytes on channel {} to {} was not sent (EResult {}{}){}", a_reliable ? "reliable" : "unreliable", a_size, a_channel,
				Redact::Alias(a_to), a_result, a_result == 0 ? ", over the size limit" : "",
				unsaid ? std::format("; {} more not sent before it", std::exchange(unsaid, 0)) : std::string{});
		}

		bool SendTo(const SteamApi::Api* a_api, SteamApi::SteamId a_to, int a_channel, std::span<const std::uint8_t> a_data, bool a_reliable)
		{
			if (a_data.empty()) {
				return false;
			}
			if (a_data.size() > MAX_MESSAGE_SIZE) {
				SaySendFailed(a_to, a_channel, a_data.size(), a_reliable, 0);
				return false;
			}
			const auto identity = SteamApi::IdentityOf(a_to);
			const int  flags = SteamApi::SEND_AUTO_RESTART_BROKEN_SESSION |
			                  (a_reliable ? SteamApi::SEND_RELIABLE : SteamApi::SEND_UNRELIABLE | SteamApi::SEND_NO_NAGLE);
			const int result = a_api->SendMessageToUser(a_api->messages, &identity, a_data.data(), static_cast<std::uint32_t>(a_data.size()), flags, a_channel);
			if (result != 1) {  // k_EResultOK
				SaySendFailed(a_to, a_channel, a_data.size(), a_reliable, result);
				return false;
			}
			return true;
		}

		// Calls a_fn(message) for every waiting message on a channel, then releases them.
		template <class Fn>
		void Drain(const SteamApi::Api* a_api, int a_channel, Fn&& a_fn)
		{
			SteamApi::NetworkingMessage* messages[BATCH];
			int                          count = 0;
			do {
				count = a_api->ReceiveMessagesOnChannel(a_api->messages, a_channel, messages, BATCH);
				for (int i = 0; i < count; ++i) {
					a_fn(*messages[i]);
					a_api->ReleaseMessage(messages[i]);
				}
			} while (count == BATCH);
		}

		std::span<const std::uint8_t> Payload(const SteamApi::NetworkingMessage& a_message)
		{
			if (!a_message.data || a_message.size <= 0) {
				return {};
			}
			return { static_cast<const std::uint8_t*>(a_message.data), static_cast<std::size_t>(a_message.size) };
		}
	}

	SteamApi::SteamId ParseAddress(std::string_view a_address)
	{
		constexpr auto PREFIX = "steam:"sv;
		if (!a_address.starts_with(PREFIX)) {
			return 0;
		}
		a_address.remove_prefix(PREFIX.size());
		SteamApi::SteamId id = 0;
		const auto [ptr, ec] = std::from_chars(a_address.data(), a_address.data() + a_address.size(), id);
		return ec == std::errc{} && ptr == a_address.data() + a_address.size() ? id : 0;
	}

	std::string FormatAddress(SteamApi::SteamId a_id)
	{
		return std::format("steam:{}", a_id);
	}
}

using namespace SteamTransport;

SteamServerTransport::SteamServerTransport(std::size_t a_maxPeers) :
	link(a_maxPeers)
{}

SteamServerTransport::~SteamServerTransport()
{
	Close();
}

void SteamServerTransport::Apply(SteamLink::Out& a_out)
{
	const auto api = SteamApi::Loaded();
	if (!api) {
		return;
	}
	for (const auto& [to, control] : a_out.controls) {
		SendTo(api, to, CHANNEL_CONTROL_TO_CLIENT, control, true);
	}
	for (const auto id : a_out.closes) {
		const auto identity = SteamApi::IdentityOf(id);
		api->CloseSessionWithUser(api->messages, &identity);
	}
	a_out = {};
}

void SteamServerTransport::Receive(int a_channel, Clock::time_point a_now, std::vector<TransportEvent>& a_out)
{
	const auto     api = SteamApi::Loaded();
	SteamLink::Out out;
	Drain(api, a_channel, [&](const SteamApi::NetworkingMessage& a_message) {
		const auto from = SteamApi::SteamIdOf(a_message.peer);
		const auto payload = Payload(a_message);
		if (!from || payload.empty()) {
			return;
		}
		if (a_channel == CHANNEL_CONTROL_TO_SERVER) {
			link.OnControl(from, payload, a_now, a_out, out);
			Apply(out);  // a goodbye's session closed before the next message (a new connection's OPEN) is taken
			return;
		}
		// Data only counts from players whose connection is open (their OPEN came first, and was accepted).
		if (const auto peer = link.Data(from, a_now)) {
			a_out.push_back({ TransportEvent::Type::kPacket, *peer, { payload.begin(), payload.end() } });
		}
	});
}

void SteamServerTransport::Poll(std::vector<TransportEvent>& a_out, int)
{
	const auto     now = Clock::now();
	SteamLink::Out out;
	const auto     api = SteamApi::Loaded();
	if (api) {
		// Data before control, so a goodbye is handled after the packets sent before it.
		Receive(CHANNEL_TO_SERVER, now, a_out);
		Receive(CHANNEL_CONTROL_TO_SERVER, now, a_out);
	}
	link.Tick(now, a_out, out);
	Apply(out);
	if (link.Replaced() != reported) {
		reported = link.Replaced();
		logs::info("SteamServer: a player opened a new connection while its old one was still held: the old one ended ({} so far)", reported);
	}
}

void SteamServerTransport::Send(PeerId a_peer, std::span<const std::uint8_t> a_data, bool a_reliable)
{
	const auto api = SteamApi::Loaded();
	if (const auto to = link.SendTo(a_peer); api && to) {
		SendTo(api, to, CHANNEL_TO_CLIENT, a_data, a_reliable);
	}
}

void SteamServerTransport::Disconnect(PeerId a_peer)
{
	SteamLink::Out out;
	link.Disconnect(a_peer, Clock::now(), out);
	Apply(out);
}

void SteamServerTransport::Close()
{
	SteamLink::Out out;
	link.Close(out);
	out.closes.clear();  // the sessions are left to expire, so the goodbyes still go out
	Apply(out);
}

std::string SteamServerTransport::Describe(PeerId a_peer) const
{
	const auto id = link.SteamIdOf(a_peer);
	return id ? "steam " + Redact::Alias(id) : "steam ?";
}

std::uint64_t SteamServerTransport::Identity(PeerId a_peer) const
{
	return link.SteamIdOf(a_peer);
}

ServerTransport::AccountInfo SteamServerTransport::Account(PeerId a_peer) const
{
	auto account = Steam::AccountOf(link.SteamIdOf(a_peer));  // read on the main thread: this is the server's
	return { std::move(account.name), account.steamFriend };
}

void SteamClient::Run(std::string a_address, std::uint16_t)
{
	const auto api = SteamApi::Loaded();
	const auto host = ParseAddress(a_address);
	if (!api || !host) {
		logs::error("SteamClient: can't connect to {} ({})", host ? Redact::Alias(host) : "that address"s, api ? "bad address" : "Steam isn't running");
		Finish();
		return;
	}

	// What an earlier connection to this host left in our queues (a keepalive the host sent it, its last packets) is not
	// this connection's: let go before anything is sent. SteamLink::Joiner turns away the rest still on its way.
	std::size_t stale = 0;
	for (const auto channel : { CHANNEL_TO_CLIENT, CHANNEL_CONTROL_TO_CLIENT }) {
		Drain(api, channel, [&](const SteamApi::NetworkingMessage&) { ++stale; });
	}
	if (stale != 0) {
		logs::info("SteamClient: let go {} message(s) left from an earlier connection", stale);
	}

	SteamLink::Joiner link{ SteamLink::NewNumber() };
	const auto        started = Clock::now();
	auto              lastHeard = started;
	bool              connected = false;
	bool              hostClosed = false;
	bool              lost = false;

	const auto receiveData = [&](Clock::time_point a_now) {
		Drain(api, CHANNEL_TO_CLIENT, [&](const SteamApi::NetworkingMessage& a_message) {
			const auto payload = Payload(a_message);
			if (SteamApi::SteamIdOf(a_message.peer) != host || payload.empty() || !connected) {
				return;
			}
			lastHeard = a_now;
			Push({ Event::Type::kPacket, { payload.begin(), payload.end() } });
		});
	};

	while (!stopRequested) {
		const auto now = Clock::now();

		auto pending = TakeOutgoing();
		if (connected) {
			for (const auto& packet : pending) {
				SendTo(api, host, CHANNEL_TO_SERVER, packet.data, packet.reliable);
			}
		}
		if (const auto control = link.Due(now)) {
			SendTo(api, host, CHANNEL_CONTROL_TO_SERVER, *control, true);
		}

		// Data before control, so a rejection is shown before the goodbye that follows it.
		receiveData(now);
		Drain(api, CHANNEL_CONTROL_TO_CLIENT, [&](const SteamApi::NetworkingMessage& a_message) {
			if (SteamApi::SteamIdOf(a_message.peer) != host) {
				return;
			}
			switch (link.OnControl(Payload(a_message))) {
			case SteamLink::Joiner::Heard::kAccepted:
				lastHeard = now;
				connected = true;
				status = Status::kConnected;
				Push({ Event::Type::kConnected, {} });
				logs::info("SteamClient: connected to {}", Redact::Alias(host));
				break;
			case SteamLink::Joiner::Heard::kAlive:
				lastHeard = now;
				break;
			case SteamLink::Joiner::Heard::kHostClosed:
				lastHeard = now;
				hostClosed = true;
				break;
			case SteamLink::Joiner::Heard::kNothing:
				break;
			}
		});

		if (hostClosed) {
			receiveData(now);
			logs::info("SteamClient: host closed the connection");
			break;
		}
		if (!connected && now - started > CONNECT_TIMEOUT) {
			logs::warn("SteamClient: {} did not answer", Redact::Alias(host));
			break;
		}
		if (connected && now - lastHeard > SteamLink::TIMEOUT) {
			logs::warn("SteamClient: lost connection to {}", Redact::Alias(host));
			lost = true;
			break;
		}
		std::this_thread::sleep_for(2ms);
	}

	if (connected && !hostClosed) {
		SendTo(api, host, CHANNEL_CONTROL_TO_SERVER, link.Bye(lost), true);
	}
	Finish(hostClosed);
}
