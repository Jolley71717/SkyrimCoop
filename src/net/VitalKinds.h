#pragma once

#include "Protocol.h"

// The kinds of message a session can't go on without: when the reading of one fails, nothing more is read and the session ends. Any
// other is left out (GameThread::Message). No game here: tests/TickTests.cpp.
namespace VitalKinds
{
	// Nothing after these can be read right: the welcome, which plugins the session's form ids are of, and the way into its world from
	// our own opening.
	[[nodiscard]] constexpr bool Opens(Protocol::MessageType a_type)
	{
		using MT = Protocol::MessageType;
		return a_type == MT::kWelcome || a_type == MT::kPluginTable || a_type == MT::kApart;
	}

	// These say what is in the world, or whose it is, and are not said again while the session goes on: with one left out this world and
	// its save would differ from the session's for good. Joined again, what could not be read is told or asked for anew. That is not so of
	// a single move or item that was read and could not be made: it is counted as made, said in the log and left out, and the others of
	// its message are made (EachRules::Each).
	[[nodiscard]] constexpr bool Keeps(Protocol::MessageType a_type)
	{
		using MT = Protocol::MessageType;
		switch (a_type) {
		case MT::kRemoteLoot:  // numbered: the next one counts those before it as made
		case MT::kLootCaughtUp:
		case MT::kLootAnswer:
		case MT::kDropPlaced:  // an item is taken out of one world as it comes into another
		case MT::kDropGone:
		case MT::kDropList:
		case MT::kDropBook:
		case MT::kDropsSaved:
		case MT::kDropsLent:
		case MT::kDropYours:
		case MT::kRemoteAltars:  // with what is handed back to our player
		case MT::kQuestReset:    // the host's other world: what was said of the one before must not go into it
		case MT::kHostWorld:
		case MT::kSideRows:  // what stays each player's own: with one left out a friend's stages would go into quests kept apart, and the save
		case MT::kSides:
		case MT::kQuestRules:
		case MT::kQuestPlan:
			return true;
		default:
			return false;
		}
	}

	[[nodiscard]] constexpr bool Vital(Protocol::MessageType a_type) { return Opens(a_type) || Keeps(a_type); }
}
