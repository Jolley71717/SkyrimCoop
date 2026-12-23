#include "Test.h"

#include "game/FaceHeads.h"

#include <atomic>
#include <thread>
#include <vector>

// What the hook on the game's head building needs and no game does (src/game/FaceHeads.h).

using FaceHeads::Site;

TEST("face heads: both calls of the game's head building are hooked, or neither")
{
	const Site good{ .target = 0x1400'1000, .good = true };
	const Site other{ .target = 0x1400'2000, .good = false };
	const Site none{};
	CHECK(FaceHeads::HookThem(std::vector{ good, good }));
	CHECK(!FaceHeads::HookThem(std::vector{ good, other }));
	CHECK(!FaceHeads::HookThem(std::vector{ other, good }));
	CHECK(!FaceHeads::HookThem(std::vector{ good, none }));
	CHECK(!FaceHeads::HookThem({}));
}

TEST("face heads: a copy's layers are found by its address and form id, and none after a load")
{
	FaceHeads::Copies<std::vector<int>> copies;
	int                                 a = 0;
	int                                 b = 0;
	copies.Set(&a, 0xFF000801, { 1, 2 });
	REQUIRE(copies.Find(&a, 0xFF000801) != nullptr);
	CHECK(*copies.Find(&a, 0xFF000801) == std::vector<int>({ 1, 2 }));
	CHECK(copies.Find(&b, 0xFF000801) == nullptr);
	CHECK(copies.Find(&a, 0x00013BBB) == nullptr);  // another NPC the game made at that address
	const auto held = copies.Find(&a, 0xFF000801);
	copies.Set(&a, 0xFF000801, { 3 });  // written again for another face
	CHECK(copies.Size() == 1u);
	CHECK(*copies.Find(&a, 0xFF000801) == std::vector<int>{ 3 });
	copies.Clear();
	CHECK(copies.Find(&a, 0xFF000801) == nullptr);
	CHECK(*held == std::vector<int>({ 1, 2 }));  // a head being built goes on with what it found
}

TEST("face heads: a list written while loading threads read it is always a whole one")
{
	FaceHeads::Copies<std::vector<int>> copies;
	int                                 a = 0;
	copies.Set(&a, 1, std::vector<int>(16, 0));
	std::atomic_bool          stop = false;
	std::atomic_int           torn = 0;
	std::atomic_int           read = 0;
	std::vector<std::jthread> readers;
	for (int i = 0; i < 3; ++i) {
		readers.emplace_back([&] {
			while (!stop) {
				if (const auto list = copies.Find(&a, 1)) {
					for (const int v : *list) {
						torn += v != list->front() ? 1 : 0;
					}
					torn += list->size() != 16 ? 1 : 0;
					++read;
				}
			}
		});
	}
	for (int i = 1; i <= 20000 || read == 0; ++i) {
		copies.Set(&a, 1, std::vector<int>(16, i));
		if (i % 100 == 0) {
			copies.Clear();
		}
	}
	stop = true;
	readers.clear();
	CHECK(read > 0);
	CHECK(torn == 0);
}
