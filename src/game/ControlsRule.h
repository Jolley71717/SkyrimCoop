#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

// When our player's controls are given back because a quest that took them never will (docs/DESIGN.md, "Quests", "Controls a
// quest never gives back"): the rules only, ControlsBack.cpp reads and changes the game.
//
// Some quests take the player's movement by one stage or trigger and give it back by a later stage. In a session that later stage
// may be done here before our player walks into the trigger or their own copy of the scene reaches the taking stage: a stage
// done once does nothing when it is set again (+3E19B0), so nothing gives the controls back any more.
namespace ControlsRule
{
	using Clock = std::chrono::steady_clock;

	// A quest that takes the player's movement and gives it back by another stage.
	struct Row
	{
		std::string_view     quest;            // its editor ID
		std::uint16_t        take = 0;         // the stage that takes the controls (0: the trigger alone, no stage)
		std::uint16_t        give = 0;         // the stage that gives them back
		std::uint32_t        trigger = 0;      // the trigger box (Skyrim.esm) that takes them, whatever the quest's stage; 0: none
		std::uint32_t        hall = 0;         // the cell (Skyrim.esm) its scene plays in, all of it; 0: not known
		bool                 all = true;       // what its giving stage gives: everything, or movement and activating alone
		std::chrono::seconds wait{ 30 };  // how long the controls are off, of play (no pause, no load), before anything is done
	};
	inline constexpr std::array ROWS{
		// Mercer, in Irkngthand: TG08BEncounterTrigger01Script takes the controls and sets 35 at whatever stage the quest is;
		// the line that sets 40 is said at stage 37 only
		Row{ .quest = "TG08B", .take = 35, .give = 40, .trigger = 0x00046DB7 },
		// Maro's bridge: pDB09BridgeTriggerScript takes them and starts a scene of the quest,
		// whose end gives them back and sets 70: it gets time to end
		Row{ .quest = "DB09", .give = 70, .trigger = 0x000642B1, .wait = std::chrono::seconds{ 90 } },
		// the peace council, in High Hrothgar's hall: 52 starts the scene that sets 60
		Row{ .quest = "MQ302", .take = 60, .give = 300, .hall = 0x00087764 },
		// Odahviing: 40 starts the scene that sets 55
		Row{ .quest = "MQ303", .take = 50, .give = 100 },
		Row{ .quest = "MQ303", .take = 55, .give = 100 },
		// a dragon tamed by the scene that sets 330
		Row{ .quest = "DLC2MQ06", .take = 330, .give = 335, .all = false },
		// "A Dying Wish", shared by a build before OWN_QUESTS named it: a save made with the controls gone
		Row{ .quest = "ccKRTSSE001_zQuest", .take = 7, .give = 40 },
	};

	// A row's quest as this game has it now.
	struct Here
	{
		bool running = false;
		bool taken = false;      // its taking stage is done (never for a trigger alone)
		bool given = false;      // its giving stage is done
		bool atTrigger = false;  // our player is by its trigger
		bool inHall = true;      // our player is in its hall (true when it has none, or the cell is not known)
	};

	// Our player now.
	struct Player
	{
		bool canMove = true;  // the movement controls are on (ControlMap)
		bool busy = false;    // dead or down, in a kill move, driven by the game, in a scene of another quest, a talk or the race menu
	};

	// A look that comes later than this after the last one counts this much: a load, a stall.
	inline constexpr auto LONGEST_LOOK = std::chrono::seconds{ 2 };

	enum class Why : std::uint8_t
	{
		kGivenAlready,  // the stage that gives them back is done, and they are off all the same
		kNotThere,      // taken by a scene our player is not at
	};
	struct Back
	{
		std::size_t row = 0;
		Why         why = Why::kGivenAlready;
	};

	// A row's quest holds the controls rightly: it has taken them, will still give them back, and our player is at it.
	[[nodiscard]] constexpr bool Holds(const Row&, const Here& a_here)
	{
		return a_here.running && a_here.taken && !a_here.given && a_here.inHall;
	}

	class Watch
	{
	public:
		using Heres = std::array<Here, ROWS.size()>;

		// A look at the game (about once a second, never while it is paused). What to give back, if anything.
		std::optional<Back> Look(const Player& a_player, const Heres& a_heres, Clock::time_point a_now)
		{
			const auto step = last ? std::min<Clock::duration>(a_now - *last, LONGEST_LOOK) : Clock::duration{ 0 };
			last = a_now;
			// A giving stage done just now may yet give them back, or something may take them again right after it (Mercer's
			// trigger takes them a second before stage 35 does): the wait begins again, whatever the order was.
			bool again = a_player.canMove || a_player.busy;
			for (std::size_t k = 0; k < ROWS.size(); ++k) {
				again = (a_heres[k].given && !given[k]) || again;
				again = Holds(ROWS[k], a_heres[k]) || again;
				given[k] = a_heres[k].given;
			}
			if (again) {
				off = Clock::duration{ 0 };
				return std::nullopt;
			}
			off += step;
			for (std::size_t k = 0; k < ROWS.size(); ++k) {
				const auto& row = ROWS[k];
				const auto& here = a_heres[k];
				if (off < row.wait) {
					continue;
				}
				const bool byIt = row.trigger != 0 ? here.atTrigger : here.running && here.taken;
				if (here.given && byIt) {
					off = Clock::duration{ 0 };
					return Back{ k, Why::kGivenAlready };
				}
				if (here.running && here.taken && !here.given && !here.inHall) {
					off = Clock::duration{ 0 };
					return Back{ k, Why::kNotThere };
				}
			}
			return std::nullopt;
		}

		void Forget() { *this = {}; }

		[[nodiscard]] Clock::duration Off() const { return off; }

	private:
		std::optional<Clock::time_point> last;
		Clock::duration                  off{};
		std::array<bool, ROWS.size()>    given{};  // as of the last look
	};
}
