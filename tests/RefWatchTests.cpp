#include "Test.h"

#ifdef _WIN32

#	include "HeapGuard.h"
#	include "RefWatch.h"

#	include <chrono>
#	include <memory>
#	include <string>
#	include <thread>
#	include <vector>

namespace
{
	std::uint32_t Clock() { return 1234; }

	StackDepot::Depot& Depot()
	{
		static StackDepot::Depot depot;
		static const bool        made = depot.Make();
		return made ? depot : depot;
	}

	// A heap laid out as the game's (HeapGuard.h), first fit, merging what is free as it does.
	class Heap
	{
	public:
		Heap()
		{
			base = reinterpret_cast<std::uintptr_t>(VirtualAlloc(nullptr, ROOM, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
			InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(fields.data() + HeapRules::LOCK));
			Set(HeapRules::BASE, base);
			Set(HeapRules::USED, 0);
		}
		~Heap() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }
		Heap(const Heap&) = delete;
		Heap& operator=(const Heap&) = delete;

		static void* Alloc(void* a_heap, std::size_t a_size, std::uint32_t)
		{
			auto&      self = *static_cast<Heap*>(a_heap);
			const auto lock = reinterpret_cast<CRITICAL_SECTION*>(self.fields.data() + HeapRules::LOCK);
			EnterCriticalSection(lock);
			const auto     size = ((std::max)(a_size, std::size_t{ 16 }) + 15) & ~std::size_t{ 15 };
			std::uintptr_t header = 0;
			if (const auto last = self.Get(HeapRules::LAST)) {
				for (auto at = self.Get(HeapRules::FIRST);; at = Next(at)) {
					if ((Word(at) & HeapRules::FREE) != 0 && HeapRules::SizeAt(at) >= size) {
						header = at;
						break;
					}
					if (at == last) {
						break;
					}
				}
				if (!header) {
					header = Next(last);
					Word(header) = size;
					Word(header + 8) = last;
					self.Set(HeapRules::LAST, header);
					self.Set(HeapRules::USED, header + 0x20 + size - self.base);
				} else if (const auto room = HeapRules::SizeAt(header); room >= size + 0x40) {
					const auto rest = header + 0x20 + size;
					Word(header) = size;
					Word(rest) = (room - size - 0x20) | HeapRules::FREE;
					Word(rest + 8) = header;
					if (header == last) {
						self.Set(HeapRules::LAST, rest);
					} else {
						Word(Next(rest) + 8) = rest;
					}
				}
				Word(header) &= HeapRules::SIZE;
			} else {
				header = self.base;
				Word(header) = size;
				Word(header + 8) = 0;
				self.Set(HeapRules::FIRST, header);
				self.Set(HeapRules::LAST, header);
				self.Set(HeapRules::USED, 0x20 + size);
			}
			LeaveCriticalSection(lock);
			return reinterpret_cast<void*>(header + 0x20);
		}

		static void Free(void* a_heap, void* a_block, std::uint64_t)
		{
			auto&      self = *static_cast<Heap*>(a_heap);
			const auto lock = reinterpret_cast<CRITICAL_SECTION*>(self.fields.data() + HeapRules::LOCK);
			EnterCriticalSection(lock);
			auto header = reinterpret_cast<std::uintptr_t>(a_block) - 0x20;
			Word(header) |= HeapRules::FREE;
			if (const auto before = Word(header + 8); before != 0 && (Word(before) & HeapRules::FREE) != 0) {
				self.Merge(before, header);
				header = before;
			}
			if (header != self.Get(HeapRules::LAST) && (Word(Next(header)) & HeapRules::FREE) != 0) {
				self.Merge(header, Next(header));
			}
			++self.frees;
			LeaveCriticalSection(lock);
		}

		int Frees() const { return frees; }

	private:
		static constexpr std::size_t ROOM = 64 * 1024 * 1024;

		static std::uint64_t& Word(std::uintptr_t a_at) { return *reinterpret_cast<std::uint64_t*>(a_at); }
		static std::uintptr_t Next(std::uintptr_t a_header) { return a_header + 0x20 + HeapRules::SizeAt(a_header); }
		std::uint64_t         Get(std::size_t a_at) const { return HeapRules::Word(reinterpret_cast<std::uintptr_t>(fields.data()) + a_at); }
		void                  Set(std::size_t a_at, std::uint64_t a_value) { std::memcpy(fields.data() + a_at, &a_value, sizeof(a_value)); }
		void                  Merge(std::uintptr_t a_one, std::uintptr_t a_next)
		{
			Word(a_next) &= ~HeapRules::FREE;  // as the game's leaves it (+CED140)
			Word(a_one) = (HeapRules::SizeAt(a_one) + 0x20 + HeapRules::SizeAt(a_next)) | HeapRules::FREE;
			if (a_next == Get(HeapRules::LAST)) {
				Set(HeapRules::LAST, a_one);
			} else {
				Word(Next(a_one) + 8) = a_one;
			}
		}

		alignas(16) std::array<std::uint8_t, 0x2B0> fields{};  // first: the guard reads the heap's own by their place
		std::uintptr_t                              base = 0;
		int                                         frees = 0;
	};

	std::vector<PoolGuard::Report> heapFound;
	std::vector<RefWatch::Report>  refFound;

	struct World
	{
		World()
		{
			heapFound.clear();
			refFound.clear();
			started = guard->Start([](const PoolGuard::Report& a_report) { heapFound.push_back(a_report); }, Depot(), &Clock);
		}
		__declspec(noinline) void* New(std::size_t a_size) { return guard->Alloc(heap.get(), a_size, 16, &Heap::Alloc, _AddressOfReturnAddress()); }
		__declspec(noinline) void  Delete(void* a_block) { guard->Free(heap.get(), a_block, 0, &Heap::Free, _AddressOfReturnAddress()); }

		std::unique_ptr<Heap>             heap = std::make_unique<Heap>();
		std::unique_ptr<HeapGuard::Guard> guard = std::make_unique<HeapGuard::Guard>();
		bool                              started = false;
	};

	// Cells of the test's own: whose lists hold what.
	std::vector<std::pair<std::uintptr_t, std::uintptr_t>> lists;
	bool InList(std::uintptr_t a_cell, std::uintptr_t a_reference) { return std::ranges::find(lists, std::pair{ a_cell, a_reference }) != lists.end(); }

	struct Watched
	{
		Watched()
		{
			refFound.clear();
			lists.clear();
			watch->Start([](const RefWatch::Report& a_report) { refFound.push_back(a_report); }, &InList, Depot(), &Clock);
		}
		__declspec(noinline) void Make(std::uintptr_t a_at) { watch->Made(a_at, _AddressOfReturnAddress()); }
		__declspec(noinline) bool End(std::uintptr_t a_at, std::uint32_t a_form = 0xFF001234) { return watch->Ends(a_at, a_form, 0x3E, 0, _AddressOfReturnAddress()); }
		void                      Put(std::uintptr_t a_cell, std::uintptr_t a_at)
		{
			const bool held = InList(a_cell, a_at);  // then the game adds nothing
			if (!held) {
				lists.emplace_back(a_cell, a_at);
			}
			watch->Listed(a_cell, a_at, 0xFF001234, 0x3E, held);
		}
		static void Take(std::uintptr_t a_cell, std::uintptr_t a_at) { std::erase(lists, std::pair{ a_cell, a_at }); }

		std::unique_ptr<RefWatch::Watch> watch = std::make_unique<RefWatch::Watch>();
	};

	constexpr std::uintptr_t ACTOR = 0x200001000, CELL = 0x300000100, OTHER = 0x300000400;

	std::string Text(const RefWatch::Report& a_report)
	{
		CrashReport::Text<8192> text;
		RefWatch::AppendReport(text, a_report, Depot(), [&](std::uintptr_t a_cell) { text.AppendHex(a_cell); });
		return std::string{ text.View() };
	}
}

// --- the heaps ---

TEST("heap guard: a free is judged by the heap first, the record says which fault a stranger is")
{
	using HeapRules::Block;
	using PoolRules::Finding;
	using PoolRules::State;
	CHECK(HeapRules::JudgeFree(Block::kLive, State::kLive) == Finding::kNone);
	CHECK(HeapRules::JudgeFree(Block::kLive, State::kUnknown) == Finding::kNone);  // from before the guard
	CHECK(HeapRules::JudgeFree(Block::kLive, State::kFreed) == Finding::kNone);    // the heap holds it as in use: given out unseen
	CHECK(HeapRules::JudgeFree(Block::kFree, State::kUnknown) == Finding::kFreedTwice);
	CHECK(HeapRules::JudgeFree(Block::kNone, State::kFreed) == Finding::kFreedTwice);  // merged with its neighbor since
	CHECK(HeapRules::JudgeFree(Block::kNone, State::kUnknown) == Finding::kWrongAddress);
	CHECK(HeapRules::JudgeFree(Block::kNone, State::kLive) == Finding::kWrongAddress);
}

TEST("heap guard: a second free is found and goes no further, also of a block that was merged with its neighbor")
{
	World world;
	REQUIRE(world.started);
	const auto one = world.New(696);
	const auto two = world.New(696);
	const auto three = world.New(5000);
	world.Delete(one);
	world.Delete(two);  // merged into the first
	CHECK(heapFound.empty());
	world.Delete(two);
	REQUIRE(heapFound.size() == 1);
	CHECK(heapFound[0].what == PoolRules::Finding::kFreedTwice);
	CHECK(heapFound[0].seen.block == reinterpret_cast<std::uintptr_t>(two));
	CHECK(heapFound[0].seen.size == 696);
	CHECK(heapFound[0].seen.made.count != 0);
	CHECK(heapFound[0].seen.freed.count != 0);
	CHECK(heapFound[0].here.count != 0);
	world.Delete(one);
	CHECK(heapFound.size() == 2);
	CHECK(world.heap->Frees() == 2);
	world.Delete(three);
	CHECK(heapFound.size() == 2);
	CHECK(world.heap->Frees() == 3);
}

TEST("heap guard: a wrong address goes no further and the block around it is named")
{
	World      world;
	const auto before = Heap::Alloc(world.heap.get(), 700, 16);
	const auto block = static_cast<std::uint8_t*>(world.New(696));
	world.Delete(block + 0x20);  // as the last count of a reference that is gone would have it
	REQUIRE(heapFound.size() == 1);
	CHECK(heapFound[0].what == PoolRules::Finding::kWrongAddress);
	CHECK(heapFound[0].seen.block == reinterpret_cast<std::uintptr_t>(block));
	CHECK(heapFound[0].seen.offset == 0x20);
	world.Delete(block + 8);
	CHECK(heapFound.size() == 2);
	// What looks like a block of its own in there, but for the one before it.
	const auto inside = reinterpret_cast<std::uintptr_t>(block) + 0x40;
	const std::array<std::uint64_t, 8> words{ 16, 0, 0, 0, 0, 0, 16, inside };
	std::memcpy(block + 0x40, words.data(), sizeof(words));
	world.Delete(block + 0x60);
	CHECK(heapFound.size() == 3);
	heapFound.pop_back();
	CHECK(world.heap->Frees() == 0);
	world.Delete(block);
	world.Delete(before);  // from before the guard: nobody's fault
	CHECK(heapFound.size() == 2);
	CHECK(world.heap->Frees() == 2);
	world.Delete(before);
	CHECK(heapFound.size() == 3);
}

TEST("heap guard: four threads at once, no finding where nothing is wrong; what a block costs")
{
	World                    world;
	std::vector<std::thread> threads;
	for (std::uint32_t t = 0; t < 4; ++t) {
		threads.emplace_back([&, t] {
			std::vector<void*> mine;
			for (std::uint32_t i = 0; i < 20000; ++i) {
				if (mine.size() < 40) {
					mine.push_back(world.New(520 + (i * 7919 + t) % 3000));
				} else {
					world.Delete(mine[i % 40]);
					mine[i % 40] = mine.back();
					mine.pop_back();
				}
			}
			for (const auto block : mine) {
				world.Delete(block);
			}
		});
	}
	for (auto& thread : threads) {
		thread.join();
	}
	CHECK(heapFound.empty());
	const auto count = world.guard->Count();
	CHECK(count.made == count.freed);
	CHECK(count.noRoom == 0);

	const auto time = [](auto&& a_do) {
		const auto from = std::chrono::steady_clock::now();
		for (int i = 0; i < 200000; ++i) {
			a_do();
		}
		return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count() / 200000;
	};
	const auto with = time([&] { world.Delete(world.New(696)); });
	const auto without = time([&] { Heap::Free(world.heap.get(), Heap::Alloc(world.heap.get(), 696, 16), 0); });
	Watched    watched;
	const auto life = time([&] {
		watched.Make(ACTOR);
		watched.watch->Listed(CELL, ACTOR, 1, 0x3E, false);
		watched.End(ACTOR);
	});
	Test::Print("%s", std::format("  a block of a heap made and freed: {:.2f} us, {:.2f} without the guard; a reference made, listed and ended: {:.2f} us\n", with, without, life).c_str());
}

// --- references ---

TEST("reference watch: a cell's list is read as the game reads it")
{
	std::array<std::uintptr_t, 16> pairs{};
	constexpr std::uintptr_t       END = 0x140000010;
	const RefRules::List         list{ 8, END, pairs.data() };
	CHECK(!RefRules::Holds(list, ACTOR, 3));
	pairs[6] = 0x1111;  // two in the third chain, the second lies in pair 7
	pairs[7] = reinterpret_cast<std::uintptr_t>(&pairs[14]);
	pairs[14] = ACTOR;
	pairs[15] = END;
	CHECK(RefRules::Holds(list, ACTOR, 3 + 8));
	CHECK(RefRules::Holds(list, 0x1111, 3));
	CHECK(!RefRules::Holds(list, ACTOR, 2));
	CHECK(!RefRules::Holds(list, 0x2222, 3));
	pairs[15] = 0;  // taken out: the pair is empty, the address still stands in it
	CHECK(!RefRules::Holds(list, ACTOR, 3));
	pairs[15] = END;
	pairs[7] = 0x5555;  // a chain that leads out of the table
	CHECK(!RefRules::Holds(list, ACTOR, 3));
	pairs[7] = reinterpret_cast<std::uintptr_t>(&pairs[6]);  // or round and round
	CHECK(!RefRules::Holds(list, ACTOR, 3));
	CHECK(!RefRules::Holds({ 7, END, pairs.data() }, 0x1111, 3));
	CHECK(!RefRules::Holds({}, ACTOR, 3));
}

TEST("reference watch: one freed while a cell's list holds it is found, with its id, who let go and which cell")
{
	Watched game;
	game.Make(ACTOR);
	game.Put(CELL, ACTOR);
	CHECK(game.End(ACTOR, 0));  // the game ends it all the same; its id is the one it was listed with
	REQUIRE(refFound.size() == 1);
	CHECK(refFound[0].what == RefRules::Finding::kEndedWhileListed);
	CHECK(refFound[0].life.form == 0xFF001234);
	CHECK(refFound[0].cells[0] == CELL);
	const auto text = Text(refFound[0]);
	CHECK(text.contains("a reference was freed while a cell's list still holds it: character 0xFF001234 at "));
	CHECK(text.contains("SkyrimCoopTests.exe+0x"));
	CHECK(text.contains("in the list of 0x300000100"));

	// And the next one made there, which the list now holds without having counted it.
	game.Make(ACTOR);
	REQUIRE(refFound.size() == 2);
	CHECK(refFound[1].what == RefRules::Finding::kMadeWhileListed);
	CHECK(refFound[1].life.form == 0xFF001234);  // the old one, and who let go of it
	CHECK(refFound[1].life.endedThread != 0);

	// All of it one fault: that, a handle left at the first one's end, and the new one's end while the same list holds it.
	CHECK(!refFound[0].follows);
	CHECK(refFound[1].follows);
	CHECK(game.End(ACTOR));
	REQUIRE(refFound.size() == 3);
	CHECK(refFound[2].what == RefRules::Finding::kEndedWhileListed);
	CHECK(refFound[2].follows);
	game.watch->HandleLeft(ACTOR, _AddressOfReturnAddress());
	REQUIRE(refFound.size() == 4);
	CHECK(refFound[3].follows);
	CHECK(game.watch->Count().found == 1);
	CHECK(game.watch->Count().followed == 3);

	// But one that is put into another list and freed out of that is a fault of its own.
	game.Make(ACTOR);
	game.Put(OTHER, ACTOR);
	CHECK(game.End(ACTOR));
	REQUIRE(refFound.size() == 6);
	CHECK(!refFound[5].follows);
	CHECK(game.watch->Count().found == 2);
}

TEST("reference watch: one taken out of the list that held its address, put in again and freed in it is a fault of its own")
{
	Watched game;
	game.Make(ACTOR);
	game.Put(CELL, ACTOR);
	CHECK(game.End(ACTOR));
	game.Make(ACTOR);
	game.Put(CELL, ACTOR);  // held already: nothing is added, and its end there comes of the first one's
	CHECK(game.End(ACTOR));
	CHECK(game.watch->Count().found == 1);
	CHECK(game.watch->Count().followed == 2);
	game.Make(ACTOR);
	game.Take(CELL, ACTOR);
	game.Put(CELL, ACTOR);
	CHECK(game.End(ACTOR));
	REQUIRE(!refFound.empty());
	CHECK(refFound.back().what == RefRules::Finding::kEndedWhileListed);
	CHECK(!refFound.back().follows);
	CHECK(game.watch->Count().found == 2);
}

TEST("reference watch: a dead one put into another list is a fault of its own, seen as the next is made there")
{
	Watched game;
	game.Make(ACTOR);
	game.Put(CELL, ACTOR);
	CHECK(game.End(ACTOR));
	game.Put(OTHER, ACTOR);
	game.Make(ACTOR);
	REQUIRE(refFound.size() == 2);
	CHECK(refFound[1].what == RefRules::Finding::kMadeWhileListed);
	CHECK(!refFound[1].follows);
	CHECK(game.watch->Count().found == 2);
	CHECK(game.watch->Count().followed == 0);
}

TEST("reference watch: actions on an earlier or a later one with the same id are not said to be its own")
{
	static ActionLog::Ring<64> often;
	static ActionLog::Ring<64> actions;
	const auto                 did = [](auto& a_ring, const char* a_what, std::uint32_t a_at, std::uint32_t a_form = 0xFF000838) { a_ring.Add({ .at = a_at, .form = a_form, .what = a_what, .file = "a.cpp" }); };
	did(often, "move", 90);
	did(actions, "delete", 99);
	did(actions, "equip", 100);
	did(actions, "disable", 200);
	did(actions, "enable", 201);
	did(actions, "kill", 150, 0xFF000839);
	RefWatch::Life life{ .form = 0xFF000838, .ended = true, .madeThread = 1, .madeAt = 100, .endedThread = 1, .endedAt = 200 };
	const auto     text = [&] {
		CrashReport::Text<4096> out;
		RefWatch::AppendActionsOn(out, life, 300, often, actions);
		return std::string{ out.View() };
	};
	CHECK(text() ==
		  "\nThe mod's last actions on it, newest last:\n"
		  "  200 ms before, thread 0: equip 0xFF000838 (a.cpp:0)\n  100 ms before, thread 0: disable 0xFF000838 (a.cpp:0)\n"
		  "Not on it, but on an earlier one with its id:\n"
		  "  210 ms before, thread 0: move 0xFF000838 (a.cpp:0)\n  201 ms before, thread 0: delete 0xFF000838 (a.cpp:0)\n"
		  "After its end, on its id:\n  99 ms before, thread 0: enable 0xFF000838 (a.cpp:0)\n");
	life.madeThread = 0;  // made before the guard went in, at a time not known
	life.ended = false;
	CHECK(!text().contains("Not on it"));
	CHECK(!text().contains("After its end"));
	life = { .form = 0xFF000838, .madeThread = 1, .madeAt = 250 };
	CHECK(text().starts_with("\nThe mod's last actions on it: none that is still in the rings\nNot on it, but on an earlier one with its id:\n"));
}

TEST("reference watch: one that ends as it should is no finding, also after it moved between cells")
{
	Watched game;
	game.Make(ACTOR);
	game.Put(CELL, ACTOR);
	game.Take(CELL, ACTOR);
	game.Put(OTHER, ACTOR);
	game.Take(OTHER, ACTOR);
	CHECK(game.End(ACTOR));
	game.Make(ACTOR);
	CHECK(game.End(ACTOR));
	CHECK(game.End(ACTOR + 0x1000));  // from before the guard
	CHECK(refFound.empty());

	// Left in the first cell's list as it was put into the second's, and five more after.
	game.Make(ACTOR);
	game.Put(CELL, ACTOR);
	for (std::uintptr_t i = 0; i < 5; ++i) {
		game.Put(OTHER + i * 0x200, ACTOR);
		game.Take(OTHER + i * 0x200, ACTOR);
	}
	CHECK(game.End(ACTOR));
	REQUIRE(refFound.size() == 1);
	CHECK(refFound[0].cells[0] == CELL);
}

TEST("reference watch: one freed twice is found and not ended again, and a handle left is named")
{
	Watched game;
	game.Make(ACTOR);
	CHECK(game.End(ACTOR));
	CHECK(!game.End(ACTOR, 0x77));  // what lies there now is not its id any more
	REQUIRE(refFound.size() == 1);
	CHECK(refFound[0].what == RefRules::Finding::kEndedTwice);
	CHECK(refFound[0].life.form == 0xFF001234);
	CHECK(refFound[0].life.endedStack != 0);
	CHECK(Text(refFound[0]).contains("freed again (and not handed on) on thread "));
	game.Make(ACTOR);
	CHECK(game.End(ACTOR));
	CHECK(refFound.size() == 1);
	game.watch->HandleLeft(ACTOR, _AddressOfReturnAddress());
	REQUIRE(refFound.size() == 2);
	CHECK(refFound[1].what == RefRules::Finding::kHandleLeft);
	CHECK(refFound[1].life.form == 0xFF001234);
	CHECK(!refFound[1].follows);  // nothing was wrong with its end but this
	CHECK(game.watch->Count().found == 2);
}

#endif
