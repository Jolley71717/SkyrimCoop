#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// What the scripts here hear of an NPC's fight, and which game's scripts lead a boss: the game's side (docs/DESIGN.md, "Fights
// the scripts follow"; the rules are src/game/FightRules.h).
namespace Fights
{
	// At kDataLoaded: hooks the script machine's part of the engine's word of a fight. The log says why when it does not go in:
	// the scripts then hear what the engine says, as before.
	void Install();
	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, after NpcSync's: the fights whose NPC turned out to be ours are told.
	void Frame();
	// The session ended: whoever waits and stands here is told, for there is no other game to lead it. The others are as they come.
	void Clear();
	// Once a tick with no session: whoever still waits is told as it stands here.
	void Alone();
	// Who still waits, in the save: the engine says a fight's beginning once.
	inline constexpr std::uint32_t COSAVE_FIGHTS = 0x57464B53;  // "SKFW"
	inline constexpr std::uint32_t COSAVE_FIGHTS_VERSION = 1;
	void WriteCoSave(SKSE::SerializationInterface* a_intf);
	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length);
	// A load or a new game took the world: nobody of it fights any more.
	void ForgetWorld();

	// Whether a script of a quest leads a_actor through its fights (FightRules::Leads), or moves it about as it leads another.
	// Main thread.
	[[nodiscard]] bool Led(RE::Actor* a_actor);
	// Whether it is such a one, and that script leads its fight in this game now. Main thread.
	[[nodiscard]] bool LeadsHere(RE::Actor* a_actor);
	// Whether a_actor is in a fight here its scripts have not heard of, as the other body of a boss too. Any thread.
	[[nodiscard]] bool Owed(RE::FormID a_id);

	// Developer channel `fights`: hooked=, asPlayer= (told as a fight with the player that began on a friend), lastAsPlayer= whose, held= (begun for a boss,
	// waiting for its runner), told= (let through after), puton= (a leading script put on
	// the body its boss was left in), waiting= now, last= whose, and lastTarget=. `fights <form id>`: led=, the
	// quest whose script leads or moves that actor (0: none), and whether its fight waits or was told.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
