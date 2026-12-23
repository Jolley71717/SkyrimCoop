#include "ServerFixture.h"
#include "Test.h"

#include "BanList.h"
#include "Text.h"

#include <filesystem>
#include <fstream>
#include <limits>

// The host removes and bans players (kHostCommand), and the bans outlive the server (common/BanList.h). After
// F4Multiplayer's tests/HostControlsTests.cpp.

namespace
{
	using MT = Protocol::MessageType;
	using Action = Protocol::HostAction;
	using Result = Protocol::HostResult;

	constexpr std::uint64_t HOST_GAME = 0xA1, BOB_GAME = 0xB0B, BOB_STEAM = 0x0110000100000B0B;

	struct TempFile
	{
		std::filesystem::path path = std::filesystem::temp_directory_path() / std::format("SkyrimCoop_bans_{:08x}.txt", std::random_device{}());
		~TempFile()
		{
			std::error_code error;
			std::filesystem::remove(path, error);
			auto temp = path;
			temp += ".tmp";
			std::filesystem::remove_all(temp, error);
		}
	};

	Server::Options Options(std::filesystem::path a_file = {})
	{
		Server::Options options;
		options.hostIdentity = HOST_GAME;
		options.banFile = std::move(a_file);
		return options;
	}

	// The host's own game, on connection 1, with its first list read.
	Protocol::HostInfo JoinHost(Fixture& a_f)
	{
		a_f.fake->SetLocal(1);
		const auto welcome = a_f.Join(1, Fixture::MakeHello("Host", HOST_GAME));
		REQUIRE(welcome);
		REQUIRE(welcome->hostId == welcome->playerId);
		const auto packet = a_f.fake->WaitFor(1, Fixture::Type(MT::kHostInfo));
		REQUIRE(packet);
		const auto info = Protocol::DecodeHostInfo(*packet);
		REQUIRE(info);
		return *info;
	}

	std::uint32_t JoinBob(Fixture& a_f, PeerId a_peer)
	{
		a_f.fake->SetIdentity(a_peer, BOB_STEAM);
		const auto welcome = a_f.Join(a_peer, Fixture::MakeHello("Bob", BOB_GAME));
		REQUIRE(welcome);
		return welcome->playerId;
	}

	Protocol::HostInfo Ask(Fixture& a_f, const Protocol::HostCommand& a_command)
	{
		a_f.fake->Deliver(1, Protocol::Encode(a_command));
		const auto packet = a_f.fake->WaitFor(1, Fixture::Type(MT::kHostInfo));
		REQUIRE(packet);
		const auto info = Protocol::DecodeHostInfo(*packet);
		REQUIRE(info);
		return *info;
	}
}

TEST("host controls: a removed player is told, the others hear them leave, and they can join again")
{
	Fixture f{ Options() };
	CHECK(JoinHost(f).bans.empty());
	const auto bob = JoinBob(f, 2);
	REQUIRE(f.Join(3, Fixture::MakeHello("Carol", 0xCA)));
	CHECK(Ask(f, { Action::kKick, bob }).result == Result::kDone);
	const auto told = f.fake->WaitFor(2, Fixture::Type(MT::kRemoved));
	REQUIRE(told);
	CHECK(!Protocol::DecodeRemoved(*told)->banned);
	const auto gone = f.fake->WaitFor(3, Fixture::Type(MT::kPlayerLeft));
	REQUIRE(gone);
	CHECK(Protocol::DecodePlayerLeft(*gone)->playerId == bob);
	CHECK(f.fake->WaitDisconnected(2, std::chrono::seconds(30)));
	CHECK(f.server.Players() == 2u);
	CHECK(JoinBob(f, 4) == bob);  // the same number: the same person
}

TEST("host controls: a banned player is refused by their Steam account or by their game, on this server and the next one")
{
	TempFile file;
	{
		Fixture f{ Options(file.path) };
		(void)JoinHost(f);
		const auto info = Ask(f, { Action::kBan, JoinBob(f, 2) });
		CHECK(info.result == Result::kDone);
		REQUIRE(info.bans.size() == 1u);
		CHECK(info.bans[0].name == "Bob");
		CHECK(info.bans[0].bannedAt > 1700000000u);
		const auto told = f.fake->WaitFor(2, Fixture::Type(MT::kRemoved));
		REQUIRE(told);
		CHECK(Protocol::DecodeRemoved(*told)->banned);
		f.fake->SetIdentity(3, BOB_STEAM);
		CHECK(f.Refused(3, Fixture::MakeHello("Another", 0x999)) == Text::GetEnglish("reject.banned"));
		CHECK(f.Refused(4, Fixture::MakeHello("Another", BOB_GAME)) == Text::GetEnglish("reject.banned"));
		CHECK(f.Join(5, Fixture::MakeHello("Carol", 0xCA)));  // nobody else is
		for (const auto& line : f.LogLines()) {
			CHECK(line.find("Bob") == std::string::npos);
		}
	}
	std::ifstream in{ file.path };
	const std::string text{ std::istreambuf_iterator<char>{ in }, {} };
	CHECK(text.find("ban ") != std::string::npos);
	CHECK(text.find("Bob") == std::string::npos);
	in.close();

	Fixture    next{ Options(file.path) };
	const auto known = JoinHost(next);
	REQUIRE(known.bans.size() == 1u);
	CHECK(known.bans[0].name.empty());
	next.fake->SetIdentity(2, BOB_STEAM);
	CHECK(next.Refused(2, Fixture::MakeHello("Bob", BOB_GAME)) == Text::GetEnglish("reject.banned"));
	CHECK(Ask(next, { Action::kUnban, 0, known.bans[0].id }).bans.empty());
	(void)JoinBob(next, 3);
	BanList read;
	CHECK(read.Load(file.path).empty());
	CHECK(read.Size() == 0u);
}

TEST("host controls: a banned player with the wrong password hears of the ban, not of the password")
{
	auto options = Options();
	options.password = "mead";
	Fixture f{ options };
	f.fake->SetLocal(1);
	auto host = Fixture::MakeHello("Host", HOST_GAME);
	host.password = "mead";
	REQUIRE(f.Join(1, host));
	REQUIRE(f.fake->WaitFor(1, Fixture::Type(MT::kHostInfo)));
	auto bob = Fixture::MakeHello("Bob", BOB_GAME);
	bob.password = "mead";
	const auto welcome = f.Join(2, bob);
	REQUIRE(welcome);
	(void)Ask(f, { Action::kBan, welcome->playerId });
	bob.password = "ale";
	CHECK(f.Refused(3, bob) == Text::GetEnglish("reject.banned"));
}

TEST("host controls: nobody but the host is heard, and the host can't remove themself")
{
	Fixture f{ Options() };
	(void)JoinHost(f);
	const auto bob = JoinBob(f, 2);
	const auto carol = f.Join(3, Fixture::MakeHello("Carol", 0xCA));
	REQUIRE(carol);
	f.fake->Deliver(2, Protocol::Encode(Protocol::HostCommand{ Action::kBan, carol->playerId }));
	CHECK(f.LoggedSoon(std::format("player {} is not the host", bob)));
	CHECK(f.server.Players() == 3u);
	CHECK(!f.fake->WaitFor(2, Fixture::Type(MT::kHostInfo), std::chrono::milliseconds(50)));
	CHECK(Ask(f, { Action::kKick, carol->hostId }).result == Result::kRefused);
	CHECK(Ask(f, { Action::kBan, 77 }).result == Result::kRefused);
	CHECK(Ask(f, { Action::kUnban, 0, 77 }).result == Result::kRefused);
	CHECK(f.server.Players() == 3u);
}

TEST("host controls: one who claims the host's identity from another machine gets no list and no say")
{
	Fixture f{ Options() };
	const auto welcome = f.Join(2, Fixture::MakeHello("Mallory", HOST_GAME));
	REQUIRE(welcome);
	CHECK(welcome->hostId == 0u);
	const auto bob = f.Join(3, Fixture::MakeHello("Bob", BOB_GAME));
	REQUIRE(bob);
	f.fake->Deliver(2, Protocol::Encode(Protocol::HostCommand{ Action::kKick, bob->playerId }));
	CHECK(f.LoggedSoon("is not the host"));
	CHECK(f.server.Players() == 2u);
}

TEST("host controls: a ban that can't be written holds, and the host is told")
{
	TempFile file;
	auto     temp = file.path;
	temp += ".tmp";
	std::filesystem::create_directory(temp);  // where the list is first written: no file can be made there
	Fixture f{ Options(file.path) };
	(void)JoinHost(f);
	CHECK(Ask(f, { Action::kBan, JoinBob(f, 2) }).result == Result::kNotSaved);
	CHECK(f.Refused(3, Fixture::MakeHello("Bob", BOB_GAME)) == Text::GetEnglish("reject.banned"));
}

TEST("host controls: a player nothing is known of is removed, and the host is told they are not banned")
{
	Fixture f{ Options() };
	(void)JoinHost(f);
	const auto nobody = f.Join(2, Fixture::MakeHello("Nobody"));
	REQUIRE(nobody);
	const auto info = Ask(f, { Action::kBan, nobody->playerId });
	CHECK(info.result == Result::kNotBanned);
	CHECK(info.bans.empty());
	CHECK(f.server.Players() == 1u);
}

TEST("host rules: the host's go to every game, a joiner's too, and no one else's are taken")
{
	Fixture f{ Options() };
	(void)JoinHost(f);
	const auto bob = JoinBob(f, 2);
	const auto first = f.fake->WaitFor(2, Fixture::Type(MT::kRules));
	REQUIRE(first);
	CHECK((Protocol::DecodeRules(*first) == Protocol::Rules{}));  // none said yet: as without rules
	(void)f.fake->Take(1);
	const Protocol::Rules rules{ .friendlyFire = true, .downSeconds = 90, .difficulty = 5 };
	f.fake->Deliver(1, Protocol::Encode(rules));
	for (const PeerId peer : { 1, 2 }) {
		const auto told = f.fake->WaitFor(peer, Fixture::Type(MT::kRules));
		REQUIRE(told);
		CHECK((Protocol::DecodeRules(*told) == rules));
	}
	f.fake->Deliver(2, Protocol::Encode(Protocol::Rules{ .downSeconds = 600 }));
	CHECK(f.LoggedSoon(std::format("player {} is not the host, and sent rules", bob)));
	REQUIRE(f.Join(3, Fixture::MakeHello("Carol", 0xCA)));
	const auto late = f.fake->WaitFor(3, Fixture::Type(MT::kRules));
	REQUIRE(late);
	CHECK((Protocol::DecodeRules(*late) == rules));
}

TEST("blow damage: a player's goes to the others under their own name, and to whoever joins later")
{
	Fixture f{ Options() };
	(void)JoinHost(f);
	const auto bob = JoinBob(f, 2);
	(void)f.fake->Take(1);
	f.fake->Deliver(2, Protocol::Encode(Protocol::BlowDamage{ .player = 1, .right = 41.5f, .left = 8.0f }));  // not theirs to say who
	const Protocol::BlowDamage blows{ .player = bob, .right = 41.5f, .left = 8.0f };
	const auto                 told = f.fake->WaitFor(1, Fixture::Type(MT::kBlowDamage));
	REQUIRE(told);
	CHECK((Protocol::DecodeBlowDamage(*told) == blows));
	REQUIRE(f.Join(3, Fixture::MakeHello("Carol", 0xCA)));
	const auto late = f.fake->WaitFor(3, Fixture::Type(MT::kBlowDamage));
	REQUIRE(late);
	CHECK((Protocol::DecodeBlowDamage(*late) == blows));
}

TEST("blow damage: nothing but a number a blow can do is read")
{
	const auto reads = [](float a_right, float a_left) { return Protocol::DecodeBlowDamage(Protocol::Encode(Protocol::BlowDamage{ .right = a_right, .left = a_left })).has_value(); };
	CHECK(reads(0.0f, Protocol::BlowDamage::MOST));
	CHECK(!reads(-1.0f, 0.0f));
	CHECK(!reads(0.0f, 100001.0f));
	CHECK(!reads(std::numeric_limits<float>::quiet_NaN(), 0.0f));
	CHECK(!reads(0.0f, std::numeric_limits<float>::infinity()));
	auto packet = Protocol::Encode(Protocol::BlowDamage{ .right = 1.0f });
	packet.push_back(0);
	CHECK(!Protocol::DecodeBlowDamage(packet));
}

TEST("host rules: they come back as they went, and nothing out of range is read")
{
	const Protocol::Rules rules{ .friendlyFire = true, .downSeconds = 600, .difficulty = 0 };
	CHECK((Protocol::DecodeRules(Protocol::Encode(rules)) == rules));
	const Protocol::Rules duels{ .duels = true };
	CHECK((Protocol::DecodeRules(Protocol::Encode(duels)) == duels));
	CHECK(!Protocol::DecodeRules(Protocol::Encode(Protocol::Rules{ .downSeconds = 14 })));
	CHECK(!Protocol::DecodeRules(Protocol::Encode(Protocol::Rules{ .downSeconds = 601 })));
	CHECK(!Protocol::DecodeRules(Protocol::Encode(Protocol::Rules{ .difficulty = 6 })));
	auto packet = Protocol::Encode(rules);
	packet[1] = 4;
	CHECK(!Protocol::DecodeRules(packet));
	packet.pop_back();
	CHECK(!Protocol::DecodeRules(packet));
}

TEST("ban list: saved and read back, matched by either identity, lifted by its id")
{
	TempFile file;
	BanList  bans{ 0x5A17 };
	CHECK(!bans.Find(BOB_STEAM, BOB_GAME));
	CHECK(bans.Add(0, 0, 1, "Nobody") == nullptr);
	const auto entry = bans.Add(BOB_STEAM, BOB_GAME, 1792000000, "Bob");
	REQUIRE(entry);
	const auto id = entry->Id();
	CHECK(entry->Alias().size() == 7u);
	CHECK(bans.Find(BOB_STEAM, 0) != nullptr);
	CHECK(bans.Find(0, BOB_GAME) != nullptr);
	CHECK(bans.Find(BOB_STEAM + 1, BOB_GAME + 1) == nullptr);
	CHECK(bans.Add(BOB_STEAM, 0, 5, "Bob again") != nullptr);  // the same account: still one ban
	CHECK(bans.Size() == 1u);
	REQUIRE(bans.Save(file.path));
	BanList read;
	CHECK(read.Load(file.path).empty());
	REQUIRE(read.Size() == 1u);
	CHECK(read.Find(BOB_STEAM, 0) != nullptr);  // the file's salt, not the new list's own
	CHECK(read.Entries()[0].Id() == id);
	CHECK(read.Entries()[0].bannedAt == 1792000000u);
	CHECK(read.Entries()[0].name.empty());
	CHECK(read.Remove(id));
	CHECK(!read.Remove(id));
	BanList other{ 0x0DD };  // another host's file: another salt
	(void)other.Add(BOB_STEAM, BOB_GAME, 1, "");
	CHECK(other.Entries()[0].Id() != id);
}

TEST("ban list: a file without its salt keeps none and says so; one that is not there is empty; one that can't be read is left alone")
{
	TempFile file;
	std::ofstream{ file.path } << "ban 0123456789abcdef 0000000000000000 1\nnonsense\n";
	BanList unsalted;
	CHECK(!unsalted.Load(file.path).empty());
	CHECK(unsalted.Size() == 0u);
	std::filesystem::remove(file.path);
	BanList missing;
	CHECK(missing.Load(file.path).empty());
	CHECK(missing.Size() == 0u);
	std::filesystem::create_directory(file.path);  // there, and no file to read
	BanList unread;
	CHECK(!unread.Load(file.path).empty());
	(void)unread.Add(1, 2, 3, "");
	CHECK(!unread.Save(file.path));
	CHECK(std::filesystem::is_directory(file.path));
}

TEST("protocol: the host's messages come back as they went, and nothing cut short or out of range is read")
{
	const Protocol::HostCommand command{ Action::kUnban, 7, 0xABCDEF0123456789ull };
	auto                        packet = Protocol::Encode(command);
	CHECK(Protocol::DecodeHostCommand(packet) == command);
	CHECK(!Protocol::DecodeHostCommand(std::span{ packet }.first(packet.size() - 1)));
	packet[1] = 9;
	CHECK(!Protocol::DecodeHostCommand(packet));
	CHECK(Protocol::DecodeRemoved(Protocol::Encode(Protocol::Removed{ true }))->banned);
	Protocol::HostInfo info{ .result = Result::kNotSaved };
	for (std::uint64_t i = 1; i <= 70; ++i) {
		info.bans.push_back({ i, 1000 + i, "Name" });
	}
	auto       sent = Protocol::Encode(info);
	const auto read = Protocol::DecodeHostInfo(sent);
	REQUIRE(read);
	CHECK(read->result == Result::kNotSaved);
	REQUIRE(read->bans.size() == Protocol::MAX_BANS_SENT);
	CHECK(read->bans[3] == info.bans[3]);
	CHECK(!Protocol::DecodeHostInfo(std::span{ sent }.first(sent.size() - 1)));
	sent[2] = 65;
	CHECK(!Protocol::DecodeHostInfo(sent));
}
