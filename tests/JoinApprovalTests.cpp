#include "ServerFixture.h"
#include "Test.h"

#include "Text.h"

// The host is asked before a player is let in (kJoinRule, kJoinWait, kJoinRequests, kJoinAnswer): one who waits is told
// nothing of the session, and nothing of it changes, until the host lets them in.

namespace
{
	using MT = Protocol::MessageType;
	using Verdict = Protocol::JoinVerdict;
	using namespace std::chrono_literals;

	constexpr std::uint64_t HOST_GAME = 0xA1, BOB_GAME = 0xB0B, BOB_STEAM = 0x0110000100000B0B;
	constexpr auto          SOON = 80ms;  // long enough for a wrong message to come

	Server::Options Asking()
	{
		Server::Options options;
		options.hostIdentity = HOST_GAME;
		options.askToJoin = true;
		return options;
	}

	std::uint32_t JoinHost(Fixture& a_f, std::string a_password = {})
	{
		a_f.fake->SetLocal(1);
		auto hello = Fixture::MakeHello("Host", HOST_GAME);
		hello.password = std::move(a_password);
		const auto welcome = a_f.Join(1, hello);
		REQUIRE(welcome);
		REQUIRE(welcome->hostId == welcome->playerId);
		return welcome->playerId;
	}

	void Knock(Fixture& a_f, PeerId a_peer, const Protocol::Hello& a_hello)
	{
		a_f.fake->Connect(a_peer);
		a_f.fake->Deliver(a_peer, Protocol::Encode(a_hello));
	}

	// Says hello as a_peer, who is told to wait.
	void Wait(Fixture& a_f, PeerId a_peer, const Protocol::Hello& a_hello)
	{
		Knock(a_f, a_peer, a_hello);
		REQUIRE(a_f.fake->WaitFor(a_peer, Fixture::Type(MT::kJoinWait)));
	}

	// The next list the host's game (connection 1) gets.
	std::vector<Protocol::JoinRequests::Request> List(Fixture& a_f)
	{
		const auto packet = a_f.fake->WaitFor(1, Fixture::Type(MT::kJoinRequests));
		REQUIRE(packet);
		const auto msg = Protocol::DecodeJoinRequests(*packet);
		REQUIRE(msg);
		return msg->requests;
	}

	void Answer(Fixture& a_f, std::uint32_t a_number, Verdict a_verdict, PeerId a_from = 1)
	{
		a_f.fake->Deliver(a_from, Protocol::Encode(Protocol::JoinAnswer{ a_number, a_verdict }));
	}

	void Rule(Fixture& a_f, bool a_ask) { a_f.fake->Deliver(1, Protocol::Encode(Protocol::JoinRule{ a_ask })); }

	std::string Reason(Fixture& a_f, PeerId a_peer)
	{
		const auto packet = a_f.fake->WaitFor(a_peer, Fixture::Type(MT::kReject));
		REQUIRE(packet);
		return Protocol::DecodeReject(*packet)->reason;
	}

	bool Welcomed(Fixture& a_f, PeerId a_peer, std::chrono::milliseconds a_timeout = 30s)
	{
		return a_f.fake->WaitFor(a_peer, Fixture::Type(MT::kWelcome), a_timeout).has_value();
	}
}

TEST("join approval: one who waits hears nothing of the session, and gets in when the host says so")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	(void)f.fake->Take(1);
	f.fake->SetIdentity(2, BOB_STEAM);
	f.fake->SetAccount(2, "bob_the_nord");
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	const auto list = List(f);
	REQUIRE(list.size() == 1u);
	CHECK(list[0].name == "Bob");
	CHECK(list[0].account == "bob_the_nord");
	CHECK(list[0].steam);
	f.fake->Deliver(1, Protocol::Encode(Protocol::Rules{ .friendlyFire = true }));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kRules)));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(2).empty());  // not the rules, not the plugin table, not who is in
	CHECK(f.server.Players() == 1u);
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kPlayerJoined), SOON));

	Answer(f, list[0].number, Verdict::kLetIn);
	CHECK(Welcomed(f, 2));
	CHECK(List(f).empty());
	CHECK(f.fake->WaitFor(1, Fixture::Type(MT::kPlayerJoined)));
	REQUIRE(f.fake->Settle());
	CHECK(f.server.Players() == 2u);
	for (const auto& line : f.LogLines()) {
		CHECK(line.find("Bob") == std::string::npos);
		CHECK(line.find("bob_the_nord") == std::string::npos);
	}
}

TEST("join approval: one who comes by address is said to be known by nothing")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	const auto list = List(f);
	REQUIRE(list.size() == 1u);
	CHECK(!list[0].steam);
	CHECK(list[0].account.empty());
}

TEST("join approval: one turned away is told so, and is told no again for a while without the host being asked")
{
	auto options = Asking();
	options.askAgainAfter = 400ms;
	Fixture f{ options };
	(void)JoinHost(f);
	f.fake->SetIdentity(2, BOB_STEAM);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	const auto list = List(f);
	REQUIRE(list.size() == 1u);
	Answer(f, list[0].number, Verdict::kTurnAway);
	CHECK(Reason(f, 2) == Text::GetEnglish("reject.refused"));
	CHECK(f.fake->WaitDisconnected(2));
	CHECK(List(f).empty());
	f.fake->SetIdentity(3, BOB_STEAM);
	CHECK(f.Refused(3, Fixture::MakeHello("Somebody else", 0x77)) == Text::GetEnglish("reject.refused"));
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kJoinRequests), SOON));
	std::this_thread::sleep_for(500ms);
	f.fake->SetIdentity(4, BOB_STEAM);
	Wait(f, 4, Fixture::MakeHello("Bob", BOB_GAME));
	CHECK(List(f).size() == 1u);
}

TEST("join approval: one banned as they wait stays out, by account or by game, and is on the host's list")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kHostInfo)));
	f.fake->SetIdentity(2, BOB_STEAM);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	const auto list = List(f);
	REQUIRE(list.size() == 1u);
	Answer(f, list[0].number, Verdict::kBan);
	CHECK(Reason(f, 2) == Text::GetEnglish("reject.banned"));
	const auto packet = f.fake->WaitFor(1, Fixture::Type(MT::kHostInfo));
	REQUIRE(packet);
	const auto info = Protocol::DecodeHostInfo(*packet);
	REQUIRE(info);
	CHECK(info->result == Protocol::HostResult::kDone);
	REQUIRE(info->bans.size() == 1u);
	CHECK(info->bans[0].name == "Bob");
	f.fake->SetIdentity(3, BOB_STEAM);
	CHECK(f.Refused(3, Fixture::MakeHello("Another", 0x999)) == Text::GetEnglish("reject.banned"));
	CHECK(f.Refused(4, Fixture::MakeHello("Another", BOB_GAME)) == Text::GetEnglish("reject.banned"));
}

TEST("join approval: one with nothing to ban them by is turned away, and the host is told they are not banned")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kHostInfo)));
	Wait(f, 2, Fixture::MakeHello("Nobody"));
	Answer(f, List(f).at(0).number, Verdict::kBan);
	CHECK(Reason(f, 2) == Text::GetEnglish("reject.refused"));
	const auto packet = f.fake->WaitFor(1, Fixture::Type(MT::kHostInfo));
	REQUIRE(packet);
	CHECK(Protocol::DecodeHostInfo(*packet)->result == Protocol::HostResult::kNotBanned);
}

TEST("join approval: one let in comes back without the host being asked, but not after the host removed them")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	f.fake->SetIdentity(2, BOB_STEAM);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	Answer(f, List(f).at(0).number, Verdict::kLetIn);
	REQUIRE(Welcomed(f, 2));
	CHECK(List(f).empty());
	f.fake->Drop(2);
	REQUIRE(f.LoggedSoon("disconnected"));
	f.fake->SetIdentity(3, BOB_STEAM);
	const auto again = f.Join(3, Fixture::MakeHello("Bob", BOB_GAME));
	REQUIRE(again);
	f.fake->Deliver(1, Protocol::Encode(Protocol::HostCommand{ Protocol::HostAction::kKick, again->playerId }));
	REQUIRE(f.fake->WaitFor(3, Fixture::Type(MT::kRemoved)));
	f.fake->SetIdentity(4, BOB_STEAM);
	Wait(f, 4, Fixture::MakeHello("Bob", BOB_GAME));
}

TEST("join approval: a Steam player's game number by address, or on another account, does not pass for them")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	f.fake->SetIdentity(2, BOB_STEAM);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	Answer(f, List(f).at(0).number, Verdict::kLetIn);
	REQUIRE(Welcomed(f, 2));
	(void)f.fake->Take(2);
	Wait(f, 3, Fixture::MakeHello("Bob", BOB_GAME));
	f.fake->SetIdentity(4, BOB_STEAM + 1);
	Wait(f, 4, Fixture::MakeHello("Bob", BOB_GAME));
	REQUIRE(f.fake->Settle());
	CHECK(!f.fake->Disconnected(2));  // who is in stays in while they wait
	CHECK(f.server.Players() == 2u);
}

TEST("join approval: without an account or a game's number the host is asked each time")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	Wait(f, 2, Fixture::MakeHello("Bob"));
	Answer(f, List(f).at(0).number, Verdict::kLetIn);
	REQUIRE(Welcomed(f, 2));
	Wait(f, 3, Fixture::MakeHello("Bob"));
}

TEST("join approval: a ban, a wrong password and a full game are said at once, and the host is not asked")
{
	auto options = Asking();
	options.password = "mead";
	options.maxPlayers = 2;
	Fixture f{ options };
	(void)JoinHost(f, "mead");
	auto bob = Fixture::MakeHello("Bob", BOB_GAME);
	CHECK(f.Refused(2, bob) == Text::GetEnglish("reject.password"));
	CHECK(!f.fake->WaitFor(1, Fixture::Type(MT::kJoinRequests), SOON));
	bob.password = "mead";
	auto carol = Fixture::MakeHello("Carol", 0xCA);
	carol.password = "mead";
	Wait(f, 3, bob);
	const auto one = List(f);
	Wait(f, 4, carol);
	const auto two = List(f);
	REQUIRE(two.size() == 2u);
	CHECK(two[0] == one.at(0));  // the first to ask first
	Answer(f, two[0].number, Verdict::kLetIn);
	REQUIRE(Welcomed(f, 3));
	Answer(f, two[1].number, Verdict::kLetIn);  // the last place went meanwhile
	CHECK(Reason(f, 4) == Text::FormatEnglish("reject.full", { { "n", 2 } }));
	auto dave = Fixture::MakeHello("Dave", 0xDA);
	dave.password = "mead";
	CHECK(f.Refused(5, dave) == Text::FormatEnglish("reject.full", { { "n", 2 } }));
}

TEST("join approval: no answer in time ends the wait, and the wait outlasts the time for a hello")
{
	auto options = Asking();
	options.helloTimeout = 50ms;
	options.answerTimeout = 400ms;
	Fixture f{ options };
	(void)JoinHost(f);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	CHECK(List(f).size() == 1u);
	std::this_thread::sleep_for(150ms);
	CHECK(!f.fake->Disconnected(2));
	CHECK(Reason(f, 2) == Text::GetEnglish("reject.no_answer"));
	CHECK(f.fake->WaitDisconnected(2));
	CHECK(List(f).empty());
	Wait(f, 3, Fixture::MakeHello("Bob", BOB_GAME));  // nobody said no: the host is asked again
}

TEST("join approval: one who gives up leaves the list, and an answer that comes too late does nothing")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	const auto list = List(f);
	REQUIRE(list.size() == 1u);
	f.fake->Drop(2);
	CHECK(List(f).empty());
	Wait(f, 3, Fixture::MakeHello("Carol", 0xCA));
	const auto next = List(f);
	REQUIRE(next.size() == 1u);
	CHECK(next[0].number != list[0].number);
	Answer(f, list[0].number, Verdict::kLetIn);
	CHECK(!Welcomed(f, 3, SOON));
	CHECK(f.server.Players() == 1u);
}

TEST("join approval: the same player asking on a new connection takes their own place in the list")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	const auto first = List(f);
	Wait(f, 3, Fixture::MakeHello("Bob", BOB_GAME));
	CHECK(f.fake->WaitDisconnected(2));
	const auto second = List(f);
	REQUIRE(second.size() == 1u);
	CHECK(second[0].number != first.at(0).number);
	Answer(f, second[0].number, Verdict::kLetIn);
	CHECK(Welcomed(f, 3));
}

TEST("join approval: only so many wait at once")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	for (PeerId peer = 10; peer < 10 + Protocol::MAX_JOIN_WAITING; ++peer) {
		Wait(f, peer, Fixture::MakeHello("Bob", 0x100 + peer));
	}
	CHECK(f.Refused(50, Fixture::MakeHello("Carol", 0xCA)) == Text::GetEnglish("reject.many_waiting"));
}

TEST("join approval: the host turns it on and off as the game goes on; off lets in all who wait")
{
	auto options = Asking();
	options.askToJoin = false;
	Fixture f{ options };
	(void)JoinHost(f);
	REQUIRE(f.Join(2, Fixture::MakeHello("Bob", BOB_GAME)));
	Rule(f, true);
	REQUIRE(f.LoggedSoon("the host is asked before"));
	Wait(f, 3, Fixture::MakeHello("Carol", 0xCA));
	Wait(f, 4, Fixture::MakeHello("Dave", 0xDA));
	f.fake->Drop(2);
	REQUIRE(f.LoggedSoon("disconnected"));
	CHECK(f.Join(5, Fixture::MakeHello("Bob", BOB_GAME)));  // was in before: no need to ask
	Rule(f, false);
	CHECK(Welcomed(f, 3));
	CHECK(Welcomed(f, 4));
	REQUIRE(f.fake->Settle());
	CHECK(f.server.Players() == 4u);
}

TEST("join approval: only the host's word counts")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	const auto bob = List(f).at(0).number;
	Answer(f, bob, Verdict::kLetIn, 2);  // their own yes
	CHECK(!Welcomed(f, 2, SOON));
	Answer(f, bob, Verdict::kLetIn);
	REQUIRE(Welcomed(f, 2));
	CHECK(List(f).empty());
	Wait(f, 3, Fixture::MakeHello("Carol", 0xCA));
	const auto carol = List(f).at(0).number;
	Answer(f, carol, Verdict::kLetIn, 2);  // a friend's
	f.fake->Deliver(2, Protocol::Encode(Protocol::JoinRule{ false }));
	CHECK(f.LoggedSoon("is not the host"));
	CHECK(!Welcomed(f, 3, SOON));
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kJoinRequests), SOON));
}

TEST("join approval: who came before the host waits, and the host's game hears of them at its welcome")
{
	Fixture f{ Asking() };
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	(void)JoinHost(f);
	const auto list = List(f);
	REQUIRE(list.size() == 1u);
	Answer(f, list[0].number, Verdict::kLetIn);
	CHECK(Welcomed(f, 2));
}

TEST("join approval: the host's game drops out and comes back, and hears again who waits")
{
	Fixture f{ Asking() };
	(void)JoinHost(f);
	Wait(f, 2, Fixture::MakeHello("Bob", BOB_GAME));
	const auto before = List(f);
	REQUIRE(before.size() == 1u);
	f.fake->Drop(1);
	REQUIRE(f.LoggedSoon("disconnected"));
	(void)JoinHost(f);
	CHECK(List(f) == before);
	Answer(f, before[0].number, Verdict::kLetIn);
	CHECK(Welcomed(f, 2));
}

TEST("join approval: a dedicated server has nobody to ask, and lets in")
{
	auto options = Asking();
	options.hostIdentity = 0;
	Fixture f{ options };
	CHECK(f.Join(2, Fixture::MakeHello("Bob", BOB_GAME)));
}

TEST("protocol: the messages of joining come back as they went, and nothing cut short or out of range is read")
{
	for (const bool ask : { true, false }) {
		CHECK(Protocol::DecodeJoinRule(Protocol::Encode(Protocol::JoinRule{ ask })) == Protocol::JoinRule{ ask });
	}
	auto rule = Protocol::Encode(Protocol::JoinRule{ true });
	rule[1] = 2;
	CHECK(!Protocol::DecodeJoinRule(rule));
	CHECK(Protocol::EncodeJoinWait().size() == 1u);

	auto answer = Protocol::Encode(Protocol::JoinAnswer{ 7, Verdict::kBan });
	CHECK((Protocol::DecodeJoinAnswer(answer) == Protocol::JoinAnswer{ 7, Verdict::kBan }));
	CHECK(!Protocol::DecodeJoinAnswer(std::span{ answer }.first(answer.size() - 1)));
	answer.back() = 0;
	CHECK(!Protocol::DecodeJoinAnswer(answer));
	answer.back() = 4;
	CHECK(!Protocol::DecodeJoinAnswer(answer));

	Protocol::JoinRequests all;
	for (std::uint32_t i = 1; i <= Protocol::MAX_JOIN_WAITING + 3; ++i) {
		all.requests.push_back({ i, "Name", i % 2 ? "account" : "", i % 2 != 0 });
	}
	auto       sent = Protocol::Encode(all);
	const auto read = Protocol::DecodeJoinRequests(sent);
	REQUIRE(read);
	REQUIRE(read->requests.size() == Protocol::MAX_JOIN_WAITING);
	CHECK(read->requests[2] == all.requests[2]);
	CHECK(!Protocol::DecodeJoinRequests(std::span{ sent }.first(sent.size() - 1)));
	sent[1] = Protocol::MAX_JOIN_WAITING + 1;
	CHECK(!Protocol::DecodeJoinRequests(sent));
}
