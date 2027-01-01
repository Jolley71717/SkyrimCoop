// The items players drop, handler by handler (common/server/Drops.cpp), without a server round it (WorldFixture.h): who hears what, and
// what is told before it is written down.

#include "WorldFixture.h"

namespace
{
	using namespace std::chrono_literals;
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using MT = Protocol::MessageType;
	using Op = Protocol::DropClaim;
	using Protocol::DropGone;
	using Protocol::DropsSaved;

	constexpr std::uint32_t NONCE = 5;

	std::vector<std::uint8_t> Claim(std::uint32_t a_drop, Op a_op) { return Protocol::Encode(Protocol::ClaimDrop{ a_drop, a_op, a_op == Op::kTake ? NONCE : 0 }); }

	// Player 2 drops something: offered to them alone, and once it left their world it lies there for all. Its number.
	std::uint32_t Dropped(WorldFixture& a_f)
	{
		const auto offer = a_f.Hear(2, &World::onReportDrop, Protocol::Encode(ProtocolSamples::Drop(), MT::kReportDrop));
		REQUIRE(WorldFixture::To(offer) == Peers{ 2 });
		const auto drop = Protocol::DecodeDroppedItem(offer[0].packet);
		REQUIRE(drop && drop->dropId != 0);
		REQUIRE(WorldFixture::To(a_f.Hear(2, &World::onClaimDrop, Claim(drop->dropId, Op::kPlaced))) == (Peers{ 1, 2, 3 }));
		return drop->dropId;
	}
}

TEST("server drops: one player gets what lies there, everybody hears who, and who comes second hears it alone")
{
	WorldFixture f;
	const auto   id = Dropped(f);
	const auto   taken = f.Hear(3, &World::onClaimDrop, Claim(id, Op::kTake));
	REQUIRE(f.To(taken) == (Peers{ 1, 2, 3 }));
	CHECK((Protocol::DecodeDropGone(taken[0].packet) == DropGone{ id, 3, NONCE }));
	const auto second = f.Hear(1, &World::onClaimDrop, Claim(id, Op::kTake));
	REQUIRE(f.To(second) == Peers{ 1 });
	CHECK((Protocol::DecodeDropGone(second[0].packet) == DropGone{ id, 3, NONCE }));
	const auto back = f.Hear(3, &World::onClaimDrop, Claim(id, Op::kGiveBack));
	REQUIRE(f.To(back) == (Peers{ 1, 2, 3 }));
	CHECK(Protocol::PeekType(back[0].packet) == MT::kDropPlaced);
}

TEST("server drops: a gift keeps the name of a friend who is here, and no other")
{
	WorldFixture f;
	const auto   said = [&](std::uint32_t a_receiver) {
		auto drop = ProtocolSamples::Drop();
		drop.nonce += a_receiver + 100;
		drop.receiverId = a_receiver;
		const auto offer = f.Hear(2, &World::onReportDrop, Protocol::Encode(drop, MT::kReportDrop));
		REQUIRE(WorldFixture::To(offer) == Peers{ 2 });
		const auto kept = Protocol::DecodeDroppedItem(offer[0].packet);
		REQUIRE(kept && kept->dropId != 0);
		return kept->receiverId;
	};
	CHECK(said(3) == 3);
	CHECK(said(2) == 0);   // to oneself
	CHECK(said(77) == 0);  // nobody here: it lies there for anyone
	CHECK(said(0) == 0);
}

TEST("server drops: whose it was hears once that the taker's save has it, and again with the next save if they could not be told")
{
	WorldFixture f;
	const auto   id = Dropped(f);
	f.Hear(3, &World::onClaimDrop, Claim(id, Op::kTake));
	const auto save = Protocol::Encode(DropsSaved{ { id } });
	f.Cut(2);
	bool failed = false;
	try {
		f.Hear(3, &World::onDropsSaved, save);
	} catch (const std::runtime_error&) {
		failed = true;
	}
	CHECK(failed);
	f.Cut(0);
	const auto told = f.Hear(3, &World::onDropsSaved, save);
	REQUIRE(f.To(told) == Peers{ 2 });
	CHECK((Protocol::DecodeDropsSaved(told[0].packet) == DropsSaved{ { id } }));
	CHECK(f.Hear(3, &World::onDropsSaved, save).empty());
}

TEST("server drops: a save said while a record waits for its turn is taken after that record")
{
	WorldFixture f;
	f.world.dropBook = 9;
	const auto id = Dropped(f);
	f.Hear(3, &World::onClaimDrop, Claim(id, Op::kTake));
	const auto record = Protocol::Encode(Protocol::DropRecord{ .sessionId = 9, .taken = { id } });
	int        answered = 0;
	while (answered < 100 && !f.Hear(3, &World::onDropRecord, record).empty()) {
		++answered;
	}
	CHECK(answered > 0);
	REQUIRE(answered < 100);
	CHECK(f.Hear(3, &World::onDropsSaved, Protocol::Encode(DropsSaved{ { id } })).empty());
	CHECK(f.Tend(3, &World::owedDrops).empty());
	f.passed += 60s;
	const auto late = f.Tend(3, &World::owedDrops);
	REQUIRE(f.To(late) == (Peers{ 3, 3, 2 }));
	CHECK(Protocol::PeekType(late[0].packet) == MT::kDropList);
	CHECK(Protocol::PeekType(late[1].packet) == MT::kDropsLent);
	CHECK((Protocol::DecodeDropsSaved(late[2].packet) == DropsSaved{ { id } }));
	CHECK(f.Tend(3, &World::owedDrops).empty());
}
