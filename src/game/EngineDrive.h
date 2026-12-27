#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <utility>

// An actor of another game's (a friend's stand-in, and later an NPC the host runs) moved by the engine's own movement step,
// the way Skyrim (SE 1.7.104) moves any NPC. The rules, kept free of the game so they can be tested; the hook is
// src/game/ActorEngine.cpp. On by default for friends' stand-ins (dev: standins move on|off).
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
//
// In the air the same step carries it. Its take-off is the engine's jump (MoveActions::Jump) or the ground ending under it;
// the controller then has its height (its jump, its gravity, its landing), and only the way across the ground is ours.
// Actor::Move (+689370, ID 37507; SE +5E4880, ID 36507) performs ActionFall and ActionLand itself as the controller goes
// down and lands, which ends the graph's jump. So its height is its own, not its friend's, until both are on the ground.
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
		float snapAirZ = 400.0f;    // u: ... while its friend is in the air: a long fall begun a little later is that far behind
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
		kAside,  // its friend is on the ground, and it has been elsewhere for ASIDE (a ledge or a roof it did not get up on)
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

	// What the controller is told of its fall when a body is put somewhere: it falls from there, if it falls, and from now.
	struct Fall
	{
		float start = 0.0f;  // fallStartHeight: the engine reads 0 as no fall at all (+1064A70)
		float time = 0.0f;   // fallTime
	};
	[[nodiscard]] constexpr Fall FallFrom(const Vec& a_placed) { return { a_placed.z, 0.0f }; }

	// A friend who stands while the body has stood further off than this, up or down too, for ASIDE: the engine's step can't
	// get it there. A friend who walks on, on the ground, while the body is this far above or below them all that time (they
	// jumped onto a roof and it fell short) is out of its reach too. Never one in the air: the body lands where it lands,
	// and a friend whose states stopped mid-jump is no place to be put.
	inline constexpr float                     ASIDE_OFF = 40.0f;   // u
	inline constexpr float                     STANDING = 10.0f;    // u/s
	inline constexpr std::chrono::milliseconds ASIDE{ 1000 };
	[[nodiscard]] inline bool IsAside(const Vec& a_found, const Vec& a_target, const Vec& a_velocity, bool a_inAir = false)
	{
		const Vec off = a_target - a_found;
		return !a_inAir && ((a_velocity.LengthXY() < STANDING && off.Length() > ASIDE_OFF) || std::abs(off.z) > ASIDE_OFF);
	}

	// A body the engine's pairing had (a kill move, a feeding: Pairs.h), handed back to the states that place it. The engine
	// ends a pair where its two halves left them and places nobody (+54F110, ID 32797; SE +4EC870: PairEnd to both, their collision and
	// their fall as before), and its friend's game left them a little elsewhere: 0 to 90 u was measured, and all of it went in
	// one frame. So what the body is off its place at that moment is kept on top of the place, and goes to none in a short while.
	class HandBack
	{
	public:
		static constexpr float FARTHEST = 128.0f;  // u: further off across the ground than this it is put in place at once (Tuning::snapXY)
		static constexpr float HIGHEST = 40.0f;    // u: ... or up or down (another floor: ASIDE_OFF)
		static constexpr float SPEED = 200.0f;     // u/s, on the whole way
		static constexpr float TURN_SPEED = 2.0f * std::numbers::pi_v<float>;  // radians a second
		static constexpr float SHORTEST = 0.15f;   // s
		static constexpr float LONGEST = 0.65f;
		static constexpr float LOW = 20.0f;      // u: there and lower than this under its place, nothing but a placing lifts it (Low)
		static constexpr float ARRIVED = 10.0f;  // u: there, across the ground: nearer than any slope could make LOW of
		static constexpr auto  ARRIVE = std::chrono::milliseconds(1500);  // after the way is over: its steps trail its place by 30 to 50 u then

		struct Shift
		{
			Vec   off;          // on top of its place
			float turn = 0.0f;  // on top of its heading
		};

		// How a pair left a body, told once (Took), so that a log can say it: nothing else shows how far off it was.
		struct Left
		{
			float across = 0.0f;   // u
			float up = 0.0f;       // u: over (+) or under (-) its place
			float turn = 0.0f;     // radians
			float seconds = 0.0f;  // how long its way back takes; 0: too far off, put in place at once
		};

		// Each frame the pairing has it.
		void Held()
		{
			held = true;
			lasts = 0.0f;
			arriveBy.reset();
		}

		// Each frame it is placed or moved by its states: where from, on top of them.
		[[nodiscard]] Shift Next(const Vec& a_found, float a_heading, const Vec& a_place, float a_placeHeading, Clock::time_point a_now)
		{
			if (held) {
				held = false;
				from = { .off = a_found - a_place, .turn = TurnBy(a_placeHeading, a_heading) };
				if (from.off.IsFinite() && from.off.LengthXY() <= FARTHEST && std::abs(from.off.z) <= HIGHEST) {
					since = a_now;
					lasts = std::clamp((std::max)(from.off.Length() / SPEED, std::abs(from.turn) / TURN_SPEED), SHORTEST, LONGEST);
				}
				took = Left{ from.off.LengthXY(), from.off.z, from.turn, lasts };
			}
			if (lasts <= 0.0f) {
				return {};
			}
			const float t = std::chrono::duration<float>(a_now - since).count() / lasts;
			if (!(t < 1.0f)) {
				lasts = 0.0f;
				arriveBy = a_now + ARRIVE;
				return {};
			}
			const float left = 1.0f - t * t * (3.0f - 2.0f * t);  // slow at both ends
			return { .off = from.off * left, .turn = from.turn * left };
		}

		// Whether a body moved by the engine's steps has come to its place after its way back and is still well under it: the step
		// (Plan) never lifts one, so it is to be put there. Answered once, when it is there and its friend is on the ground: while
		// it trails, a slope or a stair is as high.
		[[nodiscard]] bool Low(const Vec& a_found, const Vec& a_place, bool a_onGround, Clock::time_point a_now)
		{
			if (arriveBy && a_now > *arriveBy) {
				arriveBy.reset();
			}
			if (!arriveBy || !a_onGround || (a_found - a_place).LengthXY() > ARRIVED) {
				return false;
			}
			arriveBy.reset();
			return a_found.z < a_place.z - LOW;
		}

		// What the last Next took from a pair, once.
		[[nodiscard]] std::optional<Left> Took() { return std::exchange(took, std::nullopt); }

	private:
		Shift             from;
		std::optional<Left> took;
		std::optional<Clock::time_point> arriveBy;  // its way is over, whether it is Low not answered yet
		Clock::time_point since{};
		float             lasts = 0.0f;  // s; 0: nothing to give back
		bool              held = false;
	};

	// Its friend's height, as far as it can be judged by it.
	enum class Height : std::uint8_t
	{
		kGround,  // on the ground
		kAir,     // in the air: the body jumps and falls by its own controller, a little before or after them
		kHeld,    // in the air when their states stopped: where they hang is no place to be, the body comes down
	};

	// Whether a body must be put on its path this frame, before the engine is asked to move it on.
	[[nodiscard]] inline Snap Check(const Vec& a_found, const Vec& a_target, bool a_sameSpace, bool a_sameBody, bool a_stalled, Height a_height = Height::kGround,
		const Tuning& a_tuning = DEFAULT)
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
		if (a_height != Height::kHeld && std::abs(off.z) > (a_height == Height::kAir ? a_tuning.snapAirZ : a_tuning.snapZ)) {
			return Snap::kFarUp;
		}
		return a_stalled ? Snap::kStall : Snap::kNone;
	}

	// The fastest an actor goes: what the game's data gives a dragon in flight (its movement type's run forward). An actor of
	// ours above it has a speed no path of its owner's gave it.
	inline constexpr float MOST_SPEED = 7400.0f;  // (Protocol::MOST_SPEED)

	// How fast the step a_step goes; none in no time.
	[[nodiscard]] inline float SpeedOf(const Vec& a_step, float a_dt) { return a_step.IsFinite() && !(a_dt > 0.0f) ? 0.0f : a_step.Length() / a_dt; }

	// a_velocity as an actor may be given it: none if it is no number, no faster than MOST_SPEED.
	[[nodiscard]] inline Vec Bounded(const Vec& a_velocity)
	{
		if (!a_velocity.IsFinite()) {
			return {};
		}
		const float speed = a_velocity.Length();
		return speed > MOST_SPEED ? a_velocity * (MOST_SPEED / speed) : a_velocity;
	}

	// Whose step an actor takes that we don't move by one of ours.
	enum class StepOf
	{
		kEngine,  // its own animation's and AI's
		kPath,    // the path's of the one that places it (PlacedStep)
		kNone,
	};

	// a_lately: placed within the last few frames. a_ours: ever placed by us, or a copy of an NPC another game runs. One let
	// go of for a moment (handed over, held by a pair, a knock or furniture, no state of it to draw) goes by the engine again,
	// but a landing in its graph may glide to a place nobody set for a copy (likely, not proven): seen in a game, one such
	// frame gave a dragon's copy 84,000 units a second. Too fast for any actor, it takes none. a_adrift: a copy that follows
	// its runner and is held by nothing else (NpcSync::Adrift): none at all, the next placing says where it is.
	[[nodiscard]] inline StepOf WhoseStep(bool a_lately, bool a_ours, float a_speed, bool a_adrift = false)
	{
		if (a_lately) {
			return StepOf::kPath;
		}
		return a_adrift || (a_ours && !(a_speed <= MOST_SPEED)) ? StepOf::kNone : StepOf::kEngine;
	}

	// The step of an actor its owner places each frame (NotePlaced), in the actor's own frame: its owner's path over the
	// frame. It moves the actor nowhere it stays, but the character controller takes its speed from it (+1064D20), and who
	// shoots at it aims ahead by that speed. A flyer's and a swimmer's frame is pitched as it is (its nose up below 0), and
	// it goes up and down by it; on the ground that is the controller's.
	[[nodiscard]] inline Vec PlacedStep(const Vec& a_velocity, float a_heading, float a_pitch, bool a_pitched, float a_dt)
	{
		if (!(a_dt > 0.0f) || !std::isfinite(a_dt) || !std::isfinite(a_heading) || !std::isfinite(a_pitch)) {
			return {};
		}
		auto step = ToLocal(Bounded(a_velocity) * a_dt, a_heading);
		if (!a_pitched) {
			step.z = 0.0f;
			return step;
		}
		const float c = std::cos(a_pitch);
		const float s = std::sin(a_pitch);
		return { step.x, step.y * c - step.z * s, step.y * s + step.z * c };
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
		float  heading = 0.0f;
		Height height = Height::kGround;
	};

	struct Asked  // what the engine's step hands on in place of its own
	{
		Vec   local;         // the translation, in the actor's own frame for the heading it is turned to
		float turn = 0.0f;   // the rotation about z
		// How it goes, as the engine keeps it of any actor (its middle-high process): units a second across the ground, and
		// which way from where it faces, radians clockwise. What its idles are picked by: a jump or a landing on the spot, or
		// on the way (GetMovementSpeed, +33CFD0).
		float speed = 0.0f;
		float direction = 0.0f;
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
			const float speed = target.velocity.LengthXY();
			return Asked{ ToLocal(delta, a_heading + turn), turn, speed, speed > 0.0f ? TurnBy(a_heading + turn, std::atan2(target.velocity.x, target.velocity.y)) : 0.0f };
		}

		// Whether this actor is one we move now.
		[[nodiscard]] bool Has(Key a_key, std::uint32_t a_id, Clock::time_point a_now) const
		{
			std::scoped_lock l{ lock };
			const auto       it = entries.find(a_key);
			return it != entries.end() && it->second.id == a_id && a_now - it->second.setAt <= FRESH;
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
