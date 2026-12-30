#pragma once

#include "game/LookRules.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Someone a quest has wait in one place for our player to talk to, who is not there in this game because a friend's game did
// what brings them (docs/DESIGN.md, "Who a quest has waiting"): the rules only, Awaited.cpp reads and changes the game.
//
// The Fallen (MQ301): stage 120 switches Odahviing off in every game and puts him where he comes from. The game of who calls him
// switches him on (its quest script, no stage), fights him and has him in the trap, and sets 200. A friend's game has the stages only.
// There he stayed off till 230, which the talk with him sets: with nobody else's Odahviing to talk to, the main quest ended
// there. The next quest's 20 switches him on, but not in the trap: he was moved to where he comes from. Off or that far from the
// trap he never is by the game's own doing, from 200 until the ride (MQ303 50) begins.
//
// 200 itself is set by the scene of his fight, some seconds after he set off the trap (180), in the caller's game. If they are gone
// in between, nobody's comes: a friend's own scene waits for him to be there, and after 180 nothing calls him any more. So with
// him off here and 180 done for a while, 200 is set here. And that scene, still at a step before the one that ends in 200 once 200 is
// done, can only stand still, and would keep him from talking: it is ended, as 220 does.
//
// Durnehviir (DLC1VQDragon): the script of his death fades him, switches him off and sets 10, whose fragment raises him, puts him on his
// perch in the Soul Cairn and switches him on. That script runs in every game he died in. A friend's 10 may come before our own has
// switched him off, and a stage is done once: he stayed off, and there was no talk with him (20, 30).
namespace AwaitedRule
{
	using Clock = std::chrono::steady_clock;

	struct Row
	{
		std::string_view quest;
		std::uint16_t    from = 0;   // from this stage of it on they wait ...
		std::string_view later;
		std::uint16_t    until = 0;  // ... until this one of the later quest, or a higher one
		std::uint32_t    ref = 0;
		std::uint32_t    marker = 0;  // where: the game's own marker
		float            range = 0.0f;  // units from it that are too far
		std::string_view what;       // for the log
		std::uint16_t    brought = 0;  // the stage of the first quest just before `from`, which a scene ends in it
		std::uint32_t    scene = 0;    // that scene
		std::uint32_t    ends = 0;     // ... and its phase, from 0, that sets `from`
		std::string_view plugin = "Skyrim.esm";  // whose forms these are
	};

	// The marker is the one the next quest's stage for testing puts him at (MQ303 1). Out of the trap he waits some 2000 units from it, and
	// where 120 puts him is some 14000 away.
	inline constexpr std::array ROWS{
		Row{ "MQ301", 200, "MQ303", 50, 0x00045921, 0x00046F03, 8000.0f, "Odahviing", 180, 0x00046EF5, 12 },
		Row{ "DLC1VQDragon", 10, "DLC1VQDragon", 30, 0x00007A31, 0x00011580, 20000.0f, "Durnehviir", 0, 0, 0, "Dawnguard.esm" },
	};

	struct Seen
	{
		bool                 from = false;     // the first quest's stage is done here
		bool                 past = false;     // the later quest is at its stage, or higher
		bool                 there = false;    // the reference is in this game, neither deleted nor dead
		bool                 off = false;      // it is disabled
		bool                 friends = false;  // another player's game runs it now: it says where it is
		std::optional<float> away;             // units from the marker; none: in another world
		bool                 brought = false;  // the first quest runs, and its stage before is done
		bool                 behind = false;   // the scene plays here, led by no other game, at a phase before the one that sets `from`
	};

	enum class Do
	{
		kNothing,
		kPlace,     // put it at the marker, and switch it on if it is off
		kSetStage,  // `from`: nobody else will
		kEndScene,  // it stands still, with them in it
	};

	[[nodiscard]] constexpr bool Missing(const Row& a_row, const Seen& a_seen)
	{
		return a_seen.from && !a_seen.past && a_seen.there && (a_seen.off || (!a_seen.friends && (!a_seen.away || *a_seen.away > a_row.range)));
	}

	// Never by the game's own doing for long: whoever calls him has him there, on, when he sets off the trap.
	[[nodiscard]] constexpr bool Unended(const Seen& a_seen) { return a_seen.brought && !a_seen.from && !a_seen.past && a_seen.there && a_seen.off; }
	[[nodiscard]] constexpr bool Stands(const Seen& a_seen) { return a_seen.from && !a_seen.past && a_seen.there && !a_seen.off && a_seen.behind; }

	inline constexpr std::chrono::seconds SETTLES{ 10 };   // for the script engine to have done it, and the game to have it stand there
	inline constexpr int                  MOST_TRIES = 3;  // so soon after one another
	inline constexpr std::chrono::seconds LATER{ 60 };     // after those: a script of the quest may take them away for as long as our player is elsewhere
	inline constexpr int                  MISSING_LOOKS = 2;  // in a row: a fragment that brings them raises them first and switches them on a moment later
	inline constexpr int                  STAGE_LOOKS = 60;  // looks in a row, one a second of play: the caller's scene has set it long before
	inline constexpr int                  SCENE_LOOKS = 30;

	class Watch
	{
	public:
		[[nodiscard]] Do Look(const Row& a_row, const Seen& a_seen, Clock::time_point a_now)
		{
			const bool stuck = unended.Look(a_row.brought != 0 && Unended(a_seen), STAGE_LOOKS);
			const bool hangs = stands.Look(a_row.scene != 0 && Stands(a_seen), SCENE_LOOKS);
			if (stuck) {
				unended.Clear();
				return Do::kSetStage;
			}
			const bool lacks = Missing(a_row, a_seen);
			const bool sure = missing.Look(lacks, MISSING_LOOKS);
			if (!lacks) {
				if (!placed || a_now - *placed >= SETTLES) {
					placed.reset();
					tries = 0;
				}
				if (hangs) {
					stands.Clear();
					return Do::kEndScene;
				}
				return Do::kNothing;
			}
			if (!sure || (placed && a_now - *placed < (tries < MOST_TRIES ? SETTLES : LATER))) {
				return Do::kNothing;
			}
			++tries;
			placed = a_now;
			return Do::kPlace;
		}
		[[nodiscard]] int Tries() const { return tries; }

	private:
		std::optional<Clock::time_point> placed;
		int                              tries = 0;
		LookRules::InARow                missing;
		LookRules::InARow                unended;
		LookRules::InARow                stands;
	};

	// Harkon's lesson. Who takes his blood (DLC1VQ02 40) has it, and nobody else (KeepRules::MayBegin). Its end sets 180, and that 200: until
	// then his hall is shut for a key nobody has, and whoever was in it has neither fighting nor sneaking (8). If the one he bit leaves the
	// session before that, nobody sets it for a friend, whom he has nothing more to say to either. So 180 is set here once the one
	// he bit has been gone for a while, or back without the lesson (Bitten), and after a long time though that can't be told.
	inline constexpr std::string_view LESSON_STORY = "DLC1VQ02";
	inline constexpr std::string_view LESSON = "DLC1VampireTutorial";
	inline constexpr std::uint16_t    LESSON_TAKEN = 40, LESSON_OVER = 180, LESSON_BEGUN = 10;
	inline constexpr int              LESSON_ALONE = 60;        // looks in a row, one a second of play
	inline constexpr int              LESSON_LONG = 20 * 60;    // the lesson takes a few minutes

	// Who took his blood, as the session said it while this game was in it.
	class Bitten
	{
	public:
		struct Player
		{
			std::uint32_t       id = 0;
			std::string         name;
			std::optional<bool> vampire;  // by the race they are shown with; none: not known yet
		};

		void Took(std::uint32_t a_id, std::string a_name) { *this = Bitten{ a_id, std::move(a_name), false }; }
		void WeTook() { *this = Bitten{ 0, {}, true }; }

		// Whether they are known to have no lesson any more: out of the session, or in it and no vampire (a save from before the bite; the
		// bite makes one, and a vampire lord is one too). Whoever is on a loading screen is still in the session, their race kept. Our own
		// player: asked only while they have no lesson. a_others: everybody else in the session.
		[[nodiscard]] bool Gone(const std::vector<Player>& a_others)
		{
			if (ours) {
				return true;
			}
			if (id == 0) {
				return false;  // it was taken before this game came
			}
			auto it = std::ranges::find(a_others, id, &Player::id);
			if (it == a_others.end() && !name.empty()) {
				it = std::ranges::find(a_others, name, &Player::name);  // back, as another number
				if (it != a_others.end()) {
					id = it->id;
				}
			}
			return it == a_others.end() || it->vampire == false;
		}

		Bitten() = default;

	private:
		Bitten(std::uint32_t a_id, std::string a_name, bool a_ours) :
			id(a_id), name(std::move(a_name)), ours(a_ours) {}

		std::uint32_t id = 0;
		std::string   name;
		bool          ours = false;
	};

	struct Lesson
	{
		bool taken = false;    // his blood is taken: the story runs, that stage done
		bool over = false;     // the lesson's end is done here
		bool ours = false;     // our own player has the lesson, or had it
		bool friends = false;  // somebody else is in the session
		bool gone = false;     // the one he bit is known to have no lesson any more (Bitten::Gone)
	};

	class LessonWatch
	{
	public:
		// Whether to set the lesson's end here now.
		[[nodiscard]] bool Look(const Lesson& a_seen)
		{
			const bool open = a_seen.taken && !a_seen.over && !a_seen.ours;
			const bool nobody = alone.Look(open && (!a_seen.friends || a_seen.gone), LESSON_ALONE);
			const bool enough = stood.Look(open, LESSON_LONG);
			if (!nobody && !enough) {
				return false;
			}
			alone.Clear();
			stood.Clear();
			return true;
		}

	private:
		LookRules::InARow alone;  // with nobody there who may have the lesson
		LookRules::InARow stood;
	};
}
