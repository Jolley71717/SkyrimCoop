#include "Test.h"

#include "ServerFixture.h"

#include "AltarBook.h"
#include "FormTranslate.h"
#include "Protocol.h"
#include "SourceTree.h"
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
			out.push_back({ one, a_ours ? 0u : 9u, 1 });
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

	// In a session, and answered: our player's changes are numbered from 1.
	void Join(Laid& a_book, std::uint64_t a_session = 1)
	{
		a_book.LeaveSession(true);
		a_book.Begin(a_session);
		a_book.Answered(0);
	}

	// A session: each player's game with its own bust and book, and the server's. What a game says goes up in order, what the server
	// says comes down in order, and nothing else is sure. A save holds what the game's own does, and a load forgets the rest.
	struct Group
	{
		struct Use
		{
			int held = 0;
		};
		using Said = std::variant<Use, Protocol::AltarBatch, Protocol::AltarAsk>;
		struct World
		{
			std::vector<std::uint8_t> book;  // as the co-save has it
			Bust                      bust;
		};
		struct Game
		{
			Laid               book;
			Bust               bust;
			std::deque<Said>   up;
			std::deque<Said>   down;
			std::vector<World> saves;
			bool               in = false;  // in the session; else the save is played alone
		};
		AltarBook         server;
		std::vector<Game> games;

		explicit Group(const std::vector<int>& a_masks)
		{
			for (const auto count : a_masks) {
				auto& game = games.emplace_back();
				game.bust.ours = count;
				Saves(games.size() - 1);  // from before they joined
			}
			for (std::size_t who = 0; who < games.size(); ++who) {
				Joins(who);
				Tells(who);
				ServerHears(who);
				GameHears(who);
				GameHears(who);
			}
		}
		// A player uses the bust in their game.
		void Uses(std::size_t a_who)
		{
			auto& game = games[a_who];
			if (game.in) {
				game.up.push_back(Use{ game.bust.ours });
			}
			game.bust.Run(game.book, { { MASK, static_cast<std::uint32_t>((std::max)(game.bust.ours, 0)) } }, Who::kOurs);
		}
		// ... and lays a thing of their own on another altar, and takes it back.
		void UsesAnother(std::size_t a_who)
		{
			games[a_who].book.Took(OTHER_ALTAR, { OTHER_MASK, 1 }, Who::kOurs);
			games[a_who].book.Gave(OTHER_ALTAR, { OTHER_MASK, 1 }, Who::kOurs);
		}
		void Saves(std::size_t a_who) { games[a_who].saves.push_back({ games[a_who].book.Save(), games[a_who].bust }); }
		void Loads(std::size_t a_who, std::size_t a_save)
		{
			auto&      game = games[a_who];
			const auto save = game.saves[a_save];
			game.book.Clear();
			CHECK(game.book.Load(save.book, [](std::uint32_t a_id) { return a_id; }));
			game.bust = save.bust;
			game.book.LeaveSession(game.in);
		}
		// Their game is out of the session with all that was on its way. The first player's is its host's, as the session's world.
		void Leaves(std::size_t a_who)
		{
			auto& game = games[a_who];
			game.in = false;
			game.up.clear();
			game.down.clear();
			game.book.LeaveSession(false);
		}
		void Joins(std::size_t a_who)
		{
			games[a_who].in = true;
			games[a_who].book.Join(a_who == 0);
		}
		// Their game is gone, and is back with a save.
		void Crashes(std::size_t a_who, std::size_t a_save)
		{
			Leaves(a_who);
			Loads(a_who, a_save);
		}
		void Tells(std::size_t a_who)
		{
			auto& game = games[a_who];
			if (!game.in) {
				return;
			}
			const auto says = game.book.Say();
			if (!says.news.empty()) {
				game.up.push_back(Protocol::AltarBatch{ .altars = says.news });
			}
			if (!says.record.empty()) {
				game.up.push_back(Protocol::AltarBatch{ .record = true, .altars = says.record });
			}
			if (says.ask) {
				game.up.push_back(*says.ask);
			}
		}
		void Others(std::size_t a_who, const Said& a_said)
		{
			for (std::size_t i = 0; i < games.size(); ++i) {
				if (i != a_who && games[i].in) {
					games[i].down.push_back(a_said);
				}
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
			const auto id = static_cast<std::uint32_t>(a_who + 1);
			if (std::holds_alternative<Use>(said)) {
				Others(a_who, said);
			} else if (const auto ask = std::get_if<Protocol::AltarAsk>(&said)) {
				const auto since = server.Since(id, ask->known);
				if (!since.changed.empty()) {
					Others(a_who, Protocol::AltarBatch{ .altars = { *server.Find(ALTAR) } });
				}
				// in two: a game may save, load or crash between them
				game.down.push_back(Protocol::AltarBatch{ .altars = server.All(), .all = true, .ask = ask->ask, .session = server.Session() });
				game.down.push_back(Protocol::AltarBatch{ .last = true, .all = true, .ask = ask->ask, .session = server.Session(), .stamp = since.stamp, .handed = since.handed });
			} else {
				const auto& batch = std::get<Protocol::AltarBatch>(said);
				const auto  took = batch.record ? server.Fill(batch.altars[0], id) : server.Report(batch.altars[0], id, CELL);
				if (const auto word = server.Find(ALTAR)) {
					const Protocol::AltarBatch news{ .altars = { *word } };
					game.down.push_back(news);
					if (took == AltarBook::Take::kNews) {
						Others(a_who, news);
					}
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
				game.bust.Run(game.book, { { MASK, static_cast<std::uint32_t>((std::max)(use->held, 0)) } }, Who::kFriend);
				return;
			}
			const auto& batch = std::get<Protocol::AltarBatch>(said);
			if (game.book.Hear(batch, static_cast<std::uint32_t>(a_who + 1))) {
				for (const auto& one : batch.handed) {
					game.bust.ours += static_cast<int>(one.count);
				}
			}
		}
		// All that was said is heard, and then each bust is brought to the session's word.
		void Quiet()
		{
			for (int i = 0; i < 60; ++i) {
				for (std::size_t who = 0; who < games.size(); ++who) {
					Tells(who);
					ServerHears(who);
					GameHears(who);
				}
			}
			for (auto& game : games) {
				game.bust.Settle(game.book);
			}
		}
		// Each player takes what lies there for them until nothing does. What they have then, all of them.
		int TakeAll()
		{
			for (std::size_t who = 0; who < games.size(); ++who) {
				if (!games[who].in) {
					Joins(who);
				}
			}
			Quiet();
			for (int i = 0; i < 4; ++i) {
				for (std::size_t who = 0; who < games.size(); ++who) {
					if (games[who].bust.laid) {
						Uses(who);
						Quiet();
					}
				}
			}
			int out = 0;
			for (const auto& game : games) {
				out += game.bust.ours;
			}
			return out;
		}
	};

	struct Crossing
	{
		int  games = 0;
		int  lost = 0;
		int  twice = 0;
	};
	// Games of random uses, words and answers that cross, with a_players who have none or one each (or a_most), saving, loading, playing alone and joining again.
	Crossing Cross(std::uint32_t a_players, bool a_loads, int a_games, std::uint32_t a_seed, std::uint32_t a_most = 1)
	{
		std::uint32_t seed = a_seed;
		const auto    roll = [&](std::uint32_t a_n) {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 16) % a_n;
		};
		Crossing out{ .games = a_games };
		for (int i = 0; i < a_games; ++i) {
			std::vector<int> masks;
			int              all = 0;
			for (std::uint32_t who = 0; who < a_players; ++who) {
				masks.push_back(static_cast<int>(roll(a_most + 1)));
				all += masks.back();
			}
			Group group{ masks };
			for (std::uint32_t k = 0, steps = 4 + roll(40); k < steps; ++k) {
				const auto who = roll(a_players);
				auto&      game = group.games[who];
				const auto any = [&] { return roll(static_cast<std::uint32_t>(game.saves.size())); };
				switch (roll(a_loads ? 16 : 10)) {
				case 0:
				case 1:
					group.Uses(who);
					break;
				case 2:
				case 3:
					group.Tells(who);
					break;
				case 4:
				case 5:
					group.ServerHears(who);
					break;
				case 6:
				case 7:
					group.GameHears(who);
					break;
				case 8:
					if (game.down.empty()) {
						game.bust.Settle(game.book);
					}
					break;
				case 9:
					if (roll(2) == 0) {
						group.Quiet();
					}
					break;
				case 10:
				case 11:
					group.Saves(who);
					break;
				case 12:
					group.Loads(who, any());
					break;
				case 13:
					if (game.in) {
						group.Leaves(who);
					} else {
						group.Joins(who);
					}
					break;
				case 14:  // two loads in a row, and the first one's answer may come after the second
					group.Loads(who, any());
					group.Tells(who);
					for (std::uint32_t n = roll(4); n != 0; --n) {
						group.ServerHears(who);
					}
					group.Loads(who, any());
					break;
				default:
					group.Crashes(who, roll(2) == 0 ? game.saves.size() - 1 : any());
					if (roll(2) == 0) {
						group.UsesAnother(who);
					}
					if (roll(4) != 0) {
						group.Joins(who);
					}
					break;
				}
			}
			const int now = group.TakeAll();
			out.lost += now < all ? 1 : 0;
			out.twice += now > all ? 1 : 0;
		}
		std::cout << "    " << a_players << " players" << (a_loads ? ", saves and loads" : "") << ": of " << a_games << " lost in " << out.lost << ", one too many in " << out.twice << '\n';
		return out;
	}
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
	Join(book);
	bust.Run(book, ONE, Who::kOurs);
	CHECK((book.Untold() == std::vector<std::uint32_t>{ ALTAR }));
	CHECK((book.Tell(ALTAR) == Change{ ONE, {}, 0, CELL, 1 }));
	CHECK(!book.Tell(ALTAR));
	book.Heard(ALTAR, 0, Mine(ONE));
	CHECK(!book.Owes(ALTAR));
	bust.Run(book, {}, Who::kOurs);
	CHECK((book.Tell(ALTAR) == Change{ {}, Mine(ONE), 0, CELL, 2 }));
	CHECK(bust.ours == 0);  // laid one, got one

	book.Heard(ALTAR, 0, {});
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	book.Heard(ALTAR, 0, { { ONE[0], 0, 3 } });
	bust.Run(book, {}, Who::kFriend);  // given to the group, and taken by a friend, whose game has it
	CHECK(bust.ours == -1);
	book.Heard(ALTAR, 0, {});  // which says so
	CHECK(bust.Settle(book) == 0);
	CHECK(bust.ours == -1);
}

TEST("altar: what our player laid is the group's only once the session has named it: until then a run by nobody gives it to them")
{
	Laid book;
	Bust bust;
	Join(book);
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	bust.Run(book, {}, Who::kFriend);  // owed back
	CHECK(bust.Settle(book) == 1);
	CHECK(bust.laid);
	book.Heard(ALTAR, 0, {});  // it was not counted: refused, or never heard
	CHECK(bust.Settle(book) == 1);
	CHECK(bust.ours == 0);
	bust.Run(book, ONE, Who::kOurs);
	const auto change = book.Tell(ALTAR);
	REQUIRE(change);
	book.Heard(ALTAR, 0, { { ONE[0], 0, change->stamp + 7 } });  // one of our player's, but not this one
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kOurs, true }));
}

TEST("altar: a mask taken back before the session answered its laying is told of as well")
{
	Laid book;
	Bust bust;
	Join(book);
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	bust.Run(book, {}, Who::kOurs);
	CHECK((book.Tell(ALTAR) == Change{ {}, Mine(ONE), 0, CELL, 2 }));
}

TEST("altar: what a run by nobody lays for a word that names our player's is theirs once more, in the save too")
{
	Laid book;
	Bust bust;
	Join(book);
	book.Heard(ALTAR, 0, Mine(ONE));
	CHECK(bust.Settle(book) == 1);
	book.LeaveSession(true);
	book.Begin(2);  // another session: it knows of none
	book.Heard(ALTAR, 0, {}, true);
	book.Answered(0);
	CHECK(bust.Settle(book) == 1);
	CHECK(bust.ours == 1);

	Laid other;  // a friend's, laid here by nobody, is nobody's here
	Bust its;
	Join(other);
	other.Heard(ALTAR, 0, Theirs(ONE));
	its.Settle(other);
	other.Heard(ALTAR, 0, {});
	its.Settle(other);
	CHECK(its.ours == 0);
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
	Group group{ { 1, 0 } };
	group.games[1].bust.laid = true;  // the second player's, from before
	group.games[1].book.Clear();
	group.games[1].book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	group.Saves(1);  // of no session's, as it was laid out of one
	group.Loads(1, 1);
	group.Tells(1);
	group.ServerHears(1);
	group.GameHears(1);
	group.GameHears(1);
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
	Group group{ { 1, 1 } };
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

TEST("altar: however two or three players' uses and words cross, no mask is lost")
{
	CHECK(Cross(2, false, 3000, 1, 2).lost == 0);
	CHECK(Cross(3, false, 3000, 2).lost == 0);
}

TEST("altar: ... nor when they save and load at any point, their games crash, or they play alone and join again")
{
	CHECK(Cross(1, true, 2000, 3).lost == 0);
	CHECK(Cross(2, true, 5000, 4).lost == 0);
	CHECK(Cross(3, true, 5000, 5).lost == 0);
	CHECK(Cross(3, true, 3000, 6, 2).lost == 0);
}

TEST("altar: a friend's mask from the last session, which the host took and lost to a load, is handed back though the host's record had it")
{
	Group group{ { 0, 1 } };
	auto& host = group.games[0];
	group.Uses(1);
	group.Quiet();
	CHECK(host.bust.laid);
	group.Saves(0);
	group.Leaves(0);
	group.Leaves(1);
	group.server = AltarBook{ Protocol::MAX_ALTARS, group.server.Session() + 1 };
	group.Joins(0);
	group.Quiet();
	group.Quiet();
	REQUIRE(group.server.Find(ALTAR));  // its record
	group.Uses(0);
	group.Quiet();
	CHECK(host.bust.ours == 1);
	group.Loads(0, 1);
	group.Quiet();
	CHECK(host.bust.ours == 1);
}

TEST("altar: what a player does alone is no change of the session's: a mask they took there and lost to a crash is handed back")
{
	Group group{ { 1, 0 } };
	auto& friends = group.games[1];
	group.Uses(0);
	group.Quiet();
	group.Saves(1);
	friends.saves.back().bust.laid = false;  // as at the door, but that it is a save of a later number
	friends.saves.back().book = [&] {
		Laid book;
		REQUIRE(book.Load(friends.saves.back().book, [](std::uint32_t a_id) { return a_id == ALTAR ? 0u : a_id; }));
		return book.Save();
	}();
	group.Uses(1);
	group.Quiet();
	CHECK(friends.bust.ours == 1);
	group.Crashes(1, 1);
	friends.bust.ours = 1;  // one of their own, that they lay and take back
	group.Uses(1);
	group.Uses(1);
	const auto known = friends.book.Known();
	group.Joins(1);
	CHECK(friends.book.Known() == known);
	group.Quiet();
	CHECK(friends.bust.ours == 2);
}

TEST("altar: what is handed back reaches our player though a later step fails, and what could not be given stays theirs")
{
	Laid book;
	Join(book);
	book.LeaveSession(true);
	const auto ask = book.Say().ask;
	REQUIRE(ask);
	const Protocol::AltarBatch answer{ .last = true, .altars = { { .ref = ALTAR, .things = { { MASK, 1, 0, 9, 1 } } } }, .all = true, .ask = ask->ask, .session = 1, .stamp = 50, .handed = { { 0x11, 1 }, { 0x12, 2 }, { 0x13, 1 } } };
	Laid::Things toHand;
	int          failed = 0;
	const auto   note = [&](const auto&, const char*) { ++failed; };
	const auto   read = [&] {
        if (!AltarRules::HearWhole(book, answer, 1, [&](const auto& a_one) {
                if (a_one.base == 0x12) {
                    throw std::runtime_error("no such form");
                }
                toHand.push_back({ a_one.base, a_one.count });
            }, note)) {
            return;
        }
        throw std::runtime_error("a step after it"); };
	bool threw = false;
	try {
		read();
	} catch (const std::exception&) {
		threw = true;
	}
	CHECK(threw);
	CHECK(failed == 1);
	CHECK(book.Known().back().stamp == 50);  // told: it is not said again
	REQUIRE(toHand.size() == 2);             // BREAK: put by after the steps that threw, or lost with the one before it
	CHECK(toHand[1].base == 0x13);
	read();  // not for this world twice: nothing is handed back again
	CHECK(toHand.size() == 2);

	// Giving: the first is taken, the second throws, and the third is not taken now.
	toHand.push_back({ 0x14, 1 });
	const auto left = AltarRules::HandEach(toHand, [](const auto& a_one) {
		if (a_one.base == 0x13) {
			throw std::runtime_error("not now");
		}
		return a_one.base == 0x11;
	}, note);
	CHECK(failed == 2);
	REQUIRE(left.size() == 2);
	CHECK(left[0].base == 0x13);
	CHECK(left[1].base == 0x14);

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/Altars.cpp"));
	const auto heard = code.find("AltarRules::HearWhole(laid, a_batch, ourId");
	const auto rest = code.find("::Held::Heard(a_batch);");
	CHECK(heard != std::string::npos);
	CHECK(rest != std::string::npos);
	CHECK(heard < rest);
	CHECK(code.contains("AltarRules::HandEach(hand, "));
}

TEST("altar: the answer to a load's ask is not taken for the next load's")
{
	Laid book;
	Join(book);
	const Protocol::AltarBatch word{ .altars = { { .ref = ALTAR, .things = { { MASK, 1, 0, 9, 1 } } } } };
	book.LeaveSession(true);
	const auto first = book.Say().ask;
	REQUIRE(first);
	Protocol::AltarBatch answer{ .last = true, .altars = word.altars, .all = true, .ask = first->ask, .session = 1, .stamp = 50 };
	book.LeaveSession(true);  // the next load, and nothing asked yet
	CHECK(!book.Hear(word, 1));
	CHECK(!book.Hear(answer, 1));
	const auto second = book.Say().ask;
	REQUIRE(second);
	CHECK(!book.Say().ask);
	CHECK(!book.Hear(answer, 1));
	answer.ask = second->ask;
	CHECK(book.Hear(answer, 1));
	CHECK(!book.Hear(answer, 1));  // once
	CHECK(book.Hear(word, 1));
	CHECK(book.Known().back().stamp == 50);
	const auto before = book;
	book.LeaveSession(true);
	REQUIRE(book.Say().ask);
	book.Clear();  // a load begins: what comes now is of the world before
	CHECK(!book.Hear(word, 1));
	book.Restore(before);  // and it did not work
	book.LeaveSession(true);
	CHECK(!book.Hear(answer, 1));
	const auto third = book.Say().ask;
	REQUIRE(third);
	CHECK(third->ask > second->ask + 1);
	book.LeaveSession(false);
	answer.ask = third->ask;
	CHECK(!book.Hear(answer, 1));  // out of the session
	CHECK(!book.Say().ask);
}

TEST("altar: a session come back to is held as it was until its answer is whole")
{
	Laid book;
	Join(book, 1);
	book.Answered(40);
	Join(book, 2);
	book.LeaveSession(true);
	book.Begin(1);
	CHECK((book.Known() == std::vector<Protocol::AltarAsk::Known>{ { 2, 0 }, { 1, 40 } }));
}

TEST("altar: what the session hands over is checked before it is given")
{
	CHECK(AltarRules::Given(MASK, true, 2) == 2);
	CHECK(AltarRules::Given(MASK, true, 0xFFFFFFFF) == AltarRules::MOST_HANDED);
	CHECK(AltarRules::Given(MASK, false, 1) == 0);
	CHECK(AltarRules::Given(0, true, 1) == 0);
	CHECK(AltarRules::Given(0xFF000801, true, 1) == 0);
}

TEST("altar: a mask taken and lost to a load of a save from before the altar here had caught up is handed back, and once")
{
	Group group{ { 1, 0 } };
	auto& friends = group.games[1];
	group.Uses(0);
	group.Tells(0);
	group.ServerHears(0);
	group.ServerHears(0);
	group.GameHears(0);
	friends.down.pop_front();  // they were elsewhere
	group.GameHears(1);
	group.Saves(1);  // at the door: nothing lies there yet
	friends.bust.Settle(friends.book);
	CHECK(friends.bust.laid);
	group.Uses(1);
	group.Quiet();
	CHECK(friends.bust.ours == 1);
	CHECK(group.server.Find(ALTAR)->things.empty());
	group.Saves(1);
	for (int i = 0; i < 3; ++i) {  // the same save again and again
		group.Loads(1, 1);
		CHECK(friends.bust.ours == 0);
		group.Quiet();
		CHECK(friends.bust.ours == 1);
	}
	group.Loads(1, 2);  // and one from after the taking has it already
	group.Quiet();
	CHECK(friends.bust.ours == 1);
	CHECK(!group.games[0].bust.laid);
	CHECK(group.games[0].bust.ours == 0);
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
		Group     group{ { first, second } };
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
	Join(book);
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	book.Heard(ALTAR, 0, Mine(ONE));
	const auto after = [&] { bust.Run(book, {}, Who::kFriend); };  // theirs is empty: they lay one there, ours gives in turn
	after();
	CHECK(!bust.laid);
	const auto bytes = book.Save();
	Laid       read;
	REQUIRE(read.Load(bytes, [](std::uint32_t a_id) { return a_id; }));  // saved in between
	CHECK(read.Known() == book.Known());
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
	Join(book);
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	book.Heard(ALTAR, 0, Mine(ONE));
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

TEST("altar: after a load nothing is told or run until the session answered, and what it named before it names again or is gone")
{
	Laid book;
	Bust bust;
	Join(book);
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	book.Heard(ALTAR, 0, Mine(ONE));
	const auto save = book;
	book.LeaveSession(true);
	CHECK(book.Awaiting());
	CHECK((book.Known() == std::vector<Protocol::AltarAsk::Known>{ { 1, 1 } }));
	book.Took(OTHER_ALTAR, { MASK, 1 }, Who::kOurs);  // meanwhile
	book.Placed(OTHER_ALTAR, CELL);
	CHECK(!book.Tell(OTHER_ALTAR));
	CHECK((book.Known() == std::vector<Protocol::AltarAsk::Known>{ { 1, 1 } }));
	book.Heard(ALTAR, 0, {});  // on its way since before the load
	CHECK(!book.Owes(ALTAR));
	bust.Run(book, {}, Who::kFriend);
	CHECK(!book.Owes(ALTAR));
	CHECK(book.GivenUp(ALTAR).empty());
	book.Begin(1);
	book.Heard(ALTAR, 0, Mine(ONE), true);
	book.Answered(5);
	CHECK((book.Tell(OTHER_ALTAR) == Change{ ONE, {}, 0, CELL, 6 }));
	CHECK(bust.Settle(book) == 1);  // owed back by the friend's use
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kNobody, true }));

	auto gone = save;  // a friend has it since
	gone.LeaveSession(true);
	gone.Begin(1);
	gone.Heard(ALTAR, 0, {}, true);
	gone.Answered(5);
	gone.LeaveSession(true);  // and it is no more our player's in a later session
	gone.Begin(2);
	gone.Heard(ALTAR, 0, {}, true);
	gone.Answered(1);
	CHECK((gone.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kNobody, true }));

	auto other = save;  // another session never had it
	other.LeaveSession(true);
	other.Heard(ALTAR, 0, {});  // of the last session, and late
	other.Begin(2);
	other.Heard(ALTAR, 0, {}, true);
	other.Answered(1);
	CHECK((other.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kOurs, true }));
	CHECK((other.Known() == std::vector<Protocol::AltarAsk::Known>{ { 1, 1 }, { 2, 1 } }));
	for (std::uint64_t i = 3; i < 30; ++i) {
		other.Begin(i);
	}
	CHECK(other.Known().size() == Protocol::MAX_ALTAR_SESSIONS);
}

TEST("altar: out of a session, what our player laid and an altar will not take back is handed to them, named or not")
{
	Laid book;
	Bust bust;
	Join(book);
	bust.Run(book, ONE, Who::kOurs);
	(void)book.Tell(ALTAR);
	book.Heard(ALTAR, 0, Mine(ONE));
	book.Gave(ALTAR, { MASK, 1 }, Who::kFriend);
	book.LeaveSession(false);
	for (int i = 0; i < Laid::MOST_TRIES; ++i) {
		CHECK(book.Owes(ALTAR).has_value());
		book.Tried(ALTAR);
	}
	auto asked = book;
	asked.LeaveSession(true);
	CHECK(asked.GivenUp(ALTAR).empty());  // the session may have it: not before it answered
	asked.Begin(1);
	asked.Heard(ALTAR, 0, Mine(ONE), true);
	asked.Answered(1);
	CHECK(asked.GivenUp(ALTAR).empty());
	CHECK(book.GivenUp(ALTAR) == ONE);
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
	Join(book);
	book.Placed(ALTAR, CELL);
	book.Took(ALTAR, { MASK, 1 }, Who::kOurs);
	(void)book.Tell(ALTAR);
	CHECK(book.Unsaid().empty());
	book.Heard(ALTAR, 0, {});
	book.Heard(OTHER_ALTAR, 0, Theirs(ONE));
	book.LeaveSession(false);
	CHECK(!book.Owes(ALTAR));
	CHECK(!book.Owes(OTHER_ALTAR));
	CHECK(book.Here(ALTAR) == ONE);
	book.LeaveSession(true);
	book.Begin(2);
	CHECK((book.Unsaid() == std::vector<std::uint32_t>{ ALTAR }));  // for the next session's record
	CHECK(book.Size() == 1);
	CHECK((book.Gave(ALTAR, { MASK, 1 }, Who::kNobody) == Gives{ Goes::kOurs, true }));
	book.Answered(0);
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
	Protocol::Altar Lays(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things) { return { .ref = a_ref, .things = std::move(a_things), .cell = CELL, .stamp = 1 }; }
	Protocol::Altar Takes(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things) { return { .ref = a_ref, .cell = CELL, .stamp = 1, .took = std::move(a_things) }; }
	Protocol::Altar At(std::uint32_t a_stamp, Protocol::Altar a_said)
	{
		a_said.stamp = a_stamp;
		return a_said;
	}
}

TEST("altar book: what lies on each altar is made of what each player laid and took, and each thing is whose laid it first")
{
	AltarBook book{ 2 };
	CHECK(book.Report(Lays(ALTAR, { { MASK, 1 } }), 1, CELL) == AltarBook::Take::kNews);
	CHECK(book.Report(Lays(ALTAR, { { MASK, 1 } }), 2, CELL) == AltarBook::Take::kSame);
	REQUIRE(book.Find(ALTAR));
	CHECK(book.Find(ALTAR)->playerId == 1);
	CHECK(book.Fill(At(0, Lays(ALTAR, { { GEM, 1 } })), 1) == AltarBook::Take::kSame);  // a record says nothing against a word
	CHECK(book.Report(Lays(ALTAR, { { GEM, 1 } }), 2, CELL) == AltarBook::Take::kNews);
	CHECK((book.Find(ALTAR)->things == std::vector<Protocol::AltarThing>{ { MASK, 1, 0, 1, 1 }, { GEM, 1, 0, 2, 1 } }));
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1 } }), 2, CELL) == AltarBook::Take::kSame);  // theirs is not the one that is counted
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1, 0, 1, 9 } }), 2, CELL) == AltarBook::Take::kSame);  // nor is another of the first player's
	CHECK(book.Find(ALTAR)->things.size() == 2);
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1, 0, 1, 1 } }), 2, CELL) == AltarBook::Take::kNews);
	CHECK(book.Report(Takes(ALTAR, { { GEM, 5, 0, 0, 1 } }), 2, CELL) == AltarBook::Take::kNews);
	CHECK(book.Find(ALTAR)->things.empty());  // emptied is not never used
	CHECK(book.Report(Takes(OTHER_ALTAR, { { MASK, 1 } }), 1, CELL) == AltarBook::Take::kSame);
	CHECK(!book.Find(OTHER_ALTAR));
	CHECK(book.Fill(At(0, Lays(OTHER_ALTAR, { { MASK, 1 } })), 1) == AltarBook::Take::kNews);
	CHECK(book.Report(Lays(0xA3, { { MASK, 1 } }), 1, CELL) == AltarBook::Take::kFull);
	CHECK(book.Report(Lays(ALTAR, { { MASK, 1 } }), 1, CELL) == AltarBook::Take::kNews);  // a full book still hears of its own
	CHECK(book.All().size() == 2);
	book.Clear();
	CHECK(book.Size() == 0);
}

TEST("altar book: no word names the player, a thing made as a game ran, or no place, and none takes from where its player is not")
{
	AltarBook  book;
	const auto refused = [&](Protocol::Altar a_said) { return book.Report(a_said, 1, CELL) == AltarBook::Take::kRefused && book.Fill(At(0, a_said), 1) == AltarBook::Take::kRefused; };
	for (const std::uint32_t bad : { 0x14u, 0xFF000801u }) {
		CHECK(refused(Lays(bad, { { MASK, 1 } })));
		CHECK(refused(Lays(ALTAR, { { bad, 1 } })));
		CHECK(refused(Lays(ALTAR, { { MASK, 1, bad } })));
		CHECK(refused(Takes(ALTAR, { { MASK, 1, bad } })));
		CHECK(refused({ .ref = ALTAR, .via = bad, .things = { { MASK, 1 } }, .cell = CELL, .stamp = 1 }));
		CHECK(refused({ .ref = ALTAR, .things = { { MASK, 1 } }, .cell = bad, .stamp = 1 }));
	}
	CHECK(refused(Lays(0, { { MASK, 1 } })));
	CHECK(refused({ .ref = ALTAR, .things = { { MASK, 1 } }, .stamp = 1 }));
	CHECK(book.Report(At(0, Lays(ALTAR, { { MASK, 1 } })), 1, CELL) == AltarBook::Take::kRefused);  // a change has a number
	CHECK(book.Fill(Lays(ALTAR, { { MASK, 1 } }), 1) == AltarBook::Take::kRefused);
	REQUIRE(book.Report(Lays(ALTAR, { { MASK, 1 } }), 1, 0) == AltarBook::Take::kNews);  // laying asks for no place
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1, 0, 1, 1 } }), 2, 0) == AltarBook::Take::kElsewhere);
	CHECK(book.Report({ .ref = ALTAR, .cell = CELL + 1, .stamp = 1, .took = { { MASK, 1, 0, 1, 1 } } }, 2, CELL + 1) == AltarBook::Take::kElsewhere);  // the first word's place counts
	CHECK(book.Find(ALTAR)->things.size() == 1);
	auto both = Takes(ALTAR, { { MASK, 1, 0, 1, 1 } });
	both.things = { { GEM, 1 } };
	CHECK(book.Report(both, 2, 0) == AltarBook::Take::kNews);  // what they laid counts, what they took does not
	CHECK(book.Find(ALTAR)->things.size() == 2);
	CHECK(book.Report(Takes(ALTAR, { { MASK, 1, 0, 1, 1 } }), 2, CELL) == AltarBook::Take::kNews);
}

TEST("altar book: a world older than its player's changes: what they laid after it is off, what they took after it is handed to them")
{
	using Things = std::vector<Protocol::AltarThing>;
	const auto holds = [](std::uint32_t a_stamp) { return std::vector<Protocol::AltarAsk::Known>{ { 77, 900 }, { 1, a_stamp } }; };
	AltarBook book;
	book.Report(At(1, Lays(ALTAR, { { MASK, 1 } })), 1, CELL);
	auto said = book.Since(1, holds(1));
	CHECK((said.stamp == 1 + AltarBook::GAP && said.handed.empty() && said.changed.empty()));  // all of it is held

	book.Report(At(1, Takes(ALTAR, { { MASK, 1, 0, 1, 1 } })), 2, CELL);
	said = book.Since(2, holds(0));
	CHECK((said.handed == Things{ { MASK, 1 } }));
	CHECK(said.changed.empty());
	CHECK(book.Find(ALTAR)->things.empty());
	CHECK((book.Since(2, {}).handed == Things{ { MASK, 1 } }));  // the same save again, or one of another session
	CHECK(book.Since(2, holds(1)).handed.empty());               // one from after the taking
	CHECK(book.Since(2, holds(said.stamp)).handed.empty());      // or from after it was handed over
	CHECK(book.Since(1, holds(0)).handed.empty());               // it was theirs to lay, and is in their bag again

	// Laid by the player who loads: off, once, and nobody else's is.
	AltarBook laid;
	laid.Report(At(5, Lays(ALTAR, { { MASK, 1 } })), 1, CELL);
	laid.Report(At(1, Lays(ALTAR, { { GEM, 1 } })), 2, CELL);
	said = laid.Since(1, holds(4));
	CHECK(said.handed.empty());
	CHECK((said.changed == std::vector<std::uint32_t>{ ALTAR }));
	CHECK((laid.Find(ALTAR)->things == Things{ { GEM, 1, 0, 2, 1 } }));
	CHECK((laid.Since(1, holds(5)).handed == Things{ { MASK, 1 } }));  // a save from when it lay there: it does no more
	CHECK(laid.Since(1, holds(said.stamp)).handed.empty());            // and one from after the older was loaded has it in the bag

	// Laid and taken back by the same player: in the bag of the save before both, on the altar of the one between.
	AltarBook own;
	own.Report(At(5, Lays(ALTAR, { { MASK, 1 } })), 1, CELL);
	own.Report(At(6, Takes(ALTAR, { { MASK, 1, 0, 0, 5 } })), 1, CELL);
	CHECK(own.Since(1, holds(4)).handed.empty());
	CHECK((own.Since(1, holds(5)).handed == Things{ { MASK, 1 } }));

	// A save may hold numbers that were never told: it is no save from after the answer to an older one's.
	AltarBook untold;
	untold.Report(At(2, Lays(ALTAR, { { MASK, 1 } })), 1, CELL);
	(void)untold.Since(1, holds(0));
	CHECK((untold.Since(1, holds(3)).handed == Things{ { MASK, 1 } }));
	CHECK(untold.Since(1, holds(0xFFFFFFFF)).stamp == AltarBook::MAX_STAMP);

	const auto before = own.Session();
	own.Clear();
	CHECK(own.Session() != before);
	CHECK(own.Since(1, holds(5)).handed.empty());
	book.Clear();  // nobody is handed what they took in another world
	CHECK(book.Since(2, {}).handed.empty());
	for (std::uint32_t i = 0; i < AltarBook::MAX_CHANGES + 9; ++i) {
		own.Report(At(2 * i + 100, Lays(ALTAR, { { MASK, 1 } })), 1, CELL);
		own.Report(At(1, Takes(ALTAR, { { MASK, 1, 0, 1, 2 * i + 100 } })), 2, CELL);
	}
	CHECK((own.Since(2, {}).handed == Things{ { MASK, static_cast<std::uint32_t>(AltarBook::MAX_CHANGES) } }));
}

TEST("altar words: batches hold every altar, the last says so, and none at all is still an answer")
{
	std::vector<Protocol::Altar> altars;
	for (std::uint32_t i = 0; i < Protocol::MAX_ALTAR_BATCH + 1; ++i) {
		altars.push_back({ .ref = 0x100 + i, .via = i, .playerId = 3, .things = { { MASK, 2, 7, 4, 5 } } });
	}
	const Protocol::AltarBatch answer{ .ask = 4, .session = 1ull << 40, .stamp = 6, .handed = { { MASK, 3 } } };
	const auto packets = Protocol::AltarBatches(altars, Protocol::MessageType::kRemoteAltars, false, &answer);
	REQUIRE(packets.size() == 2);
	const auto first = Protocol::DecodeAltarBatch(packets[0]);
	const auto second = Protocol::DecodeAltarBatch(packets[1]);
	REQUIRE(first && second);
	CHECK(first->all);
	CHECK(!first->last);
	CHECK((second->all && second->last));
	CHECK((first->ask == 4 && first->session == 1ull << 40 && first->handed.empty()));
	CHECK((second->ask == 4 && second->session == 1ull << 40 && second->stamp == 6 && second->handed == answer.handed));
	CHECK(first->altars.size() + second->altars.size() == altars.size());
	CHECK(second->altars.back() == altars.back());
	const auto none = Protocol::AltarBatches({}, Protocol::MessageType::kRemoteAltars, false, &answer);
	REQUIRE(none.size() == 1);
	CHECK(MUST(Protocol::DecodeAltarBatch(none[0])).last);
	CHECK(Protocol::AltarBatches({}, Protocol::MessageType::kAltars).empty());
	const auto news = Protocol::AltarBatches(altars, Protocol::MessageType::kRemoteAltars);
	CHECK(!MUST(Protocol::DecodeAltarBatch(news[0])).all);
	const auto said = [](Protocol::Altar a_altar, bool a_record = false) {
		a_altar.ref = ALTAR;
		a_altar.cell = 5;
		a_altar.stamp = a_record ? 0 : 1;
		return Protocol::DecodeAltarBatch(Protocol::AltarBatches({ a_altar }, Protocol::MessageType::kAltars, a_record).front()).has_value();
	};
	CHECK(said({ .things = { { MASK, 1 } }, .took = { { GEM, 1 } } }));
	CHECK(said({ .things = { { MASK, 1 } } }, true));
	CHECK(!said({}));  // no change
	CHECK(!said({ .things = { { MASK, 1 } }, .took = { { MASK, 1 } } }));
	CHECK(!said({ .took = { { MASK, 1 } } }, true));  // the host's record takes nothing off
	for (const bool record : { false, true }) {  // a change has a number, and the record none
		const Protocol::Altar wrong{ .ref = ALTAR, .things = { { MASK, 1 } }, .cell = 5, .stamp = record ? 1u : 0u };
		CHECK(!Protocol::DecodeAltarBatch(Protocol::AltarBatches({ wrong }, Protocol::MessageType::kAltars, record).front()));
	}
	auto cut = packets[1];
	cut.pop_back();
	CHECK(!Protocol::DecodeAltarBatch(cut));
}

namespace
{
	using MT = Protocol::MessageType;

	std::vector<std::uint8_t> Say(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things, bool a_record = false)
	{
		return Protocol::AltarBatches({ { .ref = a_ref, .things = std::move(a_things), .cell = CELL, .stamp = a_record ? 0u : 1u } }, MT::kAltars, a_record).front();
	}
	std::vector<std::uint8_t> SayTook(std::uint32_t a_ref, std::vector<Protocol::AltarThing> a_things)
	{
		return Protocol::AltarBatches({ { .ref = a_ref, .cell = CELL, .stamp = 1, .took = std::move(a_things) } }, MT::kAltars).front();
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

	const std::vector<Protocol::Altar> said{ { .ref = 0x01000800, .via = 0x01000801, .things = { { 0x01000802, 1, 0x01000803 } }, .cell = 0x01000804, .stamp = 1, .took = { { 0x01000805, 1, 0x01000806 } } }, { .ref = 0x123, .things = { { 0x456, 1 }, { 0x03000D11, 1 } }, .cell = 5, .stamp = 2 } };
	const auto out = FormTranslate::Translate(guestEdge, Way::kToSession, Protocol::AltarBatches(said, MT::kAltars).front());
	REQUIRE(out.kind == Kind::kChanged);
	const auto told = MUST(Protocol::DecodeAltarBatch(out.packet));
	REQUIRE(told.altars.size() == 2);
	CHECK(told.altars[0].ref == 0x02000800);
	CHECK(told.altars[0].via == 0x02000801);
	CHECK(told.altars[0].cell == 0x02000804);
	CHECK((told.altars[0].took == std::vector<Protocol::AltarThing>{ { 0x02000805, 1, 0x02000806 } }));
	CHECK((told.altars[0].things == std::vector<Protocol::AltarThing>{ { 0x02000802, 1, 0x02000803 } }));

	const Protocol::AltarBatch answer{ .handed = { told.altars[1].things[1], { 0x456, 1 } } };
	const auto at = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches(told.altars, MT::kRemoteAltars, false, &answer).front());
	REQUIRE(at.kind == Kind::kChanged);
	CHECK(MUST(Protocol::DecodeAltarBatch(at.packet)).altars.size() == 1);
	CHECK((MUST(Protocol::DecodeAltarBatch(at.packet)).handed == std::vector<Protocol::AltarThing>{ { 0x456, 1 } }));
	const auto extra = FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches({ told.altars[1] }, MT::kRemoteAltars, false, &answer).front());
	REQUIRE(extra.kind == Kind::kChanged);
	CHECK(MUST(Protocol::DecodeAltarBatch(extra.packet)).last);
	CHECK(FormTranslate::Translate(hostEdge, Way::kToLocal, Protocol::AltarBatches({ told.altars[1] }, MT::kRemoteAltars).front()).kind == Kind::kDrop);
}

TEST("server: what lies on an altar goes to everyone, who said it too, and one that asks hears all of it, their own too")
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
	CHECK((news[0].altars[0].things == std::vector<Protocol::AltarThing>{ { MASK, 1, 0, ada->playerId, 1 } }));
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(1)).size() == 1);

	f.fake->Deliver(2, Say(ALTAR, { { MASK, 1 } }));  // one lies there already: Bo hears whose, and nobody else anything
	f.fake->Deliver(2, Say(OTHER_ALTAR, { { MASK, 1 } }, true));  // a record of one who does not host
	REQUIRE(f.fake->Settle());
	CHECK(Heard(f.fake->Take(1)).empty());
	const auto whose = Heard(f.fake->Take(2));
	REQUIRE(whose.size() == 1);
	CHECK(whose[0].altars[0].things == news[0].altars[0].things);

	f.fake->Deliver(2, Protocol::Encode(Protocol::AltarAsk{ 3, {} }));
	REQUIRE(f.fake->Settle());
	auto again = Heard(f.fake->Take(2));
	REQUIRE(again.size() == 1);
	CHECK(again[0].last);
	CHECK(again[0].ask == 3);
	const auto session = again[0].session;
	CHECK(session != 0);
	f.fake->Deliver(1, Protocol::Encode(Protocol::AltarAsk{ 4, { { session, 1 } } }));
	REQUIRE(f.fake->Settle());
	again = Heard(f.fake->Take(1));
	REQUIRE(again.size() == 1);
	REQUIRE(again[0].altars.size() == 1);
	CHECK(again[0].altars[0].playerId == ada->playerId);

	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::AltarAsk{ 5, {} }));  // a world from before they laid it
	REQUIRE(f.fake->Settle());
	again = Heard(f.fake->Take(1));
	REQUIRE(again.size() == 1);
	CHECK(again[0].altars.at(0).things.empty());
	CHECK(again[0].handed.empty());
	const auto off = Heard(f.fake->Take(2));  // the others hear so
	REQUIRE(off.size() == 1);
	CHECK(!off[0].all);
	CHECK(off[0].altars.at(0).things.empty());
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
	f.fake->Deliver(2, SayTook(ALTAR, { { MASK, 1, 0, 1, 1 } }));  // nobody knows where Bo is
	REQUIRE(f.fake->Settle());
	CHECK(left(2) == 1);
	CHECK(left(1) == -1);
	f.fake->Deliver(2, StandsIn(CELL + 1, 1));
	f.fake->Deliver(2, SayTook(ALTAR, { { MASK, 1, 0, 1, 1 } }));
	REQUIRE(f.fake->Settle());
	CHECK(left(2) == 1);
	f.fake->Deliver(2, StandsIn(CELL, 2));
	f.fake->Deliver(2, SayTook(ALTAR, { { MASK, 1, 0, 1, 1 } }));
	REQUIRE(f.fake->Settle());
	CHECK(left(2) == 0);
	CHECK(left(1) == 0);
}

TEST("server: how a thing stands that every world has its own item for is taken after a use of it, wherever its user is by then")
{
	const auto stands = [](std::uint32_t a_ref) {
		return Protocol::AltarBatches({ { .ref = a_ref, .things = { { MASK, 1 } }, .cell = CELL, .each = true } }, Protocol::MessageType::kAltars).front();
	};
	Fixture f;
	REQUIRE(f.Join(1, Fixture::MakeHello("Ada")));
	REQUIRE(f.Join(2, Fixture::MakeHello("Bo")));
	REQUIRE(f.fake->Settle());
	const auto heard = [&] {
		REQUIRE(f.fake->Settle());
		return Heard(f.fake->Take(1)).size();
	};
	(void)heard();
	f.fake->Deliver(2, StandsIn(CELL, 1));
	f.fake->Deliver(2, stands(ALTAR));
	CHECK(heard() == 0);
	f.fake->Deliver(2, Protocol::Encode(Protocol::Activation{ .refId = ALTAR, .seq = 1 }));
	f.fake->Deliver(2, StandsIn(CELL + 1, 2));  // away right after
	f.fake->Deliver(2, stands(ALTAR + 1));      // not the one used
	CHECK(heard() == 0);
	f.fake->Deliver(2, stands(ALTAR));
	CHECK(heard() == 1);
	// However many of these are said, a word on an altar has its own allowance.
	for (std::uint32_t i = 0; i < 200; ++i) {
		f.fake->Deliver(2, stands(ALTAR + 100 + i));
	}
	CHECK(heard() == 0);
	f.fake->Deliver(2, Say(ALTAR + 2, { { MASK, 1 } }));
	CHECK(heard() == 1);
}

TEST("altar rules: a thing due to our player waits while it is not in memory, and is handed over once it is")
{
	CHECK(AltarRules::HandingOf(false, false) == AltarRules::Handing::kWait);
	CHECK(AltarRules::HandingOf(false, true) == AltarRules::Handing::kDrop);  // made as a game ran
	CHECK(AltarRules::HandingOf(true, false) == AltarRules::Handing::kHand);
	CHECK(AltarRules::HandingOf(true, true) == AltarRules::Handing::kHand);

	// As Altars.cpp has it: each tick what waited is tried again, and what was handed is not.
	AltarRules::Laid::Things due{ { 0x10, 1 }, { 0x20, 1 }, { 0xFF000030, 1 } };
	bool                     here = false;
	std::vector<std::uint32_t> handed;
	for (int tick = 0; tick < 4; ++tick) {
		here = tick >= 2;
		due = AltarRules::HandEach(due, [&](const auto& a_one) {
			const auto handing = AltarRules::HandingOf(a_one.base == 0x10 || (a_one.base == 0x20 && here), a_one.base >> 24 == 0xFF);
			if (handing == AltarRules::Handing::kHand) {
				handed.push_back(a_one.base);
			}
			return handing != AltarRules::Handing::kWait;
		}, [](const auto&, const char*) {});
		CHECK(due.size() == (here ? 0u : 1u));
	}
	CHECK((handed == std::vector<std::uint32_t>{ 0x10, 0x20 }));
}
