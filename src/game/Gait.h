#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

// What an actor this game moves for another game is shown doing with its legs and body: a friend's stand-in
// (RemotePlayers) and a copy of an NPC another game runs (NpcSync) alike. Its speed and direction are given each frame to
// the engine's own channels for them (GaitDrive.h), which start, stop and turn the walk themselves (the poll of the speed,
// +7C6A10, queues the engine's own MoveStart and MoveStop actions: no moveStart or moveStop is sent here). Its graph is told
// the events when the one it shows starts or stops sneaking, sprinting, jumping or swimming; its actor state's movement bits
// are set to match, and in water it is pitched as its friend dives. The names are those of Skyrim's character behavior graph
// as the game's own movement sends them; whether each is taken is counted (RemotePlayers' `standins`, `swim`, NpcSync's
// `npcs`) for the rig. No game here, so it is unit-tested.
namespace Gait
{
	// Below this many units a second a friend stands: the graph is told to stop.
	constexpr float MOVING = 10.0f;
	// Above this many units a second a friend on foot runs (the actor state's running bit), at or below it walks.
	constexpr float RUN_ABOVE = 200.0f;

	// The graph's events, each the one the game's own movement sends (the walk's own are the engine's: see above).
	inline constexpr std::string_view SNEAK_START = "SneakStart";
	inline constexpr std::string_view SNEAK_STOP = "SneakStop";
	inline constexpr std::string_view SPRINT_START = "SprintStart";
	inline constexpr std::string_view SPRINT_STOP = "SprintStop";
	inline constexpr std::string_view JUMP_MOVING = "JumpDirectionalStart";
	inline constexpr std::string_view JUMP_STANDING = "JumpStandingStart";
	inline constexpr std::string_view JUMP_FALL = "JumpFall";
	inline constexpr std::string_view JUMP_FALL_MOVING = "JumpFallDirectional";
	inline constexpr std::string_view JUMP_LAND = "JumpLand";
	inline constexpr std::string_view JUMP_LAND_MOVING = "JumpLandDirectional";
	inline constexpr std::string_view JUMP_LAND_END = "JumpLandEnd";
	inline constexpr std::string_view SWIM_START = "SwimStart";
	inline constexpr std::string_view SWIM_STOP = "SwimStop";

	// A graph that turns a swim event away this many times in a row for one change is not asked again until the next
	// change (its race's graph may have no swim state: the walk goes on as it was). Every other event is asked again
	// each frame until it is taken, as before: a graph that is busy for a moment (an equip) takes it a frame later.
	constexpr std::uint8_t SWIM_TRIES = 3;

	// What the graph was last told it does.
	struct Shown
	{
		bool         moving = false;
		bool         sneaking = false;
		bool         sprinting = false;
		bool         inAir = false;
		bool         swimming = false;
		std::uint8_t swimRefused = 0;  // swim events turned away in a row for the change under way (SWIM_TRIES)
		bool         swimGivenUp = false;  // ... and that change given up on: the graph was left as it was

		bool operator==(const Shown&) const = default;
	};

	struct Step
	{
		std::vector<std::string_view> events;  // to send, in this order
		float                         speed = 0.0f;
		float                         direction = 0.0f;  // fraction of a turn, as the graph's Direction holds it
		Shown                         shown;             // what it shows after them, if each is taken (Settle)
	};

	// What a friend off the ground does, from how fast it goes up and down its path. The flag says only that nothing is
	// under its feet, and one who slips off a rock or steps down a ledge is not jumping. The game's rules for a person
	// (Skyrim.esm's idles under ActionFall and ActionLand, JumpLandDirectional's the same 200): it shows a fall only
	// when faster down than FALL, and a landing pose only from one faster than HARD; any other landing is JumpLandEnd.
	// A jump's own action has no speed to ask for (the button starts it): JUMP is between a jump's start and a step up.
	inline constexpr float JUMP = 200.0f;  // units a second
	inline constexpr float FALL = 350.0f;
	inline constexpr float HARD = 200.0f;
	struct Air
	{
		float rise = 0.0f;  // now, up
		float fall = 0.0f;  // the fastest down since it left the ground: what it lands with

		void See(bool a_inAir, float a_rise)
		{
			if (a_inAir && !inAir) {
				fall = 0.0f;
			}
			inAir = a_inAir;
			rise = a_inAir ? a_rise : 0.0f;
			if (a_inAir) {
				fall = std::max(fall, -a_rise);
			}
		}

	private:
		bool inAir = false;
	};

	// The events that take a graph showing a_was to what a_state says, and the variables to set. a_held: the friend's
	// states stopped coming and the stand-in stands (StateBuffer's held), so its legs stop too (in water it stays in the
	// water). a_swimEvents: the actor's race walks, so swimming is a state its graph goes into and out of; a race that
	// does not (a fish) is always in water, and its graph is told nothing of it. a_air: how it goes up
	// and down while off the ground.
	[[nodiscard]] inline Step Next(const Shown& a_was, const Protocol::PlayerState& a_state, bool a_held, const Air& a_air = {}, bool a_swimEvents = true)
	{
		Step       step;
		const bool swimming = (a_state.flags & Protocol::kSwimming) != 0;
		// Shown in the air only once it jumps or falls, and then until it lands.
		const bool inAir = (a_state.flags & Protocol::kJumping) != 0 && (a_was.inAir || a_air.rise > JUMP || a_air.rise < -FALL);
		Shown      now{
				 .moving = !a_held && a_state.speed > MOVING,
				 .sneaking = (a_state.flags & Protocol::kSneaking) != 0,
				 .sprinting = !a_held && (a_state.flags & Protocol::kSprinting) != 0,
				 .inAir = inAir && !a_held && !swimming,
				 .swimming = swimming,
		};
		// What the rest is compared with: the graph as it was, but for a swim change, which takes it into another mode: a
		// sprint is started again in it. The walk is not: the engine's MoveStart left iSyncIdleLocomotion at 1 (+6E2250).
		Shown from = a_was;
		if (a_swimEvents && swimming != a_was.swimming) {
			step.events.push_back(swimming ? SWIM_START : SWIM_STOP);
			from.sprinting = false;
			now.swimRefused = a_was.swimRefused;  // the change under way (its tries so far)
		}
		// Sneaking first (after the water): it changes which walk the engine starts.
		if (now.sneaking != from.sneaking) {
			step.events.push_back(now.sneaking ? SNEAK_START : SNEAK_STOP);
		}
		if (now.inAir && !from.inAir) {
			if (a_air.rise > 0.0f) {
				step.events.push_back(now.moving ? JUMP_MOVING : JUMP_STANDING);
			} else {
				step.events.push_back(now.moving ? JUMP_FALL_MOVING : JUMP_FALL);
			}
		} else if (!now.inAir && from.inAir) {
			step.events.push_back(a_held || a_air.fall <= HARD ? JUMP_LAND_END : now.moving ? JUMP_LAND_MOVING : JUMP_LAND);
		}
		if (now.sprinting != from.sprinting) {
			step.events.push_back(now.sprinting ? SPRINT_START : SPRINT_STOP);
		}
		step.speed = now.moving ? a_state.speed : 0.0f;
		step.direction = Protocol::UnpackDirection(a_state.direction);
		step.shown = now;
		return step;
	}

	// Whether a stand-in's graph is stuck: its root still driven by an animation (bAnimationDriven: a pose, a stagger) this
	// long into its friend's walk, so it glides in that pose; or this long (STUCK_STANDING) while its friend just stands,
	// so that it is free before the next walk starts. True once each time, then counts again. A start or a stop counts anew.
	inline constexpr std::chrono::milliseconds STUCK{ 1000 };
	inline constexpr std::chrono::milliseconds STUCK_STANDING{ 2000 };
	class StuckWatch
	{
	public:
		using Clock = std::chrono::steady_clock;

		[[nodiscard]] bool Check(bool a_animationDriven, bool a_moving, Clock::time_point a_now)
		{
			if (!a_animationDriven) {
				since.reset();
				return false;
			}
			if (!since || moving != a_moving) {
				since = a_now;
				moving = a_moving;
			}
			if (a_now - *since < (a_moving ? STUCK : STUCK_STANDING)) {
				return false;
			}
			since.reset();
			return true;
		}

	private:
		std::optional<Clock::time_point> since;
		bool                             moving = false;
	};

	// How a stand-in still in a jump on the ground is landed (its graph's bInJumpState on while its friend is on the
	// ground). The engine lands an actor with its default action ActionLand (BGSDefaultObjectManager 58), whose Skyrim.esm
	// idles are JumpLand and JumpLandDirectional: those take a graph in its jump's fall loop to its landing, and the
	// landing's own end leaves the jump state. JumpLandEnd alone is only that end: a graph still in the fall loop (one
	// placed above the ground, or that fell, with no landing ever asked: a stand-in's own update never runs) turns it
	// away for good, and a dismount (+6AC260) and the mount's finish wait for a graph out of the jump. So when the
	// stand-in's own character controller stands on the ground (hkpCharacterState kOnGround, 0: the physics' own landing
	// has happened), the landing action is asked first; JumpLandEnd is asked when the action is refused (the graph may
	// already be in its landing) and while the controller is not on the ground (as before).
	inline constexpr std::uint32_t CONTROLLER_ON_GROUND = 0;
	enum class LandAsk : std::uint8_t
	{
		kAction,  // ActionLand, then JumpLandEnd if it is refused
		kEnd,     // JumpLandEnd only
	};
	[[nodiscard]] constexpr LandAsk LandOf(std::uint32_t a_controllerState)
	{
		return a_controllerState == CONTROLLER_ON_GROUND ? LandAsk::kAction : LandAsk::kEnd;
	}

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

	// ---- when the engine's walk, the stuck check and the compare leave an actor alone ----

	// What else has hold of a stand-in than its walk.
	struct Doing
	{
		bool seated = false;    // in the saddle (Riding.h), or in, by or on its way in or out of furniture (Furniture.h)
		bool swimming = false;  // as its friend's state says
		bool inAir = false;
		bool acting = false;  // an animation that may well drive it: an action played lately (ACTED), an attack, a stagger, a fall

		bool operator==(const Doing&) const = default;
	};

	// How long after a friend's action (a swing, a power attack, a bash, a shout) its animation may still drive the stand-in.
	inline constexpr std::chrono::milliseconds ACTED{ 3000 };

	// Whether the engine's own movement step may carry it (ActorEngine.h): on its feet, on the ground. Anything else places
	// it, or (seated) has the engine's furniture or saddle place it. An action does not matter: the step's translation is ours
	// whatever its animation asks.
	[[nodiscard]] constexpr bool EngineWalks(const Doing& a_doing)
	{
		return !a_doing.seated && !a_doing.swimming && !a_doing.inAir;
	}

	// Whether a graph driven by an animation may be freed (StuckWatch) and a sneak or sprint compared and told again
	// (DriftWatch): not while something else rightly has the graph. bAnimationDriven is 1 in an attack, a stagger, and on the
	// way in and out of furniture and the saddle.
	[[nodiscard]] constexpr bool MayCorrect(const Doing& a_doing)
	{
		return EngineWalks(a_doing) && !a_doing.acting;
	}

	// An event of the engine's own that a stand-in's graph is not to get. When a pose is stopped at once (+6F0E30), or by
	// whatever else sets its process' one-second timer (MiddleHigh +200), the engine's next updates send an actor that
	// follows no path StartIdleAnimationDriven (+725EF0): its graph is an animation's then, not its walk's. A stand-in
	// never follows a path, so it got that while its friend walked. Turned away, the engine lets the timer run out. The same for a
	// copy of an NPC that its runner's states move (the same process update, +679D50, sends it).
	[[nodiscard]] inline bool KeptFrom(std::string_view a_event)
	{
		constexpr std::string_view DRIVEN = "StartIdleAnimationDriven";
		return std::ranges::equal(a_event, DRIVEN, [](char a_left, char a_right) { return (a_left | 0x20) == (a_right | 0x20); });
	}

	// What an NPC does of itself, as the game's default actions: a pose while it stands, a warning, a gesture as it talks or
	// listens, a turn as a path begins or ends. The idles under them hold its graph until it is told to stop.
	enum class Act
	{
		kPose,  // ActionIdle: also the action of every idle asked for by name
		kWarning,
		kTalking,
		kListening,
		kPathStart,
		kPathEnd,
	};

	// Whether a stand-in is kept from an act. a_named: the action names its idle (a kill move of ours, a script's). a_seated:
	// it sits, rides or is held by furniture, whose own idles come as poses.
	[[nodiscard]] constexpr bool ActKept(Act a_act, bool a_named, bool a_seated)
	{
		return a_act != Act::kPose || (!a_named && !a_seated);
	}

	// What the graph shows after a step's events, each taken (true) or turned away (false), in the order sent.
	// a_retry (a stand-in's): a start it did not take is not shown, so that event alone is sent again on the next step. A
	// stop it did not take had nothing to stop (a walk that stops ends the sprint too): it is done, or it would be sent again
	// every frame. Without it (a copy of an NPC, whose creature graph may have no sneak or
	// sprint at all) a refused walk event is counted and not asked again. A swim event turned away SWIM_TRIES times in a
	// row for one change is given up on either way (the graph is taken to show the water's state, and nothing more is
	// asked until the next change).
	[[nodiscard]] inline Shown Settle(Shown a_shown, std::span<const std::pair<std::string_view, bool>> a_results, bool a_retry = true)
	{
		for (const auto& [event, taken] : a_results) {
			if (event == SWIM_START || event == SWIM_STOP) {
				if (taken) {
					a_shown.swimRefused = 0;
					a_shown.swimGivenUp = false;
				} else if (++a_shown.swimRefused >= SWIM_TRIES) {
					a_shown.swimGivenUp = true;  // left as it is, swimming as the friend does: not asked again
				} else {
					a_shown.swimming = event != SWIM_START;
				}
				continue;
			}
			if (taken || !a_retry) {
				continue;
			}
			if (event == SNEAK_START) {
				a_shown.sneaking = false;
			} else if (event == SPRINT_START) {
				a_shown.sprinting = false;
			} else if (event == JUMP_MOVING || event == JUMP_STANDING || event == JUMP_FALL || event == JUMP_FALL_MOVING) {
				a_shown.inAir = false;
			}
		}
		// A change done (or given up) leaves no tries behind for the next one.
		if (a_shown.swimGivenUp || a_shown.swimRefused == 0) {
			a_shown.swimRefused = 0;
		}
		return a_shown;
	}

	// The actor state's movement bits (ActorState::actorState1) of an actor shown doing what a_state says, as a_step
	// shows it: what the engine's own code reads of it (its sounds, its footsteps, what NPCs make of it).
	struct MoveBits
	{
		bool sneaking = false;
		bool sprinting = false;
		bool running = false;
		bool walking = false;
		bool forward = false;
		bool swimming = false;

		bool operator==(const MoveBits&) const = default;
	};

	[[nodiscard]] inline MoveBits Bits(const Step& a_step, const Protocol::PlayerState& a_state)
	{
		const auto& shown = a_step.shown;
		return {
			.sneaking = shown.sneaking,
			.sprinting = shown.sprinting,
			.running = shown.moving && !shown.sprinting && a_state.speed > RUN_ABOVE,
			.walking = shown.moving && a_state.speed <= RUN_ABOVE,
			.forward = shown.moving,
			.swimming = (a_state.flags & Protocol::kSwimming) != 0,  // what it does, whatever its graph took
		};
	}

	// ---- in water ----

	// The pitch a swimmer under water dives or rises at, as far as it is shown (a friend looking straight down swims down
	// steeply, but no body is drawn standing on its head).
	inline constexpr float MAX_DIVE_DEGREES = 75.0f;

	// The pitch an actor shown swimming under water is turned to, in the game's radians (down positive, as an actor's
	// angle x holds it): the one it swims at (a player's is where they look, which is where they swim). None at the
	// surface or out of the water: its body is level there.
	[[nodiscard]] inline std::optional<float> DivePitch(const Protocol::PlayerState& a_state)
	{
		constexpr auto UNDER = Protocol::kSwimming | Protocol::kUnderwater;
		if ((a_state.flags & UNDER) != UNDER) {
			return std::nullopt;
		}
		const float degrees = std::clamp(static_cast<float>(a_state.pitch), -MAX_DIVE_DEGREES, MAX_DIVE_DEGREES);
		return -degrees * std::numbers::pi_v<float> / 180.0f;
	}

	// The pitch a copy of an NPC is turned to each frame, in the game's radians (down positive): a flyer's own (a dragon
	// climbing or diving), a swimmer's under water (DivePitch), and level in every other case. Set every frame, so a
	// copy that lands, or leaves the water from under it with no sample at the surface between (a script moves it out
	// of a lake, its runner's states held and came again on the shore), never keeps the last pitch it had.
	[[nodiscard]] inline float CopyPitch(const Protocol::PlayerState& a_state)
	{
		if ((a_state.flags & Protocol::kFlying) != 0) {
			return -static_cast<float>(a_state.pitch) * std::numbers::pi_v<float> / 180.0f;
		}
		return DivePitch(a_state).value_or(0.0f);
	}

	// ---- where it looks ----

	// The pitch a friend looks at, as the game holds its own player's for the graph: radians, up positive (Skyrim SE
	// 1.7.104). The player's movement update (+67C380) sets its process' pitch (middle-high +B0, through +723430) to minus
	// its angle x each frame, the player only (an NPC's comes from its movement controller, and only in the air or water);
	// the graph's Pitch channel (BSTAnimationGraphDataChannel<Actor, float, ActorPitchChannel>, poll +6C07A0 through
	// +7C6B70 and +6AF1D0) gives the graph that times GRAPH_DEGREES. The aim offsets of bows, crossbows and spells, the
	// upper body's look and any behavior a mod adds read that variable. A friend's state carries that same angle
	// (LocalPlayer: -angle x, in degrees), so its stand-in's process holds this through the engine's own poll
	// (GaitDrive.h): drawn or not, in water or not, as the friend's own graph has it.
	[[nodiscard]] inline float LookPitch(const Protocol::PlayerState& a_state)
	{
		return static_cast<float>(a_state.pitch) * std::numbers::pi_v<float> / 180.0f;
	}

	// The Pitch channel's scale, the game's own (+182480C): radians to the graph's degrees.
	inline constexpr float GRAPH_DEGREES = 57.29578f;

	// The water's own pull (a swimmer floats up to the surface) must not take an actor from the depth it is shown at:
	// one whose height moved more than this in the engine's update is put back where it is shown (and counted).
	inline constexpr float REFLOAT_DRIFT = 8.0f;

	// An actor shown swimming is placed again after the engine's update (it is placed before it, as always) when the
	// update took it this far off the height it was placed at.
	[[nodiscard]] inline bool Refloat(const Protocol::PlayerState& a_state, float a_zPlaced, float a_zAfter)
	{
		return (a_state.flags & Protocol::kSwimming) != 0 && !(std::abs(a_zAfter - a_zPlaced) <= REFLOAT_DRIFT);
	}
}
