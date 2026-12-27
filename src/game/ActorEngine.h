#pragma once

#include "game/EngineDrive.h"

// The one place this game's engine is asked to move an actor another game runs (src/game/EngineDrive.h has the rules).
// Whoever owns the actor says each frame where its path is; it knows nothing of friends or NPCs, so both can use it.
namespace ActorEngine
{
	// Where an actor was last moved by this engine: kept by its owner, one for each actor.
	struct Body
	{
		const void*   controller = nullptr;
		std::uint32_t space = 0;
		bool          moved = false;  // the engine's step moved it last frame
		std::optional<EngineDrive::Clock::time_point> asideSince;  // EngineDrive::IsAside from then on
		EngineDrive::Snap snap = EngineDrive::Snap::kNone;  // the last time it was put on its path, and when
		EngineDrive::Clock::time_point                snapAt{};
		std::uint32_t                                 said = 0;  // how often the log said so of this one
	};

	[[nodiscard]] inline EngineDrive::Vec ToVec(const RE::NiPoint3& a_point) { return { a_point.x, a_point.y, a_point.z }; }

	// Hooks Character's ModifyMovementData. False: not hooked, and On() stays false.
	bool Install();

	[[nodiscard]] bool On();
	// Developer channel (`standins move on|off`). False when it can't be turned on (not hooked).
	bool SetOn(bool a_on);

	// Actor update, main thread: moves the actor along its path by the engine's step. a_space: the cell or worldspace the path
	// is in. False: the caller places it itself this frame, as before (the mode is off, it has no 3D or controller yet).
	bool Move(RE::Actor* a_actor, const EngineDrive::Target& a_target, std::uint32_t a_space, Body& a_body);

	// The caller places this actor itself from now on, or it is leaving the world.
	void Release(RE::Actor* a_actor, Body& a_body);
	void Forget(RE::Actor* a_actor);
	// The session or the world is over: nobody is moved, and nobody was ever placed.
	void Clear();

	// Who moved an actor last, for the developer channel's describe: the engine's movement step (ModifyMovementData is
	// called by the step for every Character that steps, whether it carries a path of ours or the engine's own AI) or a
	// placement of ours (SetPosition), each by the game tick it was in (GameThread::Ticks). Not the player (its own
	// vtable is not hooked).
	struct Driven
	{
		std::uint64_t stepTick = 0;    // 0: never seen
		bool          stepOurs = false;  // that step carried our path (Move)
		std::uint64_t placedTick = 0;  // 0: never seen
		// How far it was from its path when Move last looked (across the ground; and up: its path over it), and the tick.
		std::uint64_t pathTick = 0;
		float         pathOff = 0.0f;
		float         pathUp = 0.0f;
		// Its height through a stand-in's last update (NoteHeight): as that found it, as our part left it, after the engine's.
		std::uint64_t         heightTick = 0;
		std::array<float, 3>  heights{};
	};

	// We put this actor somewhere ourselves (SetPosition): any thread.
	// a_velocity: how fast its path goes, units a second (none: it stands there, or is put there once). Until the next
	// placing it is the actor's speed for the engine, in place of its own animation's step.
	void NotePlaced(const RE::Actor* a_actor, const EngineDrive::Vec& a_velocity = {});

	// The speeds of an actor, units a second, for a test that must miss no frame: its character controller's now (none: no
	// controller), the highest of that, and the highest the engine's own step had before any of ours took its place, both
	// since the last call. Infinity: one was no number.
	struct Speeds
	{
		std::optional<float> now;
		float                most = 0.0f;
		float                step = 0.0f;
		float                path = 0.0f;   // of one we place: the speed of the path its last step was given
		float                after = 0.0f;  // ... and its controller's after that step (NoteAfterStep)
	};
	[[nodiscard]] Speeds TakeSpeeds(RE::Actor* a_actor);
	// Right before an actor of ours is placed again: its controller's speed is still what its last step left, which the
	// placing sets to none (+6770A0). That is what whoever aims at it reads; it should be its path's. Returned as well.
	std::optional<float> NoteAfterStep(RE::Actor* a_actor);
	// Its height now, at a moment of its update (0 to 2, Driven::heights): which of them moves it.
	void NoteHeight(const RE::Actor* a_actor, std::size_t a_moment);
	[[nodiscard]] Driven DrivenOf(const RE::Actor* a_actor);

	// Developer channel: "moveEngine=on engSteps=.. engSnaps=.. engLastSnap=.. engWorst=.. engLandings=.. engWild=.. engStopped=.. badNumbers=.." (words of `standins`).
	[[nodiscard]] std::string Describe();
}
