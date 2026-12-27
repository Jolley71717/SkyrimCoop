#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Whom a script lets be hurt (docs/DESIGN.md; the rules: src/game/GuardRules.h, common/GuardBook.h). A script's SetGhost,
// SetInvulnerable or SetEssential on an NPC of a shared quest is said to the session (kNpcGuard), and the session's word made here.
namespace Guards
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// At kDataLoaded: the hook on the scripts' SetGhost. SetInvulnerable's and SetEssential's is NpcSync's, which calls Called.
	bool Install();
	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, main thread.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::NpcGuard& a_msg);
	void Clear();
	// A load or a new game begins.
	void ForgetWorld();
	// ... and our player is in that world (after QuestSync's). The host's game forgets the session's words: they were of the last one.
	void AfterLoad(bool a_worked);
	// The host is in another world (kQuestReset): the words so far were the last one's, and the server has forgotten them too.
	void HostReset();
	// Its cell brought an NPC back that the session had dead (NpcSync::NextLives): the words were of the last one.
	void NextLife(const Protocol::NpcKey& a_key);
	// A script just set it so (any thread). a_id: the NPC for kGhost, its base record for the others.
	void Called(Protocol::Guard a_guard, std::uint32_t a_id, bool a_on);

	// Developer channel `guards`: counts; `guards <form id>`: what that NPC has here.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
