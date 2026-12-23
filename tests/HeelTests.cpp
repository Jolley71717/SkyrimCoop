#include "Test.h"

#include "game/HeelRules.h"

#include <limits>

// High heels on a friend's stand-in (src/game/HeelRules.h): what the rig reads of a stand-in's heels.

TEST("heels: no heel worn reads none, whatever the NPC node says")
{
	using HeelRules::Read;
	using HeelRules::Shown;
	CHECK(Read(true, 0.0f, 0.0f) == Shown::kNone);
	CHECK(Read(true, 0.2f, 0.0f) == Shown::kNone);  // under MIN_OFFSET: no heel
	CHECK(Read(false, 0.0f, 3.0f) == Shown::kNone);
	CHECK(Read(true, std::numeric_limits<float>::quiet_NaN(), 0.0f) == Shown::kNone);
	CHECK(Read(true, -4.0f, 0.0f) == Shown::kNone);
}

TEST("heels: a heel worn with RaceMenu loaded reads lifted when the NPC node is up, flat when it is not")
{
	using HeelRules::Read;
	using HeelRules::Shown;
	CHECK(Read(true, 4.25f, 4.25f) == Shown::kLifted);
	CHECK(Read(true, 4.25f, 2.2f) == Shown::kLifted);  // another transform on the node takes some off: still lifted
	CHECK(Read(true, 4.25f, 0.0f) == Shown::kFlat);
	CHECK(Read(true, 4.25f, 1.0f) == Shown::kFlat);
	CHECK(Read(true, 4.25f, std::numeric_limits<float>::quiet_NaN()) == Shown::kFlat);
}

TEST("heels: a heel worn without RaceMenu is said so, never flat")
{
	using HeelRules::Read;
	using HeelRules::Shown;
	CHECK(Read(false, 4.25f, 0.0f) == Shown::kNoRaceMenu);
	CHECK(HeelRules::Name(Shown::kNoRaceMenu) == "noRaceMenu");
	CHECK(HeelRules::Name(Shown::kFlat) == "flat");
	CHECK(HeelRules::Name(Shown::kLifted) == "lifted");
	CHECK(HeelRules::Name(Shown::kNone) == "none");
}
