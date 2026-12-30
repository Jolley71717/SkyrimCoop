// Duels, downs and the players' horses, handler by handler (common/server/Duels.cpp, Horses.cpp), without a server round it (WorldFixture.h).

#include "WorldFixture.h"

namespace
{
	using World = SessionServer::World;
	using Peers = std::vector<PeerId>;
	using MT = Protocol::MessageType;
	using Protocol::Downed;
	using Protocol::DuelNews;
	using Protocol::DuelSay;
	using Protocol::DuelWhat;
	using Protocol::DuelWord;
	using Protocol::HelpUp;
	using Protocol::HorseAnswer;
	using Protocol::HorseWord;

	constexpr std::uint32_t HORSE = 0x00014000;

	std::vector<std::uint8_t> Down(std::uint8_t a_state) { return Protocol::Encode(Downed{ .state = a_state, .secondsLeft = static_cast<std::uint16_t>(a_state == 1 ? 30 : 0) }); }
}

TEST("server duels: one who goes down is down for the others first, and then the duel is won for everybody")
{
	WorldFixture f;
	f.world.rules.duels = true;
	CHECK(f.Hear(2, &World::onDuel, Protocol::Encode(DuelSay{ DuelWord::kAsk, 3 })).size() == 2u);
	const auto began = f.Hear(3, &World::onDuel, Protocol::Encode(DuelSay{ DuelWord::kYes, 2 }));
	REQUIRE(f.To(began) == (Peers{ 1, 2, 3 }));
	CHECK((Protocol::DecodeDuelNews(began[0].packet) == DuelNews{ DuelWhat::kBegan, 2, 3 }));
	const auto over = f.Hear(3, &World::onDowned, Down(1));
	REQUIRE(f.To(over) == (Peers{ 1, 2, 1, 2, 3 }));
	const auto down = Protocol::DecodeDowned(over[0].packet);
	REQUIRE(down);
	CHECK(down->player == 3u);
	CHECK((Protocol::DecodeDuelNews(over[2].packet) == DuelNews{ DuelWhat::kWon, 2, 3 }));
}

TEST("server duels: help goes to one who waits for it alone, and to nobody who is getting up")
{
	WorldFixture f;
	const auto   help = Protocol::Encode(HelpUp{ 3 });
	CHECK(f.Hear(2, &World::onHelpUp, help).empty());
	f.Hear(3, &World::onDowned, Down(1));
	const auto helped = f.Hear(2, &World::onHelpUp, help);
	REQUIRE(f.To(helped) == Peers{ 3 });
	CHECK((Protocol::DecodeHelpUp(helped[0].packet) == HelpUp{ 2 }));
	CHECK(f.Hear(3, &World::onHelpUp, help).empty());
	f.Hear(3, &World::onDowned, Down(2));
	CHECK(f.Hear(2, &World::onHelpUp, help).empty());
}

TEST("server duels: who borrows a horse hears of the book before the answer, and that the loan is over when its owner has it no more")
{
	WorldFixture f;
	CHECK(f.To(f.Hear(2, &World::onHorses, Protocol::Encode(Protocol::Horses{ .ids = { HORSE } }))) == (Peers{ 1, 2, 3 }));
	const auto lent = f.Hear(3, &World::onHorseAsk, Protocol::Encode(Protocol::HorseAsk{ 2, HORSE }));
	REQUIRE(f.To(lent) == (Peers{ 1, 2, 3, 3 }));
	CHECK(Protocol::PeekType(lent[2].packet) == MT::kHorseOwners);
	CHECK((Protocol::DecodeHorseAnswer(lent[3].packet) == HorseAnswer{ 2, HORSE, HorseWord::kLent }));
	const auto gone = f.Hear(2, &World::onHorses, Protocol::Encode(Protocol::Horses{}));
	REQUIRE(f.To(gone) == (Peers{ 1, 2, 3, 3 }));
	CHECK((Protocol::DecodeHorseAnswer(gone[3].packet) == HorseAnswer{ 2, HORSE, HorseWord::kEnded }));
}
