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

namespace
{
	constexpr std::uint32_t BARREL = 0x0001A332;

	// A plain take, or put, of two at a container of the game's data that two games have alike.
	std::vector<std::uint8_t> AtBarrel(std::uint32_t a_tag, std::uint32_t a_house = 0, std::uint8_t a_kind = LootEntry::kTake)
	{
		return Protocol::Encode(Protocol::LootBatch{ .entries = { { .tag = a_tag, .holderId = BARREL, .itemId = 0xF, .count = 2, .house = a_house, .kind = a_kind } } });
	}
	HouseClaim Claim(HouseRule a_rule, bool a_fresh, std::vector<std::uint32_t> a_chosen = {})
	{
		return { .chosen = std::move(a_chosen), .claims = { { BARREL, 0, a_rule, a_fresh } } };
	}
	std::optional<Protocol::HouseRights> RightsOf(const std::vector<WorldFixture::Sent>& a_sent, PeerId a_player)
	{
		std::optional<Protocol::HouseRights> out;
		for (const auto& one : a_sent) {
			if (one.to == a_player && Protocol::PeekType(one.packet) == MT::kHouseRights) {
				out = Protocol::DecodeHouseRights(one.packet);
			}
		}
		return out;
	}
	bool Closed(const std::vector<WorldFixture::Sent>& a_sent)
	{
		const auto batch = a_sent.size() == 1 && Protocol::PeekType(a_sent[0].packet) == MT::kLootAnswer ? Protocol::DecodeLootBatch(a_sent[0].packet) : std::nullopt;
		return batch && batch->entries.size() == 1 && batch->entries[0].answer == LootEntry::kClosed;
	}
}

TEST("server loot: a container a player claims is closed to the others, whatever house a move names, and open to the friend chosen")
{
	WorldFixture f;
	f.Player(2).name = "Ada";
	Say(f, 1);
	Say(f, 3);
	const auto told = f.Hear(2, &World::onHouses, Protocol::Encode(Claim(HouseRule::kOwner, true)));
	const auto thirds = RightsOf(told, 3);
	REQUIRE(thirds);
	CHECK((thirds->claimed == std::vector<Protocol::HouseRights::Claimed>{ { BARREL, true, false, "Ada" } }));
	const auto owners = RightsOf(told, 2);
	REQUIRE(owners);
	CHECK((owners->claimed == std::vector<Protocol::HouseRights::Claimed>{ { BARREL, false, true, "" } }));
	f.passed += 1h;
	CHECK(Closed(f.Hear(3, &World::onLoot, AtBarrel(1))));
	CHECK(Closed(f.Hear(3, &World::onLoot, AtBarrel(2, HOUSE))));
	CHECK(f.world.loot.Size() == 0u);
	CHECK(f.To(f.Hear(2, &World::onLoot, AtBarrel(3))) == (Peers{ 1, 2, 3 }));

	Say(f, 2, Claim(HouseRule::kChosen, false, { 3 }));
	f.passed += 1h;
	CHECK(f.To(f.Hear(3, &World::onLoot, AtBarrel(4))) == (Peers{ 1, 2, 3 }));
	CHECK(Closed(f.Hear(1, &World::onLoot, AtBarrel(5))));
}

TEST("server loot: what a player put into a container before it was claimed goes out of every copy as a load undoes it, once, made by them or not")
{
	for (const bool made : { false, true }) {
		WorldFixture f;
		Say(f, 1);
		Say(f, 2);
		Say(f, 3);
		const auto say = [&](std::uint32_t a_tag, std::uint8_t a_kind, std::uint32_t a_count, bool a_undo) {
			LootEntry move{ .tag = a_tag, .holderId = BARREL, .itemId = 0xF, .count = a_count, .undo = a_undo, .kind = a_kind };
			if (made) {
				move.marks = { .health = 1.5f, .name = "Gift" };
			}
			return f.Hear(3, &World::onLoot, Protocol::Encode(Protocol::LootBatch{ .entries = { move } }));
		};
		REQUIRE(f.To(say(1, LootEntry::kPut, 2, false)) == (Peers{ 1, 2, 3 }));
		Say(f, 2, Claim(HouseRule::kOwner, true));
		f.passed += 1h;
		CHECK(Closed(say(2, LootEntry::kTake, 2, false)));  // a take like any other
		const auto told = say(3, LootEntry::kTake, 5, true);
		REQUIRE(f.To(told) == (Peers{ 1, 2, 3 }));  // the owner's copy too
		const auto heard = Protocol::DecodeLootBatch(told[0].packet);
		REQUIRE(heard && heard->entries.size() == 1);
		CHECK(heard->entries[0].count == 2u);  // no more than they had put there
		CHECK(Closed(say(4, LootEntry::kTake, 2, true)));
		// The later save again: what the older one took out goes back into every copy, once.
		const auto again = say(5, LootEntry::kPut, 5, true);
		REQUIRE(f.To(again) == (Peers{ 1, 2, 3 }));
		const auto putBack = Protocol::DecodeLootBatch(again[0].packet);
		REQUIRE(putBack && putBack->entries.size() == 1);
		CHECK(putBack->entries[0].kind == LootEntry::kPut);
		CHECK(putBack->entries[0].count == 2u);
		CHECK(Closed(say(6, LootEntry::kPut, 2, true)));
		REQUIRE(f.To(say(7, LootEntry::kTake, 2, true)) == (Peers{ 1, 2, 3 }));  // and the older one once more
	}
}

TEST("server loot: what a player took before a claim goes back as a load undoes it, and out again on the later save, once each")
{
	WorldFixture f;
	Say(f, 1);
	Say(f, 2);
	Say(f, 3);
	const auto say = [&](std::uint32_t a_tag, std::uint8_t a_kind, std::uint32_t a_count, bool a_undo) {
		const LootEntry move{ .tag = a_tag, .holderId = BARREL, .itemId = 0xF, .count = a_count, .undo = a_undo, .kind = a_kind };
		return f.Hear(3, &World::onLoot, Protocol::Encode(Protocol::LootBatch{ .entries = { move } }));
	};
	REQUIRE(f.To(say(1, LootEntry::kTake, 2, false)) == (Peers{ 1, 2, 3 }));
	Say(f, 2, Claim(HouseRule::kOwner, true));
	f.passed += 1h;
	REQUIRE(f.To(say(2, LootEntry::kPut, 2, true)) == (Peers{ 1, 2, 3 }));
	const auto later = say(3, LootEntry::kTake, 5, true);
	REQUIRE(f.To(later) == (Peers{ 1, 2, 3 }));
	const auto heard = Protocol::DecodeLootBatch(later[0].packet);
	REQUIRE(heard && heard->entries.size() == 1);
	CHECK(heard->entries[0].count == 2u);
	CHECK(Closed(say(4, LootEntry::kTake, 2, true)));
}

TEST("server loot: who heard only some of what a player put there is not told to take all of it out")
{
	WorldFixture f;
	Say(f, 1);
	Say(f, 2);
	Say(f, 3);
	const auto say = [&](std::uint32_t a_tag, std::uint8_t a_kind, std::uint32_t a_count, bool a_undo) {
		const LootEntry move{ .tag = a_tag, .holderId = BARREL, .itemId = 0xF, .count = a_count, .undo = a_undo, .kind = a_kind };
		return f.Hear(3, &World::onLoot, Protocol::Encode(Protocol::LootBatch{ .entries = { move } }));
	};
	REQUIRE(f.To(say(1, LootEntry::kPut, 2, false)) == (Peers{ 1, 2, 3 }));
	Say(f, 3, Claim(HouseRule::kOwner, true));
	Say(f, 2, Claim(HouseRule::kOwner, false));  // of their save: both own it now, each their own copy
	f.passed += 1h;
	REQUIRE(f.To(say(2, LootEntry::kPut, 5, false)) == (Peers{ 1, 3 }));
	Say(f, 3);  // the save of before both puts
	CHECK(f.To(say(3, LootEntry::kTake, 7, true)) == (Peers{ 1, 3 }));
	CHECK(f.To(say(4, LootEntry::kPut, 7, true)) == (Peers{ 1, 3 }));  // the later one: nothing of it was undone there
}

TEST("server loot: a claim that comes second is refused with the other's name, once, and taken when theirs is given up")
{
	WorldFixture f;
	f.Player(2).name = "Ada";
	Say(f, 1);
	Say(f, 2, Claim(HouseRule::kOwner, true));
	const auto told = f.Hear(3, &World::onHouses, Protocol::Encode(Claim(HouseRule::kOwner, true)));
	const auto rights = RightsOf(told, 3);
	REQUIRE(rights);
	CHECK((rights->refused == std::vector<Protocol::HouseRights::Refused>{ { BARREL, Protocol::HouseRights::Why::kTaken, "Ada" } }));
	CHECK(!RightsOf(told, 2));  // none of theirs changed
	const auto without = RightsOf(f.Hear(3, &World::onHouses, Protocol::Encode(HouseClaim{})), 3);
	REQUIRE(without);
	CHECK(without->refused.empty());
	Say(f, 2);
	const auto taken = RightsOf(f.Hear(3, &World::onHouses, Protocol::Encode(Claim(HouseRule::kOwner, true))), 3);
	REQUIRE(taken);
	CHECK(taken->refused.empty());
	CHECK((taken->claimed == std::vector<Protocol::HouseRights::Claimed>{ { BARREL, false, true, "" } }));
}

TEST("server loot: a claim of the save loaded keeps what others took there before out of its owner's catch-up, and one made just now does not")
{
	for (const bool fresh : { false, true }) {
		WorldFixture f;
		Say(f, 1);
		Say(f, 3);
		REQUIRE(f.To(f.Hear(3, &World::onLoot, AtBarrel(1))) == (Peers{ 1, 3 }));
		Say(f, 2, Claim(HouseRule::kOwner, fresh));
		const auto caughtUp = f.Hear(2, &World::onAskLoot, Ask(1));
		CHECK(f.To(caughtUp) == (fresh ? Peers{ 2, 2 } : Peers{ 2 }));
	}
}

TEST("server loot: on a save of before the claim the container is everybody's again, and back on the later one their copy has lost nothing")
{
	WorldFixture f;
	Say(f, 1);
	Say(f, 3);
	Say(f, 2, Claim(HouseRule::kOwner, true));
	Say(f, 2);  // the older save
	f.passed += 1h;
	REQUIRE(f.To(f.Hear(3, &World::onLoot, AtBarrel(1))) == (Peers{ 1, 2, 3 }));
	Say(f, 2, Claim(HouseRule::kOwner, false));
	const auto caughtUp = f.Hear(2, &World::onAskLoot, Ask(1));
	REQUIRE(f.To(caughtUp) == Peers{ 2 });
	CHECK(Protocol::PeekType(caughtUp[0].packet) == MT::kLootCaughtUp);
}

TEST("server loot: what one claims is theirs after they left, and everybody's once the host sent them away")
{
	WorldFixture f;
	Say(f, 1);
	Say(f, 3);
	Say(f, 2, Claim(HouseRule::kOwner, true));
	f.passed += 1h;
	f.Player(2).joined = false;
	CHECK(Closed(f.Hear(3, &World::onLoot, AtBarrel(1))));
	f.world.forgetHouses(2);
	f.passed += 1h;
	(void)f.Out();
	CHECK(f.To(f.Hear(3, &World::onLoot, AtBarrel(2))) == (Peers{ 1, 3 }));
}
