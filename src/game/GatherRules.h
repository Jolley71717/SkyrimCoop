#pragma once

#include "Protocol.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// The gathering points of a new game together (docs/DESIGN.md, "Start new with friends"), as data: where in its own
// opening each game waits for the others, and what tells it that its player got there. Every game plays its own opening
// (its quest, scenes and timers its own: setting another game's opening from outside soft-locks it, as the sister
// project learnt); at a gathering point it only holds a scene before one phase of it ends, until the server says every
// player of the run got there (common/RoomBook.h). The scene's actions and timers run on while it is held: only the
// step to its next phase waits (BGSScene::Update, +3A7970 ID 24126, calls the phase's end check +3ADE60 ID 24305 and
// moves on when it says the phase is over; NewGame.cpp answers "not over yet" for a held phase).
//
// A point names its quest and scene by plugin and form id (a scene keeps no editor id in the running game), the phase to
// hold before its end, what our player's arrival is, and the vehicles riders are seated in there (quest aliases), so
// another opening (an alternate start mod) is a row more, not code. Forms are numbered as in their plugin's own file. No
// game here: tests/RoomTests.cpp.
namespace GatherRules
{
	enum class Arrival : std::uint8_t
	{
		kStageDone,   // the quest's stage is done
		kMenuClosed,  // the quest's stage is done, and the menu opened since then has closed again
	};

	struct Point
	{
		std::uint8_t     id = 0;  // the number on the wire (from 1)
		std::string_view name;    // for the log and the developer channel
		std::string_view plugin;
		std::uint32_t    quest = 0;  // in the plugin's numbering
		std::string_view questEditorId;
		std::uint32_t    scene = 0;
		std::string_view sceneEditorId;
		std::uint32_t    holdPhase = 0;  // the phase whose end waits (its index in the scene, from 0)
		Arrival          arrival = Arrival::kStageDone;
		std::uint16_t    stage = 0;
		std::string_view menu;  // kMenuClosed: the menu's name as the game's UI has it
		std::uint16_t    waitSeconds = 0;  // after the first arrival, the most the point waits (0: until everyone is there)
		// Riders here are seated in these vehicles, in this order (quest alias names; none: no seating). Our player's own
		// vehicle is among them; friends' stand-ins fill the free seats (SeatRules.h).
		std::array<std::string_view, 4> vehicles{};
		std::uint16_t                   leaveStage = 0;  // the quest's stage after which the riders are let off again (0: none)
		std::uint32_t                   seatIdle = 0;    // the idle a seated stand-in plays (0: none), in the plugin's numbering
	};

	// Helgen's opening (Skyrim.esm, quest MQ101 0003372B), read from the game's data:
	// 1. The cart. Stage 12's fragment (set by MQ101QuestScript once the starting cell loaded) seats everyone with
	//    SetVehicle (Actor.SetVehicle, +A02D50 ID 54764 -> Actor::SetVehicle +6ABC00 ID 37903): Cart2 holds the driver,
	//    Ralof, Lokir, Ulfric and the player; Cart1 the driver and four Stormcloaks. Scene MQ101Scene1 (000BECD4) sets
	//    stage 15 at the end of its phase 2, and stage 15 starts the horses: holding phase 2's end keeps the carts at
	//    their start until everyone sits in one. Stage 54 lets the player's cart's riders off at Helgen.
	// 2. Making a character. Scene MQ101Scene4 (000CD68E) sets stage 75 at the end of phase 15 (Game.ShowRaceMenu: the
	//    race menu opens), and stage 80 ("player taken into line") at the end of phase 22: holding phase 22's end keeps
	//    each game at the gate until every player closed their race menu. Faces reach the others by the face sync as each
	//    player finishes; nothing here waits for them.
	inline constexpr std::array<Point, 2> OPENING{ {
		{ .id = 1,
			.name = "cart",
			.plugin = "Skyrim.esm",
			.quest = 0x03372B,
			.questEditorId = "MQ101",
			.scene = 0x0BECD4,
			.sceneEditorId = "MQ101Scene1",
			.holdPhase = 2,
			.arrival = Arrival::kStageDone,
			.stage = 12,
			.waitSeconds = 180,
			.vehicles = { "Cart2", "Cart1" },
			.leaveStage = 54,
			.seatIdle = 0x0B8C4F },  // IdleCartPrisonerCIdle, the player's own
		{ .id = 2,
			.name = "character",
			.plugin = "Skyrim.esm",
			.quest = 0x03372B,
			.questEditorId = "MQ101",
			.scene = 0x0CD68E,
			.sceneEditorId = "MQ101Scene4",
			.holdPhase = 22,
			.arrival = Arrival::kMenuClosed,
			.stage = 75,
			.menu = "RaceSex Menu",
			.waitSeconds = 0 },  // a character takes as long as it takes; a player who leaves is no longer waited for
	} };

	[[nodiscard]] inline const Point* Find(std::uint8_t a_id)
	{
		for (const auto& point : OPENING) {
			if (point.id == a_id) {
				return &point;
			}
		}
		return nullptr;
	}

	// Watches one point's arrival from what the game shows each frame: the stage done, and the menu open.
	class ArrivalWatch
	{
	public:
		// True once our player got there (and from then on).
		bool Step(const Point& a_point, bool a_stageDone, bool a_menuOpen)
		{
			if (arrived) {
				return true;
			}
			if (!a_stageDone) {
				return false;
			}
			if (a_point.arrival == Arrival::kStageDone) {
				return arrived = true;
			}
			if (a_menuOpen) {
				menuSeen = true;
				return false;
			}
			return arrived = menuSeen;
		}

		[[nodiscard]] bool Arrived() const { return arrived; }
		[[nodiscard]] bool MenuSeen() const { return menuSeen; }

	private:
		bool menuSeen = false;
		bool arrived = false;
	};

	// A hold that waited this long for those not there says on the screen whom it waits for (once). The server lets it go
	// without them after RoomBook::GIVE_UP (300 s), or at once when the host picks "Go on without them".
	inline constexpr std::chrono::seconds NOTICE_AFTER{ 120 };

	// The players of a_members a held point still waits for: not there, and not let go without.
	[[nodiscard]] inline std::vector<std::uint32_t> Missing(const std::vector<std::uint32_t>& a_members, const std::vector<std::uint32_t>& a_arrived,
		const std::vector<std::uint32_t>& a_dropped)
	{
		std::vector<std::uint32_t> out;
		for (const auto id : a_members) {
			if (std::ranges::find(a_arrived, id) == a_arrived.end() && std::ranges::find(a_dropped, id) == a_dropped.end()) {
				out.push_back(id);
			}
		}
		return out;
	}

	// Whether a hold held a_held says whom it waits for.
	[[nodiscard]] constexpr bool SaysWaiting(std::chrono::seconds a_held, bool a_anyMissing)
	{
		return a_anyMissing && a_held >= NOTICE_AFTER;
	}

	// Whether the F1 menu offers "Go on without them": the host's alone, while our game is held at a point someone is
	// still missing from.
	[[nodiscard]] constexpr bool OffersGoOn(bool a_host, bool a_held, bool a_anyMissing)
	{
		return a_host && a_held && a_anyMissing;
	}

	// One game's run: which points are held, said and let go. A point holds its scene from the start of the run until the
	// server lets it go; nothing holds when no run is on (a game alone, or out of the session: Clear).
	class Run
	{
	public:
		void Start(std::uint32_t a_run)
		{
			*this = Run{};
			run = a_run;
		}
		void Clear() { *this = Run{}; }

		[[nodiscard]] bool On() const { return run != 0; }
		[[nodiscard]] std::uint32_t Number() const { return run; }

		// Whether the phase a_phase of the scene a_scene (its form id in this game) is held. a_sceneOf(point) gives a point's
		// scene's form id here (0: not in this game's data: never held).
		template <class SceneOf>
		[[nodiscard]] bool Holds(std::uint32_t a_scene, std::uint32_t a_phase, SceneOf&& a_sceneOf) const
		{
			if (!On() || a_scene == 0) {
				return false;
			}
			for (std::size_t i = 0; i < OPENING.size(); ++i) {
				const auto& point = OPENING[i];
				if (!released[i] && point.holdPhase == a_phase && a_sceneOf(point) == a_scene) {
					return true;
				}
			}
			return false;
		}

		// Our arrival at each point, as the game shows it; the arrivals to say now (each once).
		template <class Shows>
		std::vector<Protocol::GatherArrived> Step(Shows&& a_shows)
		{
			std::vector<Protocol::GatherArrived> out;
			if (!On()) {
				return out;
			}
			for (std::size_t i = 0; i < OPENING.size(); ++i) {
				const auto& point = OPENING[i];
				const auto [stageDone, menuOpen] = a_shows(point);
				if (watches[i].Step(point, stageDone, menuOpen) && !said[i]) {
					said[i] = true;
					out.push_back({ run, point.id, point.waitSeconds });
				}
			}
			return out;
		}

		// The server's word on a point (another run's is not ours).
		void Heard(const Protocol::GatherState& a_state)
		{
			if (a_state.run != run) {
				return;
			}
			for (std::size_t i = 0; i < OPENING.size(); ++i) {
				if (OPENING[i].id == a_state.point) {
					released[i] = released[i] || a_state.released;
					arrivedCount[i] = a_state.arrived.size();
					arrivedIds[i] = a_state.arrived;
					dropped = a_state.dropped;
				}
			}
		}

		[[nodiscard]] bool Arrived(std::uint8_t a_point) const { return At(a_point, watches).Arrived(); }
		[[nodiscard]] bool Released(std::uint8_t a_point) const { return At(a_point, released); }
		[[nodiscard]] std::size_t ArrivedCount(std::uint8_t a_point) const { return At(a_point, arrivedCount); }
		// Whether the server has a_player at a_point (their game got there), as its last word said.
		[[nodiscard]] bool PlayerArrived(std::uint8_t a_point, std::uint32_t a_player) const
		{
			const auto ids = At(a_point, arrivedIds);
			return std::ranges::find(ids, a_player) != ids.end();
		}
		// Whom a_point still waits for among a_members (Missing); the players let go without.
		[[nodiscard]] std::vector<std::uint32_t> MissingAt(std::uint8_t a_point, const std::vector<std::uint32_t>& a_members) const
		{
			return Missing(a_members, At(a_point, arrivedIds), dropped);
		}
		[[nodiscard]] const std::vector<std::uint32_t>& Dropped() const { return dropped; }
		// The point after a_point in the opening (0: none).
		[[nodiscard]] static std::uint8_t NextPoint(std::uint8_t a_point)
		{
			for (std::size_t i = 0; i + 1 < OPENING.size(); ++i) {
				if (OPENING[i].id == a_point) {
					return OPENING[i + 1].id;
				}
			}
			return 0;
		}

	private:
		template <class T>
		[[nodiscard]] static T At(std::uint8_t a_point, const std::array<T, OPENING.size()>& a_of)
		{
			for (std::size_t i = 0; i < OPENING.size(); ++i) {
				if (OPENING[i].id == a_point) {
					return a_of[i];
				}
			}
			return T{};
		}

		std::uint32_t                               run = 0;
		std::array<ArrivalWatch, OPENING.size()>    watches{};
		std::array<bool, OPENING.size()>            said{};
		std::array<bool, OPENING.size()>            released{};
		std::array<std::size_t, OPENING.size()>     arrivedCount{};
		std::array<std::vector<std::uint32_t>, OPENING.size()> arrivedIds{};
		std::vector<std::uint32_t>                  dropped;  // the run's players its points let go without
	};
}
