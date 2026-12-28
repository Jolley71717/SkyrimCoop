#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// When our player's controls are given back because a quest that took them never will (docs/DESIGN.md, "Quests", "Controls a
// quest never gives back"): the rules only, ControlsBack.cpp reads and changes the game.
//
// Some quests take the player's movement by one stage or trigger and give it back by a later stage. In a session that later stage
// may be done here before our player walks into the trigger or their own copy of the scene reaches the taking stage: a stage
// done once does nothing when it is set again (+3E19B0), so nothing gives the controls back any more.
namespace ControlsRule
{
	using Clock = std::chrono::steady_clock;

	// Where a script leaves our player standing without controls, when no trigger box can be asked for it: one that deletes itself
	// as it takes them, or a move to another place.
	struct Spot
	{
		std::uint32_t space = 0;   // the cell, or the world out of doors (Skyrim.esm); 0: none
		float         x = 0.0f;
		float         y = 0.0f;
		float         z = 0.0f;
		float         reach = 0.0f;
	};

	// A quest that takes the player's movement and gives it back by another stage.
	struct Row
	{
		std::string_view     quest;            // its editor ID
		std::uint16_t        take = 0;         // the stage that takes the controls (0: the trigger alone, no stage)
		std::uint16_t        give = 0;         // the stage that gives them back
		std::uint32_t        trigger = 0;      // the trigger box (Skyrim.esm) that takes them, whatever the quest's stage; 0: none
		std::uint32_t        hall = 0;         // the cell (Skyrim.esm) its scene plays in, all of it; 0: not known
		bool                 all = true;       // what its giving stage gives: everything, or movement and activating alone
		std::chrono::seconds wait{ 30 };       // how long the controls are off, of play (no pause, no load), before anything is done
		bool                 saving = false;   // its taking stage also takes saving and waiting (SetInChargen), and its giving one gives them
		bool                 loadOnly = false; // only for a save made without the controls; its quest may have stopped since
		bool                 rides = false;    // our player sits on or in what carries them between its two stages
		std::uint16_t        past = 0;         // the quest at this stage or a higher one went past its giving stage; 0: not told so
		Spot                 spot{};           // instead of a trigger box
		bool                 quiet = false;    // its giving stage done, a scene of it that still plays here may give them back, while it goes on
		bool                 whileRuns = false;  // its spot takes them only while the quest runs
		std::uint16_t        disarms = 0;      // ... or before this stage; once the quest is past (Row::past) again. 0: at any stage

		// Taken by a place our player is in, whatever the quest's stage.
		[[nodiscard]] constexpr bool ByPlace() const { return trigger != 0 || spot.space != 0; }
	};
	inline constexpr std::array ROWS{
		// Mercer, in Irkngthand: TG08BEncounterTrigger01Script takes the controls and sets 35 at whatever stage the quest is;
		// the line that sets 40 is said at stage 37 only. A player who comes in by the door stands in the box
		Row{ .quest = "TG08B", .take = 35, .give = 40, .trigger = 0x00046DB7, .saving = true },
		// Maro's bridge: pDB09BridgeTriggerScript takes them and starts a scene of the quest,
		// whose end gives them back and sets 70: it gets time to end
		Row{ .quest = "DB09", .give = 70, .trigger = 0x000642B1, .wait = std::chrono::seconds{ 90 } },
		// the peace council, in High Hrothgar's hall: 52 starts the scene that sets 60
		Row{ .quest = "MQ302", .take = 60, .give = 300, .hall = 0x00087764 },
		// Odahviing: 40 starts the scene that sets 55, brings its rider away at 60, and waits for the landing's trigger, which sets 100
		Row{ .quest = "MQ303", .take = 50, .give = 100, .rides = true },
		Row{ .quest = "MQ303", .take = 55, .give = 100, .rides = true },
		// the Nightingales' oath: 55 starts the scene that sets 57. The Skaal's rite: 320, and its scene's end 330
		Row{ .quest = "TG08A", .take = 55, .give = 57 },
		Row{ .quest = "DLC2MQ05", .take = 320, .give = 330 },
		// a dragon tamed by the scene that sets 330 as its rider mounts, and 335 seconds after they sit on it
		Row{ .quest = "DLC2MQ06", .take = 330, .give = 335, .all = false, .rides = true },
		// "A Dying Wish", shared by a build before OWN_QUESTS named it: a save made with the controls gone. Its 7 and 40 stay done
		// while the quest runs on, so in play they say nothing of who took the controls (the Elder Scroll's vision, MQ206 20). No
		// scene is between them: its 7 sets 40 itself, six seconds later
		Row{ .quest = "ccKRTSSE001_zQuest", .take = 7, .give = 40, .loadOnly = true },
		// the carriage to the embassy, and Nelacar's spell: the stage that gives them back also takes all our player carries and
		// shuts them in the embassy (MQ201 100), or puts them into Azura's Star (DA01 85). For a friend far away it is not made
		// here (QuestRules::ENDINGS), and the friend's later stages go on: the controls alone come back then. While the quest
		// is not past it our player's own scene is on, and sets it itself
		Row{ .quest = "MQ201", .take = 95, .give = 100, .wait = std::chrono::seconds{ 60 }, .rides = true, .past = 102 },
		Row{ .quest = "DA01", .take = 75, .give = 85, .wait = std::chrono::seconds{ 60 }, .past = 80 },
		// the Companions' ceremony, in the yard behind their hall: C02CeremonyTriggerScript (the box 000734BE, which deletes itself) takes
		// them while the quest runs, whatever its stage; the end of the ceremony's scene gives them back and sets 20. A friend may have
		// been through it, and the quest runs on to 200, which stops that scene and gives nothing back
		Row{ .quest = "C02", .give = 20, .spot = { .space = 0x0001A26F, .x = 29536.0f, .y = -4080.0f, .z = -2624.0f, .reach = 400.0f }, .quiet = true, .whileRuns = true },
		// Astrid's shack: pDBEntranceQuestScript brings a sleeper there without controls until DB02 30, and only the talk she begins
		// gives them back. She begins it before DB02 10 alone, which that talk sets: not when a friend had it, nor dead (220)
		Row{ .quest = "DB02", .give = 10, .past = 220, .spot = { .space = 0x00050F1E, .x = 1764.0f, .y = 1049.0f, .z = 7519.0f, .reach = 2000.0f }, .disarms = 30 },
	};

	// A row's quest as this game has it now.
	struct Here
	{
		bool running = false;
		bool taken = false;      // its taking stage is done (never for a trigger alone)
		bool given = false;      // its giving stage is done
		bool past = false;       // the quest went past its giving stage (Row::past), done or not
		bool atTrigger = false;  // our player is by its trigger, or in its spot
		bool inHall = true;      // our player is in its hall (true when it has none, or the cell is not known)
		bool scene = false;      // a scene of the quest plays here
		std::uint16_t current = 0;  // the quest's stage
		std::uint32_t phase = 0;    // how far that scene is
	};

	// Our player now.
	struct Player
	{
		bool canMove = true;  // the movement controls are on (ControlMap)
		bool busy = false;    // dead or down, in a kill move, in a scene of another quest, a talk or the race menu
		bool moved = false;   // the game moves them itself, or fades the screen (a load is no look at all)
		bool seated = false;  // on a mount, or in a seat
	};

	// A taking stage read done this long before the controls are read off is what took them: a stage's script runs a moment after it.
	inline constexpr auto JUST_TAKEN = std::chrono::seconds{ 3 };
	// So often a row's controls are given back with no lasting effect (on for LASTING) before it is left alone.
	inline constexpr std::uint32_t MOST_TRIES = 2;
	inline constexpr auto          LASTING = std::chrono::seconds{ 30 };
	// A quest holds our player only while something in our own game can still bring the stage that gives the controls back: for
	// every row that is a scene of the quest (or a script that takes seconds). It is over, whatever ended it (the player who began
	// it died, loaded or left the session), once no scene of the quest has played here for SCENE_OVER, or one plays on and on with
	// no new stage for SCENE_STUCK: all of it play in which our player can neither move nor is asked anything. No row is without
	// this end: a quest that never gives the controls back would keep our player for good. A quest that has stopped is over at once.
	inline constexpr auto SCENE_OVER = std::chrono::seconds{ 90 };
	inline constexpr auto SCENE_STUCK = std::chrono::minutes{ 10 };
	// Moved by the game, or seated for a quest that carries them, our player is under way, a scene playing or not: nothing is over
	// then. That too ends after so long, or a ride that never comes to its end would be one without an end again.
	inline constexpr auto WAY_STUCK = SCENE_STUCK;
	// A look that comes later than this after the last one counts this much: a load, a stall.
	inline constexpr auto LONGEST_LOOK = std::chrono::seconds{ 2 };

	enum class Why : std::uint8_t
	{
		kGivenAlready,  // the stage that gives them back is done, and they are off all the same
		kNotThere,      // taken by a scene our player is not at
		kSceneOver,     // our player is at the scene, and nothing of it goes on any more
		kPassed,        // the stage that gives them back was left out here, and the quest went past it
		kGivenUp,       // given back MOST_TRIES times for nothing: said once, then left alone
	};
	struct Back
	{
		std::size_t row = 0;
		Why         why = Why::kGivenAlready;
	};

	// A row's quest may hold the controls rightly: it has taken them, may still give them back, and our player is at it. A trigger
	// that sets no stage as it takes them is known by our player being there.
	[[nodiscard]] constexpr bool Holds(const Row& a_row, const Here& a_here)
	{
		const bool taken = a_here.taken || (a_row.take == 0 && a_here.atTrigger);
		return a_here.running && taken && !a_here.given && !a_here.past && a_here.inHall;
	}

	// Whether what is at a row's spot can take them now. Long after its quest nothing there does: somebody else's loss of them in the
	// yard or the shack is not ours to end.
	[[nodiscard]] constexpr bool SpotTakes(const Row& a_row, const Here& a_here)
	{
		return (!a_row.whileRuns || a_here.running) && (a_row.disarms == 0 || a_here.current < a_row.disarms || a_here.past);
	}

	class Watch
	{
	public:
		using Heres = std::array<Here, ROWS.size()>;

		// A look at the game (about once a second, never while it is paused). What to give back, if anything.
		std::optional<Back> Look(const Player& a_player, const Heres& a_heres, Clock::time_point a_now)
		{
			const bool first = !last;
			const bool wentOff = !a_player.canMove && !first && couldMove;
			couldMove = a_player.canMove;
			const auto step = last ? std::min<Clock::duration>(a_now - *last, LONGEST_LOOK) : Clock::duration{ 0 };
			last = a_now;
			dark = a_player.canMove || wentOff ? Clock::duration{ 0 } : dark + step;
			sinceLoad = !a_player.canMove && (first || sinceLoad);
			on = a_player.canMove ? on + step : Clock::duration{ 0 };
			if (on >= LASTING) {
				tries.fill(0);
			}
			// A giving stage done just now may yet give them back, or something may take them again right after it (Mercer's
			// trigger takes them a second before stage 35 does): the wait begins again, whatever the order was.
			way = !a_player.canMove && a_player.moved ? way + step : Clock::duration{ 0 };
			const bool moved = a_player.moved && way < WAY_STUCK;
			bool again = a_player.canMove || a_player.busy || moved;
			for (std::size_t k = 0; k < ROWS.size(); ++k) {
				const auto& here = a_heres[k];
				again = (here.given && !given[k]) || again;
				const bool holds = Holds(ROWS[k], here);
				const bool waits = holds && !a_player.canMove && !a_player.busy;
				if (!waits || here.current != stage[k]) {
					still[k] = silent[k] = Clock::duration{ 0 };
				} else {
					still[k] += step;
					silent[k] = here.scene || moved || (ROWS[k].rides && a_player.seated) ? Clock::duration{ 0 } : silent[k] + step;
				}
				stage[k] = here.current;
				hangs[k] = here.scene && here.phase == phase[k] && !a_player.canMove ? hangs[k] + step : Clock::duration{ 0 };
				phase[k] = here.phase;
				over[k] = waits && (silent[k] >= SCENE_OVER || still[k] >= SCENE_STUCK);
				again = (holds && !over[k]) || again;
				given[k] = here.given;
				if (here.taken && !std::exchange(taken[k], here.taken) && !first) {
					takenAt[k] = a_now;
				}
				// a stage done long ago says nothing of who took the controls now
				tookThem[k] = !a_player.canMove && (tookThem[k] || (takenAt[k] && a_now - *takenAt[k] <= JUST_TAKEN) || (wentOff && ROWS[k].take == 0 && here.atTrigger && SpotTakes(ROWS[k], here)) ||
					// a script that takes them and only then moves our player to its spot, a load in between
					(ROWS[k].spot.space != 0 && here.atTrigger && !sinceLoad && dark <= JUST_TAKEN && SpotTakes(ROWS[k], here)));
			}
			if (again) {
				off = Clock::duration{ 0 };
				return std::nullopt;
			}
			off += step;
			for (std::size_t k = 0; k < ROWS.size(); ++k) {
				const auto& row = ROWS[k];
				if (off < row.wait || tries[k] > MOST_TRIES) {
					continue;
				}
				if (const auto why = Match(k, a_heres[k])) {
					off = Clock::duration{ 0 };
					return Back{ k, ++tries[k] > MOST_TRIES ? Why::kGivenUp : *why };
				}
			}
			return std::nullopt;
		}

		void Forget() { *this = {}; }

		// For the save: the quests that took the controls that are off now, each by its name (a row's place changes from version to
		// version) behind the name's length. Empty when none did. After a load of that save they are what took them, as before it: the
		// stages alone can't tell a quest that stopped meanwhile from one finished long ago. The wait begins anew with the load.
		[[nodiscard]] std::vector<std::uint8_t> Save() const
		{
			std::vector<std::uint8_t> out;
			for (std::size_t k = 0; k < ROWS.size(); ++k) {
				if (tookThem[k]) {
					out.push_back(static_cast<std::uint8_t>(ROWS[k].quest.size()));
					out.insert(out.end(), ROWS[k].quest.begin(), ROWS[k].quest.end());
				}
			}
			return out;
		}
		// Before the first look at the loaded world, which drops them should the controls be on there. A name this version does not
		// know is passed over. False: the record is cut off, and nothing of it is taken.
		bool Load(std::span<const std::uint8_t> a_bytes)
		{
			std::array<bool, ROWS.size()> found{};
			for (std::size_t at = 0; at < a_bytes.size();) {
				const std::size_t length = a_bytes[at++];
				if (length > a_bytes.size() - at) {
					return false;
				}
				const std::string name{ a_bytes.begin() + static_cast<std::ptrdiff_t>(at), a_bytes.begin() + static_cast<std::ptrdiff_t>(at + length) };
				at += length;
				for (std::size_t k = 0; k < ROWS.size(); ++k) {
					found[k] = found[k] || ROWS[k].quest == name;
				}
			}
			tookThem = found;
			return true;
		}

		[[nodiscard]] Clock::duration Off() const { return off; }

	private:
		// Whether a row's quest took the controls that are off now, and why it will not give them back.
		[[nodiscard]] std::optional<Why> Match(std::size_t a_row, const Here& a_here) const
		{
			const auto& row = ROWS[a_row];
			// Its quest took them and has stopped since, or was finished by a friend: nothing of it can come any more. A loaded save's
			// is most often over for long, and rightly: only one that never came to its giving stage says something, and later.
			if (!a_here.running && !row.loadOnly) {
				if (tookThem[a_row]) {
					// one that never began: what comes at the spot begins it (Astrid's talk), so it has the time a scene has
					if (row.spot.space != 0 && a_here.atTrigger && a_here.current == 0 && !a_here.given && !a_here.past && off < SCENE_OVER + row.wait) {
						return std::nullopt;
					}
					return a_here.given ? Why::kGivenAlready : a_here.past ? Why::kPassed : Why::kSceneOver;
				}
				if (sinceLoad && a_here.taken && row.take != 0 && !a_here.given && !a_here.past && off >= SCENE_OVER + row.wait) {
					return Why::kSceneOver;
				}
			}
			// It took them, nothing of it goes on here, and the stage that gives them back never came. A row for a loaded save says
			// nothing in play.
			if (over[a_row] && (sinceLoad || (tookThem[a_row] && !row.loadOnly))) {
				return Why::kSceneOver;
			}
			if (row.ByPlace()) {
				if (!a_here.atTrigger || (row.quiet && a_here.scene && hangs[a_row] < SCENE_OVER) || (row.spot.space != 0 && !tookThem[a_row] && !sinceLoad)) {
					return std::nullopt;
				}
				return a_here.given ? std::optional{ Why::kGivenAlready } : a_here.past ? std::optional{ Why::kPassed } : std::nullopt;
			}
			if (row.loadOnly) {
				return a_here.given && a_here.taken && sinceLoad ? std::optional{ Why::kGivenAlready } : std::nullopt;
			}
			// A loaded save's says nothing once its quest has ended: it may be long over.
			if (a_here.taken && !a_here.given && a_here.past && (tookThem[a_row] || sinceLoad) && a_here.running) {
				return Why::kPassed;
			}
			if (!a_here.running || !a_here.taken || !(tookThem[a_row] || sinceLoad)) {
				return std::nullopt;
			}
			return a_here.given ? std::optional{ Why::kGivenAlready } : !a_here.inHall ? std::optional{ Why::kNotThere } : std::nullopt;
		}

		std::optional<Clock::time_point>                             last;
		Clock::duration                                              off{};
		Clock::duration                                              on{};
		Clock::duration                                              dark{};             // off, whatever has our player
		Clock::duration                                              way{};              // moved by the game
		bool                                                         couldMove = false;  // as of the last look
		bool                                                         sinceLoad = false;  // off at the first look, and ever since
		std::array<bool, ROWS.size()>                                given{};            // as of the last look
		std::array<bool, ROWS.size()>                                taken{};
		std::array<std::optional<Clock::time_point>, ROWS.size()>    takenAt{};          // seen to become done, in this world
		std::array<bool, ROWS.size()>                                tookThem{};         // by that stage, this time
		std::array<std::uint32_t, ROWS.size()>                       tries{};
		std::array<std::uint16_t, ROWS.size()>                       stage{};            // as of the last look
		std::array<Clock::duration, ROWS.size()>                     still{};            // held with no new stage
		std::array<Clock::duration, ROWS.size()>                     silent{};           // ... and with no scene of it playing
		std::array<bool, ROWS.size()>                                over{};
		std::array<std::uint32_t, ROWS.size()>                       phase{};            // of its scene, as of the last look
		std::array<Clock::duration, ROWS.size()>                     hangs{};            // that scene has not gone on while they are off
	};

	// The game's own files. What the game sells beside them (its club's) is a plugin like any mod's.
	[[nodiscard]] constexpr bool GamesOwn(std::string_view a_file)
	{
		const auto same = [&](std::string_view a_name) {
			return std::ranges::equal(a_file, a_name, [](char a_a, char a_b) { return (a_a >= 'A' && a_a <= 'Z' ? static_cast<char>(a_a + 32) : a_a) == a_b; });
		};
		return same("skyrim.esm") || same("update.esm") || same("dawnguard.esm") || same("hearthfires.esm") || same("dragonborn.esm");
	}

	// Whether our player can activate things, as the engine keeps it. Two places say no: the control map's bit, and the activate
	// handler's own switch (ActivateHandler::disabled). Game.DisablePlayerControls (+A23EE0) and the console's word (+358320) move only
	// the second (+7AE150); so do the werewolf's and the vampire lord's effect, off as the form begins (+5E7B80, +5C7AC0) and on again as it
	// ends (+5E7C60, +5C7BA0): that is the form's, and nothing to give back. These, a save's load (+7AF9B0) and a reset (+7AFCB0) and nobody else move it: a jail,
	// a seat, a mount, a workbench, a bleedout and our own holds leave it on.
	struct Acts
	{
		bool map = true;       // the control map's bit is on
		bool handler = true;   // the handler is not switched off
		bool werewolf = false; // our player has such an effect on them
		bool lord = false;
	};
	[[nodiscard]] constexpr bool CanAct(const Acts& a_now)
	{
		return a_now.map && (a_now.handler || a_now.werewolf || a_now.lord);
	}

	// Whether anything goes on in the scenes that play here. One that waits for somebody who never comes plays on for ever: a scene of the
	// Temple of Dibella does so in every world from its first minute (T01ExaltedProtocolScene), and it holds nobody. So one that has stood
	// in one phase for SCENE_OVER does not count until it moves on.
	class SceneClock
	{
	public:
		using Playing = std::map<std::uint32_t, std::uint32_t>;  // each scene that plays, and its phase

		// About once a second, never while the game is paused, whether the controls are off or not: how long one stood is known then.
		[[nodiscard]] bool GoesOn(const Playing& a_playing, Clock::time_point a_at)
		{
			const auto step = last ? std::min<Clock::duration>(a_at - *last, LONGEST_LOOK) : Clock::duration{ 0 };
			last = a_at;
			std::erase_if(scenes, [&](const auto& a_one) { return !a_playing.contains(a_one.first); });
			bool any = false;
			for (const auto& [scene, phase] : a_playing) {
				const auto [it, fresh] = scenes.try_emplace(scene, One{ phase });
				auto&      one = it->second;
				one.stood = fresh || one.phase != phase ? Clock::duration{ 0 } : one.stood + step;
				one.phase = phase;
				any = any || one.stood < SCENE_OVER;
			}
			return any;
		}
		// ... and whether one of these does, as of that look.
		[[nodiscard]] bool GoesOn(std::span<const std::uint32_t> a_of) const
		{
			return std::ranges::any_of(a_of, [&](std::uint32_t a_scene) {
				const auto it = scenes.find(a_scene);
				return it != scenes.end() && it->second.stood < SCENE_OVER;
			});
		}
		// Those that go on, for the log and the dev command.
		[[nodiscard]] std::vector<std::uint32_t> Going() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [scene, one] : scenes) {
				if (one.stood < SCENE_OVER) {
					out.push_back(scene);
				}
			}
			return out;
		}
		void Forget() { *this = {}; }

	private:
		struct One
		{
			std::uint32_t   phase = 0;
			Clock::duration stood{};
		};
		std::map<std::uint32_t, One>     scenes;
		std::optional<Clock::time_point> last;
	};

	// The net under the rows: controls off for long, held by nothing that can be seen, are given back. It names no quest, so it covers
	// one of the game's nobody thought of. Everything of the game's own that holds a player rightly shows: a talk or a down (busy), a
	// scene that goes on (SceneClock), a seat, a fade, the game walking them, a row that waits for its quest. Those that go on without our player (a
	// town's scenes) only make it slower.
	// Movement, and activating too: with that off nobody opens a door. Not fighting or sneaking alone: whole stretches of the game take
	// those from a player who walks about (the embassy's party, the Hall of Valor, the college's first lesson).
	// Another mod may hold our player on purpose (a pose, a captivity), and shows nothing. So only in a world that is or was in a
	// session; not where a script of a plugin that is not the game's own took them; and where they go again soon after they were given
	// back, or never came, whoever took them wants them: left alone until they have been on for LASTING, or a load. But a script of the
	// game's own that was seen to take them is no mod's hold: its next scene may hang too, so they are given once more after LONG. The game itself keeps no word
	// of who took them (Game.DisablePlayerControls, +A23EE0, clears bits of one number): only the script's call shows it (Keeps).
	class Net
	{
	public:
		static constexpr auto FREE = std::chrono::minutes{ 2 };   // no movement, and nothing to be seen that holds them
		static constexpr auto LONG = std::chrono::minutes{ 15 };  // something goes on; or they can walk, as in a dream that has the rest
		static constexpr auto LATE = std::chrono::seconds{ 60 };
		static constexpr auto ITS_SCRIPT = std::chrono::seconds{ 20 };  // 700's script waits 2 s and does more before it takes them
		static constexpr auto COMES = std::chrono::seconds{ 5 };  // the script engine takes the call a moment later

		enum class Do : std::uint8_t
		{
			kNothing,
			kGive,
			kLeave,  // left alone from here on: for the log, once
		};

		struct Now
		{
			bool canMove = true;
			bool canAct = true;   // activating
			bool busy = false;    // Player::busy, or in the opening
			bool held = false;    // moved, seated, a scene goes on anywhere here (SceneClock), or a row's quest holds them
			// In the Chantry's last hall DLC1_BF_DunTempleQST 700 takes all but movement, and only DLC1VQ07 135 gives it back. Where a
			// friend's 135 was made here before our own scene came to 700, nothing does. There what holds our player is known, so only
			// that is waited for: a scene that goes on elsewhere in the world is no word of it.
			bool takes = false;   // that 700 is done
			bool gives = false;   // that 135 is done
			bool there = false;   // moved, seated, or a scene of those two quests goes on
			bool shared = false;  // this world is in a session, or was in one
			bool foreign = false; // another plugin's script took them, just now or since
			bool games = false;   // a script was seen to take them, and none of another plugin's
		};

		// About once a second, never while the game is paused.
		Do Look(const Now& a_now, Clock::time_point a_at)
		{
			const auto step = last ? std::min<Clock::duration>(a_at - *last, LONGEST_LOOK) : Clock::duration{ 0 };
			const bool on = a_now.canMove && a_now.canAct;
			if (last && a_now.takes && !took) {
				tookAt = a_at;
			}
			took = a_now.takes;
			if (last && !on && !off && tookAt && a_at - *tookAt <= ITS_SCRIPT) {
				late = true;
			}
			late = late && !on;
			last = a_at;
			off = !on;
			lasts = on ? lasts + step : Clock::duration{ 0 };
			if (lasts >= LASTING) {
				gave = came = left = theirs = false;
			}
			if (on && !a_now.foreign && theirs) {
				left = theirs = false;  // that plugin gave them back: what takes them next is another matter
			}
			came = came || (gave && on);
			if (on || a_now.busy) {
				since = alone = aloneThere = {};
				return Do::kNothing;
			}
			if (a_now.foreign && !theirs) {  // in any world: it may join a session as it stands
				theirs = true;
				return std::exchange(left, true) ? Do::kNothing : Do::kLeave;
			}
			if (!a_now.shared || left) {
				return Do::kNothing;
			}
			sinceGave += step;
			if (gave && !a_now.games && (came || sinceGave >= COMES)) {
				left = true;
				return Do::kLeave;
			}
			since += step;
			alone = a_now.held ? Clock::duration{ 0 } : alone + step;  // a script may wait between two scenes: that is no end of what holds them
			aloneThere = a_now.there ? Clock::duration{ 0 } : aloneThere + step;
			const bool soon = (late && a_now.gives && aloneThere >= LATE) || (!a_now.canMove && alone >= FREE);
			if ((gave || !soon) && since < LONG) {
				return Do::kNothing;
			}
			since = alone = aloneThere = sinceGave = {};
			gave = true;
			came = false;
			return Do::kGive;
		}
		// For the save: left to another plugin, and off still. As it is loaded it stays so. What was left for its going again is not
		// saved: a load begins anew, so nobody is stuck in a save for good.
		[[nodiscard]] bool Left() const { return theirs && off; }
		void               Loaded(bool a_left) { left = theirs = a_left; }
		// A row gave them back: this one begins anew.
		void Given() { since = alone = aloneThere = {}; }
		void Forget() { *this = {}; }

	private:
		std::optional<Clock::time_point> last;
		std::optional<Clock::time_point> tookAt;
		Clock::duration                  since{};
		Clock::duration                  alone{};  // ... with nothing to be seen that holds them
		Clock::duration                  aloneThere{};  // ... with nothing of the Chantry's last hall that does
		Clock::duration                  lasts{};
		Clock::duration                  sinceGave{};
		bool                             gave = false;  // and not on for LASTING since
		bool                             came = false;  // they were on after that
		bool                             left = false;
		bool                             theirs = false;  // ... to another plugin
		bool                             off = false;
		bool                             took = false;
		bool                             late = false;
	};
}
