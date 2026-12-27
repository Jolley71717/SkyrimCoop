#pragma once

#include "game/PingGestures.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

// The wheel that a held ping key opens (docs/DESIGN.md, "Pings and shared waypoints"): what there is to choose, where each
// lies, and which of them the mouse or a stick has chosen. No game in it; tests/PingWheelTests.cpp. When it opens and what
// letting go says is PingRules::StepOf; Pings.cpp runs it, PingWheelHud.cpp draws it.
namespace PingWheel
{
	enum class Choice : std::uint8_t
	{
		kGoing,   // up: what a hold is by itself
		kEnemy,   // right
		kLook,    // down
		kAnswer,  // left: on my way to a friend's ping
	};
	inline constexpr int CHOICES = 4;

	// What a choice says of a new ping; none for an answer, which makes none.
	[[nodiscard]] constexpr std::optional<PingGestures::Meaning> MeaningOf(Choice a_choice)
	{
		using PingGestures::Meaning;
		switch (a_choice) {
		case Choice::kGoing:
			return Meaning::kGoing;
		case Choice::kEnemy:
			return Meaning::kEnemy;
		case Choice::kLook:
			return Meaning::kLook;
		default:
			return std::nullopt;
		}
	}

	// Where a choice lies from the wheel's middle, y down as on the screen and as the mouse says it.
	struct Way
	{
		float x = 0, y = 0;
	};
	[[nodiscard]] constexpr Way WayOf(Choice a_choice)
	{
		switch (a_choice) {
		case Choice::kEnemy:
			return { 1, 0 };
		case Choice::kLook:
			return { 0, 1 };
		case Choice::kAnswer:
			return { -1, 0 };
		default:
			return { 0, -1 };
		}
	}

	// The mouse moves a point that nobody sees, never further than RIM from the middle, so that turning back counts at once.
	// Past MOUSE_FROM it chooses. All in the mouse's own counts.
	inline constexpr float RIM = 120.0f;
	inline constexpr float MOUSE_FROM = 40.0f;
	inline constexpr float STICK_FROM = 0.5f;  // of a stick's way
	// Another choice must be nearer than the one that is chosen by this much, so that a hand on the line between two does
	// not flicker.
	inline constexpr float NEARER = 1.2f;

	class Wheel
	{
	public:
		// a_answer: there is a friend's ping to answer. Without one that choice cannot be made.
		void Open(bool a_answer)
		{
			*this = {};
			open = true;
			answer = a_answer;
		}
		void Close() { open = false; }

		void Mouse(float a_x, float a_y)
		{
			if (!open || !std::isfinite(a_x) || !std::isfinite(a_y)) {
				return;
			}
			at.x += a_x;
			at.y += a_y;
			const float length = std::hypot(at.x, at.y);
			if (length > RIM) {
				at.x *= RIM / length;
				at.y *= RIM / length;
			}
			if (length >= MOUSE_FROM) {
				Turn(at);
			}
		}
		// Let go, a stick leaves what it chose. Its y is up.
		void Stick(float a_x, float a_y)
		{
			if (open && std::isfinite(a_x) && std::isfinite(a_y) && std::hypot(a_x, a_y) >= STICK_FROM) {
				Turn({ a_x, -a_y });
			}
		}

		[[nodiscard]] bool   IsOpen() const { return open; }
		[[nodiscard]] bool   CanAnswer() const { return answer; }
		[[nodiscard]] Choice Chosen() const { return chosen; }

	private:
		[[nodiscard]] static float Along(const Way& a_way, Choice a_choice)
		{
			const auto way = WayOf(a_choice);
			return a_way.x * way.x + a_way.y * way.y;
		}
		void Turn(const Way& a_way)
		{
			auto best = chosen;
			for (int i = 0; i < CHOICES; ++i) {
				const auto each = static_cast<Choice>(i);
				if (Along(a_way, each) > Along(a_way, best)) {
					best = each;
				}
			}
			if (Along(a_way, best) > NEARER * (std::max)(Along(a_way, chosen), 0.0f) && (best != Choice::kAnswer || answer)) {
				chosen = best;
			}
		}

		bool   open = false;
		bool   answer = false;
		Choice chosen = Choice::kGoing;
		Way    at;
	};
}
