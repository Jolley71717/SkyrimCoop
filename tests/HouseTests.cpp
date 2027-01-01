// Who may use a house's chests: what goes back to a friend a chest closes to (src/game/HouseRules.h), and the server's book
// of owners and rights (common/HouseBook.h).

#include "Settings.h"
#include "ServerFixture.h"
#include "game/HouseNews.h"
#include "game/MenuModel.h"
#include "Test.h"

#include "HouseBook.h"
#include "game/HouseRules.h"
#include "game/LootRules.h"

#include <span>

using namespace std::chrono_literals;
using HouseRules::PutBook;
using HouseRules::Stack;

TEST("house rules: what a chest and our player owe each other waits while the chest is not in memory")
{
	using HouseRules::Owing;
	using HouseRules::OwingAt;
	CHECK(OwingAt(false, false, false, false) == Owing::kWait);  // its cell is unloaded: not let go of
	CHECK(OwingAt(false, true, false, false) == Owing::kDrop);   // no such chest, ever
	CHECK(OwingAt(true, false, false, false) == Owing::kWait);
	CHECK(OwingAt(true, false, true, true) == Owing::kWait);  // its menu is up
	CHECK(OwingAt(true, false, true, false) == Owing::kPay);
}

namespace
{
	constexpr std::uint32_t CHEST = 0x0010A2B3, OTHER = 0x0010A2B4;
	constexpr Stack         SWORD{ { 0x00012EB7, 0x1234 }, 1 };  // tempered
	constexpr Stack         PLAIN{ { 0x00012EB7, 0 }, 1 };
	constexpr Stack         BOOKS{ { 0x0001ACB1, 0 }, 3 };

	// A friend's world as far as it matters: their bag, their copy of the chest, and the book, saved and loaded together.
	struct World
	{
		std::map<HouseRules::Kind, std::uint32_t> bag;
		std::map<HouseRules::Kind, std::uint32_t> chest;
		PutBook                                   book;

		[[nodiscard]] std::vector<Stack> There() const
		{
			std::vector<Stack> out;
			for (const auto& [kind, count] : chest) {
				out.push_back({ kind, count });
			}
			return out;
		}
		void Put(const Stack& a_stack)
		{
			bag[a_stack.kind] -= a_stack.count;
			chest[a_stack.kind] += a_stack.count;
			CHECK(book.Put(CHEST, a_stack));
		}
		// The chest is closed to them: a_most of the stacks go back before something cuts it short.
		void Close(std::size_t a_most = 100)
		{
			(void)book.Read(CHEST, There());
			for (const auto& stack : book.HandBack(CHEST, There())) {
				if (a_most-- == 0) {
					return;
				}
				chest[stack.kind] -= stack.count;
				bag[stack.kind] += stack.count;
				book.Took(CHEST, stack);
			}
		}
	};

	World Friend()
	{
		World world;
		world.bag = { { SWORD.kind, 1 }, { BOOKS.kind, 3 } };
		return world;
	}

	constexpr std::uint32_t ADA = 0xA, BEN = 0xB, CLEO = 0xC;
	constexpr std::uint32_t BREEZEHOME = 0x000165A3, HJERIM = 0x000165A7, FARM = 0x01003210;

	Houses::Book::Owner Owner(Houses::Rule a_rule, std::set<std::uint32_t> a_chosen = {})
	{
		return { "Ada", { BREEZEHOME }, a_rule, std::move(a_chosen) };
	}
}

// ---- what goes back -------------------------------------------------------------------------------------------

TEST("house: closed to a friend, the chest gives back what only their game has there, once however often it closes")
{
	auto world = Friend();
	world.chest[PLAIN.kind] = 1;  // a plain one of the same sword, the house's
	world.Put(SWORD);
	world.Put(BOOKS);
	world.Close();
	CHECK(world.bag[SWORD.kind] == 1);
	CHECK(world.bag[BOOKS.kind] == 3);
	CHECK(world.bag[PLAIN.kind] == 0);
	CHECK(world.book.Size() == 0);
	world.chest[SWORD.kind] = 1;  // one of the house's own since
	world.Close();
	CHECK(world.bag[SWORD.kind] == 1);
}

TEST("house: a save from before the put, or from before it went back, is whole by itself")
{
	auto world = Friend();
	const auto before = world;
	world.Put(SWORD);
	const auto stored = world;
	world.Close();
	world = before;
	world.Close();
	CHECK(world.bag[SWORD.kind] == 1);
	CHECK(world.chest[SWORD.kind] == 0);
	world = stored;
	world.Close();
	CHECK(world.bag[SWORD.kind] == 1);
	CHECK(world.chest[SWORD.kind] == 0);
}

TEST("house: what is no longer in the chest is not made again, and what is left of it goes back")
{
	auto world = Friend();
	world.Put(BOOKS);
	world.chest[BOOKS.kind] = 1;  // two of them taken out meanwhile, whoever did
	world.Close();
	CHECK(world.bag[BOOKS.kind] == 1);
	CHECK(world.book.Size() == 0);
	world.Put({ BOOKS.kind, 1 });
	world.chest.clear();
	world.Close();
	CHECK(world.bag[BOOKS.kind] == 0);
}

TEST("house: the house's own things stay in the chest, more of the same kind and a plain one of a tempered sword")
{
	auto world = Friend();
	world.chest = { { BOOKS.kind, 2 }, { PLAIN.kind, 1 } };
	world.Put(BOOKS);
	world.Put(SWORD);
	world.chest[SWORD.kind] = 0;  // taken out meanwhile; the plain one is not it
	world.Close();
	CHECK(world.bag[BOOKS.kind] == 3);
	CHECK(world.chest[BOOKS.kind] == 2);
	CHECK(world.bag[PLAIN.kind] == 0);
	CHECK(world.chest[PLAIN.kind] == 1);
	CHECK(world.bag[SWORD.kind] == 0);
}

TEST("house: a load or the session's end halfway leaves the rest remembered, and nothing goes back twice")
{
	auto world = Friend();
	world.Put(SWORD);
	world.Put(BOOKS);
	world.Close(1);
	CHECK(world.book.Size() == 1);
	const auto halfway = world;  // saved so, by a quicksave or as the game is left
	for (auto again : { world, halfway }) {
		again.Close();
		CHECK(again.bag[SWORD.kind] == 1);
		CHECK(again.bag[BOOKS.kind] == 3);
		CHECK(again.chest[SWORD.kind] + again.chest[BOOKS.kind] == 0);
	}
}

TEST("house: what the friend takes out themselves is forgotten, each chest and kind by itself")
{
	PutBook book;
	CHECK(book.Put(CHEST, BOOKS));
	CHECK(book.Put(CHEST, BOOKS));
	CHECK(book.Put(OTHER, SWORD));
	book.Took(CHEST, { BOOKS.kind, 2 });
	book.Took(CHEST, SWORD);
	CHECK(book.Count(CHEST, BOOKS.kind) == 4);
	CHECK(book.Count(OTHER, SWORD.kind) == 1);
	CHECK((book.Chests() == std::vector<std::uint32_t>{ CHEST, OTHER }));
	book.Took(CHEST, { BOOKS.kind, 9 });
	CHECK(book.Count(CHEST, BOOKS.kind) == 0);
	CHECK(book.Size() == 1);
	CHECK(book.Put(OTHER, { SWORD.kind, HouseRules::MAX_COUNT }));
	CHECK(book.Count(OTHER, SWORD.kind) == HouseRules::MAX_COUNT);
}

TEST("house: a chest that reads as empty forgets nothing, and one read whole forgets what is gone, so no later thing goes for it")
{
	PutBook book;
	book.Put(CHEST, BOOKS);
	book.Put(CHEST, SWORD);
	book.Put(OTHER, BOOKS);
	CHECK(book.Read(CHEST, {}) == 2);
	const Stack nothing{ PLAIN.kind, 0 };
	CHECK(book.Read(CHEST, { &nothing, 1 }) == 2);
	CHECK(book.Size() == 3);
	const std::vector<Stack> two{ { BOOKS.kind, 1 }, PLAIN };  // the sword gone, a plain one there; two books gone
	CHECK(book.Read(CHEST, two) == 0);
	CHECK(book.Count(CHEST, BOOKS.kind) == 1);
	CHECK(book.Count(CHEST, SWORD.kind) == 0);
	const std::vector<Stack> later{ { BOOKS.kind, 9 }, SWORD };  // others' since
	CHECK((book.HandBack(CHEST, later) == std::vector<Stack>{ { BOOKS.kind, 1 } }));
	CHECK(book.Count(OTHER, BOOKS.kind) == 3);
}

TEST("house: a thing whose mark has changed goes back when it is the only one it can be, and stays remembered when it isn't")
{
	const Stack changed{ { SWORD.kind.item, 0x9999 }, 1 };
	const Stack another{ { SWORD.kind.item, 0x7777 }, 1 };
	PutBook     book;
	book.Put(CHEST, SWORD);
	const std::vector<Stack> both{ changed, another, PLAIN };
	CHECK(book.Read(CHEST, both) == 1);
	CHECK(book.HandBack(CHEST, both).empty());
	CHECK(book.Count(CHEST, SWORD.kind) == 1);
	auto known = book;
	known.Put(CHEST, another);  // accounted for: the other one is ours too
	CHECK(known.Read(CHEST, both) == 0);
	CHECK(known.HandBack(CHEST, both).size() == 2);
	const std::vector<Stack> one{ changed, PLAIN };
	CHECK(book.Read(CHEST, one) == 0);
	CHECK((book.HandBack(CHEST, one) == std::vector<Stack>{ changed }));
}

TEST("house: what a script moves to another chest is remembered there, as far as it was ours and went along")
{
	PutBook book;
	book.Put(CHEST, BOOKS);
	book.Put(CHEST, SWORD);
	book.Put(CHEST, PLAIN);
	const std::vector<Stack> left{ { BOOKS.kind, 1 }, PLAIN };
	book.Followed(CHEST, OTHER, BOOKS.kind.item, 2, left);
	book.Followed(CHEST, OTHER, SWORD.kind.item, 1, left);
	CHECK(book.Count(CHEST, BOOKS.kind) == 1);
	CHECK(book.Count(OTHER, BOOKS.kind) == 2);
	CHECK(book.Count(OTHER, SWORD.kind) == 1);
	CHECK(book.Count(CHEST, PLAIN.kind) == 1);
	book.Followed(CHEST, CHEST, PLAIN.kind.item, 1, {});
	CHECK(book.Count(CHEST, PLAIN.kind) == 1);
	book.Followed(CHEST, OTHER, 0x999, 9, {});
	CHECK(book.Size() == 4);
	book.Forget(OTHER);
	CHECK(book.Size() == 2);
}

TEST("house: what our hand moves is told by what the chest holds, less what the session was told")
{
	using Change = HouseRules::HandWatch::Change;
	HouseRules::HandWatch watch;
	watch.Opened(CHEST, std::vector<Stack>{ { BOOKS.kind, 5 }, PLAIN });
	CHECK(watch.Chest() == CHEST);
	watch.Reported({ BOOKS.kind, 2 }, true);
	watch.Reported(PLAIN, false);
	const std::vector<Stack> after{ { BOOKS.kind, 3 }, { PLAIN.kind, 2 }, SWORD };
	CHECK((watch.Settle(after) == std::vector<Change>{ { SWORD, false } }));
	CHECK(watch.Settle(after).empty());
	CHECK((watch.Settle(std::vector<Stack>{ { PLAIN.kind, 2 }, SWORD }) == std::vector<Change>{ { { BOOKS.kind, 3 }, true } }));
	watch.Shut();
	CHECK(watch.Chest() == 0);
}

TEST("house: a stack's mark is 0 for a plain one alone, and tells apart all that a player would miss")
{
	using HouseRules::Mark;
	using HouseRules::Traits;
	CHECK(Mark({}) == 0);
	CHECK(Mark({ .health = 1.004f }) == 0);  // no temper to speak of
	const std::vector<Traits> all{ {}, { .name = "Ada's" }, { .health = 1.1f }, { .health = 1.2f }, { .enchantment = { 5 } }, { .enchantment = { 5, 6 } }, { .poison = { 5 } },
		{ .soul = 1 }, { .soul = 5 }, { .stolenFrom = 0x13479 }, { .quest = true }, { .enchantment = { 5 }, .poison = { 6 } } };
	std::set<std::uint64_t> marks;
	for (const auto& traits : all) {
		marks.insert(Mark(traits));
	}
	CHECK(marks.size() == all.size());
	CHECK(Mark({ .name = "a", .soul = 2 }) == Mark({ .name = "a", .soul = 2 }));
	// Our own sword out of a friend's chest comes out marked as stolen from them: the same sword, however often it goes in and out.
	CHECK(Mark({ .health = 1.2f, .stolenFrom = 0x13479 }) == Mark({ .health = 1.2f }));
	CHECK(Mark({ .stolenFrom = 0x13479 }) != Mark({ .stolenFrom = 0x1347A }));
}

TEST("house: a full book says so, and takes more of what it holds")
{
	PutBook book;
	for (std::uint32_t i = 1; i <= HouseRules::MAX_PUTS; ++i) {
		REQUIRE(book.Put(CHEST, { { i, 0 }, 1 }));
	}
	CHECK(!book.Put(CHEST, { { HouseRules::MAX_PUTS + 1, 0 }, 1 }));
	CHECK(book.Put(CHEST, { { 1, 0 }, 1 }));
}

TEST("house: the co-save brings the book back, without what a plugin took along, and a broken record brings none")
{
	PutBook book;
	book.Put(CHEST, SWORD);
	book.Put(CHEST, BOOKS);
	book.Put(OTHER, BOOKS);
	const auto bytes = book.Bytes();
	const auto same = [](std::uint32_t a_id) { return a_id; };
	PutBook    read;
	REQUIRE(read.Load(bytes, same));
	CHECK(read.Bytes() == bytes);
	REQUIRE(read.Load(bytes, [](std::uint32_t a_id) { return a_id == OTHER ? 0 : a_id; }));
	CHECK(read.Size() == 2);
	auto broken = bytes;
	broken.pop_back();
	CHECK(!read.Load(broken, same));
	CHECK(read.Size() == 0);
	broken = bytes;
	broken[0] = 200;
	CHECK(!read.Load(broken, same));
	CHECK(!read.Load({}, same));
}

TEST("house: only a put no other game has is remembered, and a refused take goes back as far as it is still there")
{
	CHECK(HouseRules::Remembers(true, false, false));
	CHECK(!HouseRules::Remembers(true, false, true));
	CHECK(!HouseRules::Remembers(true, true, false));
	CHECK(!HouseRules::Remembers(false, false, false));
	CHECK(HouseRules::PutBack(5, 9) == 5);
	CHECK(HouseRules::PutBack(5, 2) == 2);
	CHECK(HouseRules::PutBack(5, 0) == 0);
	CHECK(HouseRules::PutBack(5, -1) == 0);
}

TEST("house: another player's take comes out of what isn't our player's own there")
{
	// Ben's copy of Ada's chest: 1000 of the house's gold and 100 only his game has. Ada takes all of hers.
	using HouseRules::ForOthers;
	CHECK(ForOthers({ { 0, 1100 } }, { { 0, 100 } }) == 1000);
	CHECK(ForOthers({ { 0, 100 } }, { { 0, 100 } }) == 0);
	CHECK(ForOthers({ { 0, 50 } }, { { 0, 100 } }) == 0);
	CHECK(ForOthers({ { 0, 50 } }, {}) == 50);
	CHECK(ForOthers({ { 0, 50 } }, { { 0, -1 } }) == 50);
	CHECK(LootRules::TakeHere(1000, ForOthers({ { 0, 600 } }, { { 0, 100 } })) == 500);
	// Clean and stolen ones each by themselves: the book's 10 clean ones, of which 5 are left, are none of the 5 stolen.
	constexpr std::uint32_t FROM = 0x13479;
	CHECK(ForOthers({ { 0, 5 }, { FROM, 5 } }, { { 0, 10 } }) == 5);
	CHECK(ForOthers({ { 0, 5 }, { FROM, 5 } }, { { 0, 2 }, { FROM, 9 } }) == 3);
}

TEST("house: a friend's take of their own things is not told, so a load after it brings back all of theirs and none of the owner's is gone")
{
	// Ben put 10 gold into Ada's chest while alone; Ada has 10 of her own there, which his copy has as well or not.
	using Ledger = LootRules::Ledger;
	using E = Protocol::LootEntry;
	constexpr HouseRules::Kind GOLD{ 0xF, 0 };
	for (const std::int64_t hers : { 0, 10 }) {
		PutBook saved;
		CHECK(saved.Put(CHEST, { GOLD, 10 }));
		auto       book = saved;
		const auto told = 10 - book.TookOwn(CHEST, { GOLD, 10 }, hers);
		CHECK(told == hers);  // with hers there it is hers that he takes first, and his stay
		CHECK(book.Count(CHEST, GOLD) == hers);
		std::int64_t ada = 10 - told;
		// He loads the save of before it: the session's word on what he told is all there is to undo.
		Ledger ledger;
		ledger.Loaded({ 7, 1 });
		std::vector<E> log;
		if (told != 0) {
			auto take = ledger.Sent({ .holderId = CHEST, .itemId = GOLD.item, .count = told, .kind = E::kTake }, {});
			take.playerId = BEN;
			take.number = 1;
			log.push_back(take);
		}
		ledger.Loaded({ 7, 1 });
		ledger.Begin();
		const auto ask = ledger.AskDue();
		REQUIRE(ask);
		const auto have = [&](const E&) -> std::optional<std::int64_t> { return HouseRules::ForOthers({ { 0, 10 + hers } }, { { 0, saved.Count(CHEST, GOLD) } }); };
		REQUIRE(ledger.CatchUp(log, { .ask = ask->ask, .logId = 7, .from = 1, .next = static_cast<std::uint32_t>(1 + log.size()) }, BEN, have));
		for (const auto& back : ledger.TakeBack()) {
			CHECK(back.kind == E::kPut);
			ada += back.count;
		}
		CHECK(ada == 10);
	}
}

TEST("house: takes read after the last of them was made leave the book as many as the chest has, whichever is read first")
{
	constexpr HouseRules::Kind GOLD{ 0xF, 0 };
	for (const bool turned : { false, true }) {
		PutBook book;
		CHECK(book.Put(CHEST, { GOLD, 10 }));
		// 25 there, 10 of them ours: 7 and 12 are taken, 6 are left.
		const auto own = book.TookOwn(CHEST, { GOLD, turned ? 12u : 7u }, 6) + book.TookOwn(CHEST, { GOLD, turned ? 7u : 12u }, 6);
		CHECK(own == 4);
		CHECK(book.Count(CHEST, GOLD) == 6);
	}
	PutBook book;
	CHECK(book.TookOwn(CHEST, { GOLD, 5 }, 0) == 0);  // none is ours
	CHECK(book.Put(CHEST, { GOLD, 10 }));
	CHECK(book.TookOwn(OTHER, { GOLD, 5 }, 0) == 0);
	CHECK(book.TookOwn(CHEST, { { 0xF, 0x77 }, 5 }, 0) == 0);  // another kind
	CHECK(book.TookOwn(CHEST, { GOLD, 5 }, -1) == 5);
	CHECK(book.Count(CHEST, GOLD) == 5);
}

TEST("house: a put a script makes while the menu shows the chest is remembered once")
{
	HouseRules::HandWatch watch;
	PutBook               book;
	watch.Opened(CHEST, {});
	CHECK(HouseRules::Unwatched({ .count = 3 }) == 3);
	CHECK(book.Put(CHEST, BOOKS));
	watch.Reported(BOOKS, false);
	const std::vector<Stack> there{ BOOKS, SWORD };  // and a sword by hand
	for (const auto& change : watch.Settle(there)) {
		CHECK(!change.take);
		CHECK(book.Put(CHEST, change.stack));
	}
	CHECK(book.Count(CHEST, BOOKS.kind) == 3);
	CHECK(book.Count(CHEST, SWORD.kind) == 1);
}

TEST("house: a take leaves our player's own of each kind where they are, wherever the engine keeps them")
{
	constexpr std::uint32_t FROM = 0x13479;
	using LootRules::Stack;
	// 3 in no list, 4 clean in one, 5 stolen and a tempered one. Ours: 5 clean, 2 stolen.
	std::vector<Stack> stacks{ { 0, 4 }, { FROM, 5 }, { 0, 1, true } };
	std::int64_t       unlisted = 3;
	LootRules::Reserve(stacks, unlisted, { { 0, 5 }, { FROM, 2 } });
	CHECK(unlisted == 2);
	CHECK(stacks[0].count == 0u);
	CHECK(stacks[1].count == 3u);
	CHECK(stacks[2].count == 1u);
	CHECK((LootRules::NextStack(stacks, 9, FROM) == LootRules::Pick{ 1, 3 }));
	CHECK((LootRules::NextPlain(stacks, unlisted, 9) == LootRules::Pick{ LootRules::UNLISTED, 2 }));
	LootRules::Reserve(stacks, unlisted, { { FROM, 3 } });  // all of the stolen are ours: a take of one so marked gets a clean one
	CHECK(!LootRules::NextStack(stacks, 1, FROM));
	CHECK((LootRules::NextPlain(stacks, unlisted, 1) == LootRules::Pick{ LootRules::UNLISTED, 1 }));
	LootRules::Reserve(stacks, unlisted, { { 0, 7 } });
	CHECK(!LootRules::NextPlain(stacks, unlisted, 1));
}

TEST("house: a tempered thing put by hand is this game's own, and the plain one beside it the session's")
{
	constexpr LootRules::Holder CHEST_OF_A_HOUSE{ .kind = LootRules::HolderKind::kContainer, .house = true };
	HouseRules::HandWatch       watch;
	PutBook                     book;
	watch.Opened(CHEST, {});
	// As LootSync::Look tells the session of a put: what the hook read of the stack says whether it is a plain one.
	const auto put = [&](const Stack& a_stack, bool a_instance) {
		if (LootRules::Of(CHEST_OF_A_HOUSE, { .kind = LootRules::ItemKind::kWeapon, .instance = a_instance }, false) == LootRules::Scope::kShared) {
			watch.Reported(a_stack, false);
		}
	};
	put(PLAIN, false);
	put(SWORD, true);
	const std::vector<Stack> there{ PLAIN, SWORD };
	for (const auto& change : watch.Settle(there)) {
		CHECK(!change.take);
		book.Put(CHEST, change.stack);
	}
	CHECK((book.HandBack(CHEST, there) == std::vector<Stack>{ SWORD }));
}

TEST("house: a put no menu showed is remembered as it is read, less what the session has")
{
	using HouseRules::Unwatched;
	CHECK(Unwatched({ .count = 5 }) == 5u);
	CHECK(Unwatched({ .count = 5, .reported = 5 }) == 0u);
	CHECK(Unwatched({ .count = 5, .reported = 2 }) == 3u);
	CHECK(Unwatched({ .count = 5, .watched = true }) == 0u);
	CHECK(Unwatched({ .count = 5, .keepsOwn = true }) == 0u);  // where a jail or a trial puts all they carry
	CHECK(Unwatched({ .count = 1, .quest = true }) == 0u);
	// "Store all" beside a menu that saw it too: twice in the book, once in the chest, once back.
	PutBook book;
	book.Put(CHEST, SWORD);
	book.Put(CHEST, SWORD);
	const std::vector<Stack> there{ SWORD, PLAIN };
	book.Read(CHEST, there);
	CHECK((book.HandBack(CHEST, there) == std::vector<Stack>{ SWORD }));
}

TEST("house: a take at our own house's chest is made unless it leaves out the house and we don't let its maker in")
{
	CHECK(HouseRules::MayBeMade(0, false, 0, false));                   // no house
	CHECK(HouseRules::MayBeMade(BREEZEHOME, false, 0, false));          // not ours
	CHECK(HouseRules::MayBeMade(BREEZEHOME, true, BREEZEHOME, false));  // judged by the server
	CHECK(HouseRules::MayBeMade(BREEZEHOME, true, 0, true));
	CHECK(!HouseRules::MayBeMade(BREEZEHOME, true, 0, false));
	CHECK(!HouseRules::MayBeMade(BREEZEHOME, true, HJERIM, false));
}

TEST("house: a friend's take that waits over a load keeps its house, so a rule changed since does not leave it out")
{
	const std::vector<Protocol::LootEntry> held{ { .number = 7, .holderId = CHEST, .itemId = 0x12EB7, .count = 1, .house = BREEZEHOME }, { .number = 8, .holderId = 0x1A332, .itemId = 0xF, .count = 5 } };
	const auto                             written = LootRules::HousesOf(held);
	CHECK((written == std::vector<LootRules::MoveHouse>{ { 7, BREEZEHOME } }));

	auto read = held;
	for (auto& move : read) {
		move.house = 0;  // as the moves' own record gives them back
	}
	CHECK(!HouseRules::MayBeMade(BREEZEHOME, true, read[0].house, false));
	LootRules::NameHouses(read, written);
	CHECK(HouseRules::MayBeMade(BREEZEHOME, true, read[0].house, false));
	CHECK(read[1].house == 0);
}

TEST("house: a put the session never answered is remembered until its word comes, and not in the save beside it")
{
	PutBook            book;
	HouseRules::Doubts doubts;
	CHECK(book.Put(CHEST, BOOKS));
	for (const std::uint32_t tag : { 7u, 8u }) {
		CHECK(doubts.Add(tag, CHEST, PLAIN));
		CHECK(book.Put(CHEST, PLAIN));
	}
	CHECK(!doubts.Add(7, CHEST, PLAIN));  // known already
	CHECK(!doubts.Add(0, CHEST, PLAIN));
	CHECK(book.Count(CHEST, PLAIN.kind) == 2);
	const auto saved = doubts.Without(book);
	CHECK(saved.Count(CHEST, PLAIN.kind) == 0);
	CHECK(saved.Count(CHEST, BOOKS.kind) == 3);
	CHECK(doubts.Answered(7, true, book));  // the others have it
	CHECK(book.Count(CHEST, PLAIN.kind) == 1);
	CHECK(doubts.Answered(8, false, book));  // no other game has it: ours alone from now
	CHECK(book.Count(CHEST, PLAIN.kind) == 1);
	CHECK(!doubts.Answered(7, true, book));
	CHECK(doubts.Size() == 0);
	CHECK(doubts.Without(book).Count(CHEST, PLAIN.kind) == 1);
}

TEST("house: what our player made and lent is lowered as it goes, and never becomes another's thing of the same item")
{
	const HouseRules::Stack sword{ { BOOKS.kind.item, 77 }, 2 };
	const HouseRules::Stack theirs{ { BOOKS.kind.item, 78 }, 1 };
	PutBook                 lent;
	CHECK(lent.Put(CHEST, sword));
	lent.Lower(CHEST, {}, false);  // a chest not filled yet reads as empty
	CHECK(lent.Count(CHEST, sword.kind) == 2);
	const std::vector<HouseRules::Stack> oneLeft{ { sword.kind, 1 }, theirs };
	lent.Lower(CHEST, oneLeft, true);
	CHECK(lent.Count(CHEST, sword.kind) == 1);
	CHECK(lent.HandBack(CHEST, oneLeft) == (std::vector<HouseRules::Stack>{ { sword.kind, 1 } }));
	const std::vector<HouseRules::Stack> gone{ theirs };
	lent.Lower(CHEST, gone, true);
	CHECK(lent.Size() == 0);
	CHECK(lent.HandBack(CHEST, gone).empty());
	CHECK(lent.Put(CHEST, sword));
	lent.Lower(CHEST, {}, true);  // a friend took the last thing there
	CHECK(lent.Size() == 0);
}

TEST("house: a put another session was told of, or one given up on, is remembered for good and is in the next save")
{
	using Ledger = LootRules::Ledger;
	using E = Protocol::LootEntry;
	PutBook            book;
	HouseRules::Doubts doubts;
	Ledger             ledger;
	ledger.Loaded({ 7, 1 });
	const auto put = ledger.Sent({ .holderId = CHEST, .itemId = PLAIN.kind.item, .count = 1, .kind = E::kPut }, {});
	ledger.Disconnected();
	const auto out = [&] {
		std::set<std::uint32_t> tags;
		for (const auto& move : ledger.StillOut()) {
			tags.insert(move.tag);
		}
		return tags;
	};
	CHECK(doubts.Add(put.tag, CHEST, PLAIN));
	CHECK(book.Put(CHEST, PLAIN));
	doubts.Settle(out());
	CHECK(doubts.Count(CHEST, PLAIN.kind) == 1);
	CHECK(doubts.Count(OTHER, PLAIN.kind) == 0);
	CHECK(doubts.Without(book).Size() == 0);  // the ledger's record has it
	ledger.Begin();
	const auto ask = ledger.AskDue();
	REQUIRE(ask);
	REQUIRE(ledger.CatchUp({}, { .ask = ask->ask, .logId = 8, .from = 1, .next = 1 }, BEN, [](const E&) { return std::optional<std::int64_t>{ 1 }; }));
	CHECK(ledger.StillOut().empty());
	doubts.Settle(out());
	CHECK(doubts.Size() == 0);
	const auto   saved = doubts.Without(book).Bytes();
	PutBook      loaded;
	const auto   same = [](std::uint32_t a_id) { return a_id; };
	REQUIRE(loaded.Load(saved, same));
	CHECK(loaded.Count(CHEST, PLAIN.kind) == 1);
}

TEST("house: a put in doubt that was taken out again after the save is put back in the others' copies by a load")
{
	// No gold in the chest. Ben puts 5 there, saves before the answer, takes them out, and loads.
	using Ledger = LootRules::Ledger;
	using E = Protocol::LootEntry;
	constexpr HouseRules::Kind GOLD{ 0xF, 0 };
	Ledger ledger;
	ledger.Loaded({ 7, 1 });
	auto       put = ledger.Sent({ .holderId = CHEST, .itemId = GOLD.item, .count = 5, .kind = E::kPut }, {});
	const auto saved = ledger.StillOut();
	auto       take = ledger.Sent({ .holderId = CHEST, .itemId = GOLD.item, .count = 5, .kind = E::kTake }, {});
	ledger.Loaded({ 7, 1 }, saved);
	PutBook            book;
	HouseRules::Doubts doubts;
	CHECK(doubts.Add(put.tag, CHEST, { GOLD, 5 }));
	CHECK(book.Put(CHEST, { GOLD, 5 }));
	ledger.Begin();
	const auto ask = ledger.AskDue();
	REQUIRE(ask);
	put.playerId = take.playerId = BEN;
	put.number = 1;
	take.number = 2;
	const auto have = [&](const E&) -> std::optional<std::int64_t> { return HouseRules::ForOthers({ { 0, 5 } }, { { 0, book.Count(CHEST, GOLD) - doubts.Count(CHEST, GOLD) } }); };
	REQUIRE(ledger.CatchUp({ put, take }, { .ask = ask->ask, .logId = 7, .from = 1, .next = 3 }, BEN, have));
	const auto back = ledger.TakeBack();
	REQUIRE(back.size() == 1);
	CHECK(back[0].kind == E::kPut);
	CHECK(back[0].count == 5);
}

TEST("house: what can't be read now keeps its last answer, and holds back only the first for a while")
{
	using Ids = std::set<std::uint32_t>;
	const HouseRules::Owned::Clock::time_point start{ 100s };
	HouseRules::Owned                          owned;
	CHECK(!owned.All(start));
	owned.Read(0, Ids{ BREEZEHOME }, start);
	owned.Read(1, std::nullopt, start);
	CHECK(!owned.All(start + 1s));
	CHECK((owned.All(start + 20s) == Ids{ BREEZEHOME }));  // never read by then: not there
	owned.Read(1, Ids{ FARM }, start + 2s);
	CHECK((owned.All(start + 2s) == Ids{ BREEZEHOME, FARM }));
	owned.Read(1, std::nullopt, start + 5s);
	CHECK((owned.All(start + 60s) == Ids{ BREEZEHOME, FARM }));
	owned.Read(1, Ids{}, start + 8s);  // sold
	CHECK((owned.All(start + 8s) == Ids{ BREEZEHOME }));
	owned.Clear();
	CHECK(!owned.All(start + 60s));
}

TEST("house: a press lasts long enough for a bookshelf's script")
{
	const HouseRules::LastPress::Clock::time_point start{ 100s };
	HouseRules::LastPress                          press;
	CHECK(press.Now(start) == 0);
	press.Pressed(CHEST, start);
	CHECK(press.Now(start + 2s) == CHEST);
	CHECK(press.Now(start + 3s) == 0);
}

// ---- the server's book ----------------------------------------------------------------------------------------

TEST("house rights: a house nobody owns is anyone's, and an owner lets in everyone, the chosen or nobody")
{
	Houses::Book book;
	const auto   now = Houses::Book::Clock::now();
	CHECK(book.May(BEN, BREEZEHOME));
	CHECK(book.Say(ADA, Owner(Houses::Rule::kSession), now));
	CHECK(!book.Say(ADA, Owner(Houses::Rule::kSession), now));  // nothing new
	CHECK(book.May(BEN, BREEZEHOME));                           // the host's default: everyone, as before
	CHECK(book.SetDefault(Houses::Rule::kOwner, now));
	CHECK(!book.May(BEN, BREEZEHOME));
	CHECK(book.May(BEN, HJERIM));
	CHECK(book.May(ADA, BREEZEHOME));
	book.Say(ADA, Owner(Houses::Rule::kChosen, { CLEO }), now);
	CHECK(!book.May(BEN, BREEZEHOME));
	CHECK(book.May(CLEO, BREEZEHOME));
	CHECK(!book.May(0, BREEZEHOME));  // nobody
	book.Say(ADA, Owner(Houses::Rule::kEveryone), now);
	CHECK(book.May(BEN, BREEZEHOME));
	book.Say(ADA, Owner(Houses::Rule::kOwner), now);
	CHECK((book.ClosedTo(BEN) == std::vector<std::pair<std::uint32_t, std::string>>{ { BREEZEHOME, "Ada" } }));
	CHECK(book.ClosedTo(ADA).empty());
	auto sold = Owner(Houses::Rule::kOwner);
	sold.houses.clear();  // a save from before she bought it
	CHECK(book.Say(ADA, sold, now));
	CHECK(book.May(BEN, BREEZEHOME));
	CHECK(!book.Say(0, Owner(Houses::Rule::kOwner), now));
	CHECK(book.SetDefault(Houses::Rule::kChosen, now));
	CHECK(book.Default() == Houses::Rule::kEveryone);  // no such default
}

TEST("house rights: a move made just before the chest closed still counts, and none after that")
{
	Houses::Book book;
	const auto   now = Houses::Book::Clock::now();
	book.Say(ADA, Owner(Houses::Rule::kEveryone), now);
	book.Say(ADA, Owner(Houses::Rule::kOwner), now + 60s);
	CHECK(!book.May(BEN, BREEZEHOME));
	CHECK(book.Takes(BEN, BREEZEHOME, now + 69s));
	CHECK(book.NotFor(BEN, BREEZEHOME, now + 69s).empty());
	CHECK(!book.Takes(BEN, BREEZEHOME, now + 70s));
	CHECK((book.NotFor(BEN, BREEZEHOME, now + 70s) == std::vector<std::uint32_t>{ ADA }));
	// However often the owner changes their mind, a right long gone doesn't come back.
	for (int i = 0; i < 40; ++i) {
		book.Say(ADA, Owner(i % 2 == 0 ? Houses::Rule::kChosen : Houses::Rule::kOwner), now + 80s + i * 1s);
		CHECK(!book.Takes(BEN, BREEZEHOME, now + 80s + i * 1s));
	}
}

TEST("house rights: two who own the same house each keep their own chests, unless they let each other in")
{
	Houses::Book book;
	const auto   now = Houses::Book::Clock::now();
	book.Say(ADA, Owner(Houses::Rule::kOwner), now);
	auto ben = Owner(Houses::Rule::kEveryone);
	ben.name = "Ben";
	book.Say(BEN, ben, now);
	const auto later = now + 60s;
	CHECK(book.May(ADA, BREEZEHOME));
	CHECK(book.May(BEN, BREEZEHOME));
	CHECK((book.NotFor(BEN, BREEZEHOME, later) == std::vector<std::uint32_t>{ ADA }));  // Ada lets nobody in
	CHECK(book.NotFor(ADA, BREEZEHOME, later).empty());                                 // Ben lets Ada in
	CHECK(book.May(CLEO, BREEZEHOME));                                                 // by Ben
	CHECK((book.NotFor(CLEO, BREEZEHOME, later) == std::vector<std::uint32_t>{ ADA }));
}

TEST("house rights: undoing a take of before a load brings the thing back to every copy it was taken from")
{
	Houses::Book book;
	const auto   now = Houses::Book::Clock::now();
	book.Say(ADA, Owner(Houses::Rule::kOwner), now);
	CHECK(book.NotFor(BEN, BREEZEHOME, now + 60s, true).empty());
	auto ben = Owner(Houses::Rule::kOwner);
	book.Say(BEN, ben, now);  // his own from the start: never taken from hers
	CHECK((book.NotFor(BEN, BREEZEHOME, now + 60s, true) == std::vector<std::uint32_t>{ ADA }));
}

TEST("house rights: a session full of owners says so, and one who owns nothing makes way")
{
	Houses::Book book;
	const auto   now = Houses::Book::Clock::now();
	for (std::uint32_t i = 1; i <= Houses::Book::MAX_OWNERS; ++i) {
		REQUIRE(book.Say(i, Owner(Houses::Rule::kOwner), now));
	}
	CHECK(!book.Say(1000, Owner(Houses::Rule::kOwner), now));
	CHECK(book.Refused() == 1);
	auto none = Owner(Houses::Rule::kOwner);
	none.houses.clear();
	CHECK(!book.Say(1000, none, now));  // nothing to keep
	CHECK(book.Refused() == 1);
	CHECK(book.Say(7, none, now));
	CHECK(!book.Owns(7, BREEZEHOME));
	CHECK(book.Say(1000, Owner(Houses::Rule::kOwner), now));
}

TEST("house rights: each owner's game says which house a chest is in, for as long as they are here and own it")
{
	using Others = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
	Houses::Chests chests;
	CHECK(!chests.In(1, BREEZEHOME));
	CHECK(chests.Others(1, HJERIM).empty());
	chests.Say(ADA, 1, BREEZEHOME);
	CHECK(chests.In(1, BREEZEHOME));
	CHECK(!chests.In(1, HJERIM));
	CHECK(chests.Others(1, BREEZEHOME).empty());
	CHECK((chests.Others(1, 0) == Others{ { ADA, BREEZEHOME } }));
	chests.Say(BEN, 1, HJERIM);  // of another opinion
	CHECK(chests.In(1, HJERIM));
	CHECK((chests.Others(1, HJERIM) == Others{ { ADA, BREEZEHOME } }));
	CHECK((chests.Others(1, FARM) == Others{ { ADA, BREEZEHOME }, { BEN, HJERIM } }));
	chests.Lost(ADA, HJERIM);
	CHECK(chests.In(1, BREEZEHOME));
	chests.Lost(ADA, BREEZEHOME);
	CHECK(!chests.In(1, BREEZEHOME));
	chests.Left(BEN);
	CHECK(chests.Others(1, 0).empty());
	for (std::uint32_t chest = 1; chest <= Houses::Chests::MAX_CHESTS + 1; ++chest) {
		chests.Say(BEN, chest, HJERIM);
	}
	CHECK(chests.In(Houses::Chests::MAX_CHESTS, HJERIM));
	CHECK(!chests.In(Houses::Chests::MAX_CHESTS + 1, HJERIM));
	chests.Say(ADA, Houses::Chests::MAX_CHESTS + 1, BREEZEHOME);  // each has room of their own
	CHECK(chests.In(Houses::Chests::MAX_CHESTS + 1, BREEZEHOME));
}

TEST("house rights: of what was done before the owner's word, their copy gets what a friend put there and took out again, no more")
{
	using E = Protocol::LootEntry;
	const auto move = [](std::uint8_t a_kind, std::uint32_t a_count, bool a_undo = false, std::uint32_t a_player = BEN) {
		return E{ .playerId = a_player, .holderId = CHEST, .itemId = 0xF, .count = a_count, .undo = a_undo, .kind = a_kind };
	};
	Houses::BeforeOwner before;
	CHECK(before.Withholds(move(E::kTake, 5)));
	CHECK(!before.Withholds(move(E::kPut, 7)));
	CHECK(before.Withholds(move(E::kTake, 5, false, CLEO)));  // what Ben put covers Ben's takes alone
	CHECK(!before.Withholds(move(E::kTake, 4)));
	CHECK(before.Withholds(move(E::kTake, 4)));  // 3 of it are his: rather there twice
	CHECK(!before.Withholds(move(E::kTake, 3)));
	CHECK(before.Withholds(move(E::kTake, 1)));
	CHECK(before.Withholds(move(E::kPut, 10, true)));  // gives back what never left her copy
	CHECK(!before.Withholds(move(E::kPut, 1, true)));
	CHECK(before.Withholds(move(E::kEmptied, 0)));
}

// ---- the server -----------------------------------------------------------------------------------------------

namespace
{
	using MT = Protocol::MessageType;
	using E = Protocol::LootEntry;

	constexpr std::uint32_t HOUSE_CHEST = 0x0001A332, GOLD = 0x0000000F;

	E Move(std::uint8_t a_kind, std::uint32_t a_count, std::uint32_t a_tag, std::uint32_t a_house = BREEZEHOME)
	{
		return { .tag = a_tag, .holderId = HOUSE_CHEST, .itemId = GOLD, .count = a_count, .house = a_house, .kind = a_kind };
	}

	// The same at a chest of another place.
	E Elsewhere(E a_move)
	{
		a_move.holderId = HOUSE_CHEST + 1;
		return a_move;
	}

	struct Session
	{
		explicit Session(Server::Options a_options = {}) :
			f(std::move(a_options))
		{}

		Fixture f;

		std::uint32_t Join(PeerId a_peer, std::string a_name, std::uint64_t a_identity)
		{
			const auto welcome = f.Join(a_peer, Fixture::MakeHello(std::move(a_name), a_identity));
			REQUIRE(welcome);
			return welcome->playerId;
		}
		void Say(PeerId a_peer, const Protocol::HouseClaim& a_claim) { f.fake->Deliver(a_peer, Protocol::Encode(a_claim)); }
		void Report(PeerId a_peer, std::vector<E> a_moves) { f.fake->Deliver(a_peer, Protocol::Encode(Protocol::LootBatch{ 0, std::move(a_moves) }, MT::kLoot)); }

		std::vector<std::vector<std::uint8_t>> Got(PeerId a_peer)
		{
			f.fake->Settle();
			return f.fake->Take(a_peer);
		}
		static std::vector<E> Moves(const std::vector<std::vector<std::uint8_t>>& a_packets, MT a_type = MT::kRemoteLoot)
		{
			std::vector<E> out;
			for (const auto& packet : a_packets) {
				if (Protocol::PeekType(packet) == a_type) {
					const auto batch = Protocol::DecodeLootBatch(packet);
					REQUIRE(batch);
					out.insert(out.end(), batch->entries.begin(), batch->entries.end());
				}
			}
			return out;
		}
		static std::optional<Protocol::HouseRights> Rights(const std::vector<std::vector<std::uint8_t>>& a_packets)
		{
			std::optional<Protocol::HouseRights> out;
			for (const auto& packet : a_packets) {
				if (Protocol::PeekType(packet) == MT::kHouseRights) {
					out = Protocol::DecodeHouseRights(packet);
					REQUIRE(out);
				}
			}
			return out;
		}
	};
}

TEST("house session: each game hears what is closed to its player, a joiner too, and after the owner has left")
{
	Session    s;
	const auto ada = s.Join(1, "Ada", 0xA);
	const auto ben = s.Join(2, "Ben", 0xB);
	REQUIRE(Session::Rights(s.Got(2)));
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kChosen, {} });
	auto rights = Session::Rights(s.Got(2));
	REQUIRE(rights);
	CHECK((rights->closed == std::vector<Protocol::HouseRights::Closed>{ { BREEZEHOME, "Ada" } }));
	rights = Session::Rights(s.Got(1));
	REQUIRE(rights);
	CHECK(rights->closed.empty());
	CHECK(rights->rule == Protocol::HouseRule::kChosen);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kChosen, { ben } });
	rights = Session::Rights(s.Got(2));
	REQUIRE(rights);
	CHECK(rights->closed.empty());
	rights = Session::Rights(s.Got(1));
	REQUIRE(rights);
	CHECK((rights->chosen == std::vector<std::uint32_t>{ ben }));
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kChosen, { ben } });
	CHECK(!Session::Rights(s.Got(1)));  // nothing new
	s.f.fake->Drop(1);
	s.Join(3, "Cleo", 0xC);
	rights = Session::Rights(s.Got(3));
	REQUIRE(rights);
	CHECK(rights->closed.size() == 1);
	const auto again = s.f.Join(4, Fixture::MakeHello("Ada", 0xA), 30s, false);  // her game says nothing before it has heard whom she chose
	REQUIRE(again);
	CHECK(again->playerId == ada);
	rights = Session::Rights(s.Got(4));
	REQUIRE(rights);
	CHECK(rights->closed.empty());
	CHECK((rights->chosen == std::vector<std::uint32_t>{ ben }));
}

TEST("house session: a move at a closed chest goes back to its maker alone, and the thing a load undid comes back all the same")
{
	Server::Options options;
	options.houses = Protocol::HouseRule::kOwner;
	options.houseGrace = 0ms;
	Session s{ options };
	s.Join(1, "Ada", 0xA);
	const auto ben = s.Join(2, "Ben", 0xB);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.Got(1), s.Got(2);
	s.Report(2, { Move(E::kTake, 5, 1) });
	CHECK(Session::Moves(s.Got(1)).size() == 1);
	CHECK(Session::Moves(s.Got(2)).size() == 1);
	s.Report(2, { Elsewhere(Move(E::kTake, 5, 6, HJERIM)) });  // nobody's yet
	s.Say(1, { { HJERIM }, Protocol::HouseRule::kSession, {} });  // never open to him
	s.Got(1), s.Got(2);
	auto undo = Elsewhere(Move(E::kPut, 5, 4, HJERIM));
	undo.undo = true;
	auto undoPut = Elsewhere(Move(E::kTake, 5, 5, HJERIM));
	undoPut.undo = true;
	++undoPut.itemId;  // a thing he never moved there: there is nothing of his to undo
	s.Report(2, { Elsewhere(Move(E::kTake, 5, 2, HJERIM)), Elsewhere(Move(E::kPut, 1, 3, HJERIM)), undo, undoPut });
	const auto bens = s.Got(2);
	const auto back = Session::Moves(bens, MT::kLootAnswer);
	REQUIRE(back.size() == 3);
	CHECK(std::ranges::all_of(back, [](const E& a_e) { return a_e.answer == E::kClosed; }));
	CHECK(back[2].tag == 5);
	const auto adas = Session::Moves(s.Got(1));
	REQUIRE(adas.size() == 1);
	CHECK(adas[0].undo);
	CHECK(adas[0].playerId == ben);
	CHECK(adas[0].count == 5);
	s.Report(1, { Elsewhere(Move(E::kTake, 5, 1, HJERIM)) });  // the owner's own: his closed copy keeps up
	CHECK(Session::Moves(s.Got(2)).size() == 1);
}

TEST("house session: what was done at a house before its owner said it is theirs stays out of their copy, if they let its maker in nowhere")
{
	for (const bool open : { false, true }) {
		Session s;
		s.Join(1, "Ada", 0xA);
		s.Join(2, "Ben", 0xB);
		s.Join(3, "Cleo", 0xC);
		s.Got(1), s.Got(2), s.Got(3);
		s.f.fake->Drop(1);
		s.Report(2, { Move(E::kTake, 5, 1), Move(E::kTake, 5, 2, 0) });  // the second leaves out the house
		s.Got(2);
		REQUIRE(s.f.Join(4, Fixture::MakeHello("Ada", 0xA), 30s, false));
		s.f.fake->Deliver(4, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
		s.Report(2, { Move(E::kTake, 1, 3) });
		CHECK(Session::Moves(s.Got(4)).empty());  // nothing before her houses are known
		s.Say(4, { { BREEZEHOME }, open ? Protocol::HouseRule::kEveryone : Protocol::HouseRule::kOwner, {} });
		const auto hers = Session::Moves(s.Got(4));
		REQUIRE(hers.size() == (open ? 3 : 1));
		CHECK((open || hers[0].house == 0));  // no owner's game has named the chest yet: hers judges it (HouseRules::MayBeMade)
		s.f.fake->Deliver(3, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
		CHECK(Session::Moves(s.Got(3)).size() == 6);  // three as they were made, three caught up
	}
}

TEST("house session: a move that names no house is of the one another owner says its chest is in, as an owner comes later")
{
	Session s;
	s.Join(1, "Cleo", 0xC);
	s.Join(2, "Ben", 0xB);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.f.fake->Deliver(1, Protocol::Encode(Protocol::HouseChestList{ BREEZEHOME, { HOUSE_CHEST } }));
	s.Got(1);
	s.Report(2, { Move(E::kTake, 5, 1, 0) });
	CHECK(Session::Moves(s.Got(1)).size() == 1);
	REQUIRE(s.f.Join(3, Fixture::MakeHello("Ada", 0xA), 30s, false));
	s.Say(3, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.f.fake->Deliver(3, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
	CHECK(Session::Moves(s.Got(3)).empty());
}

TEST("house session: what a friend put in a house before its owner said it is theirs reaches the owner's copy")
{
	Session s;
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.f.fake->Drop(1);
	s.Report(2, { Move(E::kTake, 5, 1), Move(E::kPut, 7, 2), Move(E::kTake, 4, 3) });
	REQUIRE(s.f.Join(4, Fixture::MakeHello("Ada", 0xA), 30s, false));
	s.f.fake->Deliver(4, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
	s.Got(4);
	s.Say(4, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	const auto moves = Session::Moves(s.Got(4));
	REQUIRE(moves.size() == 2);
	CHECK(moves[0].kind == E::kPut);
	CHECK(moves[0].count == 7);
	CHECK(moves[1].kind == E::kTake);
	CHECK(moves[1].count == 4);
}

TEST("house session: a load's undoing gives back as many as its player took there, when it says more")
{
	Server::Options options;
	options.houseGrace = 0ms;
	Session s{ options };
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.Report(2, { Move(E::kTake, 5, 1) });
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.Got(1), s.Got(2);
	auto undo = Move(E::kPut, 8, 2);
	undo.undo = true;
	s.Report(2, { undo });
	const auto adas = Session::Moves(s.Got(1));
	REQUIRE(adas.size() == 1);
	CHECK(adas[0].count == 5);
	undo.tag = 3;
	s.Report(2, { undo });  // nothing is left of it
	CHECK(Session::Moves(s.Got(1)).empty());
	CHECK(Session::Moves(s.Got(2), MT::kLootAnswer).size() == 1);
}

TEST("house session: a move goes by the house it names, and stays out of the copy of an owner who lists its chest and shuts its maker out")
{
	Server::Options options;
	options.houseGrace = 0ms;
	Session s{ options };
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Join(3, "Cleo", 0xC);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.f.fake->Deliver(2, Protocol::Encode(Protocol::HouseChestList{ BREEZEHOME, { HOUSE_CHEST + 1 } }));  // not his house
	s.f.fake->Deliver(1, Protocol::Encode(Protocol::HouseChestList{ BREEZEHOME, { HOUSE_CHEST } }));
	s.Got(1), s.Got(2), s.Got(3);
	auto undo = Move(E::kPut, 5, 4, 0);
	undo.undo = true;
	s.Report(2, { Move(E::kTake, 5, 1, 0), Move(E::kTake, 5, 2, HJERIM), Elsewhere(Move(E::kTake, 5, 3, 0)), undo, Move(E::kTake, 5, 5) });
	const auto back = Session::Moves(s.Got(2), MT::kLootAnswer);
	REQUIRE(back.size() == 1);
	CHECK(back[0].tag == 5);
	CHECK(back[0].answer == E::kClosed);
	const auto hers = Session::Moves(s.Got(1));
	REQUIRE(hers.size() == 1);
	CHECK(hers[0].tag == 3);
	CHECK(Session::Moves(s.Got(3)).size() == 4);
	s.f.fake->Deliver(1, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
	CHECK(Session::Moves(s.Got(1)).size() == 1);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.Report(2, { Move(E::kTake, 5, 6, 0) });  // let in
	CHECK(Session::Moves(s.Got(1)).size() == 1);
}

TEST("house session: the chests of one the host removed are open until they are back, and what was done there meanwhile stays out of their copy")
{
	Server::Options options;
	options.houseGrace = 0ms;
	options.hostIdentity = 0xD;
	Session s{ options };
	s.f.fake->SetLocal(3);
	const auto ada = s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Join(3, "Dora", 0xD);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.Report(2, { Move(E::kTake, 1, 9) });  // let in: hers for good
	s.Got(1), s.Got(2);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	REQUIRE(Session::Rights(s.Got(2)));
	s.f.fake->Deliver(3, Protocol::Encode(Protocol::HostCommand{ Protocol::HostAction::kKick, ada }));
	auto rights = Session::Rights(s.Got(2));
	REQUIRE(rights);
	CHECK(rights->closed.empty());
	s.Report(2, { Move(E::kTake, 5, 1) });
	CHECK(Session::Moves(s.Got(2), MT::kLootAnswer).empty());
	REQUIRE(s.f.Join(4, Fixture::MakeHello("Ada", 0xA), 30s, false));
	s.Say(4, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.f.fake->Deliver(4, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
	const auto hers = Session::Moves(s.Got(4));
	REQUIRE(hers.size() == 1);
	CHECK(hers[0].count == 1);
	rights = Session::Rights(s.Got(2));
	REQUIRE(rights);
	CHECK(rights->closed.size() == 1);
}

TEST("house session: an owner on a save of before they bought the house, and then on the later one, keeps what they had there")
{
	Server::Options options;
	options.houseGrace = 0ms;
	Session s{ options };
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.Report(2, { Move(E::kTake, 1, 1) });  // let in: made in her copy, now and in any catch-up
	s.Got(1), s.Got(2);
	s.Say(1, { {}, Protocol::HouseRule::kOwner, {} });
	s.Report(2, { Move(E::kTake, 5, 2) });
	s.Got(1), s.Got(2);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.f.fake->Deliver(1, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
	const auto moves = Session::Moves(s.Got(1));
	REQUIRE(moves.size() == 1);
	CHECK(moves[0].count == 1);
}

TEST("house session: a move that leaves out the house, or undoes what was never done, changes nothing in the owner's copy")
{
	Server::Options options;
	options.houseGrace = 0ms;
	Session s{ options };
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.Report(1, { Move(E::kPut, 9, 1) });
	s.Got(1), s.Got(2);
	auto undo = Move(E::kPut, 5, 3);
	undo.undo = true;
	s.Report(2, { undo, Move(E::kTake, 5, 1, 0), Move(E::kTake, 5, 2, HJERIM) });
	const auto back = Session::Moves(s.Got(2), MT::kLootAnswer);
	REQUIRE(back.size() == 1);
	CHECK(back[0].tag == 3);
	CHECK(back[0].answer == E::kClosed);
	CHECK(Session::Moves(s.Got(1)).empty());
}

TEST("house session: an undone take comes back to the owners whose copy lost the thing, and to no other")
{
	Server::Options options;
	options.houseGrace = 0ms;
	Session s{ options };
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Join(3, "Cleo", 0xC);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.Say(3, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.Got(1), s.Got(2), s.Got(3);
	s.Report(2, { Move(E::kTake, 5, 1) });  // by Cleo's leave: never made in Ada's
	CHECK(Session::Moves(s.Got(1)).empty());
	CHECK(Session::Moves(s.Got(3)).size() == 1);
	auto undo = Move(E::kPut, 5, 2);
	undo.undo = true;
	s.Report(2, { undo });
	CHECK(Session::Moves(s.Got(1)).empty());
	CHECK(Session::Moves(s.Got(3)).size() == 1);
	undo.tag = 3;
	s.Say(3, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.Report(2, { undo });  // once is all he took
	CHECK(Session::Moves(s.Got(3)).empty());
}

TEST("house session: two who own one house and let nobody in never hear of each other's moves there, in a catch-up neither")
{
	Session s;
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.Got(1);
	s.Say(2, { { BREEZEHOME }, Protocol::HouseRule::kOwner, {} });
	s.Got(1), s.Got(2);
	s.Report(1, { Move(E::kTake, 5, 1), Elsewhere(Move(E::kTake, 1, 2, 0)) });
	CHECK(Session::Moves(s.Got(1)).size() == 2);
	CHECK(Session::Moves(s.Got(2)).size() == 1);
	// Both open their house now: what was moved before stays in the copy it was moved in.
	s.Say(1, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.Say(2, { { BREEZEHOME }, Protocol::HouseRule::kEveryone, {} });
	s.Report(1, { Move(E::kPut, 2, 3) });
	CHECK(Session::Moves(s.Got(2)).size() == 1);
	s.Got(1);
	for (const PeerId peer : { 1u, 2u }) {
		s.f.fake->Deliver(peer, Protocol::Encode(Protocol::LootAsk{ .ask = 1, .logId = 0, .from = 1 }));
		CHECK(Session::Moves(s.Got(peer)).size() == (peer == 1u ? 3 : 2));
	}
}

TEST("house session: only the host sets the session's default, and it goes to every game")
{
	Server::Options options;
	options.hostIdentity = 0xA;
	Session s{ options };
	s.f.fake->SetLocal(1);
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Say(2, { { BREEZEHOME }, Protocol::HouseRule::kSession, {} });
	s.Got(1), s.Got(2);
	const auto set = Protocol::Encode(Protocol::HouseDefault{ Protocol::HouseRule::kOwner });
	s.f.fake->Deliver(2, set);
	CHECK(!Session::Rights(s.Got(1)));
	s.f.fake->Deliver(1, set);
	const auto rights = Session::Rights(s.Got(1));
	REQUIRE(rights);
	CHECK(rights->session == Protocol::HouseRule::kOwner);
	CHECK(rights->closed.size() == 1);
	CHECK(!Protocol::DecodeHouseDefault(Protocol::Encode(Protocol::HouseDefault{ Protocol::HouseRule::kChosen })));
}

// ---- our game's side ----------------------------------------------------------------------------------------------

TEST("house news: nothing is said before the server's word, which brings back whom we chose; then each change once")
{
	Houses::Known ours;
	CHECK(!ours.News(Protocol::HouseRule::kChosen, { HJERIM, BREEZEHOME }));
	ours.Heard({ Protocol::HouseRule::kOwner, Protocol::HouseRule::kChosen, { BEN }, { { FARM, "Cleo" } } });
	CHECK(ours.Chosen(BEN));
	CHECK(ours.ClosedBy(FARM) == std::optional<std::string>{ "Cleo" });
	CHECK(!ours.ClosedBy(HJERIM));
	CHECK(!ours.ClosedBy(0));
	const auto said = ours.News(Protocol::HouseRule::kChosen, { HJERIM, BREEZEHOME });
	REQUIRE(said);
	CHECK((*said == Protocol::HouseClaim{ { (std::min)(HJERIM, BREEZEHOME), (std::max)(HJERIM, BREEZEHOME) }, Protocol::HouseRule::kChosen, { BEN } }));
	CHECK(!ours.News(Protocol::HouseRule::kChosen, { BREEZEHOME, HJERIM }));
	ours.Choose(BEN, false);
	ours.Heard({ Protocol::HouseRule::kOwner, Protocol::HouseRule::kChosen, { BEN }, {} });  // of before that
	CHECK(!ours.Chosen(BEN));
	CHECK(ours.News(Protocol::HouseRule::kChosen, { BREEZEHOME, HJERIM }));
	ours.Joined();
	CHECK(!ours.News(Protocol::HouseRule::kOwner, {}));
	ours.Heard({});
	CHECK(ours.News(Protocol::HouseRule::kOwner, {}));
}

TEST("house news: after a load the server knows whose the houses are once it was told those of the world loaded")
{
	Houses::Known known;
	CHECK(!known.Told({}));
	known.Heard({});
	REQUIRE(known.News(Protocol::HouseRule::kSession, {}));
	CHECK(known.Told({}));
	CHECK(!known.Told({ BREEZEHOME, HJERIM }));  // read since, not said yet
	REQUIRE(known.News(Protocol::HouseRule::kSession, { HJERIM, BREEZEHOME }));
	CHECK(known.Told({ HJERIM, BREEZEHOME }));
	known.Joined();
	CHECK(!known.Told({ BREEZEHOME, HJERIM }));
}

TEST("house: a quest holds a container open while it runs, isn't completed, and names that very one")
{
	using HouseRules::HoldsOpen;
	CHECK(HoldsOpen({ .running = true, .exact = true }));
	CHECK(!HoldsOpen({ .exact = true }));
	CHECK(!HoldsOpen({ .running = true, .completed = true, .exact = true }));
	CHECK(!HoldsOpen({ .running = true }));  // found by type
}

TEST("house: a menu is shut as the right it was opened with goes, or the quest is done with the chest")
{
	using HouseRules::ShutsMenu;
	CHECK(!ShutsMenu({}));
	CHECK(ShutsMenu({ .closedNow = true }));
	CHECK(ShutsMenu({ .closedNow = true, .heldNow = true }));
	CHECK(!ShutsMenu({ .closedThen = true, .closedNow = true }));  // a script opened it
	CHECK(!ShutsMenu({ .closedThen = true, .heldThen = true, .closedNow = true, .heldNow = true }));
	CHECK(ShutsMenu({ .closedThen = true, .heldThen = true, .closedNow = true }));
	CHECK(!ShutsMenu({ .closedThen = true, .heldThen = true }));  // let in since
	CHECK(!ShutsMenu({ .closedNow = true, .heldNow = true, .unread = true }));  // opened again on a closed house: what is known is of the time before
	CHECK(!ShutsMenu({ .closedNow = true, .unread = true }));
}

TEST("house session: a container that a quest of one game needs is open in every game, until no game's does")
{
	Session s;
	s.Join(1, "Ada", 0xA);
	s.Join(2, "Ben", 0xB);
	s.Join(3, "Cleo", 0xC);
	s.Got(1), s.Got(2), s.Got(3);
	const Protocol::HouseClaim owns{ { HJERIM }, Protocol::HouseRule::kOwner, {} };
	const Protocol::HouseClaim needs{ {}, Protocol::HouseRule::kSession, {}, { HOUSE_CHEST } };
	s.Say(1, owns);
	auto rights = Session::Rights(s.Got(2));
	REQUIRE(rights);
	CHECK(rights->held.empty());
	s.Say(2, needs);
	for (const PeerId peer : { 1, 2, 3 }) {
		rights = Session::Rights(s.Got(peer));
		REQUIRE(rights);
		CHECK((rights->held == std::vector<std::uint32_t>{ HOUSE_CHEST }));
		CHECK(rights->closed.size() == (peer == 1 ? 0u : 1u));
	}
	s.Say(3, needs);
	s.Say(2, {});  // done with it there
	CHECK(!Session::Rights(s.Got(1)));
	s.f.fake->Drop(3);
	const auto packet = s.f.fake->WaitFor(1, Fixture::Type(MT::kHouseRights));
	REQUIRE(packet);
	CHECK(Protocol::DecodeHouseRights(*packet)->held.empty());
	Houses::Known known;
	known.Heard(*rights);
	CHECK(known.Held(HOUSE_CHEST));
	CHECK(!known.Held(HOUSE_CHEST + 1));
	REQUIRE(known.News(Protocol::HouseRule::kSession, {}, {}));
	const auto said = known.News(Protocol::HouseRule::kSession, {}, { HOUSE_CHEST });
	REQUIRE(said);
	CHECK((said->held == std::vector<std::uint32_t>{ HOUSE_CHEST }));
	CHECK(known.Told({}));  // whose the houses are is all the asking for moves waits on
}

TEST("house session: back from their own opening, a game says the same houses again, and is sent the moves it asks for")
{
	Session    s;
	s.Join(1, "Ada", 0xA);
	const auto welcome = s.f.Join(2, Fixture::MakeHello("Ben", 0xB), 30s, false);
	REQUIRE(welcome);
	Houses::Known known;
	const auto    say = [&] {
		const auto rights = Session::Rights(s.Got(2));
		REQUIRE(rights);
		known.Heard(*rights);
		const auto claim = known.News(Protocol::HouseRule::kSession, {});
		REQUIRE(claim);
		CHECK(known.Told({}));
		s.Say(2, *claim);
	};
	const auto ask = [&](std::uint32_t a_ask) {
		s.f.fake->Deliver(2, Protocol::Encode(Protocol::LootAsk{ .ask = a_ask, .logId = 0, .from = 1 }));
		return std::ranges::any_of(s.Got(2), [](const auto& a_packet) { return Protocol::PeekType(a_packet) == MT::kLootCaughtUp; });
	};
	say();
	CHECK(ask(1));
	s.f.fake->Deliver(2, Protocol::Encode(Protocol::Apart{ 0, true, 1 }));
	s.Got(2);
	s.f.fake->Deliver(2, Protocol::Encode(Protocol::Apart{ 0, false, 2 }));
	known.Joined();  // as Session's EnterWorld has it
	CHECK(!known.Told({}));
	say();
	CHECK(ask(2));
}

TEST("house news: whom our player lets in, by their own rule or the session's, and which houses the server has heard of")
{
	using Rule = Protocol::HouseRule;
	Houses::Known ours;
	CHECK(!ours.Said(BREEZEHOME));
	ours.Heard({ Rule::kEveryone, Rule::kSession, {}, {} });
	CHECK(ours.LetsIn(BEN));
	ours.Heard({ Rule::kOwner, Rule::kSession, { BEN }, {} });
	CHECK(!ours.LetsIn(BEN));
	ours.Heard({ Rule::kOwner, Rule::kChosen, { BEN }, {} });
	CHECK(ours.LetsIn(BEN));
	CHECK(!ours.LetsIn(CLEO));
	ours.Heard({ Rule::kEveryone, Rule::kOwner, { BEN }, {} });
	CHECK(!ours.LetsIn(BEN));
	REQUIRE(ours.News(Rule::kOwner, { BREEZEHOME }));
	CHECK(ours.Said(BREEZEHOME));
	CHECK(!ours.Said(HJERIM));
	ours.Joined();
	CHECK(!ours.Said(BREEZEHOME));
}

TEST("house settings: each name is read, a wrong one is the default and said, and the menu writes what is read")
{
	for (std::size_t i = 0; i < Settings::HOUSE_RULES.size(); ++i) {
		CHECK(Settings::Parse("sHouses = " + std::string{ Settings::HOUSE_RULES[i] }).houses == static_cast<Protocol::HouseRule>(i));
	}
	CHECK(Settings::Parse("sHouseDefault = owner").houseDefault == Protocol::HouseRule::kOwner);
	CHECK(Settings::Parse("sHouseDefault = chosen").houseDefault == Protocol::HouseRule::kEveryone);
	CHECK(Settings::Parse("sHouses = nobody").houses == Protocol::HouseRule::kSession);
	for (const std::string_view key : { "sHouses", "sHouseDefault" }) {
		for (const auto& option : MenuRows::Options(*MenuRows::Find(key))) {
			CHECK(MenuRows::Value(key, Settings::Parse(std::string{ key } + " = " + option.value)) == option.value);
		}
	}
}

TEST("house: what a chest and our player owe each other goes into the save and comes back, each to its side")
{
	HouseRules::PutBook player;
	HouseRules::PutBook chests;
	(void)player.Put(CHEST, { { 0x12EB7, 0x1234567890ull }, 2 });
	(void)chests.Put(CHEST, { { 0x5ACE4, 0 }, 1 });
	(void)chests.Put(OTHER, { { 0xF, 0 }, 25 });
	const auto          bytes = HouseRules::OwedBytes(player, chests);
	const auto          same = [](std::uint32_t a_id) { return a_id; };
	HouseRules::PutBook toPlayer;
	HouseRules::PutBook toChest;
	REQUIRE(HouseRules::OwedFrom(bytes, same, toPlayer, toChest));
	CHECK(toPlayer.Bytes() == player.Bytes());
	CHECK(toChest.Bytes() == chests.Bytes());
	std::uint32_t gold = 0;
	toChest.ForEach([&](std::uint32_t a_chest, const Stack& a_stack) { gold += a_chest == OTHER && a_stack.kind.item == 0xF ? a_stack.count : 0; });
	CHECK(gold == 25u);
	// A chest of a plugin taken out is gone, with what it owed.
	REQUIRE(HouseRules::OwedFrom(bytes, [](std::uint32_t a_id) { return a_id == OTHER ? 0u : a_id; }, toPlayer, toChest));
	CHECK(toChest.Size() == 1u);
	for (std::size_t n = 0; n < bytes.size(); ++n) {
		CHECK(!HouseRules::OwedFrom(std::span{ bytes }.first(n), same, toPlayer, toChest));
		CHECK(toPlayer.Size() == (n >= sizeof(std::uint32_t) + player.Bytes().size() ? player.Size() : 0u));  // whole, or none of it
		CHECK(toChest.Size() == 0u);
	}
}
