#pragma once

#include "SceneBook.h"
#include "game/PexRead.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <optional>
#include <set>
#include <string_view>

// A scene of the game's own that its quest waits for, as each game plays it (docs/DESIGN.md, "Scenes that move a quest"): which
// scenes those are, whom of the cast a game asks for, and which steps of a friend's copy it counts as done. The server's side is
// common/SceneBook.h. No game here: tests/SceneTests.cpp.
//
// The engine, SE 1.7.104: a phase with no condition of its own ends once no step whose range ends in it is unfinished (+3A97A0,
// ID 24160; +3ADE60, ID 24305). A step that is a package is finished as that package is, and that is up to the actor's own AI, which a copy's
// runner has. The step's own "complete" (slot 0x11; for a package +3AC2B0, ID 24245; SE 1.5.97 +34D430, ID 23793) sets its done
// mark and nothing else; the phase then ends by itself and runs its fragments, once, as ever.
namespace SceneRules
{
	using Clock = SceneBook::Clock;
	using SceneBook::Place;
	using namespace std::chrono_literals;

	// ---- which scenes ----

	namespace detail
	{
		[[nodiscard]] inline bool Same(std::string_view a_a, std::string_view a_b)
		{
			return std::ranges::equal(a_a, a_b, [](unsigned char a_x, unsigned char a_y) { return std::tolower(a_x) == std::tolower(a_y); });
		}
	}

	// Whether a call in a scene's fragments moves a quest on: a stage, an objective or an end of one, or the start of a quest or
	// of the next scene. a_type: the script type it is called on. A quest stopped, or the scene itself, moves nothing on.
	[[nodiscard]] inline bool MovesOn(std::string_view a_type, std::string_view a_function)
	{
		constexpr auto ANY = std::to_array<std::string_view>({ "SetStage", "SetCurrentStageID", "CompleteQuest", "SetObjectiveDisplayed", "SetObjectiveCompleted", "SetObjectiveFailed" });
		if (std::ranges::any_of(ANY, [&](std::string_view a_name) { return detail::Same(a_function, a_name); })) {
			return true;
		}
		return detail::Same(a_function, "Start") && (detail::Same(a_type, "Quest") || detail::Same(a_type, "Scene"));
	}

	// Whether a script of a scene does so in one of its fragments: read from its file (PexRead). Whom a call is on is known by the
	// type the script gives that name: a variable, a property, a passing value, or itself.
	[[nodiscard]] inline bool MovesOn(const PexRead::Script& a_script)
	{
		for (const auto& function : a_script.functions) {
			if (!PexRead::Starts(function.name, "Fragment_")) {
				continue;
			}
			const auto typeOf = [&](std::string_view a_name) -> std::string_view {
				if (detail::Same(a_name, "self")) {
					return a_script.parent;
				}
				for (const auto* names : { &function.locals, &function.params, &a_script.variables }) {
					for (const auto& one : *names) {
						if (detail::Same(one.name, a_name)) {
							return one.type;
						}
					}
				}
				return {};
			};
			for (const auto& line : function.code) {
				if (line.op == PexRead::kCallMethod && line.args.size() >= 2 && MovesOn(typeOf(line.args[1]), line.args[0])) {
					return true;
				}
			}
		}
		return false;
	}

	// A scene, from its record and its scripts alone, so a mod's is judged as the game's own.
	struct Look
	{
		bool questShared = false;  // the session shares its quest, whole or in part
		bool walks = false;        // a step of it is a package: no other step can wait for a copy
		bool movesOn = false;      // a fragment of it calls what MovesOn names
		bool waitedFor = false;    // a phase of its quest's scenes asks whether a step of it is done (IsSceneActionComplete, 550)
	};
	// A town's scenes, which come round all day, have none of this (their quests are nobody's story): those keep the usual rule,
	// and their people go to the game of whoever is nearer.
	[[nodiscard]] constexpr bool Matters(const Look& a_look) { return a_look.questShared && a_look.walks && (a_look.movesOn || a_look.waitedFor); }

	// ---- whom a game asks for ----

	struct Member
	{
		bool player = false;        // our player, or a friend's stand-in
		bool here = false;          // filled, loaded and switched on in this world
		bool dead = false;          // a body has no steps: the engine counts them done (+3ABFC0, ID 24244)
		bool friendsSpawn = false;  // made by another player's game, which alone can run it
		bool friendFollows = false; // it goes with a friend, and stays with them
	};
	// One that is down but can't die is asked for: it gets up in the game that plays its part.
	[[nodiscard]] constexpr bool AsksFor(const Member& a_member)
	{
		return !a_member.player && a_member.here && !a_member.dead && !a_member.friendsSpawn && !a_member.friendFollows;
	}

	// What a leader's game says of a scene that plays no more. Played to its end: over, and the others' last walks are done as the
	// leader's were. Cut off (its quest went on or ended, a fight, a script that stops it): lost, for a scene still playing in a friend's
	// game has its rest before it, and that game leads it then. The engine ends a scene that ran past its last phase in one place alone
	// (the phase update, +3A7970, ID 24126, calls the stop, +3A8060, ID 24140; SE +348490, ID 23669, and +348820, ID 23675).
	// But while its quest runs, a stop only marks the scene as closing (+B4) and puts its phase past the last, and that same call
	// finishes it an update later: so one that ran out comes with the mark at 0 first, a stopped one with 1. A stopped quest ends
	// its scenes without it (+3D3B20).
	enum class End : std::uint8_t
	{
		kNotSeen,   // the call never came for it, or only to finish a stop
		kRanOut,
		kNotKnown,  // the mark is neither: not where it was read, in this version of the game
	};
	[[nodiscard]] constexpr End Ending(End a_so, std::uint8_t a_closing)
	{
		return a_closing == 1 || a_so != End::kNotSeen ? a_so : a_closing == 0 ? End::kRanOut : End::kNotKnown;
	}
	// Where the call is not hooked (another plugin's code there), or the mark says nothing: over, as nobody can tell.
	[[nodiscard]] constexpr Protocol::SceneWhat WordAtEnd(bool a_hooked, End a_end)
	{
		return a_hooked && a_end == End::kNotSeen ? Protocol::SceneWhat::kLost : Protocol::SceneWhat::kOver;
	}

	// ---- how far the leader is ----

	enum class Lead
	{
		kNobody,  // nobody has answered, or the leader left or fell silent
		kOurs,
		kTheirs,
	};

	// What this game knows of one scene it plays, from the scene's beginning here to its end.
	class Play
	{
	public:
		void Answered(SceneBook::Answer a_answer)
		{
			lead = a_answer == SceneBook::Answer::kLeads ? Lead::kOurs : a_answer == SceneBook::Answer::kFollows && !over ? Lead::kTheirs : Lead::kNobody;
			if (lead != Lead::kTheirs) {
				first.reset();
				at.reset();
			}
		}
		// The leader is there. The round it was in as we first heard is the one ours goes with.
		// Another one's word begins anew: each counts its own rounds, and what the last one said is not theirs to be behind of.
		void Heard(Place a_at, std::uint32_t a_leader = 0)
		{
			if (a_leader != leader) {
				leader = a_leader;
				first.reset();
				at.reset();
			}
			if (lead != Lead::kTheirs || (at && a_at < *at)) {  // an older word, come late
				return;
			}
			first = first.value_or(a_at.round);
			at = a_at;
		}
		// The leader's scene is over: ours plays its last lines out alone, and asks for nobody.
		void Ended()
		{
			if (lead == Lead::kTheirs) {
				over = true;
			}
		}
		// The leader left or fell silent in the middle: whoever still plays it asks, and goes on from their own phase. Ours too
		// when it was ours (a menu, a cast our player walked away from): nothing is held for us any more.
		void Lost()
		{
			if (!over) {
				lead = Lead::kNobody;
				first.reset();
				at.reset();
			}
		}

		[[nodiscard]] Lead Who() const { return lead; }
		[[nodiscard]] bool Asks() const { return !over; }
		// Whether the leader is past a step whose last phase is a_last.
		[[nodiscard]] bool Past(std::uint32_t a_last) const
		{
			if (over) {
				return true;
			}
			return lead == Lead::kTheirs && at && first && (at->round > *first || at->phase > a_last);
		}

	private:
		Lead                         lead = Lead::kNobody;
		bool                         over = false;
		std::uint32_t                leader = 0;
		std::optional<std::uint32_t> first;
		std::optional<Place>         at;
	};

	// ---- the scenes another game leads ----

	// By the server's word, whether ours plays them or not: nobody of such a scene is asked for (PlaceRules::Facts::ledElsewhere).
	class Elsewhere
	{
	public:
		static constexpr std::size_t MOST = 64;

		void Heard(std::uint32_t a_scene, Protocol::SceneWhat a_what)
		{
			using What = Protocol::SceneWhat;
			if (a_what == What::kFollows || a_what == What::kWaits) {
				if (scenes.size() < MOST) {
					scenes.insert(a_scene);
				}
			} else if (a_what != What::kPlays) {
				scenes.erase(a_scene);  // over, lost, or ours
			}
		}
		void Clear() { scenes.clear(); }

		[[nodiscard]] const std::set<std::uint32_t>& Scenes() const { return scenes; }

	private:
		std::set<std::uint32_t> scenes;
	};

	// ---- a phase nobody can end any more ----

	// A phase with a condition of its own ends by that alone (+3ADE60, ID 24305; SE +34EC80, ID 23841). Read in the game's files: 9
	// conditions of 2,141 scenes ask how somebody sits, and one alone wants one of the scene's own people seated, at least: DLC2MQ05's
	// in the village, which waits for Storn. A body never sits down. Miraak's death asks for less (2, he is sitting down) and has a
	// safeguard of its own (ApocryphaRules.h): left alone.
	struct Seat
	{
		bool  only = false;      // the phase asks nothing else
		bool  ofCast = false;    // of somebody in an alias of the quest, who isn't our player
		bool  atLeast = false;   // sitting, that far or further (>=)
		float state = 0.0f;      // the sit state wanted
		bool  dead = false;      // whoever is to sit is dead in this world
	};
	// Long enough for their own end to be played, and for whoever leads to be heard first.
	inline constexpr auto  SEAT_WAITS = 3s;
	inline constexpr float SEATED = 3.0f;

	[[nodiscard]] constexpr bool NeverSits(const Seat& a_seat, Clock::duration a_stood)
	{
		return a_seat.only && a_seat.ofCast && a_seat.atLeast && a_seat.state >= SEATED && a_seat.dead && a_stood >= SEAT_WAITS;
	}

	// A list's head kept out of the way while anybody is in the engine's call that must not see it. Two threads may be in it at once: the
	// first keeps the list, the last puts it back, so none can put back the nothing another left. The caller holds a lock for each of
	// these, not over the call.
	template <class T>
	class OutOfTheWay
	{
	public:
		void Take(T*& a_head)
		{
			if (users++ == 0) {
				kept = a_head;
				a_head = nullptr;
			}
		}
		// Whether nobody is in the call any more: the list is back.
		bool Back(T*& a_head)
		{
			if (--users != 0) {
				return false;
			}
			a_head = kept;
			kept = nullptr;
			return true;
		}
		[[nodiscard]] T* Kept() const { return kept; }

	private:
		T*          kept = nullptr;
		std::size_t users = 0;
	};

	// ---- whose steps are done ----

	// A step whose actor could not be had holds a scene of ours no longer than this in one phase.
	inline constexpr auto REFUSED_WAITS = 30s;
	// Nor does one of a leader's, who may need as long as they like, while our player can't move: the scene took their controls,
	// here alone perhaps, and only its end gives them back. A line of the game's own scenes is over long before.
	inline constexpr auto LOCKED_WAITS = 90s;

	struct Step
	{
		bool            package = false;
		bool            copy = false;  // another game runs its actor
		bool            away = false;  // no other does, and it is not here: left behind in another place, ours to run or nobody's
		bool            done = false;
		std::uint32_t   firstPhase = 0;
		std::uint32_t   lastPhase = 0;
		Clock::duration stood{ 0 };     // how long the scene has stood in the phase it is in, here
		bool            locked = false; // our player's movement is taken from them
	};

	// Whose its actor is. One that went out of our world may stay ours to run: it is as far away as nobody's.
	constexpr void RunBy(Step& a_step, std::uint32_t a_runner, std::uint32_t a_ourId, bool a_here)
	{
		a_step.copy = a_runner != 0 && a_runner != a_ourId;
		a_step.away = !a_step.copy && !a_here;
	}

	// Whether this game marks the step done. Only a copy's, and only a package's: a line is over with its sound and a timer with
	// its time in every game. Asked every tick, as the engine may begin a step again whose actor has another package.
	[[nodiscard]] inline bool Completes(const Step& a_step, std::uint32_t a_phase, const Play& a_play)
	{
		const bool freed = a_step.locked && a_step.stood >= LOCKED_WAITS;
		if (a_step.package && a_step.away && !a_step.done && freed) {
			return a_phase >= a_step.firstPhase && a_phase <= a_step.lastPhase;  // the engine may walk it here from afar: not while our player stands and waits for good
		}
		if (!a_step.package || !a_step.copy || a_step.done || a_phase < a_step.firstPhase || a_phase > a_step.lastPhase) {
			return false;
		}
		if (a_play.Past(a_step.lastPhase)) {
			return true;
		}
		// With a leader who is still at it we wait for them. Else nobody will ever say it: the friend it follows keeps it.
		return (a_play.Who() != Lead::kTheirs && a_step.stood >= REFUSED_WAITS) || freed;
	}
}
