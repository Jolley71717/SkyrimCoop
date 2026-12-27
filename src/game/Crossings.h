#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// A quest that takes its player to a place no road leads to (docs/DESIGN.md, "A quest's crossing"; the rules, free of the game,
// are src/game/CrossingRules.h). QuestSync says when a friend's stage is made here, Keeps asks what the script's run for the
// world may do, and the menu has the row that takes our player there or home. In a session or not: the way home is there alone too.
//
// Main thread, but for what the script engine's threads ask (OurRun, MayMove, MovedOurs, SetStage): one lock, under which nothing
// of the game is called.
namespace Crossings
{
	// A stage of the session's word was just made here. a_reporter: the friend who set it now, 0 for the session's past.
	void Made(std::uint32_t a_quest, std::uint16_t a_stage, std::uint32_t a_reporter);

	// A friend was heard to set a stage, made here or not: the end of a ride, when it is one (CrossingRules::LANDINGS).
	void Heard(std::uint32_t a_quest, std::uint16_t a_stage, std::uint32_t a_reporter);
	// The mod is about to move our player there: where they stand now is their way home, when no other leads out, and their
	// followers stay behind.
	void BeforeMove(std::uint32_t a_cell, std::uint32_t a_world, float a_x, float a_y);

	// Whether a run that began with that function of the quest's script is ours for the world.
	[[nodiscard]] bool OurRun(std::uint32_t a_quest, std::string_view a_function);
	// Such a run would move a_who to a_to. False: not moved, or once their fight is over.
	[[nodiscard]] bool MayMove(RE::TESObjectREFR* a_who, RE::TESObjectREFR* a_to);
	// Another run is about to move our player, and then sets a stage: their own crossing by the quest, when it is one.
	void MovedOurs(std::uint32_t a_stack);
	void SetStage(std::uint32_t a_stack, std::uint32_t a_quest, std::uint16_t a_stage);

	// What the menu shows.
	struct Open
	{
		bool        go = false;     // our player may go there
		bool        leave = false;  // ... or home
		std::string place;
		std::string who;            // go: the friend who is there; empty: nobody, and our player's own quest goes on there
		bool        landing = false;  // go: the end of a ride, where no follower comes along
		bool        later = false;    // ... of a part of the story our player's own quest is far from
		bool        book = false;     // ... whose way home is the quest's own
	};
	[[nodiscard]] const Open& Now();
	// The menu's row: our player crosses once it has closed, or is told why not.
	void Cross();

	// Every tick, in a session or not.
	void Frame();
	void AfterLoad();

	// The co-save: what each such quest's functions have done here, and what our player needs to come home.
	inline constexpr std::uint32_t COSAVE_CROSSINGS = 0x52434B53;  // "SKCR"
	inline constexpr std::uint32_t COSAVE_CROSSINGS_VERSION = 2;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	void RevertCoSave();

	// Developer channel `crossings` (what is known of each, and what is open now), `crossings cross` (the menu's row).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
