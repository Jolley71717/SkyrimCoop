// Which thread may write the game: the parts of src/MainThread.h with no game in them.
#include "HookThreads.h"
#include "MainQueue.h"
#include "OwnUpdate.h"
#include "Test.h"

#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

using HookThreads::Hook;

TEST("main queue: a piece of work that throws loses only itself; the rest runs at the next Drain, in order, before what came later")
{
	MainQueue        queue;
	std::vector<int> ran;
	queue.Post([&] { ran.push_back(1); });
	queue.Post([&] {
		queue.Post([&] { ran.push_back(4); });
		throw std::runtime_error("no");
	});
	queue.Post([&] { ran.push_back(2); });
	queue.Post({});
	queue.Post([&] { ran.push_back(3); });
	bool threw = false;
	try {
		queue.Drain();
	} catch (const std::runtime_error&) {
		threw = true;
	}
	CHECK(threw);
	CHECK(ran == std::vector<int>{ 1 });
	CHECK(queue.Drain() == 4);
	CHECK((ran == std::vector<int>{ 1, 2, 3, 4 }));
}

TEST("hook threads: a hook counts the thread it ran on, and only one off the main thread asks whether the tick runs")
{
	HookThreads::Record record;
	CHECK(record.Text() == "none");
	int asked = 0;
	record.Note(Hook::kActorUpdate, false, [&] { ++asked; return false; });
	record.Note(Hook::kActorUpdate, false, [&] { ++asked; return true; });
	record.Note(Hook::kHud, true, [&] { ++asked; return true; });
	record.Note(Hook::kHud, false, [&] { ++asked; return false; });
	CHECK(asked == 3);
	CHECK(record.Text() == "actorUpdate:0/2/1,hud:1/1/0");
	record.Note(Hook::kCount, true, [] { return false; });  // no such hook: nothing written
	CHECK(record.Text() == "actorUpdate:0/2/1,hud:1/1/0");
}

TEST("hook threads: a count stops, and the other threads' are still counted")
{
	HookThreads::Record record;
	for (std::uint32_t i = 0; i < HookThreads::Record::MOST + 50; ++i) {
		record.Note(Hook::kMovement, false, [] { return false; });
	}
	record.Note(Hook::kMovement, true, [] { return false; });
	CHECK(record.Text() == "movement:1/9999/0");
}

TEST("hook threads: every hook has a name of its own that a key=value line can hold")
{
	std::set<std::string_view> seen;
	for (const auto name : HookThreads::NAMES) {
		CHECK(!name.empty());
		CHECK(name.find_first_of(" =:,/") == std::string_view::npos);
		CHECK(seen.insert(name).second);
	}
	CHECK(HookThreads::NAMES.back() == "deathLoad");
}

TEST("own update: an object is ours to write inside its own update, on that thread, and no other object is")
{
	int one = 0, two = 0;
	CHECK(!OwnUpdate::Of(&one));
	CHECK(!OwnUpdate::Of(nullptr));
	{
		const OwnUpdate own{ &one };
		CHECK(OwnUpdate::Of(&one));
		CHECK(!OwnUpdate::Of(&two));
		CHECK(!OwnUpdate::Of(nullptr));
		bool elsewhere = true;
		std::thread{ [&] { elsewhere = OwnUpdate::Of(&one); } }.join();
		CHECK(!elsewhere);
		{
			const OwnUpdate inner{ &two };  // an update that runs another's
			CHECK(OwnUpdate::Of(&two));
			CHECK(!OwnUpdate::Of(&one));
		}
		CHECK(OwnUpdate::Of(&one));
	}
	CHECK(!OwnUpdate::Of(&one));
}
