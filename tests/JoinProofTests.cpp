#include "GuessPace.h"
#include "JoinProof.h"
#include "KeyMaker.h"
#include "ServerFixture.h"
#include "Test.h"
#include "Text.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <memory>
#include <string>
#include <thread>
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
	const auto key = JoinProof::DeriveKey("hunter2", salt, 1000).value();
	const auto nonce = Bytes("a nonce of the right size 32 byt");
	const auto answer = JoinProof::Answer(key, nonce).value();
	CHECK(JoinProof::Equal(answer, JoinProof::Answer(key, nonce).value()));
	CHECK(!JoinProof::Equal(answer, JoinProof::Answer(JoinProof::DeriveKey("hunter3", salt, 1000).value(), nonce).value()));
	CHECK(!JoinProof::Equal(answer, JoinProof::Answer(JoinProof::DeriveKey("hunter2", Bytes("fedcba9876543210"), 1000).value(), nonce).value()));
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
	const Protocol::Challenge msg{ 600000, std::vector<std::uint8_t>(16, 1), std::vector<std::uint8_t>(32, 2) };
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
		CHECK(f.Refused(peer, hello) == Text::FormatSent("reject.version", { { "you", version }, { "host", Protocol::VERSION } }));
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

TEST("join proof: a game answers neither too few rounds nor too many, and what a server asks for is one it answers")
{
	CHECK(JoinProof::RoundsOk(JoinProof::ROUNDS));
	CHECK(JoinProof::RoundsOk(Server::Options{}.passwordRounds));
	for (const std::uint32_t rounds : { 0u, 1u, JoinProof::LEAST_ROUNDS - 1, JoinProof::MOST_ROUNDS + 1, 0xFFFFFFFFu }) {
		CHECK(!JoinProof::RoundsOk(rounds));
	}
	const auto salt = Bytes("0123456789abcdef");
	CHECK(JoinProof::DeriveKey("hunter2", salt, 1000).value() != JoinProof::DeriveKey("hunter2", salt, 1001).value());
}

TEST("key maker: the newest key wanted is the one made, off this thread, and wanted again it is there")
{
	const auto salt = Bytes("0123456789abcdef");
	const auto wait = [](KeyMaker& a_keys) {
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
		while (!a_keys.Ready() && std::chrono::steady_clock::now() < until) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return a_keys.Ready();
	};
	// A key's making lasts until the test lets it go on (20 s at most), not for as long as many rounds take on this machine.
	struct Held
	{
		std::atomic<bool> goOn{ false };
		std::atomic<int>  begun{ 0 };
		std::atomic<int>  over{ 0 };
	};
	const auto held = std::make_shared<Held>();
	const auto derive = [held](std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_rounds) {
		++held->begun;
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (!held->goOn && std::chrono::steady_clock::now() < until) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		auto key = JoinProof::DeriveKey(a_password, a_salt, a_rounds);
		++held->over;
		return key;
	};
	KeyMaker keys{ derive };
	CHECK(!keys.Ready());
	keys.Want("first", salt, 1000);
	CHECK(!keys.Ready());
	keys.Want("second", salt, 1000);
	keys.Want("third", salt, 1000);
	CHECK(!keys.Ready());
	CHECK(held->over == 0);
	held->goOn = true;
	REQUIRE(wait(keys));
	CHECK(held->begun == 2);  // the second was never made
	CHECK(keys.Get() == JoinProof::DeriveKey("third", salt, 1000));
	keys.Want("third", salt, 1000);
	CHECK(keys.Ready());
	held->goOn = false;
	keys.Want("third", salt, 1001);
	CHECK(!keys.Ready());
	held->goOn = true;
	REQUIRE(wait(keys));
	CHECK(keys.Get() == JoinProof::DeriveKey("third", salt, 1001));
	held->goOn = false;
	KeyMaker{ derive }.Want("dropped", salt, 1000);  // still being made as it goes: nobody waits for it
	CHECK(held->over == 3);
	held->goOn = true;
}

TEST("guess pace: a few wrong ones are free, then each waits longer, to a limit; another source waits for none of it")
{
	using namespace std::chrono_literals;
	GuessPace  pace{ 1s };
	const auto t0 = GuessPace::Clock::now();
	for (int i = 1; i < GuessPace::FREE; ++i) {
		CHECK(!pace.Wrong(7, t0));
		CHECK(pace.MayLook(7, t0));
	}
	CHECK(pace.Wrong(7, t0));
	CHECK(!pace.MayLook(7, t0 + 999ms));
	CHECK(pace.MayLook(7, t0 + 1s));
	CHECK(pace.MayLook(8, t0));
	CHECK(!pace.Wrong(7, t0));
	CHECK(!pace.MayLook(7, t0 + 1999ms));
	CHECK(pace.MayLook(7, t0 + 2s));
	for (int i = 0; i < 2000; ++i) {
		CHECK(!pace.Wrong(7, t0));
	}
	CHECK(pace.MayLook(7, t0 + 5s));
	CHECK(!pace.Wrong(7, t0 + GuessPace::FORGET));  // forgotten since
	CHECK(pace.MayLook(7, t0 + GuessPace::FORGET));
	for (std::uint64_t source = 100; source < 100 + 2 * GuessPace::MAX_SOURCES; ++source) {
		(void)pace.Wrong(source, t0 + GuessPace::FORGET + 1s);
	}
	CHECK(pace.Size() == GuessPace::MAX_SOURCES);
}

TEST("password: its key is made beside the server's loop, and who answers meanwhile waits and gets in")
{
	// The making lasts until the test lets it go on (20 s at most), whatever the machine: millions of rounds instead can take
	// longer than the job has in the coverage build, which optimizes nothing.
	auto options = With("sweetroll");
	auto goOn = std::make_shared<std::atomic<bool>>(false);
	auto over = std::make_shared<std::atomic<bool>>(false);
	options.deriveKey = [goOn, over](std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_rounds) {
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (!*goOn && std::chrono::steady_clock::now() < until) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		*over = true;
		return JoinProof::DeriveKey(a_password, a_salt, a_rounds);
	};
	Fixture    f{ options };
	const auto bob = Fixture::MakeHello("Bob", 0xB0B);
	f.fake->Connect(1);
	f.fake->Deliver(1, Protocol::Encode(bob));
	const auto challenge = f.Challenged(1, std::chrono::seconds(10));
	REQUIRE(challenge);
	f.fake->Deliver(1, Fixture::Proved(bob, *challenge, "sweetroll"));
	CHECK(f.fake->Settle(std::chrono::seconds(5)));
	CHECK(!*over);  // challenged, and the answer heard, with the key still being made
	CHECK(Welcomes(f, 1) == 0u);
	*goOn = true;
	CHECK(f.fake->WaitFor(1, Fixture::Type(MT::kWelcome)));
}

TEST("password: after a few wrong ones a place's answers wait their turn, and a friend from there gets in all the same")
{
	auto options = With("sweetroll");
	options.guessWait = std::chrono::milliseconds(1500);  // well over what the three knocks below take
	Fixture          f{ options };
	constexpr PeerId FRIEND = 50;
	constexpr PeerId ELSEWHERE = 51;
	PeerId           peer = 1;
	for (; peer <= GuessPace::FREE; ++peer) {
		f.fake->SetSource(peer, 7);
		CHECK(f.RefusedWith(peer, Fixture::MakeHello("Mallory"), "guess") == Text::GetEnglish("reject.password"));
	}
	f.fake->SetSource(peer, 7);
	f.KnockWith(peer, Fixture::MakeHello("Mallory"), "guess");
	f.fake->SetSource(FRIEND, 7);
	f.KnockWith(FRIEND, Fixture::MakeHello("Bob", 0xB0B), "sweetroll");
	CHECK(f.JoinWith(ELSEWHERE, Fixture::MakeHello("Carol", 0xCA), "sweetroll"));  // from another address: at once
	CHECK(!f.fake->WaitFor(peer, Fixture::Type(MT::kReject), std::chrono::milliseconds(50)));
	CHECK(f.fake->WaitFor(FRIEND, Fixture::Type(MT::kWelcome)));
	CHECK(f.fake->WaitFor(peer, Fixture::Type(MT::kReject)));  // in its turn
}

TEST("password: one connection is asked a few times, not as often as it likes")
{
	Fixture    f{ With("sweetroll") };
	const auto hello = Protocol::Encode(Fixture::MakeHello("Mallory"));
	f.fake->Connect(1);
	for (int i = 0; i < 20; ++i) {
		f.fake->Deliver(1, hello);
	}
	CHECK(f.fake->WaitDisconnected(1, std::chrono::seconds(5)));
	const auto got = f.fake->Take(1);
	CHECK(std::ranges::count_if(got, [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kChallenge; }) == Server::Options::MAX_CHALLENGES);
}

TEST("password: the time for the hello begins again with the first challenge, and with no later one")
{
	auto options = With("sweetroll");
	options.helloTimeout = std::chrono::milliseconds(3000);
	Fixture    f{ options };
	const auto bob = Fixture::MakeHello("Bob", 0xB0B);
	f.fake->Connect(1);
	std::this_thread::sleep_for(std::chrono::milliseconds(1800));
	f.fake->Deliver(1, Protocol::Encode(bob));
	const auto challenge = f.Challenged(1);
	REQUIRE(challenge);
	std::this_thread::sleep_for(std::chrono::milliseconds(1800));  // a loading screen: 3.6 s since the connect
	f.fake->Deliver(1, Fixture::Proved(bob, *challenge, "sweetroll"));
	CHECK(f.fake->WaitFor(1, Fixture::Type(MT::kWelcome), std::chrono::seconds(5)));

	f.fake->Connect(2);
	f.fake->Deliver(2, Protocol::Encode(bob));
	REQUIRE(f.Challenged(2));
	std::this_thread::sleep_for(std::chrono::milliseconds(1500));
	const auto again = std::chrono::steady_clock::now();
	f.fake->Deliver(2, Protocol::Encode(bob));  // asks for another
	REQUIRE(f.Challenged(2));
	CHECK(f.fake->WaitDisconnected(2));
	CHECK(std::chrono::steady_clock::now() - again < options.helloTimeout);  // 1.5 s: as long again to spare, and before it
}

TEST("password: of the answers from a place that guesses, a few wait; the rest are told to come later")
{
	auto options = With("sweetroll");
	options.guessWait = std::chrono::milliseconds(60000);  // none has its turn in this test
	Fixture f{ options };
	PeerId  peer = 1;
	for (; peer <= GuessPace::FREE; ++peer) {
		f.fake->SetSource(peer, 7);
		CHECK(f.RefusedWith(peer, Fixture::MakeHello("Mallory"), "guess") == Text::GetEnglish("reject.password"));
	}
	const auto first = peer;
	for (int i = 0; i < Server::Options::MAX_WAITING_ANSWERS + 2; ++i, ++peer) {
		f.fake->SetSource(peer, 7);
		f.KnockWith(peer, Fixture::MakeHello("Mallory"), "guess");
		REQUIRE(f.fake->Settle());
	}
	for (auto held = first; held < peer; ++held) {
		const bool waits = held < first + Server::Options::MAX_WAITING_ANSWERS;
		const auto told = f.fake->WaitFor(held, Fixture::Type(MT::kReject), waits ? std::chrono::milliseconds(20) : std::chrono::milliseconds(5000));
		CHECK(told.has_value() != waits);
		if (told) {
			CHECK(Protocol::DecodeReject(*told)->reason == Text::GetEnglish("reject.many_waiting"));
		}
	}
	CHECK(f.JoinWith(90, Fixture::MakeHello("Carol", 0xCA), "sweetroll"));  // from elsewhere
}

TEST("password: a key that can't be made is no wrong password: it is logged, and made anew for the next to ask")
{
	auto options = With("sweetroll");
	auto fails = std::make_shared<std::atomic<bool>>(true);
	options.deriveKey = [fails](std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_rounds) {
		return *fails ? std::nullopt : JoinProof::DeriveKey(a_password, a_salt, a_rounds);
	};
	Fixture f{ options };
	CHECK(f.RefusedWith(1, Fixture::MakeHello("Bob", 0xB0B), "sweetroll") == Text::GetEnglish("reject.no_answer"));
	CHECK(f.LoggedSoon("server: the password's key could not be made"));
	*fails = false;
	CHECK(f.JoinWith(2, Fixture::MakeHello("Bob", 0xB0B), "sweetroll"));
}

TEST("password: an answer under the password the host has just changed is refused, and is no guess")
{
	auto options = With("sweetroll");
	options.guessWait = std::chrono::milliseconds(60000);
	Fixture f{ options };
	CHECK(f.JoinWith(80, Fixture::MakeHello("Ada", 0xADA), "sweetroll"));
	f.server.SetPassword("skeever");
	PeerId peer = 1;
	for (; peer <= 2 * GuessPace::FREE; ++peer) {
		f.fake->SetSource(peer, 7);
		CHECK(f.RefusedWith(peer, Fixture::MakeHello("Bob"), "sweetroll") == Text::GetEnglish("reject.password"));
	}
	f.fake->SetSource(peer, 7);
	CHECK(f.JoinWith(peer, Fixture::MakeHello("Bob", 0xB0B), "skeever"));  // at once
}
