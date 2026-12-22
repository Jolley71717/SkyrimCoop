#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

// Whether a walk over the land is clear of solid things (dev `ground clear`; the fast lane's `need clear`): the rays that
// look along it. A walker is a body, not a point, and the land's height says nothing of a rock on it: a stand-in that
// walks into one is held, falls behind its path and is put back on it, which reads as a fault of its movement. The casts
// are src/DevCommands.cpp's (the engine's own bhkWorld::PickObject). No game here: tests/GroundTests.cpp.
namespace GroundRules
{
	// An actor's body: half its width with some to spare, so a walk that passes close by a thing is not called clear.
	inline constexpr float HALF_WIDTH = 40.0f;
	// The heights over the land looked along: over what a step takes (about 35), and at the chest.
	inline constexpr float LOW = 45.0f;
	inline constexpr float HIGH = 100.0f;
	// Down on each point from here to LOW: a ray that starts inside a solid does not see it, one from above does.
	inline constexpr float ABOVE = 200.0f;

	struct Point
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};

	struct Ray
	{
		Point       from, to;
		std::size_t leg = 0;  // the point of the walk it starts at
	};

	// The rays for a walk through a_points (each on the land). Along each leg at LOW and HIGH, in the middle and at each
	// side; down on each point and at its sides. In the walk's order, so the first that hits is the first thing met.
	[[nodiscard]] inline std::vector<Ray> RaysOf(const std::vector<Point>& a_points)
	{
		std::vector<Ray> rays;
		for (std::size_t i = 0; i < a_points.size(); ++i) {
			const auto& at = a_points[i];
			const auto& before = i == 0 ? at : a_points[i - 1];
			const auto& after = i + 1 < a_points.size() ? a_points[i + 1] : at;
			// across the way it goes here (the way out of it, or the way into it at the last)
			const auto& a = i + 1 < a_points.size() ? at : before;
			const auto& b = i + 1 < a_points.size() ? after : at;
			const float dx = b.x - a.x, dy = b.y - a.y;
			const float length = std::hypot(dx, dy);
			const float sx = length > 0.0f ? -dy / length * HALF_WIDTH : HALF_WIDTH;
			const float sy = length > 0.0f ? dx / length * HALF_WIDTH : 0.0f;
			for (const float side : { 0.0f, -1.0f, 1.0f }) {
				const float x = at.x + sx * side, y = at.y + sy * side;
				rays.push_back({ { x, y, at.z + ABOVE }, { x, y, at.z + LOW }, i });
				if (i + 1 < a_points.size() && length > 0.0f) {
					for (const float up : { LOW, HIGH }) {
						rays.push_back({ { x, y, at.z + up }, { after.x + sx * side, after.y + sy * side, after.z + up }, i });
					}
				}
			}
		}
		return rays;
	}

	// Outwards from a body standing at a_at, for what holds it there (dev `ground around`): each way of AROUND_WAYS, at a
	// step's height, LOW and HIGH, as far as AROUND. leg is the way: leg * 360 / AROUND_WAYS degrees, 0 north, 90 east.
	inline constexpr std::size_t AROUND_WAYS = 16;
	inline constexpr float       AROUND = 120.0f;
	inline constexpr float       STEP = 20.0f;
	[[nodiscard]] inline std::vector<Ray> RaysAround(const Point& a_at)
	{
		std::vector<Ray> rays;
		for (std::size_t way = 0; way < AROUND_WAYS; ++way) {
			const float angle = static_cast<float>(way) * 6.2831853f / static_cast<float>(AROUND_WAYS);
			for (const float up : { STEP, LOW, HIGH }) {
				rays.push_back({ { a_at.x, a_at.y, a_at.z + up }, { a_at.x + std::sin(angle) * AROUND, a_at.y + std::cos(angle) * AROUND, a_at.z + up }, way });
			}
		}
		return rays;
	}
}
