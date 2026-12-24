// Who may use a house's chests: what goes back to a friend a chest closes to (src/game/HouseRules.h), and the server's book
// of owners and rights (common/HouseBook.h).

#include "Test.h"

#include "HouseBook.h"
#include "game/HouseRules.h"

using namespace std::chrono_literals;
using HouseRules::PutBook;
using HouseRules::Stack;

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
			for (const auto& stack : book.HandBack(CHEST, There())) {
				if (a_most-- == 0) {
					return;
				}
				chest[stack.kind] -= stack.count;
				bag[stack.kind] += stack.count;
				book.Took(CHEST, stack);
			}
			book.Settled(CHEST);
		}
	};

	World Friend()
	{
		World world;
		world.bag = { { SWORD.kind, 1 }, { BOOKS.kind, 3 } };
		return world;
	}

	constexpr std::uint64_t ADA = 0xA, BEN = 0xB, CLEO = 0xC;
	constexpr std::uint32_t BREEZEHOME = 0x000165A3, HJERIM = 0x000165A7;

	Houses::Book::Owner Owner(Houses::Rule a_rule, std::set<std::uint64_t> a_chosen = {})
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
	book.Settled(CHEST);
	CHECK(book.Size() == 1);
	CHECK(book.Put(OTHER, { SWORD.kind, HouseRules::MAX_COUNT }));
	CHECK(book.Count(OTHER, SWORD.kind) == HouseRules::MAX_COUNT);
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
	REQUIRE(read.Read(bytes, same));
	CHECK(read.Bytes() == bytes);
	REQUIRE(read.Read(bytes, [](std::uint32_t a_id) { return a_id == OTHER ? 0 : a_id; }));
	CHECK(read.Size() == 2);
	auto broken = bytes;
	broken.pop_back();
	CHECK(!read.Read(broken, same));
	CHECK(read.Size() == 0);
	broken = bytes;
	broken[0] = 200;
	CHECK(!read.Read(broken, same));
	CHECK(!read.Read({}, same));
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
	CHECK(!book.May(0, BREEZEHOME));  // no identity: never a chosen one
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
	CHECK((book.NotFor(BEN, BREEZEHOME, now + 70s) == std::vector<std::uint64_t>{ ADA }));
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
	CHECK((book.NotFor(BEN, BREEZEHOME, later) == std::vector<std::uint64_t>{ ADA }));  // Ada lets nobody in
	CHECK(book.NotFor(ADA, BREEZEHOME, later).empty());                                 // Ben lets Ada in
	CHECK(book.May(CLEO, BREEZEHOME));                                                 // by Ben
	CHECK((book.NotFor(CLEO, BREEZEHOME, later) == std::vector<std::uint64_t>{ ADA }));
}
