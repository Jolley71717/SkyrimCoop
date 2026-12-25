// Who may use a house's chests: what goes back to a friend a chest closes to (src/game/HouseRules.h), and the server's book
// of owners and rights (common/HouseBook.h).

#include "Settings.h"
#include "ServerFixture.h"
#include "game/HouseNews.h"
#include "game/MenuModel.h"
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
	CHECK(s.Join(4, "Ada", 0xA) == ada);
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
	s.Say(1, { { HJERIM }, Protocol::HouseRule::kSession, {} });  // never open to him
	s.Got(1), s.Got(2);
	auto undo = Move(E::kPut, 5, 4, HJERIM);
	undo.undo = true;
	auto undoPut = Move(E::kTake, 5, 5, HJERIM);
	undoPut.undo = true;
	s.Report(2, { Move(E::kTake, 5, 2, HJERIM), Move(E::kPut, 1, 3, HJERIM), undo, undoPut });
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
	s.Report(1, { Move(E::kTake, 5, 1, HJERIM) });  // the owner's own: his closed copy keeps up
	CHECK(Session::Moves(s.Got(2)).size() == 1);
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
	s.Report(1, { Move(E::kTake, 5, 1), Move(E::kTake, 1, 2, 0) });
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
	Houses::Ours ours;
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
