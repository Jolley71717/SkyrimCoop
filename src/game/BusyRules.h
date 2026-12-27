#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

// Whether what our player is in the middle of holds the session's quest steps back (docs/DESIGN.md, "Quests", "A talk or a
// scene comes first"), free of the game so tests/BusyTests.cpp can run it; src/game/QuestSync.cpp reads the game.
//
// A stage set in the middle of a conversation or a scene can break it: the topics change under the player, the scene's
// quest goes on without its last line. So the session's steps wait while our player talks (the Dialogue Menu is open) or is
// in a scene (their actor's own: Actor::GetCurrentScene, slot 0x4A, +674B70, set for each actor of a scene as it plays,
// +3A97A0). They wait where they are, in their order, and none is dropped for it.
//
// Not a scene of the session's: a friend's stage made here may itself start a scene with our player in it, which only the
// friend's later stages end. A scene of a quest a step of the session's was made for within STARTED_BY_SESSION, or that
// follows such a scene, holds nothing back. A scene our player is first seen in while talking is their own.
//
// Nor while the container is on screen that a stage opens for them to put things by in (PutByRules::Opens): a later stage empties
// it, and what they put in after that would stay there. From the stage made here until it has been shut, or OPENS_WITHIN when it
// never comes; MAX_TALK at most, and what is put in after that is moved on by PutBy.
//
// The wait always ends: a talk's after MAX_TALK (someone left it open), our own scene's after MAX_SCENE, and after
// MAX_OWN_QUEST when it is a scene of a quest whose own steps wait, since one of those may be what ends it. Whoever was let
// through waits for nothing more until our player is out of that talk or scene.
namespace BusyRules
{
	using Clock = std::chrono::steady_clock;

	inline constexpr auto STARTED_BY_SESSION = std::chrono::seconds{ 30 };
	inline constexpr auto MAX_TALK = std::chrono::minutes{ 5 };
	inline constexpr auto OPENS_WITHIN = std::chrono::seconds{ 10 };
	inline constexpr auto MAX_SCENE = std::chrono::minutes{ 2 };
	inline constexpr auto MAX_OWN_QUEST = std::chrono::seconds{ 30 };

	// Our player as the game shows them now.
	struct Player
	{
		bool          talking = false;            // the Dialogue Menu is open
		bool          holder = false;             // the container a stage opened for them is on screen
		std::uint32_t scene = 0;                  // the scene they are in (0: none)
		std::uint32_t sceneQuest = 0;             // the quest it belongs to
		bool          sceneQuestWaiting = false;  // steps of that quest wait here
	};

	class Watch
	{
	public:
		// A step of the session's was made for a_quest here: its script may start a scene of that quest a moment later.
		void Made(std::uint32_t a_quest, Clock::time_point a_now)
		{
			Forget(a_now);
			if (const auto it = std::ranges::find(recent, a_quest, &Step::first); it != recent.end()) {
				it->second = a_now;
			} else {
				recent.emplace_back(a_quest, a_now);
			}
		}

		// The step made just now opens a container for them.
		void Opens(Clock::time_point a_now) { opens = a_now; }
		// ... and is not on screen yet: no more is made in this frame.
		[[nodiscard]] bool AwaitsHolder() const { return opens.has_value(); }

		// Whether the session's steps wait now.
		[[nodiscard]] bool Holds(const Player& a_player, Clock::time_point a_now)
		{
			if (a_player.scene != scene) {
				if (sessions) {
					ended = Step{ sceneQuest, a_now };
				}
				Forget(a_now);
				scene = a_player.scene;
				sceneQuest = a_player.sceneQuest;
				sessions = scene != 0 && sceneQuest != 0 && !a_player.talking &&
				           (std::ranges::contains(recent, sceneQuest, &Step::first) || (ended && ended->first == sceneQuest));
				sceneSince = a_now;
			}
			if (!a_player.talking) {
				talkSince.reset();
			} else if (!talkSince) {
				talkSince = a_now;
			}
			if (talkSince && a_now - *talkSince < MAX_TALK) {
				return true;
			}
			if (a_player.holder) {
				opens.reset();
				if (!holderSince) {
					holderSince = a_now;
				}
				if (a_now - *holderSince < MAX_TALK) {
					return true;
				}
			} else {
				holderSince.reset();
				if (opens && a_now - *opens < OPENS_WITHIN) {
					return true;
				}
				opens.reset();
			}
			if (scene == 0 || sessions) {
				return false;
			}
			return a_now - sceneSince < (a_player.sceneQuestWaiting ? Clock::duration{ MAX_OWN_QUEST } : Clock::duration{ MAX_SCENE });
		}

		// Whether the scene they are in is the session's.
		[[nodiscard]] bool SessionScene() const { return sessions; }

		// The session's end, a load.
		void Clear() { *this = {}; }

	private:
		using Step = std::pair<std::uint32_t, Clock::time_point>;  // a quest, and when

		void Forget(Clock::time_point a_now)
		{
			std::erase_if(recent, [&](const Step& a_step) { return a_now - a_step.second >= STARTED_BY_SESSION; });
			if (ended && a_now - ended->second >= STARTED_BY_SESSION) {
				ended.reset();
			}
		}

		std::uint32_t                    scene = 0;       // the scene they were in at the last look
		std::uint32_t                    sceneQuest = 0;  // ... its quest
		bool                             sessions = false;
		Clock::time_point                sceneSince{};
		std::optional<Clock::time_point> talkSince;
		std::optional<Clock::time_point> opens;        // a step made here opens a container, which has not come yet
		std::optional<Clock::time_point> holderSince;  // it has been on screen since
		std::vector<Step>                recent;  // the quests steps were made for lately
		std::optional<Step>              ended;   // the session's scene they last left, by its quest
	};
}
