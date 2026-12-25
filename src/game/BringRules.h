#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

// Bring my friends (docs/DESIGN.md, "Bring my friends"): the rule and the parts of it with no game in them. The game's
// side is src/game/Bring.cpp; tests/BringTests.cpp.
//
// The rule: a player presses the bring key (iBringKey in SkyrimCoop.ini, F8) or picks "Bring friends to me" in the menu,
// and every other player in the session is asked to come. Each friend's own game moves its own player to the asker, as
// the console's `player.moveto` does: next to the asker's stand-in when it is loaded there, else to the asker's cell or
// worldspace and spot as the ask carries them. A friend's game refuses, and both players are told why, when that friend
// is dead, down (bleeding out), in combat, on a horse (or getting on or off one), in a menu or a conversation, or a scene
// or quest has taken the player's controls (Helgen's opening). The asker waits COOLDOWN between asks.
namespace BringRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// Between one ask and the next of the same player.
	inline constexpr auto COOLDOWN = 10s;
	// F8 (the keyboard scan code): the bring key unless SkyrimCoop.ini says another (iBringKey; 0: none). F1 is the
	// mod's menu and F7 the follow key; vanilla binds neither F8 (F5 and F9 are its quick save and load).
	inline constexpr std::uint32_t DEFAULT_BRING_KEY = 0x42;

	// A friend's answer to an ask (Protocol::Bring::answer; below Protocol::BRING_ANSWERS).
	enum class Answer : std::uint8_t
	{
		kCame = 0,      // moved to the asker
		kLoading = 1,   // not in the world (a loading screen, the main menu)
		kDead = 2,
		kDown = 3,      // bleeding out (or down and waiting for help)
		kCombat = 4,
		kMounted = 5,   // on a horse (or a dragon): get off first
		kBusy = 6,      // a menu, a conversation, or getting into or out of a seat
		kControls = 7,  // a scene or a quest took the player's movement controls (Helgen's opening)
		kPlace = 8,     // the asker's place is one this game lacks (a mod's), or it could not be moved
		kStory = 9,     // a place that kills a player whose own story isn't there yet (Kills); an older version reads it as kPlace
	};
	inline constexpr std::uint8_t ANSWERS = 10;

	// The friend's player as their game sees it when the ask comes.
	struct State
	{
		bool inWorld = true;
		bool dead = false;
		bool down = false;
		bool combat = false;
		bool mounted = false;
		bool menu = false;      // a menu that pauses the game, or the dialogue or crafting menu
		bool seating = false;   // getting into or out of furniture (a sit-state change under way)
		bool controlsOff = false;
		bool placeKnown = true;  // the asker's stand-in is here, or their cell or worldspace is one this game has
		bool tooEarly = false;   // Kills: where they'd arrive kills our player by their own story
	};

	// Whether coming now is refused, and why (the first that holds, in this order); kCame when not.
	[[nodiscard]] constexpr Answer Refuse(const State& a_state)
	{
		if (!a_state.inWorld) {
			return Answer::kLoading;
		}
		if (a_state.dead) {
			return Answer::kDead;
		}
		if (a_state.down) {
			return Answer::kDown;
		}
		if (a_state.combat) {
			return Answer::kCombat;
		}
		if (a_state.mounted) {
			return Answer::kMounted;
		}
		if (a_state.menu || a_state.seating) {
			return Answer::kBusy;
		}
		if (a_state.controlsOff) {
			return Answer::kControls;
		}
		if (!a_state.placeKnown) {
			return Answer::kPlace;
		}
		if (a_state.tooEarly) {
			return Answer::kStory;
		}
		return Answer::kCame;
	}

	// Sovngarde, in front of the Hall of Valor's doors (world 02EE41 of Skyrim.esm): the trigger 0ED36F there kills a game's own
	// player until stage 150 of MQ304 is done in that game (by reading: the stage turns off the trigger's enable parent 04FA24).
	// The Hall itself (cell 095C44) opens onto it. The area
	// below is the trigger's box (x 62725 to 65032, y 93056 to 93564; along the axes) with 256 units around it for a body's width
	// and for arriving beside the friend, and all that lies north of it: only the doors do. Fixed numbers, because the trigger isn't
	// persistent and so can't be looked up before that world is loaded; the base game has it once.
	inline constexpr std::uint32_t SOVNGARDE = 0x0002EE41;
	inline constexpr std::uint32_t HALL_OF_VALOR = 0x00095C44;
	inline constexpr const char*   HALL_QUEST = "MQ304";
	inline constexpr std::uint16_t HALL_STAGE = 150;
	inline constexpr float         DOORS_WEST = 62469.0f;
	inline constexpr float         DOORS_EAST = 65288.0f;
	inline constexpr float         DOORS_SOUTH = 92800.0f;

	inline constexpr std::uint32_t HALL_SWITCH = 0x0004FA24;  // the trigger's enable parent; persistent

	// Whether the trigger is off for good in this game: the stage is done, and its script has switched the trigger off, which
	// comes a moment later. a_switchOn: whether HALL_SWITCH is still enabled; none when this game doesn't find it: the stage alone decides.
	[[nodiscard]] constexpr bool HallOpen(bool a_stageDone, std::optional<bool> a_switchOn)
	{
		return a_stageDone && !a_switchOn.value_or(false);
	}

	// Whether arriving there kills a player in whose own game the Hall isn't open yet (a_open: HallOpen).
	[[nodiscard]] constexpr bool Kills(std::uint32_t a_cell, std::uint32_t a_world, float a_x, float a_y, bool a_open)
	{
		if (a_open) {
			return false;
		}
		return a_cell == HALL_OF_VALOR || (a_cell == 0 && a_world == SOVNGARDE && a_y > DOORS_SOUTH && a_x > DOORS_WEST && a_x < DOORS_EAST);
	}

	// An answer as read from the wire: one this version does not know reads as a refusal for the place.
	[[nodiscard]] constexpr Answer AnswerOf(std::uint8_t a_value)
	{
		return a_value < ANSWERS ? static_cast<Answer>(a_value) : Answer::kPlace;
	}

	[[nodiscard]] constexpr std::string_view AnswerName(Answer a_answer)
	{
		switch (a_answer) {
		case Answer::kCame:
			return "came";
		case Answer::kLoading:
			return "loading";
		case Answer::kDead:
			return "dead";
		case Answer::kDown:
			return "down";
		case Answer::kCombat:
			return "combat";
		case Answer::kMounted:
			return "mounted";
		case Answer::kBusy:
			return "busy";
		case Answer::kControls:
			return "controls";
		case Answer::kPlace:
			return "place";
		case Answer::kStory:
			return "story";
		}
		return "?";
	}

	// The text key of a refusal's reason (bring.why.*); none for kCame.
	[[nodiscard]] constexpr std::string_view WhyText(Answer a_answer)
	{
		switch (a_answer) {
		case Answer::kLoading:
			return "bring.why.loading";
		case Answer::kDead:
			return "bring.why.dead";
		case Answer::kDown:
			return "bring.why.down";
		case Answer::kCombat:
			return "bring.why.combat";
		case Answer::kMounted:
			return "bring.why.mounted";
		case Answer::kBusy:
			return "bring.why.busy";
		case Answer::kControls:
			return "bring.why.controls";
		case Answer::kPlace:
			return "bring.why.place";
		case Answer::kStory:
			return "bring.why.story";
		case Answer::kCame:
			break;
		}
		return {};
	}

	// The asker's wait between asks: none before the first, COOLDOWN after each.
	class Cooldown
	{
	public:
		[[nodiscard]] bool Ready(Clock::time_point a_now) const { return !last || a_now - *last >= COOLDOWN; }
		// Whole seconds left, rounded up (0 when ready).
		[[nodiscard]] std::int64_t SecondsLeft(Clock::time_point a_now) const
		{
			if (Ready(a_now)) {
				return 0;
			}
			const auto left = COOLDOWN - (a_now - *last);
			return std::chrono::ceil<std::chrono::seconds>(left).count();
		}
		void Start(Clock::time_point a_now) { last = a_now; }
		void Reset() { last.reset(); }

	private:
		std::optional<Clock::time_point> last;
	};
}
