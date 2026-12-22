#pragma once

#include "Protocol.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

// A claw door's puzzle (docs/DESIGN.md, "Claw doors"): three rings, each turned a third at a time, and a keyhole that takes
// the claw. The rules, free of the game (tests/PuzzleTests.cpp); src/game/Traps.cpp reads the scripts and makes what these
// decide, and the words go over the trap messages (Protocol::TrapKind::kPuzzleRing, kPuzzleDoor).
//
// The game keeps the puzzle in its scripts: a ring in the state of the position it stands at, the keyhole in "mainState",
// "busy" while a claw is judged and "done" once open. Both answer the player alone (a ring checks who turns it, the keyhole
// who uses it and what the player carries), so a friend's stand-in using them does nothing here. So the outcome is shared,
// never the use: a ring our player turned is told by the position it came to and turned there in every other game by its own
// script; a door that opened is told once and opened everywhere by its own script. Who carries the claw is judged by the
// game of the player who put it in.
//
// Told by the script, by name (and what extends it), or for a mod's own copy under another name by its shape: the functions
// and properties the puzzle cannot work without.
namespace PuzzleRules
{
	using Clock = std::chrono::steady_clock;
	using Kind = Protocol::TrapKind;

	[[nodiscard]] constexpr char Lower(char a_c) { return a_c >= 'A' && a_c <= 'Z' ? static_cast<char>(a_c - 'A' + 'a') : a_c; }

	// Papyrus names are not case-sensitive.
	[[nodiscard]] constexpr bool Same(std::string_view a_a, std::string_view a_b)
	{
		if (a_a.size() != a_b.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a_a.size(); ++i) {
			if (Lower(a_a[i]) != Lower(a_b[i])) {
				return false;
			}
		}
		return true;
	}

	// ---- telling one ----

	[[nodiscard]] constexpr Kind KindOfScript(std::string_view a_name)
	{
		if (Same(a_name, "HallofStoriesKeyholeScript") || Same(a_name, "SnowVeilKeyholeScript")) {
			return Kind::kPuzzleDoor;
		}
		return Same(a_name, "HallofStoriesDiskScript") ? Kind::kPuzzleRing : Kind::kNone;
	}

	// What a script (and what it extends) has, by name.
	struct Shape
	{
		std::vector<std::string_view> functions;
		std::vector<std::string_view> properties;

		[[nodiscard]] static constexpr bool Has(const std::vector<std::string_view>& a_in, std::string_view a_name)
		{
			for (const auto name : a_in) {
				if (Same(name, a_name)) {
					return true;
				}
			}
			return false;
		}
	};

	// A mod's own copy of the puzzle's scripts under another name: a keyhole opens its door in openDoor(), and knows the door
	// and whether it was solved; a ring turns in RotateRingToState(), and knows where it starts and where it is right.
	[[nodiscard]] constexpr Kind KindOfShape(const Shape& a_shape)
	{
		if (Shape::Has(a_shape.functions, "openDoor") && Shape::Has(a_shape.properties, "puzzleSolved") && Shape::Has(a_shape.properties, "doorBase")) {
			return Kind::kPuzzleDoor;
		}
		if (Shape::Has(a_shape.functions, "RotateRingToState") && Shape::Has(a_shape.properties, "solveState") && Shape::Has(a_shape.properties, "initialState")) {
			return Kind::kPuzzleRing;
		}
		return Kind::kNone;
	}

	// ---- a ring ----

	inline constexpr std::uint8_t POSITIONS = 3;

	// The position a ring's script state says, 1 to 3; 0: none (turning, or its cell not loaded yet).
	[[nodiscard]] constexpr std::uint8_t PositionOf(std::string_view a_state)
	{
		constexpr std::array<std::string_view, POSITIONS> STATES{ "position01", "position02", "position03" };
		for (std::size_t i = 0; i < STATES.size(); ++i) {
			if (Same(a_state, STATES[i])) {
				return static_cast<std::uint8_t>(i + 1);
			}
		}
		return 0;
	}

	// How long after our player used a ring its turn is ours (a turn takes about a second and a half).
	inline constexpr auto USE_CREDIT = std::chrono::seconds(10);

	// The rings this game reads: a turn our player made is told, one the session's word made is not.
	class RingWatch
	{
	public:
		static constexpr std::size_t MAX = 1024;

		// A read of a_ref at a_position (0: turning). The position to tell, if our player turned it there.
		std::optional<std::uint8_t> Read(std::uint32_t a_ref, std::uint8_t a_position, Clock::time_point a_now)
		{
			if (a_position == 0 || (seen.size() >= MAX && !seen.contains(a_ref))) {
				return std::nullopt;
			}
			auto& s = seen[a_ref];
			if (s.position == a_position) {
				return std::nullopt;
			}
			const bool first = s.position == 0;
			s.position = a_position;
			// The use is not spent: a second one is often made before the first turn is read.
			return !first && s.usedAt && a_now - *s.usedAt < USE_CREDIT ? std::optional{ a_position } : std::nullopt;
		}

		// Our player used it: its turns from now are ours.
		void Used(std::uint32_t a_ref, Clock::time_point a_now)
		{
			if (seen.size() < MAX || seen.contains(a_ref)) {
				seen[a_ref].usedAt = a_now;
			}
		}

		// This game turned it for the session's word: that turn is not ours.
		void Made(std::uint32_t a_ref)
		{
			if (const auto it = seen.find(a_ref); it != seen.end()) {
				it->second.usedAt.reset();
			}
		}

		void                      Forget(std::uint32_t a_ref) { seen.erase(a_ref); }
		void                      Clear() { seen.clear(); }
		[[nodiscard]] std::size_t Size() const { return seen.size(); }

	private:
		struct Seen
		{
			std::uint8_t                     position = 0;
			std::optional<Clock::time_point> usedAt;
		};
		std::unordered_map<std::uint32_t, Seen> seen;
	};

	// Between two turns this game makes for one word, and the most it makes (two put any ring right).
	inline constexpr auto         TURN_EVERY = std::chrono::milliseconds(750);
	inline constexpr std::uint8_t MAX_TURNS = 6;

	enum class RingVerdict : std::uint8_t
	{
		kWait,    // not loaded, turning, or its door is judging a claw: tried again
		kDone,    // it stands where the word says, or its door is open (the rings no longer matter)
		kSkip,    // no such ring here
		kTurn,    // turned once more, by its own script
		kGiveUp,  // turned MAX_TURNS times and still elsewhere
	};

	struct RingFacts
	{
		bool         loaded = false;
		bool         settled = false;    // its cell's scripts have run
		bool         sameRing = false;   // its base and its kind are the word's
		std::uint8_t position = 0;
		bool         doorBusy = false;   // its keyhole judges a claw: the ring's script turns nothing meanwhile
		bool         doorOpen = false;
		std::uint8_t turns = 0;          // made for this word so far
		bool         justTurned = false; // within TURN_EVERY
	};

	[[nodiscard]] constexpr RingVerdict JudgeRing(std::uint8_t a_want, const RingFacts& a_facts)
	{
		if (a_want == 0 || a_want > POSITIONS) {
			return RingVerdict::kSkip;
		}
		if (!a_facts.loaded) {
			return RingVerdict::kWait;
		}
		if (!a_facts.sameRing) {
			return RingVerdict::kSkip;
		}
		if (a_facts.doorOpen) {
			return RingVerdict::kDone;
		}
		if (!a_facts.settled || a_facts.position == 0 || a_facts.justTurned) {
			return RingVerdict::kWait;
		}
		if (a_facts.position == a_want) {
			return RingVerdict::kDone;
		}
		if (a_facts.doorBusy) {
			return RingVerdict::kWait;
		}
		return a_facts.turns >= MAX_TURNS ? RingVerdict::kGiveUp : RingVerdict::kTurn;
	}

	// ---- the door ----

	// How a door is opened for the session's word: by the function that judges the claw (it opens the door and sets off what
	// success does) when the script has it, once the puzzle reads solved; else by the opening itself.
	enum class Opening : std::uint8_t
	{
		kSolveFirst,    // set its count of right rings to what it wants, then judge (the next read)
		kCheckSuccess,
		kOpenDoor,
	};

	struct DoorFacts
	{
		bool                hasCheck = false;       // the script has checkSuccess()
		bool                alwaysSucceeds = false;
		std::optional<int>  solved;                 // numRingsSolved, ringCount (none: the script has none)
		std::optional<int>  wanted;
	};

	[[nodiscard]] constexpr Opening HowToOpen(const DoorFacts& a_facts)
	{
		if (!a_facts.hasCheck || (!a_facts.alwaysSucceeds && (!a_facts.solved || !a_facts.wanted))) {
			return Opening::kOpenDoor;
		}
		return a_facts.alwaysSucceeds || *a_facts.solved >= *a_facts.wanted ? Opening::kCheckSuccess : Opening::kSolveFirst;
	}
}
