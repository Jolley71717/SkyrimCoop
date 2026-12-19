#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <optional>
#include <unordered_map>

// An actor of another game's (a friend's stand-in, and later an NPC the host runs) moved by the engine's own movement step,
// the way Skyrim (SE 1.7.104) moves any NPC. The rules, kept free of the game so they can be tested; the hook is
// src/game/ActorEngine.cpp. Off by default (dev: standins move on). Not tested in a game.
//
// Carried over from F4Multiplayer's src/game/EngineDrive.h: ToLocal, ToWorld, TurnBy, Plan, the snaps and their numbers.
//
// Each actor's movement job (+789320, the player's +789380) runs the movement step +67BAC0 -> +67C380: the actor's movement
// controller gives a speed, a direction and a turn; the step makes them this frame's translation, in the actor's own frame,
// and its rotation, and hands both to Actor::ModifyMovementData (vtable 0x11A, +6B1580) to change before they are used. Then
// it turns the actor (+6740B0) and calls Actor::Move (vtable 0xC8, +689370), which gives the character controller the
// translation: physics carries the body, with collision, steps, ground and gravity. An actor whose AI never runs has no
// wish to move, so its translation is none. Actor::SetPosition (vtable 0xA9, +6770A0), which stand-ins have used till now,
// is the teleport: it moves the reference, warps the controller to it and zeroes its velocity, every frame.
//
// So in this mode the step runs as it is and only what ModifyMovementData hands on is ours: the path's velocity over the
// frame, plus a bounded part of how far the body is off its path, with the turn to its path's heading. SetPosition is left
// for when a body can't be caught up with: a jump in place, a new space, a new body, or the step not running for it.
namespace EngineDrive
{
	using Clock = std::chrono::steady_clock;

	struct Vec
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;

		friend Vec operator+(const Vec& a, const Vec& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		friend Vec operator-(const Vec& a, const Vec& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		friend Vec operator*(const Vec& a, float s) { return { a.x * s, a.y * s, a.z * s }; }
		[[nodiscard]] float Dot(const Vec& b) const { return x * b.x + y * b.y + z * b.z; }
		[[nodiscard]] float Length() const { return std::sqrt(Dot(*this)); }
		[[nodiscard]] float LengthXY() const { return std::sqrt(x * x + y * y); }
		[[nodiscard]] bool  IsFinite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
	};

	// The world step a_world in an actor's own frame for a_heading (radians, 0 along +y, a quarter turn along +x): +y ahead, +x
	// to its right. Actor::Move turns it back (ToWorld) by the heading the turn was applied to first.
	[[nodiscard]] inline Vec ToLocal(const Vec& a_world, float a_heading)
	{
		const float c = std::cos(a_heading);
		const float s = std::sin(a_heading);
		return { a_world.x * c - a_world.y * s, a_world.x * s + a_world.y * c, a_world.z };
	}

	// An actor's own-frame step in the world, as the engine has it (+689370: x = y sin h + x cos h, y = y cos h - x sin h).
	[[nodiscard]] inline Vec ToWorld(const Vec& a_local, float a_heading)
	{
		const float c = std::cos(a_heading);
		const float s = std::sin(a_heading);
		return { a_local.x * c + a_local.y * s, -a_local.x * s + a_local.y * c, a_local.z };
	}

	// The turn from a_from to a_to the short way round, in (-pi, pi].
	[[nodiscard]] inline float TurnBy(float a_from, float a_to)
	{
		constexpr float TWO_PI = 2.0f * std::numbers::pi_v<float>;
		if (!std::isfinite(a_from) || !std::isfinite(a_to)) {
			return 0.0f;
		}
		float turn = std::fmod(a_to - a_from, TWO_PI);
		if (turn <= -std::numbers::pi_v<float>) {
			turn += TWO_PI;
		} else if (turn > std::numbers::pi_v<float>) {
			turn -= TWO_PI;
		}
		return turn;
	}

	struct Tuning  // F4Multiplayer's starting values; a rig run tunes them
	{
		float catchUp = 0.2f;       // s: the time constant what the body is off its path is caught up with
		float catchUpMax = 240.0f;  // u/s: the most that adds to its speed
		float snapXY = 128.0f;      // u: further off across the ground than this, it is put on its path
		float snapZ = 160.0f;       // u: ... or up or down (a fall through, a floor of the friend's this game lacks)
		float moving = 50.0f;       // u/s: faster than this a step never goes back against the velocity
	};
	inline constexpr Tuning DEFAULT{};

	// The engine's step not run for an actor we asked it to move for this long: it is put on its path instead (its 3D or its
	// controller gone, knocked down, sitting, or a process without the movement job).
	inline constexpr std::chrono::milliseconds STALLED{ 250 };
	// A target not set again for this long is no longer moved to: whoever moved it has stopped.
	inline constexpr std::chrono::milliseconds FRESH{ 250 };

	enum class Snap : std::uint8_t
	{
		kNone,
		kSpace,  // in another space than it was last moved in
		kBody,   // a character controller the engine has not moved for us yet
		kFar,    // off its path across the ground by more than snapXY
		kFarUp,  // ... or up or down by more than snapZ
		kStall,  // the engine's step has not run for it for STALLED
		kAside,  // its friend stands, and it has stood elsewhere for ASIDE (a ledge it did not get up)
	};

	[[nodiscard]] constexpr const char* Name(Snap a_snap)
	{
		switch (a_snap) {
		case Snap::kSpace:
			return "space";
		case Snap::kBody:
			return "body";
		case Snap::kFar:
			return "far";
		case Snap::kFarUp:
			return "farUp";
		case Snap::kStall:
			return "stall";
		case Snap::kAside:
			return "aside";
		default:
			return "none";
		}
	}

	// A friend who stands while the body has stood further off than this, up or down too, for ASIDE: the engine's step can't
	// get it there.
	inline constexpr float                     ASIDE_OFF = 40.0f;   // u
	inline constexpr float                     STANDING = 10.0f;    // u/s
	inline constexpr std::chrono::milliseconds ASIDE{ 1000 };
	[[nodiscard]] inline bool IsAside(const Vec& a_found, const Vec& a_target, const Vec& a_velocity)
	{
		return a_velocity.LengthXY() < STANDING && (a_target - a_found).Length() > ASIDE_OFF;
	}

	// Whether a body must be put on its path this frame, before the engine is asked to move it on.
	[[nodiscard]] inline Snap Check(const Vec& a_found, const Vec& a_target, bool a_sameSpace, bool a_sameBody, bool a_stalled, const Tuning& a_tuning = DEFAULT)
	{
		if (!a_sameSpace) {
			return Snap::kSpace;
		}
		if (!a_sameBody) {
			return Snap::kBody;
		}
		const Vec off = a_target - a_found;
		if (!off.IsFinite() || off.LengthXY() > a_tuning.snapXY) {
			return Snap::kFar;
		}
		if (std::abs(off.z) > a_tuning.snapZ) {
			return Snap::kFarUp;
		}
		return a_stalled ? Snap::kStall : Snap::kNone;
	}

	// One frame's step, in the world: the path's velocity over a_dt plus (1 - e^(-dt/catchUp)) of what the body is off its
	// path, no more than catchUpMax a second; running, it slows rather than stepping back. Across the ground only: the
	// character controller keeps the body on this game's ground and lets it fall.
	[[nodiscard]] inline Vec Plan(const Vec& a_found, const Vec& a_target, const Vec& a_velocity, float a_dt, const Tuning& a_tuning = DEFAULT)
	{
		if (!(a_dt > 0.0f) || !std::isfinite(a_dt) || !a_found.IsFinite() || !a_target.IsFinite() || !a_velocity.IsFinite()) {
			return {};
		}
		const Vec velocity{ a_velocity.x, a_velocity.y, 0.0f };
		Vec       correction = a_target - a_found;
		correction.z = 0.0f;
		correction = correction * (1.0f - std::exp(-a_dt / (std::max)(a_tuning.catchUp, 0.001f)));
		const float cap = a_tuning.catchUpMax * a_dt;
		if (const float length = correction.Length(); length > cap) {
			correction = correction * (cap / length);
		}
		Vec delta = velocity * a_dt + correction;
		if (const float speed = velocity.Length(); speed > a_tuning.moving) {
			const float along = delta.Dot(velocity) / speed;
			if (along < 0.0f) {
				delta = delta - velocity * (along / speed);
			}
		}
		return delta;
	}

	struct Target
	{
		Vec   position;
		Vec   velocity;  // the path's, units a second
		float heading = 0.0f;
	};

	struct Asked  // what the engine's step hands on in place of its own
	{
		Vec   local;         // the translation, in the actor's own frame for the heading it is turned to
		float turn = 0.0f;   // the rotation about z
	};

	// The actors the engine is to move for us, and where to. Written by whoever moves them (the actor's own update) and read in
	// the movement step, which runs on the game's job threads: it has its own lock, and nothing of the game is called under it.
	template <class Key>
	class Table
	{
	public:
		// a_id: the actor's form id. A game reuses an actor's address for another actor; only the one it was set for is moved.
		void Set(Key a_key, std::uint32_t a_id, const Target& a_target, Clock::time_point a_now)
		{
			std::scoped_lock l{ lock };
			auto&            entry = entries[a_key];
			if (entry.id != a_id || a_now - entry.setAt > FRESH) {
				entry = Entry{ .id = a_id, .since = a_now };
			}
			entry.target = a_target;
			entry.setAt = a_now;
		}

		// The step for this actor over a_dt, from where it is (a_found, a_heading); none when it is not ours to move.
		[[nodiscard]] std::optional<Asked> Take(Key a_key, std::uint32_t a_id, const Vec& a_found, float a_heading, float a_dt, Clock::time_point a_now)
		{
			Target target;
			{
				std::scoped_lock l{ lock };
				const auto       it = entries.find(a_key);
				if (it == entries.end() || it->second.id != a_id || a_now - it->second.setAt > FRESH) {
					return std::nullopt;
				}
				it->second.takenAt = a_now;
				target = it->second.target;
			}
			const auto delta = Plan(a_found, target.position, target.velocity, a_dt);
			const auto turn = TurnBy(a_heading, target.heading);
			return Asked{ ToLocal(delta, a_heading + turn), turn };
		}

		// The engine's step has not asked for this actor for STALLED, though it has been set all that time.
		[[nodiscard]] bool Stalled(Key a_key, std::uint32_t a_id, Clock::time_point a_now) const
		{
			std::scoped_lock l{ lock };
			const auto       it = entries.find(a_key);
			if (it == entries.end() || it->second.id != a_id || a_now - it->second.setAt > FRESH) {
				return false;
			}
			return a_now - (std::max)(it->second.since, it->second.takenAt) > STALLED;
		}

		void Erase(Key a_key)
		{
			std::scoped_lock l{ lock };
			entries.erase(a_key);
		}

		void Clear()
		{
			std::scoped_lock l{ lock };
			entries.clear();
		}

		[[nodiscard]] std::size_t Size() const
		{
			std::scoped_lock l{ lock };
			return entries.size();
		}

	private:
		struct Entry
		{
			std::uint32_t     id = 0;
			Target            target;
			Clock::time_point since{};    // set without a gap since
			Clock::time_point setAt{};
			Clock::time_point takenAt{};  // the engine's step last asked
		};

		mutable std::mutex             lock;
		std::unordered_map<Key, Entry> entries;
	};
}
