#pragma once

#include "Protocol.h"

// What the session server can't go on without (common/Server.cpp guards each message and each timed step by itself; the games'
// own list is src/net/VitalKinds.h). Decided by what one done by half leaves in the server's books: tests/ServerGuardTests.cpp.
namespace ServerVital
{
	// What comes of a message of a player in the session that fails. Whoever the others' word can be sent to has it by then, whoever
	// it failed for (the server's broadcast).
	enum class After : std::uint8_t
	{
		kNotTaken,   // no message the server takes
		kEnds,       // the session ends: the books or the games would differ for good, and nothing says it again
		kToldAgain,  // left out; what the books say of it goes to every game anew, for one may not have heard it (the server's tellAgain)
		kLeftOut,    // left out: of the moment, said again by itself, or nothing worse than one player seeing it late
	};

	// Every message the server takes, by name: a new one is put in its class here, or a test fails.
	[[nodiscard]] constexpr After Of(Protocol::MessageType a_type)
	{
		using MT = Protocol::MessageType;
		switch (a_type) {
		case MT::kHello:  // once it is let in: until then only its own connection is refused
		case MT::kAltars:
		case MT::kAskAltars:
		case MT::kHostWorld:
		case MT::kHostForgot:
		case MT::kHostRefs:
		case MT::kHostTraps:
		case MT::kHostTriggers:
		case MT::kHostMarks:
		case MT::kQuests:
		case MT::kQuestWorld:
		case MT::kQuestPlan:
		case MT::kQuestRules:
		case MT::kSideRows:
		case MT::kOwnSides:
		case MT::kSideAsk:
		case MT::kAskQuests:
		case MT::kQuestReset:
		case MT::kQuestResetSeen:
		case MT::kQuestRun:  // kept with the quests, and never said again
		case MT::kQuestGifts:
		case MT::kLoot:  // numbered: the next one counts those before it as made
		case MT::kHouses:
		case MT::kHouseChests:
		case MT::kHouseDefault:
		case MT::kAskLoot:
		case MT::kClaimDrop:  // an item is taken out of one world as it comes into another
		case MT::kDropRecord:
		case MT::kRoomStart:
		case MT::kApart:
		case MT::kRules:
		case MT::kHostCommand:
		case MT::kJoinRule:
		case MT::kJoinAnswer:
			return After::kEnds;
		case MT::kRefState:  // doors, pieces uses moved and puzzles, as one hears them that loads a save
		case MT::kActivate:  // the areas set off; the use itself is of the moment
		case MT::kUseEffects:
		case MT::kPieceChanges:
		case MT::kPuzzles:
		case MT::kPickups:  // what was taken and which traps are spent, as after a load
		case MT::kTraps:
		case MT::kMapMarkers:
		case MT::kRoomWord:
		case MT::kNpcClaims:  // who runs what
		case MT::kNpcMades:
		case MT::kNpcDeaths:
		case MT::kMyLevel:  // the level, the zones and rolls, and who is dead: the game that said it says it once
		case MT::kZoneLevels:
		case MT::kRolls:
		case MT::kObjectRests:  // where things and the dead lie
		case MT::kBodies:
		case MT::kNpcUp:
		case MT::kScene:  // its cast's runners alone; a game that plays it asks who leads
		case MT::kFollowers:  // whole lists, sent whole at every change as well
		case MT::kHorses:
		case MT::kHorseAsk:
		case MT::kDowned:  // or a stand-in would be left kneeling
			return After::kToldAgain;
		case MT::kPlayerState:  // the next one comes at once
		case MT::kPlayerLooks:  // owed until the others have it, as the face, the status and the like
		case MT::kAskPickups:
		case MT::kAskTriggers:
		case MT::kAskTraps:
		case MT::kAskRefStates:
		case MT::kFriendRun:
		case MT::kFriendRunAnswer:
		case MT::kQuestReward:  // never kept, and each who can be told gets it
		case MT::kClock:  // said again every few seconds
		case MT::kReportDrop:  // not answered, its game offers it again; the item is still its dropper's
		case MT::kDropsSaved:  // the taker's next save says all of them again
		case MT::kPlayerFace:
		case MT::kModLook:
		case MT::kPlayerStatus:
		case MT::kTrip:
		case MT::kName:
		case MT::kBring:
		case MT::kOpening:
		case MT::kPing:
		case MT::kPingWord:
		case MT::kWaypoint:
		case MT::kNpcStates:
		case MT::kNpcMadeAnswers:  // the server's own word: its handler does nothing
		case MT::kNpcActions:
		case MT::kNpcGear:
		case MT::kNpcHits:
		case MT::kNpcReactions:
		case MT::kSneakSelf:
		case MT::kSneakSeen:
		case MT::kNpcHitAnswers:
		case MT::kNpcHealths:  // said again with the next change
		case MT::kPlayerActions:
		case MT::kRides:  // one game may show it otherwise until the next change of it, as what becomes of an NPC (its race, its mind)
		case MT::kSits:
		case MT::kObjectHolds:
		case MT::kAskObjectRests:
		case MT::kShots:
		case MT::kNpcEffects:
		case MT::kMadeEffects:
		case MT::kNpcChanged:
		case MT::kNpcGuard:
		case MT::kNpcMinds:
		case MT::kDragonAttacks:
		case MT::kDragonWait:
		case MT::kDragonsUp:
		case MT::kLooks:
		case MT::kHover:
		case MT::kNpcRace:
		case MT::kAllies:
		case MT::kPlayerHits:
		case MT::kSkillShare:
		case MT::kHealsRestored:
		case MT::kSlowTimes:
		case MT::kPairs:
		case MT::kGroupDown:
		case MT::kHelpUp:
		case MT::kKnocks:
		case MT::kCrimeNews:
		case MT::kWeatherAsk:
		case MT::kRestAsk:
		case MT::kRestAnswer:
		case MT::kRestSelf:
		case MT::kRestDo:
		case MT::kTalk:
		case MT::kChat:
		case MT::kLine:
		case MT::kDuel:
		case MT::kBlowDamage:
		case MT::kHeartbeat:
			return After::kLeftOut;
		default:
			return After::kNotTaken;
		}
	}

	// What comes of a timed step that fails.
	enum class Step : std::uint8_t
	{
		kLeftOut,  // it goes on without, however often: also whatever someone not let in yet has a part in
		kLasting,  // the session's own: left out; one that goes on failing ends the session (common/TickRules.h)
		kEnds,     // what it was to do is written down nowhere else: the session ends
	};
}
