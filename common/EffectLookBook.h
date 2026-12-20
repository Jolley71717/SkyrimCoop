#pragma once

#include "RideBook.h"

// The lasting effects that show on each actor, as the server keeps them (docs/DESIGN.md, "Lasting effects seen"): the
// riding book's rules (RideBook.h), over effect sets. A game says the set of its own player and of each NPC it runs
// (kEffectLooks) whenever it changes; the server passes on a player's only from that player's game and an NPC's only from
// its runner's, each change once (a set the same as the one held, from the same game, is no change; from a new runner it
// is, and that runner is named), gives a joiner every set the session has, owes a change past the sender's budget (its
// newest state goes later: an end is never lost), and ends every set a leaver's game said. An end of a set the book does
// not hold (a new runner's word that nothing shows on an NPC no one said anything of) is no change. No game and no network
// here: tests/EffectLookTests.cpp.
namespace EffectLookBook
{
	using Book = RideBook::BookOf<Protocol::EffectLook>;
	using RideBook::RiderOf;
	// The end of an actor's set, as passed on: it names the actor and nothing else.
	[[nodiscard]] inline Protocol::EffectLook None(const RideBook::Rider& a_rider) { return RideBook::EndOf<Protocol::EffectLook>(a_rider); }
}
