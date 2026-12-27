#include "Test.h"

#include "SourceTree.h"
#include "game/LootRules.h"
#include "game/PutByRules.h"

#include <chrono>
#include <set>

using namespace PutByRules;

namespace
{
	const auto T0 = std::chrono::steady_clock::time_point{} + 1h;

	// A holder, the chest of its quest, the container with the rest and the bag, as the game's moves change them.
	struct World
	{
		Facts         facts;
		std::uint32_t chest = 0, bag = 0;
		int           moves = 0, said = 0;
		To            last = To::kNone;
		Mover         mover;

		void Second(int a_second, bool a_moves = true)
		{
			const auto look = mover.Next(facts, T0 + std::chrono::seconds(a_second));
			if (look.moved != To::kNone) {
				++said;
				last = look.moved;
			}
			if (look.move == To::kNone) {
				return;
			}
			++moves;
			if (!a_moves) {
				return;
			}
			if (look.move == To::kBag) {
				bag += facts.held + (facts.owed ? facts.home : 0);
				facts.home = facts.owed ? 0 : facts.home;
			} else {
				(look.move == To::kHome ? facts.home : chest) += facts.held;
			}
			facts.held = 0;
		}
	};
}

TEST("put by: the scan's row is the embassy's, and all but the holder are each player's own")
{
	REQUIRE(LootRules::LENT.size() == 1);
	const auto& row = LootRules::LENT[0];
	CHECK(std::string_view{ row.quest } == "MQ201");
	CHECK(row.opens == 70 && row.emptied == 90 && row.done == 230);
	CHECK(row.holder == 0x00039F1E && row.chest == 0x00039CF1 && row.home == 0x000539EF);
	const std::set<std::uint32_t> none;
	CHECK(LootRules::IsStash(row.chest, none, none));
	CHECK(LootRules::IsStash(row.home, none, none));
}

TEST("put by: before the quest's own stage nothing is moved, after it to its chest, and after the embassy to the rest")
{
	CHECK(Where({ .held = 3 }) == To::kNone);  // stage 90 will do it
	CHECK(Where({ .emptied = true, .held = 3 }) == To::kChest);
	CHECK(Where({ .emptied = true, .done = true, .held = 3 }) == To::kHome);
	CHECK(Where({ .done = true, .held = 3 }) == To::kHome);  // stage 90 was left out here
	CHECK(Where({ .emptied = true, .done = true, .home = 9 }) == To::kNone);
	CHECK(Where({ .emptied = true }) == To::kNone);
}

TEST("put by: with the way to the rest locked and no key, all of it comes into the bag")
{
	CHECK(Where({ .emptied = true, .done = true, .barred = true, .held = 3 }) == To::kBag);
	CHECK(Where({ .emptied = true, .done = true, .barred = true, .owed = true, .home = 9 }) == To::kBag);  // the key itself is in there
	CHECK(Where({ .emptied = true, .done = true, .barred = true, .home = 9 }) == To::kNone);  // their own things, long after
	CHECK(Where({ .emptied = true, .done = true, .barred = true }) == To::kNone);
	CHECK(Where({ .emptied = true, .barred = true, .held = 3, .home = 9 }) == To::kChest);  // they are at the embassy still
}

TEST("put by: what lies in the quest's own chest is moved only when our player can't go back for it")
{
	CHECK(Where({ .emptied = true, .done = true, .chest = 4 }) == To::kNone);  // they came out by the trapdoor
	CHECK(Where({ .emptied = true, .done = true, .cutOff = true, .chest = 4 }) == To::kHome);
	CHECK(Where({ .emptied = true, .done = true, .barred = true, .cutOff = true, .chest = 4 }) == To::kBag);
	CHECK(Where({ .emptied = true, .cutOff = true, .chest = 4 }) == To::kNone);  // they are at the embassy still
	CHECK(Where({ .emptied = true, .cutOff = true, .held = 1, .chest = 4 }) == To::kChest);
	CHECK(Lost({ .done = true, .cutOff = true, .held = 1, .chest = 4 }) == 5);
	CHECK(Lost({ .done = true, .held = 1, .chest = 4 }) == 1);

	// said once both are empty, not when the first is
	Mover mover;
	Facts facts{ .emptied = true, .done = true, .cutOff = true, .held = 1, .chest = 4 };
	CHECK(mover.Next(facts, T0).move == To::kNone);
	CHECK(mover.Next(facts, T0 + SETTLES).move == To::kHome);
	facts.held = 0;
	CHECK(mover.Next(facts, T0 + SETTLES + 1s).moved == To::kNone);
	facts.chest = 0;
	CHECK(mover.Next(facts, T0 + SETTLES + 2s).moved == To::kHome);
}

TEST("put by: nothing is moved while a container is on screen")
{
	CHECK(Where({ .emptied = true, .container = true, .held = 3 }) == To::kNone);
	CHECK(Where({ .emptied = true, .done = true, .container = true, .barred = true, .held = 3, .home = 1 }) == To::kNone);
	World world{ .facts = { .emptied = true, .container = true, .held = 1 } };
	for (int s = 0; s < 60; ++s) {
		world.Second(s);
	}
	CHECK(world.moves == 0);
	world.facts.container = false;
	world.facts.held = 4;
	for (int s = 60; s < 65; ++s) {
		world.Second(s);
	}
	CHECK(world.moves == 0);  // it has just been shut
	world.Second(65);
	CHECK(world.moves == 1 && world.chest == 4);
}

TEST("put by: moved once and said once, whatever is looked at afterwards")
{
	for (const bool done : { false, true }) {
		for (const bool barred : { false, true }) {
			World world{ .facts = { .emptied = true, .done = done, .barred = barred, .owed = true, .held = 5, .home = 7 } };
			for (int s = 0; s < 300; ++s) {
				world.Second(s);
			}
			CHECK(world.moves == 1);
			CHECK(world.said == 1);
			CHECK(world.last == (!done ? To::kChest : barred ? To::kBag : To::kHome));
			CHECK(world.facts.held == 0);
			CHECK(world.facts.home + world.chest + world.bag == 12);
			CHECK(world.bag == (done && barred ? 12u : 0u));
		}
	}
}

TEST("put by: the quest's own stage is left to do it when it is only a moment behind")
{
	World world{ .facts = { .emptied = true, .held = 5 } };
	for (int s = 0; s < 3; ++s) {
		world.Second(s);
	}
	world.facts.held = 0;  // its fragment came to it
	for (int s = 3; s < 60; ++s) {
		world.Second(s);
	}
	CHECK(world.moves == 0 && world.said == 0);
}

TEST("put by: a move that does nothing is tried six times, and nothing is said of it")
{
	World world{ .facts = { .emptied = true, .held = 5 } };
	for (int s = 0; s < 600; ++s) {
		world.Second(s, false);
	}
	CHECK(world.moves == TRIES);
	CHECK(world.mover.GaveUp());
	CHECK(world.said == 0);
}

TEST("put by: a second lot is moved and said too")
{
	World world{ .facts = { .emptied = true, .held = 5 } };
	int   s = 0;
	for (; s < 30; ++s) {
		world.Second(s);
	}
	world.facts.held = 2;
	for (; s < 60; ++s) {
		world.Second(s);
	}
	CHECK(world.moves == 2 && world.said == 2 && world.chest == 7);
}

TEST("put by: it is looked at each tick, forgotten at each load, and leaves quest items and owners as the quest does")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto flat = [&](const char* a_file) {
		auto code = SourceTree::WithoutComments(SourceTree::Read(*root / a_file));
		std::erase_if(code, [](char a_c) { return a_c == ' ' || a_c == '\t' || a_c == '\n' || a_c == '\r'; });
		return code;
	};
	const auto main = flat("src/main.cpp");
	CHECK(main.contains("PutBy::Frame();"));
	std::size_t forgets = 0, others = 0;
	for (auto at = main.find("PutBy::ForgetWorld();"); at != std::string::npos; at = main.find("PutBy::ForgetWorld();", at + 1)) {
		++forgets;
	}
	for (auto at = main.find("ControlsBack::ForgetWorld();"); at != std::string::npos; at = main.find("ControlsBack::ForgetWorld();", at + 1)) {
		++others;
	}
	CHECK(forgets == 3 && forgets == others);
	const auto keeps = flat("src/game/Keeps.cpp");
	CHECK(keeps.contains("\"RemoveAllItems\",RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(a_to),true,false),none);"));
	const auto code = flat("src/game/PutBy.cpp");
	CHECK(code.contains("if(look.move==To::kBag&&one.seen.owed&&one.seen.home!=0){"));
	CHECK(code.contains("if(look.moved==To::kBag){settled=true;}"));
	CHECK(code.contains("if(PutByRules::Settles(done&&stages->second,barred,key)){settled=true;}"));
	CHECK(code.contains("friends=now-*company<PutByRules::NOBODY;"));
	CHECK(main.contains("PutBy::WriteCoSave(a_intf);"));
	CHECK(main.contains("type==PutBy::COSAVE_PUT_BY){PutBy::ReadCoSave(a_intf,version,length);}"));
	CHECK(main.contains("PutBy::RevertCoSave();"));
	const auto forget = code.find("voidForgetWorld()");
	REQUIRE(forget != std::string::npos);
	CHECK(!code.substr(forget, code.find('}', code.find('}', forget) + 1) - forget).contains("settled"));  // a load that failed goes on in the same world
	CHECK(code.contains("!(value.second&&value.second->IsQuestObject())"));
	CHECK(code.contains(".container=ui&&ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME)"));
}

TEST("put by: the rest at Delphine's comes into the bag once in a world, and is theirs from then on")
{
	CHECK(Owed(false, false, false));  // the group has just left
	CHECK(Owed(false, true, true));    // an older save: the key to the door is behind it
	CHECK(!Owed(false, true, false));  // an older save, a chest they use
	CHECK(!Owed(true, false, true));
	CHECK(!Owed(true, true, true));
	// settled, and a late lot: that alone, and what they keep there stays
	World world{ .facts = { .emptied = true, .done = true, .barred = true, .held = 2, .home = 40 } };
	for (int s = 0; s < 120; ++s) {
		world.Second(s);
	}
	CHECK(world.moves == 1 && world.said == 1 && world.bag == 2 && world.facts.home == 40);
}

TEST("put by: the chest is not theirs yet while the key to its door lies in it")
{
	CHECK(Settles(true, false, false));
	CHECK(!Settles(true, false, true));  // the door stands open: it may be locked again before they come
	CHECK(!Settles(true, true, false));
	CHECK(!Settles(false, false, false));
}

TEST("put by: the chest is behind our player once the group has left, or shut off with nobody to end it for them")
{
	CHECK(Behind(true, true, true, false));
	CHECK(!Behind(true, true, true, true));    // at the embassy still
	CHECK(Behind(false, true, false, false));  // they never went in, and are alone now
	CHECK(!Behind(false, true, true, false));  // the others may yet come out
	CHECK(!Behind(false, true, false, true));
	CHECK(!Behind(false, false, false, false));
}

TEST("put by: the stage that opens the holder is known, and no other step is made in its frame")
{
	CHECK(Opens("MQ201", 70));
	CHECK(!Opens("MQ201", 90));
	CHECK(!Opens("MQ202", 70));
	CHECK(IsHolder(0x00039F1E));
	CHECK(!IsHolder(0x00039CF1));
	CHECK(!IsHolder(0));
	const auto root = SourceTree::Root();
	REQUIRE(root);
	auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	std::erase_if(code, [](char a_c) { return a_c == ' ' || a_c == '\t' || a_c == '\n' || a_c == '\r'; });
	CHECK(code.contains("if(PutByRules::Opens(name,a_entry.index)){busyWatch.Opens(Clock::now());}"));
	CHECK(code.contains("i<STEPS_PER_FRAME&&!busy&&!busyWatch.AwaitsHolder();"));
	CHECK(code.contains(".holder=holder,"));
}
