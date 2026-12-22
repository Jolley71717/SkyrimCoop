#include "Test.h"

#include "game/CollectRules.h"

// When a reference of ours may go to the engine's garbage collector (src/game/CollectRules.h).

using CollectRules::Answer;

TEST("collect: a reference of ours that is out of the world is given")
{
	CHECK(CollectRules::Judge({}) == Answer::kGive);
}

TEST("collect: never with the temporary bit on, its id would stay in the forms' map over freed memory")
{
	CHECK(CollectRules::Judge({ .temporary = true }) == Answer::kWait);
}

TEST("collect: not during a save or a load, but the tick after")
{
	CHECK(CollectRules::Judge({ .saving = true }) == Answer::kWait);
	CHECK(CollectRules::Judge({ .inWorld = false }) == Answer::kWait);
}

TEST("collect: a persistent one, one of the load order, or one the engine has taken back, is only marked")
{
	CHECK(CollectRules::Judge({ .persistent = true }) == Answer::kMarkOnly);
	CHECK(CollectRules::Judge({ .madeHere = false }) == Answer::kMarkOnly);
	// whatever else holds: it would never be freed by waiting
	CHECK(CollectRules::Judge({ .temporary = true, .persistent = true, .inWorld = false, .saving = true }) == Answer::kMarkOnly);
}
