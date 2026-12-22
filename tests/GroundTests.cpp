#include "Test.h"

#include "GroundRules.h"

#include <algorithm>

// The rays `ground clear` looks along a walk with (src/GroundRules.h).
namespace
{
	using GroundRules::Point;
	using GroundRules::Ray;

	// Whether a ray passes through an upright box, by steps of a unit along it.
	bool Meets(const Ray& a_ray, const Point& a_low, const Point& a_high)
	{
		const float dx = a_ray.to.x - a_ray.from.x, dy = a_ray.to.y - a_ray.from.y, dz = a_ray.to.z - a_ray.from.z;
		const int   steps = static_cast<int>(std::sqrt(dx * dx + dy * dy + dz * dz)) + 1;
		for (int i = 0; i <= steps; ++i) {
			const float t = static_cast<float>(i) / static_cast<float>(steps);
			const float x = a_ray.from.x + dx * t, y = a_ray.from.y + dy * t, z = a_ray.from.z + dz * t;
			if (x >= a_low.x && x <= a_high.x && y >= a_low.y && y <= a_high.y && z >= a_low.z && z <= a_high.z) {
				return true;
			}
		}
		return false;
	}

	bool AnyMeets(const std::vector<Ray>& a_rays, const Point& a_low, const Point& a_high)
	{
		return std::ranges::any_of(a_rays, [&](const Ray& a_ray) { return Meets(a_ray, a_low, a_high); });
	}
}

TEST("ground clear: a rock on the walk, at its side, between two points or round its start is met; one beside it or a step's height is not")
{
	const std::vector<Point> walk{ { 0, 0, 10 }, { 64, 0, 12 }, { 128, 0, 14 } };
	const auto               rays = GroundRules::RaysOf(walk);
	CHECK(AnyMeets(rays, { 60, -10, 0 }, { 80, 10, 90 }));     // on it
	CHECK(AnyMeets(rays, { 20, -10, 0 }, { 40, 10, 90 }));     // between two points
	CHECK(AnyMeets(rays, { 60, 30, 0 }, { 80, 200, 300 }));    // at its side, where the body passes
	CHECK(AnyMeets(rays, { 60, -200, 0 }, { 80, -30, 300 }));  // the other side
	CHECK(AnyMeets(rays, { 100, -50, 0 }, { 200, 50, 150 }));  // at its end
	CHECK(!AnyMeets(rays, { 60, 60, 0 }, { 80, 200, 300 }));   // clear of it
	CHECK(!AnyMeets(rays, { 60, -10, 0 }, { 80, 10, 40 }));    // low enough to step on
	CHECK(!AnyMeets(rays, { 60, -10, 400 }, { 80, 10, 500 }));  // over its head
}

TEST("ground clear: the rays follow the land and come in the walk's order, sideways to any direction")
{
	const std::vector<Point> walk{ { 0, 0, 0 }, { 0, 64, 30 }, { 0, 128, 60 } };  // north, uphill
	const auto               rays = GroundRules::RaysOf(walk);
	CHECK(std::ranges::is_sorted(rays, {}, &Ray::leg));
	// a ray never dips under the land it follows
	for (const auto& ray : rays) {
		CHECK(ray.from.z - ray.from.y * 30.0f / 64.0f >= GroundRules::LOW - 0.01f);
		CHECK(ray.to.z - ray.to.y * 30.0f / 64.0f >= GroundRules::LOW - 0.01f);
	}
	CHECK(std::ranges::any_of(rays, [](const Ray& a_ray) { return a_ray.from.x == GroundRules::HALF_WIDTH; }));
	CHECK(std::ranges::any_of(rays, [](const Ray& a_ray) { return a_ray.from.x == -GroundRules::HALF_WIDTH; }));
	CHECK(GroundRules::RaysOf({}).empty());
	CHECK(GroundRules::RaysOf({ { 1, 2, 3 } }).size() == 3);  // one point: down on it and its sides
}

TEST("ground around: a thing on any side of the body is met, and its way is the compass's")
{
	const Point at{ 1000, 2000, 50 };
	const auto  rays = GroundRules::RaysAround(at);
	CHECK(rays.size() == GroundRules::AROUND_WAYS * 3);
	CHECK(AnyMeets(rays, { 1060, 1980, 50 }, { 1100, 2020, 200 }));   // east
	CHECK(AnyMeets(rays, { 980, 1900, 50 }, { 1020, 1940, 80 }));     // south, and low
	CHECK(!AnyMeets(rays, { 1200, 1980, 50 }, { 1300, 2020, 200 }));  // out of reach
	const auto& east = rays[GroundRules::AROUND_WAYS / 4 * 3];
	CHECK(east.leg == GroundRules::AROUND_WAYS / 4);
	CHECK(std::abs(east.to.x - at.x - GroundRules::AROUND) < 0.01f);
	CHECK(std::abs(east.to.y - at.y) < 0.01f);
}
