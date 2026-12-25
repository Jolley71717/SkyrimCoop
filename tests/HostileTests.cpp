// Packets no game would send: every message the protocol knows, cut short, padded and broken, through the decoders and through
// what a game does with what they let through (a server is sent them in HostileServerTests.cpp). A small fixed set, for every
// run of the tests; the long search is tools/fuzz. What that finds gets its packet as a test here.
//
// These tests see a wrong answer, a crash and an exception. A read a few bytes past the end can go unseen, as nothing in an
// ordinary build looks for it: tools/fuzz builds the same tests with the checkers that do.

#include "Hostile.h"
#include "MessageReaders.h"
#include "SourceTree.h"

#include <set>

namespace
{
	using Hostile::Bytes;
	using Hostile::Samples;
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
	for (const auto& [name, packet, decode, bare] : Samples()) {
		if (bare) {
			continue;  // no decoder to test: HostileServerTests.cpp asks the server
		}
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
	Test::Print("  seed %u\n", Hostile::SEED);
	for (const auto& sample : Samples()) {
		auto        random = Hostile::RandomFor(sample.name);
		std::size_t read = 0;
		for (int turn = 0; turn < 100; ++turn) {
			const auto packet = Hostile::Broken(sample.packet, random);
			read += packet != sample.packet && sample.decode(packet);
			if (const auto wrong = MessageReaders::Read(packet); !wrong.empty()) {
				Test::Fail(__FILE__, __LINE__, std::format("{}: {}: {}", sample.name, wrong, Hostile::Hex(packet)));
			}
		}
		// Some are still read, or the rules behind that decoder had nothing broken to deal with.
		if (sample.packet.size() > 1 && read == 0) {
			Test::Fail(__FILE__, __LINE__, std::format("{}: none of its broken packets is read", sample.name));
		}
		Test::Checked();
	}
}
