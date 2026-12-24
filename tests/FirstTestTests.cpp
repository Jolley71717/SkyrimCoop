#include "Test.h"

#include "AddressLibraryFile.h"
#include "DevLine.h"
#include "FirstTest.h"
#include "MainQueue.h"
#include "net/RelayProbe.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

// The game-free parts of the first test in a game: the Address Library's file name, the developer channel's lines,
// the main thread's queue, the relay probe and the log lines of the lobby test (docs/GETTING-STARTED.md).

using namespace std::chrono_literals;

TEST("address library: the tested game reads versionlib-1-7-104-0.bin, the old line version-*.bin")
{
	CHECK(AddressLibraryFile::Name(1, 7, 104, 0) == "versionlib-1-7-104-0.bin");
	CHECK(AddressLibraryFile::Path(1, 7, 104, 0) == "Data/SKSE/Plugins/versionlib-1-7-104-0.bin");
	CHECK(AddressLibraryFile::Name(1, 6, 1170, 0) == "versionlib-1-6-1170-0.bin");
	CHECK(AddressLibraryFile::Name(1, 6, 317, 0) == "versionlib-1-6-317-0.bin");
	CHECK(AddressLibraryFile::Name(1, 5, 97, 0) == "version-1-5-97-0.bin");
	CHECK(AddressLibraryFile::Name(2, 0, 0, 0) == "versionlib-2-0-0-0.bin");
}

TEST("dev line: bytes in any pieces come out as whole lines, without line ends or empty lines")
{
	DevLine::LineBuffer buffer;
	buffer.Append("auth ab");
	CHECK(!buffer.Next());
	buffer.Append("cd\r\n\r\n\nsteam ho");
	CHECK(buffer.Next() == std::optional<std::string>{ "auth abcd" });
	CHECK(!buffer.Next());
	buffer.Append("st\nstatus\n");
	CHECK(buffer.Next() == std::optional<std::string>{ "steam host" });
	CHECK(buffer.Next() == std::optional<std::string>{ "status" });
	CHECK(!buffer.Next());
	CHECK(!buffer.Overflowed());
}

TEST("dev line: a line with no end that outgrows the limit overflows; a long line that ends does not")
{
	DevLine::LineBuffer endless;
	endless.Append(std::string(DevLine::MAX_LINE + 1, 'x'));
	CHECK(endless.Overflowed());

	DevLine::LineBuffer ended;
	ended.Append(std::string(DevLine::MAX_LINE + 1, 'x') + "\n");
	CHECK(!ended.Overflowed());
	CHECK(ended.Next()->size() == DevLine::MAX_LINE + 1);
}

TEST("dev line: a command is split from its arguments, and the arguments into words")
{
	const auto join = DevLine::Split("steam join 109775241234567890");
	CHECK(join.name == "steam");
	CHECK(join.args == "join 109775241234567890");
	const auto words = DevLine::Words("  join   109775241234567890 ");
	REQUIRE(words.size() == 2);
	CHECK(words[0] == "join");
	CHECK(words[1] == "109775241234567890");
	CHECK(DevLine::Split("status").name == "status");
	CHECK(DevLine::Split("status").args.empty());
	CHECK(DevLine::Words("").empty());
}

TEST("dev line: describe names our player, a stand-in by its player id or the first, or a reference by its hex form id")
{
	using Kind = DevLine::DescribeTarget::Kind;
	const auto Is = [](std::string_view a_args, Kind a_kind, std::uint32_t a_value) { return DevLine::DescribeArgs(a_args) == std::optional<DevLine::DescribeTarget>{ DevLine::DescribeTarget{ a_kind, a_value } }; };
	CHECK(Is("player", Kind::kPlayer, 0));
	CHECK(Is(" standin ", Kind::kStandIn, 0));
	CHECK(Is("standin 2", Kind::kStandIn, 2));
	CHECK(Is("0001A690", Kind::kForm, 0x0001A690));
	CHECK(Is("0xff000d05", Kind::kForm, 0xFF000D05));
	CHECK(Is("14", Kind::kForm, 0x14));
	CHECK(!DevLine::DescribeArgs(""));
	CHECK(!DevLine::DescribeArgs("0"));
	CHECK(!DevLine::DescribeArgs("standin 0"));
	CHECK(!DevLine::DescribeArgs("standin x"));
	CHECK(!DevLine::DescribeArgs("standin 2 3"));
	CHECK(!DevLine::DescribeArgs("player 2"));
	CHECK(!DevLine::DescribeArgs("123456789"));
	CHECK(!DevLine::DescribeArgs("12g4"));
	CHECK(DevLine::Hex("0x") == std::nullopt);
}

TEST("dev line: describe standin means the player's live stand-in, or the only one: never a deleted one, never one of several")
{
	using V = std::vector<DevLine::StandInNow>;
	const auto Pick = [](const V& a_all, std::uint32_t a_player) { return DevLine::PickStandIn(a_all, a_player); };
	CHECK(!Pick({}, 0).index);
	CHECK(Pick({}, 0).why.empty());
	CHECK(Pick({ { 2, false } }, 0).index == 0u);
	CHECK(Pick({ { 2, true }, { 3, false } }, 0).index == 1u);  // the first is on its way out
	CHECK(!Pick({ { 2, true } }, 0).index);
	CHECK(!Pick({ { 2, true } }, 2).index);
	CHECK(Pick({ { 2, false }, { 3, false } }, 3).index == 1u);
	CHECK(!Pick({ { 2, false } }, 3).index);
	const auto several = Pick({ { 3, false }, { 2, false } }, 0);
	CHECK(!several.index);
	CHECK(several.why == "error: 2 stand-ins here, of players 2, 3: describe standin <player id>");
}

TEST("dev line: describe name:<text> names the nearest actor whose name holds it, in lower case, its blanks kept")
{
	using Kind = DevLine::DescribeTarget::Kind;
	const auto named = DevLine::DescribeArgs(" name:Lucan Valerius ");
	CHECK(named && named->kind == Kind::kName && named->name == "lucan valerius");
	CHECK(DevLine::DescribeArgs("name:horse")->name == "horse");
	CHECK(!DevLine::DescribeArgs("name:"));
	CHECK(!DevLine::DescribeArgs("name:  "));
	CHECK(!DevLine::DescribeArgs("Name:horse"));
}

TEST("dev line: describe's fields are one word each, forms named the same whatever the load order, lists sorted once")
{
	CHECK(DevLine::FormToken("Skyrim.esm", 0x00012E49, false) == "Skyrim.esm:012E49");
	CHECK(DevLine::FormToken("Dawnguard.esm", 0x02003F7A, false) == "Dawnguard.esm:003F7A");
	CHECK(DevLine::FormToken("Dawnguard.esm", 0x05003F7A, false) == "Dawnguard.esm:003F7A");  // another load order, the same token
	CHECK(DevLine::FormToken("ccBGSSSE001-Fish.esm", 0xFE00A801, true) == "ccBGSSSE001-Fish.esm:801");
	CHECK(DevLine::FormToken("My Armor Mod.esp", 0x0A000D62, false) == "My_Armor_Mod.esp:000D62");
	CHECK(DevLine::FormToken("Skyrim.esm", 0xFF000D05, false) == "FF:FF000D05");
	CHECK(DevLine::FormToken("", 0x00000014, false) == "?:00000014");
	CHECK(DevLine::FormToken("Skyrim.esm", 0, false) == "none");

	CHECK((DevLine::TokenList({ "b:000002", "a:000001", "b:000002", "none" }) == "a:000001,b:000002"));
	CHECK((DevLine::TokenList({}) == "none"));
	CHECK((DevLine::TokenList({ "none" }) == "none"));

	CHECK(DevLine::Value("") == "none");
	CHECK(DevLine::Value("a b\tc") == "a_b_c");
	CHECK((DevLine::Fields({ { "what", "player" }, { "race", "" }, { "tex", "textures\\a b.dds" } }) == "what=player race=none tex=textures\\a_b.dds"));
}

namespace
{
	DevLine::FaceParts SomeFace()
	{
		DevLine::FaceParts face;
		face.race = "Skyrim.esm:013746";
		face.sex = "m";
		face.headParts = { "Skyrim.esm:0E4BA9", "Skyrim.esm:01BD9F", "Skyrim.esm:051622" };
		face.hairRgb = 0x2A1C14;
		face.tints = { { 7, 0xC8A08C }, { 2, 0x5A2020 }, { 11, 0x000000 } };
		face.morphs = std::vector<float>(19, 0.0f);
		face.morphs[3] = 0.25f;
		face.morphs[18] = std::bit_cast<float>(0x7F7FFFFFu);  // not set
		face.presets = { 2, -1, 0, 1 };
		face.weight = 50.0f;
		return face;
	}
}

TEST("dev line: a face's fingerprint is the same whatever order the engine holds its parts and tints in")
{
	const auto a = DevLine::FaceFingerprint(SomeFace());
	auto       shuffled = SomeFace();
	std::ranges::reverse(shuffled.headParts);
	std::ranges::reverse(shuffled.tints);
	shuffled.tints.push_back({ 2, 0x5A2020 });  // the same layer twice counts once
	const auto b = DevLine::FaceFingerprint(shuffled);
	CHECK(a.face == b.face);
	CHECK(a.headParts == "Skyrim.esm:01BD9F,Skyrim.esm:051622,Skyrim.esm:0E4BA9");
	CHECK(a.tintColors == "2:5A2020,7:C8A08C,11:000000");
	CHECK(a.hairColor == "2A1C14");
	CHECK(a.weight == "50.0");
	CHECK(a.face.size() == 8);
	CHECK(a.morphs.size() == 8);
	CHECK(b.tintColors == a.tintColors);
}

TEST("dev line: a face's fingerprint rounds a slider to 0.01 and the weight to 0.1, and tells any real change")
{
	const auto a = DevLine::FaceFingerprint(SomeFace());
	auto       near = SomeFace();
	near.morphs[3] = 0.2504f;  // a float sent and read back
	near.weight = 50.04f;
	CHECK(DevLine::FaceFingerprint(near).face == a.face);
	CHECK(DevLine::FaceFingerprint(near).morphs == a.morphs);
	auto slider = SomeFace();
	slider.morphs[3] = 0.27f;
	CHECK(DevLine::FaceFingerprint(slider).morphs != a.morphs);
	CHECK(DevLine::FaceFingerprint(slider).face != a.face);
	auto unset = SomeFace();
	unset.morphs[18] = std::numeric_limits<float>::infinity();  // unset either way
	CHECK(DevLine::FaceFingerprint(unset).face == a.face);
	auto preset = SomeFace();
	preset.presets[0] = 3;
	CHECK(DevLine::FaceFingerprint(preset).morphs != a.morphs);
	auto hair = SomeFace();
	hair.hairRgb = 0x2A1C15;
	CHECK(DevLine::FaceFingerprint(hair).face != a.face);
	CHECK(DevLine::FaceFingerprint(hair).hairColor == "2A1C15");
	auto part = SomeFace();
	part.headParts[0] = "Skyrim.esm:0E4BAA";
	CHECK(DevLine::FaceFingerprint(part).face != a.face);
	auto tint = SomeFace();
	tint.tints[0].second = 0xC8A08D;
	CHECK(DevLine::FaceFingerprint(tint).face != a.face);
	auto heavy = SomeFace();
	heavy.weight = 50.2f;
	CHECK(DevLine::FaceFingerprint(heavy).face != a.face);
	auto other = SomeFace();
	other.sex = "f";
	CHECK(DevLine::FaceFingerprint(other).face != a.face);
	other = SomeFace();
	other.race = "Skyrim.esm:013741";
	CHECK(DevLine::FaceFingerprint(other).face != a.face);
	DevLine::FaceParts none;
	const auto empty = DevLine::FaceFingerprint(none);
	CHECK(empty.headParts == "none");
	CHECK(empty.hairColor == "none");
	CHECK(empty.tintColors == "none");
	CHECK(empty.morphs == "none");
	CHECK(DevLine::Fnv1a("") == 2166136261u);
	CHECK(DevLine::Fnv1a("a") == 0xE40C292Cu);
}

TEST("dev line: only the exact token authorises; an empty token never does")
{
	CHECK(DevLine::Authorises("auth 0123abcd", "0123abcd"));
	CHECK(!DevLine::Authorises("auth 0123abce", "0123abcd"));
	CHECK(!DevLine::Authorises("auth 0123abc", "0123abcd"));
	CHECK(!DevLine::Authorises("auth 0123abcdd", "0123abcd"));
	CHECK(!DevLine::Authorises("0123abcd", "0123abcd"));
	CHECK(!DevLine::Authorises("auth ", ""));
	CHECK(!DevLine::Authorises("auth x", ""));
}

TEST("dev line: numbers are whole decimal numbers or nothing")
{
	CHECK(DevLine::Number("109775241234567890") == std::optional<std::uint64_t>{ 109775241234567890ull });
	CHECK(DevLine::Number("5") == std::optional<std::uint64_t>{ 5 });
	CHECK(!DevLine::Number(""));
	CHECK(!DevLine::Number("5x"));
	CHECK(!DevLine::Number("-5"));
	CHECK(!DevLine::Number("99999999999999999999999"));
}

TEST("main queue: work posted from other threads runs on Drain, once each, in the order posted")
{
	MainQueue          queue;
	std::vector<int>   ran;
	std::atomic<int>   posted{ 0 };
	std::vector<std::thread> threads;
	for (int t = 0; t < 4; ++t) {
		threads.emplace_back([&, t] {
			for (int i = 0; i < 100; ++i) {
				queue.Post([&ran, t, i] { ran.push_back(t * 1000 + i); });
				++posted;
			}
		});
	}
	for (auto& thread : threads) {
		thread.join();
	}
	CHECK(queue.Waiting() == 400);
	CHECK(queue.Drain() == 400);
	CHECK(ran.size() == 400);
	CHECK(queue.Waiting() == 0);
	CHECK(queue.Drain() == 0);
	// within one thread, the order it posted in
	for (int t = 0; t < 4; ++t) {
		int last = -1;
		for (const int each : ran) {
			if (each / 1000 == t) {
				CHECK(each % 1000 == last + 1);
				last = each % 1000;
			}
		}
		CHECK(last == 99);
	}
	CHECK(queue.Most() == 400);
}

TEST("main queue: work that posts more runs that at the next Drain, not in the same one")
{
	MainQueue queue;
	int       second = 0;
	queue.Post([&] { queue.Post([&] { ++second; }); });
	CHECK(queue.Drain() == 1);
	CHECK(second == 0);
	CHECK(queue.Drain() == 1);
	CHECK(second == 1);
}

TEST("main queue: a piece of work that throws loses only itself; the rest runs at the next Drain, in order, before what came later")
{
	MainQueue        queue;
	std::vector<int> ran;
	queue.Post([&] { ran.push_back(1); });
	queue.Post([&] {
		queue.Post([&] { ran.push_back(4); });
		throw std::runtime_error("no");
	});
	queue.Post([&] { ran.push_back(2); });
	queue.Post({});
	queue.Post([&] { ran.push_back(3); });
	bool threw = false;
	try {
		queue.Drain();
	} catch (const std::runtime_error&) {
		threw = true;
	}
	CHECK(threw);
	CHECK(ran == std::vector<int>{ 1 });
	CHECK(queue.Drain() == 4);
	CHECK((ran == std::vector<int>{ 1, 2, 3, 4 }));
}

TEST("relay probe: a ping is answered with a pong of its number, and the pong gives the round trip")
{
	const RelayProbe::Clock::time_point t0{};
	RelayProbe                          host, friendGame;

	const auto ping = friendGame.Ping(t0);
	CHECK(ping == "skyrimcoop ping 1");

	const auto heard = host.Hear(ping, t0 + 20ms);
	CHECK(heard.kind == RelayProbe::Kind::kPing);
	CHECK(heard.number == 1);
	CHECK(heard.reply == "skyrimcoop pong 1");

	const auto answer = friendGame.Hear(heard.reply, t0 + 45ms);
	CHECK(answer.kind == RelayProbe::Kind::kPong);
	REQUIRE(answer.rtt.has_value());
	CHECK(*answer.rtt == 45ms);

	const auto summary = friendGame.Summarise(t0 + 1s, 5s);
	CHECK(summary.sent == 1);
	CHECK(summary.answered == 1);
	CHECK(summary.lost == 0);
	CHECK(summary.minMs == 45.0);
	CHECK(summary.maxMs == 45.0);
	CHECK(host.Summarise(t0 + 1s, 5s).pingsAnswered == 1);
}

TEST("relay probe: an answer that comes twice counts once, and other traffic is not ours")
{
	const RelayProbe::Clock::time_point t0{};
	RelayProbe                          probe;
	probe.Ping(t0);
	CHECK(probe.Hear("skyrimcoop pong 1", t0 + 10ms).kind == RelayProbe::Kind::kPong);
	CHECK(probe.Hear("skyrimcoop pong 1", t0 + 11ms).kind == RelayProbe::Kind::kStrayPong);
	CHECK(probe.Hear("skyrimcoop pong 7", t0 + 11ms).kind == RelayProbe::Kind::kStrayPong);
	CHECK(probe.Hear("skyrimcoop self test", t0).kind == RelayProbe::Kind::kNotOurs);
	CHECK(probe.Hear("skyrimcoop ping 0", t0).kind == RelayProbe::Kind::kNotOurs);
	CHECK(probe.Hear("skyrimcoop ping x", t0).kind == RelayProbe::Kind::kNotOurs);
	CHECK(probe.Hear("hello", t0).kind == RelayProbe::Kind::kNotOurs);
	CHECK(probe.Hear("", t0).kind == RelayProbe::Kind::kNotOurs);
	const auto summary = probe.Summarise(t0 + 1s, 5s);
	CHECK(summary.answered == 1);
	CHECK(summary.strayPongs == 2);
	CHECK(summary.pingsAnswered == 0);
}

TEST("relay probe: an unanswered ping is waiting until the timeout, then lost; the median is a measured value")
{
	const RelayProbe::Clock::time_point t0{};
	RelayProbe                          probe;
	for (int i = 0; i < 5; ++i) {
		probe.Ping(t0);
	}
	probe.Hear("skyrimcoop pong 1", t0 + 30ms);
	probe.Hear("skyrimcoop pong 2", t0 + 10ms);
	probe.Hear("skyrimcoop pong 3", t0 + 20ms);
	probe.Hear("skyrimcoop pong 4", t0 + 40ms);

	const auto early = probe.Summarise(t0 + 1s, 5s);
	CHECK(early.sent == 5);
	CHECK(early.answered == 4);
	CHECK(early.waiting == 1);
	CHECK(early.lost == 0);
	CHECK(early.minMs == 10.0);
	CHECK(early.medianMs == 20.0);
	CHECK(early.maxMs == 40.0);

	const auto late = probe.Summarise(t0 + 6s, 5s);
	CHECK(late.waiting == 0);
	CHECK(late.lost == 1);
	CHECK(RelayProbe::Describe(late) == "sent=5 answered=4 waiting=0 lost=1 pingsAnswered=0 strayPongs=0 rttMs min=10.0 median=20.0 max=40.0");
}

TEST("relay probe: after a reset the numbers go on, so a late answer to an old ping is a stray")
{
	const RelayProbe::Clock::time_point t0{};
	RelayProbe                          probe;
	probe.Ping(t0);
	probe.Reset();
	CHECK(probe.Ping(t0) == "skyrimcoop ping 2");
	CHECK(probe.Hear("skyrimcoop pong 1", t0 + 5ms).kind == RelayProbe::Kind::kStrayPong);
	CHECK(probe.Hear("skyrimcoop pong 2", t0 + 5ms).kind == RelayProbe::Kind::kPong);
	CHECK(probe.Summarise(t0, 5s).sent == 1);
}

TEST("first test: the host's log says when its lobby opened and when a player joined, with times")
{
	const FirstTest::Clock::time_point t0{};
	FirstTest                          test;
	CHECK(test.Look({}, t0).empty());
	test.AskedToHost(t0);
	CHECK(test.Look({ .hosting = true }, t0 + 100ms).empty());  // asked, no lobby yet: nothing to say

	auto lines = test.Look({ .hosting = true, .lobby = 109775241234567890ull, .members = 1 }, t0 + 850ms);
	REQUIRE(lines.size() == 1);
	CHECK(lines[0] == "First test: lobby open (lobby 109775241234567890) 850 ms after it was asked for");

	CHECK(test.Look({ .hosting = true, .lobby = 109775241234567890ull, .members = 1 }, t0 + 2s).empty());
	lines = test.Look({ .hosting = true, .lobby = 109775241234567890ull, .members = 2 }, t0 + 10850ms);
	REQUIRE(lines.size() == 1);
	CHECK(lines[0] == "First test: a player joined our lobby (2 members) 10000 ms after it opened");

	lines = test.Look({ .hosting = true, .lobby = 109775241234567890ull, .members = 1 }, t0 + 20s);
	REQUIRE(lines.size() == 1);
	CHECK(lines[0] == "First test: a player left our lobby (1 members)");

	lines = test.Look({}, t0 + 21s);
	REQUIRE(lines.size() == 1);
	CHECK(lines[0] == "First test: left lobby 109775241234567890");
}

TEST("first test: the friend's log says when it joined, timed from the ask, or that nobody asked through the channel")
{
	const FirstTest::Clock::time_point t0{};
	FirstTest                          test;
	test.AskedToJoin(t0);
	auto lines = test.Look({ .lobby = 109775241234567890ull, .members = 2 }, t0 + 1200ms);
	REQUIRE(lines.size() == 1);
	CHECK(lines[0] == "First test: joined lobby 109775241234567890 (2 members) 1200 ms after it was asked for");

	FirstTest invited;  // a real invite: the channel asked nothing
	lines = invited.Look({ .lobby = 109775241234567891ull, .members = 2 }, t0 + 1s);
	REQUIRE(lines.size() == 1);
	CHECK(lines[0].starts_with("First test: joined lobby 109775241234567891 (2 members) (not asked for"));
}

TEST("first test: a lobby changed for another in one look says both, the old one first")
{
	const FirstTest::Clock::time_point t0{};
	FirstTest                          test;
	test.Look({ .lobby = 109775241234567890ull, .members = 2 }, t0);
	const auto lines = test.Look({ .lobby = 109775241234567891ull, .members = 3 }, t0 + 1s);
	REQUIRE(lines.size() == 2);
	CHECK(lines[0] == "First test: left lobby 109775241234567890");
	CHECK(lines[1].starts_with("First test: joined lobby 109775241234567891 (3 members)"));
}

TEST("main thread: every call off it is counted, each place said once")
{
	OffThreadTally tally;
	CHECK(tally.Count() == 0);
	CHECK(tally.Note("Drops: a copy placed"));
	CHECK(!tally.Note("Drops: a copy placed"));
	CHECK(tally.Note("Loot: a container's inventory changed"));
	CHECK(tally.Count() == 3);
	std::vector<std::thread> threads;
	for (int t = 0; t < 4; ++t) {
		threads.emplace_back([&] {
			for (int i = 0; i < 100; ++i) {
				(void)tally.Note("Traps: a trap made");
			}
		});
	}
	for (auto& thread : threads) {
		thread.join();
	}
	CHECK(tally.Count() == 403);
}
