// Packets no game would send: every message the protocol knows, cut short, padded and broken, through the decoders, through
// what a game does with what they let through, and at a server with others in it. A small fixed set, for every run of the
// tests; the long search is tools/fuzz. What that finds gets its packet as a test here.

#include "MessageReaders.h"
#include "ProtocolSamples.h"
#include "ServerFixture.h"
#include "SourceTree.h"

#include <array>
#include <format>
#include <random>
#include <set>

namespace
{
	using ProtocolSamples::Bytes;
	using MT = Protocol::MessageType;

	constexpr std::uint32_t SEED = 20261224;

	const std::vector<ProtocolSamples::Sample>& Samples()
	{
		static const auto samples = ProtocolSamples::Samples();
		return samples;
	}

	std::string Hex(const Bytes& a_packet)
	{
		std::string out;
		for (std::size_t i = 0; i < a_packet.size() && i < 200; ++i) {
			out += std::format("{:02x}", a_packet[i]);
		}
		return out + (a_packet.size() > 200 ? "..." : "");
	}

	// a_packet as something broken: its type stays, or it would be another sample's turn.
	Bytes Broken(Bytes a_packet, std::minstd_rand& a_random)
	{
		const auto below = [&](std::size_t a_n) { return static_cast<std::size_t>(a_random()) % a_n; };
		const auto put = [&](std::initializer_list<std::uint8_t> a_bytes) {
			if (a_packet.size() > a_bytes.size()) {
				std::ranges::copy(a_bytes, a_packet.begin() + static_cast<std::ptrdiff_t>(1 + below(a_packet.size() - a_bytes.size())));
			}
		};
		for (auto times = 1 + below(3); times > 0; --times) {
			switch (below(9)) {
			case 0:  // a bit
				if (a_packet.size() > 1) {
					a_packet[1 + below(a_packet.size() - 1)] ^= static_cast<std::uint8_t>(1u << below(8));
				}
				break;
			case 1:  // any byte
				put({ static_cast<std::uint8_t>(a_random() >> 8) });
				break;
			case 2:  // cut short
				a_packet.resize(1 + below(a_packet.size()));
				break;
			case 3:  // too long
				for (auto more = 1 + below(40); more > 0; --more) {
					a_packet.push_back(static_cast<std::uint8_t>(a_random() >> 8));
				}
				break;
			case 4:  // a count or a length past all there is
				put({ 0xFF, 0xFF });
				break;
			case 5:  // not a number
				put({ 0x00, 0x00, 0xC0, 0x7F });
				break;
			case 6:  // infinite, either way
				put({ 0x00, 0x00, 0x80, static_cast<std::uint8_t>(below(2) == 0 ? 0x7F : 0xFF) });
				break;
			case 7:  // no UTF-8, and an end of a text inside it
				put({ 0xC3, 0x28, 0x00 });
				break;
			default:  // the greatest number there is
				put({ 0xFF, 0xFF, 0xFF, 0xFF });
				break;
			}
		}
		return a_packet;
	}
}

TEST("hostile: every message type has a sample, and nothing else has")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "common" / "Protocol.h"));
	const auto from = code.find("enum class MessageType");
	REQUIRE(from != std::string::npos);
	const auto    body = code.substr(from, code.find("};", from) - from);
	std::set<int> types, sampled;
	for (auto at = body.find('='); at != std::string::npos; at = body.find('=', at + 1)) {
		types.insert(std::atoi(body.c_str() + at + 1));
	}
	for (const auto& sample : Samples()) {
		sampled.insert(sample.packet[0]);
	}
	CHECK(types.size() > 100);
	for (const auto type : types) {
		if (!sampled.contains(type)) {
			Test::Fail(__FILE__, __LINE__, std::format("message type {} has no sample in tests/ProtocolSamples.h", type));
		}
	}
	CHECK(types == sampled);
}

TEST("hostile: each sample is read whole, and neither cut short nor with a byte more")
{
	for (const auto& [name, packet, decode] : Samples()) {
		if (!decode(packet)) {
			Test::Fail(__FILE__, __LINE__, std::format("{}: the sample itself is not read", name));
		}
		for (std::size_t size = 0; size < packet.size(); ++size) {
			if (decode(Bytes(packet.begin(), packet.begin() + static_cast<std::ptrdiff_t>(size)))) {
				Test::Fail(__FILE__, __LINE__, std::format("{}: read with {} of its {} bytes", name, size, packet.size()));
			}
		}
		auto longer = packet;
		longer.push_back(0);
		if (decode(longer)) {
			Test::Fail(__FILE__, __LINE__, std::format("{}: read with a byte too many", name));
		}
		const auto wrong = MessageReaders::Read(packet);
		if (!wrong.empty()) {
			Test::Fail(__FILE__, __LINE__, std::format("{}: {}", name, wrong));
		}
		Test::Checked();
	}
}

TEST("hostile: broken packets of every type go through the decoders and the rules behind them")
{
	Test::Print("  seed %u\n", SEED);
	std::minstd_rand random{ SEED };
	std::size_t      read = 0;
	for (const auto& sample : Samples()) {
		for (int turn = 0; turn < 60; ++turn) {
			const auto packet = Broken(sample.packet, random);
			read += sample.decode(packet);
			if (const auto wrong = MessageReaders::Read(packet); !wrong.empty()) {
				Test::Fail(__FILE__, __LINE__, std::format("{}: {}: {}", sample.name, wrong, Hex(packet)));
			}
		}
	}
	CHECK(read > Samples().size());  // some still read, so the rules had their turn
}

TEST("hostile: a player and a stranger send every message broken, and the others notice nothing")
{
	constexpr std::uint64_t HOST = 0x1122334455667788ull;
	Server::Options         options;
	options.hostIdentity = HOST;
	Fixture f{ options };
	f.fake->SetLocal(1);
	const auto hello = [](std::string a_name, std::uint64_t a_identity) {
		auto msg = Fixture::MakeHello(std::move(a_name), a_identity);
		msg.plugins = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp" }, { "L.esl" });
		return msg;
	};
	REQUIRE(f.Join(1, hello("Host", HOST)));
	REQUIRE(f.Join(2, hello("Friend", 2)));
	REQUIRE(f.Join(3, hello("Hostile", 3)));
	f.fake->Connect(4);

	Test::Print("  seed %u\n", SEED);
	std::minstd_rand random{ SEED };
	for (const auto& sample : Samples()) {
		f.fake->Deliver(3, sample.packet);
		for (const PeerId peer : { 3, 3, 3, 4 }) {
			// The stranger's hello is broken in its own way each time too: whether it is let in is not looked at.
			f.fake->Deliver(peer, Broken(sample.packet, random));
		}
	}
	REQUIRE(f.fake->Settle());

	f.fake->Deliver(2, Protocol::Encode(Protocol::Heartbeat{ 0xBEEF }, MT::kHeartbeat));
	CHECK(f.fake->WaitFor(2, Fixture::Type(MT::kHeartbeatAck)));
	std::size_t heard = 0;
	for (const PeerId peer : { 1, 2, 3, 4 }) {
		for (const auto& packet : f.fake->Take(peer)) {
			++heard;
			if (!ProtocolSamples::ReadsFromServer(Samples(), packet)) {
				Test::Fail(__FILE__, __LINE__, std::format("peer {} was sent what no game reads: {}", peer, Hex(packet)));
			}
			if (const auto wrong = MessageReaders::Read(packet); !wrong.empty()) {
				Test::Fail(__FILE__, __LINE__, std::format("peer {} was sent this: {}: {}", peer, wrong, Hex(packet)));
			}
		}
	}
	CHECK(heard > 50);
	CHECK(!f.fake->Disconnected(1));
	CHECK(!f.fake->Disconnected(2));
}
