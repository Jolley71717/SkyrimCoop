#include "Test.h"
#include "SourceTree.h"

#include "game/ArrowLandingRules.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

// Arrows that land at once (src/game/ArrowLandings.h), on a model of the game's list: it looks at its room, and when it is
// full takes a bigger block, copies, frees the old one and only then counts the new entry, as the game's add does.

namespace
{
	struct List
	{
		std::vector<std::atomic<int>> frees;  // by block: how often each was freed; the model's memory is never really given back
		std::vector<std::vector<int>> blocks;
		std::atomic<std::size_t>      block = 0;
		std::atomic<std::size_t>      room = 4;
		std::atomic<std::size_t>      count = 0;
		std::atomic<std::size_t>      next = 1;
		std::atomic<int>              inside = 0;
		std::atomic<int>              most = 0;  // threads in the add at the same time

		explicit List(std::size_t a_most) : frees(a_most), blocks(a_most, std::vector<int>(a_most, 0)) {}

		void Add(int a_what)
		{
			const int now = ++inside;
			for (int seen = most.load(); now > seen && !most.compare_exchange_weak(seen, now);) {}
			const auto at = count.load();
			if (at >= room.load()) {
				const auto old = block.load();
				const auto fresh = next.fetch_add(1);
				std::this_thread::yield();  // the game takes and copies a block here
				if (fresh < blocks.size()) {
					for (std::size_t i = 0; i < at; ++i) {
						blocks[fresh][i] = blocks[old][i];
					}
					block = fresh;
				}
				room = at + 4;
				++frees[old];
			}
			std::this_thread::yield();
			if (at < blocks[block].size()) {
				blocks[block][at] = a_what;
			}
			count = at + 1;
			--inside;
		}
	};

	constexpr int THREADS = 8;
	constexpr int EACH = 250;
}

TEST("arrow landings: many threads adding at once lose nothing, and free no block twice")
{
	List                     list{ THREADS * EACH };
	ArrowLandingRules::Gate  gate;
	std::atomic<bool>        go = false;
	std::vector<std::thread> threads;
	for (int t = 0; t < THREADS; ++t) {
		threads.emplace_back([&, t] {
			while (!go) {
				std::this_thread::yield();
			}
			for (int i = 0; i < EACH; ++i) {
				gate.Pass([&] { list.Add(t * EACH + i + 1); });
			}
		});
	}
	go = true;
	for (auto& thread : threads) {
		thread.join();
	}
	CHECK(list.most == 1);
	CHECK(list.count == THREADS * EACH);
	for (const auto& times : list.frees) {
		CHECK(times <= 1);
	}
	std::vector<int> seen(THREADS * EACH + 1, 0);
	for (std::size_t i = 0; i < list.count; ++i) {
		++seen[static_cast<std::size_t>(list.blocks[list.block][i])];
	}
	for (int what = 1; what <= THREADS * EACH; ++what) {
		CHECK(seen[static_cast<std::size_t>(what)] == 1);
	}
	CHECK(gate.Adds() == THREADS * EACH);
}

TEST("arrow landings: one that finds another at it waits, and is counted; one alone is not")
{
	ArrowLandingRules::Gate gate;
	gate.Pass([] {});
	CHECK(gate.Adds() == 1);
	CHECK(gate.Met() == 0);
	bool        first = false;
	bool        order = false;
	std::thread other;
	gate.Pass([&] {
		other = std::thread{ [&] { gate.Pass([&] { order = first; }); } };
		for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds{ 10 }; gate.Met() == 0 && std::chrono::steady_clock::now() < until;) {
			std::this_thread::yield();
		}
		first = true;
	});
	other.join();
	CHECK(order);
	CHECK(gate.Adds() == 3);
	CHECK(gate.Met() == 1);
}

TEST("arrow landings: a thread that is in already never waits for itself")
{
	ArrowLandingRules::Gate gate;
	int                     ran = 0;
	gate.Pass([&] { gate.Pass([&] { ++ran; }); });
	CHECK(ran == 1);
	CHECK(gate.Met() == 0);
}

TEST("arrow landings: put in at the start, by a checked entry, and the add runs only through the gate")
{
	const auto source = SourceTree::Read(*SourceTree::Root() / "src/game/ArrowLandings.cpp");
	const auto count = [&](std::string_view a_text) {
		int n = 0;
		for (auto at = source.find(a_text); at != std::string::npos; at = source.find(a_text, at + 1)) {
			++n;
		}
		return n;
	};
	CHECK(count("original(") == 1);
	CHECK(count("gate.Pass([&] { original(a_manager, a_arrow); });") == 1);
	CHECK(count("EntryHook::Hook(entry, ArrowLandingRules::START_SE") == 1);
	CHECK(count("EntryHook::Hook(entry, ArrowLandingRules::START_AE") == 1);
	CHECK(SourceTree::Read(*SourceTree::Root() / "src/main.cpp").find("ArrowLandings::Install();") != std::string::npos);
	CHECK(SourceTree::Read(*SourceTree::Root() / "src/game/Shots.cpp").find("\" | landed {}\", ArrowLandings::Describe()") != std::string::npos);
}
