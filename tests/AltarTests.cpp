#include "Test.h"

#include "game/AltarRules.h"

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

TEST("altar: in a friend's run at anything, no armor or weapon is taken from our player")
{
	CHECK(!MayTakeOurs(true, false));  // the crossbow trap: it asks who set it off, and takes from the player
	CHECK(MayTakeOurs(true, true));    // a gem, a key: lent for the use
	CHECK(MayTakeOurs(false, false));  // our own player's use takes what it always took
}

namespace
{
	using Things = Laid::Things;

	// The altar's own script, as a bust of Bromjunaar has it: with a mask on it, it gives it back; else it takes one, if told
	// of one.
	struct Bust
	{
		bool laid = false;

		void Run(Laid& a_book, const Things& a_held)
		{
			if (laid) {
				laid = false;
				a_book.Gave(ALTAR, MASK, 1);
			} else if (std::ranges::any_of(a_held, [](const Held& a_h) { return a_h.base == MASK; })) {
				laid = true;
				a_book.Took(ALTAR, MASK, 1);
			}
		}

		// ... run until it and the session agree, or it is given up.
		int Settle(Laid& a_book)
		{
			int runs = 0;
			while (const auto held = a_book.Owes(ALTAR)) {
				a_book.Tried(ALTAR);
				Run(a_book, *held);
				++runs;
			}
			return runs;
		}
	};
}

TEST("altar: a friend who joins after the mask was laid has it laid by their own altar's script, once")
{
	Laid book;
	Bust bust;
	CHECK(!book.Owes(ALTAR));
	book.Heard(ALTAR, { { MASK, 1 } });
	CHECK(bust.Settle(book) == 1);
	CHECK(bust.laid);
	CHECK((book.Here(ALTAR) == Things{ { MASK, 1 } }));
	book.Heard(ALTAR, { { MASK, 1 } });  // said again
	CHECK(bust.Settle(book) == 0);
}

TEST("altar: the stand-in's own run did it already: the word that follows changes nothing")
{
	Laid book;
	Bust bust;
	bust.Run(book, { { MASK, 1 } });
	book.Heard(ALTAR, { { MASK, 1 } });
	CHECK(bust.Settle(book) == 0);
	CHECK(bust.laid);
}

TEST("altar: a mask taken back in the session is taken off here, and nobody here gets it")
{
	Laid book;
	Bust bust;
	bust.Run(book, { { MASK, 1 } });
	book.Heard(ALTAR, {});
	CHECK((book.Owes(ALTAR) == Things{}));  // a run told of nothing
	CHECK(bust.Settle(book) == 1);
	CHECK(!bust.laid);
}

TEST("altar: a mask that lay there in this save before anybody looked ends as the session has it")
{
	Laid book;
	Bust bust{ .laid = true };
	book.Heard(ALTAR, { { MASK, 1 } });
	CHECK(bust.Settle(book) == 2);  // given back, then laid
	CHECK(bust.laid);
	CHECK(!book.Owes(ALTAR));
}

TEST("altar: a script that does nothing is not run for ever, and a new word tries again")
{
	Laid book;
	book.Heard(ALTAR, { { MASK, 1 } });
	int runs = 0;
	for (; book.Owes(ALTAR) && runs < 100; ++runs) {
		book.Tried(ALTAR);
	}
	CHECK(runs == Laid::MOST_TRIES);
	book.Heard(ALTAR, { { MASK, 1 } });
	CHECK(book.Owes(ALTAR).has_value());
}

TEST("altar: two things on one altar are laid one at a time or both, and only what is missing is told")
{
	Laid book;  // Volunruud's door: an axe and a sword
	book.Took(ALTAR, MASK, 1);
	book.Heard(ALTAR, { { OTHER_MASK, 1 }, { MASK, 1 }, { GEM, 0 } });
	CHECK((book.Owes(ALTAR) == Things{ { OTHER_MASK, 1 } }));
	book.Took(ALTAR, OTHER_MASK, 1);
	CHECK(!book.Owes(ALTAR));
}

TEST("altar: another thing lies there in the session: ours goes first, then theirs is laid")
{
	Laid book;
	book.Took(ALTAR, MASK, 1);
	book.Heard(ALTAR, { { OTHER_MASK, 1 } });
	CHECK((book.Owes(ALTAR) == Things{}));
	book.Gave(ALTAR, MASK, 1);
	CHECK((book.Owes(ALTAR) == Things{ { OTHER_MASK, 1 } }));
}

TEST("altar: out of the session its words are gone, and what lies here stays; the book is bounded")
{
	Laid book;
	book.Took(ALTAR, MASK, 1);
	book.Heard(ALTAR, {});
	book.Heard(OTHER_ALTAR, { { MASK, 1 } });
	book.LeaveSession();
	CHECK(!book.Owes(ALTAR));
	CHECK(!book.Owes(OTHER_ALTAR));
	CHECK((book.Here(ALTAR) == Things{ { MASK, 1 } }));
	CHECK(book.Size() == 1);
	for (std::uint32_t i = 0; i < MAX_ALTARS + 5; ++i) {
		book.Heard(0x1000 + i, { { MASK, 1 } });
	}
	CHECK(book.Size() == MAX_ALTARS);
	for (std::uint32_t i = 0; i < MAX_LAID + 5; ++i) {
		book.Took(ALTAR, 0x5000 + i, 1);
	}
	CHECK(book.Here(ALTAR).size() == MAX_LAID);
}
