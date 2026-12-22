#pragma once

// How SkyrimCoopBot's fake player moves between its states: around a circle (its start), along a path, standing, and a
// jump's arc on top of any of them. Its state is built from this each send (bot/main.cpp). Skyrim's heading: radians
// clockwise from +y (north), so a heading h faces (sin h, cos h).
//
// No game or network dependency: tests/BotTests.cpp.

#include "Script.h"

#include <cmath>
#include <numbers>
#include <vector>

namespace BotMotion
{
	using BotScript::Point;

	// A fall's pull in Skyrim's units: 9.8 m/s² at about 70 units to the metre.
	inline constexpr float GRAVITY = 690.0f;

	enum class Mode
	{
		kCircle,
		kStand,
		kPath,
	};

	// A heading facing from one point to another across the ground (0 to 2π), or a_else when they are one.
	inline float HeadingTo(const Point& a_from, const Point& a_to, float a_else)
	{
		const float dx = a_to.x - a_from.x;
		const float dy = a_to.y - a_from.y;
		if (dx * dx + dy * dy < 1e-6f) {
			return a_else;
		}
		const float h = std::atan2(dx, dy);
		return h < 0.0f ? h + 2.0f * std::numbers::pi_v<float> : h;
	}

	// A jump HEIGHT high: how long it is in the air, and how high above its start it is a_t into it.
	inline float JumpSeconds(float a_height) { return 2.0f * std::sqrt(2.0f * a_height / GRAVITY); }
	inline float JumpRise(float a_height, float a_t)
	{
		const float up = std::sqrt(2.0f * GRAVITY * a_height);
		return std::max(0.0f, up * a_t - 0.5f * GRAVITY * a_t * a_t);
	}

	struct Walker
	{
		Point at;
		float heading = 0;  // radians
		float speed = 150;  // units a second, when moving
		Mode  mode = Mode::kCircle;
		// kCircle: around centre, angle from +x
		Point centre;
		float radius = 300;
		float angle = 0;
		// kPath
		std::vector<Point> points;
		std::size_t        next = 0;
		bool               loop = false;
		// a jump
		float jumpHeight = 0;
		float jumpFor = 0;  // its whole time in the air (0: on the ground)
		float jumpT = 0;
		float jumpEvery = 0;
		float sinceJump = 0;
		// what the last step moved, across the ground, a second
		float moved = 0;

		void Circle(const Point& a_centre, float a_radius)
		{
			mode = Mode::kCircle;
			centre = a_centre;
			radius = a_radius;
			angle = 0;
			at = { centre.x + radius, centre.y, centre.z };
			heading = 0;
		}

		// A circle from where it stands: it is on the circle's east, walking north.
		void CircleHere(float a_radius) { Circle({ at.x - a_radius, at.y, at.z }, a_radius); }

		void Put(const Point& a_at, float a_headingDeg)
		{
			at = a_at;
			heading = a_headingDeg * std::numbers::pi_v<float> / 180.0f;
			mode = Mode::kStand;
		}

		void Walk(std::vector<Point> a_points, bool a_loop)
		{
			points = std::move(a_points);
			next = 0;
			loop = a_loop;
			mode = points.empty() ? Mode::kStand : Mode::kPath;
		}

		void Jump(float a_height)
		{
			if (jumpFor > 0.0f) {
				return;  // one at a time: a jump in the air is not jumped again
			}
			jumpHeight = a_height;
			jumpFor = JumpSeconds(a_height);
			jumpT = 0;
			sinceJump = 0;
		}

		// A jump's second half: from its highest down.
		void Fall(float a_height)
		{
			jumpFor = 0;
			Jump(a_height);
			jumpT = jumpFor / 2.0f;
		}

		[[nodiscard]] bool  InAir() const { return jumpFor > 0.0f; }
		[[nodiscard]] float Rise() const { return InAir() ? JumpRise(jumpHeight, jumpT) : 0.0f; }

		void Step(float a_dt)
		{
			if (!(a_dt > 0.0f)) {
				moved = 0;
				return;
			}
			const Point was = at;
			switch (mode) {
			case Mode::kCircle:
				if (radius > 0.0f) {
					angle += a_dt * speed / radius;
					angle = std::fmod(angle, 2.0f * std::numbers::pi_v<float>);
				}
				at = { centre.x + radius * std::cos(angle), centre.y + radius * std::sin(angle), centre.z };
				heading = std::fmod(2.0f * std::numbers::pi_v<float> - angle, 2.0f * std::numbers::pi_v<float>);
				break;
			case Mode::kPath:
				{
					float       left = speed * a_dt;
					std::size_t reached = 0;  // a loop of points all in one place moves nowhere, once round
					while (left > 0.0f && mode == Mode::kPath && reached <= points.size()) {
						const Point& to = points[next];
						const float  dx = to.x - at.x, dy = to.y - at.y, dz = to.z - at.z;
						const float  d = std::sqrt(dx * dx + dy * dy + dz * dz);
						heading = HeadingTo(at, to, heading);
						if (d > left) {
							at = { at.x + dx * left / d, at.y + dy * left / d, at.z + dz * left / d };
							left = 0;
						} else {
							at = to;
							left -= d;
							++reached;
							if (++next == points.size()) {
								if (loop && points.size() > 1) {
									next = 0;
								} else {
									mode = Mode::kStand;
								}
							}
						}
					}
				}
				break;
			case Mode::kStand:
				break;
			}
			moved = std::hypot(at.x - was.x, at.y - was.y) / a_dt;
			if (InAir()) {
				jumpT += a_dt;
				if (jumpT >= jumpFor) {
					jumpFor = 0;
					jumpT = 0;
				}
			} else if (jumpEvery > 0.0f) {
				sinceJump += a_dt;
				if (sinceJump >= jumpEvery) {
					Jump(jumpHeight > 0.0f ? jumpHeight : BotScript::JUMP_HEIGHT);
				}
			}
		}
	};
}
