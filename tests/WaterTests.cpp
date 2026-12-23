#include "Test.h"

#include "Protocol.h"
#include "game/EngineDrive.h"
#include "game/StateBuffer.h"
#include "game/WaterRules.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// Players and NPCs in water (src/game/WaterRules.h): when a swimmer is under, where the rig finds water to swim in, and
// what our player's graph was told around the water.

using namespace std::chrono_literals;

TEST("water: a swimmer is under when the engine says so or when nine tenths of it is; one not swimming never is")
{
	using WaterRules::Under;
	CHECK(Under(true, true, 0.0f));
	CHECK(Under(true, false, 0.95f));
	CHECK(Under(true, false, WaterRules::SUBMERGED_UNDER));
	CHECK(!Under(true, false, 0.6f));  // at the surface: its head out
	CHECK(!Under(true, false, std::numeric_limits<float>::quiet_NaN()));
	CHECK(!Under(false, true, 1.0f));  // walking on a lake's bed (a mod's water breathing): not a swimmer
}

namespace
{
	// A shore along x = 1000: land at 0 west of it; east of it the water's surface at 0 and the bed sloping down 1 unit
	// a unit, so the water is deep enough to swim in from x = 1160.
	std::optional<float> Shore(float a_x, float)
	{
		return a_x <= 1000.0f ? std::nullopt : std::optional<float>{ a_x - 1000.0f };
	}
}

TEST("water: the nearest point deep enough to swim in is found on the grid, and how many points were read")
{
	std::size_t looked = 0;
	const auto  spot = WaterRules::FindSpot(0.0f, 0.0f, 2048.0f, Shore, &looked);
	REQUIRE(spot.has_value());
	// The first grid line with deep water SPOT_AROUND west of it too: past 1160 + 192 = 1352 (11 x 128). 1280, deep
	// itself, is not: a walker stopping short of it, on the shore's side, would wade.
	CHECK(spot->x == 1408.0f);
	CHECK(spot->y == 0.0f);  // straight east: the nearest of that line
	CHECK(spot->depth == 408.0f);
	CHECK(spot->distance == 1408.0f);
	CHECK(spot->looked == looked);
	CHECK(looked > 0);

	// From a point in the water: there.
	const auto here = WaterRules::FindSpot(1500.0f, 300.0f, 1024.0f, Shore);
	REQUIRE(here.has_value());
	CHECK(here->x == 1500.0f);
	CHECK(here->y == 300.0f);
	CHECK(here->distance == 0.0f);
}

TEST("water: no water within the radius is none, and a search never looks past the farthest it may")
{
	std::size_t looked = 0;
	CHECK(!WaterRules::FindSpot(0.0f, 0.0f, 1024.0f, Shore, &looked));  // the water starts 1160 away
	CHECK(looked > 0);

	// Dry land everywhere: none, every point within the radius read once.
	const auto dry = [](float, float) { return std::optional<float>{}; };
	CHECK(!WaterRules::FindSpot(0.0f, 0.0f, 256.0f, dry, &looked));
	CHECK(looked == 13);  // the grid points within 2 steps of the middle: 1 + 4 + 4 + 4

	// Shallow water (a stream): not deep enough.
	const auto stream = [](float, float) { return std::optional<float>{ 40.0f }; };
	CHECK(!WaterRules::FindSpot(0.0f, 0.0f, 512.0f, stream));

	// A radius past the farthest is held to it; a radius that is no number looks only where it stands.
	std::size_t far = 0;
	CHECK(!WaterRules::FindSpot(0.0f, 0.0f, 1e9f, dry, &far));
	std::size_t limit = 0;
	CHECK(!WaterRules::FindSpot(0.0f, 0.0f, WaterRules::MAX_RADIUS, dry, &limit));
	CHECK(far == limit);
	CHECK(!WaterRules::FindSpot(0.0f, 0.0f, std::numeric_limits<float>::quiet_NaN(), dry, &looked));
	CHECK(looked == 1);

	// A deep channel too narrow to be deep all round (deep only within 150 of x = 0): none. As wide as the ring: there.
	const auto channel = [](float a_x, float) { return std::abs(a_x) <= 150.0f ? std::optional<float>{ 400.0f } : std::optional<float>{ 20.0f }; };
	CHECK(!WaterRules::FindSpot(0.0f, 0.0f, 1024.0f, channel));
	const auto wide = [](float a_x, float) { return std::abs(a_x) <= WaterRules::SPOT_AROUND ? std::optional<float>{ 400.0f } : std::nullopt; };
	const auto inWide = WaterRules::FindSpot(0.0f, 0.0f, 1024.0f, wide);
	REQUIRE(inWide.has_value());
	CHECK(inWide->x == 0.0f);

	// A depth read as no number is not water.
	const auto broken = [](float, float) { return std::optional<float>{ std::numeric_limits<float>::infinity() }; };
	CHECK(!WaterRules::FindSpot(0.0f, 0.0f, 256.0f, broken));
}

TEST("water: a body's rise from its pelvis to its head is about 90 standing, near 0 level, below 0 head down")
{
	using WaterRules::BodyRise;
	const auto about = [](std::optional<float> a_got, float a_want) { return a_got && std::fabs(*a_got - a_want) < 0.01f; };
	CHECK(about(BodyRise(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 60.0f), 90.0f));     // standing
	CHECK(about(BodyRise(0.0f, 0.0f, 0.0f, 60.0f, 0.0f, 0.0f), 0.0f));      // lying level, facing any way
	CHECK(about(BodyRise(0.0f, 0.0f, 0.0f, 0.0f, -60.0f, 0.0f), 0.0f));
	CHECK(about(BodyRise(10.0f, 10.0f, 10.0f, 40.0f, 50.0f, -40.0f), -45.0f));  // head 50 below the hips, 50 ahead: diving at 45
	CHECK(about(BodyRise(0.0f, 0.0f, 0.0f, 30.0f, 0.0f, 30.0f), 45.0f));
	CHECK(!BodyRise(5.0f, 5.0f, 5.0f, 5.0f, 5.0f, 5.0f));  // one point: no line
	CHECK(!BodyRise(0.0f, 0.0f, 0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.0f));
}

TEST("water: the events heard around a moment are said each once, in the order first heard, and only the last 64 kept")
{
	using Clock = WaterRules::Clock;
	const auto        t = Clock::now();
	WaterRules::Recent recent;
	recent.Push("moveStart", t - 3s);
	recent.Push("SwimStart", t - 100ms);
	recent.Push("moveStart", t);
	recent.Push("SwimStart", t + 200ms);
	recent.Push("footLeft", t + 1400ms);
	recent.Push("late", t + 2s);
	CHECK((recent.Near(t, WaterRules::AROUND) == std::vector<std::string>{ "SwimStart", "moveStart", "footLeft" }));
	CHECK(recent.Near(t + 10s, WaterRules::AROUND).empty());

	for (int i = 0; i < 100; ++i) {
		recent.Push("event" + std::to_string(i), t + 10s + std::chrono::milliseconds(i));
	}
	CHECK(recent.Size() == WaterRules::Recent::MAX);
	const auto kept = recent.Near(t + 10s, 1s);
	REQUIRE(!kept.empty());
	CHECK(kept.front() == "event36");  // the oldest kept: 100 - 64
	CHECK(kept.back() == "event99");
}

TEST("water: our player's going into the water, under it, up and out are each counted with when; the first read is none")
{
	using Clock = WaterRules::Clock;
	const auto        t = Clock::now();
	WaterRules::Watch watch;
	CHECK(!watch.Feed(true, false, t));  // already swimming when first read: not a change
	CHECK(watch.entered == 0);
	CHECK(!watch.enteredAt);

	CHECK(watch.Feed(true, true, t + 1s));
	CHECK(watch.dived == 1);
	CHECK(watch.divedAt == t + 1s);
	CHECK(!watch.Feed(true, true, t + 2s));
	CHECK(watch.Feed(true, false, t + 3s));
	CHECK(watch.surfaced == 1);
	CHECK(watch.surfacedAt == t + 3s);
	CHECK(watch.Feed(false, false, t + 4s));
	CHECK(watch.left == 1);
	CHECK(watch.leftAt == t + 4s);
	CHECK(watch.Feed(true, false, t + 5s));
	CHECK(watch.entered == 1);
	CHECK(watch.enteredAt == t + 5s);

	// Out of the water and under it in one read (a load into a dungeon): both counted.
	CHECK(watch.Feed(false, true, t + 6s));
	CHECK(watch.left == 2);
	CHECK(watch.dived == 2);

	// After a load the first read is where it is again.
	watch.Forget();
	CHECK(!watch.Feed(true, false, t + 7s));
	CHECK(watch.entered == 1);
	CHECK(watch.surfaced == 1);
}

TEST("water: a state's swimming and under-water flags reach the other game as they went (protocol 11)")
{
	static_assert(Protocol::VERSION >= 11);
	Protocol::PlayerState state;
	state.flags = Protocol::kSwimming | Protocol::kUnderwater | Protocol::kWeaponDrawn;
	state.pitch = -50;
	const auto back = Protocol::DecodePlayerState(Protocol::Encode(state));
	REQUIRE(back);
	CHECK(back->flags == (Protocol::kSwimming | Protocol::kUnderwater | Protocol::kWeaponDrawn));
	CHECK(back->pitch == -50);
}

TEST("water: a placed actor swims as Actor::Update's water step would: in at 0.70 submerged, the bit set by SetSwimming and the controller told 5")
{
	using WaterRules::SwimAsk;
	// (its owner's word moves that line a little: the tests of the water's edge below)
	const auto start = WaterRules::SwimFor(0.70f, false, WaterRules::STATE_ON_GROUND, true, true, 128.0f);
	CHECK(start.ask == SwimAsk::kStart);
	CHECK(start.want == WaterRules::STATE_SWIM);
	CHECK(start.fallReset);
	// the water decides, not the owner's word: deep enough is a swim whatever its state says
	CHECK(WaterRules::SwimFor(0.95f, false, WaterRules::STATE_IN_AIR, false, false, 128.0f).ask == SwimAsk::kStart);
	// shallower, not swimming: nothing (wading)
	CHECK(WaterRules::SwimFor(0.61f, false, WaterRules::STATE_ON_GROUND, true, true, 128.0f).ask == SwimAsk::kNothing);
	CHECK(WaterRules::SwimFor(0.61f, false, WaterRules::STATE_ON_GROUND, true, true, 128.0f).want == -1);
	// swimming and found on the ground: the swim state again, no second start
	const auto again = WaterRules::SwimFor(0.8f, true, WaterRules::STATE_ON_GROUND, false, true, 128.0f);
	CHECK(again.ask == SwimAsk::kNothing);
	CHECK(again.want == WaterRules::STATE_SWIM);
	CHECK(WaterRules::SwimFor(0.8f, true, WaterRules::STATE_SWIM, false, true, 128.0f).want == -1);
	// no water here: nothing
	CHECK(WaterRules::SwimFor(std::numeric_limits<float>::quiet_NaN(), true, WaterRules::STATE_SWIM, false, false, 128.0f).ask == SwimAsk::kNothing);
}

TEST("water: a placed swimmer stops below 0.70 on support, in the air, or as its owner stops; on the ground after unless in the air")
{
	using WaterRules::SwimAsk;
	// below the line, still swimming in the swim state, no support, its owner still swims: it swims on (the engine's hold)
	CHECK(WaterRules::SwimFor(0.5f, true, WaterRules::STATE_SWIM, false, true, 128.0f).ask == SwimAsk::kNothing);
	CHECK(WaterRules::SwimFor(0.5f, true, WaterRules::STATE_SWIM, false, true, 128.0f).want == -1);
	const auto support = WaterRules::SwimFor(0.5f, true, WaterRules::STATE_SWIM, true, true, 128.0f);
	CHECK(support.ask == SwimAsk::kStop);
	CHECK(support.want == WaterRules::STATE_ON_GROUND);
	const auto air = WaterRules::SwimFor(0.3f, true, WaterRules::STATE_IN_AIR, false, true, 128.0f);
	CHECK(air.ask == SwimAsk::kStop);
	CHECK(air.want == -1);  // left in the air: it lands on its own
	const auto owner = WaterRules::SwimFor(0.5f, true, WaterRules::STATE_SWIM, false, false, 128.0f);
	CHECK(owner.ask == SwimAsk::kStop);
	CHECK(owner.want == WaterRules::STATE_ON_GROUND);
	// but never above its line: the water and the owner can't take turns
	CHECK(WaterRules::SwimFor(0.80f, true, WaterRules::STATE_SWIM, false, false, 128.0f).ask == SwimAsk::kNothing);
	// out of the water with no stop yet: the air state, as the engine gives one leaving it
	CHECK(WaterRules::SwimFor(0.0f, true, WaterRules::STATE_SWIM, false, true, 128.0f).want == WaterRules::STATE_IN_AIR);
	// the bit already clear but the controller left in the swim state: the stop's call (no action) and the ground
	CHECK(WaterRules::SwimFor(0.2f, false, WaterRules::STATE_SWIM, true, false, 128.0f).want == WaterRules::STATE_ON_GROUND);
	// neither swimming nor in the swim state: nothing at all
	CHECK(WaterRules::SwimFor(0.2f, false, WaterRules::STATE_ON_GROUND, true, false, 128.0f).ask == SwimAsk::kNothing);
}

// ---- the water's edge ----

namespace
{
	// A copy's swim over its depths, one a frame, as Water::SwimPlaced has it: the bit follows what is asked, and the
	// controller what is wanted of it. Counts the starts and stops.
	struct Swimmer
	{
		float        height = 128.0f;
		bool         swims = false;
		std::int32_t state = WaterRules::STATE_ON_GROUND;
		int          changes = 0;

		void Frame(float a_submerged, bool a_ownerSwims, bool a_support = true)
		{
			const auto step = WaterRules::SwimFor(a_submerged, swims, state, a_support, a_ownerSwims, height);
			if (step.ask != WaterRules::SwimAsk::kNothing) {
				const bool now = step.ask == WaterRules::SwimAsk::kStart;
				changes += now != swims ? 1 : 0;
				swims = now;
			}
			state = step.want >= 0 ? step.want : state;
		}
	};

	// The line alone, as it was judged before and as the engine judges it for its own: what the edge does to one line.
	int LineAlone(const std::vector<float>& a_depths)
	{
		bool swims = false;
		int  changes = 0;
		for (const float depth : a_depths) {
			if (swims != (depth >= WaterRules::SWIM_IN)) {
				swims = !swims;
				++changes;
			}
		}
		return changes;
	}

	// Two walks of a friend's stand-in into a river and out again in a real game (the swim lane), a frame each: its height
	// in tenths of a unit under 0, negative while its friend's word was that it swims. The surface is at -250, its body
	// 131.8 tall (from its GetSubmergedLevel).
	constexpr float RIVER = 250.0f;
	constexpr float RIVER_HEIGHT = 131.8f;
	// Its friend's word came a second late (the script's fault), at a depth right on the line.
	constexpr int LATE_WORD[] = {
		3393, 3395, 3396, 3397, 3397, 3397, 3398, 3398, 3398, 3398, 3402, 3410, 3421, 3433, 3461, 3465, 3470, 3474, 3476, 3476, 3474, 3472, 3469, 3466,
		3463, 3460, 3457, 3454, 3451, 3447, 3444, 3441, 3438, 3435, 3432, 3429, 3427, 3424, 3422, 3420, 3422, 3429, 3437, 3441, 3438, 3436, 3433, 3430,
		3428, 3425, 3423, 3421, 3421, 3428, 3436, 3441, 3439, 3436, 3434, 3431, 3429, 3426, 3423, 3421, 3419, 3419, 3424, 3432, 3439, 3437, 3435, 3432,
		3429, 3479, -3488, -3497, -3500, -3500, -3500, -3500, -3500, -3500, -3498, -3498, -3498, -3498, -3498, -3498, -3498, -3498, -3498, -3498, -3498,
		-3498, -3498, -3498, -3498, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499,
		-3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499,
		-3499, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3498,
		-3498, -3498, -3498, -3498, -3498, -3498, -3498, -3498, -3497, -3496, -3495, -3494, -3494, -3493, -3492, -3491, -3491, -3490, -3489, -3488, -3487,
		-3487, -3486, -3485, -3484, -3483, -3483, -3482, -3481, -3480, -3479, -3479, -3478, -3477, -3476, -3475, -3475, -3474, -3473, -3472, -3471, -3471,
		-3470, -3469, -3468, -3467, -3467, -3466, -3465, -3464, -3463, -3463, -3462, -3461, -3460, -3460, -3459, -3458, -3457, -3456, -3456, -3455, -3454,
		-3453, -3452, -3452, -3451, -3450, -3449, -3448, -3446, -3445, -3444, -3443, -3443, -3442, -3441, -3440, -3439, -3439, -3438, -3437, -3436, -3435,
		-3435, -3434, -3433, -3432, -3431, -3431, -3430, -3429, -3428, -3427, -3427, -3426, -3425, -3424, -3423, -3423, -3422, -3422, -3420, -3418, -3416,
		-3413, -3408, -3403, -3397, -3392, -3387, -3382, -3377, -3372, -3368, -3400, -3372, -3372, -3361, -3355, -3346, -3339, -3331, -3323, -3316, -3308,
		-3300, -3297, -3293, -3290, -3286, -3283, -3279, -3275, -3272, -3268, -3264, -3260, -3255, -3250, -3245, -3237, -3230, -3223, -3220, -3216, -3213,
		-3210, -3210, -3208, -3208, -3208, -3208, -3209, -3209, -3210, -3210, -3210, -3210, -3210,
	};
	// Its friend's word came as it should; one frame, 0.35 s after it stopped, was 6 units low.
	constexpr int ONE_LOW_FRAME[] = {
		3395, 3395, 3395, 3396, 3396, 3396, 3397, 3403, 3413, 3436, -3456, -3475, -3495, -3499, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500,
		-3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3500, -3498, -3498, -3498, -3498, -3498, -3498, -3498,
		-3498, -3498, -3498, -3498, -3498, -3498, -3498, -3498, -3498, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499,
		-3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499,
		-3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3499, -3500, -3500, -3500, -3500, -3499, -3498, -3497, -3496, -3496,
		-3495, -3494, -3493, -3492, -3492, -3491, -3490, -3489, -3488, -3488, -3487, -3486, -3485, -3484, -3482, -3481, -3480, -3479, -3479, -3478, -3477,
		-3476, -3475, -3475, -3474, -3473, -3472, -3471, -3471, -3470, -3469, -3468, -3467, -3466, -3466, -3465, -3464, -3463, -3462, -3462, -3461, -3460,
		-3459, -3458, -3458, -3457, -3456, -3455, -3454, -3453, -3453, -3452, -3451, -3450, -3449, -3449, -3448, -3447, -3446, -3445, -3445, -3444, -3443,
		-3442, -3441, -3441, -3440, -3439, -3438, -3437, -3437, -3436, -3435, -3434, -3433, -3433, -3432, -3431, -3430, -3429, -3429, -3428, -3427, -3426,
		-3425, -3425, -3424, -3423, -3422, -3421, -3420, -3418, -3415, -3410, -3405, -3400, -3400, -3400, -3400, -3400, -3400, -3400, 3398, 3400, 3400,
		3397, 3393, 3393, 3394, 3457, 3368, 3360, 3355, 3349, 3343, 3337, 3330, 3324, 3318, 3312, 3305, 3299, 3293, 3287, 3280, 3274, 3268, 3262, 3255,
		3249,
	};

	template <std::size_t N>
	void Replay(const int (&a_walk)[N], int a_words)
	{
		Swimmer            copy{ .height = RIVER_HEIGHT };
		std::vector<float> depths;
		int                words = 0;
		bool               word = false;
		for (const int z : a_walk) {
			const bool owner = z < 0;
			words += owner != word ? 1 : 0;
			word = owner;
			depths.push_back((std::abs(static_cast<float>(z)) / 10.0f - RIVER) / RIVER_HEIGHT);
			copy.Frame(depths.back(), owner);
		}
		REQUIRE(words == a_words);        // how often its friend's word changed
		CHECK(LineAlone(depths) > 2);     // the fault is in the recording: one line judged it more often
		CHECK(copy.changes == 2);
		CHECK(!copy.swims);
	}
}

TEST("water's edge: the two recorded crossings, one start and one stop each")
{
	Replay(LATE_WORD, 1);  // still said to swim as the copy stands at 0.54 of its height: the water's stop
	Replay(ONE_LOW_FRAME, 2);
}

TEST("water's edge: a friend who stands still on the line: the copy is what its friend is, whatever its own depth says there")
{
	for (const float height : { 60.0f, 122.0f, 128.0f, 131.8f, 142.0f }) {
		for (const bool owner : { false, true }) {
			for (const float off : { -9.0f, -0.1f, 0.0f, 0.1f, 9.0f }) {
				Swimmer            copy{ .height = height };
				std::vector<float> depths;
				const float        near = off * (std::min)(1.0f, height * WaterRules::SWIM_MARGIN_MAX / (WaterRules::SWIM_NEAR + WaterRules::SWIM_RIPPLE));
				for (int i = 0; i < 600; ++i) {
					// shaking a unit about it, and every second a frame as low or high as was ever recorded
					const float shake = near + (i % 2 ? 0.5f : -0.5f) + (i % 60 == 59 ? (owner ? -7.6f : 7.6f) * near / off : 0.0f);
					depths.push_back(WaterRules::SWIM_IN + (off == 0.0f ? (i % 2 ? 0.5f : -0.5f) : shake) / height);
					copy.Frame(depths.back(), owner);
				}
				CHECK(copy.swims == owner);
				CHECK(copy.changes == (owner ? 1 : 0));
				if (off == 0.0f) {
					CHECK(LineAlone(depths) > 100);
				}
			}
		}
	}
}

TEST("water's edge: past the margins the water decides, whatever its friend's word, and all of a small body under is a swim")
{
	using WaterRules::SwimAsk;
	constexpr auto GROUND = WaterRules::STATE_ON_GROUND;
	constexpr auto SWIM = WaterRules::STATE_SWIM;
	// 128 tall: 10 units are 0.078 of it, 20 are 0.156
	CHECK(WaterRules::SwimFor(0.86f, false, GROUND, true, false, 128.0f).ask == SwimAsk::kStart);
	CHECK(WaterRules::SwimFor(0.85f, false, GROUND, true, false, 128.0f).ask == SwimAsk::kNothing);
	CHECK(WaterRules::SwimFor(0.54f, true, SWIM, true, true, 128.0f).ask == SwimAsk::kStop);
	CHECK(WaterRules::SwimFor(0.55f, true, SWIM, true, true, 128.0f).ask == SwimAsk::kNothing);
	CHECK(WaterRules::SwimFor(0.63f, false, GROUND, true, true, 128.0f).ask == SwimAsk::kStart);
	CHECK(WaterRules::SwimFor(0.62f, false, GROUND, true, true, 128.0f).ask == SwimAsk::kNothing);
	CHECK(WaterRules::SwimFor(0.77f, true, SWIM, false, false, 128.0f).ask == SwimAsk::kStop);
	CHECK(WaterRules::SwimFor(0.78f, true, SWIM, false, false, 128.0f).ask == SwimAsk::kNothing);
	// the same units are less of a tall body and more of a short one
	CHECK(WaterRules::SwimFor(0.845f, false, GROUND, true, false, 142.0f).ask == SwimAsk::kStart);
	CHECK(WaterRules::SwimFor(0.845f, false, GROUND, true, false, 122.0f).ask == SwimAsk::kNothing);
	// a small creature: no margin puts the line out of the water
	CHECK(WaterRules::SwimFor(1.0f, false, GROUND, true, false, 20.0f).ask == SwimAsk::kStart);
	CHECK(WaterRules::SwimFor(0.2f, true, SWIM, true, true, 20.0f).ask == SwimAsk::kStop);
	// a height that can't be read
	for (const float height : { 0.0f, -5.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
		CHECK(WaterRules::SwimFor(0.86f, false, GROUND, true, false, height).ask == SwimAsk::kStart);
		CHECK(WaterRules::SwimFor(0.85f, false, GROUND, true, false, height).ask == SwimAsk::kNothing);
	}
}

namespace
{
	// A friend on a bank, and its copy here, through the real buffer and the real step (StateBuffer.h, EngineDrive.h).
	struct Bank
	{
		float slope = 0.45f;   // how much deeper a unit further in
		float speed = 370.0f;  // units a second
		float height = 128.0f;
		float fps = 60.0f;
		int   lostFrom = 0, lostTo = 0;  // ms: no state comes between them
		int   late = 0;                  // ms: every fourth state comes this much later
		float dip = 0.0f;                // units: every 20th frame the copy is this much lower
		int   turnAt = 0;                // ms: 0 walks across and back; else turns round then
		float from = -200.0f;            // where it starts from, units along the bank, 0 on its line
	};

	struct Crossing
	{
		int  friendChanges = 0;
		int  copyChanges = 0;
		int  lineChanges = 0;  // had the copy judged by the line alone
		bool agree = false;    // at the end
		int  apart = 0;        // ms: the longest the copy was not what its friend was a delay before
	};

	Crossing Walk(const Bank& a_bank)
	{
		using Clock = StateBuffer::Clock;
		const auto  zero = Clock::time_point{} + 1h;
		const float in = WaterRules::SWIM_IN * a_bank.height;
		const float across = 400.0f / a_bank.speed * 1000.0f;
		const int   turn = a_bank.turnAt ? a_bank.turnAt : static_cast<int>(across) + 1000;
		const auto  whereAt = [&](float a_ms) {
			const float there = (std::min)(a_ms, a_bank.turnAt ? static_cast<float>(turn) : across);
			const float back = std::clamp(a_ms - static_cast<float>(turn), 0.0f, there);
			return a_bank.from + (there - back) * a_bank.speed / 1000.0f;
		};
		// the bank is its floor; in deep water it floats three quarters under
		const auto depthAt = [&](float a_at, bool a_floats) { return a_floats ? (std::min)(in + a_at * a_bank.slope, 0.76f * a_bank.height) : in + a_at * a_bank.slope; };

		StateBuffer::Buffer buffer;
		Crossing            out;
		bool                swims = false;
		std::vector<bool>   word;
		struct Coming
		{
			int                   at;
			Protocol::PlayerState state;
		};
		std::vector<Coming> coming;
		Swimmer             copy{ .height = a_bank.height };
		std::vector<float>  depths;
		float               at = a_bank.from;
		float               next = 0.0f;
		int                 frame = 0;
		int                 apart = 0;
		for (int ms = 0; ms < 2 * turn + 1500; ++ms) {
			const float where = whereAt(static_cast<float>(ms));
			// the friend's own game, as the engine has it: the line alone, on its own feet
			if (const bool now = depthAt(where, false) / a_bank.height >= WaterRules::SWIM_IN; now != swims) {
				swims = now;
				++out.friendChanges;
			}
			word.push_back(swims);
			if (ms % 50 == 0) {
				Protocol::PlayerState state;
				state.sequence = static_cast<std::uint32_t>(ms / 50 + 1);
				state.sentMs = static_cast<std::uint32_t>(ms + 1);
				state.x = where;
				state.z = -depthAt(where, swims);
				state.speed = whereAt(static_cast<float>(ms) + 1.0f) != where ? a_bank.speed : 0.0f;
				state.flags = swims ? Protocol::kSwimming : 0;
				if (ms < a_bank.lostFrom || ms >= a_bank.lostTo) {
					coming.push_back({ ms + 30 + (ms / 50 % 4 == 3 ? a_bank.late : 0), state });
				}
			}
			for (auto it = coming.begin(); it != coming.end();) {
				if (it->at <= ms) {
					(void)buffer.Push(it->state, zero + std::chrono::milliseconds(ms));
					it = coming.erase(it);
				} else {
					++it;
				}
			}
			if (static_cast<float>(ms) < next) {
				continue;
			}
			next += 1000.0f / a_bank.fps;
			++frame;
			const auto now = zero + std::chrono::milliseconds(ms);
			const auto sample = buffer.Sample(now);
			if (!sample) {
				continue;  // no state: SwimPlaced is not called, the copy stays what it was
			}
			const bool owner = (sample->state.flags & Protocol::kSwimming) != 0;
			float      depth = 0.0f;
			if (owner) {
				at = sample->state.x;  // placed
				depth = -sample->state.z;
			} else {
				depth = depthAt(at, false) + (frame % 20 == 0 ? a_bank.dip : 0.0f);  // where the engine's last step left it, on this game's bank
			}
			depths.push_back(depth / a_bank.height);
			copy.Frame(depths.back(), owner);
			if (!owner) {
				const auto way = buffer.PathVelocity(now);
				at += EngineDrive::Plan({ at }, { sample->state.x }, { way[0] }, 1.0f / a_bank.fps).x;
			}
			const int before = ms - 150;
			apart = before >= 0 && copy.swims != word[static_cast<std::size_t>(before)] ? apart + static_cast<int>(1000.0f / a_bank.fps) : 0;
			out.apart = (std::max)(out.apart, apart);
		}
		out.copyChanges = copy.changes;
		out.lineChanges = LineAlone(depths);
		out.agree = copy.swims == swims;
		return out;
	}
}

TEST("water's edge: in and out over banks, speeds, heights and frame rates, with states late and lost: as many starts and stops as its friend's")
{
	int walks = 0;
	int lineAlone = 0;
	for (const float slope : { 0.1f, 0.45f, 1.0f }) {
		for (const float speed : { 100.0f, 370.0f, 500.0f }) {
			for (const float height : { 122.0f, 128.0f, 142.0f }) {
				for (const float fps : { 30.0f, 60.0f, 144.0f }) {
					for (const int late : { 0, 80 }) {
						for (const float dip : { 0.0f, 7.6f }) {
							const auto got = Walk({ .slope = slope, .speed = speed, .height = height, .fps = fps, .late = late, .dip = dip });
							++walks;
							lineAlone += got.lineChanges > 2 ? 1 : 0;
							REQUIRE(got.friendChanges == 2);
							CHECK(got.copyChanges == 2);
							CHECK(got.agree);
							// never long another than its friend: the time it takes from one side of the margins to the other, and a state
							CHECK(static_cast<float>(got.apart) <= 250.0f + 2.0f * WaterRules::SWIM_NEAR / (slope * speed) * 1000.0f);
						}
					}
				}
			}
		}
	}
	CHECK(walks == 324);
	CHECK(lineAlone > 50);  // the line alone gets many of the same walks wrong
}

TEST("water's edge: a friend who turns round just short of the line, or just past it")
{
	for (const float fps : { 30.0f, 60.0f, 144.0f }) {
		for (const float slope : { 0.1f, 0.45f, 1.0f }) {
			const float short_ = -1.0f;  // units along the bank it turns short of its line, and past it
			for (const float past : { short_, 1.0f, 20.0f }) {
				const auto got = Walk({ .slope = slope, .speed = 370.0f, .fps = fps, .dip = 7.6f, .turnAt = 1000, .from = past - 370.0f });
				CHECK(got.friendChanges == (past > 0.0f ? 2 : 0));
				CHECK(got.copyChanges <= got.friendChanges);  // so short a swim may never be heard of; never one its friend had not
				CHECK(got.agree);
			}
		}
	}
}

TEST("water's edge: states missing as its friend crosses: one start and one stop, once they come again")
{
	// it walks 400 units at 370 a second: across the line at about 540 ms, back at about 2620
	for (const int from : { 300, 500, 2400 }) {
		for (const int length : { 150, 400, 900, 6000 }) {
			const auto got = Walk({ .lostFrom = from, .lostTo = from + length, .dip = 7.6f });
			REQUIRE(got.friendChanges == 2);
			CHECK(got.copyChanges <= 2);
			CHECK(got.copyChanges % 2 == 0 || !got.agree);
			if (from + length < 2400) {
				CHECK(got.copyChanges == 2);
				CHECK(got.agree);
			}
		}
	}
}

TEST("water: a swim action the graph did not take is asked again until it is, and never for a swim that is over")
{
	using WaterRules::SwimTold;
	const auto t = WaterRules::Clock::time_point{} + 1h;
	int        first = 0;
	int        second = 0;
	SwimTold   told;
	told.See(7, &first, false);
	CHECK(!told.Due(false, t));
	// refused: due again after a moment, not each frame, and done once taken
	told.Asked(true, WaterRules::SwimAnswer::kRefused, t);
	CHECK(!told.Due(true, t + 10ms));
	CHECK(told.Due(true, t + WaterRules::SWIM_AGAIN));
	told.Asked(true, WaterRules::SwimAnswer::kTaken, t + WaterRules::SWIM_AGAIN);
	CHECK(told.Shown());
	CHECK(!told.Due(true, t + 1h));
	// a stop not taken is owed the same way
	told.Asked(false, WaterRules::SwimAnswer::kRefused, t + 2s);
	CHECK(told.Due(false, t + 3s));
	told.Asked(false, WaterRules::SwimAnswer::kTaken, t + 3s);

	// a start refused, then out of the water (the stop refused too): nothing is owed, no swim comes late
	told.Asked(true, WaterRules::SwimAnswer::kRefused, t + 4s);
	told.Asked(false, WaterRules::SwimAnswer::kRefused, t + 5s);
	CHECK(!told.Due(false, t + 1h));

	// its 3D loaded again while it swims: the new graph has heard nothing, and is told at once
	told.Asked(true, WaterRules::SwimAnswer::kTaken, t + 6s);
	told.See(7, &second, true);
	CHECK(told.Due(true, t + 6s));
	told.See(7, &second, true);
	CHECK(told.Due(true, t + 6s));

	// an NPC met while it swims on its own is not told again; another actor starts over
	told.See(8, &first, true);
	CHECK(!told.Due(true, t + 1h));
	told.See(9, &first, false);
	CHECK(!told.Due(false, t + 1h));
}

TEST("water: a graph that never takes the swim is asked seldom, not given up")
{
	WaterRules::SwimTold told;
	int                  graph = 0;
	auto                 t = WaterRules::Clock::time_point{} + 1h;
	told.See(7, &graph, false);
	told.Asked(true, WaterRules::SwimAnswer::kRefused, t);
	std::size_t asks = 0;
	for (int i = 0; i < 600; ++i) {  // a minute, ten looks a second
		t += 100ms;
		if (told.Due(true, t)) {
			told.Asked(true, WaterRules::SwimAnswer::kRefused, t);
			++asks;
		}
	}
	CHECK(asks >= WaterRules::SWIM_AGAIN_SOON);
	CHECK(asks <= WaterRules::SWIM_AGAIN_SOON + 12);
}

TEST("water: a creature the game's data gives no swim start is owed none, one whose graph is busy still is")
{
	using enum WaterRules::SwimAnswer;
	using WaterRules::SwimAnswerFor;
	CHECK(SwimAnswerFor(true, true, true, true) == kTaken);
	// swimming was asked about on the way to the idle, a start or a stop, and the graph turned it away: owed
	CHECK(SwimAnswerFor(false, true, true, true) == kRefused);
	// it has idles for it and none held just then: owed too
	CHECK(SwimAnswerFor(false, true, false, false) == kRefused);
	// a chicken: none in the data at all
	CHECK(SwimAnswerFor(false, false, false, false) == kNoSwim);
	// a cow: its stop is picked whether it swims or not
	CHECK(SwimAnswerFor(false, true, true, false) == kNoSwim);
	// a start that asks nothing and is taken is a swim (another mod's creature)
	CHECK(SwimAnswerFor(true, true, true, false) == kTaken);

	const auto           t = WaterRules::Clock::time_point{} + 1h;
	int                  graph = 0;
	int                  loadedAgain = 0;
	WaterRules::SwimTold told;
	told.See(7, &graph, false);
	told.Asked(true, kNoSwim, t);
	CHECK(!told.Due(true, t + 1h));
	told.Asked(false, kNoSwim, t + 1h);
	CHECK(!told.Due(false, t + 2h));
	// its 3D loaded again in the water: asked once of the new graph, and settled again
	told.Asked(true, kNoSwim, t + 2h);
	told.See(7, &loadedAgain, true);
	CHECK(told.Due(true, t + 2h));
	told.Asked(true, kNoSwim, t + 2h);
	CHECK(!told.Due(true, t + 3h));

	// a cow met while it swims already: its stop is not in the data either, and is not asked for as long as it walks
	WaterRules::SwimTold met;
	met.See(8, &graph, true);
	met.Asked(false, SwimAnswerFor(false, true, true, false), t);
	CHECK(!met.Due(false, t + 1h));
}
