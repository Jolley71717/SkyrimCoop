#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "SideBook.h"
#include "game/QuestAudit.h"
#include "game/QuestRules.h"
#include "game/SideRows.h"
#include "game/SideScripts.h"
#include "game/StoryLives.h"

#include <algorithm>
#include <chrono>
#include <set>
#include <string>
#include <vector>

// One side for the group (docs/DESIGN.md): the messages, the server's book (common/SideBook.h) and its handling, and each
// game's part (src/game/SideRows.h, src/game/SideScripts.h). What reads the quests (src/game/QuestSync.cpp) runs in a game only.

namespace
{
	using MT = Protocol::MessageType;
	using Protocol::GroupSide;
	using Protocol::OwnSides;
	using Protocol::QuestBatch;
	using Protocol::QuestEntry;
	using Protocol::SideMark;
	using Protocol::SideRows;
	using Protocol::Sides;
	using SideRules::SideBook;
	using SideRules::SideWatch;
	using namespace std::chrono_literals;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	// the civil war's quests, by their own ids
	constexpr std::uint32_t LEGION_OATH = 0x000D517A;   // CW01A
	constexpr std::uint32_t STORM_OATH = 0x000E2D29;    // CW01B
	constexpr std::uint32_t LEGION_CROWN = 0x0002D75C;  // CW02A
	constexpr std::uint32_t STORM_CROWN = 0x0002610B;   // CW02B
	constexpr std::uint32_t WAR = 0x00019E53;           // CW
	constexpr std::uint32_t OTHER = 0x0001CEF6;         // no part of it

	constexpr std::uint8_t NONE = Protocol::kNoSide;
	constexpr std::uint8_t LEGION = Protocol::kSideA;
	constexpr std::uint8_t STORM = Protocol::kSideB;

	const std::vector<SideMark>& War()
	{
		static const auto marks = SideRules::MarksOf({ { "CW01A", LEGION_OATH }, { "CW01B", STORM_OATH }, { "CW02A", LEGION_CROWN }, { "CW02B", STORM_CROWN }, { "CW", WAR } });
		return marks;
	}

	OwnSides Own(std::uint32_t a_turn, bool a_base, std::uint8_t a_side)
	{
		OwnSides out{ a_turn, a_base, {} };
		if (a_side != NONE) {
			out.sides.push_back({ 0, a_side });
		}
		return out;
	}

	// A game's world: the stages it has done.
	struct World
	{
		std::set<std::pair<std::uint32_t, std::uint16_t>> done;
		SideWatch                                         watch;
		std::chrono::steady_clock::time_point             now{ 100s };

		std::optional<OwnSides> Step()
		{
			return watch.Step([&](std::uint32_t a_quest, std::uint16_t a_stage) { return done.contains({ a_quest, a_stage }); }, now);
		}
	};

	// A session without a network: the book and the games of the players, 1 the host.
	struct Session
	{
		SideBook                       book;
		std::map<std::uint32_t, World> games;
		std::set<std::pair<std::uint32_t, std::uint16_t>> said;  // the session's stages, as the server keeps them

		void Pass(std::uint32_t a_player)
		{
			auto& game = games.at(a_player);
			while (const auto own = game.Step()) {
				bool changed = book.Say(a_player, *own, a_player == 1, false, [&](const SideMark& a_m) { return said.contains({ a_m.questId, a_m.stage }); });
				for (const auto& mark : game.watch.Proof()) {
					changed = book.Commit(a_player, mark.questId, mark.stage, a_player == 1) || changed;  // reported right behind the word
				}
				if (changed) {
					for (auto& [id, other] : games) {
						Tell(id);
					}
				} else {
					Tell(a_player);
				}
			}
		}
		void Tell(std::uint32_t a_player)
		{
			if (const auto word = book.For(a_player)) {
				last[a_player] = games.at(a_player).watch.Heard(*word, games.at(a_player).now);
			}
		}
		void Join(std::uint32_t a_player, std::set<std::pair<std::uint32_t, std::uint16_t>> a_done = {})
		{
			auto& game = games[a_player];
			game.done = std::move(a_done);
			if (a_player == 1) {
				book.Rows({ true, War() });
			}
			game.watch.Rows({ true, book.Marks() });
			Pass(a_player);
			Report(a_player);
		}
		void Report(std::uint32_t a_player)
		{
			for (const auto& one : games.at(a_player).done) {
				if (Takes(a_player, one.first)) {
					said.insert(one);
				}
			}
		}
		void Do(std::uint32_t a_player, std::uint32_t a_quest, std::uint16_t a_stage)
		{
			games.at(a_player).done.insert({ a_quest, a_stage });
			Pass(a_player);
			Report(a_player);
		}
		void HostLoads(std::set<std::pair<std::uint32_t, std::uint16_t>> a_done)
		{
			games.at(1).done = std::move(a_done);
			book.NewWorld();
			said.clear();
			for (auto& [id, game] : games) {
				game.watch.NewWorld();
			}
			for (auto& [id, game] : games) {
				Pass(id);
				Report(id);
			}
		}
		[[nodiscard]] bool Apart(std::uint32_t a_player) { return games.at(a_player).watch.Apart(WAR); }
		[[nodiscard]] bool Takes(std::uint32_t a_player, std::uint32_t a_quest) const { return book.Judge(a_player, a_quest) == SideBook::Word::kTaken; }

		std::map<std::uint32_t, SideWatch::News> last;
	};

	Fixture& Hosted(Fixture& a_f)
	{
		a_f.fake->SetLocal(1);
		REQUIRE(a_f.Join(1, Fixture::MakeHello("ada", 77)));
		REQUIRE(a_f.Join(2, Fixture::MakeHello("ben", 78)));
		REQUIRE(a_f.Join(3, Fixture::MakeHello("cat", 79)));
		return a_f;
	}

	std::vector<std::uint8_t> Stage(std::uint32_t a_quest, std::uint16_t a_stage, MT a_type = MT::kQuests)
	{
		return Protocol::Batches({ QuestEntry{ a_quest, QuestEntry::kStage, a_stage, 0 } }, a_type).front();
	}

	std::vector<std::uint8_t> Start(std::uint32_t a_quest, std::uint32_t a_run)
	{
		Protocol::QuestRun run;
		run.questId = a_quest;
		run.run = a_run;
		run.flags = Protocol::QuestRun::kFilled;
		return Protocol::Encode(run, MT::kFriendRun);
	}
	std::optional<std::uint8_t> AnswerTo(Fixture& a_f, PeerId a_peer)
	{
		const auto packet = a_f.fake->WaitFor(a_peer, Type(MT::kFriendRunAnswer));
		const auto answer = packet ? Protocol::DecodeFriendRunAnswer(*packet) : std::nullopt;
		return answer ? std::optional{ answer->answer } : std::nullopt;
	}

	std::optional<Sides> SidesTo(Fixture& a_f, PeerId a_peer)
	{
		const auto packet = a_f.fake->WaitFor(a_peer, Type(MT::kSides));
		return packet ? Protocol::DecodeSides(*packet) : std::nullopt;
	}
}

TEST("sides: the messages go over the wire whole, and nothing out of bounds is read")
{
	static_assert(Type(MT::kSideRows) == 250 && Type(MT::kOwnSides) == 251 && Type(MT::kSides) == 252 && Type(MT::kSideAsk) == 253);
	const SideRows rows{ true, { { 0, SideMark::kCommitA, 200, LEGION_OATH }, { 31, SideMark::kPart, 0, WAR } } };
	auto           packet = Protocol::Encode(rows);
	CHECK(Protocol::DecodeSideRows(packet) == rows);
	packet.push_back(0);
	CHECK(!Protocol::DecodeSideRows(packet));
	CHECK((Protocol::DecodeSideRows(Protocol::Encode(SideRows{ true, {} })) == SideRows{ true, {} }));
	CHECK(!Protocol::DecodeSideRows(Protocol::Encode(SideRows{ false, {} })));
	CHECK(!Protocol::DecodeSideRows(Protocol::Encode(SideRows{ true, { { 32, 0, 0, WAR } } })));
	CHECK(!Protocol::DecodeSideRows(Protocol::Encode(SideRows{ true, { { 0, SideMark::kKinds, 0, WAR } } })));
	CHECK(!Protocol::DecodeSideRows(Protocol::Encode(SideRows{ true, { { 0, 0, 0, 0 } } })));
	const std::vector<SideMark> many(Protocol::MAX_SIDE_MARKS + 1, SideMark{ 0, 0, 0, WAR });
	const auto                  batches = Protocol::SideRowBatches(many);
	REQUIRE(batches.size() == 2);
	CHECK(Protocol::DecodeSideRows(batches[0])->first);
	CHECK(!Protocol::DecodeSideRows(batches[1])->first);

	const OwnSides own{ 7, true, { { 0, LEGION }, { 2, Protocol::kBothSides } } };
	CHECK(Protocol::DecodeOwnSides(Protocol::Encode(own)) == own);
	CHECK(!Protocol::DecodeOwnSides(Protocol::Encode(OwnSides{ 7, true, { { 2, LEGION }, { 0, LEGION } } })));
	CHECK(!Protocol::DecodeOwnSides(Protocol::Encode(OwnSides{ 7, true, { { 0, 4 } } })));
	const Sides group{ 7, { { 0, STORM, true, 2, true }, { 1, NONE, true, 0 }, { 2, LEGION, false, 0, true }, { 3, LEGION, false, 1 } } };
	CHECK(Protocol::DecodeSides(Protocol::Encode(group)) == group);
	auto flags = Protocol::Encode(Sides{ 7, { { 0, LEGION, false, 0 } } });
	flags[flags.size() - 5] = 4;  // apart, split, and nothing else
	CHECK(!Protocol::DecodeSides(flags));
	CHECK(!Protocol::DecodeSides(Protocol::Encode(Sides{ 7, { { 0, 4, false, 0 } } })));
	const Protocol::SideAsk ask{ 2, 0, true };
	CHECK(Protocol::DecodeSideAsk(Protocol::Encode(ask)) == ask);
	CHECK(!Protocol::DecodeSideAsk(Protocol::Encode(Protocol::SideAsk{ 2, 32, false })));

	CHECK(FormTranslate::CarriesForms(MT::kSideRows));
	CHECK(!FormTranslate::CarriesForms(MT::kOwnSides));
}

TEST("sides: a world's side is read from its own stages, the crown handed over among them")
{
	std::set<std::pair<std::uint32_t, std::uint16_t>> done;
	const auto side = [&] { return SideRules::OwnSide(War(), 0, [&](std::uint32_t a_q, std::uint16_t a_s) { return done.contains({ a_q, a_s }); }); };
	CHECK(side() == NONE);
	done = { { LEGION_OATH, 160 } };
	CHECK(side() == NONE);
	done = { { LEGION_OATH, 200 } };
	CHECK(side() == LEGION);
	done.insert({ LEGION_CROWN, 220 });
	CHECK(side() == STORM);
	done.insert({ STORM_CROWN, 220 });  // and back
	CHECK(side() == LEGION);
	done = { { STORM_OATH, 200 }, { STORM_CROWN, 220 } };
	CHECK(side() == LEGION);
	done = { { STORM_OATH, 200 }, { LEGION_OATH, 200 } };  // both, from before there was a rule
	CHECK(side() == Protocol::kBothSides);
}

TEST("sides: the first oath the server hears is the group's, and everyone goes with it")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Join(3);
	CHECK(s.book.Of(0).side == NONE);
	CHECK(s.Takes(2, WAR));
	s.Do(2, LEGION_OATH, 200);
	CHECK(s.book.Of(0).side == LEGION);
	CHECK(s.book.Of(0).by == 2);
	for (const auto id : { 1u, 2u, 3u }) {
		CHECK(!s.Apart(id));
		CHECK(s.Takes(id, WAR));
		CHECK(s.last[id].chosen.size() == 1);  // each is told
		CHECK(s.last[id].sworn.empty());
	}
	s.Do(3, LEGION_OATH, 200);  // the session's word made in the others' games
	CHECK(s.last[3].sworn.empty());  // which they were told of already
	s.Do(1, LEGION_OATH, 200);
	CHECK(s.book.Of(0).side == LEGION);
	CHECK(!s.Apart(1) && !s.Apart(2) && !s.Apart(3));
}

TEST("sides: a tie: the second oath is not the group's, its player keeps what they swore and the story is their own")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Join(3);
	// both in the same moment: the second had not heard of the first
	s.games.at(3).done.insert({ STORM_OATH, 200 });
	s.Do(2, LEGION_OATH, 200);
	CHECK(s.book.Of(0).side == LEGION);
	s.Pass(3);
	CHECK(s.book.Of(0).side == LEGION);
	CHECK(s.book.Judge(3, STORM_OATH) == SideBook::Word::kRefused);
	CHECK(s.book.Judge(3, WAR) == SideBook::Word::kRefused);  // by the side, not by a stage
	CHECK(s.Takes(3, OTHER));                                   // everything else goes on together
	CHECK(s.Apart(3));
	CHECK(s.games.at(3).watch.Apart(STORM_CROWN));
	CHECK(!s.games.at(3).watch.Apart(OTHER));
	CHECK(s.last[3].apart.size() == 1);
	CHECK(!s.Apart(1) && !s.Apart(2));
	s.Tell(3);
	CHECK(s.last[3].apart.empty());  // told once
	CHECK(!s.book.Commit(3, STORM_OATH, 200, false));  // nor does its stage, reported again, move anything
	s.Do(3, STORM_CROWN, 180);
	CHECK(s.last[3].apart.empty());
}

TEST("sides: between an oath and the server's answer a game makes nothing of the story, and does not take an old answer for it")
{
	Session s;
	s.Join(1);
	s.Join(2);
	auto& game = s.games.at(2);
	const auto old = s.book.For(2);
	game.done.insert({ STORM_OATH, 200 });
	const auto said = game.Step();
	REQUIRE(said);
	CHECK(!said->base);
	CHECK(game.watch.Waits(WAR));
	CHECK(!game.watch.Waits(OTHER));
	(void)game.watch.Heard(*old, game.now);
	CHECK(game.watch.Waits(WAR));
	CHECK(!game.Step());
	game.now += SideWatch::SAY_AGAIN;  // the word was lost past the budget
	const auto again = game.Step();
	REQUIRE(again);
	CHECK(!again->base);
	CHECK(again->turn == said->turn + 1);
	(void)s.book.Say(2, *again, false);
	CHECK(!s.book.For(2));  // no answer before the oath's stage is there too
	CHECK(s.book.Judge(2, WAR) == SideBook::Word::kWait);
	REQUIRE(game.watch.Proof().size() == 1);
	CHECK((game.watch.Proof()[0] == SideMark{ 0, SideMark::kCommitB, 200, STORM_OATH }));
	CHECK(s.book.Commit(2, STORM_OATH, 200, false));
	(void)game.watch.Heard(*s.book.For(2), game.now);
	CHECK(!game.watch.Waits(WAR));
	CHECK(s.book.Of(0).side == STORM);
}

TEST("sides: the host's own oath in a tie: its world is the session's, so it says that anew and its side stands")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.games.at(1).done.insert({ STORM_OATH, 200 });
	s.Do(2, LEGION_OATH, 200);
	s.Pass(1);
	CHECK(s.games.at(1).watch.AnyApart());  // what its game answers with its whole world, said again (QuestSync)
	s.HostLoads(s.games.at(1).done);
	CHECK(s.book.Of(0).side == STORM);
	CHECK(!s.games.at(1).watch.AnyApart());
	CHECK(s.Apart(2));
	CHECK(s.last[2].apart.size() == 1);
}

TEST("sides: a joiner on the other side keeps it, and the story with it")
{
	Session s;
	s.Join(1, { { LEGION_OATH, 200 } });
	CHECK(s.book.Of(0).side == LEGION);
	CHECK(s.book.Of(0).by == 0);
	s.Join(2, { { STORM_OATH, 200 } });
	CHECK(s.Apart(2));
	CHECK(s.last[2].apart.size() == 1);
	CHECK(!s.Takes(2, WAR));
	CHECK(s.Takes(1, WAR));
	CHECK(!s.games.at(2).watch.Brings(LEGION_OATH));  // nobody is put on a side against an oath they gave
	// not stuck: the crown handed over in their own story brings them to the group
	s.Do(2, STORM_CROWN, 220);
	CHECK(!s.Apart(2));
	CHECK(s.Takes(2, WAR));
	CHECK(s.book.Of(0).side == LEGION);
}

TEST("sides: a joiner on no side is brought to the group's by its oath alone")
{
	Session s;
	s.Join(1, { { LEGION_OATH, 160 }, { LEGION_OATH, 200 } });
	s.Join(2);
	auto& watch = s.games.at(2).watch;
	CHECK(!s.Apart(2));
	CHECK(watch.Brings(LEGION_OATH));
	CHECK(watch.Oath(LEGION_OATH, 200));
	CHECK(!watch.Oath(LEGION_OATH, 160));  // what came before it is passed over
	CHECK(!watch.Brings(LEGION_CROWN));
	s.Do(2, LEGION_OATH, 200);  // made there
	CHECK(s.last[2].sworn.size() == 1);  // and they are told
	CHECK(!watch.Brings(LEGION_OATH));
	CHECK(!s.Apart(2));
	CHECK(s.book.Of(0).by == 0);
}

TEST("sides: a joiner whose world is ahead of the host's keeps the story until the group has a side")
{
	Session s;
	s.Join(1);
	s.Join(2, { { STORM_OATH, 200 } });
	CHECK(s.book.Of(0).side == NONE);  // a world from before is no choice of the group's
	CHECK(s.Apart(2));
	CHECK(s.last[2].apart.empty());  // there is nothing to tell
	s.Do(2, STORM_CROWN, 220);
	CHECK(s.book.Of(0).side == NONE);
	s.Do(1, LEGION_OATH, 200);
	CHECK(s.book.Of(0).side == LEGION);
	CHECK(!s.Apart(2));
}

TEST("sides: the crown handed over takes the group along, and only by one who is with it")
{
	Session s;
	s.Join(1, { { LEGION_OATH, 200 } });
	s.Join(2, { { LEGION_OATH, 200 } });
	s.Join(3, { { STORM_OATH, 200 } });
	CHECK(s.Apart(3));
	s.Do(3, STORM_CROWN, 220);  // apart: it moves nobody, and comes to the group
	CHECK(s.book.Of(0).side == LEGION);
	CHECK(!s.Apart(3));
	s.Do(2, LEGION_CROWN, 220);
	CHECK(s.book.Of(0).side == STORM);
	CHECK(s.book.Of(0).from == LEGION);
	CHECK(!s.Apart(1));  // with the group, though their own game makes the change only next
	CHECK(s.Takes(1, WAR));
	CHECK(s.last[1].chosen.size() == 1);
	s.Do(1, LEGION_CROWN, 220);
	CHECK(!s.Apart(1));
	CHECK(s.book.Of(0).side == STORM);
	// a joiner on the side the group left did not go along with it
	s.Join(4, { { LEGION_OATH, 200 } });
	CHECK(s.Apart(4));
	// one on no side walks the way the group went
	s.Join(5);
	CHECK(s.games.at(5).watch.Brings(LEGION_OATH));
	s.Do(5, LEGION_OATH, 200);
	CHECK(!s.Apart(5));
	s.Do(5, LEGION_CROWN, 220);
	CHECK(!s.Apart(5));
}

TEST("sides: a joiner on no side goes the way the group went, also when it changed sides before this session")
{
	Session s;
	s.Join(1, { { LEGION_OATH, 200 }, { LEGION_CROWN, 220 } });  // sworn to the Legion, the crown given to the Stormcloaks
	CHECK(s.book.Of(0).side == STORM);
	CHECK(s.book.Of(0).from == NONE);
	s.Join(2);
	CHECK(s.games.at(2).watch.Brings(LEGION_OATH));
	s.Do(2, LEGION_OATH, 200);
	CHECK(!s.Apart(2));
	CHECK(s.Takes(2, WAR));
	s.Do(2, LEGION_CROWN, 220);
	CHECK(!s.Apart(2));
	CHECK(s.book.Of(0).side == STORM);
	// one who swore to the Legion in a world of their own never went that way with the group
	s.Join(3, { { LEGION_OATH, 200 } });
	CHECK(s.Apart(3));
}

TEST("sides: an older save of the host's leaves no side its world does not have")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Do(1, LEGION_OATH, 200);
	s.Do(2, LEGION_OATH, 200);
	s.HostLoads({});
	CHECK(s.book.Of(0).side == NONE);
	CHECK(!s.Apart(1));
	CHECK(s.Apart(2));  // sworn already: their own until the group is there
	CHECK(s.last[2].alone.size() == 1);  // told at once
	CHECK(!s.book.Commit(2, LEGION_OATH, 200, false));  // the host may have loaded to undo it: it is no oath in this world
	CHECK(s.book.Of(0).side == NONE);
	CHECK(s.Takes(1, WAR));
	s.Do(1, STORM_OATH, 200);
	CHECK(s.book.Of(0).side == STORM);
	CHECK(s.Apart(2));
	CHECK(s.last[2].apart.size() == 1);
	s.HostLoads({ { LEGION_OATH, 200 } });
	CHECK(s.book.Of(0).side == LEGION);
	CHECK(!s.Apart(2));
}

TEST("sides: what a friend says before its game heard of the host's new world is no oath of now, and nobody is answered before the host")
{
	SideBook book;
	book.Rows({ true, War() });
	(void)book.Say(2, Own(1, true, NONE), false);
	CHECK(!book.For(2));
	CHECK(book.Judge(2, WAR) == SideBook::Word::kWait);
	CHECK(book.Say(1, Own(1, true, NONE), true));
	CHECK(book.For(2));
	book.NewWorld();
	CHECK(!book.Say(2, Own(2, false, STORM), false, true));
	CHECK(!book.Commit(2, STORM_OATH, 200, false));
	CHECK(book.Say(1, Own(2, true, NONE), true));
	CHECK(!book.Commit(2, STORM_OATH, 200, false));  // their game has not heard of that world yet
	CHECK(book.Of(0).side == NONE);
	(void)book.Say(3, Own(1, false, STORM), false);  // a first word is of the past, whatever it says of itself
	CHECK(book.Of(0).side == NONE);
}

TEST("sides: leaving and coming back: the group's side stays, and who comes back stands as their world says")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Join(3);
	s.Do(2, LEGION_OATH, 200);
	s.Do(1, LEGION_OATH, 200);
	s.book.Left(2);
	s.games.erase(2);
	CHECK(s.book.Of(0).side == LEGION);
	s.Join(7, { { LEGION_OATH, 200 } });
	CHECK(!s.Apart(7));
	CHECK(s.last[7].chosen.empty());  // no news to them
	s.book.Left(7);
	s.games.erase(7);
	s.Join(8, { { STORM_OATH, 200 } });
	CHECK(s.Apart(8));
	// a save from before the crown, loaded by one who was with the group as it changed: still with it
	s.Do(3, LEGION_OATH, 200);
	s.Do(3, LEGION_CROWN, 220);
	s.games.at(3).done.erase({ LEGION_CROWN, 220 });
	s.games.at(3).watch.NewWorld();
	s.Pass(3);
	CHECK(s.book.Of(0).side == STORM);
	CHECK(!s.Apart(3));
}

TEST("sides: who is about to choose is said once each, and only while it can still change anything")
{
	Session s;
	s.Join(1);
	s.Join(2);
	const auto asks = s.games.at(2).watch.Asks(LEGION_OATH, 160);
	REQUIRE(asks);
	CHECK(!asks->crown);
	CHECK(!s.games.at(2).watch.Asks(LEGION_OATH, 200));
	CHECK(!s.games.at(2).watch.Asks(LEGION_CROWN, 180));
	CHECK(s.book.Ask(2, *asks));
	CHECK(!s.book.Ask(2, *asks));
	CHECK(s.book.Ask(1, *asks));
	CHECK(!s.book.Ask(9, *asks));
	s.Do(2, LEGION_OATH, 200);
	CHECK(!s.games.at(1).watch.Asks(LEGION_OATH, 160));
	const auto crown = s.games.at(2).watch.Asks(LEGION_CROWN, 180);
	REQUIRE(crown);
	CHECK(crown->crown);
	CHECK(s.book.Ask(2, *crown));
	CHECK(!s.book.Ask(2, *asks));
}

TEST("sides: with the host's switch off there are no stories, and every word is the session's as before")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Do(1, LEGION_OATH, 200);
	s.Do(2, STORM_OATH, 200);
	CHECK(s.Apart(2));
	s.book.Rows({ true, {} });
	for (auto& [id, game] : s.games) {
		game.watch.Rows({ true, {} });
		CHECK(!game.Step());
		CHECK(!game.watch.Waits(WAR));
		CHECK(game.watch.Apart(WAR) == (id == 2));  // who stood apart does so until the next session
		CHECK(!game.watch.Brings(LEGION_OATH));
	}
	CHECK(s.Takes(2, STORM_OATH));
}

TEST("sides: the switch turned off in a session leaves who stands apart as they are until the next one")
{
	Session s;
	s.Join(1, { { LEGION_OATH, 200 } });
	s.Join(2, { { STORM_OATH, 200 } });
	s.Join(3, { { LEGION_OATH, 200 } });
	auto& apart = s.games.at(2);
	for (auto& [id, game] : s.games) {
		game.watch.Rows({ true, {} });
		CHECK(!game.Step());
	}
	CHECK(!apart.watch.Waits());
	CHECK(apart.watch.Apart(WAR));  // nothing of the group's side is made in their world for it
	CHECK(apart.watch.ApartQuests().contains(LEGION_OATH));
	CHECK(!s.games.at(3).watch.Apart(WAR));
	// on again, and off again before the answer: the same
	apart.watch.Rows({ true, War() });
	CHECK(apart.watch.Apart(WAR));
	apart.watch.Rows({ true, {} });
	CHECK(apart.watch.Apart(WAR));
	apart.watch.Clear();  // the next session
	CHECK(!apart.watch.Apart(WAR));
}

TEST("sides: a side counts once its stage is there, and one that never comes keeps nobody waiting for good")
{
	SideBook book;
	book.Rows({ true, War() });
	(void)book.Say(1, Own(1, true, NONE), true);
	(void)book.Say(2, Own(1, true, NONE), false);
	CHECK(!book.Say(2, Own(2, false, LEGION), false));
	CHECK(book.Of(0).side == NONE);
	CHECK(!book.For(2));
	CHECK(!book.Commit(2, STORM_OATH, 200, false));   // not the side they said
	CHECK(!book.Commit(2, LEGION_OATH, 160, false));  // no oath
	CHECK(!book.Commit(3, LEGION_OATH, 200, false));  // nobody
	(void)book.Say(2, Own(3, false, LEGION), false);
	const auto told = book.For(2);
	REQUIRE(told);
	CHECK((*told == Sides{ 3, { { 0, NONE, true, 0, true } } }));
	CHECK(book.Commit(2, LEGION_OATH, 200, false));  // late, and good all the same
	CHECK(book.Of(0).side == LEGION);
	// a change the same way
	CHECK(!book.Say(2, Own(4, false, STORM), false));
	CHECK(book.Of(0).side == LEGION);
	CHECK(book.Commit(2, LEGION_CROWN, 220, false));
	CHECK(book.Of(0).side == STORM);
}

TEST("sides: a friend changes the group's side once in a story, until the host's next world; the host as often as the game lets them")
{
	SideBook   book;
	const auto change = [&](std::uint32_t a_player, std::uint32_t a_turn, std::uint8_t a_side) {
		(void)book.Say(a_player, Own(a_turn, false, a_side), a_player == 1);
		return book.Commit(a_player, a_side == STORM ? LEGION_CROWN : STORM_CROWN, 220, a_player == 1);
	};
	book.Rows({ true, War() });
	(void)book.Say(1, Own(1, true, LEGION), true);
	(void)book.Say(2, Own(1, true, LEGION), false);
	CHECK(change(2, 2, STORM));
	CHECK(book.Of(0).side == STORM);
	(void)change(2, 3, LEGION);
	CHECK(book.Of(0).side == STORM);
	CHECK(book.Judge(2, WAR) == SideBook::Word::kRefused);  // that one is their own, and they are told
	CHECK((book.For(2) == Sides{ 3, { { 0, STORM, true, 2, true } } }));
	CHECK(change(1, 2, STORM) == false);  // the host's game makes the group's change
	CHECK(change(1, 3, LEGION));
	CHECK(change(1, 4, STORM));
	CHECK(book.Of(0).side == STORM);
	book.NewWorld();
	(void)book.Say(1, Own(5, true, LEGION), true);
	(void)book.Say(2, Own(4, true, LEGION), false);
	CHECK(change(2, 5, STORM));
}

TEST("sides: an oath given while the host was loading is heard once the host's world has spoken, unless that is on the other side")
{
	for (const auto hosts : { NONE, STORM }) {
		SideBook book;
		book.Rows({ true, War() });
		(void)book.Say(1, Own(1, true, NONE), true);
		(void)book.Say(2, Own(1, true, NONE), false);
		book.NewWorld();
		(void)book.Say(2, Own(2, false, LEGION), false, true);
		book.Keep(2, LEGION_OATH, 200);
		book.Keep(2, STORM_OATH, 200);  // not what they said
		CHECK(book.Ripe().empty());
		(void)book.Say(1, Own(2, true, hosts), true);
		CHECK(book.Ripe().empty());  // their game has not said its world again yet
		(void)book.Say(2, Own(3, true, LEGION), false);
		const auto ripe = book.Ripe();
		CHECK((ripe == std::vector<SideBook::Oath>{ { 2, LEGION_OATH, 200 } }));
		CHECK(book.Commit(2, LEGION_OATH, 200, false) == (hosts == NONE));
		CHECK(book.Of(0).side == (hosts == NONE ? LEGION : STORM));
		CHECK(book.Ripe().empty());
		REQUIRE(book.For(2));
		CHECK(book.For(2)->sides[0].apart == (hosts != NONE));
	}
}

TEST("sides: a change of sides to the one our player is on already is not made in a quest that never began here")
{
	Session s;
	s.Join(1, { { STORM_OATH, 200 } });
	s.Join(2, { { LEGION_OATH, 200 } });
	CHECK(s.games.at(2).watch.Already(STORM_CROWN, 220));
	CHECK(!s.games.at(2).watch.Already(LEGION_CROWN, 220));
	CHECK(!s.games.at(2).watch.Already(STORM_CROWN, 180));
	s.Do(1, STORM_CROWN, 220);
	CHECK(!s.Apart(2));
}

TEST("sides: a world that took both sides before the rule is with the group whatever that has")
{
	Session s;
	s.Join(1, { { LEGION_OATH, 200 } });
	s.Join(2, { { LEGION_OATH, 200 }, { STORM_OATH, 200 } });
	CHECK(!s.Apart(2));
	Session t;
	t.Join(1, { { LEGION_OATH, 200 }, { STORM_OATH, 200 } });
	t.Join(2, { { STORM_OATH, 200 } });
	t.Join(3, { { LEGION_OATH, 200 } });
	CHECK(!t.Apart(2) && !t.Apart(3));
	CHECK(t.last[2].chosen.empty() && t.last[2].apart.empty());
}

TEST("sides: the game's own stories, against the audit of its quests")
{
	std::vector<std::pair<std::string_view, std::uint32_t>> quests;
	for (const auto& row : QuestRules::QUEST_AUDIT) {
		if (row.verdict != QuestRules::AuditVerdict::kNotShared) {
			quests.emplace_back(row.editorId, row.formId);
		}
	}
	const auto marks = SideRules::MarksOf(quests);
	CHECK(SideRules::Stories(marks) == SideRules::kStories);
	// every stage named is found
	CHECK(std::ranges::count_if(marks, [](const SideMark& a_m) { return a_m.kind != SideMark::kPart; }) == static_cast<std::ptrdiff_t>(SideRules::NAMED_MARKS.size()));
	const auto part = [&](std::string_view a_name) -> int {
		const auto row = std::ranges::find(QuestRules::QUEST_AUDIT, a_name, &QuestRules::AuditRow::editorId);
		REQUIRE(row != QuestRules::QUEST_AUDIT.end());
		const auto it = std::ranges::find_if(marks, [&](const SideMark& a_m) { return a_m.kind == SideMark::kPart && a_m.questId == row->formId; });
		return it == marks.end() ? -1 : it->story;
	};
	for (const auto name : { "CW", "CWObj", "CW00A", "CW00B", "CW01A", "CW02B", "CW03", "CWSiege", "CWMission03", "CWFortSiegeCapital", "CWFinale" }) {
		CHECK(part(name) == SideRules::kCivilWar);
	}
	for (const auto name : { "DLC1VQ02", "DLC1VampireBaseIntro", "DLC1HunterBaseIntro", "DLC1HunterBaseStage2", "DLC1VQ03Hunter", "DLC1VQ03Vampire", "DLC1VQ08", "DLC1VQElder", "DLC1RH01", "DLC1RV10" }) {
		CHECK(part(name) == SideRules::kDawnguard);
	}
	CHECK(part("DLC2MH01") == SideRules::kThirsk && part("DLC2MH02") == SideRules::kThirsk);
	// before the choice, or of neither side
	for (const auto name : { "DLC1VQ00", "DLC1VQ01", "DLC1VQ01MiscObjective", "DLC1VQDragon", "DLC1VQSaint", "DLC1LD", "DLC1VQFVBooks" }) {
		CHECK(part(name) == -1);
	}
	CHECK(marks.size() <= Protocol::MAX_SESSION_SIDE_MARKS);
	// a load order where one side's quest is not there has no such story
	CHECK(SideRules::MarksOf({ { "CW01A", LEGION_OATH }, { "CW", WAR } }).empty());
}

TEST("sides: once somebody stands apart in a story everyone is told, and its leaders stay each world's own")
{
	using StoryLives::Whose;
	Session s;
	s.Join(1, { { LEGION_OATH, 200 } });
	s.Join(2, { { LEGION_OATH, 200 } });
	CHECK(s.games.at(1).watch.WhoseIs(WAR) == Whose::kSession);
	s.Join(3, { { STORM_OATH, 200 } });
	for (const std::uint32_t id : { 1, 2, 3 }) {
		CHECK(s.games.at(id).watch.WhoseIs(WAR) == Whose::kWorlds);  // the host's, a friend's with the group, and theirs
		CHECK(s.games.at(id).watch.WhoseIs(OTHER) == Whose::kSession);
	}
	CHECK(!s.Apart(1) && !s.Apart(2));
	CHECK(s.games.at(1).watch.Together(WAR) && s.games.at(2).watch.Together(WAR));
	CHECK(!s.games.at(3).watch.Together(WAR));
	CHECK(s.games.at(3).watch.Together(OTHER));  // of no such story: where they stand in the war says nothing of it
	s.book.Left(3);
	s.games.erase(3);
	s.Join(4);
	CHECK(s.games.at(4).watch.WhoseIs(WAR) == Whose::kWorlds);
	CHECK(!s.games.at(4).watch.Together(WAR));  // on no side yet: the group's story is not in their world
	s.Do(4, LEGION_OATH, 200);
	CHECK(s.games.at(4).watch.Together(WAR));
	s.HostLoads({ { LEGION_OATH, 200 } });
	CHECK(s.games.at(2).watch.WhoseIs(WAR) == Whose::kWorlds);
	// before the answer to our own word nobody knows
	World alone;
	alone.watch.Rows({ true, War() });
	CHECK(alone.watch.WhoseIs(WAR) == Whose::kUnknown);
	CHECK(!alone.watch.Together(WAR));
	CHECK(alone.watch.WhoseIs(OTHER) == Whose::kSession);
	// the switch turned off is the end of it
	s.book.Rows({ true, {} });
	s.book.Rows({ true, War() });
	(void)s.book.Say(1, Own(9, true, LEGION), true);
	REQUIRE(s.book.For(1));
	CHECK(!s.book.For(1)->sides.at(0).split);
}

TEST("sides: the session's word kills no leader our world still needs, and every other as ever")
{
	using StoryLives::Hold;
	using StoryLives::Whose;
	using StoryLives::Word;
	constexpr Hold SESSION{}, UNKNOWN{ Whose::kUnknown, false }, WITH{ Whose::kWorlds, true, true }, APART{ Whose::kWorlds, false, true };
	constexpr std::uint32_t TULLIUS = 0x198BA, BASE = 0x1327E, HERALD = 0x500;
	StoryLives::Named       named;
	named.Add(BASE, WAR);  // the unique actor an alias is of
	named.Add(HERALD, OTHER);
	named.Add(0, WAR);
	CHECK(named.Size() == 2);
	const auto whose = [&](std::uint32_t a_ref, std::uint32_t a_base) {
		Hold out;
		named.Each(a_ref, a_base, [&](std::uint32_t a_quest) { out.By(a_quest == WAR ? Whose::kWorlds : Whose::kUnknown, a_quest == WAR); });
		return out;
	};
	CHECK(whose(TULLIUS, BASE).whose == Whose::kWorlds);
	CHECK(whose(TULLIUS, BASE).together);
	CHECK(whose(HERALD, 0x501).whose == Whose::kUnknown);
	CHECK(whose(0x777, 0x778).whose == Whose::kSession);
	named.Add(HERALD, WAR);
	CHECK(whose(HERALD, 0).whose == Whose::kWorlds);
	CHECK(!whose(HERALD, 0).together);  // in every story that holds one
	Hold other;
	other.By(Whose::kSession, false);
	CHECK(other.together);  // a quest of no such story says nothing of it

	StoryLives::Left left;
	CHECK(left.Judge(1, SESSION, true, true) == Word::kKills);
	CHECK(left.Judge(1, WITH, false, false) == Word::kKills);
	CHECK(left.Judge(TULLIUS, UNKNOWN, true, true) == Word::kWaits);
	CHECK(!left.Has(TULLIUS));
	CHECK(left.Judge(TULLIUS, APART, true, true) == Word::kLeaves);
	CHECK(left.Has(TULLIUS));
	CHECK(left.Judge(TULLIUS, APART, false, false) == Word::kLeaves);  // our own story takes the protection off: ours to kill
	CHECK(left.Judge(TULLIUS, UNKNOWN, false, false) == Word::kLeaves);
	CHECK(left.Judge(TULLIUS, SESSION, true, true) == Word::kLeaves);
	CHECK(left.Judge(TULLIUS, WITH, true, true) == Word::kLeaves);
	CHECK(left.Judge(TULLIUS, WITH, false, false) == Word::kKills);  // the group's story took it off here too: the session's word counts
	CHECK(!left.Has(TULLIUS));
	CHECK(left.Judge(TULLIUS, APART, true, true) == Word::kLeaves);
	left.Forget(TULLIUS);
	CHECK(left.Judge(TULLIUS, SESSION, true, true) == Word::kKills);

	// protected through a quest's alias alone, which ends: nobody's story let them die
	CHECK(left.Judge(HERALD, WITH, true, false) == Word::kLeaves);
	CHECK(left.Judge(HERALD, WITH, false, false) == Word::kLeaves);
	CHECK(left.Has(HERALD));

	CHECK(StoryLives::OnScriptKill(Whose::kWorlds, true) == Word::kLeaves);
	CHECK(StoryLives::OnScriptKill(Whose::kUnknown, true) == Word::kWaits);
	CHECK(StoryLives::OnScriptKill(Whose::kSession, true) == Word::kKills);
	CHECK(StoryLives::OnScriptKill(Whose::kWorlds, false) == Word::kKills);
	// of our world's own (its story, our player, one we run): anyone the story holds
	CHECK(StoryLives::DiesInOurs(true, true, false, false, false));
	CHECK(StoryLives::DiesInOurs(true, false, false, false, false));
	CHECK(!StoryLives::DiesInOurs(true, true, true, false, false));
	CHECK(!StoryLives::DiesInOurs(true, true, false, true, false));
	CHECK(!StoryLives::DiesInOurs(false, true, false, false, false));
	// by a stand-in's or a copy's blow: only one who was essential here
	CHECK(StoryLives::DiesInOurs(true, true, false, false, true));
	CHECK(!StoryLives::DiesInOurs(true, false, false, false, true));
	CHECK(StoryLives::MayRise(SESSION, true) && StoryLives::MayRise(SESSION, false) && !StoryLives::MayRise(WITH, true) && !StoryLives::MayRise(APART, true));
	CHECK(StoryLives::MayRise(Hold{ Whose::kWorlds, false, false }, true));  // never essential here: raised as any other
	CHECK(!StoryLives::MayRise(Hold{ Whose::kWorlds, false, false }, false));  // dead since before the session: maybe by our story
}

TEST("sides: the group's oath is made only once its side has stood a moment, so a tie swears in nobody")
{
	Session s;
	s.Join(1);
	s.Join(2);
	s.Join(3);
	auto& third = s.games.at(3);
	s.games.at(1).done.insert({ STORM_OATH, 200 });  // the host's own, not said yet
	s.Do(2, LEGION_OATH, 200);
	CHECK(third.watch.Brings(LEGION_OATH));
	CHECK(third.watch.Settles(LEGION_OATH, third.now));
	CHECK(third.watch.Settles(LEGION_CROWN, third.now));  // all of the story: its next quests come behind the oath
	CHECK(!third.watch.Settles(OTHER, third.now));
	third.now += 1500ms;
	CHECK(third.watch.Settles(LEGION_OATH, third.now));
	// the host's world is the session's: its side it is now, and that has to stand as long
	s.HostLoads({ { STORM_OATH, 200 } });
	REQUIRE(s.book.Of(0).side == STORM);
	CHECK(third.watch.Brings(STORM_OATH));
	third.now += 1s;
	CHECK(third.watch.Settles(STORM_OATH, third.now));
	s.Tell(3);  // the same word again
	third.now += 1s;
	CHECK(!third.watch.Settles(STORM_OATH, third.now));
	CHECK(third.watch.Oath(STORM_OATH, 200));
	third.done.insert({ STORM_OATH, 200 });
	s.Pass(3);
	CHECK(!third.watch.Settles(STORM_CROWN, third.now));
}

TEST("sides: a quest the game may start again stands for no side")
{
	CHECK(SideScripts::ForGood(QuestRules::FLAG_RUN_ONCE));
	CHECK(SideScripts::ForGood(QuestRules::FLAG_STARTS_WITH_GAME));
	CHECK(!SideScripts::ForGood(0));
	CHECK(!SideScripts::ForGood(QuestRules::FLAG_REPEATS_STAGES));
}

TEST("sides: two quests of a mod that shut each other are read from their scripts")
{
	using PexRead::Instruction;
	const auto set = [](std::string a_on, std::int32_t a_stage) {
		return Instruction{ .op = PexRead::kCallMethod, .args = { "SetStage", std::move(a_on), "::temp0", "" }, .numbers = { -1, -1, -1, a_stage } };
	};
	PexRead::Script script{ .name = "QF_ModA", .functions = {
		{ .name = "Fragment_3", .code = { { .op = PexRead::kJumpUnless, .args = { "::temp1", "" }, .numbers = { -1, 4 } }, set("::TheOther_var", 205), set("self", 30) } },
		{ .name = "Fragment_4", .code = { { .op = PexRead::kPropGet, .args = { "TheOther", "self", "::temp2" }, .numbers = { -1, -1, -1 } },
											  { .op = PexRead::kCast, .args = { "who", "::temp2" }, .numbers = { -1, -1 } }, set("who", 10) } },
		{ .name = "Fragment_5", .code = { set("::temp7", 205), set("::TheOther_var", -1) } } } };
	CHECK((SideScripts::SetsOf(script, "fragment_3") == std::vector<SideScripts::Sets>{ { "theother", 205 } }));
	CHECK((SideScripts::SetsOf(script, "Fragment_4") == std::vector<SideScripts::Sets>{ { "theother", 10 } }));
	CHECK(SideScripts::SetsOf(script, "Fragment_5").empty());  // not known which quest, or which stage
	CHECK(SideScripts::SetsOf(script, "Fragment_9").empty());

	const std::vector<SideScripts::Shuts> shuts{ { 20, 35, 10 }, { 10, 20, 20 }, { 10, 25, 20 }, { 30, 5, 10 }, { 40, 5, 40 } };
	const auto                            marks = SideScripts::Stories(shuts, SideRules::kStories);
	CHECK((marks == std::vector<SideMark>{ { 3, SideMark::kPart, 0, 10 }, { 3, SideMark::kPart, 0, 20 }, { 3, SideMark::kCommitB, 35, 20 }, { 3, SideMark::kCommitA, 20, 10 },
														 { 3, SideMark::kCommitA, 25, 10 } }));  // one that is shut alone, or shuts itself, is no side
	CHECK(SideScripts::Stories(shuts, Protocol::MAX_SIDE_STORIES).empty());
}

TEST("sides: over the server the group's side is the first oath's, the other's words are refused, and a joiner hears the stories ahead of the quests")
{
	Server::Options options;
	options.hostIdentity = 77;
	Fixture f{ options };
	Hosted(f);
	f.fake->Deliver(2, Protocol::Encode(SideRows{ true, War() }));  // no friend's
	REQUIRE(f.LoggedSoon("its stories with two sides are not the session's"));
	f.fake->Deliver(1, Protocol::Encode(SideRows{ true, War() }));
	REQUIRE(f.fake->WaitFor(2, Type(MT::kSideRows)));
	f.fake->Deliver(1, Protocol::Encode(Own(1, true, NONE)));
	REQUIRE(SidesTo(f, 1));
	f.fake->Deliver(2, Protocol::Encode(Own(1, true, NONE)));
	REQUIRE(SidesTo(f, 2));
	f.fake->Deliver(3, Protocol::Encode(Own(1, true, NONE)));
	REQUIRE(SidesTo(f, 3));

	f.fake->Deliver(2, Protocol::Encode(Protocol::SideAsk{ 0, 0, false }));
	const auto asked = f.fake->WaitFor(3, Type(MT::kSideAsk));
	REQUIRE(asked);
	CHECK((Protocol::DecodeSideAsk(*asked) == Protocol::SideAsk{ 2, 0, false }));

	f.fake->Deliver(2, Protocol::Encode(Own(2, false, LEGION)));
	f.fake->Deliver(3, Protocol::Encode(Own(2, false, STORM)));
	// the oath starts its side's next quest within its own stage: not known yet whose side counts, so the host's game is not asked
	f.fake->Deliver(3, Start(STORM_CROWN, 1));
	CHECK(AnswerTo(f, 3) == Protocol::FriendRunAnswer::kNotNow);
	f.fake->Deliver(2, Stage(LEGION_OATH, 200));
	f.fake->Deliver(3, Stage(STORM_OATH, 200));
	f.fake->Deliver(3, Start(STORM_CROWN, 2));  // nor now that it is known
	CHECK(AnswerTo(f, 3) == Protocol::FriendRunAnswer::kNotNow);
	f.fake->Deliver(3, Start(OTHER, 3));
	const auto start = f.fake->WaitFor(1, Type(MT::kFriendRun));
	REQUIRE(start);
	CHECK(Protocol::DecodeQuestRun(*start)->questId == OTHER);  // the first the host heard of
	f.fake->Deliver(2, Start(LEGION_CROWN, 1));
	const auto theirs = f.fake->WaitFor(1, Type(MT::kFriendRun));
	REQUIRE(theirs);
	CHECK(Protocol::DecodeQuestRun(*theirs)->questId == LEGION_CROWN);  // the group's side's goes on as any quest
	auto toCat = SidesTo(f, 3);
	REQUIRE(toCat);
	if (toCat->turn == 1) {
		toCat = SidesTo(f, 3);  // that of player 2's oath came first
		REQUIRE(toCat);
	}
	CHECK((*toCat == Sides{ 2, { { 0, LEGION, true, 2, true } } }));
	const auto answer = f.fake->WaitFor(3, Type(MT::kQuestAnswer));
	REQUIRE(answer);
	const auto refused = Protocol::DecodeQuestBatch(*answer);
	REQUIRE(refused && refused->entries.size() == 1);
	CHECK(refused->entries[0].value == QuestEntry::kRefused);
	REQUIRE(f.fake->Settle());
	std::set<std::uint32_t> heard;
	for (const auto& packet : f.fake->Take(1)) {
		if (const auto batch = Protocol::PeekType(packet) == MT::kRemoteQuests ? Protocol::DecodeQuestBatch(packet) : std::nullopt) {
			for (const auto& e : batch->entries) {
				heard.insert(e.questId);
			}
		}
	}
	CHECK((heard == std::set<std::uint32_t>{ LEGION_OATH }));

	REQUIRE(f.Join(4, Fixture::MakeHello("dan", 80)));
	std::vector<SideMark> ahead;
	for (const auto& packet : f.fake->TakeThrough(4, Type(MT::kRemoteQuests))) {
		if (const auto rows = Protocol::DecodeSideRows(packet)) {
			ahead.insert(ahead.end(), rows->marks.begin(), rows->marks.end());
		}
	}
	CHECK(ahead == War());

	// the host loads a save from before: its reset takes the side with it
	(void)f.fake->Take(1);
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
	f.fake->Deliver(1, Protocol::Encode(Own(2, true, NONE)));
	const auto anew = SidesTo(f, 1);
	REQUIRE(anew);
	CHECK((*anew == Sides{ 2, { { 0, NONE, false, 0, true } } }));  // with it again, and the story's leaders stay each world's own
}

namespace
{
	// Three in a session with the civil war's rows, on no side.
	void Undecided(Fixture& a_f)
	{
		Hosted(a_f);
		a_f.fake->Deliver(1, Protocol::Encode(SideRows{ true, War() }));
		for (const PeerId peer : { 1, 2, 3 }) {
			a_f.fake->Deliver(peer, Protocol::Encode(Own(1, true, NONE)));
			REQUIRE(SidesTo(a_f, peer));
		}
	}

	Server::Options Hosts()
	{
		Server::Options options;
		options.hostIdentity = 77;
		return options;
	}

	// The oaths a game was told of since it was last looked at.
	std::vector<QuestEntry> OathsTo(Fixture& a_f, PeerId a_peer)
	{
		REQUIRE(a_f.fake->Settle());
		std::vector<QuestEntry> out;
		for (const auto& packet : a_f.fake->Take(a_peer)) {
			if (const auto batch = Protocol::PeekType(packet) == MT::kRemoteQuests ? Protocol::DecodeQuestBatch(packet) : std::nullopt) {
				std::ranges::copy_if(batch->entries, std::back_inserter(out), [](const QuestEntry& a_e) { return a_e.questId == LEGION_OATH || a_e.questId == STORM_OATH; });
			}
		}
		return out;
	}
}

TEST("sides: over the server an oath given while the host loads is the group's once the host's world has spoken")
{
	Fixture f{ Hosts() };
	Undecided(f);
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));  // the host has loaded
	REQUIRE(f.fake->WaitFor(2, Type(MT::kQuestReset)));
	f.fake->Deliver(2, Protocol::Encode(Own(2, false, LEGION)));  // sworn before their game heard of it
	f.fake->Deliver(2, Stage(LEGION_OATH, 200));
	f.fake->Deliver(1, Protocol::Encode(Own(2, true, NONE)));
	CHECK(OathsTo(f, 1).empty());
	f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(2, Protocol::Encode(Own(3, true, LEGION)));
	const auto heard = OathsTo(f, 1);  // the host's game makes it, as any friend's
	REQUIRE(heard.size() == 1);
	CHECK(heard[0].questId == LEGION_OATH);
	f.fake->Deliver(1, Protocol::Encode(Own(3, false, LEGION)));
	const auto side = SidesTo(f, 1);
	REQUIRE(side);
	CHECK((*side == Sides{ 3, { { 0, LEGION, false, 2 } } }));
}

TEST("sides: over the server an oath from before the host's older save swears nobody again, and who gave it is told")
{
	Fixture f{ Hosts() };
	Undecided(f);
	f.fake->Deliver(2, Protocol::Encode(Own(2, false, LEGION)));
	f.fake->Deliver(2, Stage(LEGION_OATH, 200));
	REQUIRE(OathsTo(f, 1).size() == 1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestReset{}, false));
	f.fake->Deliver(1, Protocol::Encode(Own(2, true, NONE)));
	f.fake->Deliver(2, Protocol::Writer{ MT::kQuestResetSeen }.Data());
	f.fake->Deliver(2, Protocol::Encode(Own(3, true, LEGION)));
	const auto told = SidesTo(f, 2);
	REQUIRE(told);
	CHECK((*told == Sides{ 3, { { 0, NONE, true, 0, true } } }));
	f.fake->Deliver(2, Stage(LEGION_OATH, 200));
	CHECK(OathsTo(f, 1).empty());
	// the host takes the same side: together again
	f.fake->Deliver(1, Protocol::Encode(Own(3, false, LEGION)));
	f.fake->Deliver(1, Stage(LEGION_OATH, 200));
	const auto again = SidesTo(f, 2);
	REQUIRE(again);
	CHECK((*again == Sides{ 3, { { 0, LEGION, false, 1, true } } }));
}

TEST("sides: over the server a side said with no stage of it moves nobody, and a friend changes the group's once")
{
	Fixture f{ Hosts() };
	Undecided(f);
	f.fake->Deliver(2, Protocol::Encode(Own(2, false, LEGION)));
	f.fake->Deliver(3, Protocol::Encode(Own(2, true, NONE)));
	const auto none = SidesTo(f, 3);
	REQUIRE(none);
	CHECK((*none == Sides{ 2, {} }));
	f.fake->Deliver(2, Stage(LEGION_OATH, 200));
	const auto sworn = SidesTo(f, 3);
	REQUIRE(sworn);
	CHECK((*sworn == Sides{ 2, { { 0, LEGION, false, 2 } } }));
	f.fake->Deliver(2, Protocol::Encode(Own(3, false, STORM)));
	f.fake->Deliver(2, Stage(LEGION_CROWN, 220));
	const auto changed = SidesTo(f, 3);
	REQUIRE(changed);
	CHECK((*changed == Sides{ 2, { { 0, STORM, false, 2 } } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	f.fake->Deliver(2, Protocol::Encode(Own(4, false, LEGION)));
	f.fake->Deliver(2, Stage(STORM_CROWN, 220));
	REQUIRE(f.fake->Settle());
	for (const auto& packet : f.fake->Take(1)) {
		CHECK(Protocol::PeekType(packet) != MT::kRemoteQuests);  // the second is their own
		if (const auto word = Protocol::DecodeSides(packet)) {
			CHECK(word->sides[0].side == STORM);
		}
	}
}

TEST("sides: over the server a player says only a few times that they are about to choose")
{
	Fixture f{ Hosts() };
	Hosted(f);
	std::vector<SideMark> marks;  // many stories, so each is news
	for (std::uint8_t story = 0; story < 20; ++story) {
		marks.push_back({ story, SideMark::kNotice, 10, 100u + story });
	}
	f.fake->Deliver(1, Protocol::Encode(SideRows{ true, marks }));
	for (const PeerId peer : { 1, 2 }) {
		f.fake->Deliver(peer, Protocol::Encode(Own(1, true, NONE)));
		REQUIRE(SidesTo(f, peer));
	}
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(3);
	for (std::uint8_t story = 0; story < 20; ++story) {
		f.fake->Deliver(2, Protocol::Encode(Protocol::SideAsk{ 0, story, false }));
	}
	REQUIRE(f.fake->Settle());
	const auto told = std::ranges::count_if(f.fake->Take(3), [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kSideAsk; });
	CHECK(told >= 8);
	CHECK(told <= 10);
}
