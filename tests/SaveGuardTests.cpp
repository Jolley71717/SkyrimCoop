#include "Test.h"

#include "game/SaveGuardRules.h"

#include <array>

// Which save a death loads (src/game/SaveGuardRules.h): only one of the character playing.

namespace
{
	using SaveGuardRules::Pick;
	using SaveGuardRules::Save;

	constexpr std::uint32_t OURS = 0x1A2B3C4D;
	constexpr std::uint32_t OTHER = 0x55667788;

	// oldest first, as the engine's list
	constexpr std::array<Save, 5> SAVES{ {
		{ "Save1_1A2B3C4D_0_4F7572", OURS },
		{ "Save2_55667788_0_4F7468", OTHER },
		{ "Save3_1A2B3C4D_0_4F7572", OURS },
		{ "Quicksave0_55667788_0_4F7468", OTHER },
		{ "rigsave", OTHER },
	} };
}

TEST("save guard: a last save of this character is loaded as the game does")
{
	const auto c = SaveGuardRules::ForDeath(SAVES, "Save1_1A2B3C4D_0_4F7572", OURS);
	CHECK(c.pick == Pick::kKeep);
	CHECK(c.lastListed);
	CHECK(c.lastCharacter == OURS);
}

TEST("save guard: a last save of another character gives this character's newest")
{
	const auto c = SaveGuardRules::ForDeath(SAVES, "Quicksave0_55667788_0_4F7468", OURS);
	CHECK(c.pick == Pick::kNewest);
	CHECK(c.index == 2u);
	CHECK(c.lastCharacter == OTHER);
}

TEST("save guard: names are matched as Windows does, case apart")
{
	CHECK(SaveGuardRules::ForDeath(SAVES, "SAVE3_1a2b3c4d_0_4f7572", OURS).pick == Pick::kKeep);
	CHECK(SaveGuardRules::SameName("RigSave", "rigsave"));
	CHECK(!SaveGuardRules::SameName("rigsave", "rigsave2"));
}

TEST("save guard: a last save not in the list gives this character's newest; none of it, no load")
{
	auto c = SaveGuardRules::ForDeath(SAVES, "gone", OURS);
	CHECK(c.pick == Pick::kNewest);
	CHECK(c.index == 2u);
	CHECK(!c.lastListed);
	c = SaveGuardRules::ForDeath(SAVES, "rigsave", 0x0BADF00D);
	CHECK(c.pick == Pick::kNone);
	CHECK(c.lastCharacter == OTHER);
	CHECK(SaveGuardRules::ForDeath({}, "", OURS).pick == Pick::kNone);
}

TEST("save guard: with no character known the game's load is kept")
{
	CHECK(SaveGuardRules::ForDeath(SAVES, "rigsave", 0).pick == Pick::kKeep);
}

TEST("save guard: no character id and a last save with none either is this character's as far as can be told")
{
	const SaveGuardRules::Save unnamed[] = { { "Save1_1A2B3C4D_0_4F7572", 0x1A2B3C4D }, { "SkyrimCoopRig", 0 } };
	auto c = SaveGuardRules::ForDeath(unnamed, "SkyrimCoopRig", 0);  // the rig: a coc from the main menu, then a console save
	CHECK(c.pick == Pick::kKeep);
	CHECK(c.bothUnnamed);
	c = SaveGuardRules::ForDeath(unnamed, "Save1_1A2B3C4D_0_4F7572", 0);
	CHECK(c.pick == Pick::kKeep);
	CHECK(!c.bothUnnamed);
	CHECK(!SaveGuardRules::ForDeath(unnamed, "gone", 0).bothUnnamed);
	CHECK(!SaveGuardRules::ForDeath(unnamed, "SkyrimCoopRig", 0x1A2B3C4D).bothUnnamed);
}
