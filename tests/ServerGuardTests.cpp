// What fails in the session server stays where it fails (docs/DESIGN.md, "What fails in the server"): one message, one timed
// step of one player, one connection. Without some of them the session can't go on (common/ServerVital.h): it ends in good order,
// and the same server can be started again. The failures are put in through the transport (FakeTransport::Fail...) and the log; the
// one the thread's own start needs is in HostileServerTests.cpp.

#include "ProtocolSamples.h"
#include "ServerFixture.h"
#include "ServerVital.h"
#include "SourceTree.h"
#include "Text.h"

#include <set>

namespace
{
	using namespace std::chrono_literals;
	using MT = Protocol::MessageType;

	constexpr PeerId           ONE = 1, TWO = 2, THREE = 3, STRANGER = 9, LATER = 10;
	constexpr std::string_view PASSWORD = "sweetroll";

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	std::vector<std::uint8_t> Point(float a_x) { return Protocol::Encode(Protocol::Waypoint{ 0, ProtocolSamples::WORLD, a_x, 0.0f, 0.0f }); }

	void Open(Fixture& a_f, PeerId a_players = TWO)
	{
		for (PeerId peer = ONE; peer <= a_players; ++peer) {
			REQUIRE(a_f.Join(peer, Fixture::MakeHello(std::format("Player {}", peer), peer)));
		}
		REQUIRE(a_f.fake->Settle());
		for (PeerId peer = ONE; peer <= a_players; ++peer) {
			(void)a_f.fake->Take(peer);
		}
	}

	// a_from marks a place on the map, and a_to hears of that one.
	bool Hears(Fixture& a_f, PeerId a_from, PeerId a_to, float a_x)
	{
		a_f.fake->Deliver(a_from, Point(a_x));
		while (const auto packet = a_f.fake->WaitFor(a_to, Type(MT::kWaypoint), 10s)) {
			if (const auto point = Protocol::DecodeWaypoint(*packet); point && point->x == a_x) {
				return true;
			}
		}
		return false;
	}

	bool BrokeSoon(const Server& a_server)
	{
		for (int tries = 0; tries < 2000 && !a_server.Broke(); ++tries) {
			std::this_thread::sleep_for(5ms);
		}
		return a_server.Broke();
	}

	// The session is over in good order: said why, everybody's connection closed, and Stop has a thread to wait for.
	void CheckEnded(Fixture& a_f, std::string_view a_what)
	{
		CHECK(BrokeSoon(a_f.server));
		CHECK(a_f.server.Running());
		CHECK(a_f.LoggedSoon(std::format("the session is ended, as it can't go on: {} failed: put in by the test", a_what)));
		CHECK(a_f.fake->WaitClosed());  // before Stop, which takes the transport away
		CHECK(!a_f.Guarded().empty());
		a_f.server.Stop();
		CHECK(!a_f.server.Running());
	}

	std::size_t Lines(Fixture& a_f, std::string_view a_text)
	{
		return static_cast<std::size_t>(std::ranges::count_if(a_f.LogLines(), [&](const std::string& a_line) { return a_line.contains(a_text); }));
	}

	Server::Options WithPassword()
	{
		Server::Options options;
		options.password = PASSWORD;
		return options;
	}
}

TEST("server guards: a message that fails is left out, said once for its kind, and the others are heard")
{
	Fixture f;
	Open(f);
	f.fake->FailSend(ONE, Type(MT::kWaypoint), 2);
	f.fake->Deliver(TWO, Point(1.0f));
	f.fake->Deliver(TWO, Point(2.0f));
	CHECK(Hears(f, TWO, ONE, 3.0f));
	CHECK(Lines(f, std::format("message {} failed and is left out: put in by the test", Type(MT::kWaypoint))) == 1);
	CHECK(!f.Guarded().empty());
	CHECK(!f.server.Broke());
}

TEST("server guards: after a claim that failed every game is told anew who runs what")
{
	Fixture f;
	Open(f);
	f.fake->FailSend(ONE, Type(MT::kNpcOwners));
	f.fake->Deliver(TWO, Protocol::Encode(Protocol::NpcClaims{ { { ProtocolSamples::NPC, Protocol::ClaimWhy::kHave } } }));
	for (const PeerId peer : { ONE, TWO }) {
		auto packet = f.fake->WaitFor(peer, Type(MT::kNpcOwners));
		REQUIRE(packet);
		auto owners = Protocol::DecodeNpcOwners(*packet);
		if (peer == TWO) {  // who heard the claim as well
			REQUIRE(owners);
			CHECK(!owners->full);
			packet = f.fake->WaitFor(peer, Type(MT::kNpcOwners));
			REQUIRE(packet);
			owners = Protocol::DecodeNpcOwners(*packet);
		}
		REQUIRE(owners);
		CHECK(owners->full);
		REQUIRE(owners->owners.size() == 1);
		CHECK(owners->owners[0].owner == TWO);
	}
	CHECK(!f.server.Broke());
}

TEST("server guards: one who can't be told anew either loses the connection alone, is told why, and comes back after a while")
{
	Server::Options options;
	options.askAgainAfter = 4s;
	Fixture f{ options };
	Open(f, THREE);
	f.fake->FailSend(ONE, Type(MT::kNpcOwners), 1000000);
	const auto from = std::chrono::steady_clock::now();
	f.fake->Deliver(TWO, Protocol::Encode(Protocol::NpcClaims{ { { ProtocolSamples::NPC, Protocol::ClaimWhy::kHave } } }));
	REQUIRE(f.fake->WaitDisconnected(ONE));
	CHECK(std::chrono::steady_clock::now() - from >= 5s);
	const auto told = f.fake->WaitFor(ONE, Type(MT::kReject));
	REQUIRE(told);
	CHECK(Protocol::DecodeReject(*told)->reason == Text::GetEnglish("reject.kept_failing"));
	CHECK(f.fake->WaitFor(TWO, Type(MT::kPlayerLeft)));
	CHECK(!f.fake->Disconnected(TWO));
	CHECK(!f.fake->Disconnected(THREE));
	CHECK(!f.server.Broke());
	CHECK(Hears(f, THREE, TWO, 5.0f));

	CHECK(f.Refused(11, Fixture::MakeHello("Player 1", 1)) == Text::GetEnglish("reject.kept_failing"));
	std::this_thread::sleep_for(4s);
	CHECK(f.Join(21, Fixture::MakeHello("Player 1", 1)));
}

TEST("server guards: the host's own game that goes on failing ends the session")
{
	Server::Options options;
	options.hostIdentity = 1;
	Fixture f{ options };
	f.fake->SetLocal(ONE);
	Open(f);
	f.fake->FailSend(ONE, Type(MT::kNpcOwners), 1000000);
	f.fake->Deliver(TWO, Protocol::Encode(Protocol::NpcClaims{ { { ProtocolSamples::NPC, Protocol::ClaimWhy::kHave } } }));
	CheckEnded(f, "telling the books again");
}

TEST("server guards: however many messages fail, a game is told anew every few seconds at most")
{
	Fixture f;
	Open(f);
	const auto from = std::chrono::steady_clock::now();
	for (int i = 0; i < 40; ++i) {
		f.fake->FailSend(ONE, Type(MT::kNpcOwners));
		f.fake->Deliver(TWO, Protocol::Encode(Protocol::NpcClaims{ { { ProtocolSamples::NPC, i % 2 == 0 ? Protocol::ClaimWhy::kHave : Protocol::ClaimWhy::kRelease } } }));
		REQUIRE(f.fake->Settle());
	}
	std::size_t full = 0;
	for (const auto& packet : f.fake->Take(TWO)) {
		if (const auto owners = packet[0] == Type(MT::kNpcOwners) ? Protocol::DecodeNpcOwners(packet) : std::nullopt) {
			full += owners->full ? 1 : 0;
		}
	}
	CHECK(full >= 1);
	CHECK(full <= 2 + static_cast<std::size_t>((std::chrono::steady_clock::now() - from) / 3s));
	CHECK(!f.server.Broke());
}

TEST("server guards: told the dead anew, a game hears after them which a spell has up")
{
	Fixture f;
	Open(f);
	using What = Protocol::UpWhat;
	const Protocol::NpcKey other{ ProtocolSamples::NPC.id + 1, 0 };
	f.fake->Deliver(TWO, Protocol::Encode(Protocol::NpcUp{}));
	f.fake->Deliver(ONE, Protocol::Encode(Protocol::NpcClaims{ { { ProtocolSamples::NPC, Protocol::ClaimWhy::kHave }, { other, Protocol::ClaimWhy::kHave } } }));
	f.fake->Deliver(ONE, Protocol::Encode(Protocol::NpcDeaths{ 0, false, { { ProtocolSamples::NPC, 1, 0 } } }));
	f.fake->Deliver(ONE, Protocol::Encode(Protocol::NpcUp{ .key = ProtocolSamples::NPC, .what = What::kUp }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(TWO);
	const auto deadThenUp = [&] {
		REQUIRE(f.fake->Settle());
		REQUIRE(f.fake->Settle());
		bool dead = false, up = false;
		for (const auto& packet : f.fake->Take(TWO)) {
			if (packet[0] == Type(MT::kNpcDeaths)) {
				const auto deaths = Protocol::DecodeNpcDeaths(packet);
				dead = dead || (deaths && deaths->full);
			} else if (packet[0] == Type(MT::kNpcUp)) {
				const auto said = Protocol::DecodeNpcUp(packet);
				up = up || (dead && said && said->what == What::kUp && said->key == ProtocolSamples::NPC && said->player == 1);
			}
		}
		return dead && up;
	};
	f.fake->FailSend(TWO, Type(MT::kNpcDeaths));
	f.fake->Deliver(ONE, Protocol::Encode(Protocol::NpcDeaths{ 0, false, { { other, 1, 0 } } }));
	CHECK(deadThenUp());

	std::this_thread::sleep_for(3s);
	f.fake->FailSend(TWO, Type(MT::kNpcUp));
	f.fake->Deliver(ONE, Protocol::Encode(Protocol::NpcUp{ .key = ProtocolSamples::NPC, .what = What::kUp, .share = 0.5f }));
	CHECK(deadThenUp());
	CHECK(!f.server.Broke());
}

TEST("server guards: a loot move done by half ends the session, nothing after it is heard, and hosting again works")
{
	Fixture f;
	Open(f);
	f.fake->FailSend(ONE, Type(MT::kRemoteLoot));
	f.fake->Deliver(TWO, Protocol::Encode(Protocol::LootBatch{ 0, { ProtocolSamples::Move(Protocol::LootEntry::kPut, 5, 1) } }));
	f.fake->Deliver(TWO, Point(1.0f));
	CHECK(BrokeSoon(f.server));
	CHECK(f.LoggedSoon(std::format("can't go on: message {} failed", Type(MT::kLoot))));
	CHECK(!f.fake->WaitFor(ONE, Type(MT::kWaypoint), 100ms));

	// Without a Stop between: Start sees that the one before is over.
	Server::Options options;
	options.udpLoopbackOnly = true;
	std::random_device random;
	for (int attempt = 0; attempt < 50 && (f.server.Broke() || !f.server.Running()); ++attempt) {
		options.port = static_cast<std::uint16_t>(40000 + random() % 20000);
		auto next = std::make_unique<FakeTransport>();
		const auto raw = next.get();
		std::vector<std::unique_ptr<ServerTransport>> extra;
		extra.push_back(std::move(next));
		if (f.server.Start(options, std::move(extra))) {
			f.fake = raw;
		}
	}
	REQUIRE(f.server.Running());
	CHECK(!f.server.Broke());
	Open(f);
	CHECK(Hears(f, TWO, ONE, 4.0f));
}

TEST("server guards: whatever fails before the password is proved, that connection alone is refused")
{
	Fixture f{ WithPassword() };
	REQUIRE(f.JoinWith(ONE, Fixture::MakeHello("Player 1", ONE), PASSWORD));
	REQUIRE(f.JoinWith(TWO, Fixture::MakeHello("Player 2", TWO), PASSWORD));
	for (PeerId peer = STRANGER; peer < STRANGER + 12; ++peer) {
		f.fake->FailSend(peer, Type(MT::kChallenge));
		f.fake->Connect(peer);
		f.fake->Deliver(peer, Protocol::Encode(Fixture::MakeHello("Stranger", peer)));
		CHECK(f.fake->WaitDisconnected(peer));
		CHECK(f.fake->WaitFor(peer, Type(MT::kReject)));
	}
	CHECK(!f.Guarded().empty());
	CHECK(!f.server.Broke());
	CHECK(Hears(f, TWO, ONE, 1.0f));
	CHECK(f.JoinWith(THREE, Fixture::MakeHello("Player 3", THREE), PASSWORD));
}

TEST("server guards: one who can't even be told no, or closed, is closed later, and nobody else notices")
{
	auto options = WithPassword();
	options.helloTimeout = 50ms;
	Fixture f{ options };
	REQUIRE(f.JoinWith(ONE, Fixture::MakeHello("Player 1", ONE), PASSWORD));
	f.fake->FailSend(STRANGER, Type(MT::kChallenge));
	f.fake->FailSend(STRANGER, Type(MT::kReject), 100);
	f.fake->FailDisconnect(STRANGER, 2);
	f.fake->Connect(STRANGER);
	f.fake->Deliver(STRANGER, Protocol::Encode(Fixture::MakeHello("Stranger", STRANGER)));
	CHECK(f.fake->WaitDisconnected(STRANGER));
	CHECK(!f.server.Broke());
	CHECK(f.JoinWith(TWO, Fixture::MakeHello("Player 2", TWO), PASSWORD));
	CHECK(Hears(f, TWO, ONE, 1.0f));
}

TEST("server guards: an answer that fails in its turn is not first in the row for ever")
{
	Fixture f{ WithPassword() };
	REQUIRE(f.JoinWith(ONE, Fixture::MakeHello("Player 1", ONE), PASSWORD));
	f.fake->FailSource(STRANGER, 1000000);
	f.KnockWith(STRANGER, Fixture::MakeHello("Stranger", STRANGER), PASSWORD);
	CHECK(f.JoinWith(LATER, Fixture::MakeHello("Later", LATER), PASSWORD));
	CHECK(f.fake->WaitDisconnected(STRANGER));
	CHECK(!f.server.Broke());
}

TEST("server guards: a password's key that fails to be made refuses who asks, and is made with the next")
{
	auto             options = WithPassword();
	std::atomic<int> made{ 0 };
	options.deriveKey = [&](std::string_view a_password, std::span<const std::uint8_t> a_salt, std::uint32_t a_rounds) {
		if (made++ == 0) {
			throw std::runtime_error("put in by the test");
		}
		return JoinProof::DeriveKey(a_password, a_salt, a_rounds);
	};
	Fixture f{ options };
	CHECK(!f.RefusedWith(ONE, Fixture::MakeHello("Player 1", ONE), PASSWORD).empty());
	CHECK(f.JoinWith(TWO, Fixture::MakeHello("Player 2", TWO), PASSWORD));
}

TEST("server guards: one who waits for the host's word can't take the others' requests with them")
{
	constexpr std::uint64_t HOST = 0x1122334455667788ull;
	Server::Options         options;
	options.hostIdentity = HOST;
	options.askToJoin = true;
	Fixture f{ options };
	f.fake->SetLocal(ONE);
	REQUIRE(f.Join(ONE, Fixture::MakeHello("Host", HOST)));
	for (const PeerId peer : { STRANGER, LATER }) {
		f.fake->SetIdentity(peer, 76561190000000000ull + peer);
	}
	f.fake->FailAccount(STRANGER, 1000000);
	// Refused as it is told to wait: its request must not stay behind.
	f.fake->FailSend(THREE, Type(MT::kJoinWait));
	for (const PeerId peer : { THREE, STRANGER, LATER }) {
		f.fake->Connect(peer);
		f.fake->Deliver(peer, Protocol::Encode(Fixture::MakeHello(std::format("Asker {}", peer), peer)));
	}
	CHECK(f.fake->WaitDisconnected(THREE));
	std::uint32_t number = 0;
	while (const auto packet = f.fake->WaitFor(ONE, Type(MT::kJoinRequests), 10s)) {
		const auto list = Protocol::DecodeJoinRequests(*packet);
		REQUIRE(list);
		const auto named = [&](std::string_view a_name) { return std::ranges::find(list->requests, a_name, &Protocol::JoinRequests::Request::name); };
		if (named("Asker 9") != list->requests.end() && named("Asker 10") != list->requests.end()) {
			const auto gone = named("Asker 3");
			CHECK(gone == list->requests.end() || gone->away);
			number = named("Asker 10")->number;
			break;
		}
	}
	REQUIRE(number != 0);
	f.fake->Deliver(ONE, Protocol::Encode(Protocol::JoinAnswer{ number, Protocol::JoinVerdict::kLetIn }));
	CHECK(f.fake->WaitFor(LATER, Type(MT::kWelcome)));
	CHECK(!f.server.Broke());
}

TEST("server guards: a hello the host let in that fails before it is in refuses that connection, not the host's session")
{
	constexpr std::uint64_t HOST = 0x1122334455667788ull;
	Server::Options         options;
	options.hostIdentity = HOST;
	options.askToJoin = true;
	Fixture f{ options };
	f.fake->SetLocal(ONE);
	REQUIRE(f.Join(ONE, Fixture::MakeHello("Host", HOST)));
	f.fake->Connect(STRANGER);
	f.fake->Deliver(STRANGER, Protocol::Encode(Fixture::MakeHello("Stranger", STRANGER)));
	REQUIRE(f.fake->WaitFor(STRANGER, Type(MT::kJoinWait)));
	const auto packet = f.fake->WaitFor(ONE, Type(MT::kJoinRequests));
	const auto list = packet ? Protocol::DecodeJoinRequests(*packet) : std::nullopt;
	REQUIRE(list);
	REQUIRE(list->requests.size() == 1);
	f.fake->FailIdentity(STRANGER);
	f.fake->Deliver(ONE, Protocol::Encode(Protocol::JoinAnswer{ list->requests[0].number, Protocol::JoinVerdict::kLetIn }));
	CHECK(f.fake->WaitDisconnected(STRANGER));
	f.fake->Deliver(ONE, Protocol::Encode(Protocol::JoinRule{ false }));
	CHECK(f.Join(TWO, Fixture::MakeHello("Player 2", TWO)));
	CHECK(Hears(f, TWO, ONE, 1.0f));
	CHECK(!f.server.Broke());
}

TEST("server guards: a hello that fails once it is let in ends the session")
{
	Fixture f{ WithPassword() };
	REQUIRE(f.JoinWith(ONE, Fixture::MakeHello("Player 1", ONE), PASSWORD));
	f.fake->FailSend(TWO, Type(MT::kWelcome));
	f.KnockWith(TWO, Fixture::MakeHello("Player 2", TWO), PASSWORD);
	CheckEnded(f, "a player's joining");
}

TEST("server guards: what is owed one player and fails is left out, and the others are still served")
{
	Fixture f;
	Open(f, THREE);
	// Four at once, then one a second: the fifth is owed, and goes from the loop.
	for (const PeerId peer : { TWO, THREE }) {
		for (int i = 1; i <= 4; ++i) {
			REQUIRE(Hears(f, peer, ONE, 100.0f * static_cast<float>(peer) + static_cast<float>(i)));
		}
	}
	f.fake->FailSend(ONE, Type(MT::kWaypoint));
	f.fake->Deliver(TWO, Point(250.0f));
	f.fake->Deliver(TWO, Point(251.0f));
	f.fake->Deliver(TWO, Point(252.0f));
	CHECK(f.LoggedSoon("server: owed waypoint failed and is left out: put in by the test (player 1;"));
	CHECK(Hears(f, THREE, ONE, 350.0f));
	CHECK(!f.server.Broke());
}

TEST("server guards: a loot answer owed that fails ends the session")
{
	Fixture f;
	Open(f);
	const auto ask = [&](std::uint32_t a_number) { f.fake->Deliver(TWO, Protocol::Encode(Protocol::LootAsk{ a_number, 0, 1 })); };
	for (std::uint32_t i = 1; i <= 4; ++i) {
		ask(i);
		REQUIRE(f.fake->WaitFor(TWO, Type(MT::kLootCaughtUp)));
	}
	f.fake->FailSend(TWO, Type(MT::kLootCaughtUp));
	ask(5);
	ask(6);
	CHECK(BrokeSoon(f.server));
	CHECK(f.Logged("owed loot failed: put in by the test") || f.Logged(std::format("message {} failed: put in by the test", Type(MT::kAskLoot))));
	CHECK(f.Logged("owed loot failed: put in by the test"));  // the fifth had no budget left
}

TEST("server guards: a transport that fails ends the session, once what it read is heard")
{
	Fixture f;
	Open(f);
	f.fake->FailPoll();
	f.fake->Deliver(TWO, Point(7.0f));
	const auto packet = f.fake->WaitFor(ONE, Type(MT::kWaypoint));
	REQUIRE(packet);
	CHECK(Protocol::DecodeWaypoint(*packet)->x == 7.0f);
	CheckEnded(f, "reading a transport");
}

TEST("server guards: a player's leaving that fails ends the session, a stranger's never does")
{
	Fixture f;
	Open(f);
	f.fake->Connect(STRANGER);
	f.fake->Drop(STRANGER);
	REQUIRE(f.fake->Settle());
	CHECK(!f.server.Broke());
	f.fake->FailSend(ONE, Type(MT::kPlayerLeft));
	f.fake->Goodbye(TWO);
	CheckEnded(f, "a player's leaving");
}

TEST("server guards: a transport that can't be closed keeps nobody waiting")
{
	Fixture f;
	Open(f);
	f.fake->FailClose();
	f.server.Stop();
	CHECK(!f.server.Running());
	CHECK(f.Logged("a transport could not be closed"));
	CHECK(!f.server.Broke());
}

TEST("server guards: a log that can't be written stops nothing, not even the start")
{
	Fixture f;
	f.logFails = true;
	Open(f);
	CHECK(Hears(f, TWO, ONE, 1.0f));
	CHECK(!f.server.Broke());

	Server          other{ [](std::string_view) { throw std::runtime_error("put in by the test"); } };
	Server::Options options;
	options.udpLoopbackOnly = true;
	std::random_device random;
	for (int attempt = 0; attempt < 50 && !other.Running(); ++attempt) {
		options.port = static_cast<std::uint16_t>(40000 + random() % 20000);
		(void)other.Start(options);
	}
	CHECK(other.Running());
	CHECK(!other.Broke());
}

TEST("server guards: every message the server takes is in one class, and it is known which")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto server = SourceTree::WithoutComments(SourceTree::Read(*root / "common" / "Server.cpp"));
	const auto vital = SourceTree::WithoutComments(SourceTree::Read(*root / "common" / "ServerVital.h"));
	const auto names = [](std::string_view a_code) {
		std::multiset<std::string> out;
		constexpr std::string_view LABEL = "\n\t\tcase MT::";
		for (auto at = a_code.find(LABEL); at != std::string_view::npos; at = a_code.find(LABEL, at + 1)) {
			const auto begin = at + LABEL.size();
			out.emplace(a_code.substr(begin, a_code.find(':', begin) - begin));
		}
		return out;
	};
	const auto from = server.find("const auto onPacket");
	REQUIRE(from != std::string::npos);
	auto taken = names(std::string_view{ server }.substr(from, server.find("\n\t};", from) - from));
	CHECK(taken.size() > 100);
	taken.insert("kHello");  // heard before the switch
	const auto classed = names(vital);
	for (const auto& name : taken) {
		if (classed.count(name) != 1) {
			Test::Fail(__FILE__, __LINE__, std::format("{} is in {} classes of ServerVital::Of", name, classed.count(name)));
		}
	}
	for (const auto& name : classed) {
		if (!taken.contains(name)) {
			Test::Fail(__FILE__, __LINE__, std::format("ServerVital::Of names {}, which the server does not take", name));
		}
	}
	using ServerVital::After;
	for (const auto type : { MT::kHello, MT::kApart, MT::kRoomStart, MT::kLoot, MT::kAskLoot, MT::kHouses, MT::kClaimDrop, MT::kDropRecord, MT::kAltars, MT::kAskAltars, MT::kQuestGifts, MT::kQuests,
			 MT::kQuestWorld, MT::kQuestRun, MT::kQuestPlan, MT::kRules, MT::kSideRows, MT::kHostWorld, MT::kQuestReset, MT::kHostCommand, MT::kJoinAnswer }) {
		CHECK(ServerVital::Of(type) == After::kEnds);
	}
	for (const auto type : { MT::kNpcClaims, MT::kNpcMades, MT::kNpcUp, MT::kScene, MT::kNpcDeaths, MT::kRolls, MT::kZoneLevels, MT::kPickups, MT::kTraps, MT::kRefState }) {
		CHECK(ServerVital::Of(type) == After::kToldAgain);
	}
	for (const auto type : { MT::kReportDrop, MT::kDropsSaved, MT::kQuestReward, MT::kPlayerLooks, MT::kChat, MT::kPlayerState }) {
		CHECK(ServerVital::Of(type) == After::kLeftOut);
	}
	CHECK(ServerVital::Of(MT::kWelcome) == After::kNotTaken);
	// Each of the second class has what is told again, and nothing else has.
	const auto again = server.find("const auto tellAgain");
	REQUIRE(again != std::string::npos);
	const auto told = names(std::string_view{ server }.substr(again, server.find("\n\t};", again) - again));
	const auto begin = vital.find("return After::kEnds;");
	CHECK(told == names(std::string_view{ vital }.substr(begin, vital.find("return After::kToldAgain;") - begin)));
	CHECK(told.size() > 10);
}

TEST("server guards: what one game can't be told, the others are")
{
	Fixture f;
	Open(f, THREE);
	f.fake->FailSend(ONE, Type(MT::kRemoteQuestReward));
	f.fake->Deliver(TWO, Protocol::Encode(Protocol::QuestReward{ 0, ProtocolSamples::QUEST, ProtocolSamples::ITEM, 100 }, MT::kQuestReward));
	CHECK(f.fake->WaitFor(THREE, Type(MT::kRemoteQuestReward)));
	CHECK(f.LoggedSoon(std::format("message {} failed and is left out", Type(MT::kQuestReward))));
	CHECK(!f.server.Broke());
}

TEST("server guards: a word of the books that one game was not told goes to it again")
{
	Fixture f;
	Open(f, THREE);
	const auto door = [&](std::uint8_t a_open) { return Protocol::Encode(Protocol::RefState{ .refId = ProtocolSamples::REF, .open = a_open, .cell = ProtocolSamples::CELL }, MT::kRefState); };
	f.fake->FailSend(ONE, Type(MT::kRemoteRefState));
	f.fake->Deliver(TWO, door(Protocol::RefState::kYes));
	CHECK(f.fake->WaitFor(ONE, Type(MT::kRemoteRefState)));

	f.fake->FailSend(ONE, Type(MT::kRemotePickups), 2);  // as the answer from the loop too: it stays owed
	f.fake->Deliver(TWO, Protocol::Encode(Protocol::PickupBatch{ false, { { ProtocolSamples::REF, ProtocolSamples::BASE, Protocol::Pickup::kTaken, 0, 1.0f } } }, MT::kPickups));
	CHECK(f.fake->WaitFor(ONE, Type(MT::kRemotePickups)));

	f.fake->Deliver(TWO, Protocol::Encode(Protocol::NpcClaims{ { { ProtocolSamples::NPC, Protocol::ClaimWhy::kHave } } }));
	f.fake->FailSend(ONE, Type(MT::kNpcDeaths));
	f.fake->Deliver(TWO, Protocol::Encode(Protocol::NpcDeaths{ 0, false, { { ProtocolSamples::NPC, 2, 0 } } }));
	const auto packet = f.fake->WaitFor(ONE, Type(MT::kNpcDeaths));
	const auto deaths = packet ? Protocol::DecodeNpcDeaths(*packet) : std::nullopt;
	REQUIRE(deaths);
	CHECK(deaths->full);
	CHECK(deaths->deaths.size() == 1);
	CHECK(!f.server.Broke());
}

TEST("server guards: one whose steps go on failing loses the connection alone")
{
	Fixture f;
	Open(f, THREE);
	for (int i = 1; i <= 4; ++i) {
		REQUIRE(Hears(f, TWO, ONE, static_cast<float>(i)));  // the budget: the next is owed
	}
	f.fake->FailSend(ONE, Type(MT::kWaypoint), 1000000);
	f.fake->Deliver(TWO, Point(250.0f));
	CHECK(f.fake->WaitDisconnected(ONE, 20s));
	CHECK(f.LoggedSoon("server: player 1 loses the connection, as owed waypoint goes on failing: put in by the test"));
	CHECK(f.fake->WaitFor(TWO, Type(MT::kPlayerLeft)));
	CHECK(!f.fake->Disconnected(TWO));  // whose word it was
	CHECK(!f.fake->Disconnected(THREE));
	CHECK(!f.server.Broke());
	CHECK(Hears(f, THREE, TWO, 5.0f));
}

TEST("server guards: the host's game looks at its server once a frame and as the connection ends, and says it in its own words")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto session = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "net" / "Session.cpp"));
	const auto frame = session.find("\tvoid Frame()");
	REQUIRE(frame != std::string::npos);
	const auto looks = session.find("if (server && server->Broke()) {", frame);
	CHECK(looks != std::string::npos && looks < session.find("over = !Read();", frame));
	const auto ended = session.find("void Ended(bool a_hostClosed)");
	const auto asks = session.find("server && server->Broke()", ended);
	CHECK(asks < session.find("EndNow(told", ended));  // it is gone after that
	CHECK(session.find("notice.server_broke", ended) < session.find("bool Heard(", ended));
}
