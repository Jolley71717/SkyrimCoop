#pragma once

// A running Server the tests talk to through a FakeTransport: they connect players, send packets as them and read
// what the server sent back. The server also binds a UDP port (it always does): a random one on this machine only,
// which ServerEnetTests.cpp connects to with a real ENet client.

#include "FakeTransport.h"
#include "JoinProof.h"
#include "Protocol.h"
#include "Server.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

struct Fixture
{
	using MT = Protocol::MessageType;

	std::mutex               logMutex;
	std::vector<std::string> logLines;
	std::atomic<bool>        logFails{ false };  // no line can be written
	Server                   server{ [this](std::string_view a_line) {
		if (logFails) {
			throw std::runtime_error("put in by the test");
		}
		std::lock_guard lock{ logMutex };
		logLines.emplace_back(a_line);
	} };
	FakeTransport*           fake = nullptr;
	std::uint16_t            udpPort = 0;

	explicit Fixture(Server::Options a_options = {})
	{
		a_options.udpLoopbackOnly = true;
		if (a_options.passwordRounds == JoinProof::ROUNDS) {
			a_options.passwordRounds = 50;  // the real number is for guessers; in the coverage build, which optimizes nothing, even 1000 take a good part of a second
		}
		// Another program (or another run of the tests) may hold the port picked: try others.
		std::random_device random;
		for (int attempt = 0; attempt < 50 && !fake; ++attempt) {
			a_options.port = static_cast<std::uint16_t>(40000 + random() % 20000);
			auto       transport = std::make_unique<FakeTransport>();
			const auto raw = transport.get();
			std::vector<std::unique_ptr<ServerTransport>> extra;
			extra.push_back(std::move(transport));
			if (server.Start(a_options, std::move(extra))) {
				fake = raw;
				udpPort = a_options.port;
			}
		}
		REQUIRE(fake);
	}

	~Fixture() { server.Stop(); }

	static constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	static Protocol::Hello MakeHello(std::string a_name, std::uint64_t a_identity = 0)
	{
		Protocol::Hello hello;
		hello.contentHash = 0x1234;
		hello.name = std::move(a_name);
		hello.identity = a_identity;
		return hello;
	}

	// Connects a_peer and says hello as it. The welcome, or nothing when the server did not send one in time
	// (a refusal stays queued for the test to read).
	std::optional<Protocol::Welcome> Join(PeerId a_peer, const Protocol::Hello& a_hello, std::chrono::milliseconds a_timeout = std::chrono::seconds(30), bool a_houses = true)
	{
		fake->Connect(a_peer);
		fake->Deliver(a_peer, Protocol::Encode(a_hello));
		const auto packet = fake->WaitFor(a_peer, Type(MT::kWelcome), a_timeout);
		if (packet && a_houses) {
			fake->Deliver(a_peer, Protocol::Encode(Protocol::HouseClaim{}));  // as each game does: no house, before it hears of any loot
		}
		return packet ? Protocol::DecodeWelcome(*packet) : std::nullopt;
	}

	// Connects a_peer, says hello as it and returns the refusal's reason (empty when none came in time).
	std::string Refused(PeerId a_peer, const Protocol::Hello& a_hello)
	{
		fake->Connect(a_peer);
		fake->Deliver(a_peer, Protocol::Encode(a_hello));
		const auto packet = fake->WaitFor(a_peer, Type(MT::kReject));
		const auto reject = packet ? Protocol::DecodeReject(*packet) : std::nullopt;
		return reject ? reject->reason : std::string{};
	}

	// a_hello said again with the answer to a_challenge under a_password, as a game says it.
	static std::vector<std::uint8_t> Proved(Protocol::Hello a_hello, const Protocol::Challenge& a_challenge, std::string_view a_password)
	{
		const auto key = JoinProof::DeriveKey(a_password, a_challenge.salt, a_challenge.rounds);
		const auto answer = key ? JoinProof::Answer(*key, a_challenge.nonce) : std::nullopt;
		REQUIRE(answer);
		a_hello.proof.assign(answer->begin(), answer->end());
		return Protocol::Encode(a_hello);
	}

	std::optional<Protocol::Challenge> Challenged(PeerId a_peer, std::chrono::milliseconds a_timeout = std::chrono::seconds(30))
	{
		const auto packet = fake->WaitFor(a_peer, Type(MT::kChallenge), a_timeout);
		return packet ? Protocol::DecodeChallenge(*packet) : std::nullopt;
	}

	// Connects a_peer and says hello as it to a session with a password, answering the challenge under a_password.
	void KnockWith(PeerId a_peer, const Protocol::Hello& a_hello, std::string_view a_password)
	{
		fake->Connect(a_peer);
		fake->Deliver(a_peer, Protocol::Encode(a_hello));
		const auto challenge = Challenged(a_peer);
		REQUIRE(challenge);
		fake->Deliver(a_peer, Proved(a_hello, *challenge, a_password));
	}

	std::optional<Protocol::Welcome> JoinWith(PeerId a_peer, const Protocol::Hello& a_hello, std::string_view a_password)
	{
		KnockWith(a_peer, a_hello, a_password);
		const auto packet = fake->WaitFor(a_peer, Type(MT::kWelcome));
		return packet ? Protocol::DecodeWelcome(*packet) : std::nullopt;
	}

	std::string RefusedWith(PeerId a_peer, const Protocol::Hello& a_hello, std::string_view a_password)
	{
		KnockWith(a_peer, a_hello, a_password);
		const auto packet = fake->WaitFor(a_peer, Type(MT::kReject));
		const auto reject = packet ? Protocol::DecodeReject(*packet) : std::nullopt;
		return reject ? reject->reason : std::string{};
	}

	std::vector<std::string> LogLines()
	{
		std::lock_guard lock{ logMutex };
		return logLines;
	}

	bool Logged(std::string_view a_text)
	{
		std::lock_guard lock{ logMutex };
		return std::ranges::any_of(logLines, [&](const std::string& a_line) { return a_line.find(a_text) != std::string::npos; });
	}

	// What the server's guards kept from going further (common/Server.cpp): the first such line, or none. A test that puts no failure in
	// wants none: an error there no longer ends the program.
	std::string Guarded()
	{
		std::lock_guard lock{ logMutex };
		const auto      it = std::ranges::find_if(logLines, [](const std::string& a_line) { return a_line.contains("failed and is left out") || a_line.contains("as it can't go on"); });
		return it != logLines.end() ? *it : std::string{};
	}

	// The server logs from its own thread: waits up to a_timeout for a line that holds a_text.
	bool LoggedSoon(std::string_view a_text, std::chrono::milliseconds a_timeout = std::chrono::seconds(30))
	{
		const auto deadline = std::chrono::steady_clock::now() + a_timeout;
		while (!Logged(a_text)) {
			if (std::chrono::steady_clock::now() >= deadline) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return true;
	}
};
