#include "Test.h"

#include "FormTranslate.h"
#include "GuardBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/GuardRules.h"

#include <string>
#include <vector>

// Whom a script lets be hurt (docs/DESIGN.md): the server's book, the words on the wire and what each game makes of them. That a
// script's call is seen and the word made in the engine is a game's to show: tools/fastlane/oath.lane.

namespace
{
	using MT = Protocol::MessageType;
	using GuardBook::Took;
	using Protocol::Guard;
	using Protocol::NpcGuard;

	constexpr std::uint32_t    ANN = 1, BOB = 2, CID = 3;
	constexpr Protocol::NpcKey ELF{ 0x0001E7D7, 0 };
	constexpr Protocol::NpcKey OTHER{ 0x0001B07D, 0 };

	NpcGuard Word(bool a_on, Guard a_guard = Guard::kInvulnerable, Protocol::NpcKey a_key = ELF) { return { .key = a_key, .guard = a_guard, .on = a_on }; }

	std::vector<NpcGuard> Words(Fixture& a_f, PeerId a_peer)
	{
		std::vector<NpcGuard> out;
		for (auto& sent : a_f.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == MT::kNpcGuard) {
				const auto msg = Protocol::DecodeNpcGuard(sent.data);
				REQUIRE(msg);
				CHECK(sent.reliable);
				out.push_back(*msg);
			}
		}
		return out;
	}
	void Join(Fixture& a_f, PeerId a_peer) { REQUIRE(a_f.Join(a_peer, Fixture::MakeHello("Player " + std::to_string(a_peer)))); }
}

TEST("guards: taken off by a script in any game, it is off for the one who runs the NPC too")
{
	GuardBook::Book book;
	CHECK(book.Say(ANN, Word(false), false) == Took::kNews);  // Bob runs the elf; Ann's scene made him mortal
	CHECK(book.Say(BOB, Word(false), true) == Took::kSame);
	CHECK((book.All() == std::vector{ Word(false) }));
	CHECK(book.Say(BOB, Word(false, Guard::kGhost), true) == Took::kNews);  // each protection by itself
	CHECK(book.All().size() == 2);
}

TEST("guards: put on again only by the game that took it off; another's late script hears the session's word")
{
	GuardBook::Book book;
	CHECK(book.Say(ANN, Word(false), false) == Took::kNews);
	CHECK(book.Say(BOB, Word(true), true) == Took::kRefused);  // he runs the elf, and only now walks in
	CHECK(book.Say(CID, Word(true), false) == Took::kRefused);
	CHECK((book.All() == std::vector{ Word(false) }));
	CHECK(book.Say(ANN, Word(true), false) == Took::kNews);  // her staff was put away
	CHECK((book.All() == std::vector{ Word(true) }));
	CHECK(book.Say(CID, Word(false), false) == Took::kNews);
	CHECK(book.Say(ANN, Word(true), false) == Took::kRefused);  // Cid's to end now
}

TEST("guards: what one who left took off is the runner's to put on")
{
	GuardBook::Book book;
	CHECK(book.Say(ANN, Word(false), false) == Took::kNews);
	book.Left(BOB);
	CHECK(book.Say(BOB, Word(true), true) == Took::kRefused);
	book.Left(ANN);
	CHECK((book.All() == std::vector{ Word(false) }));
	CHECK(book.Say(CID, Word(true), false) == Took::kRefused);
	CHECK(book.Say(BOB, Word(true), true) == Took::kNews);
}

TEST("guards: one never taken off is the runner's to put on, and an NPC that is gone takes its words along")
{
	GuardBook::Book book;
	CHECK(book.Say(BOB, Word(true), false) == Took::kSame);  // each game's own quest does so as it begins
	CHECK(book.All().empty());
	CHECK(book.Say(ANN, Word(true), true) == Took::kNews);
	CHECK(book.Say(ANN, Word(false, Guard::kGhost, OTHER), true) == Took::kNews);
	book.Gone(ELF);
	CHECK((book.All() == std::vector{ Word(false, Guard::kGhost, OTHER) }));
}

TEST("guards: the book has an end, and what is in it can still change")
{
	GuardBook::Book book;
	for (std::uint32_t i = 0; i < GuardBook::MAX_WORDS; ++i) {
		CHECK(book.Say(ANN, Word(false, Guard::kGhost, { 0x1000 + i, 0 }), false) == Took::kNews);
	}
	CHECK(book.Say(ANN, Word(false), false) == Took::kSame);
	CHECK(book.All().size() == GuardBook::MAX_WORDS);
	CHECK(book.Say(ANN, Word(true, Guard::kGhost, { 0x1000, 0 }), false) == Took::kNews);
}

TEST("guards: a game makes a word once, when the NPC is there, alive and a shared quest's")
{
	using GuardRules::Here;
	GuardRules::Words    words;
	const GuardRules::Of of{ ELF, Guard::kInvulnerable };
	words.Heard(of, false);
	CHECK(words.Waiting().size() == 1);
	CHECK(!words.Make(of, Here{ .ofQuest = true, .on = true }));                              // not loaded yet
	CHECK(!words.Make(of, Here{ .shown = true, .on = true }));                                // no shared quest holds him: his own
	CHECK(!words.Make(of, Here{ .shown = true, .ofQuest = true, .dead = true, .on = true }));  // a body
	CHECK(words.Waiting().size() == 1);
	CHECK(words.Make(of, Here{ .shown = true, .ofQuest = true, .on = true }) == std::optional{ false });
	CHECK(words.Waiting().empty());
	CHECK(!words.Make(of, Here{ .shown = true, .ofQuest = true, .on = true }));  // once: a later script of ours is said, not fought
	words.NewWorld();
	CHECK(words.Make(of, Here{ .shown = true, .ofQuest = true, .on = true }) == std::optional{ false });
	words.NewWorld();
	CHECK(!words.Make(of, Here{ .shown = true, .ofQuest = true }));  // the save has him so
	CHECK(words.Waiting().empty());
}

TEST("guards: what a script did is told wherever the NPC is, as long as it lives and a shared quest holds it")
{
	using GuardRules::Here;
	CHECK(GuardRules::Tells(Here{ .shown = true, .ofQuest = true }));
	CHECK(GuardRules::Tells(Here{ .ofQuest = true }));  // as it loads, or far from our player: a friend's game may show it
	CHECK(!GuardRules::Tells(Here{ .shown = true }));
	CHECK(!GuardRules::Tells(Here{ .ofQuest = true, .dead = true }));
}

TEST("guards: a script of ours is said once, and what the session answered is made after it")
{
	using GuardRules::Here;
	GuardRules::Words    words;
	const GuardRules::Of of{ ELF, Guard::kGhost };
	words.Heard(of, false);
	CHECK(words.Make(of, Here{ .shown = true, .ofQuest = true, .on = true }) == std::optional{ false });
	CHECK(!words.Ours(of, false));  // known
	CHECK(words.Ours(of, true));    // our own OnLoad made him a ghost again
	CHECK(!words.Ours(of, true));
	words.Heard(of, false);  // refused
	CHECK(words.Make(of, Here{ .shown = true, .ofQuest = true, .on = true }) == std::optional{ false });
}

TEST("guards: the message, and another load order's NPC")
{
	static_assert(static_cast<std::uint8_t>(MT::kNpcGuard) == 227);
	for (std::uint8_t k = 0; k < Protocol::GUARDS; ++k) {
		const NpcGuard msg{ .player = 2, .key = ELF, .guard = static_cast<Guard>(k), .on = k == 1 };
		CHECK(Protocol::DecodeNpcGuard(Protocol::Encode(msg)) == msg);
	}
	CHECK(!Protocol::DecodeNpcGuard(Protocol::Encode(Word(true, Guard::kGhost, {}))));
	CHECK(!Protocol::DecodeNpcGuard(Protocol::Encode(Word(true, static_cast<Guard>(Protocol::GUARDS)))));
	auto bytes = Protocol::Encode(Word(true));
	bytes.back() = 2;
	CHECK(!Protocol::DecodeNpcGuard(bytes));

	using Kind = FormTranslate::Result::Kind;
	const FormIds::Mapper edge(Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp" }, {}), Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "B.esp" }, {}));
	const auto in = [&](std::uint32_t a_id) { return FormTranslate::Translate(edge, FormTranslate::Way::kToLocal, Protocol::Encode(Word(false, Guard::kGhost, { a_id, 0 }))); };
	const auto ofB = in(0x02000ABC);
	REQUIRE(ofB.kind == Kind::kChanged);
	CHECK(Protocol::DecodeNpcGuard(ofB.packet) == Word(false, Guard::kGhost, { 0x01000ABC, 0 }));
	CHECK(in(0x01000ABC).kind == Kind::kDrop);
}

TEST("guards server: the others hear it, the sayer named; a late script is answered; whoever joins hears it too")
{
	Fixture f;
	Join(f, 1);
	Join(f, 2);
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcClaims{ .claims = { { ELF, Protocol::ClaimWhy::kHave } } }));
	REQUIRE(f.fake->Settle());
	(void)Words(f, 1);
	(void)Words(f, 2);

	f.fake->Deliver(1, Protocol::Encode(Word(false)));
	REQUIRE(f.fake->Settle());
	auto heard = Word(false);
	heard.player = 1;
	CHECK((Words(f, 2) == std::vector{ heard }));
	CHECK(Words(f, 1).empty());

	f.fake->Deliver(2, Protocol::Encode(Word(true)));
	REQUIRE(f.fake->Settle());
	CHECK((Words(f, 2) == std::vector{ Word(false) }));  // its own game is told how it is
	CHECK(Words(f, 1).empty());

	Join(f, 3);
	REQUIRE(f.fake->Settle());
	CHECK((Words(f, 3) == std::vector{ Word(false) }));

	f.fake->Deliver(1, Protocol::Encode(Word(false, Guard::kGhost, { 0xFF000801, 1 })));  // one a game made: each its own
	REQUIRE(f.fake->Settle());
	CHECK(Words(f, 2).empty());
}
