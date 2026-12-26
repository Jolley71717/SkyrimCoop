#include "Test.h"

#include "ServerFixture.h"

#include "AltarBook.h"
#include "FormTranslate.h"
#include "Protocol.h"
#include "game/AltarRules.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <iostream>
#include <optional>
#include <variant>
#include <vector>

using namespace AltarRules;

namespace
{
	constexpr std::uint32_t MASK = 0x100, OTHER_MASK = 0x101, GEM = 0x200;
	constexpr std::uint32_t ALTAR = 0xA1, OTHER_ALTAR = 0xA2;
	constexpr std::uint32_t US = 0x14, ANN = 0xFF000801, BEN = 0xFF000802;  // our player, two friends' stand-ins
	constexpr std::uint32_t RUN = 7, CELL = 0xCE;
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

TEST("altar: the uses under way are kept for a save: the newest of each altar by each user, with what it is told of")
{
	Uses uses;
	uses.Begin(ALTAR, ANN, { MASK }, { { MASK, 1 } });
	uses.Begin(ALTAR, ANN, { MASK }, { { MASK, 2 } });
	uses.Begin(OTHER_ALTAR, OTHER_ALTAR, {}, {}, true);
	REQUIRE(uses.Runs(RUN, ALTAR, ANN));
	(void)uses.Taken(RUN, MASK, 1);
	const auto way = uses.UnderWay();
	REQUIRE(way.size() == 2);
	CHECK((way[0].altar == OTHER_ALTAR && way[0].user == OTHER_ALTAR && way[0].held.empty()));
	CHECK((way[1].altar == ALTAR && way[1].user == ANN));
	REQUIRE(way[1].held.size() == 1);
	CHECK(way[1].held[0].count == 1);
}

TEST("altar: a pedestal's run is the friend's after their use of it, and ours after our own")
{
	using namespace std::chrono_literals;
	constexpr std::uint32_t PEDESTAL = 0xB1, SECOND = 0xB2;
	const Passed::Clock::time_point t{};
	Passed passed;
	CHECK(!passed.Friends(ALTAR, PEDESTAL, t));
	passed.Begin(ALTAR, PEDESTAL, t);
	CHECK(passed.Friends(ALTAR, PEDESTAL, t));
	CHECK(!passed.Friends(ALTAR, SECOND, t));
	CHECK(!passed.Friends(OTHER_ALTAR, PEDESTAL, t));
	passed.Ours(ALTAR, PEDESTAL, t + 1s);
	CHECK(passed.Friends(ALTAR, PEDESTAL, t));  // it may still be their run: nothing of ours is taken in it
	passed.Ours(ALTAR, PEDESTAL, t + 5s);
	CHECK(!passed.Friends(ALTAR, PEDESTAL, t));
	for (std::uint32_t i = 0; i <= Passed::MOST; ++i) {
		passed.Begin(0x1000 + i, PEDESTAL, t);
	}
	CHECK(!passed.Friends(0x1000, PEDESTAL, t));  // the oldest is forgotten
	CHECK(passed.Friends(0x1001, PEDESTAL, t));
	passed.Begin(ALTAR, ALTAR, t);  // a run by nobody of its own script
	CHECK(passed.Friends(ALTAR, ALTAR, t + 30s));
	CHECK(!passed.Friends(ALTAR, ALTAR, t + 61s));  // an altar's script may use the altar itself, for our player
	CHECK(!passed.Friends(ALTAR, 0, t));  // a use by none is not taken for one, unless a save caught it so
	passed.Begin(ALTAR, 0, t);
	CHECK(passed.Friends(ALTAR, 0, t));
	CHECK(!passed.Friends(ALTAR, 0, t + 61s));
	passed.Clear();
	CHECK(!passed.Friends(0x1001, PEDESTAL, t));
}

namespace
{
	using Things = Laid::Things;
	using Who = Laid::Who;
	using Goes = Laid::Goes;
	using Gives = Laid::Gives;
	using Change = Laid::Change;

	std::vector<Laid::Told> Word(const Things& a_things, bool a_ours)
	{
		std::vector<Laid::Told> out;
		for (const auto& one : a_things) {
			out.push_back({ one, a_ours ? 0u : 9u });
		}
		return out;
	}
	std::vector<Laid::Told> Theirs(const Things& a_things) { return Word(a_things, false); }
	std::vector<Laid::Told> Mine(const Things& a_things) { return Word(a_things, true); }

	// The altar's own script, as a bust of Bromjunaar has it: with a mask on it, it gives it back; else it takes one, if told
	// of one. `ours`: what our player was handed by it.
	struct Bust
	{
		bool laid = false;
		int  ours = 0;

		void Run(Laid& a_book, const Things& a_held, Who a_who)
		{
			a_book.Placed(ALTAR, CELL);
			if (laid) {
				laid = false;
				const auto gives = a_book.Gave(ALTAR, { MASK, 1 }, a_who);
				ours += gives.goes == Goes::kGame || gives.goes == Goes::kOurs ? 1 : 0;
			} else if (std::ranges::any_of(a_held, [](const Held& a_h) { return a_h.base == MASK && a_h.count != 0; })) {
				laid = true;
				ours -= a_who == Who::kOurs ? 1 : 0;
				a_book.Took(ALTAR, { MASK, 1 }, a_who);
			}
		}

		// ... run by nobody until it and the session agree, or it is given up.
		int Settle(Laid& a_book)
		{
			for (int runs = 0;; ++runs) {
				for (const auto& one : a_book.GivenUp(ALTAR)) {
					ours += static_cast<int>(one.count);
				}
				const auto run = a_book.Owes(ALTAR);
				if (!run) {
					return runs;
				}
				a_book.Tried(ALTAR);
				Run(a_book, run->held, Who::kNobody);
			}
		}
	};
	const Things ONE{ { MASK, 1 } };

	// A session: each player's game with its own bust and book, and the server's. What a game says goes up in order, what the server
	// says comes down in order, and nothing else is sure.
	struct Group
	{
		struct Use
		{
			int held = 0;
		};
		using Said = std::variant<Use, Protocol::Altar>;
		struct Game
		{
			Laid                        book;
			Bust                        bust;
			std::deque<Said>            up;
			std::deque<Said>            down;
		};
		AltarBook           server;
		std::array<Game, 2> games;

		explicit Group(int a_first, int a_second)
		{
			games[0].bust.ours = a_first;
			games[1].bust.ours = a_second;
		}
		// A player uses the bust in their game.
		void Uses(std::size_t a_who)
		{
			auto& game = games[a_who];
			game.up.push_back(Use{ game.bust.ours });
			game.bust.Run(game.book, { { MASK, static_cast<std::uint32_t>(game.bust.ours) } }, Who::kOurs);
		}
		void Tells(std::size_t a_who)
		{
			auto& game = games[a_who];
			if (const auto change = game.book.Tell(ALTAR)) {
				Protocol::Altar said{ .ref = ALTAR, .cell = change->cell };
				for (const auto& one : change->laid) {
					said.things.push_back({ one.base, one.count });
				}
				for (const auto& one : change->took) {
					said.took.push_back({ one.thing.base, one.thing.count, 0, one.by });
				}
				game.up.push_back(said);
			}
		}
		void ServerHears(std::size_t a_who)
		{
			auto& game = games[a_who];
			if (game.up.empty()) {
				return;
			}
			const auto said = game.up.front();
			game.up.pop_front();
			if (std::holds_alternative<Use>(said)) {
				games[1 - a_who].down.push_back(said);
				return;
			}
			const auto took = server.Report(std::get<Protocol::Altar>(said), static_cast<std::uint32_t>(a_who + 1), CELL);
			if (const auto word = server.Find(ALTAR)) {
				game.down.push_back(*word);
				if (took == AltarBook::Take::kNews) {
					games[1 - a_who].down.push_back(*word);
				}
			}
		}
		void GameHears(std::size_t a_who)
		{
			auto& game = games[a_who];
			if (game.down.empty()) {
				return;
			}
			const auto said = game.down.front();
			game.down.pop_front();
			if (const auto use = std::get_if<Use>(&said)) {
				game.bust.Run(game.book, { { MASK, static_cast<std::uint32_t>(use->held) } }, Who::kFriend);
				return;
			}
			std::vector<Laid::Told> word;
			for (const auto& one : std::get<Protocol::Altar>(said).things) {
				word.push_back({ { one.base, one.count }, one.playerId == a_who + 1 ? 0 : one.playerId });
			}
			game.book.Heard(ALTAR, 0, std::move(word));
		}
		// All that was said is heard, and then each bust is brought to the session's word.
		void Quiet()
		{
			for (int i = 0; i < 20; ++i) {
				for (std::size_t who = 0; who < 2; ++who) {
					Tells(who);
					ServerHears(who);
					GameHears(who);
				}
			}
			for (auto& game : games) {
				game.bust.Settle(game.book);
			}
		}
		// Each player takes what lies there for them until nothing does.
		void TakeAll()
		{
			for (int i = 0; i < 3; ++i) {
				for (std::size_t who = 0; who < 2; ++who) {
					if (games[who].bust.laid) {
						Uses(who);
						Quiet();
					}
				}
			}
		}
	};
}

TEST("altar: a friend who joins after the mask was laid has it laid by their own altar's script, once")
{
	Laid book;
	Bust bust;
	CHECK(!book.Owes(ALTAR));
	book.Heard(ALTAR, 0, Theirs(ONE));
	CHECK(bust.Settle(book) == 1);
	CHECK(bust.laid);
	CHECK(book.Here(ALTAR) == ONE);
	book.Heard(ALTAR, 0, Theirs(ONE));  // said again
	CHECK(bust.Settle(book) == 0);
	CHECK(bust.ours == 0);
	CHECK(!book.Tell(ALTAR));
}

TEST("altar: the stand-in's own run did it already: the word that follows changes nothing")
{
	Laid book;
	Bust bust;
	bust.Run(book, ONE, Who::kFriend);
	CHECK(book.Untold().empty());  // their game says it, not ours
	book.Heard(ALTAR, 0, Theirs(ONE));
	CHECK(bust.Settle(book) == 0);
	CHECK(bust.laid);
}

TEST("altar: a mask a friend laid is taken off here once they took it back, and nobody here gets it")
{
	Laid book;
	Bust bust;
	bust.Run(book, ONE, Who::kFriend);
	book.Heard(ALTAR, 0, {});
	CHECK((book.Owes(ALTAR) == Laid::Run{}));  // a run told of nothing
	CHECK(bust.Settle(book) == 1);
	CHECK(!bust.laid);
	CHECK(bust.ours == 0);
}

TEST("altar: our player's use is said, and so is their taking it back; a friend takes it once the session has it")
{
	Laid book;
	Bust bust;
	bust.Run(book, ONE, Who::kOurs);
	CHECK((book.Untold() == std::vector<std::uint32_t>{ ALTAR }));
	CHECK((book.Tell(ALTAR) == Change{ ONE, {}, 0, CELL }));
	CHECK(!book.Tell(ALTAR));
	CHECK(!book.Owes(ALTAR));
	bust.Run(book, {}, Who::kOurs);
	CHECK((book.Tell(ALTAR) == Change{ {}, Mine(ONE), 0, CELL }));
	CHECK(bust.ours == 0);  // laid one, got one

	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	bust.Run(book, {}, Who::kFriend);  // given to the group, and taken by a friend, whose game has it
	CHECK(bust.ours == -1);
	book.Heard(ALTAR, 0, {});  // which says so
	CHECK(bust.Settle(book) == 0);
	CHECK(bust.ours == -1);
}

TEST("altar: laid and taken back, or the group's taken and laid back, before anybody was told: nothing is said")
{
	Laid book;
	Bust bust;
	bust.Run(book, ONE, Who::kOurs);
	bust.Run(book, {}, Who::kOurs);
	CHECK(!book.Tell(ALTAR));
	book.Heard(ALTAR, 0, Theirs(ONE));
	bust.Settle(book);
	bust.Run(book, {}, Who::kOurs);
	bust.Run(book, ONE, Who::kOurs);
	CHECK(!book.Tell(ALTAR));
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kNobody, true }));  // still the group's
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
	bust.Run(book, {}, Who::kOurs);  // and is our player's to take, as ever
	CHECK(bust.ours == 0);
}

// Two players' own masks of one kind, and one bust that the session counts one on.
TEST("altar: a player takes their own never-shared mask, and the one the host laid still lies there for the group")
{
	Group group{ 1, 0 };
	group.games[1].bust.laid = true;  // the second player's, from before
	group.games[1].book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	group.games[1].book.LeaveSession();
	group.Uses(0);
	group.Tells(0);
	group.ServerHears(0);
	group.ServerHears(0);
	group.games[1].down.pop_front();  // the use, from before their game was there
	group.GameHears(1);               // the word: one lies there
	group.Uses(1);
	CHECK(group.games[1].bust.ours == 1);
	CHECK(!group.games[1].book.Tell(ALTAR));
	group.Quiet();
	REQUIRE(group.server.Find(ALTAR));
	CHECK(group.server.Find(ALTAR)->things.size() == 1);
	CHECK((group.games[0].bust.laid && group.games[1].bust.laid));
	group.TakeAll();
	CHECK(group.games[0].bust.ours + group.games[1].bust.ours == 2);
}

TEST("altar: a player who lays their own before their altar caught up with the session's keeps it as their own")
{
	Laid book;
	Bust bust{ .ours = 1 };
	book.Heard(ALTAR, 0, Theirs(ONE));  // the host's: not laid here yet
	bust.Run(book, ONE, Who::kOurs);
	CHECK(!book.Tell(ALTAR));
	CHECK((book.Untold().empty()));
	bust.Run(book, {}, Who::kFriend);  // the host takes theirs
	book.Heard(ALTAR, 0, {});
	bust.Settle(book);
	CHECK(bust.ours == 1);
	CHECK(!bust.laid);
}

TEST("altar: two players who lay theirs in the same moment both have one after")
{
	Group group{ 1, 1 };
	group.Uses(0);
	group.Uses(1);
	group.Tells(0);
	group.Tells(1);
	group.Quiet();
	REQUIRE(group.server.Find(ALTAR));
	CHECK(group.server.Find(ALTAR)->things.size() == 1);
	group.TakeAll();
	CHECK(group.games[0].bust.ours == 1);
	CHECK(group.games[1].bust.ours == 1);
}

TEST("altar: however two players' uses and words cross, no mask is lost")
{
	std::uint32_t seed = 1;
	const auto    roll = [&](std::uint32_t a_n) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 16) % a_n;
	};
	int lost = 0;
	int twice = 0;
	for (int game = 0; game < 4000; ++game) {
		const int first = static_cast<int>(roll(3)), second = static_cast<int>(roll(3));
		Group     group{ first, second };
		for (std::uint32_t i = 0, steps = 5 + roll(40); i < steps; ++i) {
			const auto who = roll(2);
			switch (roll(6)) {
			case 0:
				group.Uses(who);
				break;
			case 1:
				group.Tells(who);
				break;
			case 2:
			case 3:
				group.ServerHears(who);
				break;
			case 4:
				group.GameHears(who);
				break;
			default:
				if (roll(4) == 0) {
					group.Quiet();
				}
				break;
			}
		}
		group.Quiet();
		group.Quiet();
		group.TakeAll();
		const int now = group.games[0].bust.ours + group.games[1].bust.ours;
		lost += now < first + second ? 1 : 0;
		twice += now > first + second ? 1 : 0;
	}
	CHECK(lost == 0);
	if (lost != 0 || twice != 0) {
		std::cout << "    of 4000: lost in " << lost << ", one too many in " << twice << '\n';
	}
	CHECK(twice < 1000);  // a friend's mask taken here before their word on it came: seldom in play, and the lesser evil
}

TEST("altar: uses that do not cross leave each player as many masks as they brought, none lost and none made")
{
	std::uint32_t seed = 5;
	const auto    roll = [&](std::uint32_t a_n) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 16) % a_n;
	};
	for (int game = 0; game < 500; ++game) {
		const int first = static_cast<int>(roll(3)), second = static_cast<int>(roll(3));
		Group     group{ first, second };
		for (std::uint32_t i = 0, steps = roll(12); i < steps; ++i) {
			group.Uses(roll(2));
			group.Quiet();
			group.Quiet();
		}
		group.TakeAll();
		CHECK(group.games[0].bust.ours + group.games[1].bust.ours == first + second);
	}
}

TEST("altar: a friend whose own altar has none on it does not take the group's off ours: it goes back on, until the session says it is gone")
{
	Laid book;
	Bust bust;
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	const auto after = [&] { bust.Run(book, {}, Who::kFriend); };  // theirs is empty: they lay one there, ours gives in turn
	after();
	CHECK(!bust.laid);
	const auto bytes = book.Save();
	Laid       read;
	REQUIRE(read.Load(bytes, [](std::uint32_t a_id) { return a_id; }));  // saved in between
	CHECK((read.Owes(ALTAR) == Laid::Run{ 0, ONE }));
	CHECK(bust.Settle(book) == 1);
	CHECK(bust.laid);
	CHECK(bust.ours == -1);
	after();
	book.Heard(ALTAR, 0, {});  // they did take it
	CHECK(!book.Owes(ALTAR));
	CHECK(book.GivenUp(ALTAR).empty());
	CHECK(bust.ours == -1);
}

TEST("altar: a group's thing the altar will not take back is not handed to our player: the session has it")
{
	Laid book;
	Bust bust;
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	book.Gave(ALTAR, { MASK, 1 }, Who::kFriend);
	for (int i = 0; i < Laid::MOST_TRIES; ++i) {
		CHECK(book.Owes(ALTAR).has_value());
		book.Tried(ALTAR);
	}
	CHECK(book.GivenUp(ALTAR).empty());
}

TEST("altar: what an altar hands out of its own is each player's own: a friend's use leaves ours to our player")
{
	Laid book;  // Konahrik: the ultra bust has it from the start
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kFriend) == Gives{ Goes::kNobody, false, true }));
	CHECK((book.Owes(ALTAR) == Laid::Run{ 0, ONE }));  // told of it, so that it lies there again
	book.Heard(ALTAR, 0, {});  // a word of nothing is not about it
	CHECK((book.Owes(ALTAR) == Laid::Run{ 0, ONE }));
	book.Took(ALTAR, { MASK, 1 }, Who::kNobody);
	CHECK(!book.Owes(ALTAR));
	CHECK(book.Here(ALTAR).empty());  // as at the start: nothing laid
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kOurs) == Gives{ Goes::kGame }));
	CHECK(book.Untold().empty());  // ours, and nothing to say
	book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	CHECK(!book.Untold().empty());  // laid back, it is a mask like any other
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
	book.Heard(ALTAR, 0, Theirs(ONE));
	CHECK(bust.Settle(book) == 2);  // given back, then laid
	CHECK(bust.laid);
	CHECK(!book.Owes(ALTAR));
	CHECK(bust.ours == 1);
}

TEST("altar: of two on it, one the session never heard of comes back to our player")
{
	Laid book;
	book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	book.Heard(ALTAR, 0, {});
	CHECK((book.Owes(ALTAR) == Laid::Run{}));
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kOurs, true }));
	book.Took(ALTAR, { MASK, 1 }, Who::kFriend);
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kNobody, true }));
}

TEST("altar: a load that took back our player's laying or taking is seen, and the word before it puts all right with nothing lost")
{
	Laid book;  // the save is from before the laying: the mask is in the bag, nothing here
	CHECK(!book.Undone(ALTAR));
	book.Heard(ALTAR, 0, Mine(ONE));
	CHECK(book.Undone(ALTAR));
	book.Heard(ALTAR, 0, {});  // the server put back the word before
	CHECK(!book.Owes(ALTAR));

	Laid later;  // it is from after the laying
	later.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	later.LeaveSession();
	later.Heard(ALTAR, 0, Mine(ONE));
	CHECK(!later.Undone(ALTAR));
	CHECK((later.Gave(ALTAR, { MASK, 1 }, Who::kFriend) == Gives{ Goes::kNobody, true, true }));  // the group's again
	CHECK(!later.Undone(ALTAR));  // owed back is there

	Laid whose;  // and nobody's run gives nobody what the word counts
	whose.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	whose.LeaveSession();
	whose.Heard(ALTAR, 0, Mine(ONE));
	CHECK((whose.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kNobody, true }));

	Laid friends;  // our player had taken off what a friend laid, and the save has it lying there
	friends.Took(ALTAR, { MASK, 1 }, Who::kFriend);
	friends.Heard(ALTAR, 0, {});
	CHECK(friends.Undone(ALTAR));
	friends.Heard(ALTAR, 0, Theirs(ONE));
	CHECK(!friends.Owes(ALTAR));
}

TEST("altar: a script that does nothing is not run for ever, and a new word tries again")
{
	Laid book;
	book.Heard(ALTAR, 0, Theirs(ONE));
	int runs = 0;
	for (; book.Owes(ALTAR) && runs < 100; ++runs) {
		book.Tried(ALTAR);
	}
	CHECK(runs == Laid::MOST_TRIES);
	CHECK(book.Open().empty());
	book.Heard(ALTAR, 0, Theirs(ONE));
	CHECK(book.Owes(ALTAR).has_value());
}

TEST("altar: two things on one altar are laid one at a time or both, and only what is missing is told")
{
	Laid book;  // Volunruud's door: an axe and a sword
	book.Took(ALTAR, { MASK, 1 }, Who::kFriend);
	book.Heard(ALTAR, 0, Theirs({ { OTHER_MASK, 1 }, { MASK, 1 }, { GEM, 0 } }));
	CHECK((book.Owes(ALTAR) == Laid::Run{ 0, { { OTHER_MASK, 1 } } }));
	book.Took(ALTAR, { OTHER_MASK, 1 }, Who::kNobody);
	CHECK(!book.Owes(ALTAR));
}

TEST("altar: another thing lies there in the session: ours goes first, then theirs is laid")
{
	Laid book;
	book.Took(ALTAR, { MASK, 1 }, Who::kFriend);
	book.Heard(ALTAR, 0, Theirs({ { OTHER_MASK, 1 } }));
	CHECK((book.Owes(ALTAR) == Laid::Run{}));
	book.Gave(ALTAR, { MASK, 1 }, Who::kNobody);
	CHECK((book.Owes(ALTAR) == Laid::Run{ 0, { { OTHER_MASK, 1 } } }));
}

TEST("altar: pedestals: each thing is laid by the one it was laid at, and taken by the one it was taken at")
{
	constexpr std::uint32_t LAYS = 0xB1, SECOND = 0xB2, TAKES = 0xB3;
	Laid book;
	book.Heard(ALTAR, SECOND, Theirs({ { MASK, 1, LAYS }, { OTHER_MASK, 1, SECOND } }));
	CHECK((book.Owes(ALTAR) == Laid::Run{ LAYS, { { MASK, 1, LAYS } } }));
	for (int i = 0; i < Laid::MOST_TRIES; ++i) {
		book.Tried(ALTAR);
	}
	CHECK((book.Owes(ALTAR) == Laid::Run{ SECOND, { { OTHER_MASK, 1, SECOND } } }));  // one that fails keeps no other back
	book.Took(ALTAR, { MASK, 1, LAYS }, Who::kNobody);
	book.Took(ALTAR, { OTHER_MASK, 1, SECOND }, Who::kNobody);
	CHECK(!book.Owes(ALTAR));
	CHECK(book.Via(ALTAR) == SECOND);
	book.Heard(ALTAR, TAKES, Theirs({ { OTHER_MASK, 1, SECOND } }));
	CHECK((book.Owes(ALTAR) == Laid::Run{ TAKES, {} }));
}

TEST("altar: out of the session its words are gone, and what lies here stays and is our player's own again; the book is bounded")
{
	Laid book;
	book.Placed(ALTAR, CELL);
	book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	(void)book.Tell(ALTAR);
	CHECK(book.Unsaid().empty());
	book.Heard(ALTAR, 0, {});
	book.Heard(OTHER_ALTAR, 0, Theirs(ONE));
	book.LeaveSession();
	CHECK(!book.Owes(ALTAR));
	CHECK(!book.Owes(OTHER_ALTAR));
	CHECK(book.Here(ALTAR) == ONE);
	CHECK((book.Unsaid() == std::vector<std::uint32_t>{ ALTAR }));  // for the next session's record
	CHECK(book.Size() == 1);
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kOurs, true }));
	for (std::uint32_t i = 0; i < MAX_ALTARS + 5; ++i) {
		book.Heard(0x1000 + i, 0, Theirs(ONE));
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
	book.Placed(ALTAR, CELL);
	book.Took(ALTAR, { MASK, 2, 0xB1 }, Who::kOurs);
	book.Took(ALTAR, { GEM, 1 }, Who::kFriend);
	book.Gave(OTHER_ALTAR, { OTHER_MASK, 1, 0xB2 }, Who::kFriend);
	book.Heard(0xA3, 0, Theirs(ONE));  // a word alone is the session's, and in no save
	const auto bytes = book.Save();
	Laid read;
	REQUIRE(read.Load(bytes, same));
	CHECK(read.Size() == 2);
	CHECK(read.Cell(ALTAR) == CELL);
	CHECK((read.Here(ALTAR) == Things{ { MASK, 2, 0xB1 }, { GEM, 1 } }));
	CHECK((read.Owes(OTHER_ALTAR) == Laid::Run{ 0xB2, { { OTHER_MASK, 1, 0xB2 } } }));
	CHECK((read.Gave(ALTAR, { MASK, 2 }, Who::kNobody) == Gives{ Goes::kOurs, true }));
	CHECK((read.Gave(ALTAR, { GEM, 1 }, Who::kNobody) == Gives{ Goes::kNobody, true }));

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

namespace
{
	Protocol::Altar Lays(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things) { return { .ref = a_ref, .things = std::move(a_things), .cell = CELL }; }
	Protocol::Altar Takes(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things) { return { .ref = a_ref, .cell = CELL, .took = std::move(a_things) }; }
}

TEST("altar book: what lies on each altar is made of what each player laid and took, and each thing is whose laid it first")
{
	AltarBook book{ 2 };
	CHECK(book.Report(Lays(ALTAR, { { MASK, 1 } }), 1, CELL) == AltarBook::Take::kNews);
	CHECK(book.Report(Lays(ALTAR, { { MASK, 1 } }), 2, CELL) == AltarBook::Take::kSame);
	REQUIRE(book.Find(ALTAR));
	CHECK(book.Find(ALTAR)->playerId == 1);
	CHECK(book.Fill(Lays(ALTAR, { { GEM, 1 } }), 1) == AltarBook::Take::kSame);  // a record says nothing against a word
	CHECK(book.Report(Lays(ALTAR, { { GEM, 1 } }), 2, CELL) == AltarBook::Take::kNews);
	CHECK((book.Find(ALTAR)->things == std::vector<Protocol::AltarThing>{ { MASK, 1, 0, 1 }, { GEM, 1, 0, 2 } }));
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1 } }), 2, CELL) == AltarBook::Take::kSame);  // theirs is not the one that is counted
	CHECK(book.Find(ALTAR)->things.size() == 2);
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1, 0, 1 } }), 2, CELL) == AltarBook::Take::kNews);
	CHECK(book.Report(Takes(ALTAR, { { GEM, 5 } }), 2, CELL) == AltarBook::Take::kNews);
	CHECK(book.Find(ALTAR)->things.empty());  // emptied is not never used
	CHECK(book.Report(Takes(OTHER_ALTAR, { { MASK, 1 } }), 1, CELL) == AltarBook::Take::kSame);
	CHECK(!book.Find(OTHER_ALTAR));
	CHECK(book.Fill(Lays(OTHER_ALTAR, { { MASK, 1 } }), 1) == AltarBook::Take::kNews);
	CHECK(book.Report(Lays(0xA3, { { MASK, 1 } }), 1, CELL) == AltarBook::Take::kFull);
	CHECK(book.Report(Lays(ALTAR, { { MASK, 1 } }), 1, CELL) == AltarBook::Take::kNews);  // a full book still hears of its own
	CHECK(book.All().size() == 2);
	book.Clear();
	CHECK(book.Size() == 0);
}

TEST("altar book: no word names the player, a thing made as a game ran, or no place, and none takes from where its player is not")
{
	AltarBook  book;
	const auto refused = [&](Protocol::Altar a_said) { return book.Report(a_said, 1, CELL) == AltarBook::Take::kRefused && book.Fill(a_said, 1) == AltarBook::Take::kRefused; };
	for (const std::uint32_t bad : { 0x14u, 0xFF000801u }) {
		CHECK(refused(Lays(bad, { { MASK, 1 } })));
		CHECK(refused(Lays(ALTAR, { { bad, 1 } })));
		CHECK(refused(Lays(ALTAR, { { MASK, 1, bad } })));
		CHECK(refused(Takes(ALTAR, { { MASK, 1, bad } })));
		CHECK(refused({ .ref = ALTAR, .via = bad, .things = { { MASK, 1 } }, .cell = CELL }));
		CHECK(refused({ .ref = ALTAR, .things = { { MASK, 1 } }, .cell = bad }));
	}
	CHECK(refused(Lays(0, { { MASK, 1 } })));
	CHECK(refused({ .ref = ALTAR, .things = { { MASK, 1 } } }));
	REQUIRE(book.Report(Lays(ALTAR, { { MASK, 1 } }), 1, 0) == AltarBook::Take::kNews);  // laying asks for no place
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1, 0, 1 } }), 2, 0) == AltarBook::Take::kElsewhere);
	CHECK(book.Report({ .ref = ALTAR, .cell = CELL + 1, .took = { { MASK, 1, 0, 1 } } }, 2, CELL + 1) == AltarBook::Take::kElsewhere);  // the first word's place counts
	CHECK(book.Find(ALTAR)->things.size() == 1);
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1, 0, 1 } }), 2, CELL) == AltarBook::Take::kNews);
}

TEST("altar book: a load that undid a player's changes puts back the word before them, once, and only their own")
{
	const Protocol::Altar undone{ .ref = ALTAR, .undone = true };
	AltarBook             book;
	CHECK(book.Report(undone, 1, 0) == AltarBook::Take::kSame);  // no word there
	book.Report(Lays(ALTAR, { { MASK, 1 } }), 1, CELL);
	book.Report(Takes(ALTAR, { { MASK, 1, 0, 1 } }), 2, CELL);  // a friend took it, and loads a save from before
	CHECK(book.Report(undone, 1, 0) == AltarBook::Take::kSame);
	CHECK(book.Find(ALTAR)->things.empty());
	CHECK(book.Report(undone, 2, 0) == AltarBook::Take::kNews);
	CHECK((book.Find(ALTAR)->things == std::vector<Protocol::AltarThing>{ { MASK, 1, 0, 1 } }));  // not gone for everybody
	CHECK(book.Report(undone, 2, 0) == AltarBook::Take::kSame);
	CHECK(book.Report(undone, 1, 0) == AltarBook::Take::kSame);  // one earlier word is kept, no more
	CHECK(book.Find(ALTAR)->things.size() == 1);

	book.Report(Lays(ALTAR, { { GEM, 1 } }), 2, CELL);
	book.Report(Takes(ALTAR, { { MASK, 1, 0, 1 } }), 2, CELL);  // both of the last player's changes go
	CHECK(book.Report(undone, 2, 0) == AltarBook::Take::kNews);
	CHECK((book.Find(ALTAR)->things == std::vector<Protocol::AltarThing>{ { MASK, 1, 0, 1 } }));

	AltarBook first;  // the very first word undone leaves nothing there
	first.Report(Lays(ALTAR, { { MASK, 1 } }), 1, CELL);
	CHECK(first.Report(undone, 1, 0) == AltarBook::Take::kNews);
	CHECK(first.Find(ALTAR)->things.empty());
}

TEST("altar words: batches hold every altar, the last says so, and none at all is still an answer")
{
	std::vector<Protocol::Altar> altars;
	for (std::uint32_t i = 0; i < Protocol::MAX_ALTAR_BATCH + 1; ++i) {
		altars.push_back({ .ref = 0x100 + i, .via = i, .playerId = 3, .things = { { MASK, 2, 7, 4 } } });
	}
	const auto packets = Protocol::AltarBatches(altars, Protocol::MessageType::kRemoteAltars, true);
	REQUIRE(packets.size() == 2);
	const auto first = Protocol::DecodeAltarBatch(packets[0]);
	const auto second = Protocol::DecodeAltarBatch(packets[1]);
	REQUIRE(first && second);
	CHECK(first->all);
	CHECK(!first->last);
	CHECK((second->all && second->last));
	CHECK(first->altars.size() + second->altars.size() == altars.size());
	CHECK(second->altars.back() == altars.back());
	const auto none = Protocol::AltarBatches({}, Protocol::MessageType::kRemoteAltars, true);
	REQUIRE(none.size() == 1);
	CHECK(MUST(Protocol::DecodeAltarBatch(none[0])).last);
	CHECK(Protocol::AltarBatches({}, Protocol::MessageType::kAltars).empty());
	const auto news = Protocol::AltarBatches(altars, Protocol::MessageType::kRemoteAltars);
	CHECK(!MUST(Protocol::DecodeAltarBatch(news[0])).all);
	const auto said = [](Protocol::Altar a_altar, bool a_record = false) {
		a_altar.ref = ALTAR;
		a_altar.cell = 5;
		return Protocol::DecodeAltarBatch(Protocol::AltarBatches({ a_altar }, Protocol::MessageType::kAltars, a_record).front()).has_value();
	};
	CHECK(said({ .things = { { MASK, 1 } }, .took = { { GEM, 1 } } }));
	CHECK(said({ .undone = true }));
	CHECK(!said({}));  // no change
	CHECK(!said({ .things = { { MASK, 1 } }, .took = { { MASK, 1 } } }));
	CHECK(!said({ .things = { { MASK, 1 } }, .undone = true }));
	CHECK(!said({ .undone = true }, true));  // the host's record takes nothing off
	CHECK(!said({ .took = { { MASK, 1 } } }, true));
	auto cut = packets[1];
	cut.pop_back();
	CHECK(!Protocol::DecodeAltarBatch(cut));
}

namespace
{
	using MT = Protocol::MessageType;

	std::vector<std::uint8_t> Say(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things, bool a_record = false)
	{
		return Protocol::AltarBatches({ { .ref = a_ref, .things = std::move(a_things), .cell = CELL } }, MT::kAltars, a_record).front();
	}
	std::vector<std::uint8_t> SayTook(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things)
	{
		return Protocol::AltarBatches({ { .ref = a_ref, .cell = CELL, .took = std::move(a_things) } }, MT::kAltars).front();
	}
	std::vector<std::uint8_t> StandsIn(std::uint32_t a_cell, std::uint32_t a_sequence)
	{
		return Protocol::Encode(Protocol::PlayerState{ .sequence = a_sequence, .cell = a_cell });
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

	const std::vector<Protocol::Altar> said{ { .ref = 0x01000800, .via = 0x01000801, .things = { { 0x01000802, 1, 0x01000803 } }, .cell = 0x01000804, .took = { { 0x01000805, 1, 0x01000806 } } }, { .ref = 0x123, .things = { { 0x456, 1 }, { 0x03000D11, 1 } }, .cell = 5 } };
	const auto out = FormTranslate::Translate(guestEdge, Way::kToSession, Protocol::AltarBatches(said, MT::kAltars).front());
	REQUIRE(out.kind == Kind::kChanged);
	const auto told = MUST(Protocol::DecodeAltarBatch(out.packet));
	REQUIRE(told.altars.size() == 2);
	CHECK(told.altars[0].ref == 0x02000800);
	CHECK(told.altars[0].via == 0x02000801);
	CHECK(told.altars[0].cell == 0x02000804);
	CHECK((told.altars[0].took == std::vector<Protocol::AltarThing>{ { 0x02000805, 1, 0x02000806 } }));
	CHECK((told.altars[0].things == std::vector<Protocol::AltarThing>{ { 0x02000802, 1, 0x02000803 } }));

	const auto at = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches(told.altars, MT::kRemoteAltars, true).front());
	REQUIRE(at.kind == Kind::kChanged);
	CHECK(MUST(Protocol::DecodeAltarBatch(at.packet)).altars.size() == 1);
	const auto extra = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches({ told.altars[1] }, MT::kRemoteAltars, true).front());
	REQUIRE(extra.kind == Kind::kChanged);
	CHECK(MUST(Protocol::DecodeAltarBatch(extra.packet)).last);
	CHECK(FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches({ told.altars[1] }, MT::kRemoteAltars).front()).kind == Kind::kDrop);
}

TEST("server: what lies on an altar goes to everyone, who said it too, and a joiner and one that asks hear all of it, their own too")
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
	CHECK((news[0].altars[0].things == std::vector<Protocol::AltarThing>{ { MASK, 1, 0, ada->playerId } }));
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(1)).size() == 1);

	f.fake->Deliver(2, Say(ALTAR, { { MASK, 1 } }));  // one lies there already: Bo hears whose, and nobody else anything
	f.fake->Deliver(2, Say(OTHER_ALTAR, { { MASK, 1 } }, true));  // a record of one who does not host
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(1)).empty());
	const auto whose = Heard(f.fake->Take(2));
	REQUIRE(whose.size() == 1);
	CHECK(whose[0].altars[0].things == news[0].altars[0].things);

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

TEST("server: a word that takes something off an altar counts only from a player who is there, and one other hears what lies there")
{
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	f.fake->Deliver(1, Say(ALTAR, { { MASK, 1 } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	const auto left = [&](PeerId a_who) {
		const auto heard = Heard(f.fake->Take(a_who));
		return heard.size() == 1 ? static_cast<int>(heard[0].altars.at(0).things.size()) : -1;
	};
	f.fake->Deliver(2, SayTook(ALTAR, { { MASK, 1, 0, 1 } }));  // nobody knows where Bo is
	REQUIRE(f.fake->Settle());
	CHECK(left(2) == 1);
	CHECK(left(1) == -1);
	f.fake->Deliver(2, StandsIn(CELL + 1, 1));
	f.fake->Deliver(2, SayTook(ALTAR, { { MASK, 1, 0, 1 } }));
	REQUIRE(f.fake->Settle());
	CHECK(left(2) == 1);
	f.fake->Deliver(2, StandsIn(CELL, 2));
	f.fake->Deliver(2, SayTook(ALTAR, { { MASK, 1, 0, 1 } }));
	REQUIRE(f.fake->Settle());
	CHECK(left(2) == 0);
	CHECK(left(1) == 0);
}
