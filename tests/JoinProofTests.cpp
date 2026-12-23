#include "JoinProof.h"
#include "ServerFixture.h"
#include "Test.h"
#include "Text.h"

#include <algorithm>
#include <format>
#include <string>
#include <vector>

// The session's password is proved, never sent (docs/DESIGN.md, "The password"): the hashing against its published
// vectors, and the server's challenge: a right answer, a wrong one, one said again, and nothing of it in the log.

namespace
{
	using MT = Protocol::MessageType;

	std::vector<std::uint8_t> Bytes(std::string_view a_text) { return { a_text.begin(), a_text.end() }; }

	std::string Hex(std::span<const std::uint8_t> a_bytes)
	{
		std::string out;
		for (const auto byte : a_bytes) {
			out += std::format("{:02x}", byte);
		}
		return out;
	}

	Server::Options With(std::string a_password)
	{
		Server::Options options;
		options.password = std::move(a_password);
		return options;
	}

	bool Holds(const std::vector<std::uint8_t>& a_packet, std::string_view a_text) { return !std::ranges::search(a_packet, Bytes(a_text)).empty(); }

	std::size_t Welcomes(Fixture& a_f, PeerId a_peer)
	{
		return static_cast<std::size_t>(std::ranges::count_if(a_f.fake->Take(a_peer), [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kWelcome; }));
	}
}

TEST("join proof: HMAC-SHA256 gives the RFC 4231 test vectors")
{
	CHECK(Hex(JoinProof::Hmac(std::vector<std::uint8_t>(20, 0x0b), Bytes("Hi There")).value()) == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
	CHECK(Hex(JoinProof::Hmac(Bytes("Jefe"), Bytes("what do ya want for nothing?")).value()) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
	// A key longer than a block, and a message longer than one.
	CHECK(Hex(JoinProof::Hmac(std::vector<std::uint8_t>(131, 0xaa),
			  Bytes("This is a test using a larger than block-size key and a larger than block-size data. The key needs to be hashed before being used by the HMAC algorithm."))
				  .value()) == "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2");
}

TEST("join proof: PBKDF2-HMAC-SHA256 gives the known test vectors")
{
	std::array<std::uint8_t, 32> out{};
	REQUIRE(JoinProof::Pbkdf2("password", Bytes("salt"), 1, out));
	CHECK(Hex(out) == "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
	REQUIRE(JoinProof::Pbkdf2("password", Bytes("salt"), 4096, out));
	CHECK(Hex(out) == "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
	std::array<std::uint8_t, 40> longer{};  // more than one block of output
	REQUIRE(JoinProof::Pbkdf2("passwordPASSWORDpassword", Bytes("saltSALTsaltSALTsaltSALTsaltSALTsalt"), 4096, longer));
	CHECK(Hex(longer) == "348c89dbcbd32b2f32d814b8116e84cf2b17347ebc1800181c4e2a1fb8dd53e1c635518c7dac47e9");
}

TEST("join proof: the answer follows the password, the salt and the nonce; random bytes differ; Equal looks at every byte")
{
	const auto salt = Bytes("0123456789abcdef");
	const auto key = JoinProof::DeriveKey("hunter2", salt).value();
	const auto nonce = Bytes("a nonce of the right size 32 byt");
	const auto answer = JoinProof::Answer(key, nonce).value();
	CHECK(JoinProof::Equal(answer, JoinProof::Answer(key, nonce).value()));
	CHECK(!JoinProof::Equal(answer, JoinProof::Answer(JoinProof::DeriveKey("hunter3", salt).value(), nonce).value()));
	CHECK(!JoinProof::Equal(answer, JoinProof::Answer(JoinProof::DeriveKey("hunter2", Bytes("fedcba9876543210")).value(), nonce).value()));
	CHECK(!JoinProof::Equal(answer, JoinProof::Answer(key, Bytes("another nonce, also of 32 bytes.")).value()));
	JoinProof::Nonce a{};
	JoinProof::Nonce b{};
	REQUIRE(JoinProof::Random(a));
	REQUIRE(JoinProof::Random(b));
	CHECK(a != b);
	b = a;
	CHECK(JoinProof::Equal(a, b));
	b.back() ^= 1;
	CHECK(!JoinProof::Equal(a, b));
	CHECK(!JoinProof::Equal(std::span<const std::uint8_t>{ a }.first(31), a));
}

TEST("join proof: a challenge reads back, cut short it doesn't, and its sizes are those of the proof code")
{
	static_assert(Protocol::CHALLENGE_SALT_SIZE == JoinProof::SALT_SIZE && Protocol::CHALLENGE_NONCE_SIZE == JoinProof::NONCE_SIZE &&
				  Protocol::CHALLENGE_PROOF_SIZE == JoinProof::PROOF_SIZE && static_cast<int>(MT::kChallenge) == 236);
	const Protocol::Challenge msg{ std::vector<std::uint8_t>(16, 1), std::vector<std::uint8_t>(32, 2) };
	auto                      packet = Protocol::Encode(msg);
	CHECK(Protocol::DecodeChallenge(packet) == msg);
	for (std::size_t n = 0; n < packet.size(); ++n) {
		CHECK(!Protocol::DecodeChallenge(std::span{ packet.data(), n }));
	}
	packet.push_back(0);
	CHECK(!Protocol::DecodeChallenge(packet));
}

TEST("password: a friend over Steam and one by address both prove it, and neither it nor the answer is said or logged")
{
	Fixture f{ With("sweetroll") };
	f.fake->SetIdentity(1, 0x0110000100000B0B);  // through Steam
	std::vector<std::string> secrets{ "sweetroll" };
	for (const PeerId peer : { PeerId{ 1 }, PeerId{ 2 } }) {
		const auto hello = Fixture::MakeHello("Bob", 0xB0B + peer);
		f.fake->Connect(peer);
		f.fake->Deliver(peer, Protocol::Encode(hello));
		const auto challenge = f.Challenged(peer);
		REQUIRE(challenge);
		const auto again = Fixture::Proved(hello, *challenge, "sweetroll");
		CHECK(!Holds(again, "sweetroll"));
		f.fake->Deliver(peer, again);
		CHECK(f.fake->WaitFor(peer, Fixture::Type(MT::kWelcome)));
		secrets.push_back(Hex(challenge->salt));
		secrets.push_back(Hex(challenge->nonce));
		secrets.push_back(Hex(Protocol::DecodeHello(again)->proof));
	}
	for (const auto& secret : secrets) {
		CHECK(!f.Logged(secret));
	}
}

TEST("password: a wrong answer is refused in the words of a wrong password")
{
	Fixture f{ With("sweetroll") };
	CHECK(f.RefusedWith(1, Fixture::MakeHello("Bob"), "sweetrol") == Text::GetEnglish("reject.password"));
	CHECK(f.fake->WaitDisconnected(1));
	CHECK(f.LoggedSoon("server: refused fake 1: wrong password"));
	CHECK(f.server.Players() == 0);
}

TEST("password: an answer heard on the way is good for nobody else, nor twice")
{
	Fixture    f{ With("sweetroll") };
	const auto bob = Fixture::MakeHello("Bob", 0xB0B);
	f.fake->Connect(1);
	f.fake->Deliver(1, Protocol::Encode(bob));
	const auto first = f.Challenged(1);
	REQUIRE(first);
	const auto heard = Fixture::Proved(bob, *first, "sweetroll");
	f.fake->Deliver(1, heard);
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kWelcome)));

	// Said at once on another connection it answers nothing: that one is asked for its own.
	f.fake->Connect(2);
	f.fake->Deliver(2, heard);
	const auto second = f.Challenged(2);
	REQUIRE(second);
	CHECK(second->nonce != first->nonce);
	CHECK(Welcomes(f, 2) == 0);
	// ... and said to that one, it is a wrong password.
	f.fake->Deliver(2, heard);
	const auto packet = f.fake->WaitFor(2, Fixture::Type(MT::kReject));
	REQUIRE(packet);
	CHECK(Protocol::DecodeReject(*packet)->reason == Text::GetEnglish("reject.password"));
	CHECK(Welcomes(f, 2) == 0);
}

TEST("password: another version of the mod is told so first, and is asked nothing")
{
	Fixture f{ With("sweetroll") };
	for (const std::uint16_t version : { Protocol::VERSION - 1, Protocol::VERSION + 1 }) {
		auto hello = Fixture::MakeHello("Old");
		hello.version = version;
		const PeerId peer = version;
		CHECK(f.Refused(peer, hello) == Text::FormatEnglish("reject.version", { { "you", version }, { "host", Protocol::VERSION } }));
		CHECK(!f.Challenged(peer, std::chrono::milliseconds(50)));
	}
}

TEST("password: one changed while a friend answers, or waits for the host's word, is the new one")
{
	auto options = With("sweetroll");
	options.hostIdentity = 0xA1;
	options.askToJoin = true;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.JoinWith(1, Fixture::MakeHello("Host", 0xA1), "sweetroll"));
	const auto bob = Fixture::MakeHello("Bob", 0xB0B);
	f.fake->Connect(2);
	f.fake->Deliver(2, Protocol::Encode(bob));
	const auto challenge = f.Challenged(2);
	REQUIRE(challenge);
	const auto carol = Fixture::MakeHello("Carol", 0xCA);
	f.KnockWith(3, carol, "sweetroll");
	REQUIRE(f.fake->WaitFor(3, Fixture::Type(MT::kJoinWait)));
	f.server.SetPassword("mead");
	f.fake->Deliver(2, Fixture::Proved(bob, *challenge, "sweetroll"));
	const auto refused = f.fake->WaitFor(2, Fixture::Type(MT::kReject));
	REQUIRE(refused);
	CHECK(Protocol::DecodeReject(*refused)->reason == Text::GetEnglish("reject.password"));
	const auto list = f.fake->WaitFor(1, Fixture::Type(MT::kJoinRequests));
	REQUIRE(list);
	const auto requests = Protocol::DecodeJoinRequests(*list);
	REQUIRE(requests);
	REQUIRE(requests->requests.size() == 1u);
	f.fake->Deliver(1, Protocol::Encode(Protocol::JoinAnswer{ requests->requests[0].number, Protocol::JoinVerdict::kLetIn }));
	const auto late = f.fake->WaitFor(3, Fixture::Type(MT::kReject));
	REQUIRE(late);
	CHECK(Protocol::DecodeReject(*late)->reason == Text::GetEnglish("reject.password"));
}

TEST("password: one who hears the challenge and says nothing is dropped as one who never said hello")
{
	auto options = With("sweetroll");
	options.helloTimeout = std::chrono::milliseconds(100);
	Fixture f{ options };
	f.fake->Connect(1);
	f.fake->Deliver(1, Protocol::Encode(Fixture::MakeHello("Bob")));
	REQUIRE(f.Challenged(1));
	CHECK(f.fake->WaitDisconnected(1));
}
