#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Crime and bounty in a session, the game's side (docs/DESIGN.md, "Crime and bounty"; the rules are src/game/CrimeRules.h).
// - Eyes: the copies near our player are kept asking whether they see them, so a crime of theirs is seen by a copy as by
//   any NPC.
// - Concerned: which NPCs saw our player's crime, warn them, or are guards who are after them. NpcSync asks for those a
//   friend's game runs (ClaimWhy::kCrime): the witness then reports, and the guard arrests, in this game.
// - News: our player's bounty and jail said to the others, and theirs shown here as a notice. Nothing else follows.
//
// Main thread.
namespace Crime
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// Our player's blow on a friend's companion is no assault (friendly fire is off). After the trampoline's room is made.
	void Install();
	// Each tick in a session, after NpcSync's.
	void Frame(const SendFn& a_send);
	// Whether an NPC (its form here) concerns our player's crimes now.
	[[nodiscard]] bool Concerned(std::uint32_t a_id);
	// Whether an NPC that is hostile to our player is so for our player's own crime (CrimeRules::OursAlone), so it leaves
	// friends' stand-ins alone.
	[[nodiscard]] bool OursAlone(RE::Actor* a_npc);
	// It is not hostile to our player now: what it knew of their crimes is let go of.
	void Calm(RE::Actor* a_npc);
	// A friend's news (the server names them).
	void Heard(const Protocol::CrimeNews& a_msg);
	// The session ended.
	void Clear();
	// A load or a new game: the bounties are that world's, no news.
	void ForgetWorld();

	// Developer channel `crime`: our player's bounties by crime faction, the crimes the engine keeps, the sentence, the
	// NPCs that concern them, the news said and heard; `crime <hex id of an NPC>`: that one's reading; `crime assault
	// <hex id> [<attacker>]`: the engine's alarm for a blow on it, our player's or that one's. For the lanes.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
