#include "Test.h"

#include "LootLog.h"
#include "MadeBook.h"
#include "MindBook.h"
#include "NpcBook.h"
#include "NpcFates.h"
#include "Protocol.h"
#include "RideBook.h"
#include "ServerFixture.h"
#include "TameBook.h"
#include "game/CopyHealth.h"
#include "game/LentRules.h"
#include "game/LootRules.h"
#include "game/NpcRules.h"

#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// A dragon a friend's game made as it ran, tamed by another player (docs/DESIGN.md, "Riding dragons"): the tamer's game runs it under
// its maker's key, and says it as its own once the maker's has it no more, in one step in every book.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using Outcome = NpcBook::Outcome;
	using Protocol::MadeVerdict;
	using Protocol::NpcKey;
	using Protocol::NpcMade;

	const auto T = std::chrono::steady_clock::time_point{} + 1000s;

	constexpr NpcKey OLD{ 0xFF000801, 1 };  // player 1 made it
	constexpr NpcKey NEW{ 0xFF000950, 2 };  // player 2 tames it

	NpcMade Dragon(NpcKey a_key, NpcKey a_was = {}, std::uint8_t a_flags = 0)
	{
		NpcMade made{ .key = a_key, .was = a_was };
		made.source.made = 0x000FEA9B;
		made.source.pick = 0x000FEA9B;
		made.source.body = 0x00012E82;
		made.source.worldspace = 0x3C;
		made.source.flags = a_flags;
		return made;
	}

	struct Session : Fixture
	{
		explicit Session(std::chrono::milliseconds a_wait = 10s, std::chrono::milliseconds a_back = 10s) :
			Fixture([&] {
				Server::Options options;
				options.renameWait = a_wait;
				options.backWait = a_back;
				return options;
			}())
		{}

		void In(PeerId a_peer)
		{
			REQUIRE(Join(a_peer, MakeHello("Player " + std::to_string(a_peer))));
			REQUIRE(fake->Settle());
		}
		void Claim(PeerId a_peer, Why a_why, NpcKey a_key = OLD) { Say(a_peer, Protocol::NpcClaims{ .claims = { { a_key, a_why } } }); }
		void Says(PeerId a_peer, NpcMade a_made) { Say(a_peer, Protocol::NpcMades{ .mades = { a_made } }); }
		template <class Msg>
		void Say(PeerId a_peer, const Msg& a_msg)
		{
			fake->Deliver(a_peer, Protocol::Encode(a_msg));
			REQUIRE(fake->Settle());
		}
		void Quiet()
		{
			REQUIRE(fake->Settle());
			for (PeerId peer = 1; peer <= 4; ++peer) {
				(void)fake->Take(peer);
			}
		}

		// Three in it, player 1's dragon tamed by player 2.
		void Tamed()
		{
			In(1);
			In(2);
			In(3);
			Says(1, Dragon(OLD));
			Claim(2, Why::kTame);
			Quiet();
		}
	};

	struct Heard
	{
		std::vector<NpcMade>            mades;
		std::vector<Protocol::NpcOwner> owners, tamed;
		std::vector<NpcKey>             gone, dead;
		std::vector<MadeVerdict>        answers;
		std::vector<Protocol::LootEntry> loot;
		bool                            noTame = false;
		std::vector<MT>                 order;
	};
	Heard HeardBy(Fixture& a_f, PeerId a_peer)
	{
		REQUIRE(a_f.fake->Settle());
		Heard      out;
		const auto add = [](auto& a_to, const auto& a_from) { a_to.insert(a_to.end(), a_from.begin(), a_from.end()); };
		for (const auto& packet : a_f.fake->Take(a_peer)) {
			const auto type = Protocol::PeekType(packet);
			if (type == MT::kNpcMades) {
				add(out.mades, Protocol::DecodeNpcMades(packet)->mades);
				out.order.push_back(*type);
			} else if (type == MT::kNpcOwners) {
				const auto msg = Protocol::DecodeNpcOwners(packet);
				add(out.owners, msg->owners);
				add(out.tamed, msg->tamed);
				add(out.gone, msg->gone);
				out.noTame |= msg->noTame;
				out.order.push_back(*type);
			} else if (type == MT::kNpcMadeAnswers) {
				for (const auto& answer : Protocol::DecodeNpcMadeAnswers(packet)->answers) {
					out.answers.push_back(answer.verdict);
				}
			} else if (type == MT::kNpcDeaths) {
				for (const auto& death : Protocol::DecodeNpcDeaths(packet)->deaths) {
					out.dead.push_back(death.key);
				}
			} else if (type == MT::kRemoteLoot) {
				add(out.loot, Protocol::DecodeLootBatch(packet)->entries);
			}
		}
		return out;
	}
	using Owners = std::vector<Protocol::NpcOwner>;
	using Mades = std::vector<NpcMade>;
	using Keys = std::vector<NpcKey>;
}

TEST("lent dragon, protocol: a made NPC names the key it had, another player's spawn or none, and none that is gone does")
{
	const auto reads = [](const NpcMade& a_made) { return Protocol::DecodeNpcMades(Protocol::Encode(Protocol::NpcMades{ .mades = { a_made } })); };
	const auto read = reads(Dragon(NEW, OLD));
	REQUIRE(read);
	CHECK(read->mades[0].was == OLD);
	CHECK(reads(Dragon(NEW)));
	CHECK(!reads(Dragon(NEW, { 0xFF000801, 2 })));  // its own
	CHECK(!reads(Dragon(NEW, { 0x000801, 0 })));    // of the load order
	CHECK(!reads(Dragon(NEW, { 0, 1 })));
	CHECK(!reads(Dragon(NEW, OLD, Protocol::kMadeGone)));
}

TEST("lent dragon, book: a friend runs a made spawn once their player tames it, no other way; its maker's has it back as nobody's, not in a fight")
{
	NpcBook::Book book;
	CHECK(book.Claim(2, { OLD, Why::kTame }, T) == Outcome::kRefused);  // a summon: nobody said what made it
	CHECK(book.Claim(1, { OLD, Why::kHave }, T) == Outcome::kGranted);
	for (const auto why : { Why::kHave, Why::kFight, Why::kFollower, Why::kCrime, Why::kChange }) {
		CHECK(book.Claim(2, { OLD, why }, T + 60s, 0, true) == Outcome::kRefused);
	}
	CHECK(!book.Lent(OLD));
	CHECK(book.Claim(2, { OLD, Why::kTame }, T + 60s, 0, true) == Outcome::kGranted);
	CHECK(book.Lent(OLD));
	CHECK(book.LentOf(1) == Keys{ OLD });
	CHECK(book.LentOf(2).empty());
	CHECK(book.Claim(2, { OLD, Why::kHave }, T + 61s, 2) == Outcome::kKept);
	CHECK(book.Claim(1, { OLD, Why::kFight }, T + 90s, 2) == Outcome::kRefused);  // tamed
	CHECK(book.Claim(3, { OLD, Why::kFight }, T + 90s) == Outcome::kRefused);     // neither maker nor tamer
	CHECK(book.Claim(2, { OLD, Why::kFight }, T + 90s) == Outcome::kKept);
	CHECK(book.Claim(1, { OLD, Why::kHave }, T + 90s + NpcBook::TAKEOVER_COOLDOWN - 1ms) == Outcome::kRefused);
	CHECK(book.Claim(1, { OLD, Why::kHave }, T + 90s + NpcBook::TAKEOVER_COOLDOWN) == Outcome::kGranted);
	CHECK(!book.Lent(OLD));
	CHECK(book.Claim(3, { OLD, Why::kTame }, T + 200s, 0, true) == Outcome::kGranted);
	CHECK(book.Claim(1, { OLD, Why::kTame }, T + 230s, 0, true) == Outcome::kGranted);  // its maker's own shout
	CHECK(!book.Lent(OLD));
}

TEST("lent dragon, books: under its new key it is as hurt, as dead, as ridden, as tamed and as much on its mind as it was, and nothing is left of the old")
{
	NpcBook::Book npcs;
	(void)npcs.Claim(2, { OLD, Why::kTame }, T, 0, true);
	npcs.Rename(OLD, NEW);
	CHECK(npcs.Owner(OLD) == 0u);
	CHECK(npcs.Owner(NEW) == 2u);
	CHECK(!npcs.Lent(NEW));

	TameBook::Book tames;
	tames.Give(2, OLD, T);
	tames.Rename(OLD, NEW);
	CHECK(tames.Who(OLD, T + 1s) == 0u);
	CHECK(tames.Who(NEW, T + 1s) == 2u);
	CHECK(tames.Size() == 1u);

	NpcFates::Book fates;
	(void)fates.Died(2, 2, { .key = OLD }, T);
	fates.Rename(OLD, NEW);
	CHECK(!fates.IsDead(OLD));
	CHECK(fates.IsDead(NEW));

	RideBook::Book rides;
	(void)rides.Take(2, { Protocol::Ride{ .player = 2, .mount = OLD, .on = true } }, [](const auto&) { return true; });
	rides.Rename(OLD, NEW);
	CHECK(!rides.On(2, OLD));
	CHECK(rides.On(2, NEW));

	MindBook::Book minds;
	Protocol::NpcMind mind{ .key = OLD };
	mind.effects.push_back({ .item = 0x12345, .base = 0x54321, .left = 60.0f });
	(void)minds.Said(2, 2, false, mind, T);
	minds.Rename(OLD, NEW);
	const auto kept = minds.All(T + 1s);
	REQUIRE(kept.size() == 1u);
	CHECK(kept[0].key == NEW);

	MadeBook::Book made;
	(void)made.Report(1, Dragon(OLD));
	made.Rename(Dragon(NEW, OLD));
	CHECK(!made.Find(OLD));
	CHECK(made.Was(NEW) == OLD);
	CHECK((made.All() == Mades{ Dragon(NEW, OLD) }));
	auto another = Dragon(OLD);
	another.source.x = 50000.0f;
	(void)made.Report(1, another);  // the number given out again
	CHECK(made.Was(NEW) == NpcKey{});
}

TEST("lent dragon, server: a friend's made dragon is tamed, a summon of theirs is not; its maker has it back once it is let go and not in a fight")
{
	Session s;
	s.In(1);
	s.In(2);
	s.Claim(1, Why::kHave);
	s.Quiet();
	s.Claim(2, Why::kTame);
	CHECK(HeardBy(s, 2).noTame);
	CHECK(HeardBy(s, 1).owners.empty());
	s.Says(1, Dragon(OLD));
	s.Quiet();
	s.Claim(2, Why::kTame);
	const auto heard = HeardBy(s, 1);
	CHECK((heard.owners == Owners{ { OLD, 2 } }));
	CHECK((heard.tamed == Owners{ { OLD, 2 } }));
	s.Claim(1, Why::kHave);
	CHECK((HeardBy(s, 1).owners == Owners{ { OLD, 2 } }));
	s.Claim(2, Why::kRelease);  // out of its loaded world
	s.Quiet();
	s.Claim(1, Why::kHave);
	const auto back = HeardBy(s, 2);
	CHECK((back.owners == Owners{ { OLD, 1 } }));
	CHECK((back.tamed == Owners{ { OLD, 2 } }));
	s.Quiet();
	s.Claim(2, Why::kTame);  // ... and in it again: what made it is known still
	CHECK((HeardBy(s, 1).owners == Owners{ { OLD, 2 } }));
}

TEST("lent dragon, server: its maker leaves: its tamer's game says it as its own, all hear the name before who runs it; one who joins before or after has it once")
{
	Session s;
	s.Tamed();
	s.fake->Drop(1);
	REQUIRE(s.fake->Settle());
	const auto left = HeardBy(s, 3);
	CHECK(left.gone.empty());
	CHECK(left.owners.empty());  // run on by player 2, under the old key
	s.In(4);
	const auto between = HeardBy(s, 4);
	CHECK((between.mades == Mades{ Dragon(OLD) }));
	CHECK((between.owners == Owners{ { OLD, 2 } }));
	(void)HeardBy(s, 2);

	s.Says(2, Dragon(NEW, OLD));
	CHECK((HeardBy(s, 2).answers == std::vector{ MadeVerdict::kShared }));
	for (const PeerId peer : { PeerId{ 3 }, PeerId{ 4 } }) {
		const auto heard = HeardBy(s, peer);
		CHECK((heard.mades == Mades{ Dragon(NEW, OLD) }));
		CHECK((heard.owners == Owners{ { NEW, 2 } }));
		CHECK((heard.tamed == Owners{ { NEW, 2 } }));
		CHECK(heard.gone.empty());
		REQUIRE(heard.order.size() == 2u);
		CHECK(heard.order[0] == MT::kNpcMades);
	}
	s.fake->Drop(4);
	s.fake->Drop(3);
	REQUIRE(s.fake->Settle());
	s.In(5);
	const auto after = HeardBy(s, 5);
	CHECK((after.mades == Mades{ Dragon(NEW, OLD) }));
	CHECK((after.owners == Owners{ { NEW, 2 } }));
}

TEST("lent dragon, server: said twice, it is passed on twice and answered twice, and nothing else is done")
{
	Session s;
	s.Tamed();
	s.fake->Drop(1);
	s.Says(2, Dragon(NEW, OLD));
	s.Quiet();
	s.Says(2, Dragon(NEW, OLD));
	CHECK((HeardBy(s, 2).answers == std::vector{ MadeVerdict::kShared }));
	const auto heard = HeardBy(s, 3);
	CHECK((heard.mades == Mades{ Dragon(NEW, OLD) }));
	CHECK((heard.owners == Owners{ { NEW, 2 } }));
}

TEST("lent dragon, server: a name is changed only by the game that runs it, to a key of its own that is free, once its maker's has it no more")
{
	Session s;
	s.Tamed();
	s.Says(2, Dragon(NEW, OLD));
	CHECK((HeardBy(s, 2).answers == std::vector{ MadeVerdict::kRefused }));  // its maker has it
	CHECK(HeardBy(s, 3).mades.empty());
	auto more = Dragon({ 0xFF000951, 2 });  // one more of player 2's own
	more.source.x = 50000.0f;
	s.Says(2, more);
	s.fake->Drop(1);
	s.Quiet();
	s.Says(3, Dragon({ 0xFF000777, 3 }, OLD));
	CHECK((HeardBy(s, 3).answers == std::vector{ MadeVerdict::kRefused }));
	s.Says(2, Dragon({ 0xFF000777, 3 }, OLD));  // not its own
	more.was = OLD;
	s.Says(2, more);  // of another NPC
	for (const auto& made : HeardBy(s, 3).mades) {
		CHECK(made.was == NpcKey{});
	}
	s.Quiet();
	s.Says(2, Dragon(NEW, OLD));
	CHECK((HeardBy(s, 3).mades == Mades{ Dragon(NEW, OLD) }));
	s.Quiet();
	auto next = Dragon({ 0xFF000952, 2 }, OLD);
	next.source.x = -50000.0f;
	s.Says(2, next);  // once: this one is new, and was nothing
	next.was = {};
	CHECK((HeardBy(s, 3).mades == Mades{ next }));
}

TEST("lent dragon, server: its maker's game says it gone: only its tamer's hears so, and it lives on under its new name")
{
	for (const bool byClaim : { true, false }) {
		Session s;
		s.Tamed();
		if (byClaim) {
			s.Claim(1, Why::kGone);
		} else {
			s.Says(1, Dragon(OLD, {}, Protocol::kMadeGone));
		}
		const auto told = HeardBy(s, 2);
		CHECK((told.gone == Keys{ OLD }));
		CHECK((told.owners == Owners{ { OLD, 2 } }));
		CHECK((told.tamed == Owners{ { OLD, 2 } }));
		const auto other = HeardBy(s, 3);
		CHECK(other.gone.empty());
		CHECK(other.mades.empty());
		s.Says(2, Dragon(NEW, OLD));
		CHECK((HeardBy(s, 1).mades == Mades{ Dragon(NEW, OLD) }));
		CHECK((HeardBy(s, 3).owners == Owners{ { NEW, 2 } }));
	}
}

TEST("lent dragon, server: named by nobody in time it is gone, at once when its tamer leaves or lets it unload")
{
	Session s(1s);
	s.Tamed();
	s.fake->Drop(1);
	s.Quiet();
	std::this_thread::sleep_for(1500ms);
	const auto late = HeardBy(s, 3);
	CHECK((late.owners == Owners{ { OLD, 0 } }));
	CHECK(late.gone.empty());
	s.Says(2, Dragon(NEW, OLD));  // too late for its name: a new one, that was nothing
	CHECK((HeardBy(s, 3).mades == Mades{ Dragon(NEW) }));

	Session gone(1s);
	gone.Tamed();
	gone.Claim(1, Why::kGone);
	gone.Quiet();
	std::this_thread::sleep_for(1500ms);
	CHECK((HeardBy(gone, 3).gone == Keys{ OLD }));

	for (const bool leaves : { true, false }) {
		Session both;
		both.Tamed();
		both.fake->Drop(1);
		both.Quiet();
		if (leaves) {
			both.fake->Drop(2);
		} else {
			both.Claim(2, Why::kRelease);
		}
		CHECK((HeardBy(both, 3).owners == Owners{ { OLD, 0 } }));
		both.In(4);
		CHECK(HeardBy(both, 4).mades.empty());
	}
}

TEST("lent dragon, server: let go of by its tamer's game and run by nobody, it is its maker's for a while and then anybody's who has a copy")
{
	Session s(10s, 1s);
	s.Tamed();
	s.Claim(2, Why::kRelease);
	s.Quiet();
	const NpcKey copy{ 0xFF000777, 3 };
	s.Says(3, Dragon(copy));
	CHECK((HeardBy(s, 3).answers == std::vector{ MadeVerdict::kTwin }));
	std::this_thread::sleep_for(1500ms);
	s.Says(3, Dragon(copy));
	CHECK((HeardBy(s, 3).answers == std::vector{ MadeVerdict::kShared }));
	s.Says(1, Dragon(OLD));  // its maker comes near again: the same one
	CHECK((HeardBy(s, 1).answers == std::vector{ MadeVerdict::kTwin }));

	Session back(10s, 1s);
	back.Tamed();
	back.fake->Drop(2);  // its tamer leaves
	back.Quiet();
	back.Claim(1, Why::kHave);
	CHECK((HeardBy(back, 3).owners == Owners{ { OLD, 1 } }));
	std::this_thread::sleep_for(1500ms);
	back.In(4);
	CHECK((HeardBy(back, 4).mades == Mades{ Dragon(OLD) }));
}

TEST("lent dragon, server: one whose tamer left, and that its maker's game doesn't run again, is anybody's who has a copy after a while")
{
	Session s(10s, 1s);
	s.Tamed();
	s.fake->Drop(2);
	s.Quiet();
	const NpcKey copy{ 0xFF000777, 3 };
	s.Says(3, Dragon(copy));
	CHECK((HeardBy(s, 3).answers == std::vector{ MadeVerdict::kTwin }));
	std::this_thread::sleep_for(1500ms);
	s.Says(3, Dragon(copy));
	CHECK((HeardBy(s, 3).answers == std::vector{ MadeVerdict::kShared }));
}

TEST("lent dragon, server: one that goes with its maker, out of its tamer's loaded world, keeps its tamer from no other")
{
	Session s;
	s.Tamed();
	s.Claim(2, Why::kRelease);
	s.fake->Drop(1);
	s.Quiet();
	const NpcKey placed{ 0x000FDBAF, 0 };
	s.Claim(2, Why::kTame, placed);
	const auto heard = HeardBy(s, 2);
	CHECK(!heard.noTame);
	CHECK((heard.tamed == Owners{ { placed, 2 } }));
}

TEST("lent dragon, server: a friend's kept copy and its maker's own are one, wherever each stands")
{
	const auto far = [](NpcMade a_made) {
		a_made.source.x += 40000.0f;
		return a_made;
	};
	const NpcKey copy{ 0xFF000777, 3 };
	const NpcKey third{ 0xFF000778, 2 };
	{
		// The kept one first: its maker's shows it, and another friend's copy too.
		Session s(10s, 1s);
		s.Tamed();
		s.Claim(2, Why::kRelease);
		std::this_thread::sleep_for(1500ms);
		s.Quiet();
		s.Says(3, far(Dragon(copy, OLD)));
		CHECK((HeardBy(s, 3).answers == std::vector{ MadeVerdict::kShared }));
		CHECK((HeardBy(s, 2).mades == Mades{ far(Dragon(copy, OLD)) }));
		s.Says(1, Dragon(OLD));
		CHECK((HeardBy(s, 1).answers == std::vector{ MadeVerdict::kTwin }));
		s.Says(2, Dragon(third, OLD));
		CHECK((HeardBy(s, 2).answers == std::vector{ MadeVerdict::kTwin }));
		// It ends there: its maker's own is one of its own again.
		auto gone = far(Dragon(copy));
		gone.source.flags = static_cast<std::uint8_t>(gone.source.flags | Protocol::kMadeGone);
		s.Says(3, gone);
		s.Quiet();
		s.Says(1, Dragon(OLD));
		CHECK((HeardBy(s, 1).answers == std::vector{ MadeVerdict::kShared }));
	}
	{
		// Its maker first: the friend's shows that.
		Session s(10s, 1s);
		s.Tamed();
		s.Claim(2, Why::kRelease);
		std::this_thread::sleep_for(1500ms);
		s.Quiet();
		s.Says(1, Dragon(OLD));
		CHECK((HeardBy(s, 1).answers == std::vector{ MadeVerdict::kShared }));
		s.Says(3, far(Dragon(copy, OLD)));
		CHECK((HeardBy(s, 3).answers == std::vector{ MadeVerdict::kTwin }));
	}
	{
		// Its maker left meanwhile: nobody's old name counts, and an NPC of another kind is never one with it.
		Session s(10s, 1s);
		s.Tamed();
		s.Claim(2, Why::kRelease);
		std::this_thread::sleep_for(1500ms);
		s.Quiet();
		s.Says(3, far(Dragon(copy, OLD)));
		static_cast<void>(HeardBy(s, 3));
		auto other = Dragon(OLD);
		other.source.body ^= 1;
		s.Says(1, other);
		CHECK((HeardBy(s, 1).answers == std::vector{ MadeVerdict::kShared }));
	}
}

TEST("lent dragon: what a let go one was is forgotten once its maker's world has it no more, or its maker leaves")
{
	const NpcKey copy{ 0xFF000777, 3 };
	const auto   letGo = [] {
		MadeBook::Book book;
		static_cast<void>(book.Report(1, Dragon(OLD)));
		book.LetGo(OLD);
		return book;
	};
	auto far = Dragon(OLD);
	far.source.x += 40000.0f;
	{
		auto book = letGo();
		CHECK(book.Report(3, Dragon(copy, OLD)).verdict == MadeVerdict::kShared);
		CHECK(book.Report(1, far).verdict == MadeVerdict::kTwin);  // the same one still
	}
	{
		auto book = letGo();
		auto gone = Dragon(OLD);
		gone.source.flags = Protocol::kMadeGone;
		CHECK(!book.Gone(1, gone));
		CHECK(book.Report(3, Dragon(copy, OLD)).verdict == MadeVerdict::kShared);
		CHECK(book.Report(1, far).verdict == MadeVerdict::kShared);  // another one, under its id
	}
	{
		auto book = letGo();
		static_cast<void>(book.Leave(1));
		CHECK(book.Report(3, Dragon(copy, OLD)).verdict == MadeVerdict::kShared);
		CHECK(book.Report(1, far).verdict == MadeVerdict::kShared);  // its maker back, with another
	}
}

TEST("lent dragon: asked back by its maker's game once it is tame no more, and not all the time")
{
	using namespace NpcRules;
	const auto T0 = Clock::time_point{} + 1h;
	Facts      facts{ .owner = Owner::kOther, .spawn = true };
	CHECK(Decide(facts, T0) == Ask::kNone);  // a summon, say: nobody else can run it
	facts.lentOut = facts.tamed = true;
	CHECK(Decide(facts, T0) == Ask::kNone);
	facts.tamed = false;
	CHECK(Decide(facts, T0) == Ask::kHave);
	facts.lastClaim = T0;
	CHECK(Decide(facts, T0 + BACK_EVERY - 1ms) == Ask::kNone);
	CHECK(Decide(facts, T0 + BACK_EVERY) == Ask::kHave);
}

TEST("lent dragon: its rules in a game")
{
	const auto T0 = LentRules::Clock::time_point{} + 1h;
	CHECK(LentRules::Ours(OLD, 1));
	CHECK(!LentRules::Ours(OLD, 2));
	CHECK(LentRules::Friends(OLD, 2));
	CHECK(!LentRules::Friends(OLD, 1));
	const NpcKey placed{ 0x000FDBAF, 0 };
	CHECK(!LentRules::Friends(placed, 2));
	CHECK(!LentRules::Ours(placed, 0));

	CHECK(LentRules::GoesBack(OLD, 2));
	CHECK(!LentRules::GoesBack(OLD, 1));  // its maker's own word: a friend may keep it at once
	CHECK(!LentRules::GoesBack(OLD, 0));
	CHECK(!LentRules::GoesBack(placed, 2));
	CHECK(LentRules::HAND_BACK > MadeBook::BACK_WAIT);
	CHECK(LentRules::OLD_NAME < MadeBook::RENAME_WAIT);

	using LentRules::Unseen;
	CHECK(LentRules::WhenUnseen(false, false, true) == Unseen::kForget);
	CHECK(LentRules::WhenUnseen(false, true, false) == Unseen::kForget);
	CHECK(LentRules::WhenUnseen(true, false, false) == Unseen::kTakeOut);
	CHECK(LentRules::WhenUnseen(true, true, false) == Unseen::kStay);
	CHECK(LentRules::WhenUnseen(true, false, true) == Unseen::kStay);

	LentRules::OldNames names;
	names.Add(OLD, T0);
	CHECK(names.Has(OLD, T0 + LentRules::OLD_NAME - 1ms));
	CHECK(!names.Has(OLD, T0 + LentRules::OLD_NAME));
	CHECK(!names.Has(NEW, T0));
}

TEST("lent dragon: one of ours that dies in the game of who tamed it dies here too, once")
{
	CopyHealth::SessionDead dead;
	const Protocol::NpcDeath death{ .key = OLD, .killer = 3 };
	CHECK(!dead.Word(death, 1));  // our own word come back
	CHECK(dead.Word(death, 1, 0, true));
	CHECK(!dead.Born(OLD, CopyHealth::DeadLooks::kRisen, 1));          // no new one under its id
	CHECK(dead.Kills(OLD, CopyHealth::DeadLooks::kRisen, true));       // the host's too: no save's word
	dead.Ended(OLD);
	CHECK(!dead.Kills(OLD, CopyHealth::DeadLooks::kRisen, true));
	CHECK(dead.Word(death, 2));
	dead.Rename(OLD, NEW);
	CHECK(!dead.dead.contains(OLD));
	CHECK(dead.dead.at(NEW).key == NEW);
	CHECK(dead.dead.at(NEW).killer == 3);
}

TEST("lent dragon: its states and the loot of its body go on under a new name")
{
	NpcRules::Sequences numbers;
	for (int i = 0; i < 5; ++i) {
		static_cast<void>(numbers.Next(OLD));
	}
	static_cast<void>(numbers.Next(NEW));
	numbers.Rename(OLD, NEW);
	CHECK(numbers.Next(NEW) == 6u);  // no copy refuses it for being older
	CHECK(numbers.Next(OLD) == 1u);

	LootRules::SpawnBook                  book;
	const LootRules::SpawnBook::Key       old{ OLD.id, OLD.spawner };
	const LootRules::SpawnBook::Key       now{ NEW.id, NEW.spawner };
	const LootRules::SpawnBook::Copy      body{ 0xFF000123, 77 };
	Protocol::LootEntry                   move;
	move.holderId = OLD.id;
	move.spawner = OLD.spawner;
	move.itemId = 0xF;
	move.count = -5;
	move.number = 9;
	CHECK(book.Add(move, body));
	book.Rename(old, now);
	CHECK(book.On(old).id == 0u);
	CHECK((book.On(now) == body));
	CHECK(book.Sync(now, body).empty());  // made there already
	move.holderId = NEW.id;
	move.spawner = NEW.spawner;
	CHECK(!book.Add(move, body));  // the same move, heard again
	{
		LootRules::SpawnBook read;
		static_cast<void>(read.Keep(old, body, {}, {}));
		read.Rename(old, now);
		CHECK(read.Held(old, { 0xFF000124, 78 }) == nullptr);
		CHECK(read.Held(now, { 0xFF000124, 78 }) != nullptr);  // what lay on it is its next copy's too
	}
	const auto again = book.Sync(now, { 0xFF000124, 78 });
	CHECK(again.size() == 1u);
	CHECK((!again.empty() && again[0].holderId == NEW.id && again[0].spawner == NEW.spawner));
}

TEST("lent dragon, server: its maker back at that moment gets no new one under the old key until nobody can take the two for one")
{
	Session s(2s);
	REQUIRE(s.Join(1, Fixture::MakeHello("Player 1", 77)));
	s.In(2);
	s.In(3);
	s.Says(1, Dragon(OLD));
	s.Claim(2, Why::kTame);
	s.fake->Drop(1);
	REQUIRE(s.fake->Settle());
	const auto back = s.Join(4, Fixture::MakeHello("Player 1", 77));
	REQUIRE(back);
	s.Quiet();
	const NpcKey again{ OLD.id, back->playerId };
	REQUIRE(again == OLD);  // a player who comes back has the id they had
	s.Claim(4, Why::kHave);
	CHECK((HeardBy(s, 4).owners == Owners{ { OLD, 2 } }));
	s.Says(4, Dragon(OLD));
	CHECK((HeardBy(s, 4).answers == std::vector{ MadeVerdict::kFull }));
	s.Says(2, Dragon(NEW, OLD));
	s.Quiet();
	s.Says(4, Dragon(OLD));
	CHECK((HeardBy(s, 4).answers == std::vector{ MadeVerdict::kFull }));
	s.Claim(4, Why::kHave);
	CHECK((HeardBy(s, 4).owners == Owners{ { OLD, 0 } }));
	std::this_thread::sleep_for(2500ms);
	auto another = Dragon(OLD);
	another.source.x = 50000.0f;
	s.Says(4, another);
	CHECK((HeardBy(s, 4).answers == std::vector{ MadeVerdict::kShared }));
	CHECK((HeardBy(s, 3).mades.back() == another));
	s.In(5);
	for (const auto& made : HeardBy(s, 5).mades) {
		CHECK(made.was == NpcKey{});  // the old key is another's
	}
}

TEST("lent dragon, server: a dead one stays dead under its new name, and what was taken from it is taken, said by the old name as well")
{
	Session s;
	s.Tamed();
	s.Say(2, Protocol::NpcDeaths{ .deaths = { Protocol::NpcDeath{ .key = OLD } } });
	const auto take = [&](PeerId a_peer, NpcKey a_holder, std::uint32_t a_item) {
		Protocol::LootBatch batch;
		batch.entries = { Protocol::LootEntry{ .holderId = a_holder.id, .itemId = a_item, .count = 1, .spawner = a_holder.spawner } };
		s.Say(a_peer, batch);
	};
	take(3, OLD, 0x3ADA3);
	s.fake->Drop(1);
	s.Says(2, Dragon(NEW, OLD));
	s.Says(2, Dragon(NEW, OLD));  // a dead one is in no book of made ones: known by its name all the same
	s.Quiet();
	take(3, OLD, 0x3ADA4);
	const auto heard = HeardBy(s, 2);
	REQUIRE(heard.loot.size() == 1u);
	CHECK(heard.loot[0].holderId == NEW.id);
	CHECK(heard.loot[0].spawner == NEW.spawner);
	s.In(4);
	s.Say(4, Protocol::LootAsk{});
	const auto joiner = HeardBy(s, 4);
	CHECK(joiner.dead == Keys{ NEW });
	CHECK(joiner.mades.empty());
	REQUIRE(joiner.loot.size() == 2u);
	for (const auto& move : joiner.loot) {
		CHECK((NpcKey{ move.holderId, move.spawner } == NEW));
	}
}
