#include "Test.h"

#include "game/HookTarget.h"
#include "game/PathGuardRules.h"

// The guard for a rider without a path (src/game/PathGuard.h): which calls reach the game, and where it may be put.

namespace
{
	using Code = std::array<std::uint8_t, PathGuardRules::BEFORE.size() + PathGuardRules::CALL + PathGuardRules::AFTER.size()>;

	// As read in the two executables, the call included: each its own.
	constexpr Code AE{ 0x49, 0x8B, 0x45, 0x00, 0x48, 0x89, 0x45, 0xB7, 0x48, 0x85, 0xC0, 0x74, 0x04, 0xF0, 0xFF, 0x40, 0x08, 0x48, 0x8D, 0x55, 0xB7, 0x49, 0x8B, 0xCE,
		0xE8, 0x4C, 0xC0, 0x21, 0x00, 0x84, 0xC0, 0x0F, 0x94, 0xC3 };
	constexpr Code SE{ 0x49, 0x8B, 0x45, 0x00, 0x48, 0x89, 0x45, 0xB7, 0x48, 0x85, 0xC0, 0x74, 0x04, 0xF0, 0xFF, 0x40, 0x08, 0x48, 0x8D, 0x55, 0xB7, 0x49, 0x8B, 0xCE,
		0xE8, 0xC8, 0x80, 0x1D, 0x00, 0x84, 0xC0, 0x0F, 0x94, 0xC3 };
}

TEST("path guard: the call it stands on goes to the function that takes an actor's path, in both versions")
{
	const auto target = [](const Code& a_code, std::uintptr_t a_site) {
		std::uint8_t call[PathGuardRules::CALL]{};
		std::memcpy(call, a_code.data() + PathGuardRules::BEFORE.size(), sizeof(call));
		return HookTarget::CallTarget(a_site, call);
	};
	CHECK(target(AE, 0x1404893D0 + PathGuardRules::SITE_AE) == 0x1406A56B0);
	CHECK(target(SE, 0x140427730 + PathGuardRules::SITE_SE) == 0x1405FFA90);
}

TEST("path guard: a call without a path never reaches the game, and the answer is not taken")
{
	int   actor = 7;
	int*  path = nullptr;
	int   game = 0;
	int*  stopped = nullptr;
	const bool taken = PathGuardRules::Hand(&actor, &path, [&](int*, int**) { ++game; return true; }, [&](int* a_actor) { stopped = a_actor; });
	CHECK(!taken);
	CHECK(game == 0);
	CHECK(stopped == &actor);
}

TEST("path guard: a call with a path goes to the game as it came, and its answer comes back")
{
	int  actor = 7;
	int  way = 1;
	int* path = &way;
	for (const bool answer : { true, false }) {
		int        stopped = 0;
		int*       gameActor = nullptr;
		int**      gamePath = nullptr;
		const bool taken = PathGuardRules::Hand(
			&actor, &path, [&](int* a_actor, int** a_path) { gameActor = a_actor; gamePath = a_path; return answer; }, [&](int*) { ++stopped; });
		CHECK(taken == answer);
		CHECK(gameActor == &actor);
		CHECK(gamePath == &path);
		CHECK(stopped == 0);
	}
}

TEST("path guard: it is put only where the code around the call is the game's, whatever the call itself goes to")
{
	CHECK(PathGuardRules::RightPlace(AE));
	CHECK(PathGuardRules::RightPlace(SE));
	for (std::size_t i = 0; i < AE.size(); ++i) {
		auto code = AE;
		code[i] ^= 0x01;
		const bool call = i >= PathGuardRules::BEFORE.size() && i < PathGuardRules::BEFORE.size() + PathGuardRules::CALL;
		CHECK(PathGuardRules::RightPlace(code) == call);
	}
}
