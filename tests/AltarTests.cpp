#include "Test.h"

#include "ServerFixture.h"

#include "AltarBook.h"
#include "FormTranslate.h"
#include "Protocol.h"
#include "game/AltarRules.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

using namespace AltarRules;

namespace
{
	constexpr std::uint32_t MASK = 0x100, OTHER_MASK = 0x101, GEM = 0x200;
	constexpr std::uint32_t ALTAR = 0xA1, OTHER_ALTAR = 0xA2;
	constexpr std::uint32_t US = 0x14, ANN = 0xFF000801, BEN = 0xFF000802;  // our player, two friends' stand-ins
	constexpr std::uint32_t RUN = 7;
	constexpr Count         GAMES{};  // the game's own call

	constexpr Count Says(std::uint32_t a_n) { return { Take::kAnswer, a_n }; }
}

TEST("altar: a friend's run finds the mask they held, takes it, and finds none after")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK, OTHER_MASK }, { { MASK, 1 }, { GEM, 3 } });
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	CHECK(uses.Asked(RUN, MASK) == Says(1));
	CHECK(uses.Taken(RUN, MASK, 1) == Says(1));
	CHECK(uses.Asked(RUN, MASK) == Says(0));
	CHECK(uses.Taken(RUN, MASK, 1) == Says(0));
}

TEST("altar: a friend without the mask is told of none, so ours is never taken for theirs")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK }, {});
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	CHECK(uses.Asked(RUN, MASK) == Says(0));
	CHECK(uses.Taken(RUN, MASK, 1) == Says(0));
}

TEST("altar: a mask the altar gives back is the friend's, and our player gets none")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK }, {});
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	CHECK(uses.Given(RUN, MASK, 1) == Says(1));
	CHECK(uses.Asked(RUN, MASK) == Says(1));  // as it reads in their game
}

TEST("altar: our own use of it, another altar's run, and what is lent the other way stay the game's")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK }, { { MASK, 1 }, { GEM, 3 } });
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	CHECK(!uses.Runs(RUN + 1, ALTAR, US));
	CHECK(!uses.Runs(RUN + 2, OTHER_ALTAR, ANN));
	for (const auto run : { RUN + 1, RUN + 2 }) {
		CHECK(uses.Asked(run, MASK) == GAMES);
		CHECK(uses.Taken(run, MASK, 1) == GAMES);
		CHECK(uses.Given(run, MASK, 1) == GAMES);
	}
	CHECK(uses.Asked(RUN, GEM) == GAMES);
	CHECK(uses.Taken(RUN, GEM, 1) == GAMES);
	CHECK(uses.Given(RUN, GEM, 1) == GAMES);
	uses.Clear();
	CHECK(uses.Asked(RUN, MASK) == GAMES);
}

TEST("altar: a run stays the friend's when its script writes over who used the altar")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK }, { { MASK, 1 } });
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	CHECK(uses.Runs(RUN, ALTAR, US));
	CHECK(uses.Asked(RUN, MASK) == Says(1));
}

TEST("altar: two scripts on one altar are one use, so its mask is taken once")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK }, { { MASK, 1 } });
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	REQUIRE(uses.Runs(RUN + 1, ALTAR, ANN));
	CHECK(uses.Taken(RUN, MASK, 1) == Says(1));
	CHECK(uses.Asked(RUN + 1, MASK) == Says(0));
}

TEST("altar: two friends at one altar keep apart, and a friend's next use has what they held then")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK }, { { MASK, 1 } });
	uses.Begin(ALTAR, BEN, { MASK }, { { MASK, 2 } });
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	REQUIRE(uses.Runs(RUN + 1, ALTAR, BEN));
	CHECK(uses.Taken(RUN, MASK, 1) == Says(1));
	CHECK(uses.Asked(RUN + 1, MASK) == Says(2));
	uses.Begin(ALTAR, ANN, { MASK }, { { MASK, 3 } });
	REQUIRE(uses.Runs(RUN + 2, ALTAR, ANN));
	CHECK(uses.Asked(RUN + 2, MASK) == Says(3));
	CHECK(uses.Asked(RUN, MASK) == Says(0));  // the older run is still its own use's
}

TEST("altar: more than there are, a form named twice, and none named")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK, MASK, 0 }, { { MASK, 2 } });
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	CHECK(uses.Taken(RUN, MASK, 5) == Says(2));
	CHECK(uses.Asked(RUN, MASK) == Says(0));
	CHECK(uses.Asked(RUN, 0) == GAMES);
	uses.Begin(OTHER_ALTAR, ANN, {}, { { GEM, 1 } });
	CHECK(uses.Size() == 1);
	CHECK(!uses.Runs(RUN + 1, OTHER_ALTAR, ANN));
}

TEST("altar: the uses and their runs are bounded")
{
	Uses uses;
	for (std::uint32_t i = 0; i <= MAX_USES; ++i) {
		uses.Begin(i + 1, ANN, { MASK }, { { MASK, 1 } });
	}
	CHECK(uses.Size() == MAX_USES);
	CHECK(!uses.Runs(RUN, 1, ANN));  // the oldest is forgotten
	for (std::uint32_t i = 0; i < MAX_STACKS; ++i) {
		CHECK(uses.Runs(100 + i, 2, ANN));
	}
	CHECK(!uses.Runs(100 + MAX_STACKS, 2, ANN));
}

TEST("altar: in nobody's run all is answered, named or not, and what it is not told of it finds none of")
{
	Uses uses;
	uses.Begin(ALTAR, ALTAR, {}, { { MASK, 1 } }, true);
	uses.Begin(ALTAR, ANN, { MASK }, {});
	REQUIRE(uses.Runs(RUN, ALTAR, ALTAR));
	REQUIRE(uses.Runs(RUN + 1, ALTAR, ANN));
	CHECK(uses.Nobody(RUN) == std::optional{ true });
	CHECK(uses.Nobody(RUN + 1) == std::optional{ false });
	CHECK(!uses.Nobody(RUN + 2));
	CHECK(uses.Asked(RUN, MASK) == Says(0));  // told of a thing the altar does not name: not held
	CHECK(uses.Asked(RUN, GEM) == Says(0));
	CHECK(uses.Taken(RUN, GEM, 2) == Says(0));
	CHECK(uses.Given(RUN, GEM, 1).take == Take::kAnswer);  // and our player gets nothing of it by the game's call
	CHECK(uses.Asked(RUN + 1, GEM) == GAMES);
}

TEST("altar: a pedestal's run is the friend's after their use of it, and ours after our own")
{
	using namespace std::chrono_literals;
	constexpr std::uint32_t PEDESTAL = 0xB1, SECOND = 0xB2;
	const Passed::Clock::time_point t{};
	Passed passed;
	CHECK(!passed.Friends(ALTAR, PEDESTAL));
	passed.Begin(ALTAR, PEDESTAL, t);
	CHECK(passed.Friends(ALTAR, PEDESTAL));
	CHECK(!passed.Friends(ALTAR, SECOND));
	CHECK(!passed.Friends(OTHER_ALTAR, PEDESTAL));
	passed.Ours(ALTAR, PEDESTAL, t + 1s);
	CHECK(passed.Friends(ALTAR, PEDESTAL));  // it may still be their run: nothing of ours is taken in it
	passed.Ours(ALTAR, PEDESTAL, t + 5s);
	CHECK(!passed.Friends(ALTAR, PEDESTAL));
	for (std::uint32_t i = 0; i <= Passed::MOST; ++i) {
		passed.Begin(0x1000 + i, PEDESTAL, t);
	}
	CHECK(!passed.Friends(0x1000, PEDESTAL));  // the oldest is forgotten
	CHECK(passed.Friends(0x1001, PEDESTAL));
	passed.Clear();
	CHECK(!passed.Friends(0x1001, PEDESTAL));
}

namespace
{
	using Things = Laid::Things;
	using Who = Laid::Who;
	using Goes = Laid::Goes;
	using Gives = Laid::Gives;

	// The altar's own script, as a bust of Bromjunaar has it: with a mask on it, it gives it back; else it takes one, if told
	// of one. `ours`: what our player was handed by it.
	struct Bust
	{
		bool laid = false;
		int  ours = 0;

		// Whether the session is to hear of it.
		bool Run(Laid& a_book, const Things& a_held, Who a_who)
		{
			if (laid) {
				laid = false;
				const auto gives = a_book.Gave(ALTAR, { MASK, 1 }, a_who);
				ours += gives.goes == Goes::kGame || gives.goes == Goes::kOurs ? 1 : 0;
				return gives.say;
			}
			if (std::ranges::any_of(a_held, [](const Held& a_h) { return a_h.base == MASK; })) {
				laid = true;
				ours -= a_who == Who::kOurs ? 1 : 0;
				return a_book.Took(ALTAR, { MASK, 1 }, a_who);
			}
			return false;
		}

		// ... run by nobody until it and the session agree, or it is given up.
		int Settle(Laid& a_book)
		{
			int runs = 0;
			while (const auto run = a_book.Owes(ALTAR)) {
				a_book.Tried(ALTAR);
				Run(a_book, run->held, Who::kNobody);
				++runs;
			}
			return runs;
		}
	};
	const Things ONE{ { MASK, 1 } };
}

TEST("altar: a friend who joins after the mask was laid has it laid by their own altar's script, once")
{
	Laid book;
	Bust bust;
	CHECK(!book.Owes(ALTAR));
	CHECK(!book.Heard(ALTAR, 0, ONE, false));
	CHECK(bust.Settle(book) == 1);
	CHECK(bust.laid);
	CHECK(book.Here(ALTAR) == ONE);
	book.Heard(ALTAR, 0, ONE, false);  // said again
	CHECK(bust.Settle(book) == 0);
	CHECK(bust.ours == 0);
}

TEST("altar: the stand-in's own run did it already: the word that follows changes nothing")
{
	Laid book;
	Bust bust;
	CHECK(!bust.Run(book, ONE, Who::kFriend));  // their game says it, not ours
	book.Heard(ALTAR, 0, ONE, false);
	CHECK(bust.Settle(book) == 0);
	CHECK(bust.laid);
}

TEST("altar: a mask a friend laid is taken off here once they took it back, and nobody here gets it")
{
	Laid book;
	Bust bust;
	bust.Run(book, ONE, Who::kFriend);
	book.Heard(ALTAR, 0, {}, false);
	CHECK((book.Owes(ALTAR) == Laid::Run{}));  // a run told of nothing
	CHECK(bust.Settle(book) == 1);
	CHECK(!bust.laid);
	CHECK(bust.ours == 0);
}

TEST("altar: our player's use is said, and so is their taking it back; a friend takes it once the session has it")
{
	Laid book;
	Bust bust;
	CHECK(bust.Run(book, ONE, Who::kOurs));
	CHECK(book.Here(ALTAR) == ONE);
	book.Said(ALTAR);
	CHECK(!book.Owes(ALTAR));
	CHECK(bust.Run(book, {}, Who::kOurs));
	CHECK(book.Here(ALTAR).empty());
	book.Said(ALTAR);
	CHECK(bust.ours == 0);  // laid one, got one

	bust.Run(book, ONE, Who::kOurs);
	book.Said(ALTAR);
	bust.Run(book, {}, Who::kFriend);  // given to the group, and taken by a friend, whose game has it
	CHECK(bust.ours == -1);
	book.Heard(ALTAR, 0, {}, false);  // which says so
	CHECK(!book.Owes(ALTAR));
}

TEST("altar: what our player laid and nobody was told of is not a friend's to take: it is laid back")
{
	Laid book;
	Bust bust;
	bust.Run(book, ONE, Who::kOurs);
	bust.Run(book, {}, Who::kFriend);
	CHECK(!bust.laid);
	CHECK((book.Owes(ALTAR) == Laid::Run{ 0, ONE }));
	CHECK(bust.Settle(book) == 1);
	CHECK(bust.laid);
	CHECK(book.Here(ALTAR) == ONE);
	CHECK(bust.Run(book, {}, Who::kOurs));  // and is our player's to take, as ever
	CHECK(bust.ours == 0);
}

TEST("altar: what an altar hands out of its own is each player's own: a friend's use leaves ours to our player")
{
	Laid book;  // Konahrik: the ultra bust has it from the start
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kFriend) == Gives{ Goes::kNobody, false, true }));
	CHECK((book.Owes(ALTAR) == Laid::Run{ 0, ONE }));  // told of it, so that it lies there again
	CHECK(!book.Took(ALTAR, { MASK, 1 }, Who::kNobody));
	CHECK(!book.Owes(ALTAR));
	CHECK(book.Here(ALTAR).empty());  // as at the start: nothing laid
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kOurs) == Gives{ Goes::kGame }));  // ours, and nothing to say
	CHECK(book.Took(ALTAR, { MASK, 1 }, Who::kOurs));  // laid back, it is a mask like any other
}

TEST("altar: what it does not take back after all its runs is handed to our player, never lost")
{
	Laid book;
	book.Gave(ALTAR, { MASK, 1 }, Who::kFriend);
	CHECK(book.GivenUp(ALTAR).empty());
	int runs = 0;
	for (; book.Owes(ALTAR) && runs < 100; ++runs) {
		book.Tried(ALTAR);
	}
	CHECK(runs == Laid::MOST_TRIES);
	CHECK((book.Open() == std::vector<std::uint32_t>{ ALTAR }));
	CHECK(book.GivenUp(ALTAR) == ONE);
	CHECK(book.GivenUp(ALTAR).empty());
	CHECK(book.Open().empty());
}

TEST("altar: a mask that lay there in this save before anybody looked is our player's, and the session's lies there after")
{
	Laid book;
	Bust bust{ .laid = true };
	book.Heard(ALTAR, 0, ONE, false);
	CHECK(bust.Settle(book) == 2);  // given back, then laid
	CHECK(bust.laid);
	CHECK(!book.Owes(ALTAR));
	CHECK(bust.ours == 1);
}

TEST("altar: of two on it, one the session never heard of comes back to our player")
{
	Laid book;
	book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	book.Heard(ALTAR, 0, {}, false);
	CHECK((book.Owes(ALTAR) == Laid::Run{}));
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kOurs }));
	book.Took(ALTAR, { MASK, 1 }, Who::kFriend);
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kNobody }));
}

TEST("altar: our own word, come back after a load that undid the use, is answered with what lies here now")
{
	Laid book;
	CHECK(book.Heard(ALTAR, 0, ONE, true));
	CHECK(!book.Owes(ALTAR));  // the mask is in our player's bag again: not laid a second time
	book.Said(ALTAR);
	CHECK(!book.Owes(ALTAR));
	book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	CHECK(!book.Heard(ALTAR, 0, ONE, true));  // the save has it: the group's again
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kFriend) == Gives{ Goes::kNobody }));
}

TEST("altar: a script that does nothing is not run for ever, and a new word tries again")
{
	Laid book;
	book.Heard(ALTAR, 0, ONE, false);
	int runs = 0;
	for (; book.Owes(ALTAR) && runs < 100; ++runs) {
		book.Tried(ALTAR);
	}
	CHECK(runs == Laid::MOST_TRIES);
	CHECK(book.Open().empty());
	book.Heard(ALTAR, 0, ONE, false);
	CHECK(book.Owes(ALTAR).has_value());
}

TEST("altar: two things on one altar are laid one at a time or both, and only what is missing is told")
{
	Laid book;  // Volunruud's door: an axe and a sword
	book.Took(ALTAR, { MASK, 1 }, Who::kFriend);
	book.Heard(ALTAR, 0, { { OTHER_MASK, 1 }, { MASK, 1 }, { GEM, 0 } }, false);
	CHECK((book.Owes(ALTAR) == Laid::Run{ 0, { { OTHER_MASK, 1 } } }));
	book.Took(ALTAR, { OTHER_MASK, 1 }, Who::kNobody);
	CHECK(!book.Owes(ALTAR));
}

TEST("altar: another thing lies there in the session: ours goes first, then theirs is laid")
{
	Laid book;
	book.Took(ALTAR, { MASK, 1 }, Who::kFriend);
	book.Heard(ALTAR, 0, { { OTHER_MASK, 1 } }, false);
	CHECK((book.Owes(ALTAR) == Laid::Run{}));
	book.Gave(ALTAR, { MASK, 1 }, Who::kNobody);
	CHECK((book.Owes(ALTAR) == Laid::Run{ 0, { { OTHER_MASK, 1 } } }));
}

TEST("altar: pedestals: each thing is laid by the one it was laid at, and taken by the one it was taken at")
{
	constexpr std::uint32_t LAYS = 0xB1, SECOND = 0xB2, TAKES = 0xB3;
	Laid book;
	book.Heard(ALTAR, SECOND, { { MASK, 1, LAYS }, { OTHER_MASK, 1, SECOND } }, false);
	CHECK((book.Owes(ALTAR) == Laid::Run{ LAYS, { { MASK, 1, LAYS } } }));
	for (int i = 0; i < Laid::MOST_TRIES; ++i) {
		book.Tried(ALTAR);
	}
	CHECK((book.Owes(ALTAR) == Laid::Run{ SECOND, { { OTHER_MASK, 1, SECOND } } }));  // one that fails keeps no other back
	book.Took(ALTAR, { MASK, 1, LAYS }, Who::kNobody);
	book.Took(ALTAR, { OTHER_MASK, 1, SECOND }, Who::kNobody);
	CHECK(!book.Owes(ALTAR));
	CHECK(book.Via(ALTAR) == SECOND);
	book.Heard(ALTAR, TAKES, { { OTHER_MASK, 1, SECOND } }, false);
	CHECK((book.Owes(ALTAR) == Laid::Run{ TAKES, {} }));
}

TEST("altar: out of the session its words are gone, and what lies here stays and is our player's own again; the book is bounded")
{
	Laid book;
	book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	book.Said(ALTAR);
	CHECK(book.Unsaid().empty());
	book.Heard(ALTAR, 0, {}, false);
	book.Heard(OTHER_ALTAR, 0, ONE, false);
	book.LeaveSession();
	CHECK(!book.Owes(ALTAR));
	CHECK(!book.Owes(OTHER_ALTAR));
	CHECK(book.Here(ALTAR) == ONE);
	CHECK((book.Unsaid() == std::vector<std::uint32_t>{ ALTAR }));  // for the next session's record
	CHECK(book.Size() == 1);
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kOurs }));
	for (std::uint32_t i = 0; i < MAX_ALTARS + 5; ++i) {
		book.Heard(0x1000 + i, 0, ONE, false);
	}
	CHECK(book.Size() == MAX_ALTARS);
	CHECK(book.Gave(0xFFFF, { MASK, 1 }, Who::kFriend).goes == Goes::kOurs);  // no room to owe it: our player's
	CHECK(book.Gave(0xFFFF, { MASK, 1 }, Who::kOurs).goes == Goes::kGame);
	for (std::uint32_t i = 0; i < MAX_LAID + 5; ++i) {
		book.Took(ALTAR, { 0x5000 + i, 1 }, Who::kFriend);
	}
	CHECK(book.Here(ALTAR).size() == MAX_LAID);
}

TEST("altar: a save keeps what lies there, whose it is and what is owed; a form this load order lacks is let go of")
{
	const auto same = [](std::uint32_t a_id) { return a_id; };
	Laid book;
	book.Took(ALTAR, { MASK, 2, 0xB1 }, Who::kOurs);
	book.Took(ALTAR, { GEM, 1 }, Who::kFriend);
	book.Gave(OTHER_ALTAR, { OTHER_MASK, 1, 0xB2 }, Who::kFriend);
	book.Heard(0xA3, 0, ONE, false);  // a word alone is the session's, and in no save
	const auto bytes = book.Save();
	Laid read;
	REQUIRE(read.Load(bytes, same));
	CHECK(read.Size() == 2);
	CHECK((read.Here(ALTAR) == Things{ { MASK, 2, 0xB1 }, { GEM, 1 } }));
	CHECK((read.Owes(OTHER_ALTAR) == Laid::Run{ 0xB2, { { OTHER_MASK, 1, 0xB2 } } }));
	CHECK((read.Gave(ALTAR, { MASK, 2 }, Who::kNobody) == Gives{ Goes::kOurs }));
	CHECK((read.Gave(ALTAR, { GEM, 1 }, Who::kNobody) == Gives{ Goes::kNobody }));

	Laid less;
	REQUIRE(less.Load(bytes, [](std::uint32_t a_id) { return a_id == GEM || a_id == OTHER_ALTAR ? 0u : a_id; }));
	CHECK(less.Size() == 1);
	CHECK((less.Here(ALTAR) == Things{ { MASK, 2, 0xB1 } }));
	for (std::size_t n = 0; n < bytes.size(); ++n) {
		CHECK(!less.Load({ bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n) }, same));  // cut short: no record
	}
	CHECK(!less.Load(std::vector<std::uint8_t>(Laid::MAX_BYTES + 4), same));
	auto longer = bytes;
	longer.resize(bytes.size() + 4);
	CHECK(!less.Load(longer, same));
	CHECK((less.Here(ALTAR) == Things{ { MASK, 2, 0xB1 } }));  // and nothing changed
}

TEST("altar book: the last word on each altar is kept, nothing left included, and who said it last has it")
{
	const auto word = [](std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things) { return Protocol::Altar{ .ref = a_ref, .things = std::move(a_things) }; };
	AltarBook  book{ 2 };
	CHECK(book.Report(word(ALTAR, { { MASK, 1 } }), 1) == AltarBook::Take::kNews);
	CHECK(book.Report(word(ALTAR, { { MASK, 1 } }), 2) == AltarBook::Take::kSame);
	REQUIRE(book.Find(ALTAR));
	CHECK(book.Find(ALTAR)->playerId == 2);
	CHECK(book.Fill(word(ALTAR, {}), 1) == AltarBook::Take::kSame);  // a record says nothing against a word
	CHECK(book.Find(ALTAR)->things.size() == 1);
	CHECK(book.Report(word(ALTAR, { { MASK, 1 }, { GEM, 1 } }), 1) == AltarBook::Take::kNews);
	CHECK(book.Report(word(ALTAR, { { GEM, 1 }, { MASK, 1 } }), 1) == AltarBook::Take::kSame);  // in another order
	CHECK(book.Report(word(ALTAR, {}), 1) == AltarBook::Take::kNews);
	REQUIRE(book.Find(ALTAR));  // emptied is not never used
	CHECK(book.Find(ALTAR)->things.empty());
	CHECK(book.Fill(word(OTHER_ALTAR, { { MASK, 1 } }), 1) == AltarBook::Take::kNews);
	CHECK(book.Report(word(0xA3, {}), 1) == AltarBook::Take::kFull);
	CHECK(book.Report(word(ALTAR, { { MASK, 1 } }), 1) == AltarBook::Take::kNews);  // a full book still hears of its own
	CHECK(book.Report(word(0, {}), 1) == AltarBook::Take::kRefused);
	CHECK(book.Report(word(0xFF000801, {}), 1) == AltarBook::Take::kRefused);
	CHECK(book.Report(word(ALTAR, { { 0xFF000801, 1 } }), 1) == AltarBook::Take::kRefused);
	CHECK(book.All().size() == 2);
	book.Clear();
	CHECK(book.Size() == 0);
}

TEST("altar words: batches hold every altar, the last says so, and none at all is still an answer")
{
	std::vector<Protocol::Altar> altars;
	for (std::uint32_t i = 0; i < Protocol::MAX_ALTAR_BATCH + 1; ++i) {
		altars.push_back({ .ref = 0x100 + i, .via = i, .playerId = 3, .things = { { MASK, 2, 7 } } });
	}
	const auto packets = Protocol::AltarBatches(altars, Protocol::MessageType::kRemoteAltars, true);
	REQUIRE(packets.size() == 2);
	const auto first = Protocol::DecodeAltarBatch(packets[0]);
	const auto second = Protocol::DecodeAltarBatch(packets[1]);
	REQUIRE(first && second);
	CHECK(!first->last);
	CHECK(second->last);
	CHECK(first->altars.size() + second->altars.size() == altars.size());
	CHECK(second->altars.back() == altars.back());
	const auto none = Protocol::AltarBatches({}, Protocol::MessageType::kRemoteAltars, true);
	REQUIRE(none.size() == 1);
	CHECK(MUST(Protocol::DecodeAltarBatch(none[0])).last);
	CHECK(Protocol::AltarBatches({}, Protocol::MessageType::kAltars).empty());
	auto cut = packets[1];
	cut.pop_back();
	CHECK(!Protocol::DecodeAltarBatch(cut));
}

namespace
{
	using MT = Protocol::MessageType;

	std::vector<std::uint8_t> Say(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things, bool a_record = false)
	{
		return Protocol::AltarBatches({ { .ref = a_ref, .things = std::move(a_things) } }, MT::kAltars, a_record).front();
	}
	std::vector<Protocol::AltarBatch> Heard(const std::vector<std::vector<std::uint8_t>>& a_packets)
	{
		std::vector<Protocol::AltarBatch> out;
		for (const auto& packet : a_packets) {
			if (Protocol::PeekType(packet) == MT::kRemoteAltars) {
				out.push_back(MUST(Protocol::DecodeAltarBatch(packet)));
			}
		}
		return out;
	}
}

TEST("altar words: named by plugin on the wire; an altar with a thing a game lacks is left out whole, and the last batch goes though empty")
{
	using FormTranslate::Way;
	using Kind = FormTranslate::Result::Kind;
	using Names = std::vector<std::string>;
	const Names host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp" }, {});
	const Names guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp", "Update.esm", "Extra.esp" }, {});
	Names       session;
	FormIds::Extend(session, host);
	FormIds::Extend(session, guest);
	const FormIds::Mapper hostEdge(host, session);
	const FormIds::Mapper guestEdge(guest, session);
	CHECK(FormTranslate::CarriesForms(MT::kAltars));
	CHECK(FormTranslate::CarriesForms(MT::kRemoteAltars));
	CHECK(!FormTranslate::CarriesForms(MT::kAskAltars));

	const std::vector<Protocol::Altar> said{ { .ref = 0x01000800, .via = 0x01000801, .things = { { 0x01000802, 1, 0x01000803 } } }, { .ref = 0x123, .things = { { 0x456, 1 }, { 0x03000D11, 1 } } } };
	const auto out = FormTranslate::Translate(guestEdge, Way::kToSession, Protocol::AltarBatches(said, MT::kAltars).front());
	REQUIRE(out.kind == Kind::kChanged);
	const auto told = MUST(Protocol::DecodeAltarBatch(out.packet));
	REQUIRE(told.altars.size() == 2);
	CHECK(told.altars[0].ref == 0x02000800);
	CHECK(told.altars[0].via == 0x02000801);
	CHECK((told.altars[0].things == std::vector<Protocol::AltarThing>{ { 0x02000802, 1, 0x02000803 } }));

	const auto at = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches(told.altars, MT::kRemoteAltars, true).front());
	REQUIRE(at.kind == Kind::kChanged);
	CHECK(MUST(Protocol::DecodeAltarBatch(at.packet)).altars.size() == 1);
	const auto extra = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches({ told.altars[1] }, MT::kRemoteAltars, true).front());
	REQUIRE(extra.kind == Kind::kChanged);
	CHECK(MUST(Protocol::DecodeAltarBatch(extra.packet)).last);
	CHECK(FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches({ told.altars[1] }, MT::kRemoteAltars).front()).kind == Kind::kDrop);
}

TEST("server: what lies on an altar goes to the others, and a joiner and one that asks hear all of it, their own too")
{
	Fixture    f;
	const auto ada = f.Join(1, Fixture::MakeHello("Ada"));
	const auto bo = f.Join(2, Fixture::MakeHello("Bo"));
	REQUIRE(ada);
	REQUIRE(bo);
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	f.fake->Deliver(1, Say(ALTAR, { { MASK, 1 } }));
	const auto news = Heard(f.fake->TakeThrough(2, Fixture::Type(MT::kRemoteAltars)));
	REQUIRE(news.size() == 1);
	CHECK(!news[0].last);
	REQUIRE(news[0].altars.size() == 1);
	CHECK(news[0].altars[0].playerId == ada->playerId);
	CHECK((news[0].altars[0].things == std::vector<Protocol::AltarThing>{ { MASK, 1 } }));
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(1)).empty());

	f.fake->Deliver(1, Say(ALTAR, { { MASK, 1 } }));  // the same again: no news
	f.fake->Deliver(2, Say(OTHER_ALTAR, { { MASK, 1 } }, true));  // a record of one who does not host
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(1)).empty());
	CHECK(Heard(f.fake->Take(2)).empty());

	const auto cy = f.Join(3, Fixture::MakeHello("Cy"));
	REQUIRE(cy);
	REQUIRE(f.fake->Settle());
	const auto caught = Heard(f.fake->Take(3));
	REQUIRE(caught.size() == 1);
	CHECK(caught[0].last);
	REQUIRE(caught[0].altars.size() == 1);

	f.fake->Deliver(1, { Fixture::Type(MT::kAskAltars) });
	REQUIRE(f.fake->Settle());
	const auto again = Heard(f.fake->Take(1));
	REQUIRE(again.size() == 1);
	CHECK(again[0].last);
	REQUIRE(again[0].altars.size() == 1);
	CHECK(again[0].altars[0].playerId == ada->playerId);
}

TEST("server: past its budget a player's words on altars are dropped, said in the log once")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(2);
	for (std::uint32_t i = 0; i < 200; ++i) {
		f.fake->Deliver(1, Say(ALTAR + i, { { MASK, 1 } }));
	}
	REQUIRE(f.fake->Settle());
	const auto heard = Heard(f.fake->Take(2)).size();
	CHECK(heard >= 40);
	CHECK(heard < 200);
}
