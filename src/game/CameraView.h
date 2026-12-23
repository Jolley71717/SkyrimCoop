#pragma once

#include "game/MarkerRules.h"

#include <optional>

// Where a point of the world is in our player's view.
namespace CameraView
{
	// a_camera's view of a world point, in 0 to 1 across it (y up). None: behind it or no camera.
	inline std::optional<MarkerRules::Point> Project(RE::NiCamera* a_camera, const RE::NiPoint3& a_point)
	{
		if (!a_camera) {
			return std::nullopt;
		}
		float x = 0, y = 0, z = 0;
		if (!a_camera->WorldPtToScreenPt3(a_point, x, y, z, 1e-5f) || z < 0.0f) {
			return std::nullopt;
		}
		return MarkerRules::Point{ x, y };
	}
}
