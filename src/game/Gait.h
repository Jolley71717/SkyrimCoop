#pragma once

#include "Protocol.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// What a stand-in's animation graph is told so its legs do what its friend's do: its speed and direction each frame,
// given to the engine's own channels for them (GaitDrive.h), which start, stop and turn the walk themselves, and its
// events when the friend starts or stops sneaking, sprinting or jumping. The names are those of Skyrim's character behavior
// graph as the game's own movement sends them; whether each is taken is logged on the rig (RemotePlayers' `graph`
// probe). No game here, so it is unit-tested.
namespace Gait
{
	// Below this many units a second a friend stands: the graph is told to stop.
	constexpr float MOVING = 10.0f;

	// What the stand-in's graph was last told it does.
	struct Shown
	{
		bool moving = false;
		bool sneaking = false;
		bool sprinting = false;
		bool inAir = false;

		bool operator==(const Shown&) const = default;
	};

	struct Step
	{
		std::vector<std::string_view> events;  // to send, in this order
		float                         speed = 0.0f;
		float                         direction = 0.0f;  // fraction of a turn, as the graph's Direction holds it
		Shown                         shown;             // what it shows after them
	};

	// The events that take a graph showing a_was to what a_state says, and the variables to set. a_held: the friend's
	// states stopped coming and the stand-in stands (StateBuffer's held), so its legs stop too.
	[[nodiscard]] inline Step Next(const Shown& a_was, const Protocol::PlayerState& a_state, bool a_held)
	{
		Step step;
		const bool inAir = (a_state.flags & Protocol::kJumping) != 0;
		Shown      now{
				 .moving = !a_held && a_state.speed > MOVING,
				 .sneaking = (a_state.flags & Protocol::kSneaking) != 0,
				 .sprinting = !a_held && (a_state.flags & Protocol::kSprinting) != 0,
				 .inAir = inAir && !a_held,
		};
		if (now.sneaking != a_was.sneaking) {
			step.events.push_back(now.sneaking ? "SneakStart" : "SneakStop");
		}
		if (now.inAir && !a_was.inAir) {
			step.events.push_back(now.moving ? "JumpDirectionalStart" : "JumpStandingStart");
		} else if (!now.inAir && a_was.inAir) {
			step.events.push_back("JumpLand");
		}
		if (now.sprinting != a_was.sprinting) {
			step.events.push_back(now.sprinting ? "SprintStart" : "SprintStop");
		}
		step.speed = now.moving ? a_state.speed : 0.0f;
		step.direction = Protocol::UnpackDirection(a_state.direction);
		step.shown = now;
		return step;
	}

	// Whether a stand-in's graph is stuck: its root still driven by an animation (bAnimationDriven: a pose, a stagger) this
	// long into its friend's walk, so it glides in that pose. True once each time, then counts again.
	inline constexpr std::chrono::milliseconds STUCK{ 1000 };
	class StuckWatch
	{
	public:
		using Clock = std::chrono::steady_clock;

		[[nodiscard]] bool Check(bool a_animationDriven, bool a_moving, Clock::time_point a_now)
		{
			if (!a_animationDriven || !a_moving) {
				since.reset();
				return false;
			}
			if (!since) {
				since = a_now;
			}
			if (a_now - *since < STUCK) {
				return false;
			}
			since.reset();
			return true;
		}

	private:
		std::optional<Clock::time_point> since;
	};

	// Whether the graph has really done what it was told: one state of it (a sneak, a sprint) against what it was last told.
	// True when they have differed for DRIFT: it is to be told again. At most DRIFT_TRIES times until they agree or it is
	// told something else, so a graph that never takes it is not told for ever.
	inline constexpr std::chrono::milliseconds DRIFT{ 700 };
	inline constexpr int                       DRIFT_TRIES = 3;
	class DriftWatch
	{
	public:
		using Clock = std::chrono::steady_clock;

		[[nodiscard]] bool Check(bool a_told, bool a_reads, Clock::time_point a_now)
		{
			if (a_told == a_reads || (since && told != a_told)) {
				since.reset();
				tries = 0;
			}
			if (a_told == a_reads) {
				return false;
			}
			told = a_told;
			if (!since) {
				since = a_now;
			}
			if (tries >= DRIFT_TRIES || a_now - *since < DRIFT) {
				return false;
			}
			since = a_now;
			++tries;
			return true;
		}

	private:
		std::optional<Clock::time_point> since;
		bool                             told = false;
		int                              tries = 0;
	};

	// What the graph shows when it turned a_refused away out of a step from a_was to a_shown. A start it did not take is
	// not shown, and is sent again. A stop it did not take had nothing to stop (a walk that stops ends the sprint too): it
	// is done, or it would be sent again every frame and the rest would stay shown with it.
	[[nodiscard]] inline Shown After(const Shown& a_was, Shown a_shown, const std::vector<std::string_view>& a_refused)
	{
		for (const auto event : a_refused) {
			if (event == "SneakStart") {
				a_shown.sneaking = a_was.sneaking;
			} else if (event == "SprintStart") {
				a_shown.sprinting = a_was.sprinting;
			} else if (event == "JumpStandingStart" || event == "JumpDirectionalStart") {
				a_shown.inAir = a_was.inAir;
			}
		}
		return a_shown;
	}
}
