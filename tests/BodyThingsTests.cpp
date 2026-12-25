#include "Test.h"

#include "LootSaveRecord.h"
#include "game/BodyThings.h"
#include "game/LootRules.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <utility>
#include <vector>

// What a friend's dead horse, summon or made NPC holds stays the same however often its body is placed again
// (src/game/BodyThings.h, LootRules::SpawnBook).

namespace
{
	using BodyThings::Kind;
	using BodyThings::Stack;
	using BodyThings::Things;
	using Protocol::LootEntry;
	using Book = LootRules::SpawnBook;

	constexpr std::uint32_t HIDE = 0x0003AD93, POTION = 0x00065C9C, SEPTIMS = 0xF, SWORD = 0x00012EB7, CUIRASS = 0x00012E49;
	const Book::Key         HORSE{ 0xFF000D80u, 1u };

	Stack Of(std::uint32_t a_base, std::uint32_t a_count) { return { .kind = { .base = a_base }, .count = a_count }; }

	Things Sorted(Things a_things)
	{
		std::ranges::stable_sort(a_things, {}, [](const Stack& a_one) { return a_one.kind.base; });
		return a_things;
	}

	// A copy here, and what the game's side does to it.
	struct Body
	{
		Book::Copy copy;
		Things     things;

		void Make(const LootEntry& a_move)
		{
			if (a_move.Puts()) {
				BodyThings::Add(things, Of(a_move.itemId, a_move.count));
				return;
			}
			Drop({ .kind = { .base = a_move.itemId }, .count = a_move.count });
		}
		void Drop(const Stack& a_stack)
		{
			for (auto& one : things) {
				if (one.kind == a_stack.kind && !one.quest) {
					one.count -= (std::min)(one.count, a_stack.count);
				}
			}
			std::erase_if(things, [](const Stack& a_one) { return a_one.count == 0; });
		}
		void Change(const BodyThings::Change& a_change)
		{
			for (const auto& one : a_change.out) {
				Drop(one);
			}
			for (const auto& one : a_change.in) {
				BodyThings::Add(things, one);
			}
		}
	};

	using Lying = Body;  // (the book has a Body of its own)

	// This game: the book, when bodies are read, and our player's bag.
	struct Here : Book
	{
		BodyThings::Readings                    readings;
		BodyThings::PutIn                       putIn;
		BodyThings::Readings::Clock::time_point now{ std::chrono::seconds(1000) };
		bool                                    menu = false;  // it shows the body
		Things                                  bag;

		// Our player moves a thing that is theirs alone, or the body's own marked one: nobody else is told.
		void Moves(Lying& a_body, const Stack& a_stack, bool a_put)
		{
			Lying hands{ {}, std::move(bag) };
			(a_put ? hands : a_body).Drop(a_stack);
			BodyThings::Add(a_put ? a_body.things : hands.things, a_stack);
			bag = std::move(hands.things);
			putIn.Moved({ a_body.copy.id, a_body.copy.handle }, a_stack.kind, a_stack.quest, a_stack.count, a_put, menu);
			readings.AtOnce(HORSE);
		}
	};

	// As LootSync's frame with the body lying dead here (LootSync::GiveBack, TendBodies, SyncSpawn), 16 ms after the one before:
	// a body is read every two seconds, not each frame.
	void Frame(Here& a_book, Body& a_body, bool a_waits = false)
	{
		a_book.now += std::chrono::milliseconds(16);
		if (a_book.menu) {
			a_book.readings.AtOnce(HORSE);
			return;
		}
		for (const auto& on : a_book.putIn.Bodies()) {
			for (const auto& stack : a_book.putIn.Back(on)) {
				a_body.Drop(stack);
				BodyThings::Add(a_book.bag, stack);
			}
		}
		if (const auto held = a_book.Held(HORSE, a_body.copy)) {
			a_body.Change(BodyThings::ToHold(a_body.things, held->things));
			a_book.Given(HORSE, a_body.copy);
		} else if (a_book.readings.Due(HORSE, a_book.now) && a_book.Reads(HORSE, a_body.copy, a_waits)) {
			a_book.readings.Read(HORSE, a_book.now);
			a_book.Keep(HORSE, a_body.copy, a_body.things, {});
		}
		for (const auto& move : a_book.Sync(HORSE, a_body.copy)) {
			a_body.Make(move);
		}
	}

	LootEntry Move(std::uint32_t a_number, std::uint8_t a_kind, std::uint32_t a_item, std::uint32_t a_count)
	{
		return { .number = a_number, .playerId = 2, .holderId = HORSE.first, .itemId = a_item, .count = a_count, .spawner = HORSE.second, .kind = a_kind };
	}

	// Our player's own move on the copy shown.
	void Ours(Here& a_book, Body& a_body, std::uint8_t a_kind, std::uint32_t a_item, std::uint32_t a_count)
	{
		const auto move = Move(0, a_kind, a_item, a_count);
		a_body.Make(move);
		a_book.readings.AtOnce(HORSE);
		CHECK(a_book.Add(move, a_body.copy));
	}
}

TEST("body things: a body placed again holds what the first one did, not another roll")
{
	Here book;
	Body first{ { 0xFF000D01, 1 }, { Of(HIDE, 1), Of(POTION, 1) } };
	Frame(book, first);
	Body second{ { 0xFF000D02, 2 }, { Of(HIDE, 1), Of(SEPTIMS, 40), Of(0x3ADA4, 1) } };
	Frame(book, second);
	CHECK(Sorted(second.things) == Sorted(first.things));
	CHECK(book.bodiesGiven == 1u);
	Frame(book, second);
	CHECK(book.bodiesGiven == 1u);
	CHECK(Sorted(second.things) == Sorted(first.things));
}

TEST("body things: what a player took of the roll stays taken, walk after walk")
{
	Here book;
	Body body{ { 0xFF000D01, 1 }, { Of(HIDE, 1), Of(POTION, 1) } };
	Frame(book, body);
	Ours(book, body, LootEntry::kTake, POTION, 1);
	for (std::uint32_t walk = 2; walk < 8; ++walk) {
		if (walk % 2 == 0) {
			book.now += BodyThings::Readings::EVERY;
			Frame(book, body);  // read again before they go, or not
		}
		body = { { 0xFF000D00 + walk, walk }, { Of(HIDE, 1), Of(POTION + walk, 1) } };
		Frame(book, body);
		CHECK((body.things == Things{ Of(HIDE, 1) }));
	}
}

TEST("body things: the moves a body's things hold already are not made on the next copy again, the later ones are, once")
{
	Here book;
	Body first{ { 0xFF000D01, 1 }, { Of(HIDE, 1) } };
	Frame(book, first);
	Ours(book, first, LootEntry::kPut, SEPTIMS, 5);
	Frame(book, first);  // read: the five are in it
	CHECK(book.Add(Move(7, LootEntry::kPut, POTION, 2), {}));  // a friend's, while none is shown
	Body second{ { 0xFF000D02, 2 }, { Of(HIDE, 1), Of(SWORD, 1) } };
	Frame(book, second);
	CHECK((Sorted(second.things) == Sorted({ Of(HIDE, 1), Of(SEPTIMS, 5), Of(POTION, 2) })));
	CHECK(!book.Add(Move(7, LootEntry::kPut, POTION, 2), {}));  // told again by a catch-up
	Body third{ { 0xFF000D02, 3 }, {} };  // the engine gave the old copy's id out again
	Frame(book, third);
	CHECK(Sorted(third.things) == Sorted(second.things));
}

TEST("body things: a copy is not read while a move for it waits, nor another copy than the one that holds them")
{
	Book             book;
	const Book::Copy copy{ 0xFF000D01, 1 };
	CHECK(!book.Reads(HORSE, {}, false));
	CHECK(!book.Reads(HORSE, copy, true));
	CHECK(book.Add(Move(1, LootEntry::kPut, SEPTIMS, 5), {}));
	CHECK(!book.Reads(HORSE, copy, false));  // not made there yet
	CHECK(book.Sync(HORSE, copy).size() == 1u);
	CHECK(book.Reads(HORSE, copy, false));
	CHECK(book.Keep(HORSE, copy, { Of(SEPTIMS, 5) }, {}));
	CHECK(!book.Keep(HORSE, copy, { Of(SEPTIMS, 5) }, {}));  // no news
	CHECK(!book.Reads(HORSE, { 0xFF000D01, 2 }, false));
	CHECK(book.Held(HORSE, copy) == nullptr);
	CHECK(book.Held(HORSE, { 0xFF000D01, 2 }) != nullptr);
	book.Gone(HORSE);  // the key may be another's next
	CHECK(book.Held(HORSE, { 0xFF000D01, 2 }) == nullptr);
	CHECK(book.Keep(HORSE, copy, { Of(SEPTIMS, 5) }, {}));
	book.Clear();  // a load: its world has no such body
	CHECK(book.Held(HORSE, { 0xFF000D01, 2 }) == nullptr);
}

TEST("body things: moves past the book's bounds are in what is read, so the body is not cut short any more")
{
	Book             book;
	const Book::Copy copy{ 0xFF000D01, 1 };
	for (std::uint32_t i = 1; i <= Book::MAX_MOVES; ++i) {
		REQUIRE(book.Add(Move(i, LootEntry::kPut, SEPTIMS, 1), {}));
	}
	(void)book.Sync(HORSE, copy);
	CHECK(!book.Add(Move(Book::MAX_MOVES + 1, LootEntry::kPut, SEPTIMS, 1), copy));
	CHECK(book.CutShort().Has(HORSE));
	REQUIRE(book.Reads(HORSE, copy, false));
	CHECK(book.Keep(HORSE, copy, { Of(SEPTIMS, Book::MAX_MOVES + 1) }, {}));
	CHECK(!book.CutShort().Has(HORSE));
}

TEST("body things: no more bodies than the bound are kept; one kept is still read again")
{
	Here book;
	for (std::uint32_t i = 0; i < Book::MAX_BODIES; ++i) {
		const Book::Key key{ 0xFF100000u + i, 1u };
		REQUIRE(book.Reads(key, { 0xFF200000u + i, i + 1 }, false));
		book.Keep(key, { 0xFF200000u + i, i + 1 }, {}, {});
	}
	CHECK(book.Bodies() == Book::MAX_BODIES);
	CHECK(!book.Reads(HORSE, { 0xFF000D01, 1 }, false));
	CHECK(book.Reads({ 0xFF100000u, 1u }, { 0xFF200000u, 1u }, false));
}

TEST("body things: a tempered, enchanted, poisoned or stolen thing is another than the plain one, and comes back as it was")
{
	Stack tempered{ .kind = { .base = SWORD, .health = 1.6f, .effects = { { 0x3EB43, 20.0f, 0, 3 } }, .enchantmentMax = 500, .charge = 120.0f, .name = "Dawn" }, .count = 1 };
	Stack stolen{ .kind = { .base = SEPTIMS, .owner = 0x13BA1 }, .count = 9 };
	CHECK(!tempered.kind.Plain());
	CHECK(!stolen.kind.Plain());
	CHECK(Of(SWORD, 3).kind.Plain());
	const Things want{ Of(SWORD, 1), tempered, stolen };
	const auto   change = BodyThings::ToHold(Things{ Of(SWORD, 2), Of(SEPTIMS, 9) }, want);
	CHECK((change.out == Things{ Of(SWORD, 1), Of(SEPTIMS, 9) }));
	CHECK((change.in == Things{ tempered, stolen }));
	CHECK(BodyThings::ToHold(want, want).None());
}

TEST("body things: what both hold stays on the copy, so what it wears of that stays on")
{
	auto worn = Of(CUIRASS, 1);
	worn.worn = true;
	const auto change = BodyThings::ToHold(Things{ worn, Of(SWORD, 1) }, Things{ worn });
	CHECK(change.in.empty());
	CHECK((change.out == Things{ Of(SWORD, 1) }));
}

TEST("body things: a quest's thing on the copy is never taken off, stands for the first body's, and is lost with neither")
{
	auto quest = Of(POTION, 1);
	quest.quest = true;
	CHECK(BodyThings::ToHold(Things{ quest }, Things{}).None());
	CHECK(BodyThings::ToHold(Things{ quest }, Things{ quest }).None());
	CHECK(BodyThings::ToHold(Things{ quest }, Things{ Of(POTION, 1) }).None());
	CHECK(BodyThings::ToHold(Things{ Of(POTION, 1) }, Things{ quest }).None());
	CHECK((BodyThings::ToHold(Things{}, Things{ quest }).in == Things{ Of(POTION, 1) }));
	CHECK(BodyThings::Count(Things{ quest, Of(SEPTIMS, 9) }) == 10u);
}

TEST("body things: a marker means the same for the copy placed next")
{
	LootRules::TakenBook taken;
	const auto           none = [](std::uint32_t) { return 0u; };
	taken.Took(0xFF000D01, POTION, true);
	taken.Put(0xFF000D01, POTION, 2, 40);
	const auto record = taken.RecordOf(0xFF000D01);
	taken.Took(0xFF000D02, SWORD, true);  // of whatever had that id before
	taken.Give(0xFF000D02, record);
	const auto out = taken.Emptied(0xFF000D02, 10, none);
	REQUIRE(out.size() == 1u);
	CHECK((out[0] == std::pair{ POTION, 2u }));
	taken.Give(0xFF000D03, taken.RecordOf(0xFF000D99));
	CHECK(taken.Emptied(0xFF000D03, 10, none).empty());
}

namespace
{
	const Stack DAWN{ .kind = { .base = SWORD, .health = 1.6f, .effects = { { 0x3EB43, 20.0f, 0, 3 } }, .enchantmentMax = 500, .charge = 120.0f, .name = "Dawn" }, .count = 1 };

	std::uint32_t Has(const Things& a_things, const Stack& a_stack)
	{
		std::uint32_t n = 0;
		for (const auto& one : a_things) {
			n += one.kind == a_stack.kind ? one.count : 0;
		}
		return n;
	}
}

TEST("body things: what is our player's alone goes back into the bag as the menu shuts, once, as it was")
{
	Here book;
	book.bag = { DAWN };
	Body body{ { 0xFF000D01, 1 }, { Of(HIDE, 1) } };
	Frame(book, body);
	book.menu = true;
	book.Moves(body, DAWN, true);
	Frame(book, body);
	CHECK(Has(body.things, DAWN) == 1u);  // the menu shows it there
	CHECK(book.bag.empty());
	book.menu = false;
	Frame(book, body);
	CHECK((book.bag == Things{ DAWN }));
	CHECK((body.things == Things{ Of(HIDE, 1) }));
	Frame(book, body);
	Body next{ { 0xFF000D02, 2 }, { Of(POTION, 1) } };
	Frame(book, next);
	CHECK((book.bag == Things{ DAWN }));
	CHECK((next.things == Things{ Of(HIDE, 1) }));
}

TEST("body things: put in, taken back and left, a thing is there once; so with no menu, and across two menus")
{
	for (const int way : { 0, 1, 2 }) {
		Here book;
		book.bag = { DAWN };
		Body body{ { 0xFF000D01, 1 }, { Of(HIDE, 1) } };
		Frame(book, body);
		book.menu = way != 1;
		book.Moves(body, DAWN, true);
		Frame(book, body);
		if (way != 1) {
			if (way == 2) {
				book.menu = false;
				Frame(book, body);
				book.menu = true;
				Frame(book, body);
			}
			if (Has(body.things, DAWN) != 0) {
				book.Moves(body, DAWN, false);
			}
			book.menu = false;
			Frame(book, body);
		}
		Body next{ { 0xFF000D02, 2 }, {} };
		Frame(book, next);
		CHECK(Has(book.bag, DAWN) == 1u);
		CHECK(Has(next.things, DAWN) == 0u);
	}
}

TEST("body things: the body's own enchanted thing stays its own, and taken right before our player leaves it is not on the next copy")
{
	Here book;
	Body body{ { 0xFF000D01, 1 }, { DAWN } };
	Frame(book, body);
	book.menu = true;
	book.Moves(body, DAWN, false);
	book.Moves(body, DAWN, true);  // taken, and put in again
	book.menu = false;
	Frame(book, body);
	CHECK((body.things == Things{ DAWN }));
	CHECK(book.bag.empty());
	book.menu = true;
	Frame(book, body);
	book.Moves(body, DAWN, false);
	book.menu = false;
	Frame(book, body);  // the one frame before they are gone
	Body next{ { 0xFF000D02, 2 }, {} };
	Frame(book, next);
	CHECK(Has(next.things, DAWN) == 0u);
	CHECK((book.bag == Things{ DAWN }));
}

TEST("body things: a take no menu shows is not our player's put turned round, and what goes back is counted by kind")
{
	BodyThings::PutIn             putIn;
	const BodyThings::PutIn::Body on{ 0xFF000D01, 1 };
	putIn.Moved(on, DAWN.kind, false, 1, false, false);
	CHECK(putIn.Bodies().empty());
	putIn.Moved(on, DAWN.kind, false, 1, true, false);
	auto plain = DAWN.kind;
	plain.health = 0.0f;
	putIn.Moved(on, plain, false, 3, true, true);
	auto stolen = plain;
	stolen.owner = 0x13BA1;  // the mark a take gives
	putIn.Moved(on, stolen, false, 1, false, true);
	const auto back = putIn.Back(on);
	REQUIRE(back.size() == 2u);
	CHECK(back[0] == DAWN);
	CHECK((back[1] == Stack{ .kind = plain, .count = 2 }));
	CHECK(putIn.Back(on).empty());
}

TEST("body things: a reading that could not be made is still due the next frame")
{
	BodyThings::Readings readings;
	const auto           t = BodyThings::Readings::Clock::time_point{ std::chrono::seconds(1000) };
	CHECK(readings.Due(HORSE, t));
	CHECK(readings.Due(HORSE, t));  // it was not made: a move was not noted yet
	readings.Read(HORSE, t);
	CHECK(!readings.Due(HORSE, t + std::chrono::milliseconds(1999)));
	CHECK(readings.Due(HORSE, t + BodyThings::Readings::EVERY));
	readings.AtOnce(HORSE);
	CHECK(readings.Due(HORSE, t));
}

TEST("body things: a staff's charge is part of it, so it does not come back full")
{
	const Stack used{ .kind = { .base = SWORD, .charge = 40.0f }, .count = 1 };
	CHECK(!used.kind.Plain());
	const auto change = BodyThings::ToHold(Things{ Of(SWORD, 1) }, Things{ used });
	CHECK((change.out == Things{ Of(SWORD, 1) }));
	CHECK((change.in == Things{ used }));
}

// The horse's friend has left, and our player saves beside it: the save has our player's bags, and of the horse only our moves
// that were still on their way. The horse itself is in no save; it is placed again after it, from memory. That the moves are written
// and read back as they are was so before bodies were kept (LootSaveRecord): held here for a body's. The horse placed after it is new.
TEST("body things: with its friend gone, a save writes the horse's moves on their way as they are, and reads them back so")
{
	Here book;
	Body horse{ { 0xFF000D01, 1 }, { Of(HIDE, 1), Of(POTION, 1) } };
	Frame(book, horse);
	auto take = Move(0, LootEntry::kTake, POTION, 1);
	auto put = Move(0, LootEntry::kPut, SEPTIMS, 5);
	take.playerId = put.playerId = 0;
	take.tag = 11;
	put.tag = 12;
	put.stolenFrom = 0x13BA1;
	horse.Make(take);
	horse.Make(put);
	CHECK(book.Add(take, horse.copy));
	CHECK(book.Add(put, horse.copy));

	// A friend's move for the horse that waits is not in the save: its copy is not either.
	LootRules::Waiting waiting;
	waiting.Add(Move(3, LootEntry::kPut, HIDE, 1), {}, { HORSE, 1u, LootRules::Waiting::StaysInSave(true, false) });
	int written = 0;
	waiting.ForEach([&](const LootEntry&) { ++written; });
	CHECK(written == 0);

	const LootSaveRecord::Record record{ .logId = 0x1234567890ull, .next = 9, .owner = 77, .moves = { take, put } };
	const auto                   bytes = LootSaveRecord::Write(record);
	const auto                   read = LootSaveRecord::Read(LootSaveRecord::VERSION, bytes);
	REQUIRE(read.has_value());
	CHECK(*read == record);
	REQUIRE(read->moves.size() == 2u);
	CHECK(read->moves[0].holderId == HORSE.first);
	CHECK(read->moves[0].spawner == HORSE.second);
	CHECK(read->moves[1].stolenFrom == 0x13BA1u);
	auto cut = bytes;
	cut.pop_back();
	CHECK(!LootSaveRecord::Read(LootSaveRecord::VERSION, cut));

	// This game goes on: the horse is placed again with what it held, though nobody runs it.
	Body after{ { 0xFF000D02, 2 }, { Of(HIDE, 1), Of(SWORD, 1) } };
	Frame(book, after);
	CHECK((Sorted(after.things) == Sorted({ Of(HIDE, 1), Of(SEPTIMS, 5) })));

	// That save is loaded: the book is another world's, and gives nothing to a copy there.
	book.Clear();
	CHECK(book.Held(HORSE, { 0xFF000D03, 3 }) == nullptr);
	CHECK(book.Sync(HORSE, { 0xFF000D03, 3 }).empty());
}
