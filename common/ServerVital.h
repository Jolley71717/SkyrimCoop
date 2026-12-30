#pragma once

#include "Protocol.h"

// What the session server can't go on without (common/Server.cpp guards each message and each timed step by itself; the games'
// own list is src/net/VitalKinds.h). Decided by what one done by half leaves in the server's books: tests/ServerGuardTests.cpp.
namespace ServerVital
{
	// A message of a player in the session that fails ends the session: the books or the games would differ for good, and nothing
	// says it again. Any other is left out.
	[[nodiscard]] constexpr bool Ends(Protocol::MessageType a_type)
	{
		using MT = Protocol::MessageType;
		switch (a_type) {
		case MT::kHello:  // once it is let in: until then only its own connection is refused
		case MT::kApart:
		case MT::kRoomStart:
		case MT::kLoot:  // numbered: the next one counts those before it as made
		case MT::kAskLoot:
		case MT::kHouses:
		case MT::kHouseChests:
		case MT::kHouseDefault:
		case MT::kClaimDrop:  // an item is taken out of one world as it comes into another
		case MT::kDropRecord:
		case MT::kAltars:
		case MT::kAskAltars:
		case MT::kQuestGifts:
		case MT::kQuests:
		case MT::kQuestWorld:
		case MT::kAskQuests:
		case MT::kQuestPlan:
		case MT::kQuestRules:
		case MT::kRules:
		case MT::kSideRows:
		case MT::kOwnSides:
		case MT::kSideAsk:
		case MT::kHostWorld:
		case MT::kHostForgot:
		case MT::kHostRefs:
		case MT::kHostTraps:
		case MT::kHostTriggers:
		case MT::kHostMarks:
		case MT::kQuestReset:
		case MT::kQuestResetSeen:
		case MT::kHostCommand:
		case MT::kJoinRule:
		case MT::kJoinAnswer:
			return true;
		default:
			return false;
		}
	}

	// One left out may have changed who runs an NPC with the games not told: all of them are told anew.
	[[nodiscard]] constexpr bool OwnersAgain(Protocol::MessageType a_type)
	{
		using MT = Protocol::MessageType;
		return a_type == MT::kNpcClaims || a_type == MT::kNpcMades || a_type == MT::kNpcUp || a_type == MT::kScene;
	}

	// What comes of a timed step that fails.
	enum class Step : std::uint8_t
	{
		kLeftOut,  // it goes on without, however often: also whatever someone not let in yet has a part in
		kLasting,  // left out; one that goes on failing ends the session (common/TickRules.h)
		kEnds,     // what it was to do is written down nowhere else: the session ends
	};
}
