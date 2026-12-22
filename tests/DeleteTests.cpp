#include "Test.h"

#include "SourceTree.h"
#include "game/DeleteRules.h"

#include <algorithm>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

// How a reference this game placed is deleted, and in which order (src/game/DeleteRules.h).

using DeleteRules::Facts;
using DeleteRules::Step;
using Steps = std::vector<Step>;

TEST("delete: flagged, marked, then collected, in the engine's own order")
{
	CHECK(DeleteRules::Plan({}) == (Steps{ Step::kFlagDeleted, Step::kWantsDelete, Step::kCollect }));
	CHECK(DeleteRules::Plan({ .wasForced = true }) == (Steps{ Step::kFlagDeleted, Step::kClearForced, Step::kWantsDelete, Step::kCollect }));
}

TEST("delete: whatever holds, never collected before the mark, nor twice: scripts hear of an id's end once")
{
	int collected = 0;
	for (int bits = 0; bits < 128; ++bits) {
		const Facts facts{ .runtime = (bits & 1) != 0,
			.wasForced = (bits & 2) != 0,
			.persistent = (bits & 4) != 0,
			.temporary = (bits & 8) != 0,
			.inWorld = (bits & 16) != 0,
			.saving = (bits & 32) != 0,
			.mayWait = (bits & 64) != 0 };
		const auto steps = DeleteRules::Plan(facts);
		const auto collects = std::ranges::count(steps, Step::kCollect);
		CHECK(collects <= 1);
		if (collects == 0) {
			continue;
		}
		++collected;
		CHECK(steps.back() == Step::kCollect);
		CHECK(std::ranges::count(steps, Step::kWantsDelete) == 1);
		CHECK(steps.front() == Step::kFlagDeleted);
		// and never with an id that would stay in the forms' map, or one a save or a load has hold of
		CHECK(facts.runtime && !facts.persistent && !facts.temporary && facts.inWorld && !facts.saving);
	}
	CHECK(collected == 4);
}

TEST("delete: during a save or a load, or with the temporary bit on, it waits with nothing done")
{
	CHECK(DeleteRules::Plan({ .temporary = true }).empty());
	CHECK(DeleteRules::Plan({ .inWorld = false }).empty());
	CHECK(DeleteRules::Plan({ .saving = true }).empty());
	// one that cannot wait is marked, for its cell's unload to free
	CHECK(DeleteRules::Plan({ .inWorld = false, .mayWait = false }) == (Steps{ Step::kFlagDeleted, Step::kWantsDelete }));
}

TEST("delete: a persistent one is only marked, one of the load order only flagged")
{
	CHECK(DeleteRules::Plan({ .persistent = true }) == (Steps{ Step::kFlagDeleted, Step::kWantsDelete }));
	CHECK(DeleteRules::Plan({ .runtime = false }) == (Steps{ Step::kFlagDeleted }));
}

TEST("delete: no other place of the plugin takes any of the steps on its own")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	static const std::regex step{ R"(\bSetDelete\s*\(|\bGarbageCollector\b|RelocationID\(\s*14506\b)" };
	int                     here = 0;
	for (const auto& [file, code] : SourceTree::Code(*root, "src")) {
		std::istringstream lines{ code };
		std::string        text;
		int                number = 0;
		while (std::getline(lines, text)) {
			++number;
			if (!std::regex_search(text, step)) {
				continue;
			}
			if (file.ends_with("game/EngineDelete.cpp")) {
				++here;
			} else {
				Test::Fail(file.c_str(), number, "a step of deleting a reference outside EngineDelete: call EngineDelete::Delete");
			}
		}
	}
	CHECK(here == 3);  // the scan sees them where they belong
}
