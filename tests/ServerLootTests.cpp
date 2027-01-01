// The moves of loot and the houses, handler by handler (common/server/Loot.cpp), without a server round it (WorldFixture.h): who hears of
// a move, and that nobody hears of any before the session knows which houses are theirs.

#include "WorldFixture.h"

namespace
{
	using namespace std::chrono_literals;
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using MT = Protocol::MessageType;
	using Protocol::HouseClaim;
	using Protocol::HouseRule;
	using Protocol::LootEntry;

	constexpr std::uint32_t HOUSE = 0x0001C000;

	std::vector<std::uint8_t> Take(std::uint32_t a_tag, std::uint32_t a_house = 0)
	{
		auto move = ProtocolSamples::Move(LootEntry::kTake, 2, a_tag);
		move.number = move.playerId = 0;
		move.house = a_house;
		return Protocol::Encode(Protocol::LootBatch{ .entries = { move } });
	}
	void Say(WorldFixture& a_f, PeerId a_player, HouseClaim a_claim = {}) { a_f.Hear(a_player, &World::onHouses, Protocol::Encode(a_claim)); }
	std::vector<std::uint8_t> Ask(std::uint32_t a_ask) { return Protocol::Encode(Protocol::LootAsk{ .ask = a_ask }); }
}

TEST("server loot: a move goes to all whose houses are known, and the others hear of it once they have said theirs")
{
	WorldFixture f;
	Say(f, 1);
	Say(f, 2);
	const auto news = f.Hear(2, &World::onLoot, Take(7));
	REQUIRE(f.To(news) == (Peers{ 1, 2 }));
	const auto heard = Protocol::DecodeLootBatch(news[0].packet);
	REQUIRE(heard && heard->entries.size() == 1);
	CHECK(heard->entries[0].number == 1u);
	CHECK(heard->entries[0].playerId == 2u);
	CHECK(heard->entries[0].tag == 7u);

	CHECK(f.Hear(3, &World::onAskLoot, Ask(4)).empty());
	CHECK(f.Tend(3, &World::owedLoot).empty());
	Say(f, 3);
	const auto late = f.Tend(3, &World::owedLoot);
	REQUIRE(f.To(late) == (Peers{ 3, 3 }));
	const auto missed = Protocol::DecodeLootBatch(late[0].packet);
	REQUIRE(missed && missed->entries.size() == 1);
	CHECK(missed->ask == 4u);
	CHECK(missed->entries[0].number == 1u);
	const auto upTo = Protocol::DecodeLootCaughtUp(late[1].packet);
	REQUIRE(upTo);
	CHECK(upTo->next == 2u);
	CHECK(f.Tend(3, &World::owedLoot).empty());
}

TEST("server loot: at a house closed to them a player's move is not taken, and they alone hear so; the owner's goes to all")
{
	WorldFixture f;
	Say(f, 1);
	Say(f, 3);
	Say(f, 2, { .houses = { HOUSE }, .rule = HouseRule::kOwner });
	f.passed += 1h;  // past the time a move of just before still counts
	const auto closed = f.Hear(3, &World::onLoot, Take(8, HOUSE));
	REQUIRE(f.To(closed) == Peers{ 3 });
	CHECK(Protocol::PeekType(closed[0].packet) == MT::kLootAnswer);
	const auto answer = Protocol::DecodeLootBatch(closed[0].packet);
	REQUIRE(answer && answer->entries.size() == 1);
	CHECK(answer->entries[0].answer == LootEntry::kClosed);
	CHECK(f.world.loot.Size() == 0u);
	CHECK(f.To(f.Hear(2, &World::onLoot, Take(9, HOUSE))) == (Peers{ 1, 2, 3 }));
}

TEST("server loot: what a player made comes back to them out of a closed house, and goes from the owner's copy; a plain thing does not")
{
	WorldFixture f;
	Say(f, 1);
	Say(f, 3);
	Say(f, 2, { .houses = { HOUSE }, .rule = HouseRule::kOwner });
	f.passed += 1h;
	auto move = ProtocolSamples::Move(LootEntry::kTake, 2, 8);
	move.number = move.playerId = move.spawner = 0;
	move.house = HOUSE;
	move.undo = false;
	move.marks = { .health = 1.5f, .name = "Gift" };
	const auto say = [&] { return f.Hear(3, &World::onLoot, Protocol::Encode(Protocol::LootBatch{ .entries = { move } })); };
	CHECK(f.To(say()) == Peers{ 3 });  // a take like any other: not theirs to make there
	CHECK(f.world.loot.Size() == 0u);
	move.back = true;
	const auto told = say();
	CHECK(f.To(told) == (Peers{ 1, 2, 3 }));
	const auto heard = Protocol::DecodeLootBatch(told[0].packet);
	REQUIRE(heard && heard->entries.size() == 1);
	CHECK(heard->entries[0].back);
	CHECK(heard->entries[0].marks == move.marks);
	move.marks = {};
	CHECK(!Protocol::DecodeLootBatch(Protocol::Encode(Protocol::LootBatch{ .entries = { move } })));
}

TEST("server loot: what was taken at a house before its owner said it is theirs stays out of their catch-up")
{
	WorldFixture f;
	Say(f, 1);
	Say(f, 3);
	REQUIRE(f.To(f.Hear(3, &World::onLoot, Take(8, HOUSE))) == (Peers{ 1, 3 }));
	Say(f, 2, { .houses = { HOUSE }, .rule = HouseRule::kOwner });
	const auto owners = f.Hear(2, &World::onAskLoot, Ask(1));
	REQUIRE(f.To(owners) == Peers{ 2 });
	CHECK(Protocol::PeekType(owners[0].packet) == MT::kLootCaughtUp);
	const auto others = f.Hear(1, &World::onAskLoot, Ask(1));
	REQUIRE(f.To(others) == (Peers{ 1, 1 }));
	CHECK(Protocol::PeekType(others[0].packet) == MT::kRemoteLoot);
}
