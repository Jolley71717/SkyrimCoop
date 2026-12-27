#pragma once

#include <chrono>
#include <optional>

// A copy of a friend's spawn that our game put by with its cell (docs/DESIGN.md, "NPCs"). As our player travels far, the unload
// (+2DC620; SE +282280) takes every actor made at run time that is not persistent, whoever made it: its handle and its id go at
// once, and its change record stays. The cell's next load makes it again from that record under the same id. The engine gives no
// id out that a record holds (+1BDA30; SE +16D4D0), so while there is one, that id is our copy's and nobody else's.
namespace CopyBack
{
	enum class Went
	{
		kEnded,    // the game deleted it (a dead summon dissolved): it never comes back
		kWithCell  // put by: remembered (Retire::Lost), for it comes back
	};

	// What the game says of the id of a copy whose handle names nothing any more.
	struct Id
	{
		bool form = false;     // something is under it now
		bool deleted = false;  // ... which is deleted
		bool held = false;     // a form or a change record holds it: the engine gives it to nobody
	};

	[[nodiscard]] constexpr Went HowItWent(const Id& a_id)
	{
		return a_id.form ? (a_id.deleted ? Went::kEnded : Went::kWithCell) : a_id.held ? Went::kWithCell : Went::kEnded;
	}

	// Whether no new copy is placed yet for a spawn whose old one is made again already, in a cell the game is still loading: it is
	// taken up in a moment (WhatThen). a_since: how long it has been seen so (none: it is not). Not for long: the friend's NPC may
	// have gone on to our player, and the old copy's cell stay in memory without being attached.
	inline constexpr auto COMES_WITHIN = std::chrono::seconds(2);
	[[nodiscard]] constexpr bool Awaited(std::optional<std::chrono::steady_clock::duration> a_since) { return a_since && *a_since < COMES_WITHIN; }

	enum class Then
	{
		kSendOut,  // disabled, waited for, deleted, as a stand-in that came back is (Retire.h)
		kTakeUp    // it shows its friend's spawn again
	};

	// One that is back, and the friend's spawn it showed as it went (one that is not kept here any more: sent out unasked).
	struct Back
	{
		bool othersRun = false;   // a friend's game runs it now
		bool over = false;        // its runner's game deleted it, or its key is another NPC's now (Copy::OldBody)
		bool shown = false;       // another copy stands for it already
		bool loadOrder = false;   // an NPC of the load order's: its copy was placed without its scripts, and the load may have put them on
		bool runnerDead = false;  // it died meanwhile
		bool bodyOwed = false;    // its body is to be placed where it lay (NpcRules::PlacesBody)
		bool living = false;      // the actor itself: alive and not disabled
	};

	[[nodiscard]] constexpr Then WhatThen(const Back& a_back)
	{
		const bool lives = a_back.othersRun && !a_back.over && !a_back.runnerDead && !a_back.bodyOwed;
		return lives && !a_back.shown && !a_back.loadOrder && a_back.living ? Then::kTakeUp : Then::kSendOut;
	}
}
