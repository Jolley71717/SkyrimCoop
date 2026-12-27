#include "Test.h"

#include "FormTranslate.h"
#include "GuardBook.h"
#include "Protocol.h"
#include "ServerFixture.h"
#include "game/GuardRules.h"

#include <algorithm>
#include <string>
#include <vector>

// Whom a script lets be hurt (docs/DESIGN.md): the server's book, the words on the wire and what each game makes of them. That a
// script's call is seen and the word made in the engine is a game's to show: tools/fastlane/safe.lane.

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

TEST("guards: a full book lets its oldest word go for a new one, and what is in it can still change")
{
	GuardBook::Book book;
	const auto      has = [&](std::uint32_t a_id) { return std::ranges::any_of(book.All(), [&](const NpcGuard& a_w) { return a_w.key.id == a_id; }); };
	for (std::uint32_t i = 0; i < GuardBook::MAX_WORDS; ++i) {
		CHECK(book.Say(ANN + i % 8, Word(false, Guard::kGhost, { 0x1000 + i, 0 }), false) == Took::kNews);
	}
	CHECK(book.Say(ANN, Word(true, Guard::kGhost, { 0x1000, 0 }), false) == Took::kNews);  // said anew: not the oldest any more
	CHECK(book.All().size() == GuardBook::MAX_WORDS);
	CHECK(book.Say(ANN, Word(false), false) == Took::kNews);
	CHECK(book.All().size() == GuardBook::MAX_WORDS);
	CHECK(has(ELF.id));
	CHECK(has(0x1000));
	CHECK(!has(0x1001));
}

TEST("guards: one player's words are so many and no more, and take the place of nobody else's")
{
	GuardBook::Book book;
	CHECK(book.Say(BOB, Word(false), true) == Took::kNews);
	for (std::uint32_t i = 0; i < 2 * GuardBook::MAX_WORDS; ++i) {
		CHECK(book.Say(ANN, Word(false, Guard::kGhost, { 0x1000 + i, 0 }), false) == Took::kNews);
	}
	const auto all = book.All();
	CHECK(all.size() == GuardBook::MAX_WORDS_EACH + 1);
	CHECK(std::ranges::find(all, Word(false)) != all.end());
	CHECK(std::ranges::any_of(all, [](const NpcGuard& a_w) { return a_w.key.id == 0x1000 + 2 * GuardBook::MAX_WORDS - 1; }));  // the last one said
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
	words.NewWorld(false);
	CHECK(words.Make(of, Here{ .shown = true, .ofQuest = true, .on = true }) == std::optional{ false });
	words.NewWorld(false);
	CHECK(!words.Make(of, Here{ .shown = true, .ofQuest = true }));  // the save has him so
	CHECK(words.Waiting().empty());
}

TEST("guards: the host's load of a save from before a script took it off makes no word of the world that is gone")
{
	using GuardRules::Here;
	GuardRules::Words    words;
	const GuardRules::Of heard{ ELF, Guard::kInvulnerable };
	const GuardRules::Of ours{ OTHER, Guard::kGhost };
	const Here           safe{ .shown = true, .ofQuest = true, .on = true };
	words.Heard(heard, false);
	CHECK(words.Make(heard, safe) == std::optional{ false });
	CHECK(words.Ours(ours, false));
	words.NewWorld(false);  // SKSE's word that a load begins, whoever's it is
	words.NewWorld(true);
	CHECK(words.Waiting().empty());
	CHECK(!words.Make(heard, safe));  // still safe there, and saved so
	CHECK(!words.Make(ours, safe));
	CHECK(words.Ours(heard, false));  // the script runs again in that world: news once more
}

TEST("guards: the host says how each it knew of stands in the world it loaded, and a friend's load says nothing")
{
	using GuardRules::Here;
	const GuardRules::Of safe{ ELF, Guard::kInvulnerable };
	const GuardRules::Of mortal{ ELF, Guard::kEssential };
	const GuardRules::Of body{ OTHER, Guard::kGhost };
	GuardRules::Words    words;
	words.Heard(safe, false);
	CHECK(words.Ours(mortal, false));
	words.Heard(body, false);
	words.NewWorld(false);
	CHECK(words.Owed().empty());  // a friend's: the session's words stand
	words.NewWorld(true);
	words.Reset();  // the reset is back
	CHECK(words.Owed().size() == 3);
	CHECK(words.Stands(safe, Here{ .on = true }) == std::optional{ true });  // wherever it is
	CHECK(!words.Stands(safe, Here{ .on = true }));                          // once
	CHECK(!words.Ours(safe, true));                                          // the session has that
	CHECK(words.Ours(safe, false));
	CHECK(!words.Stands(mortal, Here{ .shown = true }));  // no shared quest has it yet
	CHECK(words.Stands(mortal, Here{ .ofQuest = true }) == std::optional{ false });  // wherever it is
	CHECK(words.Ours(mortal, true));                                                 // its own script made it safe as it loaded: said after it
	CHECK(!words.Stands(body, Here{ .shown = true, .ofQuest = true, .dead = true, .on = true }));
	CHECK(words.Owed().empty());

	words.NewWorld(true);
	CHECK(words.Owed().size() == 2);
	words.Heard(safe, false);  // a friend's script in the new world: that is the word now
	CHECK(words.Ours(mortal, false));
	CHECK(words.Owed().empty());
}

TEST("guards: what a script took off stays off for a friend far away, though the host loads a save made after it and nothing runs again")
{
	using GuardRules::Here;
	const GuardRules::Of of{ ELF, Guard::kInvulnerable };
	GuardBook::Book      book;
	GuardRules::Words    host, friends;
	REQUIRE(host.Ours(of, false));
	REQUIRE(book.Say(ANN, Word(false), false) == Took::kNews);
	friends.Heard(of, false);
	CHECK(!friends.Make(of, Here{ .ofQuest = true, .on = true }));  // the friend is far from it: the word waits

	host.NewWorld(false);  // the host's game dies and is loaded: SKSE's word that it begins, then the reset it sends
	host.NewWorld(true);
	book.Clear();
	friends.Reset();
	CHECK(friends.Waiting().empty());

	// The autosave has it off, and the host's player is elsewhere.
	const auto on = host.Stands(of, Here{ .ofQuest = true });
	REQUIRE(on == std::optional{ false });
	CHECK(book.Say(ANN, Word(*on), true) == Took::kNews);
	friends.Heard(of, *on);
	CHECK(friends.Make(of, Here{ .shown = true, .ofQuest = true, .on = true }) == std::optional{ false });
}

TEST("guards: an NPC's next life has none of the last one's words, and a script that does it again is said")
{
	GuardRules::Words    words;
	const GuardRules::Of of{ ELF, Guard::kGhost };
	CHECK(words.Ours(of, false));
	words.Heard({ OTHER, Guard::kGhost }, false);
	words.Gone(ELF);
	CHECK(words.Size() == 1);
	CHECK(words.Ours(of, false));
	words.NewWorld(true);
	words.Gone(ELF);
	CHECK((words.Owed() == std::vector{ GuardRules::Of{ OTHER, Guard::kGhost } }));
}

TEST("guards server: how one stands in the host's world is the session's word, whoever runs it, unless a script did something since")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };  // whose first player is the host: nobody else says how the session's world stands
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	Join(f, 2);
	Join(f, 3);
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcClaims{ .claims = { { ELF, Protocol::ClaimWhy::kHave } } }));
	REQUIRE(f.fake->Settle());
	(void)Words(f, 2);
	auto stands = Word(true);
	stands.player = 3;
	f.fake->Deliver(3, Protocol::Encode(stands));  // not the host: a script's word, of an NPC it does not run
	REQUIRE(f.fake->Settle());
	CHECK(Words(f, 2).empty());
	stands.player = 1;
	f.fake->Deliver(1, Protocol::Encode(stands));
	REQUIRE(f.fake->Settle());
	CHECK((Words(f, 2) == std::vector{ stands }));
	CHECK(Words(f, 3).size() == 1);

	f.fake->Deliver(2, Protocol::Encode(Word(false)));
	REQUIRE(f.fake->Settle());
	(void)Words(f, 1);
	f.fake->Deliver(1, Protocol::Encode(stands));
	REQUIRE(f.fake->Settle());
	CHECK((Words(f, 1) == std::vector{ Word(false) }));  // taken off since: the host hears that
	CHECK(Words(f, 2).empty());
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

TEST("guards server: the host's new world forgets every word, and one said before its game heard of it is dropped")
{
	Server::Options options;
	options.hostIdentity = 0x4057;
	Fixture f{ options };  // whose first player is the host: only the host's reset counts
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("Host", 0x4057)));
	Join(f, 2);
	REQUIRE(f.fake->Settle());
	(void)Words(f, 1);
	f.fake->Deliver(2, Protocol::Encode(Word(false)));
	REQUIRE(f.fake->Settle());
	CHECK(Words(f, 1).size() == 1);

	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
	f.fake->Deliver(2, Protocol::Encode(Word(false, Guard::kGhost, OTHER)));  // on its way as the host loaded
	REQUIRE(f.fake->Settle());
	CHECK(Words(f, 1).empty());
	Join(f, 3);
	REQUIRE(f.fake->Settle());
	CHECK(Words(f, 3).empty());

	f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(2, Protocol::Encode(Word(false, Guard::kGhost, OTHER)));
	REQUIRE(f.fake->Settle());
	CHECK(Words(f, 1).size() == 1);
}
