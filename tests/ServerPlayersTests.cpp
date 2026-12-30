// What a player is like and says, handler by handler (common/server/Players.cpp), without a server round it (WorldFixture.h).

#include "WorldFixture.h"

namespace
{
	using namespace std::chrono_literals;
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
}

TEST("server players: a chat line goes to everybody, its sender too, and one that breaks the rules to nobody")
{
	WorldFixture f;
	const auto   sent = f.Hear(2, &World::onChat, Protocol::Encode(Protocol::ChatSay{ 7, "Over here." }));
	REQUIRE(f.To(sent) == (Peers{ 1, 2, 3 }));
	for (const auto& one : sent) {
		CHECK((Protocol::DecodeChatLine(one.packet) == Protocol::ChatLine{ 2, "Over here." }));
		CHECK(one.reliable);
	}
	const auto refused = f.Hear(2, &World::onChat, Protocol::Encode(Protocol::ChatSay{ 8, "two  blanks" }));
	REQUIRE(f.To(refused) == Peers{ 2 });
	CHECK((Protocol::DecodeChatRefusal(refused[0].packet) == Protocol::ChatRefusal{ 8, Protocol::ChatRefusal::kNotAllowed }));
}

TEST("server players: looks past the budget are kept, and the newest goes to the others once there is room")
{
	WorldFixture f;
	auto         looks = ProtocolSamples::PlayerLook();
	const auto   say = [&](float a_weight) {
		looks.weight = a_weight;
		return f.Hear(2, &World::onPlayerLooks, Protocol::Encode(looks));
	};
	int passed = 0;
	while (passed < 100 && WorldFixture::To(say(static_cast<float>(passed))) == (Peers{ 1, 3 })) {
		++passed;
	}
	CHECK(passed > 0);
	REQUIRE(passed < 100);
	CHECK(say(99.0f).empty());
	CHECK(f.Tend(2, &World::owedLooks).empty());
	f.passed += 5s;
	const auto late = f.Tend(2, &World::owedLooks);
	REQUIRE(f.To(late) == (Peers{ 1, 3 }));
	const auto heard = Protocol::DecodeRemoteLooks(late[0].packet);
	REQUIRE(heard);
	CHECK(heard->playerId == 2u);
	CHECK(heard->looks == looks);
	CHECK(f.Tend(2, &World::owedLooks).empty());  // said once
	CHECK(say(99.0f).empty());                    // the same again is nothing new
}

TEST("server players: a ping is answered once by each of the others, and by nobody once it is gone")
{
	using Word = Protocol::PingWord;
	WorldFixture f;
	const auto   answer = Protocol::Encode(Word{ .word = Word::kOnMyWay, .about = 2 });
	CHECK(f.Hear(1, &World::onPingWord, answer).empty());  // there is none yet
	const auto ping = Protocol::Encode(Protocol::Ping{ .kind = Protocol::PingKind::kThing, .target = ProtocolSamples::REF, .worldspace = ProtocolSamples::WORLD });
	CHECK(f.To(f.Hear(2, &World::onPing, ping)) == (Peers{ 1, 3 }));
	const auto said = f.Hear(1, &World::onPingWord, answer);
	REQUIRE(f.To(said) == (Peers{ 1, 2, 3 }));
	CHECK((Protocol::DecodePingWord(said[0].packet) == Word{ 1, Word::kOnMyWay, 2 }));
	CHECK(f.Hear(1, &World::onPingWord, answer).empty());
	CHECK(f.To(f.Hear(2, &World::onPingWord, Protocol::Encode(Word{ .word = Word::kGone }))) == (Peers{ 1, 3 }));
	CHECK(f.Hear(3, &World::onPingWord, answer).empty());
}
