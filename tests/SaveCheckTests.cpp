#include "Test.h"

#include "game/SaveCheckRules.h"

// Whether the engine saves now, and why not (src/game/SaveCheckRules.h).

TEST("save check: dying and dead refuse a save, the rest of the life states do not")
{
	CHECK(!SaveCheckRules::RefusesLife(0));  // alive
	CHECK(SaveCheckRules::RefusesLife(1));   // dying
	CHECK(SaveCheckRules::RefusesLife(2));   // dead
	CHECK(!SaveCheckRules::RefusesLife(3));  // unconscious
	CHECK(!SaveCheckRules::RefusesLife(7));  // essential down
	CHECK(!SaveCheckRules::RefusesLife(8));  // bleeding out
}

TEST("save check: a player free to save reads can=1 why=none")
{
	CHECK(SaveCheckRules::Reply({}) == "can=1 why=none");
}

TEST("save check: each reason read is told, in the engine's order")
{
	SaveCheckRules::State s;
	s.engineCan = false;
	s.mounting = true;
	CHECK(SaveCheckRules::Reply(s) == "can=0 why=mounting");
	s.savingDisabled = true;
	s.furnitureCamera = true;
	CHECK(SaveCheckRules::Reply(s) == "can=0 why=savingDisabled,mounting,furnitureCamera");
	s = {};
	s.engineCan = false;
	s.lifeState = 2;
	s.vats = true;
	s.paired = true;
	s.animatedCamera = true;
	s.transitionCamera = true;
	CHECK(SaveCheckRules::Why(s) == "dying,vats,paired,animatedCamera,transitionCamera");
}

TEST("save check: the engine's verdict is the one, a reason read beside a yes still told")
{
	SaveCheckRules::State s;
	s.mounting = true;
	CHECK(SaveCheckRules::Reply(s) == "can=1 why=mounting");
}

TEST("save check: an open menu that does not allow saving is named; the engine's refusal with no reason read is other")
{
	SaveCheckRules::State s;
	s.engineCan = false;
	s.menuBlocks = true;
	CHECK(SaveCheckRules::Reply(s) == "can=0 why=menu:?");
	s.menus = "Dialogue_Menu+CoopMenu";
	CHECK(SaveCheckRules::Reply(s) == "can=0 why=menu:Dialogue_Menu+CoopMenu");
	s.mounting = true;
	CHECK(SaveCheckRules::Why(s) == "mounting,menu:Dialogue_Menu+CoopMenu");
	s = {};
	s.engineCan = false;
	CHECK(SaveCheckRules::Reply(s) == "can=0 why=other");
}
