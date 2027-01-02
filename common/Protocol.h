#pragma once

#include "Numbers.h"

#include <algorithm>
#include <iterator>
#include <functional>
#include <array>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Wire protocol shared by the game plugin, the server and test tools.
// All values are little-endian. Every packet starts with a one-byte MessageType.
//
// This is the first, small protocol: joining, leaving, where each player is, and a heartbeat. It has the shape of
// F4Multiplayer's (the Reader and Writer, the hello and its load order, the two channels) so what that project learned
// carries over; what the Skyrim side adds comes message by message as docs/PLAN.md's phases land (docs/PORTING.md).
namespace Protocol
{
	inline constexpr std::uint32_t MAGIC = 0x4F434B53;  // "SKCO"
	// Raise it with every change to what goes over the wire or how it is read: two games of different versions refuse
	// each other at the hello, with a reason that says so.
	// 2: a player's looks (PlayerLooks, RemoteLooks), for the stand-in the others show of them.
	// 3: a hello carries a whole Skyrim load order (MAX_PLUGINS names, in at most MAX_PLUGIN_LIST_BYTES), not 512 names.
	// 4: form ids on the wire are the session's (PluginTable, kPluginTable): a form is named by its plugin's file name,
	//    never by a game's load order, so games whose mods are in another order, or differ, play together.
	// 5: doors, locks and mechanisms (RefState, Activation; docs/DESIGN.md "Doors, locks and mechanisms"): a reference's
	//    open state and lock are the session's, kept by the server for whoever joins or loads later, and a mechanism a
	//    player uses (a lever, a pull chain, a pillar) is used in every game by that player's stand-in. Every report is
	//    answered: the session's word, or kRefRefused. Message types 24-29.
	// 7: quests (QuestBatch, docs/DESIGN.md "Quests"): a shared quest's stages, objectives and end are the session's,
	//    kept by the server for whoever joins or loads later; the host's game says what its world holds at its welcome
	//    and after each load (kQuestReset, then its quests). Message types 30-34.
	// 9: the session's clock and weather (ClockState, docs/DESIGN.md "Time and weather"): every game says its time of day,
	//    day count, timescale and outdoor weather; the server passes on the clock owner's alone (the host's game, else
	//    the player there longest) and keeps it for whoever joins. Message types 39-40.
	// 10: containers and loot (LootEntry, docs/DESIGN.md "Containers and loot"): what a player takes from or puts into a
	//    container or a body is numbered by the server, kept for whoever joins or loads later, and made in every game;
	//    a holder a player empties is said empty (its other games' own rolls go too). Message types 44-48.
	// 11: dropped items given (DroppedItem, docs/DESIGN.md "Dropped items"): an item a player drops lies in every game,
	//    each with its own copy, until one player takes it; the server grants each item to the first who asks, and makes
	//    the session agree with what each world holds after its welcome and every load. Message types 49-54.
	// 12: a quest over before the session (QuestEntry::OVER): the host says the quests its world has finished, each stage
	//    marked so, and a game that never started one does not play it through.
	// 13: pickpocketing (LootEntry::kPick, kPlant): what a player takes out of or slips into a living person's pockets is
	//    made in every game at once, not held until that person's death.
	// 14: the people of the world, and what a player does besides walking. Written on branches of their own, which counted
	//    6 to 14 for themselves; no game of theirs ever met one of the numbers above, and all of it is 14 here:
	//    - NPCs are shared: one game runs each (kNpcClaims, kNpcOwners) and the others show a copy of it (kNpcStates,
	//      kNpcActions, kNpcGear: message types 18-22); a state's kFlying.
	//    - NPC health and deaths agree in every game: a player's hits on a copy go to the NPC's runner as numbered requests
	//      it answers (kNpcHits, kNpcHitAnswers); the runner says each NPC's health (kNpcHealths) and its death
	//      (kNpcDeaths): message types 35-38.
	//    - a friend's stand-in does what they do: the graph events of each player's actions (kPlayerActions,
	//      kRemoteActions: message types 59-60), and the looks say what each hand, the quiver and the voice hold.
	//    - a friend's stand-in has their face: head parts, hair colour, complexion, skin, height, face sliders and tint
	//      layers (kPlayerFace, kRemoteFace: message types 41-42).
	//    - a state says whether the one it is of swims with its head under water (StateFlags::kUnderwater), for the dive
	//      its stand-in or copy shows.
	//    - who rides what (kRides, message type 55): a player's horse, and the mounts of the NPCs a game runs, so the
	//      others show the rider in its saddle.
	//    - every projectile an actor launches (kShots, message type 57): a player's arrows, bolts, spells and shouts, and
	//      those of the NPCs a game runs, so the others launch the same from the actor that shows the shooter, at the
	//      shooter's origin and aim.
	//    - who sits, lies, leans or works in what furniture (kSits, message type 58): a player's chair, bed or crafting
	//      station, and those of the NPCs a game runs, so the others put the actor that shows them in the same one.
	// 15: conversations (Line, Talk; docs/DESIGN.md "Conversations"): the lines said in a player's conversation (what
	//    the NPC says, the topic the player picks) go to the others, who see them in the subtitle area and hear the
	//    recording from the speaker; one player at a time talks with an NPC (the server's talk book), and a friend's own
	//    talk with an NPC someone else talks with is closed.
	// 16: what a mechanism's use did (UseEffects; docs/DESIGN.md "Doors, locks and mechanisms", "What a use did"): a use
	//    (Activation) carries its number in the user's game and the items the mechanism's own scripts name that the user
	//    held (a claw, a key), lent to the stand-in that makes the use in the other games; the user's game then says what
	//    the use did near the mechanism (the animations played on activators, the references enabled or disabled), and
	//    each other game makes what its own stand-in's use did not.
	// 17: loose objects (kObjectHolds, kObjectRests, kAskObjectRests: message types 65-67): what a player holds with Z or
	//    telekinesis, where it was let go of, and where a loose object their player, spell or NPC moved came to rest, so
	//    it lies in the same place in every game.
	// 18: the host's world said whole (kQuestWorld; docs/DESIGN.md "Quests"): the host's snapshot (at its welcome and
	//    after each load) is its own message, and also says the shared quests its world has ended; the server passes it
	//    on as the session's word (player 0), as to a joiner, so a stage of it that moves a player is the past
	//    everywhere, and a friend that never started a quest the host ended keeps its word aside until the quest starts
	//    there. (It replaces what 12 said of such quests: their stages are no longer marked.)
	// 19: bodies of the dead (kBodies, message type 69): how an NPC's body fell at its death and where its ragdoll's bones
	//    came to rest, from its runner, so a copy's body falls the same way and lies in the same place.
	// 20: the host's reset is a line no quest word crosses (kQuestResetSeen; docs/DESIGN.md "Quests"): the server comes
	//    back to the host with its reset (kQuestReset with its own id), and the host's game makes no other player's word
	//    heard before it (the old world's); each other game says when it heard the reset, and the server drops its quest
	//    reports until then (sent from the old world, in flight).
	// 21: an NPC's gear says its voice too (NpcGear::voice: the shout or power it has ready), so a copy readies what its
	//    runner's NPC has, as it holds the spells in its hands.
	// 22: what a player takes from the world (Pickup; docs/DESIGN.md "Taken from the world"): a loose item of the load order
	//    a player picks up is out of every world (disabled there), and a plant or tree a player harvests is harvested in
	//    every world; the server keeps both for whoever joins or loads later, with who took it and, for a harvest, when by
	//    the session's clock (a plant grows back on its own schedule), and never sends a player their own.
	// 23: quest rewards for everyone (kQuestReward, kRemoteQuestReward; docs/DESIGN.md "Quests", "Rewards"): an item our
	//    player got from a shared quest's conversation goes to the others, who give their players what their own stages
	//    did not.
	// 24: paired animations (kPairs, message type 76): a kill move, a sneak kill, a creature's or a dragon's kill move, a
	//    vampire's feeding: the game that runs the actor that begins one says it, and every other game plays the same
	//    pair on the actors that show both there.

	// 25: a loose object of several bodies (a hanging chain, a cage, a heap of bones) rests whole: a kObjectRests rest
	//    carries the place of each of its loose bodies by name (ObjectPart).
	// 26: an NPC's state carries its graph's flight values (NpcGraph: TurnDelta, PitchDelta, TargetSpeed), which the
	//    engine feeds a graph from the actor's movement and a copy has none of, so a copied dragon banks, climbs and
	//    dives as its runner's does; and whether it is a body that died flying and still crashes (NpcGraph::crash).
	//    With it, under the same number (the dragon souls change is stacked on it and lands with it): a hit's kHitScript (a
	//    kill of a copy no blow explains, sent to its runner as a death) and kHitEssential (that kill was a KillEssential).
	//    Should the dragons' change ship without it, these two take a number of their own.
	// 27: a player brought down and helped up (kDowned, kHelpUp, message types 77-78): with a friend in the session a player
	//    a blow would kill kneels and waits for help; a friend near helps them up.
	// 28: each player's status (kPlayerStatus, kRemoteStatus: message types 79-80): their health, whether a door or a fast
	//    travel is taking them away, the place they are in and, inside, the way in on the map, so the others show them on
	//    the compass and the maps and put their health on the name over their head.
	// 29: a player's magic on an NPC another game runs is dealt by that game (kNpcEffects, message type 81): every effect
	//    of a spell, a shout, an enchantment or a poison but the health it takes (which kNpcHits carries); and a player's
	//    Slow Time slows the world for every player near (kSlowTimes, type 82).
	// 30: the map markers a player discovers (kMapMarkers, message type 83): each game says the markers its player gains
	//    while in the session, the server keeps them and passes on what is new, and a game puts them on its own map.
	// 31: fast travel together (kTrip, message type 84): a player's fast travel or carriage ride is said with where they
	//    left from and the marker they go to, so a friend who was near them may follow.
	// 32: knockdowns (kKnocks, message type 85): a living actor knocked down or ragdolled (a push, an explosion, a giant's
	//    blow, a fall, a paralysis) is said by the game that runs it as it goes down and as it gets up, and every other
	//    game knocks the actor that shows it the same way and keeps it down until then; a knock one game gives a copy (a
	//    push or a paralysis) is asked of the copy's runner, and a paralysis asked is let up when the asker's copy is up
	//    (ask-up).
	// 33: melee hit reactions shared (kNpcReactions, message type 88): a copy's stagger, recoil or blocked-hit reaction our
	//    player's blow or block caused here goes to the NPC's runner, which plays it on its NPC; and a stagger event sent
	//    as a player's or an NPC's action carries its size and way (Stagger), so it plays the same in every game.
	// 34: NPCs a game made as it ran that nobody commands (a quest's created alias, a world encounter, a script's
	//    PlaceAtMe: most dragons, bandits, ambushes, patrols) are shared as spawns, with what made them (kNpcMades,
	//    kNpcMadeAnswers: message types 89-90): the server pairs the one each game made of the same thing, and a friend's
	//    game shows the maker's through its own (docs/DESIGN.md, "Run-time NPCs").
	// 35: a friend's weather magic asked of the clock owner (WeatherAsk, message types 91-92; docs/DESIGN.md "Time and
	//    weather"): Clear Skies, Storm Call, the sun arrow or a mod's weather spell cast in a friend's game is set in the
	//    owner's game, and let go there when the magic ends.
	// 36: quest runs and their aliases (QuestRun, message types 93-94; docs/DESIGN.md "Quests", "Runs and aliases"): the
	//    host's game says each shared quest and radiant job it starts, the references and locations its aliases hold, and
	//    a radiant job's stop; a friend's game starts the quest with those in its aliases (or forces them into a quest
	//    running there), so every game does the same job, and a radiant job begun again is a new run whose old stages are
	//    not its own.
	// 37: world traps (Trap, message types 97-99; docs/DESIGN.md "Traps"): a one-shot trap (a tripwire, a trapped chest's
	//    or door's hinge, a rigged rockfall, a breakaway floor, a magic trap's soul gem) one game sets off or disarms is
	//    spent in every game, and a bear trap is snapped or set again in every game; the server keeps them for whoever
	//    joins or loads later and never sends a player their own.
	// 38: damage complete (docs/DESIGN.md "Combat"; message types 100-102): what a player's own enchantment or poison does
	//    to an NPC another game runs (kMadeEffects), the look of an effect that took hold (a burn, frost, a shock) shown on
	//    the same NPC or player in every game (kLooks), and who follows each player, so friends' companions come to no
	//    harm by friends (kAllies); kNpcEffects carries health's effects too now (for their look and their other half:
	//    what they take from health still goes as a hit).
	// 39: one pipe for what NPCs do to players (docs/DESIGN.md "Combat"; message type 103): an effect an NPC puts on a friend's
	//    stand-in by a delivery no copy of it replays (a target-actor spell: a script's, a mod's, an AI package's) is refused
	//    on the stand-in in the NPC's runner's game and sent to the friend's game as a numbered hit (kPlayerHits), which puts
	//    it on its real player with its copy of the NPC as the caster; the same delivery from a copy on our player is refused
	//    there, so each hit has one source.
	// 40: lines said near a player (docs/DESIGN.md "Conversations", "Lines near a player"): a line's speaker kind kNear, a
	//    line an NPC the sender's game runs says out of any talk (a hello, idle chatter, a combat taunt, a scene's line),
	//    passed on by the server only from that NPC's runner, on a budget of its own.
	// 41: trigger areas (Activation::kind; docs/DESIGN.md "Trigger areas"): a trigger volume our player walks into (its
	//    scripts answer OnTriggerEnter) goes to the others as a use of the trigger (kTrigger), with what it did near it
	//    (UseEffects) as a mechanism's use does; each other game sets it off through the trigger's own scripts, with its
	//    own player as the one who walked in when that player is near it, else with the friend's stand-in; and a friend's
	//    stand-in sets off no shared trigger by its own walk there (the friend's word is the one source).
	// 42: the Steam connection's opening (src/steam/SteamLink.h): a player opens with OPEN and a number of the connection
	//    and says hello only on the host's ACCEPT of that number; a goodbye carries it too. A keepalive opens nothing
	//    now, so a player who leaves and joins again at once is never taken in by its old connection's messages. (An
	//    older player is never accepted over Steam: it waits out its 30 s and says the host did not answer.)
	// 43: a spawn's body (LootEntry::spawner): a move at an NPC one game made as it ran (a spawn: its holder that game's
	//    own runtime reference) names the spawner, so the other games make it in their copy of that spawn's body (a body
	//    run by the other game could not be searched, and what was taken stayed in it there).
	// 44: the TLA+ specs' findings (specs/tla): a hit's answer (NpcHitAnswer) carries the blow its runner dealt and the
	//    hit's flags, and a runner answers its own player's blows on the NPCs it runs too, so the server passes a blow the
	//    last runner dealt after a takeover on to the new runner (NpcFates::RouteAnswer); a claim of a dropped item and
	//    its DropGone carry the claimer's number of loads (ClaimDrop::nonce), so a grant answers only the claim made in
	//    this world (DropRules::Claims).
	// 45: a spawn's end (ClaimWhy::kGone, NpcOwners::gone): its runner says its engine deleted its spawn (a summon's end:
	//    SummonCreatureEffect::Finish +5E3540, AE ID 34991, or the fade it starts, +6FE170 then +6FE1F0, AE IDs 39456 and 39457, both SetDelete), so the
	//    others take their copy away at once, a body too, instead of keeping it as a dead spawn's body (NpcRules::KeepsSpawnBody).
	// 46: a hit on a copy carries the health it took there in points (NpcHit::points): its runner takes that off its own
	//    health and the NPC dies only when that health is gone (CopyHealth::PointsOf, DiesOf), never because the hitter's copy,
	//    which may have less (a leveled NPC at the hitter's level, a potion, the console's modav), was brought to nothing.
	// 47: a claw door's puzzle goes over the trap messages (TrapKind::kPuzzleRing, kPuzzleDoor): each ring's position and the
	//    door opened are words the session keeps, so a friend without the claw passes it and a late joiner finds it open.
	// 48: a player's own healing spell on a friend (docs/DESIGN.md "Healing a friend"): a target-actor effect of theirs that
	//    helps goes to the friend's game over the pipe of 39 (PlayerHits), its attacker none (NpcKey 0): the sender itself.
	// 49: an NPC's mind in every game (kNpcMinds; docs/DESIGN.md "Magic on NPCs", "In every game"): what calms, frightens,
	//    enrages, heartens or paralyses an NPC is said by its runner's game, kept by the session and held by its copies; the
	//    next game to run it goes on with it, and one that joins hears it. A player's effect whose conditions ask of its
	//    caster is judged in the caster's game (kEffectMet). A dragon attack is the group's (docs/DESIGN.md "Dragon attacks"):
	//    the attacks each game's Story Manager starts (kDragonAttacks, kDragonStandDown), the wait for the next one
	//    (kDragonWait), and a dragon its quest lets go of (kDragonsUp).
	// 49: crime (docs/DESIGN.md "Crime and bounty"): a game asks for the NPC that saw its player's crime, or the guard who
	//    comes for them (ClaimWhy::kCrime), but a guard in a scene of its runner's stays there (kScene); a player's bounty and jail are told to the others for a notice (CrimeNews,
	//    message types 170-171); a move of loot says whom the item was stolen from (LootEntry::stolenFrom), so stolen goods
	//    put into a chest or a pocket are stolen in every game's copy of it.
	// 49: a player's plugin list goes to the others (kPlayerMods), so each game can say which mods they do not share. The host
	//    removes and bans players (kHostCommand) and sets rules for everyone (kRules); how hard a player's blows are goes to the
	//    others (kBlowDamage), whose games reckon a friend's blow on their player by it. Two players can agree to a duel (kDuel,
	//    kDuelNews): then those two can hurt each other, if the host's rules allow duels. The host may be asked about each
	//    player who wants to join (kJoinRule to kJoinAnswer).
	// 49: the same enemies for everyone (docs/DESIGN.md "Shared enemy rolls"): each game says its player's level (kMyLevel),
	//    the server keeps one level for the session (kSessionLevel) and each encounter zone's (kZoneLevels), every game
	//    rolls its levelled NPCs from them with the session's own dice, and the server settles what still differs
	//    (kRolls, kSessionRolls): message types 120-124.
	// 49: a face carries the paints a face editor laid on from textures of its own (PlayerFace::paints). What looks mods
	//    add beyond the face goes in a message of its own, in parts (kModLook, common/ModLooks.h): the body's sliders, the pictures
	//    laid over its skin, the shape of its head,
	//    its bones' changes, what its skin is drawn with, the dyes of what it wears, the shapes of what it wears.
	// 49: catch-up XP (docs/DESIGN.md "Catch-up XP"; message type 110): the welcome carries the host's rules for it
	//    (SessionRules), a player's status their character's level, and what a player's use of combat skills earned goes to
	//    the others when the host shares it (kSkillShare).
	// 49: each game says what the quests mods add look like in it (kQuestPlan): a game whose quest is another than the
	//    session's, another version of the mod, does not share it (docs/DESIGN.md "The same quest in every game"); and the
	//    host's co-op rules files count for everyone (kQuestRules, docs/COOP-RULES.md); and a quest a friend's game starts is
	//    asked of the host's with what its aliases hold (kFriendRun), so whoever starts a quest picks who and where it is about;
	//    and what an object's own script gives the player who uses it as it sets a quest's stage is each player's
	//    (kQuestGifts, kRemoteQuestGifts; docs/DESIGN.md "Gifts of a quest's objects").
	// 49: start new with friends (docs/DESIGN.md; message types 104-106): a waiting room the host opens from the main menu
	//    (kRoomWord, kRoom) and its start in every game at once (kRoomStart); a game apart from the session's world while
	//    its player plays their own opening (kApart, 107; common/ApartRules.h); and bring my friends (kBring, 109): a player
	//    asks every other player to come to them, with where they stand; each friend's own game moves its player there (as
	//    the console's moveto) or refuses and says why, and the answer goes back to the asker alone. A player's name said
	//    again when it changes (kName, 108): one who joins from the main menu has no character yet.
	// 49: what a friend's heal restored (docs/DESIGN.md "Restoration experience for healing a friend"; message type 230): the
	//    game a heal took hold in (PlayerHits, its attacker none) says how much of it really healed its player
	//    (kHealsRestored), and the healer's game gives its own player the skill use for that much.
	// 49: a session's password is proved, never sent (docs/DESIGN.md "The password"; message type 236): the server asks for an
	//    answer to a nonce (kChallenge), given in the hello said again (Hello::proof); a hello has no password any more.
	// 49: text chat (docs/DESIGN.md "Text chat"): a line a player typed goes to the server (kChat), which passes it on to
	//    every player in the session, the sender too (kRemoteChat), or tells the sender alone why not (kChatRefused).
	// 49: beast forms (kHover, kNpcRace; docs/DESIGN.md "Beast forms"): a vampire lord's hovering, and an NPC a script changed.
	// 49: dropped items whole across saves (kDropBook, kDropsSaved, kDropsLent, kDropYours; docs/DESIGN.md "Dropped items"): a
	//    record of drops (kDropRecord) names the book it is of, no longer the welcome's session.
	// 49: changed targets (kNpcChanged, ClaimWhy::kChange; docs/DESIGN.md "Changed targets"): an NPC turned into something else.
	// 49: raised dead (kNpcUp, 208; docs/DESIGN.md "Raised dead"): a body a player's spell has up again for a while. Added
	//    after the first 49s: a game says that it reads it and a server that it passes it on; one that does not know it passes over it.
	// 49: the trigger areas the group has set off (docs/DESIGN.md "Trigger areas", message types 160-164): the server keeps
	//    them for whoever was not there, so a late walk into one starts it for that player and not for everyone again, and the
	//    host's save remembers them (kHostTriggers). The host's load of an older save of the same world leaves the session's
	//    list as it leaves its doors, and the host hears it after its reset; another world (kHostWorld) ends it.
	// 49: a door's or a trap's word says the cell it stands in (RefState::cell, Trap::cell), and the host's game says what its
	//    world remembers of both when it hosts and after a load (kHostRefs, kHostTraps; docs/DESIGN.md, "The world's record"),
	//    which world that is (kHostWorld: another one's doors and traps are not the session's any more) and what its game put
	//    back since (kHostForgot). What a use switched or moved apart from doors is kept too, the last word on each piece
	//    (UseMark): a use's effects say the cell and whether a quest's (kUseEffects), the host's world says its own
	//    (kHostMarks), and one who joins or loads is told all of it (kUseMarks). A kept piece that changes later, whoever
	//    moved it, is said by a game that sees it (kPieceChanges), and told the others (kPieceMarks).
	// 49: pings and shared waypoints (docs/DESIGN.md "Pings and shared waypoints"): the spot, the actor or the thing a player
	//    points out (kPing), and the custom marker each player has on their own map (kWaypoint), which the server keeps for
	//    whoever joins.
	// 49 still, from 0.4.3: what a ping means, and that it was taken away (kPingWord). A message of its own, since a kPing with
	//    a byte more would be refused by the games and servers out there: those pass over a type they do not know.
	// 49: sleep and wait together (kRestAsk to kRestState, message types 200-204; docs/DESIGN.md "Sleep and wait together"):
	//    a player who would sleep or wait asks the others for a number of hours; the hours pass, by the one session clock,
	//    only once everyone has agreed, and the clock's owner is told how many passed.
	// 49: followers (docs/DESIGN.md "Followers"): each game says its player's followers (kFollowers) and the server says
	//    whose each is (kFollowerOwners); a follower's death says so (kDeathFollower), so nothing their body holds is shared.
	// 49: a player whose world stands still (kStatusInMenu: a menu that pauses the game): their name says so, and no NPC is
	//    let go of for them (docs/DESIGN.md, "NPCs").
	// 50: a death and a move of loot say the life they are of (NpcDeath::life, LootEntry::life): a levelled NPC its cell brought back
	//    is another than the one that died (docs/DESIGN.md, "Shared enemy rolls"). So do a raised body and how a body lies (NpcUp::life,
	//    Body::life). A death says how long ago it was (NpcDeath::ago), and a next life how long the engine waited (Roll::wait).
	// 50: sneaking as two (docs/DESIGN.md "Sneaking as two"; message types 113 and 114): what the game's detection reads of a
	//    player beyond their crouch, whether they move and run with it (kSneakSelf), for the games that run the NPCs near them, and how far an NPC has noticed
	//    a sneaking player, from its runner to that player's game alone (kSneakSeen).
	//    The whole group down (docs/DESIGN.md "The whole group down"; message type 228): a downed player's game says where
	//    they lie and the last safe spot it knows, and once nobody is left to help the server tells each of them where to start
	//    again (kGroupDown); the host's rules say whether that is on (Rules::groupUp).
	// 51: who may use a house's chests (docs/DESIGN.md "A house's chests"; message types 240-243): each game says which houses
	//    its player owns and whom they let in (kHouses) and which chests are in them (kHouseChests), the server tells each game which are closed to its player
	//    (kHouseRights), and the host changes the session's default as it plays (kHouseDefault). A move of loot says the house
	//    its chest is in, and whether it undoes one of before a load (LootEntry::house, undo); one at a chest closed to its
	//    player is not taken (kClosed). A container there that a quest of any game needs is open to everybody (HouseClaim::held, HouseRights::held).
	//    A player's own horses (docs/DESIGN.md "Your own horse"; message types 244 to 247): each game says which are its
	//    player's (kHorses), and the server says whose each is (kHorseOwners). A horse is named with its owner. A friend
	//    asks for one to ride (kHorseAsk, kHorseAnswer).
	//    What lies on an altar that takes armor or weapons (docs/DESIGN.md "Altars that take armor or weapons"; message types 217 to
	//    219): a use says what its player held of those too (Activation::lent), a game says what its player's use laid on an altar
	//    and took off it (kAltars), and the server keeps what lies on each (kRemoteAltars, kAskAltars).
	//    One side for the group (docs/DESIGN.md "One side for the group"; message types 250 to 253): the host's game says
	//    which quests make a story with two sides (kSideRows), each game says which side its own world took (kOwnSides), and
	//    the server says which is the group's and who stands apart from it (kSides); who is about to choose is said to
	//    everyone (kSideAsk).
	// 52: answers to pings (docs/DESIGN.md "Pings and shared waypoints"): a word of a ping says whose ping it answers
	//    (PingWord::about, kOnMyWay), and an answer goes to its sender too.
	//    Scenes that move a quest (docs/DESIGN.md "Scenes that move a quest"; message type 226): a game says a scene of a shared
	//    quest it plays, how far it is and who its cast is, and one game leads it and runs all of them (kScene). And whom a
	//    script lets be hurt (docs/DESIGN.md "Whom a script lets be hurt"; message type 227): a ghost, an invulnerable or an
	//    essential NPC that a script in one game makes mortal is so in every game (kNpcGuard).
	//    An NPC's state says whether it is landing (NpcGraph::landing), so a copy that is down before its runner is not told to
	//    take off again.
	//    Two games that are both in their own opening say where their players are in it (docs/DESIGN.md "Friends in the
	//    opening"; message type 112), so each shows the other's player as a figure that touches nothing.
	//    An item its player enchanted themself (docs/DESIGN.md "Dropped items"): its enchantment is a form no other game has, so a
	//    drop says what it does, effect by effect (DroppedItem::made, at the end of each drop).
	// 53: how puzzles stand (docs/DESIGN.md "Puzzles"; message types 198 and 199): after a use a game says the state and the plain
	//    values of the scripts it moved, a group of things at a time (kPuzzles), and the server keeps each group whole, for the
	//    others and for who joins or loads (kPuzzleWords). A puzzle's thing that has moved on with no use since the last word on
	//    it is said too, and that word is out of force (Puzzles::moved).
	//    And things that hold an item (docs/DESIGN.md "Things that hold an item"): an altar's word may be of one every world has its
	//    own of (Altar::each), and an altar may hold a gem or a key.
	//    And friends on foot in the opening (docs/DESIGN.md "Friends in the opening"): what a player there is like (kOpening) also
	//    carries their face, what mods add to their looks and what they do, each within a budget of its own at the server, and
	//    their place as often as in the shared world, to those in the same part of the opening. A place more: outside again.
	//    And an NPC's state says the value a script of its runner's game hides them by (NpcGraph::mark; docs/DESIGN.md "Unseen by a
	//    value a script sets").
	// 54: a shared chest holds what a player smithed, enchanted, poisoned, filled, named or brewed too (docs/DESIGN.md "Containers and
	//    loot"): a move says what makes the item that one (LootEntry::marks).
	// 55: something given to one friend by hand (docs/DESIGN.md "Giving a friend something"): a drop may say whom it is for
	//    (DroppedItem::receiverId, at the end of each drop).
	// 56: who may use any shared container (docs/DESIGN.md "A chest of one's own"): a game says which containers its player claims, each
	//    with its own rule (HouseClaim::claims), and the server tells every game which are claimed, whether they are closed to its
	//    player, and which of its player's own claims it did not take (HouseRights::claimed, refused).
	// 57: whether menus keep the game running (docs/DESIGN.md "Host rules"): one more mark in kRules, 1 << 3 (Rules::menusRunOn).
	inline constexpr std::uint16_t VERSION = 57;
	inline constexpr std::uint16_t DEFAULT_PORT = 7780;
	// A name's bytes on the wire: Name::MAX_CHARACTERS characters of UTF-8, up to four bytes each (common/Name.h).
	inline constexpr std::size_t MAX_NAME_LENGTH = 128;
	inline constexpr std::size_t MAX_REASON_LENGTH = 200;
	// A load order on the wire (a hello's): at most MAX_PLUGINS names, the light plugins' mark among them. Skyrim numbers
	// 254 full plugins (form IDs 00 to FD) and 4096 light ones (FE 000 to FFF), the game's own masters and the Creation
	// Club's files among them, so the longest load order a game can have is 254 + the mark + 4096 = 4351 names
	// (FormIds.h checks it); 4352 is that with one to spare. Each name is at most MAX_PLUGIN_NAME_LENGTH bytes (a file
	// name on Windows is at most 260 characters).
	inline constexpr std::size_t MAX_PLUGINS = 4352;
	inline constexpr std::size_t MAX_PLUGIN_NAME_LENGTH = 260;
	// The most bytes one message may be: Steam's limit for one message (k_cbMaxSteamNetworkingSocketsMessageSizeSend),
	// the smaller of the two transports' (the ENet hosts take up to 1 MB). Bigger ones are never sent.
	inline constexpr std::size_t MAX_MESSAGE_SIZE = 512 * 1024;
	// The most bytes a plugin list takes on the wire (its count, and each name's length and bytes), so that a hello fits
	// in one message: 4351 names of 260 bytes would not (about 1.1 MB). 480 KB holds a whole load order of names that
	// average up to 110 bytes; real plugin names are a few tens. A longer list is cut at a whole name (WritePlugins),
	// and a game checks PluginsFit before it joins, to say why rather than send a cut list.
	inline constexpr std::size_t MAX_PLUGIN_LIST_BYTES = 480 * 1024;
	inline constexpr std::size_t MAX_PASSWORD_LENGTH = 64;  // as the settings take it; it is in no message
	inline constexpr std::size_t CHALLENGE_SALT_SIZE = 16;   // JoinProof::SALT_SIZE, NONCE_SIZE and PROOF_SIZE
	inline constexpr std::size_t CHALLENGE_NONCE_SIZE = 32;
	inline constexpr std::size_t CHALLENGE_PROOF_SIZE = 32;
	// The most players a server takes, whatever it is asked for, and why it is that many: bandwidth. Every player's
	// states (STATES_PER_SECOND; a kRemoteState is 44 bytes, about 80 on the wire with the IP, UDP and transport
	// headers) go to every other player, and in a hosted session the host's own game is the server, so its upload
	// carries (N-1) x (N-1) of them: 16 players are 225 x 20 x 80 = 360 KB/s (about 2.9 Mbit/s) of states alone, what a
	// home upload carries beside the rest; 17 pass the budget below, 24 would need 6.8 Mbit/s. No limit of the game's is
	// nearer: each friend is one placed actor (src/game/RemotePlayers.cpp), and the compass takes 48 markers (the store's
	// add, +93C540, refuses past 0x30); a Steam lobby takes 250 members, ENet 4095 peers. More players need far players'
	// states sent less often (interest management), a redesign rather than a bigger number here. Everything else sized by
	// players is sized at run time (the server's tables are maps, the menu's lists scroll, the co-save names actors, not
	// players), so this constant, with its budget, is the limit (tests/ServerTests.cpp: ten and sixteen players).
	inline constexpr std::size_t STATES_PER_SECOND = 20;           // each game's own player's (src/net/Session.cpp)
	inline constexpr std::size_t STATE_WIRE_BYTES = 80;            // a kRemoteState with its headers
	inline constexpr std::size_t HOST_STATE_BUDGET = 384 * 1024;  // bytes a second, about 3 Mbit/s
	[[nodiscard]] constexpr std::size_t HostStateBytesPerSecond(std::size_t a_players)
	{
		return a_players < 2 ? 0 : (a_players - 1) * (a_players - 1) * STATES_PER_SECOND * STATE_WIRE_BYTES;
	}
	inline constexpr std::size_t MAX_PLAYERS = 16;
	static_assert(HostStateBytesPerSecond(MAX_PLAYERS) <= HOST_STATE_BUDGET && HostStateBytesPerSecond(MAX_PLAYERS + 1) > HOST_STATE_BUDGET,
		"MAX_PLAYERS is the most players the host's upload budget carries");
	// The NPCs' states come on top. The host's server passes each on to every player but its runner, so an NPC the host runs goes up
	// (N-1) times and one a friend runs (N-2) times. Counted out for one the host runs, seen by a friend near it (20 a second,
	// NpcRules::SendEvery): 58 bytes for itself, and its share of its message's 6 and of the 36 of the headers, about 12 with
	// three or four in a message: 70 bytes, 1.4 KB/s for each player it goes to. A town's 30 beside a friend: 42 KB/s to one
	// friend, 126 KB/s with four players. With no friend in their space (once a second): 2 and 6 KB/s. At 16 players the
	// budget above has 33 KB/s left, and the same 30 would take 630: a full session fits in it only while nearly all NPCs are run
	// where no friend is. Not sent to who is in another space: that would save the most
	// (interest management, as above).
	inline constexpr std::size_t NPC_STATE_WIRE_BYTES = 70;
	[[nodiscard]] constexpr std::size_t HostNpcBytesPerSecond(std::size_t a_players, std::size_t a_npcs, std::size_t a_statesPerSecond)
	{
		return a_players < 2 ? 0 : (a_players - 1) * a_npcs * a_statesPerSecond * NPC_STATE_WIRE_BYTES;
	}
	static_assert(HostStateBytesPerSecond(4) + HostNpcBytesPerSecond(4, 30, STATES_PER_SECOND) <= HOST_STATE_BUDGET, "four players and a town's NPCs fit in it");
	// Catch-up XP (common/CatchUpXp.h): the most extra XP a level behind can be set to give, the most of a friend's combat
	// skill XP a player can be given, both in percent, and what is read of another game's word on it. A level past
	// MAX_LEVEL and an amount past MAX_SHARED_XP are read as that much: a game that says more is wrong or changed. Levels
	// past a few hundred take many legendary skills. A second's fighting earns a few hundred XP before any bonus.
	inline constexpr std::uint8_t  MAX_CATCH_UP_XP = 100;
	inline constexpr std::uint8_t  MAX_SHARE_COMBAT_XP = 100;
	inline constexpr std::uint16_t MAX_LEVEL = 1000;
	inline constexpr float         MAX_SHARED_XP = 1000.0f;
	// Worn items in a player's looks: armor and clothing, of which Skyrim has 32 body slots (BGSBipedObjectForm), with
	// room to spare.
	inline constexpr std::size_t MAX_WORN = 40;

	// A refusal's reason (Reject) is English built from a reject.* key of src/TextEnglish.h (common/Server.cpp); the
	// joining game shows it in its own language (Text::Reject). The text on the wire is the same as before the keys.

	inline constexpr std::uint8_t CHANNEL_RELIABLE = 0;
	inline constexpr std::uint8_t CHANNEL_STATE = 1;  // unreliable, sequenced
	inline constexpr std::uint8_t CHANNEL_COUNT = 2;

	// A number is never reused for another message: a retired one stays retired.
	enum class MessageType : std::uint8_t
	{
		kHello = 1,         // client -> server, first packet
		kWelcome = 2,       // server -> client: you are in, this is your player id
		kReject = 3,        // server -> client: you are not, and why; the connection closes after it
		kPlayerJoined = 4,  // server -> the others (and each player already there, to the one who joined)
		kPlayerLeft = 5,
		kPlayerState = 6,   // client -> server, on the state channel: where I am
		kRemoteState = 7,   // server -> the others, on the state channel: where that player is
		kHeartbeat = 8,     // answered right away with kHeartbeatAck, to measure the connection
		kHeartbeatAck = 9,
		kPlayerLooks = 10,  // client -> server, reliable: what my character looks like (again whenever it changes)
		kRemoteLooks = 11,  // server -> the others (and each one there, to the one who joined): that player's looks
		kPluginTable = 12,  // server -> client, reliable: the session's plugin table, before the welcome and when it grows
		// 13-17: free.
		kNpcClaims = 18,    // client -> server, reliable: NPCs this game asks to run, or lets go of
		kNpcOwners = 19,    // server -> client, reliable: who runs each NPC (every one to a joiner, then each change)
		kNpcStates = 20,    // both ways, on the state channel: where the NPCs a game runs are (the server names the runner)
		kNpcActions = 21,   // both ways, reliable: the graph events of the NPCs a game runs, for their copies to play
		kNpcGear = 22,      // both ways, reliable: what an NPC wears and holds, from the game that runs it
		// 23: free.
		kRefState = 24,        // client -> server, reliable: a door's (or a chest's) open state or lock changed here
		kRemoteRefState = 25,  // server -> everyone, the reporter too: the session's word on it (and each kept one, to a joiner)
		kActivate = 26,        // client -> server, reliable: our player used a mechanism (a lever, a pull chain, a pillar)
		kRemoteActivate = 27,  // server -> the others: that player used it, so their stand-in uses it here too
		kAskRefStates = 28,    // client -> server, reliable: send me every kept RefState again (after a load)
		kRefRefused = 29,      // server -> the reporter alone, reliable: its kRefState was not taken, and why
		kQuests = 30,          // client -> server, reliable: stages, objectives and ends of shared quests, new here
		kRemoteQuests = 31,    // server -> everyone, the reporter too: what is new to the session (and all of it, to a joiner)
		kQuestAnswer = 32,     // server -> the reporter alone, reliable: its entries that were not new, each with why
		kAskQuests = 33,       // client -> server, reliable: send me every kept quest entry again (after a load)
		kQuestReset = 34,      // host -> server: my world is new (a welcome, a load): its quests follow; server -> the others, and back to the host
		kNpcHits = 35,        // client -> server -> the NPC's runner alone, reliable: our player's hits on copies, numbered
		kNpcHitAnswers = 36,  // runner (or the server) -> server -> the hitter, reliable: each hit applied, or refused and why
		kNpcHealths = 37,     // runner -> server -> everyone, reliable: the health of NPCs it runs (to a joiner: the hurt ones)
		kNpcDeaths = 38,      // runner -> server -> everyone, reliable: NPCs it runs that died (to a joiner: every one dead)
		kClock = 39,           // client -> server, reliable: our time of day, day count, timescale and weather (every 5 s, and on a change)
		kRemoteClock = 40,     // server -> the others: the clock owner's (and the kept one, to a joiner)
		kPlayerFace = 41,     // client -> server, reliable: our character's face (again whenever it changes and settles)
		kRemoteFace = 42,     // server -> the others (and to a joiner, each one there): that player's face
		// 43: free.
		kLoot = 44,            // client -> server, reliable: what our player took from or put into containers and bodies
		kRemoteLoot = 45,      // server -> everyone, the reporter too: each move numbered, with who made it (a catch-up's too)
		kAskLoot = 46,         // client -> server, reliable: send me the moves from this number of this log (a welcome, a load)
		kLootCaughtUp = 47,    // server -> the asker alone: the catch-up is done; the log's id and its next number
		kLootAnswer = 48,      // server -> the reporter alone, reliable: its moves that were not taken, each with why
		kReportDrop = 49,      // client -> server, reliable: our player dropped this item for the others to take
		kClaimDrop = 50,       // client -> server, reliable: take a dropped item, give back one we couldn't take, or answer an offer
		kDropRecord = 51,      // client -> server, reliable: what our world holds of the session's drops (a welcome, each load)
		kDropPlaced = 52,      // server -> the dropper alone (an offer, or a refusal: no number), or everyone (it lies there now)
		kDropGone = 53,        // server -> everyone: a dropped item was taken (by takerId: that game takes it) or is back with its owner
		kDropList = 54,        // server -> one game: every item lying in the session now (the answer to its kDropRecord)
		kRides = 55,  // both ways, reliable: who rides what (a player, the NPCs a game runs); the server names the sender
		kShots = 57,  // both ways, reliable: projectiles our player and the NPCs a game runs launched; the server names the sender
		kSits = 58,   // both ways, reliable: who is in what furniture (a player, the NPCs a game runs); the server names the sender
		kPlayerActions = 59,  // client -> server, reliable: our player's graph events (attacks, blocks, casts, shouts...)
		kRemoteActions = 60,  // server -> the others, reliable: that player's, for their stand-in to play
		kPairs = 76,  // both ways, reliable: paired animations (kill moves) our player and the NPCs a game runs began
		kNpcEffects = 81,  // client -> server -> the NPC's runner alone, reliable: our player's magic effects on copies (but health)
		kSlowTimes = 82,   // client -> server -> the others, reliable: our player's Slow Time, for every player near to share
		kNpcMades = 89,        // client -> server, reliable: NPCs our game made as it ran, and what made them; server -> the
		                       // others: each one shared (to a joiner: every one), the maker named
		kNpcMadeAnswers = 90,  // server -> the maker alone, reliable: each made NPC shared, the twin of another game's, or refused
		kDowned = 77,  // both ways, reliable: our player is down and waits for help, is getting up, or is up again; the server names the sender
		kHelpUp = 78,  // client -> server: our player helps that downed player up; server -> that player alone: this player helped you
		kNpcReactions = 88,  // client -> server: copies' hit reactions our player caused; server -> each NPC's runner alone, the player named
		kKnocks = 85,  // both ways, reliable: knockdowns of our player and the NPCs a game runs; a knock asked of an NPC's runner
		kPlayerStatus = 79,  // client -> server, reliable: our player's health, travel and place on the map, when it changes
		kRemoteStatus = 80,  // server -> the others (and to a joiner, each one there): that player's status
		kMapMarkers = 83,  // both ways, reliable: map markers a player discovered; the server names the finder (0: the session's book)
		kTrip = 84,        // both ways, reliable: a player's fast travel or carriage ride began; the server names the traveller
		                   // (and to a joiner, each one there is; 207 to 209 are free)
		kObjectHolds = 65,     // both ways, on the state channel: the loose object our player holds, in the holder's frame
		kObjectRests = 66,     // both ways, reliable: let go of, came to rest, picked up (the server names the sender; 0: the session's)
		kAskObjectRests = 67,  // client -> server, reliable: send me every kept place again (after a load), bodies' too
		kBodies = 69,          // both ways, reliable: a body's fall at its death, its bones at rest (the server names the sender; 0: the session's)
		kWeatherAsk = 91,        // client -> server, reliable: our player's weather magic, for the clock owner to set (or let go)
		kRemoteWeatherAsk = 92,  // server -> the clock owner alone: a friend's ask, with its player id
		kQuestRun = 93,        // host -> server, reliable: a quest started (a run), its aliases' references read, or a radiant job stopped
		kRemoteQuestRun = 94,  // server -> the others: the host's word (and every run that is on, to a joiner and to one that loaded)
		kLine = 95,        // client -> server, reliable: a line said in our player's conversation, or its end
		kRemoteLine = 96,  // server -> the others: that player's line (never kept: a joiner hears only what is said after)
		kTalk = 61,        // client -> server, reliable: our player talks with this NPC (again every few seconds), or no longer
		kTalkAnswer = 62,  // server -> the asker alone: who talks with that NPC (the asker: it is theirs)
		kUseEffects = 63,        // client -> server, reliable: what our player's use of a mechanism did near it (a batch)
		kRemoteUseEffects = 64,  // server -> the others: what that player's use did, for them to make what theirs did not
		kPickups = 71,        // client -> server, reliable: loose items our player picked up, plants and trees it harvested
		kRemotePickups = 72,  // server -> the others: that player's (and every kept one not theirs, to a joiner and an asker)
		kAskPickups = 73,     // client -> server, reliable: send me every kept pickup again (after a load)
		kTraps = 97,        // client -> server, reliable: world traps spent (or a bear trap set again) in our game
		kRemoteTraps = 98,  // server -> the others: that player's (and every kept one not theirs, to a joiner and an asker)
		kAskTraps = 99,     // client -> server, reliable: send me every kept trap again (after a load)
		kQuestWorld = 68,  // host -> server, reliable: its world's quests, as kQuests: passed on as the session's word (player 0)
		kQuestResetSeen = 70,  // client -> server, reliable: our game heard the host's reset: its quest reports are of the new world now
		kQuestReward = 74,        // client -> server, reliable: our player got a shared quest's reward in a conversation
		kRemoteQuestReward = 75,  // server -> the others: that player's reward (never kept: a joiner gets only what comes after)
		kMadeEffects = 100,  // client -> server -> the NPC's runner alone, reliable: our player's own enchantments' and poisons' effects on copies
		kLooks = 101,        // both ways: an effect that took hold here on an NPC or our player, for its look; the server names the sender
		kAllies = 102,       // both ways, reliable: the NPCs a game runs that follow its player, all of them; the server names the player
		kPlayerHits = 103,   // client -> server -> the victim's game alone, reliable: an NPC's effect on that player's stand-in, numbered
		// Protocol 49, from here on by number; what is taken and what is free: docs/PROTOCOL-049.md.
		kRoomWord = 104,          // client -> server, reliable: our word on the waiting room of a new game together (the host opens it; anyone is ready)
		kRoom = 105,              // server -> everyone, reliable: the waiting room: open, started, who is in it and who is ready
		kRoomStart = 106,         // host -> server, reliable: start the new game; server -> everyone: start it now (the run named)
		kApart = 107,             // client -> server, reliable: our game leaves the session's world for its own opening, or is back; server -> everyone: that player's game did (to itself: the world follows)
		kName = 108,              // client -> server, reliable: our name is another now (the character made, or another save's); server -> the others: that player's
		kBring = 109,             // reliable: an ask (to all the others) to come to the asker, or a friend's answer (to the asker alone); the server names the sender
		kSkillShare = 110,        // both ways, reliable: what our player's use of combat skills earned (when the host shares it); the server names the player
		kModLook = 111,           // both ways, reliable: a part of what looks mods add to our player (ModLooks.h); the server names the player
		kOpening = 112,           // client -> server -> the others in their own opening alone: a part of what our player is like in ours (protocol 52); the server names the player
		// Protocol 50.
		kSneakSelf = 113,         // both ways, reliable: what the game's detection reads of a player; the server names the player
		kSneakSeen = 114,         // runner -> server -> the sneaking player's game alone, reliable: how far NPCs have noticed them; the server names the runner
		kGroupDown = 228,         // client -> server, reliable: where our downed player lies, and the safe spot our game knows; server -> that player alone: everyone is down, start again there
		kMyLevel = 120,           // client -> server, reliable: our player's level, when it changes, and whether our game rolls the session's way
		kSessionLevel = 121,      // server -> client, reliable: the level the session rolls its levelled NPCs at, and whose it is (at the welcome, then each change)
		kZoneLevels = 122,        // client -> server, reliable: encounter zones' levels first met here, or locked in the host's save; server -> client: the session's
		kRolls = 123,             // client -> server, reliable: what levelled NPCs were rolled as here
		kSessionRolls = 124,      // server -> client, reliable: what the session has them as, and which are dead (to a joiner: all)
		kQuestPlan = 130,         // both ways, reliable: what the quests of mods look like in a game; from the server, in the session (all of it, to a joiner, ahead of the quests)
		kQuestRules = 131,        // host -> server -> the others, and a joiner ahead of the quests, reliable: what the host's co-op rules files say (docs/COOP-RULES.md)
		kFriendRun = 132,         // a friend -> server -> the host, reliable: a quest their game started, with what its aliases hold: the host's is to start it so (or, stopped, that it is over there)
		kFriendRunAnswer = 133,   // the host -> server -> that friend, reliable: whether its game did
		kPlayerMods = 140,        // server -> the others (and each one there, to the one who joined), reliable: that player's plugins
		kHostCommand = 141,       // the host's own game -> server: remove, ban or unban a player
		kRemoved = 142,           // server -> a player the host removed: why; the connection closes after it
		kHostInfo = 143,          // server -> the host's own game: the ban list, at its welcome and after each command
		kRules = 144,             // the host's own game -> server -> every game, that one too: the host's rules
		kBlowDamage = 145,        // both ways, reliable: what a blow of that player's does before it meets armor; the server names the player
		// 150 to 154: minds
		kNpcMinds = 150,          // both ways, reliable: what is on the minds of NPCs a game runs; the server names the runner (0: the session's, to a joiner)
		// 155 to 159: dragon attacks
		kDragonAttacks = 155,     // both ways, reliable: attacks a game's Story Manager started, or that are over; all that go on to a joiner
		kDragonStandDown = 156,   // server -> client, reliable: another player's attack is on where yours began: end yours
		kDragonWait = 157,        // both ways, reliable: how long until the next dragon may come, in days of the game; the server names the sender
		kDragonsUp = 158,         // both ways, reliable: dragons a game runs that fight now, held by no quest, or are held again, and ones a mound there raises; the server names the sender
		kTriggersDone = 160,  // server -> one game, reliable: the trigger areas the group has set off (to a joiner, an asker, and the host after its reset)
		kAskTriggers = 161,   // client -> server, reliable: send me those again (after a load)
		kHostTriggers = 162,  // host -> server, reliable: those its world remembers from before (its record), after its reset (kQuestReset)
		// 165 and 166: what an object's own script gives the player who uses it as it sets a quest's stage (docs/DESIGN.md
		// "Gifts of a quest's objects"): the Skull of Corruption from its pedestal, Auriel's Bow.
		kQuestGifts = 165,        // client -> server, reliable: our player got that; the host's game, with its world: every such gift it knows of
		kRemoteQuestGifts = 166,  // server -> the others: new ones; to a joiner or a game that asks for the quests, all of the session's
		kCrimeNews = 170,         // client -> server, reliable: our player's bounty in a hold changed, or they are in jail
		kRemoteCrimeNews = 171,   // server -> the others: that player's (never kept: news)
		kDuel = 175,              // client -> server, reliable: a duel asked for, answered or stopped
		kDuelNews = 176,          // server -> who it is about, or everyone, reliable: what became of a duel
		kHostRefs = 180,     // host -> server, reliable: its world's doors and locks from before this session (its record)
		kHostTraps = 181,    // host -> server, reliable: ... and its traps and claw doors
		kHostWorld = 182,    // host -> server, reliable: which world its is (a welcome, a load); server -> the host, that heard, and the others when it is another
		kHostForgot = 183,   // host -> server, reliable: doors, traps and trigger areas its game put back as they were made: no word on them any more
		kHostMarks = 184,    // host -> server, reliable: its world's pieces that uses switched or moved (UseMark), from its record
		kJoinRule = 185,          // the host's own game -> server: whether the host is asked before a player is let in
		kJoinWait = 186,          // server -> one who wants to join: the host is asked; a welcome or a refusal follows
		kJoinRequests = 187,      // server -> the host's own game: who waits for the host's answer, all of them, on each change
		kJoinAnswer = 188,        // the host's own game -> server: let one in, turn them away, or ban them
		kUseMarks = 195,     // server -> client, reliable: the pieces uses switched or moved, to one who joins or loads
		kPieceChanges = 196, // client -> server, reliable: kept pieces that changed here since a use moved them (UseEffects of no use)
		kPieceMarks = 197,   // server -> the others, reliable: ... the last words that changed so (UseMarks)
		kPuzzles = 198,      // client -> server, reliable: how a puzzle's things stand after a use, or in the host's world (Puzzles)
		kPuzzleWords = 199,  // server -> client, reliable: a group of them as the session has it, at each change and to one who joins or loads
		kRestAsk = 200,     // client -> server, reliable: our player would sleep or wait this many hours: ask the others
		kRestAnswer = 201,  // client -> server, reliable: our player's yes or no to the ask that stands (the asker's no gives it up)
		kRestSelf = 202,    // client -> server, reliable: what keeps our player from it now (a fight, a talk...), while an ask stands
		kRestDo = 203,      // client -> server, reliable: our player's rest began or ended, or our game moved the session's clock by it
		kRestState = 204,   // server -> each game, reliable: the ask as it stands, all of it, at every change (and to a joiner)
		kPing = 205,       // both ways, reliable: a player points something out; the server names who (never kept)
		kWaypoint = 206,   // both ways, reliable: a player's own custom map marker, placed, moved or gone; the server names whose
		kPingWord = 207,   // both ways, reliable: what a player's last ping means, that it is gone, or who is on their way to it; server -> a game: it passes them on
		kNpcUp = 208,      // both ways, reliable: a dead NPC a spell has up again in a game (its caster's), its health, and that it fell
		kChat = 210,              // client -> server, reliable: a line our player typed, to the whole session
		kRemoteChat = 211,        // server -> everyone in the session, the sender too (that is how it knows): who said it; never kept
		kChatRefused = 212,       // server -> its sender alone, reliable: a line that was not passed on, and why
		kFollowers = 215,       // client -> server, reliable: our player's followers, all of them, near them or not
		kFollowerOwners = 216,  // server -> everyone (and to a joiner), reliable: whose each follower is, all of them
		kAltars = 217,          // client -> server, reliable: what our player's uses laid on altars and took off them (AltarBatch), or what lies on the host's world's
		kRemoteAltars = 218,    // server -> everyone, reliable: what lies on them in the session, the sayer told too; all of them to one that asks
		kAskAltars = 219,       // client -> server, reliable: say them all (AltarAsk: at a join and after a load), and how old our world is; always answered
		kHover = 220,             // both ways, reliable: whether a player, or an NPC its game runs, hovers as a vampire lord does; the server names the player
		kNpcRace = 221,           // both ways, reliable: a script changed an NPC's race in a game, or gave it its own back; the server names the sender
		kNpcChanged = 225,        // both ways, reliable: a script has an NPC a game runs out of the world, something else in its place; the server names the runner
		kScene = 226,             // both ways, reliable: a scene of a shared quest a game plays, how far, and its cast; who leads it, and how far they are
		kNpcGuard = 227,          // both ways, reliable: a script took an NPC's protection off in a game, or put it on; the server names the sender
		kHealsRestored = 230,     // client -> server -> the healer's game alone, reliable: how much of each of its player's heals restored
		kDropBook = 232,   // server -> one game, or everyone, reliable: the id of the server's book of drops, new whenever it is emptied
		kDropsSaved = 233,  // client -> server, reliable: the drops it took that a save of its holds; server -> their owner: those of theirs, and those handed back to them
		kDropsLent = 234,   // server -> one game, reliable: its drops others took that no save of theirs holds yet (after its kDropRecord)
		kDropYours = 235,   // server -> one game, reliable: a drop it took, that its world lacks, and whose owner has left: into its own world
		kChallenge = 236,         // server -> one who says hello to a session with a password: a salt and a nonce to answer (JoinProof.h)
		kHouses = 240,            // client -> server, reliable: the houses our player owns, and who may use their chests (HouseClaim); after a welcome and at each change
		kHouseRights = 241,       // server -> one game, reliable: the houses closed to its player, and its player's own rule as the server has it (HouseRights)
		kHouseDefault = 242,      // the host's game -> server, reliable: who may use the chests of an owner who set nothing (HouseDefault)
		kHouseChests = 243,       // client -> server, reliable: which containers are in a house its player owns (HouseChestList)
		kHorses = 244,       // client -> server, reliable: our player's own horses, all of them
		kHorseOwners = 245,  // server -> everyone (and to a joiner), reliable: whose each horse is and who has it, all of them
		kHorseAsk = 246,     // client -> server, reliable: our player wants to ride a friend's horse, or is off it for good
		kHorseAnswer = 247,  // server -> the asker, reliable: whether they have it; and later, that they have it no more
		// Protocol 51: one side for the group (docs/DESIGN.md); 254 kept for it.
		kSideRows = 250,          // host -> server -> the others, and a joiner ahead of the quests, reliable: which quests make a story with two sides (none: the rule is off)
		kOwnSides = 251,          // client -> server, reliable: the side our own world is on in each story
		kSides = 252,             // server -> each game, reliable: the group's sides, and the stories this player stands apart in
		kSideAsk = 253,           // client -> server -> everyone, reliable: a player is about to choose
	};

	// A coordinate a game can hold: finite and within the range a float keeps whole units in.
	[[nodiscard]] inline bool InWorld(float a_v)
	{
		return std::isfinite(a_v) && std::fabs(a_v) < 16777216.0f;
	}

	// The fastest any actor goes, in units a second: a dragon in flight, by the game's data. A state that says more is read
	// as this much.
	inline constexpr float MOST_SPEED = 7400.0f;

	enum StateFlags : std::uint8_t
	{
		kNone = 0,
		kSneaking = 1 << 0,
		kSprinting = 1 << 1,
		kWeaponDrawn = 1 << 2,
		kJumping = 1 << 3,  // in the air: jumped, or falling
		kSwimming = 1 << 4,
		kMounted = 1 << 5,
		kFlying = 1 << 6,  // an NPC in flight (a dragon): its height and pitch are its own, not the ground's
		kUnderwater = 1 << 7,  // swimming with its head under water: its pitch is the one it swims at (Gait::DivePitch)
	};

	// A player's transform and movement, sampled on the owning client.
	struct PlayerState
	{
		std::uint32_t sequence = 0;  // increases per sample; receivers drop older ones
		// Interior cell form ID, or 0 when outside; worldspace form ID, or 0 when inside. Both 0: somewhere the reading
		// game lacks (a cell or worldspace of a plugin it doesn't have, FormTranslate.h): nowhere it can show them.
		std::uint32_t cell = 0;
		std::uint32_t worldspace = 0;
		float         x = 0, y = 0, z = 0;
		float         heading = 0;  // radians
		float         speed = 0;    // units/second, for picking walk/run animations
		std::uint8_t  flags = kNone;
		// The sender's clock when it was sampled, in ms (any start; it wraps after 49 days), so the receiver can
		// place it in time however late it came; 0 when not known.
		std::uint32_t sentMs = 0;
		// Travel relative to facing in 256ths of a turn (0 forward, 64 right, 128 back, 192 left), and the pitch the
		// player aims at, up (+) or down (-) in degrees.
		std::uint8_t direction = 0;
		std::int8_t  pitch = 0;

		[[nodiscard]] bool IsFinite() const
		{
			return InWorld(x) && InWorld(y) && InWorld(z) && Numbers::AllAngles(heading) && std::isfinite(speed);
		}

		bool operator==(const PlayerState&) const = default;
	};

	// PlayerState::direction from a fraction of a turn, and back.
	inline std::uint8_t PackDirection(float a_turns)
	{
		if (!std::isfinite(a_turns)) {
			return 0;
		}
		return static_cast<std::uint8_t>(std::lround((a_turns - std::floor(a_turns)) * 256.0f) & 0xFF);
	}
	inline float UnpackDirection(std::uint8_t a_direction)
	{
		return static_cast<float>(a_direction) / 256.0f;
	}

	// PlayerState::pitch from a pitch in degrees, held to a quarter turn either way.
	inline std::int8_t PackPitch(float a_degrees)
	{
		return std::isfinite(a_degrees) ? static_cast<std::int8_t>(std::clamp(std::lround(a_degrees), -90L, 90L)) : std::int8_t{ 0 };
	}

	// PlayerState::sentMs for a moment on the sender's steady clock (never 0, which means not known).
	inline std::uint32_t SentMs(std::chrono::steady_clock::time_point a_at)
	{
		const auto ms = static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(a_at.time_since_epoch()).count());
		return ms ? ms : 1;
	}

	// Whether a_ms is a later moment than a_than, both SentMs of one sender's clock, which starts over about every 49 days.
	// False when either is not known (0).
	[[nodiscard]] constexpr bool SentAfter(std::uint32_t a_ms, std::uint32_t a_than)
	{
		return a_ms != 0 && a_than != 0 && static_cast<std::int32_t>(a_ms - a_than) > 0;
	}

	struct Hello
	{
		std::uint32_t magic = MAGIC;
		std::uint16_t version = VERSION;
		std::uint32_t contentHash = 0;  // LoadOrderHash of the client's load order; a hello without plugins must match the session's
		std::string   name;
		// Random, kept on the player's PC: the server gives a player who comes back the same player
		// ID, so their own changes to the world are still known as theirs. 0 = none.
		std::uint64_t identity = 0;
		// The load order (plugin file names, in order: ComparedLoadOrder), which the session's plugin table is made of.
		// At most MAX_PLUGINS names in MAX_PLUGIN_LIST_BYTES (WritePlugins leaves the rest off); contentHash is over the
		// whole list all the same.
		std::vector<std::string> plugins;
		// The answer to the server's kChallenge, CHALLENGE_PROOF_SIZE bytes; empty in a hello that answers none. The password
		// itself is in no message. From the game the server runs in, to it alone: Server::Options::hostToken.
		std::vector<std::uint8_t> proof;

		bool operator==(const Hello&) const = default;
	};

	// The session's plugin table: the plugins that number every form ID on the wire, as Hello::plugins lays a load order
	// out (the full ones, LIGHT_PLUGINS, the light ones). The first player's load order, with the plugins each later
	// joiner brings added after the rest of their kind (FormIds::Extend), so an ID it gave never changes. Every game
	// translates its own form IDs to it and back by plugin name (common/FormIds.h, FormTranslate.h). The server sends it
	// to a joiner before the welcome, and to everyone in when it grows, on the reliable channel.
	struct PluginTable
	{
		std::vector<std::string> plugins;

		bool operator==(const PluginTable&) const = default;
	};

	// A player's load order as their hello gave it (kPlayerMods). None is sent for a hello without a list.
	struct PlayerMods
	{
		std::uint32_t            playerId = 0;
		std::vector<std::string> plugins;

		bool operator==(const PlayerMods&) const = default;
	};

	// The host's rules (kRules). The defaults are how a session without any is played.
	struct Rules
	{
		static constexpr std::uint8_t  OWN_DIFFICULTY = 0xFF;  // each player's own
		static constexpr std::uint8_t  MAX_DIFFICULTY = 5;     // 0 Novice to 5 Legendary, as the game numbers them
		static constexpr std::uint16_t MIN_DOWN = 15, MAX_DOWN = 600;

		bool          friendlyFire = false;
		bool          duels = false;  // two players may agree to a duel
		std::uint16_t downSeconds = 45;  // how long a player who is down waits for help
		bool          groupUp = true;    // with everybody down, they start again together at the last safe spot
		bool          menusRunOn = true;  // a menu doesn't stop its player's game: nobody is safe from a fight in one
		std::uint8_t  difficulty = OWN_DIFFICULTY;

		bool operator==(const Rules&) const = default;
	};

	// What a blow of a player's does with what each hand holds, as their own game reckons it (PlayerCharacter::GetDamage,
	// +739980: the weapon, its temper, their skill, perks and enchantments). Bare hands: their unarmed damage. Said with
	// friendly fire on, when it changes (kBlowDamage).
	struct BlowDamage
	{
		static constexpr float MOST = 100000.0f;

		std::uint32_t player = 0;  // the server's to set
		float         right = 0;
		float         left = 0;

		bool operator==(const BlowDamage&) const = default;
	};

	// What the game's detection reads of a player beyond where they are and whether they sneak (+41CD90, ID 26365), as their
	// own game has it, perks reckoned in (kSneakSelf; src/game/SneakRules.h). Said when it changes.
	struct SneakSelf
	{
		static constexpr float        MOST = 100000.0f;
		static constexpr std::uint8_t kUnseen = 1 << 0;     // invisible
		static constexpr std::uint8_t kLightFoot = 1 << 1;  // a perk has their running not heard
		static constexpr std::uint8_t kMoving = 1 << 2;     // on the move, as their own game's detection has it
		static constexpr std::uint8_t kRunning = 1 << 3;    // ... and as fast as a run
		static constexpr std::uint8_t kKinds = kUnseen | kLightFoot | kMoving | kRunning;

		std::uint32_t player = 0;       // the server's to set
		float         skill = 0;        // the sneak skill, as the game counts a player's
		float         noise = 1;        // how loud their movement is (Muffle: less)
		float         weight = 0;       // what they wear and hold weighs
		float         light = 0;        // how lit they are
		float         lightTimes = 1;   // perks on the light: times this ...
		float         lightPlus = 0;    // ... and this more
		float         moving = 1;       // perks on being seen moving: times this
		std::uint8_t  flags = 0;

		bool operator==(const SneakSelf&) const = default;
	};

	// What a player says of a duel (kDuel). player: whom they ask (kAsk), or whose question they answer (kYes, kNo); 0 for
	// kStop, which takes back what they asked and ends the duel they fight.
	enum class DuelWord : std::uint8_t
	{
		kAsk = 1,
		kYes = 2,
		kNo = 3,
		kStop = 4,
	};

	struct DuelSay
	{
		DuelWord      word = DuelWord::kStop;
		std::uint32_t player = 0;

		bool operator==(const DuelSay&) const = default;
	};

	// What became of it (kDuelNews), about first and second: who asked and who was asked, but for kWon the winner first.
	enum class DuelWhat : std::uint8_t
	{
		kAsked = 1,      // to the second: they are asked
		kWaits = 2,      // to the first: the question is out
		kRefused = 3,    // to the first
		kTakenBack = 4,  // to both: the first asks no more
		kNoAnswer = 5,   // to both: nobody answered in time
		kCannot = 6,     // to the first: not now (not allowed, busy, down, just refused)
		kBegan = 7,      // to everyone, as all that follow
		kWon = 8,        // the second went down
		kOver = 9,       // stopped, one left, or the host allows none any more
	};

	struct DuelNews
	{
		DuelWhat      what = DuelWhat::kOver;
		std::uint32_t first = 0;
		std::uint32_t second = 0;

		bool operator==(const DuelNews&) const = default;
	};

	[[nodiscard]] constexpr std::string_view Name(DuelWhat a_what)
	{
		constexpr std::string_view NAMES[]{ "?", "asked", "waits", "refused", "taken back", "no answer", "cannot", "began", "won", "over" };
		return static_cast<std::size_t>(a_what) < std::size(NAMES) ? NAMES[static_cast<std::size_t>(a_what)] : NAMES[0];
	}

	// What the host does about a player (kHostCommand). Only the host's own game is heard (Server::Options::hostIdentity).
	enum class HostAction : std::uint8_t
	{
		kKick = 1,   // playerId
		kBan = 2,    // playerId
		kUnban = 3,  // ban
	};

	struct HostCommand
	{
		HostAction    action = HostAction::kKick;
		std::uint32_t playerId = 0;
		std::uint64_t ban = 0;  // HostInfo::Ban::id

		bool operator==(const HostCommand&) const = default;
	};

	struct Removed
	{
		bool banned = false;

		bool operator==(const Removed&) const = default;
	};

	enum class HostResult : std::uint8_t
	{
		kNone,      // no command: the list alone
		kDone,
		kRefused,   // no such player or ban, or the host themself
		kNotSaved,  // done, but the ban list could not be written: it holds until the server stops
		kNotBanned, // removed, but there is nothing to ban them by, or the list is full
	};

	// Whether the host is asked before a player is let in (kJoinRule).
	struct JoinRule
	{
		bool ask = false;

		bool operator==(const JoinRule&) const = default;
	};

	// Those who wait for the host's answer (kJoinRequests), the first to ask first.
	inline constexpr std::size_t MAX_JOIN_WAITING = 8;
	// How many a host's transport and its Steam lobby hold: one who waits has a connection and is in the lobby, and takes none
	// of the players' own places.
	[[nodiscard]] constexpr std::size_t Seats(std::size_t a_players) { return a_players + MAX_JOIN_WAITING; }

	struct JoinRequests
	{
		struct Request
		{
			std::uint32_t number = 0;     // the request's own, never a player's
			std::string   name;           // as their game says it: anybody can call themselves anything
			std::string   account;        // their Steam account's name as this PC's Steam knows it ("": not known); never their Steam ID
			bool          steam = false;  // they come through Steam, which vouches for the account; by address nothing does
			std::optional<bool> steamFriend;  // the account is on the host's Steam friends list; none: by address, or not known yet
			bool away = false;  // their connection dropped a moment ago: an answer counts once they are back

			bool operator==(const Request&) const = default;
		};
		std::vector<Request> requests;

		bool operator==(const JoinRequests&) const = default;
	};

	enum class JoinVerdict : std::uint8_t
	{
		kLetIn = 1,
		kTurnAway = 2,
		kBan = 3,
	};

	struct JoinAnswer
	{
		std::uint32_t number = 0;  // JoinRequests::Request::number
		JoinVerdict   verdict = JoinVerdict::kTurnAway;

		bool operator==(const JoinAnswer&) const = default;
	};

	// Bans a kHostInfo carries, the newest first (the file may hold more: common/BanList.h).
	inline constexpr std::size_t MAX_BANS_SENT = 64;

	struct HostInfo
	{
		struct Ban
		{
			std::uint64_t id = 0;        // a salted hash (BanList::Entry::Id), never a Steam ID
			std::uint64_t bannedAt = 0;  // seconds since 1970
			std::string   name;          // "" once the server they were banned on has stopped

			bool operator==(const Ban&) const = default;
		};
		HostResult       result = HostResult::kNone;
		std::vector<Ban> bans;

		bool operator==(const HostInfo&) const = default;
	};

	// Who may use the chests of a player's houses (common/HouseBook.h).
	enum class HouseRule : std::uint8_t
	{
		kSession = 0,   // as the host set it for the session
		kEveryone = 1,
		kChosen = 2,    // the friends the owner chose
		kOwner = 3,     // nobody but the owner
	};
	inline constexpr std::uint8_t HOUSE_RULES = 4;
	inline constexpr std::size_t  MAX_HOUSES = 32;          // one player's
	inline constexpr std::size_t  MAX_HOUSE_CHOSEN = 64;
	inline constexpr std::size_t  MAX_HOUSES_CLOSED = 256;  // said to one player
	inline constexpr std::size_t  MAX_HOUSE_HELD = 64;      // one game's
	inline constexpr std::size_t  MAX_HOUSES_HELD = 256;    // all games', said to one player
	inline constexpr std::size_t  MAX_CLAIMS = 128;         // containers one player claims
	inline constexpr std::size_t  MAX_CLAIMED = 1024;       // all players' together

	// A container a player claims: theirs as a house is, with a rule of its own (never kSession).
	struct ChestClaim
	{
		std::uint32_t chest = 0;
		std::uint32_t house = 0;  // the house it is in, 0: in none
		HouseRule     rule = HouseRule::kOwner;
		bool          fresh = false;  // made in this session, and the server has not taken it yet: it may refuse

		bool operator==(const ChestClaim&) const = default;
	};

	// kHouses: all of it each time. The chosen are player IDs of the session, one who left too.
	struct HouseClaim
	{
		std::vector<std::uint32_t> houses;
		HouseRule                  rule = HouseRule::kSession;
		std::vector<std::uint32_t> chosen;
		std::vector<std::uint32_t> held;  // the containers in anybody's houses, or claimed, that a quest of this game needs (HouseRules::HoldsOpen)
		std::vector<ChestClaim>    claims;

		bool operator==(const HouseClaim&) const = default;
	};

	// kHouseChests: the containers in one cell of a house its player owns, each cell's as the player comes there.
	inline constexpr std::size_t MAX_HOUSE_CHESTS = 512;
	struct HouseChestList
	{
		std::uint32_t              house = 0;
		std::vector<std::uint32_t> chests;

		bool operator==(const HouseChestList&) const = default;
	};

	// kHouseRights: all of it each time.
	struct HouseRights
	{
		struct Closed
		{
			std::uint32_t house = 0;
			std::string   owner;  // the name of one who owns it

			bool operator==(const Closed&) const = default;
		};
		// A container somebody in the session claims.
		struct Claimed
		{
			std::uint32_t chest = 0;
			bool          closed = false;  // to the reader
			bool          ours = false;    // the reader claims it too, and the server knows
			std::string   owner;           // another who claims it; "": nobody else does

			bool operator==(const Claimed&) const = default;
		};
		enum class Why : std::uint8_t
		{
			kTaken = 0,  // another player claims it
			kHouse = 1,  // it is in another player's house
			kFull = 2,   // the session holds MAX_CLAIMED, or no more owners
		};
		static constexpr std::uint8_t WHY_COUNT = 3;
		// A claim of the reader's last word that was not taken.
		struct Refused
		{
			std::uint32_t chest = 0;
			Why           why = Why::kTaken;
			std::string   owner;  // whose it is

			bool operator==(const Refused&) const = default;
		};
		HouseRule                  session = HouseRule::kEveryone;  // the host's default: everyone or the owner alone
		HouseRule                  rule = HouseRule::kSession;      // the reader's own
		std::vector<std::uint32_t> chosen;
		std::vector<Closed>        closed;
		std::vector<std::uint32_t> held;  // the containers there that a quest of any game needs: open to everybody (HouseClaim::held)
		std::vector<Claimed>       claimed;
		std::vector<Refused>       refused;

		bool operator==(const HouseRights&) const = default;
	};

	struct HouseDefault
	{
		HouseRule rule = HouseRule::kEveryone;

		bool operator==(const HouseDefault&) const = default;
	};

	// What the host set for everyone in the session (SkyrimCoop.ini's iCatchUpXp and iShareCombatXp; common/CatchUpXp.h).
	struct SessionRules
	{
		std::uint8_t catchUpXp = 10;     // percent more skill XP for each level behind the players' average; 0: off
		std::uint8_t shareCombatXp = 0;  // percent of the others' combat skill XP each player gets too; 0: off

		bool operator==(const SessionRules&) const = default;
	};

	// Rules past what a host can set are read as the most there is.
	[[nodiscard]] constexpr SessionRules Clamped(SessionRules a_rules)
	{
		return { (std::min)(a_rules.catchUpXp, MAX_CATCH_UP_XP), (std::min)(a_rules.shareCombatXp, MAX_SHARE_COMBAT_XP) };
	}

	struct Welcome
	{
		std::uint32_t playerId = 0;
		std::uint64_t sessionId = 0;  // random per server run
		// The host's own game's player id; 0: none in the session (a dedicated server).
		std::uint32_t hostId = 0;
		SessionRules  rules;

		bool operator==(const Welcome&) const = default;
	};

	struct Reject
	{
		std::string reason;
	};

	struct PlayerJoined
	{
		std::uint32_t playerId = 0;
		std::string   name;

		bool operator==(const PlayerJoined&) const = default;
	};

	struct PlayerLeft
	{
		std::uint32_t playerId = 0;
	};

	// Another player's state, as the server passes it on.
	struct RemoteState
	{
		std::uint32_t playerId = 0;
		PlayerState   state;

		bool operator==(const RemoteState&) const = default;
	};

	struct Heartbeat
	{
		std::uint32_t token = 0;
	};

	// A hand (or the quiver, or the voice) holds something the sending game could not name to this one (a form made as
	// that game ran, or a mod's this game lacks), which is not the same as holding nothing: the one who shows it keeps
	// its own there (NpcGear::unnamed, PlayerLooks::unnamed).
	enum GearUnnamed : std::uint8_t
	{
		kRightUnnamed = 1 << 0,
		kLeftUnnamed = 1 << 1,
		kAmmoUnnamed = 1 << 2,
		kAllUnnamed = kRightUnnamed | kLeftUnnamed | kAmmoUnnamed,  // the hands and the quiver
		kVoiceUnnamed = 1 << 3,                                     // the voice too: a player's looks, an NPC's gear
		kAllLooksUnnamed = kAllUnnamed | kVoiceUnnamed,
	};

	// A piece of armor or clothing a player wears: its base form, the body slots it covers (BGSBipedObjectForm's mask; 0: not
	// said) and what it is made as. A game that lacks the piece reads id 0 with the rest kept (FormTranslate.h), and so puts
	// something of the base game there (StandInRules::InsteadOf). A form id alone is one whose slots are not said.
	struct Worn
	{
		enum Kind : std::uint8_t
		{
			kLight,
			kHeavy,
			kClothing,
			kKinds,
		};
		std::uint32_t id = 0;
		std::uint32_t slots = 0;
		std::uint8_t  kind = kClothing;

		Worn() = default;
		Worn(std::uint32_t a_id, std::uint32_t a_slots = 0, std::uint8_t a_kind = kClothing) :
			id(a_id), slots(a_slots), kind(a_kind) {}
		bool operator==(const Worn&) const = default;
		auto operator<=>(const Worn&) const = default;
	};

	// What a player's character looks like, as the others' stand-in of them shows it. Form ids in the session's numbering
	// (PluginTable): a race the reading game lacks reads 0, worn items it lacks keep only their slots, a held one it lacks reads 0
	// with its unnamed bit set (FormTranslate.h).
	struct PlayerLooks
	{
		std::uint32_t race = 0;  // TESRace form id; 0: not known
		// The race it takes its face from, where that is another (the record's NAM8): what a game that lacks a mod's race shows.
		std::uint32_t faceRace = 0;
		bool          female = false;
		float         weight = 0.0f;  // the body's weight, 0 to 100
		// The armor (and clothing) worn, at most MAX_WORN: more than a body has slots.
		std::vector<Worn> worn;
		// What each hand holds (a weapon, a staff, a spell, a scroll, a torch; a shield is worn armor, and the left hand
		// names it too), the ammunition, and the voice (the shout or power the player has ready); 0: none. A two-handed
		// object (a greatsword, a bow, a ritual spell) is the right hand's alone.
		std::uint32_t right = 0;
		std::uint32_t left = 0;
		std::uint32_t ammo = 0;
		std::uint32_t voice = 0;
		std::uint8_t  unnamed = 0;  // GearUnnamed bits, kAllLooksUnnamed at most

		[[nodiscard]] bool IsFinite() const { return std::isfinite(weight); }
		bool operator==(const PlayerLooks&) const = default;
	};

	// Another player's looks, as the server passes them on.
	struct RemoteLooks
	{
		std::uint32_t playerId = 0;
		PlayerLooks   looks;
		bool operator==(const RemoteLooks&) const = default;
	};

	// A reference's open state and lock, as the session knows them (docs/DESIGN.md, "Doors, locks and mechanisms"): a
	// door, a gate that opens like one, a chest's lock. refId is in the session's numbering (PluginTable); 0 is no
	// reference (one the reading game lacks reads 0, FormTranslate.h) and is never kept nor applied. A part a report
	// leaves kUnknown is not said: the receiver leaves that part as it is.
	struct RefState
	{
		enum Value : std::uint8_t
		{
			kNo = 0,
			kYes = 1,
			kUnknown = 2,  // not said: leave it as it is
		};
		// The lock's level, as the game numbers it (RE::LOCK_LEVEL): 0 very easy to 4 very hard, 5 needs its key.
		static constexpr std::uint8_t LEVEL_MAX = 5;
		static constexpr std::uint8_t LEVEL_UNKNOWN = 0xFF;

		std::uint32_t refId = 0;
		std::uint8_t  open = kUnknown;
		std::uint8_t  locked = kUnknown;
		std::uint8_t  lockLevel = LEVEL_UNKNOWN;
		// Who said it (set by the server; what a client sends carries none). 0: the session's word as kept, sent again
		// (to a joiner, or to a game that loaded a save).
		std::uint32_t playerId = 0;
		// The cell it stands in, as its reporter's game has it (0: not known, or one no plugin places): a game that does not
		// have the reference loaded, the host's, keeps the word by it (docs/DESIGN.md, "The world's record").
		std::uint32_t cell = 0;

		// The same state, whoever said it.
		[[nodiscard]] bool SameState(const RefState& a_other) const
		{
			return refId == a_other.refId && open == a_other.open && locked == a_other.locked && lockLevel == a_other.lockLevel;
		}
		[[nodiscard]] bool Says() const { return open != kUnknown || locked != kUnknown || lockLevel != LEVEL_UNKNOWN; }
		bool operator==(const RefState&) const = default;
	};

	// a_said laid over a_known: each part a_said says replaces a_known's, the rest stays (the reference is a_said's).
	[[nodiscard]] inline RefState MergeRefState(RefState a_known, const RefState& a_said)
	{
		a_known.refId = a_said.refId;
		a_known.playerId = a_said.playerId;
		if (a_said.open != RefState::kUnknown) {
			a_known.open = a_said.open;
		}
		if (a_said.locked != RefState::kUnknown) {
			a_known.locked = a_said.locked;
		}
		if (a_said.lockLevel != RefState::LEVEL_UNKNOWN) {
			a_known.lockLevel = a_said.lockLevel;
		}
		if (a_said.cell != 0) {
			a_known.cell = a_said.cell;
		}
		return a_known;
	}

	// Whether a state's parts are ones a game can say.
	[[nodiscard]] constexpr bool RefStateFits(const RefState& a_state)
	{
		return a_state.open <= RefState::kUnknown && a_state.locked <= RefState::kUnknown &&
		       (a_state.lockLevel <= RefState::LEVEL_MAX || a_state.lockLevel == RefState::LEVEL_UNKNOWN);
	}

	// The host's game's doors and locks from its world's record (kHostRefs).
	inline constexpr std::size_t MAX_HOST_REFS = 64;
	struct HostRefs
	{
		std::vector<RefState> states;

		bool operator==(const HostRefs&) const = default;
	};

	// Which world the host's game is in (kHostWorld): a number its saves keep, never 0.
	struct HostWorld
	{
		std::uint64_t world = 0;

		bool operator==(const HostWorld&) const = default;
	};

	// Doors, traps and trigger areas the host's game put back as they were made (kHostForgot).
	inline constexpr std::size_t MAX_HOST_FORGOT = 128;
	struct HostForgot
	{
		std::vector<std::uint32_t> refs;

		bool operator==(const HostForgot&) const = default;
	};

	// An item lent with a use: its base form (in the session's numbering) and how many the user held (at most 0xFFFF).
	struct LentItem
	{
		std::uint32_t base = 0;
		std::uint16_t count = 0;
		bool operator==(const LentItem&) const = default;
	};
	// The most items one use lends: what a mechanism's scripts name is a claw, a key, a gem or two.
	inline constexpr std::size_t MAX_LENT = 16;

	// A player used a mechanism: an activator such as a lever, a pull chain, a button, a rotating pillar or a claw door's
	// keyhole. refId in the session's numbering; playerId set by the server (kRemoteActivate), none in kActivate. seq is
	// the user's game's number for the use (from 1, rising), which its effects (UseEffects) name. lent: the items the
	// mechanism's own scripts name that the user held (a claw door's claw, a key, a soul gem), each at most once: the
	// stand-in that makes the use in another game holds them while it does, so a script that checks what its user carries
	// finds them there too. kind (protocol 41): kUse, a mechanism used (an activation); kTrigger, a trigger volume the user
	// walked into (docs/DESIGN.md "Trigger areas"): the others set it off through its scripts' OnTriggerEnter, never by an
	// activation, and it lends nothing. A use's seq and a trigger's are one count: their effects name either.
	struct Activation
	{
		enum Kind : std::uint8_t
		{
			kUse = 0,
			kTrigger = 1,
		};
		std::uint32_t         refId = 0;
		std::uint32_t         playerId = 0;
		std::uint32_t         seq = 0;
		std::vector<LentItem> lent;
		std::uint8_t          kind = kUse;
		bool operator==(const Activation&) const = default;
	};
	inline constexpr std::uint8_t ACTIVATION_KIND_MAX = Activation::kTrigger;

	// What a use did near its mechanism in the user's game, one thing each: an animation event played on a reference (an
	// activator's: the claw door's rings and its fall, a pillar's turn, a gate an activator raises), or a reference
	// enabled or disabled (a wall that opens a hidden way, a bridge put there). atMs: when, after the use, in the user's
	// game (at most 0xFFFF). event: the animation event's name (kAnim only; none otherwise).
	struct UseEffect
	{
		enum What : std::uint8_t
		{
			kAnim = 0,
			kEnable = 1,
			kDisable = 2,
		};
		std::uint32_t ref = 0;
		std::uint8_t  what = kAnim;
		std::uint16_t atMs = 0;
		std::string   event;
		std::uint32_t cell = 0;       // where it stands (0: none another game could name)
		bool          quest = false;  // a quest holds the reference: made now, never kept for later (its quest's own to catch up)
		bool operator==(const UseEffect&) const = default;
	};
	inline constexpr std::uint8_t USE_EFFECT_MAX = UseEffect::kDisable;
	inline constexpr std::uint8_t USE_EFFECT_QUEST = 0x80;  // beside `what` on the wire
	inline constexpr std::size_t  MAX_USE_EFFECTS = 32;  // in one message (a use's go in as many as it takes)
	inline constexpr std::size_t  MAX_ANIM_EVENT = 64;   // bytes of an animation event's name

	// A batch of what one use did (kUseEffects from the user's game, playerId 0; kRemoteUseEffects from the server, the
	// user's player id): the use's number (Activation::seq), its mechanism (0: one the reader lacks), and 1 to
	// MAX_USE_EFFECTS effects, in the order they happened.
	struct UseEffects
	{
		std::uint32_t          playerId = 0;
		std::uint32_t          seq = 0;
		std::uint32_t          mechanism = 0;
		std::vector<UseEffect> effects;
		bool operator==(const UseEffects&) const = default;
	};

	// The last word on a piece that uses switched or moved: enabled or not, and the last animation event played on it.
	struct UseMark
	{
		enum On : std::uint8_t
		{
			kUnknown = 0,
			kEnabled = 1,
			kDisabled = 2,
		};
		std::uint32_t ref = 0;
		std::uint32_t cell = 0;
		std::uint8_t  on = kUnknown;
		std::string   event;  // "" for none

		[[nodiscard]] bool Says() const { return on != kUnknown || !event.empty(); }
		bool               operator==(const UseMark&) const = default;
	};
	inline constexpr std::size_t MAX_USE_MARKS = 4096;     // kept, in a session and in a world's record
	inline constexpr std::size_t MAX_USE_MARK_BATCH = 32;  // in one message (kHostMarks, kUseMarks)
	// How a puzzle stands (docs/DESIGN.md, "Puzzles"): the state and the plain values of the scripts of the things a use moved, kept
	// whole (common/PuzzleBook.h). Never a form: what a script holds of the game's own things stays each game's.
	struct PuzzleValue
	{
		enum Kind : std::uint8_t
		{
			kBool = 0,
			kInt = 1,
			kFloat = 2,
		};
		std::string   name;
		std::uint8_t  kind = kBool;
		std::int32_t  whole = 0;    // kBool: 0 or 1; kInt
		float         real = 0.0f;  // kFloat

		[[nodiscard]] static PuzzleValue Of(std::string a_name, bool a_value) { return { std::move(a_name), kBool, a_value ? 1 : 0 }; }
		[[nodiscard]] static PuzzleValue Of(std::string a_name, std::int32_t a_value) { return { std::move(a_name), kInt, a_value }; }
		[[nodiscard]] static PuzzleValue Of(std::string a_name, float a_value) { return { std::move(a_name), kFloat, 0, a_value }; }
		bool                             operator==(const PuzzleValue&) const = default;
	};
	struct PuzzleScript
	{
		std::string              type;
		std::string              state;  // "" for the empty state
		std::vector<PuzzleValue> values;
		bool                     operator==(const PuzzleScript&) const = default;
	};
	struct PuzzlePart
	{
		std::uint32_t             ref = 0;
		std::uint32_t             cell = 0;
		std::vector<PuzzleScript> scripts;
		bool                      operator==(const PuzzlePart&) const = default;
	};
	struct PuzzleGroup
	{
		std::vector<PuzzlePart> parts;

		[[nodiscard]] const PuzzlePart* Find(std::uint32_t a_ref) const
		{
			const auto it = std::ranges::find(parts, a_ref, &PuzzlePart::ref);
			return it != parts.end() ? &*it : nullptr;
		}
		bool operator==(const PuzzleGroup&) const = default;
	};
	struct Puzzles
	{
		std::uint32_t playerId = 0;    // kPuzzleWords: whose use it was; 0: kept from before
		bool          record = false;  // kPuzzles: of the host's world's record, not a use's
		bool          moved = false;   // the things of it stood so, and have moved on since with no use: that word is out of force
		PuzzleGroup   group;
		bool          operator==(const Puzzles&) const = default;
	};
	inline constexpr std::size_t MAX_PUZZLES = 1024;         // groups kept, in a session and in a world's record
	inline constexpr std::size_t MAX_PUZZLE_PARTS = 16;      // things in a group
	inline constexpr std::size_t MAX_PUZZLE_SCRIPTS = 4;     // of a thing
	inline constexpr std::size_t MAX_PUZZLE_VALUES = 16;     // of a script
	inline constexpr std::size_t MAX_PUZZLE_NAME = 64;       // bytes of a script's, a state's or a variable's name
	inline constexpr std::size_t MAX_PUZZLE_BYTES = 8192;    // of a group in a message
	inline constexpr float       MAX_PUZZLE_REAL = 1.0e6f;   // a script's number, either way of nought: a turn, a time, a place

	// A name in small letters. The script machine takes no notice of case and gives whichever spelling it met first (doOnce, DoOnce,
	// DOONCE), so another game, or this one started anew, may spell it otherwise: said, kept and compared in small letters alone.
	[[nodiscard]] inline std::string PuzzleName(std::string_view a_name)
	{
		std::string out{ a_name };
		std::ranges::transform(out, out.begin(), [](char a_c) { return a_c >= 'A' && a_c <= 'Z' ? static_cast<char>(a_c - 'A' + 'a') : a_c; });
		return out;
	}

	// A name as the script machine has them: letters, digits, _ and : alone; small letters (PuzzleName).
	[[nodiscard]] inline bool PuzzleNameFits(std::string_view a_name)
	{
		return a_name.size() <= MAX_PUZZLE_NAME && std::ranges::all_of(a_name, [](char a_c) {
			return (a_c >= 'a' && a_c <= 'z') || (a_c >= '0' && a_c <= '9') || a_c == '_' || a_c == ':';
		});
	}

	// The most bytes a group takes in a message.
	[[nodiscard]] inline std::size_t PuzzleBytes(const PuzzleGroup& a_group)
	{
		std::size_t bytes = 16;
		for (const auto& part : a_group.parts) {
			bytes += 9;
			for (const auto& script : part.scripts) {
				bytes += 3 + script.type.size() + script.state.size();
				for (const auto& value : script.values) {
					bytes += 6 + value.name.size();
				}
			}
		}
		return bytes;
	}

	// Whether a script's number is one a message holds; no number at all is none.
	[[nodiscard]] inline bool PuzzleRealFits(float a_real) { return std::abs(a_real) <= MAX_PUZZLE_REAL; }

	// Whether a group is one a message holds: each thing, script and value named once and in bounds, and nothing in it unsaid.
	[[nodiscard]] inline bool PuzzleFits(const PuzzleGroup& a_group)
	{
		const auto once = [](const auto& a_list, auto a_of) {
			for (auto it = a_list.begin(); it != a_list.end(); ++it) {
				if (std::ranges::find(std::next(it), a_list.end(), std::invoke(a_of, *it), a_of) != a_list.end()) {
					return false;
				}
			}
			return true;
		};
		if (a_group.parts.empty() || a_group.parts.size() > MAX_PUZZLE_PARTS || !once(a_group.parts, &PuzzlePart::ref)) {
			return false;
		}
		for (const auto& part : a_group.parts) {
			if (part.ref == 0 || part.scripts.empty() || part.scripts.size() > MAX_PUZZLE_SCRIPTS || !once(part.scripts, &PuzzleScript::type)) {
				return false;
			}
			for (const auto& script : part.scripts) {
				if (script.type.empty() || !PuzzleNameFits(script.type) || !PuzzleNameFits(script.state) || script.values.size() > MAX_PUZZLE_VALUES ||
					!once(script.values, &PuzzleValue::name)) {
					return false;
				}
				for (const auto& value : script.values) {
					if (value.name.empty() || !PuzzleNameFits(value.name) || value.kind > PuzzleValue::kFloat || (value.kind == PuzzleValue::kBool && value.whole != 0 && value.whole != 1) ||
						(value.kind == PuzzleValue::kFloat && !PuzzleRealFits(value.real))) {
						return false;
					}
				}
			}
		}
		return PuzzleBytes(a_group) <= MAX_PUZZLE_BYTES;
	}

	struct UseMarks
	{
		std::vector<UseMark> marks;
		bool operator==(const UseMarks&) const = default;
	};

	[[nodiscard]] inline UseMark MarkOf(const UseEffect& a_effect)
	{
		UseMark mark{ .ref = a_effect.ref, .cell = a_effect.cell };
		if (a_effect.what == UseEffect::kAnim) {
			mark.event = a_effect.event;
		} else {
			mark.on = a_effect.what == UseEffect::kEnable ? UseMark::kEnabled : UseMark::kDisabled;
		}
		return mark;
	}

	// a_new over a_old, each part of its own.
	[[nodiscard]] inline UseMark MergeUseMark(UseMark a_old, const UseMark& a_new)
	{
		a_old.ref = a_new.ref;
		a_old.cell = a_new.cell != 0 ? a_new.cell : a_old.cell;
		a_old.on = a_new.on != UseMark::kUnknown ? a_new.on : a_old.on;
		if (!a_new.event.empty()) {
			a_old.event = a_new.event;
		}
		return a_old;
	}

	// a_mark without the parts a_parts says.
	[[nodiscard]] inline UseMark WithoutUseMark(UseMark a_mark, const UseMark& a_parts)
	{
		if (a_parts.on != UseMark::kUnknown) {
			a_mark.on = UseMark::kUnknown;
		}
		if (!a_parts.event.empty()) {
			a_mark.event.clear();
		}
		return a_mark;
	}

	// The server's answer to a report it did not take (kRefRefused), to the reporter alone: every report is answered, so
	// a game never waits for an echo that is not coming. refId and the parts reported (said*), why, and the session's
	// word on that reference now (session*: all kUnknown when it has none). refId in the session's numbering.
	struct RefRefusal
	{
		enum Reason : std::uint8_t
		{
			kBusy = 0,     // past that player's budget: report it again a little later
			kFull = 1,     // a new reference, and the session keeps MAX_REF_STATES already: it stays each game's own
			kRefused = 2,  // no reference, a runtime one, or a report that says nothing: never taken
		};
		static constexpr std::uint8_t REASON_MAX = kRefused;

		std::uint32_t refId = 0;
		std::uint8_t  reason = kBusy;
		std::uint8_t  saidOpen = RefState::kUnknown;
		std::uint8_t  saidLocked = RefState::kUnknown;
		std::uint8_t  saidLevel = RefState::LEVEL_UNKNOWN;
		std::uint8_t  sessionOpen = RefState::kUnknown;
		std::uint8_t  sessionLocked = RefState::kUnknown;
		std::uint8_t  sessionLevel = RefState::LEVEL_UNKNOWN;

		static RefRefusal Of(const RefState& a_said, Reason a_reason, const RefState* a_session)
		{
			RefRefusal out{ .refId = a_said.refId, .reason = a_reason, .saidOpen = a_said.open, .saidLocked = a_said.locked, .saidLevel = a_said.lockLevel };
			if (a_session) {
				out.sessionOpen = a_session->open;
				out.sessionLocked = a_session->locked;
				out.sessionLevel = a_session->lockLevel;
			}
			return out;
		}
		[[nodiscard]] RefState Said() const { return RefState{ .refId = refId, .open = saidOpen, .locked = saidLocked, .lockLevel = saidLevel }; }
		[[nodiscard]] RefState Session() const { return RefState{ .refId = refId, .open = sessionOpen, .locked = sessionLocked, .lockLevel = sessionLevel }; }
		bool operator==(const RefRefusal&) const = default;
	};

	// The most reference states the server keeps for a session: a long evening opens a few hundred doors; past this the
	// oldest word is not dropped, a new reference is refused (common/RefBook.h).
	inline constexpr std::size_t MAX_REF_STATES = 16384;

	// One thing about a shared quest (docs/DESIGN.md, "Quests"): a stage done, an objective's state, or the quest's end.
	// questId is in the session's numbering (PluginTable); an entry whose quest the reading game lacks is left out of
	// its batch (FormTranslate.h). What a stage or an objective is, is the quest's own numbering: the same in every game
	// that has the quest.
	struct QuestEntry
	{
		enum Kind : std::uint8_t
		{
			kStage = 0,      // stage `index` is done
			kObjective = 1,  // objective `index` is in state `value` (RE::QUEST_OBJECTIVE_STATE: 0 dormant to 5)
			kCompleted = 2,  // the quest is completed (index and value 0)
			kFailed = 3,     // the quest failed (index and value 0)
		};
		static constexpr std::uint8_t KIND_MAX = kFailed;
		static constexpr std::uint8_t OBJECTIVE_STATE_MAX = 5;

		// In a kQuestAnswer, why the session did not take it as new (value holds it).
		enum Answer : std::uint8_t
		{
			kSame = 0,     // the session had it already (nothing to pass on)
			kBusy = 1,     // past that player's budget: report it again a little later
			kFull = 2,     // the session keeps MAX_QUESTS quests (or MAX_QUEST_ENTRIES of this one) already
			kRefused = 3,  // no quest (0), a runtime one, a state out of range, or not the host's to say
		};
		static constexpr std::uint8_t ANSWER_MAX = kRefused;

		std::uint32_t questId = 0;
		std::uint8_t  kind = kStage;
		std::uint16_t index = 0;
		std::uint8_t  value = 0;
		// An objective: the quest's current stage in the game that read it, the stage its shown part holds at (a later
		// stage's own script may withdraw it, so a game at another stage does not show it from this word). 0 otherwise.
		std::uint16_t stage = 0;

		[[nodiscard]] bool SameThing(const QuestEntry& a_other) const { return questId == a_other.questId && kind == a_other.kind && index == a_other.index; }
		bool operator==(const QuestEntry&) const = default;
	};

	// A batch of quest entries: kQuests (a game's news, playerId 0), kQuestWorld (the host's world, its snapshot: playerId
	// 0), kRemoteQuests (the server's word, with the player
	// who said it; 0 for the session's word sent again: to a joiner, or after a load), kQuestAnswer (to the reporter
	// alone; each entry's value is its QuestEntry::Answer, so an objective's state is not said).
	struct QuestBatch
	{
		std::uint32_t           playerId = 0;
		std::vector<QuestEntry> entries;
		bool operator==(const QuestBatch&) const = default;
	};

	// What a quest a mod adds looks like (src/game/PlanRules.h, PrintOf): kQuestPlan, a game's own or the session's.
	struct QuestPrint
	{
		std::uint32_t questId = 0;
		std::uint64_t print = 0;
		bool operator==(const QuestPrint&) const = default;
	};
	inline constexpr std::uint64_t NO_PRINT = 0;  // from the server: it has no room to compare the quest, so nobody shares it. No quest's own number
	struct QuestPlan
	{
		std::vector<QuestPrint> entries;
		bool operator==(const QuestPlan&) const = default;
	};
	inline constexpr std::size_t MAX_QUEST_PLAN = 100;     // in a message
	inline constexpr std::size_t MAX_QUEST_PRINTS = 8192;  // in a session

	// One rule of a co-op rules file, its quest found (src/game/ModRules.h): kQuestRules.
	struct QuestRule
	{
		static constexpr std::uint8_t WORDS = 18;     // CoopRules::Word::kCount
		static constexpr std::uint8_t MAX_WARN = 30;  // CoopRules::MAX_WARN
		static constexpr std::uint8_t WARN = 10;      // seconds, unless the file says

		std::uint32_t questId = 0;
		std::uint16_t first = 0;
		std::uint16_t last = 0;
		std::uint8_t  word = 0;  // CoopRules::Word
		std::uint8_t  warn = 0;
		bool          all = false;  // the whole quest, not a range that happens to hold every stage
		bool operator==(const QuestRule&) const = default;
	};
	struct QuestRuleSet
	{
		bool                   first = false;  // begins the set again
		std::vector<QuestRule> rules;
		bool operator==(const QuestRuleSet&) const = default;
	};
	inline constexpr std::size_t MAX_QUEST_RULES = 100;           // in a message
	inline constexpr std::size_t MAX_SESSION_QUEST_RULES = 8000;  // in a session: CoopRules::MAX_SESSION_RULES

	// A story with two sides, of which the group takes one (docs/DESIGN.md, "One side for the group"): what a quest, or a
	// stage of it, is in it. kSideRows is every mark of every story; none at all: each game's quests are judged as without.
	struct SideMark
	{
		enum Kind : std::uint8_t
		{
			kPart = 0,     // the quest is of the story: of one side or of both (its stage says nothing)
			kCommitA = 1,  // this stage done: the player is on side A
			kCommitB = 2,
			kToA = 3,      // this stage done after the other side's commit: they changed to side A
			kToB = 4,
			kNotice = 5,   // the last stage before the choice
			kCrown = 6,    // the last stage before a change of sides is possible
			kBringA = 7,   // this stage takes a player of no side to side A, in a game that never started the quest
			kBringB = 8,
			kKinds = 9,
		};
		std::uint8_t  story = 0;  // below MAX_SIDE_STORIES
		std::uint8_t  kind = kPart;
		std::uint16_t stage = 0;
		std::uint32_t questId = 0;
		bool operator==(const SideMark&) const = default;
	};
	struct SideRows
	{
		bool                  first = false;  // begins the set again
		std::vector<SideMark> marks;
		bool operator==(const SideRows&) const = default;
	};
	inline constexpr std::size_t MAX_SIDE_MARKS = 100;           // in a message
	inline constexpr std::size_t MAX_SESSION_SIDE_MARKS = 2000;  // in a session
	inline constexpr std::size_t MAX_SIDE_STORIES = 32;

	// The side a game's own world is on in each story (kOwnSides): said when its world is another (a welcome, a load, the
	// rows new: base), and when a commit is made there. Every story below the last one named and not named itself: none.
	enum Side : std::uint8_t
	{
		kNoSide = 0,
		kSideA = 1,
		kSideB = 2,
		kBothSides = 3,  // a world that took both before there was a rule: it is with whichever the group has
	};
	struct OwnSide
	{
		std::uint8_t story = 0;
		std::uint8_t side = kNoSide;
		bool operator==(const OwnSide&) const = default;
	};
	struct OwnSides
	{
		std::uint32_t        turn = 0;  // counts a game's words; the answer names the last one heard
		bool                 base = false;
		std::vector<OwnSide> sides;
		bool operator==(const OwnSides&) const = default;
	};

	// The group's sides, to each game its own copy (kSides): every story the group has a side in, or anybody stands apart in.
	struct GroupSide
	{
		std::uint8_t  story = 0;
		std::uint8_t  side = kNoSide;  // the group's
		bool          apart = false;   // this player's game keeps the story to itself
		std::uint32_t by = 0;          // the player who chose it in this session; 0: it was so in the host's world
		bool          split = false;   // somebody, this player or another, stands apart in it, or did in this session
		bool operator==(const GroupSide&) const = default;
	};
	struct Sides
	{
		std::uint32_t          turn = 0;
		std::vector<GroupSide> sides;
		bool operator==(const Sides&) const = default;
	};

	// A player is about to choose (kSideAsk): from the game that reached the stage before it (playerId 0), then to everyone.
	struct SideAsk
	{
		std::uint32_t playerId = 0;
		std::uint8_t  story = 0;
		bool          crown = false;  // the group has a side already, and this could change it
		bool operator==(const SideAsk&) const = default;
	};

	// The host's world is new (kQuestReset): from the host, empty; from the server, to the others and back to the host, the host's player id.
	struct QuestReset
	{
		std::uint32_t playerId = 0;
		bool operator==(const QuestReset&) const = default;
	};

	// A shared quest's reward (docs/DESIGN.md, "Quests", "Rewards"): an item our player got from nothing in a conversation
	// for that quest, and how many. kQuestReward from the player who got it (playerId 0), kRemoteQuestReward from the
	// server to the others (that player's id). Never kept: a game that joins later gets only rewards said after.
	struct QuestReward
	{
		std::uint32_t playerId = 0;
		std::uint32_t questId = 0;
		std::uint32_t itemId = 0;
		std::uint32_t count = 0;  // 1 to MAX_REWARD_COUNT
		bool operator==(const QuestReward&) const = default;
	};
	inline constexpr std::uint32_t MAX_REWARD_COUNT = 1'000'000;

	// One alias of a quest, a reference alias or a location alias, as the host's game holds it filled (docs/DESIGN.md,
	// "Quests", "Runs and aliases"). aliasId is the quest's own numbering (the same in every game that has the quest);
	// refId is a form in the session's numbering, and only with kRef (a reference) or kLoc (a location).
	struct AliasFill
	{
		enum Kind : std::uint8_t
		{
			kEmpty = 0,    // the alias holds nothing (an optional one the quest did not fill, or one a script cleared)
			kRef = 1,      // a reference alias that holds refId, a reference of the load order
			kRuntime = 2,  // it holds a form the host's game made as it ran (a created alias's actor): no other game has it
			kUnknown = 3,  // it holds a form of a plugin the reading game lacks (FormTranslate.h), or one the host's game could
			               // not read (a location while the engine's layout is not confirmed there): that game's own pick stays
			kLoc = 4,      // a location alias that holds refId, a location of the load order
		};
		static constexpr std::uint8_t KIND_MAX = kLoc;

		std::uint32_t aliasId = 0;
		std::uint32_t refId = 0;
		std::uint8_t  kind = kEmpty;
		bool operator==(const AliasFill&) const = default;
	};

	// A run of a quest: the host's game started a shared quest or a radiant job (a run, numbered by the host's game, never
	// twice in its session), read the references its aliases hold (kFilled, with them; again whenever they change), or
	// stopped a radiant job (kStopped). kQuestRun from the host (playerId 0), kRemoteQuestRun from the server (the host's
	// player id; 0 for the session's word sent again: to a joiner, or after a load).
	struct QuestRun
	{
		enum Flags : std::uint8_t
		{
			kFresh = 1 << 0,    // a radiant job begun (again): the quest's stages of an earlier run are not this run's
			kFilled = 1 << 1,   // fills holds the references the quest's reference aliases hold now
			kStopped = 1 << 2,  // the radiant job stopped: the run is over (its stages go with it)
		};
		static constexpr std::uint8_t FLAGS_ALL = kFresh | kFilled | kStopped;

		std::uint32_t          playerId = 0;
		std::uint32_t          questId = 0;
		std::uint32_t          run = 0;
		std::uint8_t           flags = 0;
		std::vector<AliasFill> fills;  // with kFilled only, by alias id, at most MAX_ALIAS_FILLS
		bool operator==(const QuestRun&) const = default;
	};
	// A thing an object's own script gave the player who used it, in the one stack in which it set a stage of a shared quest.
	inline constexpr std::size_t MAX_QUEST_GIFTS = 64;
	struct QuestGift
	{
		enum Flag : std::uint8_t
		{
			kFromAlias = 1 << 0,  // a reference made as the game ran, held by an alias of the quest: each game gives its own
			kItself = 1 << 1,     // the placed reference itself was given
			kKnownFlags = kFromAlias | kItself,
		};

		std::uint32_t questId = 0;
		std::uint16_t stage = 0;
		std::uint32_t itemId = 0;  // its base, or the list it is drawn from
		std::uint32_t count = 1;
		std::uint32_t giver = 0;   // the object, 0 when it has no ID of a plugin's
		std::uint32_t placed = 0;  // the reference it is: put in the world for them (Volendrung), or with kItself given (the Skull)
		std::uint8_t  flags = 0;
		bool operator==(const QuestGift&) const = default;
	};

	struct QuestGifts
	{
		std::uint32_t          playerId = 0;   // kRemoteQuestGifts: whose; 0 for the session's past
		bool                   past = false;   // what the host's world holds from before
		std::vector<QuestGift> gifts;
		bool operator==(const QuestGifts&) const = default;
	};

	// kFriendRun is a QuestRun too: the friend's player id (0 from their game), a number of their game's own, and kFilled with
	// the fills, or kStopped. What the host's game made of it (kFriendRunAnswer): playerId is the friend's.
	struct FriendRunAnswer
	{
		enum Answer : std::uint8_t
		{
			kTaken = 0,        // it started the quest so: its run follows, and is the session's
			kRunsHere = 1,     // the quest runs in the host's game already: its run is the session's
			kNotShared = 2,    // the host's game lacks the quest, or doesn't share it
			kEnded = 3,        // a story the host's world has finished
			kFar = 4,          // its start would move the host's player, and the friend is elsewhere
			kCannotFill = 5,   // the host's game lacks what the friend's aliases hold, or can't give it
			kGameRefused = 6,  // the engine would not start it
			kNotNow = 7,       // no host's game, or it was in the middle of something too long
		};
		static constexpr std::uint8_t ANSWER_MAX = kNotNow;

		std::uint32_t playerId = 0;
		std::uint32_t questId = 0;
		std::uint32_t run = 0;
		std::uint8_t  answer = kTaken;
		bool operator==(const FriendRunAnswer&) const = default;
	};
	// The most aliases a run names (a quest has a few dozen at most; the radiant trackers a few hundred, and those are
	// untyped, never shared): past it the rest are each game's own picks.
	inline constexpr std::size_t MAX_ALIAS_FILLS = 256;

	// A line said in a player's conversation (docs/DESIGN.md, "Conversations"): one response of what the NPC they talk
	// with says (its subtitle as the talker's game shows it, and the recording it plays), or the topic the player picked
	// (their own line: Skyrim's player is not voiced). kLine from the talker (playerId 0), kRemoteLine from the server
	// (the talker's player id). kEnd says the talker's line of that number ended there (the talker skipped it, or the
	// conversation was left): a reader still playing it ends it too. Since protocol 40 also a line said near the sender's
	// player by an NPC its game runs, out of any talk (kNear).
	struct Line
	{
		enum Kind : std::uint8_t
		{
			kSay = 0,
			kEnd = 1,
		};
		enum Speaker : std::uint8_t
		{
			kTalker = 0,  // the talking player themselves (the topic they picked): their stand-in says it
			kRef = 1,     // a reference (the NPC): `speaker`, or none the reader has (0), when `name` shows who it was
			kNear = 2,    // an NPC the sender's game runs, said near its player out of any talk (a hello, chatter, a
			              // combat taunt, a scene's line): `speaker`; a kSay only (no end: each game ends it by its length)
		};
		std::uint32_t playerId = 0;
		std::uint8_t  kind = kSay;
		std::uint8_t  speakerKind = kRef;
		std::uint32_t speaker = 0;   // with kRef: the reference saying it; 0 for one the reader's game lacks
		std::uint32_t info = 0;      // the dialogue response's info (TESTopicInfo); 0: not known, or the reader lacks it
		std::uint8_t  response = 0;  // its response number, from 1; 0: not known
		std::uint32_t seq = 0;       // the talker's number for the line, from 1, rising; kEnd names the line it ends
		std::string   name;          // with kRef: the speaker's name as the talker's game shows it, for a reader without it
		std::string   text;          // with kSay: what is said, never blank
		std::string   voice;         // with kSay: the recording's path under Data (Sound\Voice\...); empty: none
		bool operator==(const Line&) const = default;
	};
	// A line's text, a speaker's name and a recording's path at most (bytes of UTF-8: a response is a sentence or three,
	// some languages take three bytes a character; a path is at most Windows' 260 characters).
	inline constexpr std::size_t MAX_LINE_TEXT = 1024;
	inline constexpr std::size_t MAX_SPEAKER_NAME = 128;
	inline constexpr std::size_t MAX_VOICE_PATH = 260;

	// Text chat (common/ChatText.h has the rules a text keeps; the server passes on nothing else).
	inline constexpr std::size_t MAX_CHAT_TEXT = 800;  // bytes: ChatText::MAX_CHARACTERS of UTF-8, up to four each

	// A line our player typed. `number` is the sender's own, from 1: a refusal names it.
	struct ChatSay
	{
		std::uint32_t number = 0;
		std::string   text;
		bool operator==(const ChatSay&) const = default;
	};

	struct ChatLine
	{
		std::uint32_t playerId = 0;
		std::string   text;
		bool operator==(const ChatLine&) const = default;
	};

	struct ChatRefusal
	{
		enum Reason : std::uint8_t
		{
			kTooFast = 0,
			kNotAllowed = 1,  // the text breaks the rules: only a game changed by hand sends one
		};
		std::uint32_t number = 0;
		std::uint8_t  reason = kTooFast;
		bool operator==(const ChatRefusal&) const = default;
	};

	// Our player talks with an NPC (on), said when the conversation starts and again every few seconds while it goes on,
	// or no longer (off). The server keeps one talker for each NPC and answers each "on" with who that is (TalkAnswer).
	struct Talk
	{
		std::uint32_t ref = 0;  // the NPC
		bool          on = true;
		bool operator==(const Talk&) const = default;
	};

	// Who talks with an NPC, to the player who asked: themselves (it is theirs), or another player (busy: their game
	// ends its own talk with it).
	struct TalkAnswer
	{
		std::uint32_t ref = 0;
		std::uint32_t holderId = 0;
		bool operator==(const TalkAnswer&) const = default;
	};

	// A game's clock and weather (kClock, playerId 0; kRemoteClock, the clock owner's player id). Its forms are the
	// worldspace the sender stands in outside (0: inside, or a place the reader's game lacks) and the weather there (0:
	// none said, or one the reader's game lacks); a reader forces no weather from a report without both.
	struct ClockState
	{
		std::uint32_t playerId = 0;
		float         gameHour = 0.0f;    // GameHour, 0 to under 24
		float         daysPassed = 0.0f;  // GameDaysPassed: tells a long sleep from a short one, and a load from both
		float         timeScale = 0.0f;   // TimeScale: game seconds per real second (0 stands time still)
		std::uint32_t worldspace = 0;
		std::uint32_t weather = 0;
		bool operator==(const ClockState&) const = default;
	};
	// The most days a clock may say (a save of years of play is a few thousand) and the largest timescale (mods offer a
	// few hundred at most): a number past either is no game's.
	inline constexpr float MAX_DAYS_PASSED = 1.0e6f;
	inline constexpr float MAX_TIME_SCALE = 100000.0f;

	// A friend's weather magic (kWeatherAsk, playerId 0; kRemoteWeatherAsk to the clock owner, the asker's player id):
	// set this weather under the sky of this worldspace (held: as an override, until a release), or let go of the one
	// this player asked before (release: no forms).
	struct WeatherAsk
	{
		std::uint32_t playerId = 0;
		std::uint32_t worldspace = 0;  // the sky the asker stands under (ClockRules::SkyWorld)
		std::uint32_t weather = 0;
		bool          held = false;
		bool          release = false;
		bool operator==(const WeatherAsk&) const = default;
	};

	// The most entries in one batch (a few hundred bytes: one reliable packet).
	inline constexpr std::size_t MAX_QUEST_BATCH = 64;
	// The most quests the server keeps for a session (Skyrim and its DLC have about 1,400 quests; mods add more), and
	// the most entries (stages, objectives, its end) it keeps of one quest (a quest has a few dozen stages at most).
	// Past either, a new one is refused (kFull), never the oldest dropped.
	inline constexpr std::size_t MAX_QUESTS = 4096;
	inline constexpr std::size_t MAX_QUEST_ENTRIES = 512;

	// A name the player gave the item (a renamed sword), in bytes of UTF-8.
	inline constexpr std::size_t MAX_ITEM_NAME_LENGTH = 128;
	// The highest soul a soul gem holds (Skyrim's SOUL_LEVEL: none, petty, lesser, common, greater, grand).
	inline constexpr std::uint8_t MAX_SOUL = 5;

	// One effect of an enchantment a player made at a table: the magic effect's form, how strong, how wide (feet), how long
	// (seconds), exactly and in the order they stand in: so the game itself tells whether two are one. The limits are far past what a player reaches by the game's own means; an item past them stays its owner's.
	struct MadePart
	{
		std::uint32_t effect = 0;
		float         magnitude = 0;
		std::uint32_t area = 0;
		std::uint32_t duration = 0;

		bool operator==(const MadePart&) const = default;
	};
	inline constexpr std::size_t   MAX_MADE_PARTS = 8;
	inline constexpr float         MAX_MADE_MAGNITUDE = 10000.0f;
	inline constexpr std::uint32_t MAX_MADE_AREA = 1000;
	inline constexpr std::uint32_t MAX_MADE_DURATION = 10000;
	inline constexpr float         MAX_MADE_CHARGE = 65535.0f;  // as much as an item's most (DroppedItem::enchantmentMax)

	[[nodiscard]] inline bool MadePartHolds(const MadePart& a_part)
	{
		return a_part.effect != 0 && std::isfinite(a_part.magnitude) && a_part.magnitude >= 0.0f && a_part.magnitude <= MAX_MADE_MAGNITUDE && a_part.area <= MAX_MADE_AREA &&
		       a_part.duration <= MAX_MADE_DURATION;
	}
	// Whether a made enchantment is one that may be given: none, or up to MAX_MADE_PARTS effects within the limits.
	[[nodiscard]] inline bool MadeHolds(std::span<const MadePart> a_made)
	{
		return a_made.size() <= MAX_MADE_PARTS && std::ranges::all_of(a_made, MadePartHolds);
	}
	// What makes an item of a chest another one than a fresh one of its base (protocol 54; docs/DESIGN.md, "Containers and loot"):
	// what a player smithed, enchanted, poisoned, filled, named or brewed. None of it: a plain one.
	struct ItemMarks
	{
		float                 health = -1.0f;      // tempered (above 1); -1: not
		std::uint32_t         enchantment = 0;     // of a plugin's, on the item itself (not its base's); 0: none
		std::uint16_t         enchantmentMax = 0;  // ... and the charge it holds at most
		float                 charge = -1.0f;      // a weapon's charge left; -1: full, or no enchantment
		std::uint32_t         poison = 0;          // a plugin's poison on a weapon; 0: none
		std::uint32_t         poisonCount = 0;     // ... or of a brewed one: the hits it has left (at most 65535)
		std::uint8_t          soul = 0;            // a soul gem's, 0 (none) .. MAX_SOUL
		std::string           name;                // one the player gave it
		std::vector<MadePart> made;                // an enchantment its player made, or what a brew does (its base is the plugin's brew form)
		std::vector<MadePart> poisonMade;          // a brewed poison on it, by what it does; poison is 0 then

		bool operator==(const ItemMarks&) const = default;
		[[nodiscard]] bool Plain() const { return *this == ItemMarks{}; }
	};

	// Whether marks are some a game could have: every number within the limits, one enchantment and one poison at most.
	[[nodiscard]] inline bool MarksHold(const ItemMarks& a_marks)
	{
		const auto amount = [](float a_v) { return a_v == -1.0f || (std::isfinite(a_v) && a_v >= 0.0f && a_v < 1.0e6f); };
		const bool poisoned = a_marks.poison != 0 || !a_marks.poisonMade.empty();
		return amount(a_marks.health) && amount(a_marks.charge) && a_marks.soul <= MAX_SOUL && a_marks.name.size() <= MAX_ITEM_NAME_LENGTH && MadeHolds(a_marks.made) &&
		       MadeHolds(a_marks.poisonMade) && (a_marks.made.empty() || (a_marks.enchantment == 0 && a_marks.charge <= MAX_MADE_CHARGE)) &&
		       (a_marks.poison == 0 || a_marks.poisonMade.empty()) && poisoned == (a_marks.poisonCount != 0) && a_marks.poisonCount <= 0xFFFF;
	}

	// The marks as a number, 0 for a plain item: two stacks of a base with the same number are the same thing to a chest. Left out
	// is what use changes, a charge and a poison's hits (as HouseRules::Mark). By this game's numbering of the forms: never sent.
	[[nodiscard]] inline std::uint64_t MarkKey(const ItemMarks& a_marks)
	{
		auto same = a_marks;
		same.charge = -1.0f;
		same.enchantmentMax = 0;
		same.poisonCount = 0;
		if (same.Plain()) {
			return 0;
		}
		std::uint64_t hash = 0xCBF29CE484222325ull;  // FNV-1a
		const auto    number = [&](std::uint32_t a_value) {
			for (int i = 0; i < 4; ++i) {
				hash = (hash ^ static_cast<std::uint8_t>(a_value >> (8 * i))) * 0x100000001B3ull;
			}
		};
		const auto list = [&](const std::vector<MadePart>& a_list) {
			number(static_cast<std::uint32_t>(a_list.size()));
			for (const auto& part : a_list) {
				number(part.effect);
				number(std::bit_cast<std::uint32_t>(part.magnitude));
				number(part.area);
				number(part.duration);
			}
		};
		number(same.health > 1.0f ? static_cast<std::uint32_t>(same.health * 100.0f + 0.5f) : 0);
		number(same.enchantment);
		number(same.poison);
		number(same.soul);
		number(static_cast<std::uint32_t>(same.name.size()));
		for (const char c : same.name) {
			number(static_cast<std::uint8_t>(c));
		}
		list(same.made);
		list(same.poisonMade);
		return hash != 0 ? hash : 1;
	}

	// One move of loot (docs/DESIGN.md, "Containers and loot"): a player took `count` of the item `itemId` from the
	// container or body `holderId`, or put them into it; or the holder was emptied. Forms in the session's numbering; an
	// entry whose holder or item the reading game lacks is left out of its batch (FormTranslate.h).
	struct LootEntry
	{
		enum Kind : std::uint8_t
		{
			kTake = 0,     // `count` of the item went from the holder to the player who made the move
			kPut = 1,      // `count` of the item went from that player into the holder
			kEmptied = 2,  // the holder holds nothing the session shares in the sender's game (itemId 0); `count` is the
			               // sender's ledger as of then (the first number it had not made), so a later put stays
			kPick = 3,     // a take out of a living person's pockets (the pickpocket menu)
			kPlant = 4,    // a put into them
		};
		static constexpr std::uint8_t KIND_MAX = kPlant;

		[[nodiscard]] constexpr bool Pocket() const { return kind == kPick || kind == kPlant; }
		[[nodiscard]] constexpr bool Puts() const { return kind == kPut || kind == kPlant; }

		// In a kLootAnswer, why the session did not take it.
		enum Answer : std::uint8_t
		{
			kBusy = 0,     // past that player's budget: report it again a little later
			kFull = 1,     // the session's log holds MAX_LOOT_LOG moves already: it stays the reporter's game's own
			kRefused = 2,  // no holder, no item, a runtime form, a count out of range: never taken
			kClosed = 3,   // at a chest of a house that lets this player no longer in: what they did there is to be undone
		};
		static constexpr std::uint8_t ANSWER_MAX = kClosed;

		std::uint32_t number = 0;    // kRemoteLoot: the session's number for it (1 up); 0 otherwise
		std::uint32_t playerId = 0;  // kRemoteLoot: who made it; 0 otherwise
		std::uint32_t tag = 0;       // the reporting game's own name for the move, carried back as it was in its echo and
		                             // its answer: the reporter knows its moves by it (a form may come back as 0)
		std::uint32_t holderId = 0;
		std::uint32_t itemId = 0;
		std::uint32_t count = 0;
		// Not 0: holderId is that player's spawn (its game's own runtime reference, an NPC made as it ran, never
		// translated; NpcSync's spawn key), shown in every other game by its copy of the spawn (protocol 43).
		std::uint32_t spawner = 0;
		// Whom the items were stolen from (an NPC's or a faction's form ID, in the session's numbering), 0: nobody, or someone
		// the other side lacks (protocol 49). A take's: the stack taken was marked so, and the others take that one.
		std::uint32_t stolenFrom = 0;
		// The house whose chest the holder is (protocol 51), 0: none, or the sender doesn't know one.
		std::uint32_t house = 0;
		// It tells the others that a load undid a move of before (Ledger::TakeBack): no hand of a player's made it. What was
		// taken from a chest goes back into it, closed to that player by now or not.
		bool          undo = false;
		// A take of what its player made and had put there, as the chest closed to them (protocol 54): it comes back to them, and goes
		// from every copy, the owner's too.
		bool          back = false;
		std::uint8_t  kind = kTake;
		std::uint8_t  answer = kBusy;  // kLootAnswer only
		// Which life of a levelled NPC the holder was in the game that made the move (Roll::life; 0 for any other holder;
		// protocol 50): what was taken from its body is not taken from the next one's. ANY_LIFE: not known (read from a save).
		std::uint32_t life = 0;
		static constexpr std::uint32_t ANY_LIFE = 0xFFFFFFFF;
		// What makes the item that one and not a plain one of itemId (protocol 54): a take's is of such a stack alone, never of a
		// plain one in its place. None in pockets, on a spawn's body or in an emptied marker.
		ItemMarks marks;

		bool operator==(const LootEntry&) const = default;
	};

	// A batch of loot moves: kLoot (a game's own, in the order made), kRemoteLoot (the session's, numbered; `ask` is the
	// kAskLoot it answers as a catch-up, 0 for a move passed on as it came), kLootAnswer (to the reporter alone, each with
	// its answer).
	struct LootBatch
	{
		std::uint32_t          ask = 0;
		std::vector<LootEntry> entries;
		bool operator==(const LootBatch&) const = default;
	};

	// kAskLoot: the moves of the log `logId` from `from` on (a game's ledger: what its world holds already). A log id that
	// is not the server's (0: none; another session's) is answered from the first move. `ask` names it (never 0): its
	// catch-up and its end carry it, so a game tells the answer to its newest ask from the answers to the asks it made
	// before (the server owes a game one ask at most, the newest: an older one it replaced is never answered).
	struct LootAsk
	{
		std::uint32_t ask = 1;
		std::uint64_t logId = 0;
		std::uint32_t from = 1;
		bool operator==(const LootAsk&) const = default;
	};

	// kLootCaughtUp: every move from `from` on has been sent for the ask `ask`; the log is `logId`, its next number `next`.
	struct LootCaughtUp
	{
		std::uint32_t ask = 1;
		std::uint64_t logId = 0;
		std::uint32_t from = 1;
		std::uint32_t next = 1;
		bool operator==(const LootCaughtUp&) const = default;
	};

	// The most moves in one batch (a container's Take All is a few dozen: one or two batches).
	inline constexpr std::size_t MAX_LOOT_BATCH = 64;
	// ... of them with marks (up to a few hundred bytes each).
	inline constexpr std::size_t MAX_MARKED_BATCH = 8;
	// The most of one item one move carries (a heap of gold is a few thousand; mods sell in the hundreds of thousands).
	inline constexpr std::uint32_t MAX_LOOT_COUNT = 1000000;
	// The most moves the server keeps for a session (an evening loots a few thousand); past it a new move is refused
	// (kFull) and stays its game's own, never the oldest dropped: a game that loads asks for them by number.
	inline constexpr std::size_t MAX_LOOT_LOG = 30000;

	// ---- dropped items (protocol 11, docs/DESIGN.md "Dropped items") ------------------------------------------------

	// A player gives an item by dropping it: it then lies in every game at the same spot, as each game's own copy, until
	// one player takes it, and the server grants each item to one taker (common/DropStore.h): it moves once, never into two
	// inventories and never into none. A dropped stack is one reference, its count the engine's 16-bit one.
	inline constexpr std::uint32_t MAX_DROP_COUNT = 32767;
	// What a kDropRecord lists at most of each kind (the oldest forgotten past it).
	inline constexpr std::size_t MAX_DROP_RECORD = 4096;
	// Drops in one kDropList packet.
	inline constexpr std::size_t MAX_DROPS_PER_PACKET = 64;

	// One dropped item, as its dropper's game had it: its base form and count, and what makes it that item and not a
	// fresh one of its base (tempering, an enchantment and its charge, a poison, a soul, a name the player gave it), and
	// where it came to rest. In a report (kReportDrop) dropId and ownerId are 0; the server sets them. A kDropPlaced with
	// dropId 0 is a refusal, to the dropper alone: the item stays theirs, an ordinary one in their world.
	struct DroppedItem
	{
		std::uint32_t dropId = 0;
		std::uint32_t ownerId = 0;
		std::uint64_t nonce = 0;            // the dropper's game's own number for it (DropRecord::made); never 0
		std::uint32_t base = 0;             // a base form: weapon, armor, ammo, potion, ingredient, misc, soul gem, scroll, torch
		std::uint32_t count = 1;            // 1 .. MAX_DROP_COUNT
		float         health = -1.0f;       // a tempered weapon's or armor's (above 1); -1: none
		std::uint32_t enchantment = 0;      // an enchantment of a plugin's on the item itself (not its base's); 0: none
		std::uint16_t enchantmentMax = 0;   // ... and the charge it holds at most
		float         charge = -1.0f;       // a weapon's charge left; -1: none (full, or no enchantment)
		std::uint32_t poison = 0;           // a poison on a weapon; 0: none. With poisonCount 0: no poison, but whom the item was
		                                    // stolen from (StolenFrom)
		std::uint32_t poisonCount = 0;      // ... and the hits it has left (at most 65535)
		std::uint8_t  soul = 0;             // a soul gem's soul, 0 (none) .. MAX_SOUL
		std::string   name;                 // a name the player gave it; empty: the game's own
		std::uint32_t cell = 0;             // interior cell form ID, or 0 when outside
		std::uint32_t worldspace = 0;       // worldspace form ID, or 0 when inside
		float         x = 0, y = 0, z = 0;  // where it came to rest
		float         angle = 0;            // its heading there (radians)
		std::uint32_t takerId = 0;          // in the server's book only (never sent): who took it
		std::vector<MadePart> made;         // an enchantment its player made, by what it does; enchantment is 0 then. Empty: none
		std::uint32_t receiverId = 0;       // the player it was given to by hand: their game takes it by itself. 0: for anyone. No
		                                    // save keeps it, and it gives nobody a right: who asks first has it, as of any drop

		bool operator==(const DroppedItem&) const = default;
	};

	// Whom the item was stolen from (an NPC's or a faction's form ID), 0: nobody. It shares the poison's field, which a game
	// of protocol 48 that knows nothing of it reads as no poison (it looks up a potion and finds none), and which is mapped
	// between load orders as every form. An item both stolen and poisoned is not given (DropRules::Givable::kOwner).
	[[nodiscard]] constexpr std::uint32_t StolenFrom(const DroppedItem& a_item)
	{
		return a_item.poisonCount == 0 ? a_item.poison : 0;
	}

	// kClaimDrop. kTake: the sender's player pressed Take on its copy; the server grants it to the first who asks (kDropGone
	// naming them), and answers a later one with who has it. kGiveBack: a grant the sender's game could not finish (its
	// copy gone, a load first): it lies there again for anyone.
	//
	// A new drop is offered to its dropper's game alone (kDropPlaced), and lies there for the others only once that game
	// has taken the item it dropped out of its world: kPlaced says it has. kKept: its player picked the item up again
	// before the offer came, so it never lay anywhere. An offer that is neither goes when its dropper leaves. So nobody
	// can take an item that is still in its dropper's world.
	enum class DropClaim : std::uint8_t
	{
		kTake = 0,
		kGiveBack = 1,
		kPlaced = 2,
		kKept = 3,
	};

	struct ClaimDrop
	{
		std::uint32_t dropId = 0;
		DropClaim     op = DropClaim::kTake;
		// kTake: the claimer's number of its world (its loads and new games so far, from 1), echoed in the DropGone that
		// answers it, so a grant of a claim made before a load is known as one (DropRules::AnswersClaim). Else 0.
		std::uint32_t nonce = 0;

		bool operator==(const ClaimDrop&) const = default;
	};

	// kDropGone: the item no longer lies anywhere. takerId: the player it was granted to (their game takes it now; every
	// other game removes its copy), or 0: it is back with its owner (they left, or their world holds it again).
	struct DropGone
	{
		std::uint32_t dropId = 0;
		std::uint32_t takerId = 0;
		std::uint32_t nonce = 0;  // the claim's it answers (ClaimDrop::nonce); 0: none (a record's reconcile, a withdrawal)

		bool operator==(const DropGone&) const = default;
	};

	// kDropRecord: what the sender's world holds of the session's drops, as its save had it (the co-save) and its play
	// since: the drops it made (by nonce) and the ones it took (by drop ID), in sessionId (the book's, DropBook; 0 or another:
	// its save has no record of this session, so is from before any of it). The server makes the session agree
	// (DropStore::Reconcile): a drop of theirs not listed is back in their world (a save from before they dropped it), so
	// it is withdrawn; one they took and don't list isn't in their world (a save from before they took it), so it lies
	// there again. Answered with kDropList.
	struct DropRecord
	{
		std::uint64_t              sessionId = 0;
		std::vector<std::uint64_t> made;
		std::vector<std::uint32_t> taken;

		bool operator==(const DropRecord&) const = default;
	};

	// kDropBook: the server's book of drops is this one from here on. Drop numbers and records are of one book.
	struct DropBook
	{
		std::uint64_t id = 0;  // never 0

		bool operator==(const DropBook&) const = default;
	};

	// kDropsSaved: from a game, every drop of this book it took that is in a save of its (all each time, at most MAX_DROP_RECORD);
	// from the server to an owner's game, those of its drops it need not keep any longer.
	struct DropsSaved
	{
		std::vector<std::uint32_t> ids;

		bool operator==(const DropsSaved&) const = default;
	};

	// kDropList: the items lying in the session, in packets (kDropsLent: the reader's own that others hold, likewise); the last has last set. A game removes its copies of any not
	// listed by then.
	struct DropList
	{
		bool                     last = true;
		std::vector<DroppedItem> drops;

		bool operator==(const DropList&) const = default;
	};

	// ---- faces (docs/DESIGN.md, "Players": "Its face") --------------------------------
	// A player's face, as the others' stand-in of them shows it: what the game builds a character's head from. Form ids in
	// the session's numbering: a head part the reading game lacks is left out (partTypes still says the sender had one
	// of its kind, so the stand-in keeps the preset's there rather than show none), a colour form it lacks reads 0 (the
	// colour itself is in hairRgb), a complexion or skin it lacks reads 0 (the preset's then).

	inline constexpr std::size_t MAX_FACE_HEAD_PARTS = 32;  // a character has about seven (TESNPC's numHeadParts is a byte)
	inline constexpr std::size_t MAX_FACE_TINTS = 64;       // a race has about forty tint masks
	inline constexpr std::size_t MAX_FACE_PAINTS = 16;      // the engine lays at most 16 layers on a face
	inline constexpr std::size_t MAX_TEXTURE_PATH = 255;    // a texture's path on the wire (TexturePathOk)
	inline constexpr std::size_t FACE_MORPHS = 19;          // TESNPC::FaceData::Morphs::kTotal
	inline constexpr std::size_t FACE_PRESETS = 4;          // TESNPC::FaceData::Parts::kTotal (nose, unknown, eyes, mouth)
	inline constexpr std::uint8_t HEAD_PART_TYPES = 7;      // BGSHeadPart::HeadPartType: misc, face, eyes, hair, facial hair, scar, brows
	inline constexpr std::uint8_t TINT_TYPES = 15;          // TintMask::Type: freckles ... dirt
	// FaceData's own "not set" (its kDefault): a slider or a preset part the character never had one for.
	inline constexpr std::uint32_t FACE_UNSET = 0x7F7FFFFF;
	inline constexpr float         MAX_FACE_MORPH = 100.0f;  // the game's own go from -1 to 1

	// A colour as four bytes: red, green, blue, alpha (lowest byte first).
	[[nodiscard]] constexpr std::uint32_t PackColor(std::uint8_t a_r, std::uint8_t a_g, std::uint8_t a_b, std::uint8_t a_a)
	{
		return static_cast<std::uint32_t>(a_r) | (static_cast<std::uint32_t>(a_g) << 8) | (static_cast<std::uint32_t>(a_b) << 16) | (static_cast<std::uint32_t>(a_a) << 24);
	}

	// One tint layer (makeup, war paint, the skin tone, dirt...): which of the race's tint masks (its index, and the hash
	// of its texture's path, so a race a mod renumbered still finds the same mask: FaceRules::TintIndexFor), its colour and
	// how strongly it is laid on.
	struct FaceTint
	{
		std::uint16_t index = 0;  // the race's tint mask index (TINI)
		std::uint32_t path = 0;   // FaceRules::PathHash of the mask's texture
		std::uint32_t color = 0;  // PackColor
		std::uint8_t  value = 0;  // 0 to 100 (TINV)
		std::uint8_t  type = 0;   // TintMask::Type, below TINT_TYPES
		bool operator==(const FaceTint&) const = default;
	};

	// Whether a texture's path from another player may be used: relative to Data\\textures, as the engine names a tint's
	// texture, in the one form it travels in (lower case, backslashes, no "textures\\" in front), plain ASCII, a .dds, and
	// nothing that leaves that folder (no drive, no "..", no empty part). It says nothing of whether the file is there.
	[[nodiscard]] constexpr bool TexturePathOk(std::string_view a_path)
	{
		if (a_path.size() > MAX_TEXTURE_PATH || !a_path.ends_with(".dds") || a_path.starts_with("textures\\")) {
			return false;
		}
		std::size_t part = 0;  // the characters of the folder or file name being read
		bool        dots = true;
		for (const char c : a_path) {
			if (c == '\\') {
				if (part == 0 || dots) {
					return false;
				}
				part = 0;
				dots = true;
				continue;
			}
			if (c < 0x20 || c > 0x7E || (c >= 'A' && c <= 'Z') || std::string_view{ "/:*?\"<>|" }.contains(c)) {
				return false;
			}
			dots = dots && c == '.';
			++part;
		}
		return part > 4;  // a name before ".dds"
	}

	// One layer a face editor (RaceMenu) laid on from a texture the race does not list: war paint, makeup, a scar. The
	// texture's own path goes, since no other game could find it by the race's masks.
	struct FacePaint
	{
		std::string   path;       // TexturePathOk
		std::uint32_t color = 0;  // PackColor
		std::uint8_t  value = 0;  // 0 to 100, as FaceTint's
		std::uint8_t  type = 0;   // TintMask::Type, below TINT_TYPES
		std::uint8_t  order = 0;  // how many of the face's tints, as sent, lie under it (0: under all of them)
		bool operator==(const FacePaint&) const = default;
	};

	struct PlayerFace
	{
		std::uint32_t              race = 0;  // the race the face is for: applied only to a stand-in of that race and sex
		bool                       female = false;
		std::vector<std::uint32_t> headParts;      // BGSHeadPart ids, at most MAX_FACE_HEAD_PARTS
		std::uint8_t               partTypes = 0;  // bit n: the sender's character has a head part of type n
		std::uint32_t              hairColor = 0;  // a BGSColorForm id (0: none, or one the reader lacks)
		std::uint32_t              hairRgb = 0;    // its colour (PackColor): for a colour form the reader lacks, or a runtime one
		std::uint32_t              faceDetails = 0;  // the complexion: a BGSTextureSet id
		std::uint32_t              skin = 0;         // the body's skin: a TESObjectARMO id (0: the race's)
		float                      height = 1.0f;
		std::array<float, FACE_MORPHS>          morphs{};   // FaceData's sliders (up to MAX_FACE_MORPH either way; one past it is read as FACE_UNSET's bits)
		std::array<std::uint32_t, FACE_PRESETS> presets{};  // FaceData's preset parts (signed; FACE_UNSET: not set)
		std::vector<FaceTint>      tints;         // at most MAX_FACE_TINTS
		std::uint32_t              bodyTint = 0;  // the skin tone (PackColor)
		std::vector<FacePaint>     paints;        // drawn layers only, the lowest first, at most MAX_FACE_PAINTS

		bool operator==(const PlayerFace&) const = default;
	};

	// Another player's face, as the server passes it on.
	struct RemoteFace
	{
		std::uint32_t playerId = 0;
		PlayerFace    face;
		bool operator==(const RemoteFace&) const = default;
	};

	// A preset part a reader may set: not set, none (-1), or one of the 64 a race can offer (its morph flags are 32 bits;
	// twice that to spare). Any other number is refused: the engine indexes its race's variants by it.
	[[nodiscard]] constexpr bool FacePresetOk(std::uint32_t a_value)
	{
		const auto v = static_cast<std::int32_t>(a_value);
		return a_value == FACE_UNSET || (v >= -1 && v < 64);
	}

	// ---- NPCs (docs/DESIGN.md, "NPCs") ----------------------------------------------
	// Each NPC near a player is run by one game, its AI included; the others show a copy of it, moved by the runner's
	// states, its graph's events and its gear. The server keeps who runs each (common/NpcBook.h).

	// At most this many claims in one kNpcClaims, states in one kNpcStates (a batch of about 1 KB, so one lost packet
	// loses little), events in one kNpcActions, and NPCs run in a session at once (the server refuses claims past it).
	inline constexpr std::size_t MAX_NPC_CLAIMS = 128;
	inline constexpr std::size_t MAX_NPC_STATES = 20;
	inline constexpr std::size_t MAX_NPC_ACTIONS = 64;
	inline constexpr std::size_t MAX_NPCS = 4096;
	// A graph event's name: Skyrim's are short ("attackStart", "bowAttackStart", "FlyStartCruise").
	inline constexpr std::size_t MAX_EVENT_NAME = 48;

	// An NPC as every game names it. spawner 0: a reference of the load order (id in the session's numbering: two games
	// that both have it agree on it). Else id is a reference that player's game made as it ran (FF: a summoned atronach,
	// a conjured familiar), which no other game has: the others place a copy of it from its base, and only that player's
	// game ever runs it. Never 0.
	struct NpcKey
	{
		std::uint32_t id = 0;
		std::uint32_t spawner = 0;

		[[nodiscard]] bool IsSpawn() const { return spawner != 0; }
		auto operator<=>(const NpcKey&) const = default;
	};

	enum class ClaimWhy : std::uint8_t
	{
		kHave = 0,      // loaded here and nobody runs it: ours if nobody else has asked first
		kFight = 1,     // our player fights or talks to it: ours unless it changed hands or its runner fought it lately
		kRelease = 2,   // we let go of it (unloaded here, or our player went far): someone else's to claim
		kFollower = 3,  // it follows our player: ours, unless it also follows its runner's player
		kGone = 4,      // our spawn our engine deleted (a summon's end): let go of, and the others' copies go at once
		kCrime = 5,     // it saw our player's crime, warns them, or is a guard who is after them: ours, unless its runner's
		                // player fights it or it follows them, or it is after its runner's player as well
		kScene = 6,     // a guard we run plays a part in a scene here: as kHave, and kept from a kCrime while it does
		kChange = 7,    // our player's effect turns it into something else, which its script does for its caster alone: ours at once
	};
	inline constexpr std::uint8_t CLAIM_WHY_COUNT = 8;

	struct NpcClaim
	{
		NpcKey   key;
		ClaimWhy why = ClaimWhy::kHave;
		bool operator==(const NpcClaim&) const = default;
	};

	struct NpcClaims
	{
		std::vector<NpcClaim> claims;
		bool operator==(const NpcClaims&) const = default;
	};

	// owner 0: nobody runs it now.
	struct NpcOwner
	{
		NpcKey        key;
		std::uint32_t owner = 0;
		bool operator==(const NpcOwner&) const = default;
	};

	// full: every NPC someone runs (a joiner's first): a game forgets owners the list doesn't name. Else changes only.
	// gone: spawns their spawner's engine deleted (ClaimWhy::kGone; each named in owners too, run by nobody now): a copy
	// of one goes at once, a body too (no body keep: it lies in no world now), at most MAX_NPC_CLAIMS.
	struct NpcOwners
	{
		bool                  full = false;
		std::vector<NpcOwner> owners;
		std::vector<NpcKey>   gone;
		bool operator==(const NpcOwners&) const = default;
	};

	// The values an NPC's graph is fed from its movement besides Speed and Direction (the engine's graph data channels:
	// ActorTurnDeltaChannel, ActorPitchDeltaChannel, ActorTargetSpeedChannel), as its runner's graph had them. A copy's AI
	// never runs, so its movement feeds it none of them; a flyer's graph blends its flight by them (banking, climbing,
	// diving, flapping or gliding: docs/DESIGN.md, "Dragons"). TurnDelta and PitchDelta in thousandths (the graph's own
	// units), TargetSpeed in whole units per second; all 0 for an NPC whose race does not fly (its copy's graph keeps the
	// engine's). crash: the NPC died flying and its body still falls or slides (NpcRules::Crash): its runner goes on
	// sending where it is, and every copy follows it there before it dies. landing: a flyer whose landing has begun and is not over.
	struct NpcGraph
	{
		std::int16_t turnDelta = 0;
		std::int16_t pitchDelta = 0;
		std::int16_t targetSpeed = 0;
		bool         crash = false;
		bool         landing = false;
		// Any NPC's: the value a script hides them by, for one an ability of theirs asks (game/MarkRules.h), at most MOST_MARK; none for the rest.
		std::optional<std::uint8_t> mark;

		bool operator==(const NpcGraph&) const = default;
	};
	inline constexpr std::uint8_t MOST_MARK = 31;

	inline constexpr float GRAPH_DELTA_SCALE = 1000.0f;
	inline constexpr float GRAPH_SPEED_SCALE = 1.0f;

	[[nodiscard]] inline std::int16_t PackGraphValue(float a_value, float a_scale)
	{
		if (!std::isfinite(a_value)) {
			return 0;
		}
		return static_cast<std::int16_t>(std::clamp(std::lround(a_value * a_scale), -32767L, 32767L));
	}
	[[nodiscard]] inline float UnpackGraphValue(std::int16_t a_value, float a_scale)
	{
		return static_cast<float>(a_value) / a_scale;
	}

	// One NPC's state: base is the NPC its game made it of (its leveled pick's, for one placed from a leveled list; 0
	// when not known), which a spawn's copy is placed from and a copy's look is checked against. state.sequence counts
	// that NPC's states.
	struct NpcState
	{
		NpcKey        key;
		std::uint32_t base = 0;
		PlayerState   state;
		NpcGraph      graph;
		bool operator==(const NpcState&) const = default;
	};

	// runner: 0 from a game; the server names the game that sent them.
	struct NpcStates
	{
		std::uint32_t         runner = 0;
		std::vector<NpcState> npcs;
		bool operator==(const NpcStates&) const = default;
	};

	// A stagger's size and way, as the graph that took it held them when it did (its staggerMagnitude, 0 to
	// STAGGER_MOST in 255 steps, and its staggerDirection, a share of a turn from the way the actor faces, in 256 steps):
	// set on the actor that plays the stagger again, so it plays as big and the same way (game/ReactionRules.h packs them).
	inline constexpr float STAGGER_MOST = 2.0f;

	struct Stagger
	{
		std::uint8_t magnitude = 0;
		std::uint8_t direction = 0;
		bool operator==(const Stagger&) const = default;
	};

	// An event its runner's graph took, when (the runner's clock, as PlayerState::sentMs), for a copy to play at the
	// same point of its states.
	struct NpcAction
	{
		NpcKey        key;
		std::uint32_t sentMs = 0;
		std::string   event;
		std::optional<Stagger> stagger;  // a stagger's: its size and way
		bool operator==(const NpcAction&) const = default;
	};

	struct NpcActions
	{
		std::uint32_t          runner = 0;
		std::vector<NpcAction> actions;
		bool operator==(const NpcActions&) const = default;
	};

	// An item an NPC wears: its base form and the body slots it covers (BGSBipedObjectForm's mask), so that a game whose
	// copy lacks the form still knows which of the copy's own items it stands for.
	struct WornItem
	{
		std::uint32_t id = 0;
		std::uint32_t slots = 0;
		bool operator==(const WornItem&) const = default;
		auto operator<=>(const WornItem&) const = default;
	};

	// What an NPC wears (armor, at most MAX_WORN) and holds: each hand's weapon, spell, shield or torch, its ammunition,
	// and its voice (the shout or power it has ready); 0 for none. unnamedSlots: the body slots of worn items left out
	// (none named to this game), so a copy keeps what it wears there.
	struct NpcGear
	{
		std::uint32_t         runner = 0;
		NpcKey                key;
		std::vector<WornItem> worn;
		std::uint32_t         right = 0;
		std::uint32_t         left = 0;
		std::uint32_t         ammo = 0;
		std::uint32_t         voice = 0;
		std::uint8_t          unnamed = 0;  // GearUnnamed bits, kAllLooksUnnamed at most
		std::uint32_t         unnamedSlots = 0;
		bool operator==(const NpcGear&) const = default;
	};

	// ---- NPC health and deaths (docs/DESIGN.md, "NPC health and deaths") ----
	// The game that runs an NPC is the truth of its health. A player's hit on a copy goes to that game as a numbered
	// request, the share of the copy's most health it took (so the hits to kill are as many in every game, however each
	// game rolled the NPC's level), and ends in exactly one answer: applied, or refused and why. The runner says the
	// NPC's health as a share of its most, and its death; only the runner's death counts, once.

	// At most this many hits, answers, healths and deaths in one message (a full list of deaths to a joiner: MAX_NPCS).
	inline constexpr std::size_t MAX_NPC_HITS = 64;
	inline constexpr float       MAX_HIT_POINTS = 1.0e9f;  // a hit that took more is read as this much
	inline constexpr std::size_t MAX_NPC_HEALTHS = 128;

	// A share of an NPC's most health, as one is sent: a number from 0 to 1.
	[[nodiscard]] inline bool IsShare(float a_value)
	{
		return std::isfinite(a_value) && a_value >= 0.0f && a_value <= 1.0f;
	}

	enum NpcHitFlags : std::uint8_t
	{
		kHitPower = 1 << 0,     // a power attack
		kHitSneak = 1 << 1,     // a sneak attack
		kHitBash = 1 << 2,      // a bash (shield or weapon)
		kHitSpell = 1 << 3,     // a spell, a staff, a scroll or an enchantment's effect
		kHitKilling = 1 << 4,   // it brought the copy to nothing: the NPC dies of it
		kHitKillMove = 1 << 5,  // a kill move (the copy died in our player's paired animation)
		kHitScript = 1 << 6,    // a kill of the copy no blow explains (a script's Kill or KillEssential, the console's kill):
		                        // the NPC dies of it where it is not essential, else only with kHitLifted (refused otherwise:
		                        // Skyrim alone only knocks it down); its killer is the hitter's player with kHitKilling, else none
		kHitEssential = 1 << 7, // with kHitScript only: a KillEssential; it dies where it is essential too only when it is sure
		                        // (kHitLifted)
		kHitLifted = kHitScript | kHitEssential | kHitBash, // the essential kill known for certain: one run of a script there
		                        // took the NPC's protection off and killed it. Before 0.4.0 kHitEssential alone was said, a guess
		                        // by time (a kill soon after the protection ended): no reason to kill one essential here. No
		                        // script's kill is a bash, so an older game reads it as the kHitEssential it knows
		kHitAllFlags = kHitPower | kHitSneak | kHitBash | kHitSpell | kHitKilling | kHitKillMove | kHitScript | kHitEssential,
	};

	// seq counts the hitter's hits for the session (from 1), so each answer names the one it answers.
	struct NpcHit
	{
		NpcKey        key;
		std::uint32_t seq = 0;
		float         share = 0;  // of the copy's most health
		std::uint8_t  flags = 0;  // NpcHitFlags
		float         points = 0;  // the copy's health it took (0: not said; a blow the server passes on: its share)
		bool operator==(const NpcHit&) const = default;
	};

	// hitter: 0 from a game; the server names the player who hit.
	struct NpcHits
	{
		std::uint32_t       hitter = 0;
		std::vector<NpcHit> hits;
		bool operator==(const NpcHits&) const = default;
	};

	// A copy's hit reaction our player caused here (our blow staggered it, our block made it recoil, our blow landed on
	// its block), for the NPC's runner to play on its NPC: the graph event, and a stagger's size and way. The runner
	// plays only reactions (game/ReactionRules.h), so a name that is none is refused there, not here.
	inline constexpr std::size_t MAX_NPC_REACTIONS = 16;

	struct NpcReaction
	{
		NpcKey                 key;
		std::string            event;
		std::optional<Stagger> stagger;
		bool operator==(const NpcReaction&) const = default;
	};

	// player: 0 from a game; the server names the player whose blow or block it was.
	struct NpcReactions
	{
		std::uint32_t            player = 0;
		std::vector<NpcReaction> reactions;
		bool operator==(const NpcReactions&) const = default;
	};

	// How far NPCs a game runs have noticed a sneaking player (kSneakSeen): the game's detection level, above 0 noticed.
	// player: to the server, the one who sneaks; from it, the runner.
	inline constexpr std::size_t MAX_SNEAK_SEEN = 32;
	inline constexpr int         MAX_SNEAK_LEVEL = 100;  // either way: the game's own go further, and mean no more

	struct SneakSight
	{
		NpcKey      key;
		std::int8_t level = 0;
		bool operator==(const SneakSight&) const = default;
	};

	struct SneakSeen
	{
		std::uint32_t           player = 0;
		std::vector<SneakSight> npcs;
		bool operator==(const SneakSeen&) const = default;
	};

	enum class HitVerdict : std::uint8_t
	{
		kApplied = 0,  // the runner took it off its NPC (share: the NPC's health after)
		kNobody = 1,   // nobody runs it (the server's answer)
		kYours = 2,    // the hitter runs it now: what its copy took stands (the server's answer)
		kDead = 3,     // dead for the session (the server's answer), or dead in the runner's game
		kNotHere = 4,  // the runner has no such NPC loaded, or no longer runs it
		kBusy = 5,     // past the hitter's budget (the server's answer)
	};
	inline constexpr std::uint8_t HIT_VERDICT_COUNT = 6;

	struct NpcHitAnswer
	{
		NpcKey        key;
		std::uint32_t hitter = 0;
		std::uint32_t seq = 0;
		HitVerdict    verdict = HitVerdict::kApplied;
		float         share = 0;  // kApplied: the NPC's health after it, as a share of its most; else 0
		float         blow = 0;   // kApplied: the share of its most the runner dealt for it (NpcHit::share); else 0
		std::uint8_t  flags = 0;  // kApplied: the hit's NpcHitFlags, as dealt
		bool operator==(const NpcHitAnswer&) const = default;
	};

	struct NpcHitAnswers
	{
		std::vector<NpcHitAnswer> answers;
		bool operator==(const NpcHitAnswers&) const = default;
	};

	struct NpcHealth
	{
		NpcKey key;
		float  share = 1;  // of its most health, more than 0: a dead NPC's is its death
		bool operator==(const NpcHealth&) const = default;
	};

	// runner: 0 from a game, and on the list the server sends a joiner; the server names the runner.
	struct NpcHealths
	{
		std::uint32_t          runner = 0;
		std::vector<NpcHealth> npcs;
		bool operator==(const NpcHealths&) const = default;
	};

	enum NpcDeathFlags : std::uint8_t
	{
		kDeathKillMove = 1 << 0,  // it died in a kill move
		kDeathFollower = 1 << 1,  // it was a player's follower: the server's word (FollowerBook), whatever a game says
		kDeathAllFlags = kDeathKillMove | kDeathFollower,
	};

	// killer: the player whose hit killed it (0: no player's, or not known).
	struct NpcDeath
	{
		NpcKey        key;
		std::uint32_t killer = 0;
		std::uint8_t  flags = 0;  // NpcDeathFlags
		std::uint32_t life = 0;   // a levelled NPC's: the life that ended (Roll::life), as its runner's game had it (protocol 50)
		std::uint32_t ago = 0;    // game hours since: from the host's game by its own world, from the server by the session's clock (protocol 50)
		bool operator==(const NpcDeath&) const = default;
	};

	// full: the session's every dead NPC (a joiner's first). runner: as NpcHealths'.
	struct NpcDeaths
	{
		std::uint32_t         runner = 0;
		bool                  full = false;
		std::vector<NpcDeath> deaths;
		bool operator==(const NpcDeaths&) const = default;
	};

	// ---- a player's actions (docs/DESIGN.md, "Players") ----
	// Each event a player's animation graph takes (an attack, a power attack, a block, a bash, a bow drawn and let go, a
	// cast from either hand, a shout, a weapon drawn or put away), as its game sent it to the graph, for the others'
	// stand-in of that player to play at the moment it is drawn at (StateBuffer). No form in them: names only. The walk's
	// own events are not sent (each game works those out from the states, Gait.h).

	// At most this many events in one message (a game sends what a tick heard; a burst waits for the next).
	inline constexpr std::size_t MAX_PLAYER_ACTIONS = 32;

	struct PlayerAction
	{
		std::uint32_t sentMs = 0;  // the sender's clock when its graph took it (PlayerState::sentMs's clock; 0: not known)
		std::string   event;
		std::optional<Stagger> stagger;  // a stagger's: its size and way
		bool operator==(const PlayerAction&) const = default;
	};

	struct PlayerActions
	{
		std::vector<PlayerAction> actions;
		bool operator==(const PlayerActions&) const = default;
	};

	struct RemoteActions
	{
		std::uint32_t             playerId = 0;
		std::vector<PlayerAction> actions;
		bool operator==(const RemoteActions&) const = default;
	};

	// ---- riding (docs/DESIGN.md, "Riding") ----
	// Who rides what: a player on their horse, an NPC on its mount. A game says its own player's ride and the rides of the
	// NPCs it runs, each time one changes; the server passes on only a player's own and an NPC's runner's
	// (common/RideBook.h) and keeps them for whoever joins after.

	// At most this many rides in one message (a joiner's full list is sent in as many as it takes).
	inline constexpr std::size_t MAX_RIDES = 64;

	// One rider and its mount. player != 0: that player rides (from a game: its own id, which the server checks); else
	// rider is the NPC that rides. mount: what it rides (id 0 on a reader's side: a mount that game lacks, so it shows the
	// rider on foot). on false: it got off.
	struct Ride
	{
		std::uint32_t player = 0;
		NpcKey        rider;
		NpcKey        mount;
		bool          on = false;
		bool operator==(const Ride&) const = default;
	};

	// sender: 0 from a game; the server names the game that sent them (0 on a joiner's list). full: the first of a
	// joiner's list: a game forgets every ride it knew before it.
	struct Rides
	{
		std::uint32_t     sender = 0;
		bool              full = false;
		std::vector<Ride> rides;
		bool operator==(const Rides&) const = default;
	};

	// ---- projectiles (docs/DESIGN.md, "Projectiles") ----
	// Every projectile a player or an NPC launches in its own game (an arrow, a bolt, a spell's of any type, a shout's, a
	// staff's), said as it leaves: what it is, from where, which way and how strong. Every other game launches the same
	// from the actor that shows the shooter there (a friend's stand-in, an NPC's copy), at the moment that actor is drawn
	// at. Only the shooter's game deals what its shot hits: a stand-in's launch deals nothing, as its blows do not, and a
	// copy's deals what its game runs, as its blows do.

	// At most this many shots in one message (a game sends what a tick saw; a burst waits for the next).
	inline constexpr std::size_t MAX_SHOTS = 32;

	// What kind of projectile it is, by its record's type (BGSProjectile's): the developer channel and the rig count them
	// by kind, and a game ends the ones it launched by it (an arrow that stuck, a rune that lies).
	enum class ShotKind : std::uint8_t
	{
		kOther = 0,
		kArrow = 1,    // arrows and crossbow bolts
		kMissile = 2,  // a fire-and-forget spell's bolt or ball
		kLobber = 3,   // lobbed: a rune
		kBeam = 4,     // lightning
		kFlame = 5,    // a flame stream (Flames, a dragon's breath)
		kCone = 6,     // a cone (Unrelenting Force)
		kBarrier = 7,  // a wall
	};
	inline constexpr std::uint8_t SHOT_KIND_COUNT = 8;

	enum ShotFlags : std::uint8_t
	{
		kShotDual = 1 << 0,  // dual cast: its model's scale and its power are the dual cast's
		kShotHeld = 1 << 1,  // a concentration spell's: one of a stream while the cast is held
	};
	inline constexpr std::uint8_t kShotAllFlags = kShotDual | kShotHeld;

	// A magic caster's hand (MagicSystem::CastingSource's numbers): left, right, other (the voice), instant.
	inline constexpr std::uint8_t SHOT_SOURCE_COUNT = 4;

	// One projectile. player != 0: that player's (from a game: its own id, which the server checks); else npc, the NPC that
	// launched it (its runner's word). projectile: its record (a form the reader lacks leaves the shot out). weapon, ammo,
	// spell (a spell, a scroll, a staff's enchantment, a shout's spell), enchant and poison (an arrow's): its sources, 0
	// when none or one the reader lacks. pitch and heading: the angles it left at (radians, the game's angle x and z).
	// power: a bow's draw (1: full) or a spell's power; scale: its model's (a dual cast's is larger).
	struct Shot
	{
		std::uint32_t player = 0;
		NpcKey        npc;
		std::uint32_t sentMs = 0;
		std::uint32_t projectile = 0;
		std::uint32_t weapon = 0;
		std::uint32_t ammo = 0;
		std::uint32_t spell = 0;
		std::uint32_t enchant = 0;
		std::uint32_t poison = 0;
		ShotKind      kind = ShotKind::kOther;
		std::uint8_t  source = 0;
		std::uint8_t  flags = 0;
		float         x = 0, y = 0, z = 0;
		float         pitch = 0, heading = 0;
		float         power = 1.0f;
		float         scale = 1.0f;
		bool operator==(const Shot&) const = default;
	};

	// sender: 0 from a game; the server names the game that sent them.
	struct Shots
	{
		std::uint32_t     sender = 0;
		std::vector<Shot> shots;
		bool operator==(const Shots&) const = default;
	};

	// ---- furniture (docs/DESIGN.md, "Furniture") ----
	// Who sits, lies, leans or works in what: a player in a chair, a bed or at a crafting station, an NPC at its work spot
	// or a dragon on its perch. A game says its own player's and those of the NPCs it runs, each time one changes; the
	// server passes on only a player's own and an NPC's runner's (common/SitBook.h) and keeps them for whoever joins after.

	// At most this many in one message (a joiner's full list is sent in as many as it takes).
	inline constexpr std::size_t MAX_SITS = 48;

	// What the furniture is used for, as the sender's game has it (its sit or sleep state, the furniture's flags and its
	// bench type): every kind is shown the same way (the engine's own way in); the kind is for the log, the developer
	// channel and the rig.
	enum class SitKind : std::uint8_t
	{
		kSit = 0,    // a chair, a bench, a stool, a throne
		kSleep = 1,  // a bed, a bedroll, a coffin
		kLean = 2,   // a railing, a wall, a counter
		kWork = 3,   // a crafting station (forge, anvil, grindstone, workbench, tanning rack, smelter, alchemy, enchanting,
		             // cooking pot) or a work spot (a chopping block, an ore vein, a mill)
		kPerch = 4,  // a dragon's perch
	};
	inline constexpr std::uint8_t SIT_KIND_COUNT = 5;

	// A furniture marker that is not known (the sender's game named none).
	inline constexpr std::uint8_t NO_MARKER = 0xFF;

	// One actor in one piece of furniture. player != 0: that player (from a game: its own id, which the server checks);
	// else rider is the NPC. furniture: the reference (0: one that is not of the load order, a runtime one, or one the
	// reader lacks), base: its record (0: one the reader lacks), x y z: where it stands in the sender's world, to find a
	// runtime one, or one the reader lacks, by its base and place. marker: which of its markers (NO_MARKER: unknown).
	// on false: it got up (it names no furniture then).
	struct Sit
	{
		std::uint32_t player = 0;
		NpcKey        rider;
		std::uint32_t furniture = 0;
		std::uint32_t base = 0;
		float         x = 0, y = 0, z = 0;
		std::uint8_t  marker = NO_MARKER;
		SitKind       kind = SitKind::kSit;
		bool          on = false;
		bool operator==(const Sit&) const = default;
	};

	// sender: 0 from a game; the server names the game that sent them (0 on a joiner's list). full: the first of a
	// joiner's list: a game forgets every sit it knew before it.
	struct Sits
	{
		std::uint32_t    sender = 0;
		bool             full = false;
		std::vector<Sit> sits;
		bool operator==(const Sits&) const = default;
	};

	// ---- paired animations (docs/DESIGN.md, "Kill moves and paired animations") ----
	// A paired animation is one the engine plays on two actors at once, the second placed against the first: every kill
	// move (a weapon's, a sneak kill, an unarmed one, a creature's, a dragon's, a werewolf's or a vampire lord's) and a
	// vampire's feeding. The game that runs the actor that begins one (its player, or an NPC it runs) says it once; every
	// other game plays the same pair on the actors that show both there. The server passes on only a player's own and an
	// NPC's runner's.

	// At most this many in one message (a game sends what a tick saw).
	inline constexpr std::size_t MAX_PAIRS = 16;

	enum PairFlags : std::uint8_t
	{
		kPairKill = 1 << 0,   // a kill move: the second actor dies of it (in the game that runs it)
		kPairSneak = 1 << 1,  // begun sneaking (a sneak kill)
	};
	inline constexpr std::uint8_t kPairAllFlags = kPairKill | kPairSneak;

	// One side of a pair: a player (player != 0; the attacker, from a game, is its own player, which the server checks),
	// or an NPC (npc.id != 0) as the session names it.
	struct PairSide
	{
		std::uint32_t player = 0;
		NpcKey        npc;
		bool operator==(const PairSide&) const = default;
	};

	// One paired animation. attacker: the actor that began it (the idle is played on it); victim: the one placed against
	// it. idle: its idle record (0: one the reader lacks, found by its event then); event: the idle's animation event (how
	// a game finds the idle when the record is none, and what the log and the rig say). x y z heading: where the attacker
	// began it, in the sender's world.
	struct Pair
	{
		PairSide      attacker;
		PairSide      victim;
		std::uint32_t sentMs = 0;
		std::uint32_t idle = 0;
		std::string   event;
		std::uint8_t  flags = 0;
		float         x = 0, y = 0, z = 0;
		float         heading = 0;
		bool operator==(const Pair&) const = default;
	};

	// sender: 0 from a game; the server names the game that sent them.
	struct Pairs
	{
		std::uint32_t     sender = 0;
		std::vector<Pair> pairs;
		bool operator==(const Pairs&) const = default;
	};

	[[nodiscard]] inline bool PairSideHolds(const PairSide& a_side)
	{
		return a_side.player != 0 ? a_side.npc == NpcKey{} : a_side.npc.id != 0;
	}

	// Whether a pair can be: each side one actor, not the same one twice, an event of printable text, known flags, a place
	// a game can hold and a heading within a turn either way.
	[[nodiscard]] inline bool PairHolds(const Pair& a_pair)
	{
		const bool sides = PairSideHolds(a_pair.attacker) && PairSideHolds(a_pair.victim) && !(a_pair.attacker == a_pair.victim);
		const bool event = !a_pair.event.empty() && a_pair.event.size() <= MAX_EVENT_NAME &&
		                   std::ranges::none_of(a_pair.event, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
		return sides && event && (a_pair.flags & ~kPairAllFlags) == 0 && InWorld(a_pair.x) && InWorld(a_pair.y) && InWorld(a_pair.z) &&
		       std::isfinite(a_pair.heading) && std::fabs(a_pair.heading) <= 7.0f;
	}

	// ---- knockdowns (docs/DESIGN.md, "Knockdowns") ----
	// A living actor knocked down or ragdolled: pushed (Unrelenting Force, an explosion, a giant's or a mammoth's blow, a
	// power bash's knockdown, a fall) or paralysed (a spell, a poison, Ice Form). The game that runs it (its player's, an
	// NPC's runner) says it as it goes down and as it gets up; every other game knocks the actor that shows it there the
	// same way and keeps it down until it gets up. A knock a game gives a copy of an NPC another game runs is asked of that
	// runner, which knocks its NPC the same way (and then says it as its own); a paralysis asked holds the runner's NPC
	// until the asker says its copy's paralysis is over (an ask-up).

	// At most this many in one message (a game sends what a tick saw).
	inline constexpr std::size_t MAX_KNOCKS = 32;
	// u/s: the fastest launch a knock says (a giant's club sends one flying at a few thousand).
	inline constexpr float MAX_KNOCK_SPEED = 8000.0f;

	enum class KnockPhase : std::uint8_t
	{
		kDown = 1,  // knocked down: where it began, its launch
		kUp = 2,    // getting up: where it rests
		kAsk = 3,   // a knock a game gave a copy, to the NPC's runner: where it began, its launch
		kAskUp = 4,  // the paralysis a game asked is over on its copy, to the NPC's runner: let its NPC up (no launch)
	};

	// An ask or an ask-up: to the NPC's runner alone.
	[[nodiscard]] constexpr bool KnockToRunner(KnockPhase a_phase)
	{
		return a_phase == KnockPhase::kAsk || a_phase == KnockPhase::kAskUp;
	}

	enum class KnockKind : std::uint8_t
	{
		kPush = 0,       // thrown or fallen: a launch (maybe none: a fall in place)
		kParalysis = 1,  // paralysed: falls where it stands, down until its paralysis ends
	};

	// One knock. actor: a player (player != 0: the sender's own, which the server checks) or an NPC (npc.id != 0) as the
	// session names it. x y z: where it began (down, ask) or where it rests (up), in the sender's world; vx vy vz: its
	// launch, u/s (down, ask; none for an up).
	struct Knock
	{
		PairSide      actor;
		std::uint32_t sentMs = 0;
		KnockPhase    phase = KnockPhase::kDown;
		KnockKind     kind = KnockKind::kPush;
		float         x = 0, y = 0, z = 0;
		float         vx = 0, vy = 0, vz = 0;
		bool operator==(const Knock&) const = default;
	};

	// sender: 0 from a game; the server names the game that sent them.
	struct Knocks
	{
		std::uint32_t      sender = 0;
		std::vector<Knock> knocks;
		bool operator==(const Knocks&) const = default;
	};

	// Whether a knock can be: one actor, a known phase and kind, an ask or an ask-up only of an NPC, a place a game can
	// hold, a launch finite and at most MAX_KNOCK_SPEED, and none for an up or an ask-up.
	[[nodiscard]] inline bool KnockHolds(const Knock& a_knock)
	{
		const auto phase = static_cast<std::uint8_t>(a_knock.phase);
		const auto kind = static_cast<std::uint8_t>(a_knock.kind);
		if (!PairSideHolds(a_knock.actor) || phase < 1 || phase > 4 || kind > 1) {
			return false;
		}
		if (KnockToRunner(a_knock.phase) && a_knock.actor.player != 0) {
			return false;
		}
		if (!InWorld(a_knock.x) || !InWorld(a_knock.y) || !InWorld(a_knock.z)) {
			return false;
		}
		if (!std::isfinite(a_knock.vx) || !std::isfinite(a_knock.vy) || !std::isfinite(a_knock.vz)) {
			return false;
		}
		const float speed = std::sqrt(a_knock.vx * a_knock.vx + a_knock.vy * a_knock.vy + a_knock.vz * a_knock.vz);
		return a_knock.phase == KnockPhase::kUp || a_knock.phase == KnockPhase::kAskUp ? speed == 0.0f : speed <= MAX_KNOCK_SPEED;
	}

	// Whether a sit can be: one actor (a player and no NPC, or an NPC of id != 0), a known kind, a place a game can hold,
	// and for an end no furniture.
	[[nodiscard]] inline bool SitHolds(const Sit& a_sit)
	{
		const bool who = a_sit.player != 0 ? a_sit.rider == NpcKey{} : a_sit.rider.id != 0;
		const bool place = InWorld(a_sit.x) && InWorld(a_sit.y) && InWorld(a_sit.z);
		const bool end = a_sit.on || (a_sit.furniture == 0 && a_sit.base == 0);
		return who && place && end && static_cast<std::uint8_t>(a_sit.kind) < SIT_KIND_COUNT;
	}

	// ---- loose objects (docs/DESIGN.md, "Loose objects") ----
	// A loose object is a reference of the load order whose 3D holds one rigid body physics moves (clutter, an item lying
	// about, a moveable static). The game whose player, spell or NPC moved it says where it went: what its player holds
	// (kObjectHolds, in the holder's frame), where it was let go of and how fast, and where it came to rest (kObjectRests).
	// The server lets one player hold an object at a time, keeps the first rest of a move for a few seconds, keeps where
	// each object rests for whoever joins or loads later (common/ObjectBook.h), and passes the rest on.

	// At most this many in one message (a joiner's full list is sent in as many as it takes).
	inline constexpr std::size_t MAX_OBJECT_RESTS = 64;
	// A game holds one object at a time (the grab and telekinesis hold one); room for a few.
	inline constexpr std::size_t MAX_OBJECT_HOLDS = 4;
	// The fastest a let-go may fly, in units a second (the sister project's HavokGuard cap).
	inline constexpr float MAX_OBJECT_SPEED = 5000.0f;
	// How far from its holder a held object may be (the grab holds it a few units ahead; telekinesis pulls it from as far
	// as its range reaches, and is drawn all the way in).
	inline constexpr float MAX_HOLD_REACH = 4096.0f;

	// What names a loose object. kRef: a reference of the load order (its form id, translated at the edge). kDrop: a
	// dropped item's copy by its drop id: not sent yet, refused.
	enum class ObjectKind : std::uint8_t
	{
		kRef = 0,
		kDrop = 1,
	};
	inline constexpr std::uint8_t OBJECT_KIND_COUNT = 2;

	struct ObjectKey
	{
		ObjectKind    kind = ObjectKind::kRef;
		std::uint32_t id = 0;
		auto operator<=>(const ObjectKey&) const = default;
	};

	// A rotation as a unit quaternion (Havok's own: x, y, z, w).
	struct Quat
	{
		float x = 0, y = 0, z = 0, w = 1;
		bool operator==(const Quat&) const = default;
	};

	// Whether a_q is a rotation: finite, and of length 1 within a few hundredths.
	[[nodiscard]] inline bool QuatHolds(const Quat& a_q)
	{
		if (!std::isfinite(a_q.x) || !std::isfinite(a_q.y) || !std::isfinite(a_q.z) || !std::isfinite(a_q.w)) {
			return false;
		}
		const auto length = a_q.x * a_q.x + a_q.y * a_q.y + a_q.z * a_q.z + a_q.w * a_q.w;
		return length > 0.94f && length < 1.06f;
	}

	// What a player holds, in the holder's frame: right, ahead and up of where the holder stands (their feet), and the
	// body's rotation turned back by the holder's heading, so the others draw it in front of the stand-in wherever that is.
	struct ObjectHold
	{
		ObjectKey key;
		float     right = 0, ahead = 0, up = 0;
		Quat      rot;
		bool operator==(const ObjectHold&) const = default;
	};

	// sender: 0 from a game; the server names the holder.
	struct ObjectHolds
	{
		std::uint32_t           sender = 0;
		std::vector<ObjectHold> holds;
		bool operator==(const ObjectHolds&) const = default;
	};

	enum class RestKind : std::uint8_t
	{
		kLetGo = 0,  // it left its holder's hands here, at that velocity: it flies on
		kRest = 1,   // it came to rest here
		kGone = 2,   // it left the world (picked up): no place is kept
	};
	inline constexpr std::uint8_t REST_KIND_COUNT = 3;

	// An object of several rigid bodies (a hanging chain, a cage, a heap of bones; at most MAX_OBJECT_PARTS) rests whole:
	// the place and rotation of each of its loose bodies, named by a hash of its node's name (ObjectRules::PartNames: the
	// mesh is the same in every game). One rest's parts lie within MAX_PART_REACH of its place; a message holds at most
	// MAX_PARTS_PER_MESSAGE in all (ObjectRestsFit).
	inline constexpr std::size_t MAX_OBJECT_PARTS = 32;
	inline constexpr float       MAX_PART_REACH = 2048.0f;
	inline constexpr std::size_t MAX_PARTS_PER_MESSAGE = 256;

	struct ObjectPart
	{
		std::uint32_t name = 0;  // ObjectRules::PartNames of its body's node
		float         x = 0, y = 0, z = 0;
		Quat          rot;
		bool operator==(const ObjectPart&) const = default;
	};

	// Where a loose object is: its cell (an interior) or worldspace (outside), its body's place and rotation (the lead's,
	// for an object of several: its first loose body), and for a let-go its velocity in units a second (0 for the
	// others). parts: an object of several bodies' every loose body, a kRest's only (none for an object of one).
	struct ObjectRest
	{
		ObjectKey     key;
		RestKind      kind = RestKind::kRest;
		std::uint32_t cell = 0;
		std::uint32_t worldspace = 0;
		float         x = 0, y = 0, z = 0;
		Quat          rot;
		float         vx = 0, vy = 0, vz = 0;
		std::vector<ObjectPart> parts;
		bool operator==(const ObjectRest&) const = default;
	};

	// sender: 0 from a game; the server names the game that moved it, or 0 for the session's word (the kept places, to a
	// joiner or after a load; the place that stands, to a game whose rest came second). full: the first of a whole list
	// of the kept places: a game forgets every place it was waiting to put before it.
	struct ObjectRests
	{
		std::uint32_t           sender = 0;
		bool                    full = false;
		std::vector<ObjectRest> rests;
		bool operator==(const ObjectRests&) const = default;
	};

	// Whether a key names something: a known kind, and an id.
	[[nodiscard]] inline bool ObjectKeyHolds(const ObjectKey& a_key)
	{
		return static_cast<std::uint8_t>(a_key.kind) < OBJECT_KIND_COUNT && a_key.id != 0;
	}

	// Whether a hold can be: a key, an offset within MAX_HOLD_REACH, a rotation.
	[[nodiscard]] inline bool ObjectHoldHolds(const ObjectHold& a_hold)
	{
		if (!ObjectKeyHolds(a_hold.key) || !std::isfinite(a_hold.right) || !std::isfinite(a_hold.ahead) || !std::isfinite(a_hold.up)) {
			return false;
		}
		const auto reach2 = a_hold.right * a_hold.right + a_hold.ahead * a_hold.ahead + a_hold.up * a_hold.up;
		return reach2 <= MAX_HOLD_REACH * MAX_HOLD_REACH && QuatHolds(a_hold.rot);
	}

	// Whether a part can be: a name, a place a game can hold within MAX_PART_REACH of its object's, a rotation.
	[[nodiscard]] inline bool ObjectPartHolds(const ObjectPart& a_part, float a_x, float a_y, float a_z)
	{
		if (a_part.name == 0 || !InWorld(a_part.x) || !InWorld(a_part.y) || !InWorld(a_part.z) || !QuatHolds(a_part.rot)) {
			return false;
		}
		const auto dx = a_part.x - a_x;
		const auto dy = a_part.y - a_y;
		const auto dz = a_part.z - a_z;
		return dx * dx + dy * dy + dz * dz <= MAX_PART_REACH * MAX_PART_REACH;
	}

	// Whether a rest can be: a key, a known kind, a place a game can hold, a rotation; a velocity only for a let-go, and
	// at most MAX_OBJECT_SPEED; parts only for a kRest, at most MAX_OBJECT_PARTS, each holding and no two of one name.
	[[nodiscard]] inline bool ObjectRestHolds(const ObjectRest& a_rest)
	{
		if (!ObjectKeyHolds(a_rest.key) || static_cast<std::uint8_t>(a_rest.kind) >= REST_KIND_COUNT) {
			return false;
		}
		if (!InWorld(a_rest.x) || !InWorld(a_rest.y) || !InWorld(a_rest.z) || !QuatHolds(a_rest.rot)) {
			return false;
		}
		if (!std::isfinite(a_rest.vx) || !std::isfinite(a_rest.vy) || !std::isfinite(a_rest.vz)) {
			return false;
		}
		const auto speed2 = a_rest.vx * a_rest.vx + a_rest.vy * a_rest.vy + a_rest.vz * a_rest.vz;
		if (!(a_rest.kind == RestKind::kLetGo ? speed2 <= MAX_OBJECT_SPEED * MAX_OBJECT_SPEED : speed2 == 0.0f)) {
			return false;
		}
		if (a_rest.parts.empty()) {
			return true;
		}
		if (a_rest.kind != RestKind::kRest || a_rest.parts.size() > MAX_OBJECT_PARTS) {
			return false;
		}
		for (std::size_t i = 0; i < a_rest.parts.size(); ++i) {
			if (!ObjectPartHolds(a_rest.parts[i], a_rest.x, a_rest.y, a_rest.z)) {
				return false;
			}
			for (std::size_t j = 0; j < i; ++j) {
				if (a_rest.parts[j].name == a_rest.parts[i].name) {
					return false;
				}
			}
		}
		return true;
	}

	// The end of the rests from a_first that one message holds: at most MAX_OBJECT_RESTS, and MAX_PARTS_PER_MESSAGE parts
	// in all (a rest's own parts never part: one rest's are at most MAX_OBJECT_PARTS). Past a_first unless none is left.
	[[nodiscard]] inline std::size_t ObjectRestsFit(const std::vector<ObjectRest>& a_rests, std::size_t a_first)
	{
		std::size_t end = a_first;
		std::size_t parts = 0;
		while (end < a_rests.size() && end - a_first < MAX_OBJECT_RESTS) {
			const auto more = (std::min)(a_rests[end].parts.size(), MAX_OBJECT_PARTS);
			if (end > a_first && parts + more > MAX_PARTS_PER_MESSAGE) {
				break;
			}
			parts += more;
			++end;
		}
		return end;
	}

	// Whether a shot can be: one shooter (a player and no NPC, or an NPC of id != 0), a record, a known kind, hand and
	// flags, an origin a game can hold, angles within a turn either way, and a power and scale from 0 to 10.
	[[nodiscard]] inline bool ShotHolds(const Shot& a_shot)
	{
		const bool shooter = a_shot.player != 0 ? a_shot.npc == NpcKey{} : a_shot.npc.id != 0;
		const auto angle = [](float a_v) { return std::isfinite(a_v) && std::fabs(a_v) <= 7.0f; };
		const auto amount = [](float a_v) { return std::isfinite(a_v) && a_v >= 0.0f && a_v <= 10.0f; };
		return shooter && a_shot.projectile != 0 && static_cast<std::uint8_t>(a_shot.kind) < SHOT_KIND_COUNT && a_shot.source < SHOT_SOURCE_COUNT &&
		       (a_shot.flags & ~kShotAllFlags) == 0 && InWorld(a_shot.x) && InWorld(a_shot.y) && InWorld(a_shot.z) && angle(a_shot.pitch) &&
		       angle(a_shot.heading) && amount(a_shot.power) && amount(a_shot.scale);
	}

	// What a player took from the world (docs/DESIGN.md, "Taken from the world"): a loose item reference of the load order
	// it picked up (kTaken: out of every world), or a plant or tree it harvested (kHarvested: harvested in every world, and
	// growing back there on that world's own schedule). ref and base in the session's numbering (FormTranslate.h: an entry
	// whose reference or base the reading game lacks is left out); base is the reference's base form, by which the reader
	// checks its own reference is the same thing. playerId and ageHours are the server's (none in kPickups): who took it,
	// and for a harvest how long ago in game hours by the session's clock (AGE_UNKNOWN when it can't say; 0 for one passed
	// on as it comes).
	struct Pickup
	{
		enum Kind : std::uint8_t
		{
			kTaken = 0,
			kHarvested = 1,
		};
		static constexpr std::uint8_t KIND_MAX = kHarvested;
		static constexpr float        AGE_UNKNOWN = -1.0f;

		std::uint32_t ref = 0;
		std::uint32_t base = 0;
		std::uint8_t  kind = kTaken;
		std::uint32_t playerId = 0;
		float         ageHours = AGE_UNKNOWN;

		bool operator==(const Pickup&) const = default;
	};
	// The most entries in one batch, and the most pickups the server keeps for a session (a long evening picks up a few
	// hundred things; an auto-loot mod a few thousand). Past it a new one is not kept or passed on (said once).
	inline constexpr std::size_t MAX_PICKUP_BATCH = 64;
	inline constexpr std::size_t MAX_PICKUPS = 32768;
	// The oldest age a harvest is said with: a million game days (a save of years of play is a few thousand).
	inline constexpr float MAX_PICKUP_AGE_HOURS = 24.0e6f;

	// kPickups (a game's own: playerId and ageHours none) and kRemotePickups (the server's; catchUp: kept ones sent to a
	// joiner or an asker, not one just taken).
	struct PickupBatch
	{
		bool                catchUp = false;
		std::vector<Pickup> entries;

		bool operator==(const PickupBatch&) const = default;
	};

	// The kinds of world trap a session shares (src/game/TrapRules.h says how each is told by its scripts). One-shot kinds
	// are spent once for good; a bear trap is a toggle: a player sets it again.
	enum class TrapKind : std::uint8_t
	{
		kNone = 0,
		kTripwire = 1,   // a tripwire (script Tripwire): snapped, it sets off what it is linked to
		kHinge = 2,      // a trapped chest's or door's hinge trigger (TrapTriggerHinge): set off, or disarmed
		kRockfall = 3,   // a rigged rockfall (TrapRiggedRockfall): falls once
		kBreakaway = 4,  // a breakaway floor or bridge (TrapBreakAwayBase): breaks once
		kBearTrap = 5,   // a bear trap (TrapBear): snapped shut, or set open again
		kSoulGem = 6,    // a magic trap's soul gem (trapSoulGemController): taken off, the trap disarmed
		// A claw door's puzzle (src/game/PuzzleRules.h): no trap, but the same kind of word, a placed reference's script state.
		kPuzzleRing = 7,  // one of its rings: the phase is the position it was turned to, 1 to 3
		kPuzzleDoor = 8,  // its keyhole: opened (kFired), once for good
	};
	inline constexpr std::uint8_t TRAP_KIND_MAX = 8;
	[[nodiscard]] constexpr bool TrapIsPuzzle(TrapKind a_kind) { return a_kind == TrapKind::kPuzzleRing || a_kind == TrapKind::kPuzzleDoor; }
	[[nodiscard]] constexpr bool TrapToggles(TrapKind a_kind) { return a_kind == TrapKind::kBearTrap; }

	// A world trap of the load order that one game spent (docs/DESIGN.md, "Traps"): it went off (kFired), a player disarmed
	// it (kDisarmed), or, for a bear trap only, a player set it open again (kArmed). ref and base in the session's numbering
	// (FormTranslate.h: one a game lacks is left out); base is the reference's base form, by which the reader checks its
	// own reference is the same trap. playerId is the server's (none in kTraps): whose word the session holds.
	struct Trap
	{
		enum Phase : std::uint8_t
		{
			kFired = 1,
			kDisarmed = 2,
			kArmed = 3,
		};
		static constexpr std::uint8_t PHASE_MAX = kArmed;

		std::uint32_t ref = 0;
		std::uint32_t base = 0;
		TrapKind      kind = TrapKind::kNone;
		std::uint8_t  phase = kFired;
		std::uint32_t playerId = 0;
		std::uint32_t cell = 0;  // the cell it stands in, as RefState::cell

		bool operator==(const Trap&) const = default;
	};
	// The most entries in one batch, and the most traps the server keeps for a session (a dungeon holds a few dozen; a long
	// evening a few hundred). Past it a new one is not kept or passed on (said once).
	inline constexpr std::size_t MAX_TRAP_BATCH = 64;
	inline constexpr std::size_t MAX_TRAPS = 8192;

	// Whether a word is one the session can hold: a kind known, a phase known, and kArmed only for a toggle (a one-shot
	// trap is never set again by a word).
	[[nodiscard]] constexpr bool TrapWordFits(TrapKind a_kind, std::uint8_t a_phase)
	{
		const auto kind = static_cast<std::uint8_t>(a_kind);
		if (kind == 0 || kind > TRAP_KIND_MAX || a_phase == 0 || a_phase > Trap::PHASE_MAX) {
			return false;
		}
		if (a_kind == TrapKind::kPuzzleRing) {
			return true;  // a position, 1 to 3
		}
		if (a_kind == TrapKind::kPuzzleDoor) {
			return a_phase == Trap::kFired;
		}
		return a_phase != Trap::kArmed || TrapToggles(a_kind);
	}

	// Whether a word replaces the one the session holds (none: a_old empty). A one-shot trap keeps its first word: spent is
	// spent, whoever says it again (a friend's stand-in set it off there too). A toggle keeps its last word of the other
	// side (a bear trap snapped, set again, snapped); a word of the same side again is no news. A puzzle's ring keeps the
	// last position it was turned to.
	[[nodiscard]] constexpr bool TrapSupersedes(TrapKind a_kind, std::uint8_t a_new, std::optional<std::uint8_t> a_old)
	{
		if (!a_old) {
			return true;
		}
		if (a_kind == TrapKind::kPuzzleRing) {
			return a_new != *a_old;
		}
		if (!TrapToggles(a_kind)) {
			return false;
		}
		const bool shutNow = a_new != Trap::kArmed;  // fired or disarmed: shut
		const bool shutBefore = *a_old != Trap::kArmed;
		return shutNow != shutBefore;
	}

	// kTraps (a game's own: playerId none) and kRemoteTraps (the server's; catchUp: kept ones sent to a joiner or an asker,
	// not one just spent).
	struct TrapBatch
	{
		bool              catchUp = false;
		std::vector<Trap> entries;

		bool operator==(const TrapBatch&) const = default;
	};

	// What lies on an altar that takes armor or weapons (docs/DESIGN.md, "Altars that take armor or weapons"): by form, how many, and
	// by which reference's use it was laid there (0: the altar's own; a pedestal's, whose script uses the altar in turn).
	struct AltarThing
	{
		std::uint32_t base = 0;
		std::uint32_t count = 0;
		std::uint32_t via = 0;
		std::uint32_t playerId = 0;  // who laid it: from the server, and of what is taken (kAltars; 0 there: the sayer)
		std::uint32_t stamp = 0;     // ... by which change of theirs (Altar::stamp), the same

		bool operator==(const AltarThing&) const = default;
	};
	inline constexpr std::size_t MAX_ALTAR_THINGS = 8;

	// One altar. From the server: all that lies there now, nothing included; via: by which reference's use it came to be so; playerId:
	// who changed it last. From a game (kAltars): what its player's uses laid there (things) and took off (took), never all that lies
	// there, as a friend's may lie there that this game has not laid yet. The host's record: all its world has there, as things. cell:
	// the interior cell it stands in, else its worldspace. stamp: the player's changes by number, each higher than the last (0 in the
	// record).
	struct Altar
	{
		std::uint32_t           ref = 0;
		std::uint32_t           via = 0;
		std::uint32_t           playerId = 0;
		std::vector<AltarThing> things;
		std::uint32_t           cell = 0;   // kAltars
		std::uint32_t           stamp = 0;  // kAltars
		std::vector<AltarThing> took;       // kAltars
		// Every world has its own of what it holds (docs/DESIGN.md "Things that hold an item"): the word is only whether it is full,
		// whoever said so last, and nothing is anybody's. No stamp and nothing taken. turn (kRemoteAltars): the words on it, counted.
		bool          each = false;
		std::uint32_t turn = 0;

		bool operator==(const Altar&) const = default;
	};
	inline constexpr std::size_t MAX_ALTAR_BATCH = 32;
	inline constexpr std::uint32_t NO_ALTAR_STAMP = 0xFFFFFFFF;  // no change's
	inline constexpr std::size_t MAX_ALTAR_HANDED = 64;
	inline constexpr std::size_t MAX_ALTARS = 1024;  // the server keeps for a session; past it a new one is not kept (said once)
	inline constexpr std::size_t MAX_HELD_THINGS = 1024;  // ... and of those every world has its own item for (Altar::each), beside them

	// kAltars (record: the host's world had them so before the session: taken only where it has no word yet) and kRemoteAltars
	// (all: part of the answer to an ask, by its number there; last: the end of that, which may hold none). session: whose changes the
	// numbers are of. The last says too which number the asker's next change is to be higher than, and what is to be handed to our
	// player: what they once had and this world of theirs has not.
	struct AltarBatch
	{
		bool               record = false;
		bool               last = false;
		std::vector<Altar> altars;
		bool               all = false;

		std::uint32_t           ask = 0;      // all
		std::uint64_t           session = 0;  // all
		std::uint32_t           stamp = 0;    // last
		std::vector<AltarThing> handed;       // last: a form and how many

		bool operator==(const AltarBatch&) const = default;
	};

	// kAskAltars. ask: the answer names it. known: the newest number of our player's changes that this world of theirs holds, for
	// each session it remembers: a loaded save holds fewer than its player told.
	struct AltarAsk
	{
		struct Known
		{
			std::uint64_t session = 0;
			std::uint32_t stamp = 0;

			bool operator==(const Known&) const = default;
		};
		std::uint32_t      ask = 0;
		std::vector<Known> known;

		bool operator==(const AltarAsk&) const = default;
	};
	inline constexpr std::size_t MAX_ALTAR_SESSIONS = 8;

	// ---- serialization -------------------------------------------------------------

	// The longest start of a_text that is at most a_maxBytes long and doesn't end inside a UTF-8 character: a cut name
	// loses its last character whole, never leaving half of one (which the game would show as junk).
	[[nodiscard]] inline std::string_view Utf8Prefix(std::string_view a_text, std::size_t a_maxBytes)
	{
		if (a_text.size() <= a_maxBytes) {
			return a_text;
		}
		std::size_t length = a_maxBytes;
		// Back off continuation bytes (10xxxxxx) to the start of the character cut through, at most three.
		for (int i = 0; i < 3 && length > 0 && (static_cast<unsigned char>(a_text[length]) & 0xC0) == 0x80; ++i) {
			--length;
		}
		return a_text.substr(0, length);
	}

	class Writer
	{
	public:
		explicit Writer(MessageType a_type) { U8(static_cast<std::uint8_t>(a_type)); }
		Writer() = default;  // bytes inside a message (ModLooks.h): no type in front

		void U8(std::uint8_t a_value) { buffer.push_back(a_value); }
		void U16(std::uint16_t a_value) { Raw(&a_value, sizeof(a_value)); }
		void U32(std::uint32_t a_value) { Raw(&a_value, sizeof(a_value)); }
		void U64(std::uint64_t a_value) { Raw(&a_value, sizeof(a_value)); }
		void F32(float a_value) { Raw(&a_value, sizeof(a_value)); }
		void Bytes(std::span<const std::uint8_t> a_bytes) { Raw(a_bytes.data(), a_bytes.size()); }

		// Cut short at a whole character (Utf8Prefix).
		void Str(std::string_view a_value, std::size_t a_maxLength)
		{
			const auto length = Utf8Prefix(a_value, (std::min<std::size_t>)(a_maxLength, 255)).size();
			U8(static_cast<std::uint8_t>(length));
			Raw(a_value.data(), length);
		}

		// A string longer than Str's 255 bytes may be (a plugin's file name): a U16 length, then the bytes.
		void LongStr(std::string_view a_value, std::size_t a_maxLength)
		{
			const auto length = Utf8Prefix(a_value, (std::min<std::size_t>)(a_maxLength, 0xFFFF)).size();
			U16(static_cast<std::uint16_t>(length));
			Raw(a_value.data(), length);
		}

		[[nodiscard]] const std::vector<std::uint8_t>& Data() const { return buffer; }

	private:
		void Raw(const void* a_data, std::size_t a_size)
		{
			const auto bytes = static_cast<const std::uint8_t*>(a_data);
			buffer.insert(buffer.end(), bytes, bytes + a_size);
		}

		std::vector<std::uint8_t> buffer;
	};

	// Reads values from a packet. Any read past the end sets the failed flag and
	// returns zero, so decoders can read everything and check Ok() once at the end.
	class Reader
	{
	public:
		explicit Reader(std::span<const std::uint8_t> a_data) :
			data(a_data)
		{}

		std::uint8_t  U8() { return Read<std::uint8_t>(); }
		std::uint16_t U16() { return Read<std::uint16_t>(); }
		std::uint32_t U32() { return Read<std::uint32_t>(); }
		std::uint64_t U64() { return Read<std::uint64_t>(); }
		// The only way a float comes off the wire (tests/NumberTests.cpp): one that is no number fails the message as a
		// read past its end does.
		float F32()
		{
			if (floatReads && !failed && offset + sizeof(float) <= data.size()) {
				floatReads->push_back(data.data() + offset);
			}
			const auto value = Read<float>();
			if (!Numbers::All(value)) {
				Numbers::Refuse("a message's (type " + std::to_string(data[0]) + ")");
				failed = true;
				return 0.0f;
			}
			return value;
		}

		// Where this thread's readers found floats, for the test that puts a NaN in each: none is kept in a game.
		inline static thread_local std::vector<const std::uint8_t*>* floatReads = nullptr;

		std::vector<std::uint8_t> Bytes(std::size_t a_size)
		{
			if (failed || a_size > data.size() - offset) {
				failed = true;
				return {};
			}
			const auto part = data.subspan(offset, a_size);
			offset += a_size;
			return { part.begin(), part.end() };
		}

		std::string Str(std::size_t a_maxLength)
		{
			const auto length = U8();
			if (failed || length > a_maxLength || offset + length > data.size()) {
				failed = true;
				return {};
			}
			std::string out(reinterpret_cast<const char*>(data.data() + offset), length);
			offset += length;
			// Every string on the wire is text someone reads (a name, a reason, a line): control
			// characters are dropped here, before any of it reaches a HUD, a log or a status line.
			std::erase_if(out, [](const unsigned char c) { return c < 0x20 || c == 0x7F; });
			return out;
		}

		// Writer::LongStr's string, its control characters dropped as Str's are.
		std::string LongStr(std::size_t a_maxLength)
		{
			const auto length = U16();
			if (failed || length > a_maxLength || offset + length > data.size()) {
				failed = true;
				return {};
			}
			std::string out(reinterpret_cast<const char*>(data.data() + offset), length);
			offset += length;
			std::erase_if(out, [](const unsigned char c) { return c < 0x20 || c == 0x7F; });
			return out;
		}

		[[nodiscard]] bool Ok() const { return !failed; }
		// Everything read, and all of it there: a read that ran past the end leaves the offset short of it, except one
		// that began exactly at the end, which read nothing and must not pass as the end reached.
		[[nodiscard]] bool AtEnd() const { return !failed && offset == data.size(); }

	private:
		template <class T>
		T Read()
		{
			if (failed || offset + sizeof(T) > data.size()) {
				failed = true;
				return T{};
			}
			T value;
			std::memcpy(&value, data.data() + offset, sizeof(T));
			offset += sizeof(T);
			return value;
		}

		std::span<const std::uint8_t> data;
		std::size_t                   offset = 0;
		bool                          failed = false;
	};

	inline std::optional<MessageType> PeekType(std::span<const std::uint8_t> a_data)
	{
		if (a_data.empty()) {
			return std::nullopt;
		}
		return static_cast<MessageType>(a_data[0]);
	}

	// Each Encode returns a complete packet; each Decode expects one (including the type byte)
	// and returns nullopt if it is malformed.

	inline void WriteState(Writer& a_writer, const PlayerState& a_state)
	{
		a_writer.U32(a_state.sequence);
		a_writer.U32(a_state.cell);
		a_writer.U32(a_state.worldspace);
		a_writer.F32(a_state.x);
		a_writer.F32(a_state.y);
		a_writer.F32(a_state.z);
		a_writer.F32(a_state.heading);
		a_writer.F32(a_state.speed);
		a_writer.U8(a_state.flags);
		a_writer.U32(a_state.sentMs);
		a_writer.U8(a_state.direction);
		a_writer.U8(static_cast<std::uint8_t>(a_state.pitch));
	}

	inline PlayerState ReadState(Reader& a_reader)
	{
		PlayerState state;
		state.sequence = a_reader.U32();
		state.cell = a_reader.U32();
		state.worldspace = a_reader.U32();
		state.x = a_reader.F32();
		state.y = a_reader.F32();
		state.z = a_reader.F32();
		state.heading = a_reader.F32();
		state.speed = std::clamp(a_reader.F32(), 0.0f, MOST_SPEED);
		state.flags = a_reader.U8();
		state.sentMs = a_reader.U32();
		state.direction = a_reader.U8();
		state.pitch = static_cast<std::int8_t>(a_reader.U8());
		return state;
	}

	// The bytes one name of a plugin list takes on the wire: its U16 length and its bytes, cut at MAX_PLUGIN_NAME_LENGTH.
	[[nodiscard]] inline std::size_t PluginNameBytes(std::string_view a_name)
	{
		return sizeof(std::uint16_t) + Utf8Prefix(a_name, MAX_PLUGIN_NAME_LENGTH).size();
	}

	// How many of a_plugins, from the first, a plugin list carries: at most a_max names in at most MAX_PLUGIN_LIST_BYTES.
	[[nodiscard]] inline std::size_t PluginsCarried(const std::vector<std::string>& a_plugins, std::size_t a_max = MAX_PLUGINS)
	{
		std::size_t bytes = sizeof(std::uint16_t);
		std::size_t count = 0;
		for (; count < a_plugins.size() && count < a_max; ++count) {
			bytes += PluginNameBytes(a_plugins[count]);
			if (bytes > MAX_PLUGIN_LIST_BYTES) {
				break;
			}
		}
		return count;
	}

	// The list goes on the wire whole and as it is: no name left off, none cut short. A game checks it before it joins
	// and says why it can't, rather than send a list the host would compare cut.
	[[nodiscard]] inline bool PluginsFit(const std::vector<std::string>& a_plugins, std::size_t a_max = MAX_PLUGINS)
	{
		return PluginsCarried(a_plugins, a_max) == a_plugins.size() &&
		       std::ranges::all_of(a_plugins, [](const std::string& a_name) { return a_name.size() <= MAX_PLUGIN_NAME_LENGTH; });
	}

	// A list of plugins: a U16 count, then each name (LongStr, at most MAX_PLUGIN_NAME_LENGTH bytes). At most a_max names
	// and MAX_PLUGIN_LIST_BYTES in all (PluginsCarried); past either the rest are left off, whole names only.
	inline void WritePlugins(Writer& a_writer, const std::vector<std::string>& a_plugins, std::size_t a_max = MAX_PLUGINS)
	{
		const auto count = PluginsCarried(a_plugins, a_max);
		a_writer.U16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			a_writer.LongStr(a_plugins[i], MAX_PLUGIN_NAME_LENGTH);
		}
	}

	// None for more than a_max names, a name too long or a list past MAX_PLUGIN_LIST_BYTES (the reader has failed then,
	// or it is no list WritePlugins writes).
	inline std::optional<std::vector<std::string>> ReadPlugins(Reader& a_reader, std::size_t a_max = MAX_PLUGINS)
	{
		const auto count = a_reader.U16();
		if (!a_reader.Ok() || count > a_max) {
			return std::nullopt;
		}
		std::vector<std::string> plugins;
		plugins.reserve(count);
		std::size_t bytes = sizeof(std::uint16_t);
		for (std::uint16_t i = 0; i < count && a_reader.Ok(); ++i) {
			plugins.push_back(a_reader.LongStr(MAX_PLUGIN_NAME_LENGTH));
			bytes += PluginNameBytes(plugins.back());
		}
		if (!a_reader.Ok() || bytes > MAX_PLUGIN_LIST_BYTES) {
			return std::nullopt;
		}
		return plugins;
	}

	inline std::vector<std::uint8_t> Encode(const Hello& a_msg)
	{
		Writer w{ MessageType::kHello };
		w.U32(a_msg.magic);
		w.U16(a_msg.version);
		w.U32(a_msg.contentHash);
		w.Str(a_msg.name, MAX_NAME_LENGTH);
		w.U64(a_msg.identity);
		const bool proof = a_msg.proof.size() == CHALLENGE_PROOF_SIZE;
		w.U8(proof ? 1 : 0);
		if (proof) {
			w.Bytes(a_msg.proof);
		}
		WritePlugins(w, a_msg.plugins);
		return w.Data();
	}

	// The most bytes Encode(Hello) writes: the fields before the list at their longest, then the longest list. The tests
	// encode that hello too, so a field added above without a change here is caught.
	inline constexpr std::size_t MAX_HELLO_SIZE = sizeof(std::uint8_t) + sizeof(std::uint32_t) + sizeof(std::uint16_t) + sizeof(std::uint32_t) +
	                                              (1 + MAX_NAME_LENGTH) + sizeof(std::uint64_t) + (1 + CHALLENGE_PROOF_SIZE) + MAX_PLUGIN_LIST_BYTES;
	static_assert(MAX_HELLO_SIZE <= MAX_MESSAGE_SIZE, "a hello goes in one message on every transport");
	static_assert(MAX_PLUGINS <= 0xFFFF, "a plugin list's count is a U16");

	// A hello of another version (or with another magic) is read up to its version only: the rest may be laid out
	// otherwise, and the server needs no more to say the versions differ.
	inline std::optional<Hello> DecodeHello(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Hello msg;
		msg.magic = r.U32();
		msg.version = r.U16();
		if (!r.Ok()) {
			return std::nullopt;
		}
		if (msg.magic != MAGIC || msg.version != VERSION) {
			return msg;
		}
		msg.contentHash = r.U32();
		msg.name = r.Str(MAX_NAME_LENGTH);
		msg.identity = r.U64();
		const auto proof = r.U8();
		if (proof > 1) {
			return std::nullopt;
		}
		if (proof == 1) {
			msg.proof = r.Bytes(CHALLENGE_PROOF_SIZE);
		}
		auto plugins = ReadPlugins(r);
		if (!plugins || !r.AtEnd()) {
			return std::nullopt;
		}
		msg.plugins = std::move(*plugins);
		return msg;
	}

	// kChallenge: asks for HMAC-SHA256 of the nonce under PBKDF2-HMAC-SHA256(password, salt, rounds) (common/JoinProof.h), in the
	// same hello said again. The salt is the server's for its run; the nonce is new for each ask and good for one answer.
	struct Challenge
	{
		std::uint32_t             rounds = 0;  // of PBKDF2: a game answers only JoinProof::RoundsOk
		std::vector<std::uint8_t> salt;   // CHALLENGE_SALT_SIZE bytes
		std::vector<std::uint8_t> nonce;  // CHALLENGE_NONCE_SIZE bytes
		bool operator==(const Challenge&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const Challenge& a_msg)
	{
		Writer w{ MessageType::kChallenge };
		w.U32(a_msg.rounds);
		w.Bytes(a_msg.salt);
		w.Bytes(a_msg.nonce);
		return w.Data();
	}

	inline std::optional<Challenge> DecodeChallenge(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Challenge msg;
		msg.rounds = r.U32();
		msg.salt = r.Bytes(CHALLENGE_SALT_SIZE);
		msg.nonce = r.Bytes(CHALLENGE_NONCE_SIZE);
		if (!r.Ok() || !r.AtEnd() || msg.salt.size() != CHALLENGE_SALT_SIZE || msg.nonce.size() != CHALLENGE_NONCE_SIZE) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const Welcome& a_msg)
	{
		Writer w{ MessageType::kWelcome };
		w.U32(a_msg.playerId);
		w.U64(a_msg.sessionId);
		w.U32(a_msg.hostId);
		w.U8(a_msg.rules.catchUpXp);
		w.U8(a_msg.rules.shareCombatXp);
		return w.Data();
	}

	inline std::optional<Welcome> DecodeWelcome(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Welcome msg;
		msg.playerId = r.U32();
		msg.sessionId = r.U64();
		msg.hostId = r.U32();
		msg.rules.catchUpXp = r.U8();
		msg.rules.shareCombatXp = r.U8();
		msg.rules = Clamped(msg.rules);
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const Reject& a_msg)
	{
		Writer w{ MessageType::kReject };
		w.Str(a_msg.reason, MAX_REASON_LENGTH);
		return w.Data();
	}

	inline std::optional<Reject> DecodeReject(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Reject msg;
		msg.reason = r.Str(MAX_REASON_LENGTH);
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const PlayerJoined& a_msg)
	{
		Writer w{ MessageType::kPlayerJoined };
		w.U32(a_msg.playerId);
		w.Str(a_msg.name, MAX_NAME_LENGTH);
		return w.Data();
	}

	// A player's new name (kName), with what a PlayerJoined has: from a game playerId 0, from the server the player named.
	inline std::vector<std::uint8_t> EncodeName(const PlayerJoined& a_msg)
	{
		Writer w{ MessageType::kName };
		w.U32(a_msg.playerId);
		w.Str(a_msg.name, MAX_NAME_LENGTH);
		return w.Data();
	}

	inline std::optional<PlayerJoined> DecodePlayerJoined(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		PlayerJoined msg;
		msg.playerId = r.U32();
		msg.name = r.Str(MAX_NAME_LENGTH);
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const PlayerLeft& a_msg)
	{
		Writer w{ MessageType::kPlayerLeft };
		w.U32(a_msg.playerId);
		return w.Data();
	}

	inline std::optional<PlayerLeft> DecodePlayerLeft(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		PlayerLeft msg;
		msg.playerId = r.U32();
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const PlayerState& a_msg)
	{
		Writer w{ MessageType::kPlayerState };
		WriteState(w, a_msg);
		return w.Data();
	}

	// None for a state that is cut short, has bytes left over, or holds a position no game could be at.
	inline std::optional<PlayerState> DecodePlayerState(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto state = ReadState(r);
		if (!r.AtEnd() || !state.IsFinite()) {
			return std::nullopt;
		}
		return state;
	}

	inline std::vector<std::uint8_t> Encode(const RemoteState& a_msg)
	{
		Writer w{ MessageType::kRemoteState };
		w.U32(a_msg.playerId);
		WriteState(w, a_msg.state);
		return w.Data();
	}

	inline std::optional<RemoteState> DecodeRemoteState(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RemoteState msg;
		msg.playerId = r.U32();
		msg.state = ReadState(r);
		if (!r.AtEnd() || !msg.state.IsFinite()) {
			return std::nullopt;
		}
		return msg;
	}

	// a_type: kHeartbeat or kHeartbeatAck (the answer carries the token back).
	inline std::vector<std::uint8_t> Encode(const Heartbeat& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		w.U32(a_msg.token);
		return w.Data();
	}

	inline std::optional<Heartbeat> DecodeHeartbeat(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Heartbeat msg;
		msg.token = r.U32();
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline void WriteLooks(Writer& a_writer, const PlayerLooks& a_looks)
	{
		a_writer.U32(a_looks.race);
		a_writer.U8(a_looks.female ? 1 : 0);
		a_writer.F32(a_looks.weight);
		const auto count = (std::min)(a_looks.worn.size(), MAX_WORN);
		a_writer.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			a_writer.U32(a_looks.worn[i].id);
			a_writer.U32(a_looks.worn[i].slots);
			a_writer.U8(a_looks.worn[i].kind);
		}
		a_writer.U32(a_looks.faceRace);
		a_writer.U32(a_looks.right);
		a_writer.U32(a_looks.left);
		a_writer.U32(a_looks.ammo);
		a_writer.U32(a_looks.voice);
		a_writer.U8(a_looks.unnamed);
	}

	// None for more than MAX_WORN items or one of no known kind, a sex byte other than 0 or 1, a weight that is not 0 to 100 (another player's
	// game sent it: it would go onto a stand-in's body as it is), or an unnamed bit this version does not know.
	inline std::optional<PlayerLooks> ReadLooks(Reader& a_reader)
	{
		PlayerLooks looks;
		looks.race = a_reader.U32();
		const auto female = a_reader.U8();
		looks.weight = a_reader.F32();
		const auto count = a_reader.U8();
		if (!a_reader.Ok() || female > 1 || count > MAX_WORN || !looks.IsFinite() || looks.weight < 0.0f || looks.weight > 100.0f) {
			return std::nullopt;
		}
		looks.female = female == 1;
		looks.worn.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			Worn piece;
			piece.id = a_reader.U32();
			piece.slots = a_reader.U32();
			piece.kind = a_reader.U8();
			if (piece.kind >= Worn::kKinds) {
				return std::nullopt;
			}
			looks.worn.push_back(piece);
		}
		looks.faceRace = a_reader.U32();
		looks.right = a_reader.U32();
		looks.left = a_reader.U32();
		looks.ammo = a_reader.U32();
		looks.voice = a_reader.U32();
		looks.unnamed = a_reader.U8();
		if (!a_reader.Ok() || (looks.unnamed & ~kAllLooksUnnamed) != 0) {
			return std::nullopt;
		}
		return looks;
	}

	inline std::vector<std::uint8_t> Encode(const PlayerLooks& a_msg)
	{
		Writer w{ MessageType::kPlayerLooks };
		WriteLooks(w, a_msg);
		return w.Data();
	}

	inline std::optional<PlayerLooks> DecodePlayerLooks(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		auto looks = ReadLooks(r);
		if (!looks || !r.AtEnd()) {
			return std::nullopt;
		}
		return looks;
	}

	inline std::vector<std::uint8_t> Encode(const RemoteLooks& a_msg)
	{
		Writer w{ MessageType::kRemoteLooks };
		w.U32(a_msg.playerId);
		WriteLooks(w, a_msg.looks);
		return w.Data();
	}

	inline std::optional<RemoteLooks> DecodeRemoteLooks(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RemoteLooks msg;
		msg.playerId = r.U32();
		auto looks = ReadLooks(r);
		if (!looks || !r.AtEnd()) {
			return std::nullopt;
		}
		msg.looks = std::move(*looks);
		return msg;
	}

	inline void WriteFace(Writer& a_writer, const PlayerFace& a_face)
	{
		a_writer.U32(a_face.race);
		a_writer.U8(a_face.female ? 1 : 0);
		const auto parts = (std::min)(a_face.headParts.size(), MAX_FACE_HEAD_PARTS);
		a_writer.U8(static_cast<std::uint8_t>(parts));
		for (std::size_t i = 0; i < parts; ++i) {
			a_writer.U32(a_face.headParts[i]);
		}
		a_writer.U8(a_face.partTypes);
		a_writer.U32(a_face.hairColor);
		a_writer.U32(a_face.hairRgb);
		a_writer.U32(a_face.faceDetails);
		a_writer.U32(a_face.skin);
		a_writer.F32(a_face.height);
		for (const float v : a_face.morphs) {
			a_writer.F32(v);
		}
		for (const auto v : a_face.presets) {
			a_writer.U32(v);
		}
		const auto tints = (std::min)(a_face.tints.size(), MAX_FACE_TINTS);
		a_writer.U8(static_cast<std::uint8_t>(tints));
		for (std::size_t i = 0; i < tints; ++i) {
			const auto& t = a_face.tints[i];
			a_writer.U16(t.index);
			a_writer.U32(t.path);
			a_writer.U32(t.color);
			a_writer.U8(t.value);
			a_writer.U8(t.type);
		}
		a_writer.U32(a_face.bodyTint);
		// A path that can't travel leaves its paint out: a cut one would be another texture, and the reader refuses the face.
		std::vector<const FacePaint*> paints;
		for (const auto& p : a_face.paints) {
			if (paints.size() < MAX_FACE_PAINTS && TexturePathOk(p.path)) {
				paints.push_back(&p);
			}
		}
		a_writer.U8(static_cast<std::uint8_t>(paints.size()));
		for (const auto p : paints) {
			a_writer.Str(p->path, MAX_TEXTURE_PATH);
			a_writer.U32(p->color);
			a_writer.U8(p->value);
			a_writer.U8(p->type);
			a_writer.U8(static_cast<std::uint8_t>((std::min<std::size_t>)(p->order, tints)));
		}
	}

	// A face no game could have is not read: a part count or a tint count past the limit, a kind of head part or tint no
	// game knows, a slider or the height not a finite number (or a height no race has), a preset part the engine could
	// not index, a tint laid on over 100, more paints than a face can hold, a paint of a path that is no texture's or above
	// more tints than there are.
	inline std::optional<PlayerFace> ReadFace(Reader& a_reader)
	{
		PlayerFace face;
		face.race = a_reader.U32();
		const auto female = a_reader.U8();
		const auto parts = a_reader.U8();
		if (!a_reader.Ok() || female > 1 || parts > MAX_FACE_HEAD_PARTS) {
			return std::nullopt;
		}
		face.female = female == 1;
		face.headParts.reserve(parts);
		for (std::size_t i = 0; i < parts; ++i) {
			face.headParts.push_back(a_reader.U32());
		}
		face.partTypes = a_reader.U8();
		face.hairColor = a_reader.U32();
		face.hairRgb = a_reader.U32();
		face.faceDetails = a_reader.U32();
		face.skin = a_reader.U32();
		face.height = a_reader.F32();
		for (auto& v : face.morphs) {
			v = a_reader.F32();
			v = std::fabs(v) <= MAX_FACE_MORPH ? v : (std::numeric_limits<float>::max)();  // FACE_UNSET, as a float
		}
		for (auto& v : face.presets) {
			v = a_reader.U32();
		}
		const auto tints = a_reader.U8();
		if (!a_reader.Ok() || tints > MAX_FACE_TINTS || (face.partTypes >> HEAD_PART_TYPES) != 0 || !std::isfinite(face.height) || face.height < 0.25f ||
			face.height > 4.0f || !std::ranges::all_of(face.morphs, [](float a_v) { return std::isfinite(a_v); }) ||
			!std::ranges::all_of(face.presets, [](std::uint32_t a_v) { return FacePresetOk(a_v); })) {
			return std::nullopt;
		}
		face.tints.reserve(tints);
		for (std::size_t i = 0; i < tints; ++i) {
			FaceTint t;
			t.index = a_reader.U16();
			t.path = a_reader.U32();
			t.color = a_reader.U32();
			t.value = a_reader.U8();
			t.type = a_reader.U8();
			if (t.value > 100 || t.type >= TINT_TYPES) {
				return std::nullopt;
			}
			face.tints.push_back(t);
		}
		face.bodyTint = a_reader.U32();
		const auto paints = a_reader.U8();
		if (!a_reader.Ok() || paints > MAX_FACE_PAINTS) {
			return std::nullopt;
		}
		face.paints.reserve(paints);
		for (std::size_t i = 0; i < paints; ++i) {
			FacePaint p;
			p.path = a_reader.Str(MAX_TEXTURE_PATH);
			p.color = a_reader.U32();
			p.value = a_reader.U8();
			p.type = a_reader.U8();
			p.order = a_reader.U8();
			if (!a_reader.Ok() || !TexturePathOk(p.path) || p.value > 100 || p.type >= TINT_TYPES || p.order > face.tints.size()) {
				return std::nullopt;
			}
			face.paints.push_back(std::move(p));
		}
		return face;
	}

	inline std::vector<std::uint8_t> Encode(const PlayerFace& a_msg)
	{
		Writer w{ MessageType::kPlayerFace };
		WriteFace(w, a_msg);
		return w.Data();
	}

	inline std::optional<PlayerFace> DecodePlayerFace(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		auto face = ReadFace(r);
		if (!face || !r.AtEnd()) {
			return std::nullopt;
		}
		return face;
	}

	inline std::vector<std::uint8_t> Encode(const RemoteFace& a_msg)
	{
		Writer w{ MessageType::kRemoteFace };
		w.U32(a_msg.playerId);
		WriteFace(w, a_msg.face);
		return w.Data();
	}

	inline std::optional<RemoteFace> DecodeRemoteFace(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RemoteFace msg;
		msg.playerId = r.U32();
		auto face = ReadFace(r);
		if (!face || !r.AtEnd()) {
			return std::nullopt;
		}
		msg.face = std::move(*face);
		return msg;
	}

	// The most bytes a face can be, every list at its longest (the tests encode one); a kRemoteFace is 4 more.
	inline constexpr std::size_t MAX_FACE_SIZE = 1 + 4 + 1 + 1 + MAX_FACE_HEAD_PARTS * 4 + 1 + 4 * 4 + 4 + FACE_MORPHS * 4 + FACE_PRESETS * 4 + 1 +
	                                             MAX_FACE_TINTS * (2 + 4 + 4 + 1 + 1) + 4 + 1 + MAX_FACE_PAINTS * (1 + MAX_TEXTURE_PATH + 4 + 1 + 1 + 1);
	static_assert(MAX_FACE_SIZE + 4 <= 8192, "a face stays small");
	static_assert(MAX_FACE_HEAD_PARTS <= 0xFF && MAX_FACE_TINTS <= 0xFF && MAX_FACE_PAINTS <= 0xFF && MAX_TEXTURE_PATH <= 0xFF && HEAD_PART_TYPES <= 8);

	inline std::vector<std::uint8_t> Encode(const PluginTable& a_msg)
	{
		Writer w{ MessageType::kPluginTable };
		WritePlugins(w, a_msg.plugins);
		return w.Data();
	}

	inline std::optional<PluginTable> DecodePluginTable(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		auto plugins = ReadPlugins(r);
		if (!plugins || !r.AtEnd()) {
			return std::nullopt;
		}
		return PluginTable{ std::move(*plugins) };
	}

	inline std::vector<std::uint8_t> Encode(const PlayerMods& a_msg)
	{
		Writer w{ MessageType::kPlayerMods };
		w.U32(a_msg.playerId);
		WritePlugins(w, a_msg.plugins);
		return w.Data();
	}

	inline std::optional<PlayerMods> DecodePlayerMods(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		PlayerMods msg;
		msg.playerId = r.U32();
		auto plugins = ReadPlugins(r);
		if (!plugins || !r.AtEnd()) {
			return std::nullopt;
		}
		msg.plugins = std::move(*plugins);
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const Rules& a_msg)
	{
		Writer w{ MessageType::kRules };
		w.U8(static_cast<std::uint8_t>((a_msg.friendlyFire ? 1 : 0) | (a_msg.duels ? 2 : 0) | (a_msg.groupUp ? 4 : 0) | (a_msg.menusRunOn ? 8 : 0)));
		w.U16(a_msg.downSeconds);
		w.U8(a_msg.difficulty);
		return w.Data();
	}

	inline std::optional<Rules> DecodeRules(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto fire = r.U8();
		Rules      msg;
		msg.friendlyFire = (fire & 1) != 0;
		msg.duels = (fire & 2) != 0;
		msg.groupUp = (fire & 4) != 0;
		msg.menusRunOn = (fire & 8) != 0;
		msg.downSeconds = r.U16();
		msg.difficulty = r.U8();
		if (!r.AtEnd() || fire > 15 || msg.downSeconds < Rules::MIN_DOWN || msg.downSeconds > Rules::MAX_DOWN ||
			(msg.difficulty > Rules::MAX_DIFFICULTY && msg.difficulty != Rules::OWN_DIFFICULTY)) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const BlowDamage& a_msg)
	{
		Writer w{ MessageType::kBlowDamage };
		w.U32(a_msg.player);
		w.F32(a_msg.right);
		w.F32(a_msg.left);
		return w.Data();
	}

	inline std::optional<BlowDamage> DecodeBlowDamage(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		BlowDamage msg;
		msg.player = r.U32();
		msg.right = r.F32();
		msg.left = r.F32();
		const auto sound = [](float a_v) { return a_v >= 0.0f && a_v <= BlowDamage::MOST; };  // not a number: neither
		if (!r.AtEnd() || !sound(msg.right) || !sound(msg.left)) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const DuelSay& a_msg)
	{
		Writer w{ MessageType::kDuel };
		w.U8(static_cast<std::uint8_t>(a_msg.word));
		w.U32(a_msg.player);
		return w.Data();
	}

	inline std::optional<DuelSay> DecodeDuelSay(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto word = r.U8();
		DuelSay    msg{ static_cast<DuelWord>(word), r.U32() };
		if (!r.AtEnd() || word < 1 || word > static_cast<std::uint8_t>(DuelWord::kStop)) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const DuelNews& a_msg)
	{
		Writer w{ MessageType::kDuelNews };
		w.U8(static_cast<std::uint8_t>(a_msg.what));
		w.U32(a_msg.first);
		w.U32(a_msg.second);
		return w.Data();
	}

	inline std::optional<DuelNews> DecodeDuelNews(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto what = r.U8();
		DuelNews   msg;
		msg.what = static_cast<DuelWhat>(what);
		msg.first = r.U32();
		msg.second = r.U32();
		if (!r.AtEnd() || what < 1 || what > static_cast<std::uint8_t>(DuelWhat::kOver)) {
			return std::nullopt;
		}
		return msg;
	}

	namespace detail
	{
		inline void WriteIds(Writer& w, const std::vector<std::uint32_t>& a_ids, std::size_t a_most)
		{
			const auto count = (std::min)(a_ids.size(), a_most);
			w.U16(static_cast<std::uint16_t>(count));
			for (std::size_t i = 0; i < count; ++i) {
				w.U32(a_ids[i]);
			}
		}

		inline bool ReadIds(Reader& r, std::vector<std::uint32_t>& a_ids, std::size_t a_most)
		{
			const auto count = r.U16();
			if (!r.Ok() || count > a_most) {
				return false;
			}
			for (std::uint16_t i = 0; i < count && r.Ok(); ++i) {
				a_ids.push_back(r.U32());
			}
			return r.Ok();
		}
	}

	// kHouses: the rule, the houses, the chosen, the held (each a count and the IDs), then a count and each claim: the container, its house,
	// the rule and whether it is fresh.
	inline std::vector<std::uint8_t> Encode(const HouseClaim& a_msg)
	{
		Writer w{ MessageType::kHouses };
		w.U8(static_cast<std::uint8_t>(a_msg.rule));
		detail::WriteIds(w, a_msg.houses, MAX_HOUSES);
		detail::WriteIds(w, a_msg.chosen, MAX_HOUSE_CHOSEN);
		detail::WriteIds(w, a_msg.held, MAX_HOUSE_HELD);
		const auto count = (std::min)(a_msg.claims.size(), MAX_CLAIMS);
		w.U16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.claims[i].chest);
			w.U32(a_msg.claims[i].house);
			w.U8(static_cast<std::uint8_t>(a_msg.claims[i].rule));
			w.U8(a_msg.claims[i].fresh ? 1 : 0);
		}
		return w.Data();
	}

	inline std::optional<HouseClaim> DecodeHouseClaim(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto rule = r.U8();
		HouseClaim msg;
		if (rule >= HOUSE_RULES || !detail::ReadIds(r, msg.houses, MAX_HOUSES) || !detail::ReadIds(r, msg.chosen, MAX_HOUSE_CHOSEN) ||
			!detail::ReadIds(r, msg.held, MAX_HOUSE_HELD)) {
			return std::nullopt;
		}
		const auto count = r.U16();
		if (!r.Ok() || count > MAX_CLAIMS) {
			return std::nullopt;
		}
		for (std::uint16_t i = 0; i < count && r.Ok(); ++i) {
			ChestClaim claim{ .chest = r.U32(), .house = r.U32() };
			const auto its = r.U8();
			const auto fresh = r.U8();
			if (its == 0 || its >= HOUSE_RULES || fresh > 1) {
				return std::nullopt;
			}
			claim.rule = static_cast<HouseRule>(its);
			claim.fresh = fresh == 1;
			msg.claims.push_back(claim);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		msg.rule = static_cast<HouseRule>(rule);
		return msg;
	}

	// kHouseChests: the house, then a count and the chests.
	inline std::vector<std::uint8_t> Encode(const HouseChestList& a_msg)
	{
		Writer w{ MessageType::kHouseChests };
		w.U32(a_msg.house);
		detail::WriteIds(w, a_msg.chests, MAX_HOUSE_CHESTS);
		return w.Data();
	}

	inline std::optional<HouseChestList> DecodeHouseChestList(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		HouseChestList msg{ .house = r.U32() };
		if (!detail::ReadIds(r, msg.chests, MAX_HOUSE_CHESTS) || !r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kHouseRights: the session's rule, the reader's, their chosen, then a count and each closed house with its owner's name, the containers held,
	// a count and each container claimed (bit 0: closed to the reader, bit 1: the reader's too) with another owner's name, and a count and each claim refused.
	inline std::vector<std::uint8_t> Encode(const HouseRights& a_msg)
	{
		Writer w{ MessageType::kHouseRights };
		w.U8(static_cast<std::uint8_t>(a_msg.session));
		w.U8(static_cast<std::uint8_t>(a_msg.rule));
		detail::WriteIds(w, a_msg.chosen, MAX_HOUSE_CHOSEN);
		const auto count = (std::min)(a_msg.closed.size(), MAX_HOUSES_CLOSED);
		w.U16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.closed[i].house);
			w.Str(a_msg.closed[i].owner, MAX_NAME_LENGTH);
		}
		detail::WriteIds(w, a_msg.held, MAX_HOUSES_HELD);
		const auto claimed = (std::min)(a_msg.claimed.size(), MAX_CLAIMED);
		w.U16(static_cast<std::uint16_t>(claimed));
		for (std::size_t i = 0; i < claimed; ++i) {
			w.U32(a_msg.claimed[i].chest);
			w.U8(static_cast<std::uint8_t>((a_msg.claimed[i].closed ? 1 : 0) | (a_msg.claimed[i].ours ? 2 : 0)));
			w.Str(a_msg.claimed[i].owner, MAX_NAME_LENGTH);
		}
		const auto refused = (std::min)(a_msg.refused.size(), MAX_CLAIMS);
		w.U16(static_cast<std::uint16_t>(refused));
		for (std::size_t i = 0; i < refused; ++i) {
			w.U32(a_msg.refused[i].chest);
			w.U8(static_cast<std::uint8_t>(a_msg.refused[i].why));
			w.Str(a_msg.refused[i].owner, MAX_NAME_LENGTH);
		}
		return w.Data();
	}

	inline std::optional<HouseRights> DecodeHouseRights(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto  session = r.U8();
		const auto  rule = r.U8();
		HouseRights msg;
		if (session >= HOUSE_RULES || rule >= HOUSE_RULES || !detail::ReadIds(r, msg.chosen, MAX_HOUSE_CHOSEN)) {
			return std::nullopt;
		}
		msg.session = static_cast<HouseRule>(session);
		msg.rule = static_cast<HouseRule>(rule);
		const auto count = r.U16();
		if (!r.Ok() || count > MAX_HOUSES_CLOSED) {
			return std::nullopt;
		}
		for (std::uint16_t i = 0; i < count && r.Ok(); ++i) {
			HouseRights::Closed closed;
			closed.house = r.U32();
			closed.owner = r.Str(MAX_NAME_LENGTH);
			msg.closed.push_back(std::move(closed));
		}
		if (!r.Ok() || !detail::ReadIds(r, msg.held, MAX_HOUSES_HELD)) {
			return std::nullopt;
		}
		const auto claimed = r.U16();
		if (!r.Ok() || claimed > MAX_CLAIMED) {
			return std::nullopt;
		}
		for (std::uint16_t i = 0; i < claimed && r.Ok(); ++i) {
			HouseRights::Claimed one{ .chest = r.U32() };
			const auto           flags = r.U8();
			if (flags > 3) {
				return std::nullopt;
			}
			one.closed = (flags & 1) != 0;
			one.ours = (flags & 2) != 0;
			one.owner = r.Str(MAX_NAME_LENGTH);
			msg.claimed.push_back(std::move(one));
		}
		const auto refused = r.U16();
		if (!r.Ok() || refused > MAX_CLAIMS) {
			return std::nullopt;
		}
		for (std::uint16_t i = 0; i < refused && r.Ok(); ++i) {
			HouseRights::Refused one{ .chest = r.U32() };
			const auto           why = r.U8();
			if (why >= HouseRights::WHY_COUNT) {
				return std::nullopt;
			}
			one.why = static_cast<HouseRights::Why>(why);
			one.owner = r.Str(MAX_NAME_LENGTH);
			msg.refused.push_back(std::move(one));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const HouseDefault& a_msg)
	{
		Writer w{ MessageType::kHouseDefault };
		w.U8(static_cast<std::uint8_t>(a_msg.rule));
		return w.Data();
	}

	inline std::optional<HouseDefault> DecodeHouseDefault(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto rule = static_cast<HouseRule>(r.U8());
		if (!r.AtEnd() || (rule != HouseRule::kEveryone && rule != HouseRule::kOwner)) {
			return std::nullopt;
		}
		return HouseDefault{ rule };
	}

	inline std::vector<std::uint8_t> Encode(const HostCommand& a_msg)
	{
		Writer w{ MessageType::kHostCommand };
		w.U8(static_cast<std::uint8_t>(a_msg.action));
		w.U32(a_msg.playerId);
		w.U64(a_msg.ban);
		return w.Data();
	}

	inline std::optional<HostCommand> DecodeHostCommand(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto  action = r.U8();
		HostCommand msg;
		msg.playerId = r.U32();
		msg.ban = r.U64();
		if (!r.AtEnd() || action < static_cast<std::uint8_t>(HostAction::kKick) || action > static_cast<std::uint8_t>(HostAction::kUnban)) {
			return std::nullopt;
		}
		msg.action = static_cast<HostAction>(action);
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const Removed& a_msg)
	{
		Writer w{ MessageType::kRemoved };
		w.U8(a_msg.banned ? 1 : 0);
		return w.Data();
	}

	inline std::optional<Removed> DecodeRemoved(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto banned = r.U8();
		if (!r.AtEnd() || banned > 1) {
			return std::nullopt;
		}
		return Removed{ banned != 0 };
	}

	inline std::vector<std::uint8_t> Encode(const HostInfo& a_msg)
	{
		Writer w{ MessageType::kHostInfo };
		w.U8(static_cast<std::uint8_t>(a_msg.result));
		const auto count = (std::min)(a_msg.bans.size(), MAX_BANS_SENT);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U64(a_msg.bans[i].id);
			w.U64(a_msg.bans[i].bannedAt);
			w.Str(a_msg.bans[i].name, MAX_NAME_LENGTH);
		}
		return w.Data();
	}

	inline std::optional<HostInfo> DecodeHostInfo(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto  result = r.U8();
		const auto  count = r.U8();
		HostInfo    msg;
		if (result > static_cast<std::uint8_t>(HostResult::kNotBanned) || count > MAX_BANS_SENT) {
			return std::nullopt;
		}
		msg.result = static_cast<HostResult>(result);
		for (std::size_t i = 0; i < count; ++i) {
			HostInfo::Ban ban;
			ban.id = r.U64();
			ban.bannedAt = r.U64();
			ban.name = r.Str(MAX_NAME_LENGTH);
			msg.bans.push_back(std::move(ban));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const JoinRule& a_msg)
	{
		Writer w{ MessageType::kJoinRule };
		w.U8(a_msg.ask ? 1 : 0);
		return w.Data();
	}

	inline std::optional<JoinRule> DecodeJoinRule(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto ask = r.U8();
		if (!r.AtEnd() || ask > 1) {
			return std::nullopt;
		}
		return JoinRule{ ask != 0 };
	}

	// kJoinWait: the type alone.
	inline std::vector<std::uint8_t> EncodeJoinWait() { return Writer{ MessageType::kJoinWait }.Data(); }

	inline std::vector<std::uint8_t> Encode(const JoinRequests& a_msg)
	{
		Writer     w{ MessageType::kJoinRequests };
		const auto count = (std::min)(a_msg.requests.size(), MAX_JOIN_WAITING);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.requests[i].number);
			w.Str(a_msg.requests[i].name, MAX_NAME_LENGTH);
			w.Str(a_msg.requests[i].account, MAX_NAME_LENGTH);
			// How they come: 0 by address; through Steam 1, on the host's friends list 2, not on it 3; 4 more when they are away.
			const auto& request = a_msg.requests[i];
			w.U8(static_cast<std::uint8_t>((!request.steam ? 0 : !request.steamFriend ? 1 : *request.steamFriend ? 2 : 3) + (request.away ? 4 : 0)));
		}
		return w.Data();
	}

	inline std::optional<JoinRequests> DecodeJoinRequests(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (count > MAX_JOIN_WAITING) {
			return std::nullopt;
		}
		JoinRequests msg;
		for (std::size_t i = 0; i < count; ++i) {
			JoinRequests::Request request;
			request.number = r.U32();
			request.name = r.Str(MAX_NAME_LENGTH);
			request.account = r.Str(MAX_NAME_LENGTH);
			const auto said = r.U8();
			if (said > 7) {
				return std::nullopt;
			}
			request.away = said > 3;
			const auto how = said % 4;
			request.steam = how != 0;
			if (how > 1) {
				request.steamFriend = how == 2;
			}
			msg.requests.push_back(std::move(request));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const JoinAnswer& a_msg)
	{
		Writer w{ MessageType::kJoinAnswer };
		w.U32(a_msg.number);
		w.U8(static_cast<std::uint8_t>(a_msg.verdict));
		return w.Data();
	}

	inline std::optional<JoinAnswer> DecodeJoinAnswer(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		JoinAnswer msg;
		msg.number = r.U32();
		const auto verdict = r.U8();
		if (!r.AtEnd() || verdict < static_cast<std::uint8_t>(JoinVerdict::kLetIn) || verdict > static_cast<std::uint8_t>(JoinVerdict::kBan)) {
			return std::nullopt;
		}
		msg.verdict = static_cast<JoinVerdict>(verdict);
		return msg;
	}

	// kRefState: refId, open, locked, lockLevel, cell. kRemoteRefState: the same, then playerId. None for a part out of its
	// range (open or locked past kUnknown, a level past LEVEL_MAX that is not LEVEL_UNKNOWN).
	inline std::vector<std::uint8_t> Encode(const RefState& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		w.U32(a_msg.refId);
		w.U8(a_msg.open);
		w.U8(a_msg.locked);
		w.U8(a_msg.lockLevel);
		w.U32(a_msg.cell);
		if (a_type == MessageType::kRemoteRefState) {
			w.U32(a_msg.playerId);
		}
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const RefState& a_msg) { return Encode(a_msg, MessageType::kRefState); }

	inline std::optional<RefState> DecodeRefState(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kRefState && type != MessageType::kRemoteRefState) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		RefState msg;
		msg.refId = r.U32();
		msg.open = r.U8();
		msg.locked = r.U8();
		msg.lockLevel = r.U8();
		msg.cell = r.U32();
		if (type == MessageType::kRemoteRefState) {
			msg.playerId = r.U32();
		}
		if (!r.AtEnd() || !RefStateFits(msg)) {
			return std::nullopt;
		}
		return msg;
	}

	// kHostRefs: a count (1 to MAX_HOST_REFS), then each state as kRefState has it. None for one that says nothing.
	inline std::vector<std::uint8_t> Encode(const HostRefs& a_msg)
	{
		Writer     w{ MessageType::kHostRefs };
		const auto count = (std::min)(a_msg.states.size(), MAX_HOST_REFS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& state = a_msg.states[i];
			w.U32(state.refId);
			w.U8(state.open);
			w.U8(state.locked);
			w.U8(state.lockLevel);
			w.U32(state.cell);
		}
		return w.Data();
	}
	inline std::optional<HostRefs> DecodeHostRefs(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kHostRefs) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (!r.Ok() || count == 0 || count > MAX_HOST_REFS) {
			return std::nullopt;
		}
		HostRefs msg;
		msg.states.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			RefState state;
			state.refId = r.U32();
			state.open = r.U8();
			state.locked = r.U8();
			state.lockLevel = r.U8();
			state.cell = r.U32();
			if (!r.Ok() || state.refId == 0 || !RefStateFits(state) || !state.Says()) {
				return std::nullopt;
			}
			msg.states.push_back(state);
		}
		return r.AtEnd() ? std::optional{ std::move(msg) } : std::nullopt;
	}
	// a_states in batches of MAX_HOST_REFS; none for none.
	inline std::vector<std::vector<std::uint8_t>> HostRefBatches(const std::vector<RefState>& a_states)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_states.size(); at += MAX_HOST_REFS) {
			const auto end = (std::min)(a_states.size(), at + MAX_HOST_REFS);
			out.push_back(Encode(HostRefs{ { a_states.begin() + static_cast<std::ptrdiff_t>(at), a_states.begin() + static_cast<std::ptrdiff_t>(end) } }));
		}
		return out;
	}

	inline std::vector<std::uint8_t> Encode(const HostWorld& a_msg)
	{
		Writer w{ MessageType::kHostWorld };
		w.U64(a_msg.world);
		return w.Data();
	}

	inline std::optional<HostWorld> DecodeHostWorld(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kHostWorld) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		const HostWorld msg{ r.U64() };
		return r.AtEnd() && msg.world != 0 ? std::optional{ msg } : std::nullopt;
	}

	// kHostForgot: a count (1 to MAX_HOST_FORGOT), then each reference.
	inline std::vector<std::uint8_t> Encode(const HostForgot& a_msg)
	{
		Writer     w{ MessageType::kHostForgot };
		const auto count = (std::min)(a_msg.refs.size(), MAX_HOST_FORGOT);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.refs[i]);
		}
		return w.Data();
	}

	inline std::optional<HostForgot> DecodeHostForgot(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kHostForgot) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (count == 0 || count > MAX_HOST_FORGOT) {
			return std::nullopt;
		}
		HostForgot msg;
		for (std::size_t i = 0; i < count; ++i) {
			msg.refs.push_back(r.U32());
		}
		return r.AtEnd() ? std::optional{ std::move(msg) } : std::nullopt;
	}

	// kRefRefused: refId, reason, the three parts said, the three parts of the session's word.
	inline std::vector<std::uint8_t> Encode(const RefRefusal& a_msg, MessageType a_type = MessageType::kRefRefused)
	{
		Writer w{ a_type };
		w.U32(a_msg.refId);
		w.U8(a_msg.reason);
		w.U8(a_msg.saidOpen);
		w.U8(a_msg.saidLocked);
		w.U8(a_msg.saidLevel);
		w.U8(a_msg.sessionOpen);
		w.U8(a_msg.sessionLocked);
		w.U8(a_msg.sessionLevel);
		return w.Data();
	}

	inline std::optional<RefRefusal> DecodeRefRefusal(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kRefRefused) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		RefRefusal msg;
		msg.refId = r.U32();
		msg.reason = r.U8();
		msg.saidOpen = r.U8();
		msg.saidLocked = r.U8();
		msg.saidLevel = r.U8();
		msg.sessionOpen = r.U8();
		msg.sessionLocked = r.U8();
		msg.sessionLevel = r.U8();
		const auto part = [](std::uint8_t a_v) { return a_v <= RefState::kUnknown; };
		const auto level = [](std::uint8_t a_v) { return a_v <= RefState::LEVEL_MAX || a_v == RefState::LEVEL_UNKNOWN; };
		if (!r.AtEnd() || msg.reason > RefRefusal::REASON_MAX || !part(msg.saidOpen) || !part(msg.saidLocked) || !level(msg.saidLevel) ||
			!part(msg.sessionOpen) || !part(msg.sessionLocked) || !level(msg.sessionLevel)) {
			return std::nullopt;
		}
		return msg;
	}

	// kActivate: refId, seq, kind, a count (0 to MAX_LENT), then each lent item: base, count. kRemoteActivate: refId,
	// playerId, then the same. None for a lent item of no base or no count, past MAX_LENT, a kind not known, or a trigger
	// that lends (a trigger's lent items are never written).
	inline std::vector<std::uint8_t> Encode(const Activation& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		w.U32(a_msg.refId);
		if (a_type == MessageType::kRemoteActivate) {
			w.U32(a_msg.playerId);
		}
		w.U32(a_msg.seq);
		w.U8(a_msg.kind);
		const auto count = a_msg.kind == Activation::kTrigger ? std::size_t{ 0 } : (std::min)(a_msg.lent.size(), MAX_LENT);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.lent[i].base);
			w.U16(a_msg.lent[i].count);
		}
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const Activation& a_msg) { return Encode(a_msg, MessageType::kActivate); }

	inline std::optional<Activation> DecodeActivation(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kActivate && type != MessageType::kRemoteActivate) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		Activation msg;
		msg.refId = r.U32();
		if (type == MessageType::kRemoteActivate) {
			msg.playerId = r.U32();
		}
		msg.seq = r.U32();
		msg.kind = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_LENT || msg.kind > ACTIVATION_KIND_MAX || (msg.kind == Activation::kTrigger && count != 0)) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count; ++i) {
			LentItem item;
			item.base = r.U32();
			item.count = r.U16();
			if (item.base == 0 || item.count == 0) {
				return std::nullopt;
			}
			msg.lent.push_back(item);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kUseEffects: seq, mechanism, a count (1 to MAX_USE_EFFECTS), then each effect: ref, what (with USE_EFFECT_QUEST), cell,
	// atMs, event (a string, kAnim only). kRemoteUseEffects: playerId first. None for no effect, an effect of no reference, a kind not known, an
	// animation of no event, or another kind with one.
	inline std::vector<std::uint8_t> Encode(const UseEffects& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteUseEffects) {
			w.U32(a_msg.playerId);
		}
		w.U32(a_msg.seq);
		w.U32(a_msg.mechanism);
		const auto count = (std::min)(a_msg.effects.size(), MAX_USE_EFFECTS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& effect = a_msg.effects[i];
			w.U32(effect.ref);
			w.U8(static_cast<std::uint8_t>(effect.what | (effect.quest ? USE_EFFECT_QUEST : 0)));
			w.U32(effect.cell);
			w.U16(effect.atMs);
			w.Str(effect.what == UseEffect::kAnim ? std::string_view{ effect.event } : std::string_view{}, MAX_ANIM_EVENT);
		}
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const UseEffects& a_msg) { return Encode(a_msg, MessageType::kUseEffects); }

	inline std::optional<UseEffects> DecodeUseEffects(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kUseEffects && type != MessageType::kRemoteUseEffects && type != MessageType::kPieceChanges) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		UseEffects msg;
		if (type == MessageType::kRemoteUseEffects) {
			msg.playerId = r.U32();
		}
		msg.seq = r.U32();
		msg.mechanism = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count == 0 || count > MAX_USE_EFFECTS) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count; ++i) {
			UseEffect effect;
			effect.ref = r.U32();
			const auto what = r.U8();
			effect.what = static_cast<std::uint8_t>(what & ~USE_EFFECT_QUEST);
			effect.quest = (what & USE_EFFECT_QUEST) != 0;
			effect.cell = r.U32();
			effect.atMs = r.U16();
			effect.event = r.Str(MAX_ANIM_EVENT);
			if (!r.Ok() || effect.ref == 0 || effect.what > USE_EFFECT_MAX || (effect.what == UseEffect::kAnim) == effect.event.empty()) {
				return std::nullopt;
			}
			msg.effects.push_back(std::move(effect));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kPieceChanges goes as kUseEffects, its use's number, mechanism and moments 0.
	// kHostMarks, kUseMarks, kPieceMarks: a count (1 to MAX_USE_MARK_BATCH), then each mark: ref, cell, on, event (a string, "" for none).
	// None for one of no reference, one that says nothing, or an `on` not known.
	inline std::vector<std::uint8_t> Encode(const UseMarks& a_msg, MessageType a_type)
	{
		Writer     w{ a_type };
		const auto count = (std::min)(a_msg.marks.size(), MAX_USE_MARK_BATCH);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& mark = a_msg.marks[i];
			w.U32(mark.ref);
			w.U32(mark.cell);
			w.U8(mark.on);
			w.Str(mark.event, MAX_ANIM_EVENT);
		}
		return w.Data();
	}

	inline std::optional<UseMarks> DecodeUseMarks(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kHostMarks && type != MessageType::kUseMarks && type != MessageType::kPieceMarks) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (!r.Ok() || count == 0 || count > MAX_USE_MARK_BATCH) {
			return std::nullopt;
		}
		UseMarks msg;
		for (std::uint8_t i = 0; i < count; ++i) {
			UseMark mark;
			mark.ref = r.U32();
			mark.cell = r.U32();
			mark.on = r.U8();
			mark.event = r.Str(MAX_ANIM_EVENT);
			if (!r.Ok() || mark.ref == 0 || mark.on > UseMark::kDisabled || !mark.Says()) {
				return std::nullopt;
			}
			msg.marks.push_back(std::move(mark));
		}
		return r.AtEnd() ? std::optional{ std::move(msg) } : std::nullopt;
	}

	inline std::vector<std::vector<std::uint8_t>> UseMarkBatches(const std::vector<UseMark>& a_marks, MessageType a_type)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_marks.size(); at += MAX_USE_MARK_BATCH) {
			const auto end = (std::min)(a_marks.size(), at + MAX_USE_MARK_BATCH);
			out.push_back(Encode(UseMarks{ { a_marks.begin() + static_cast<std::ptrdiff_t>(at), a_marks.begin() + static_cast<std::ptrdiff_t>(end) } }, a_type));
		}
		return out;
	}

	// kPuzzles, kPuzzleWords: playerId and whether they moved on (kPuzzleWords; 4 bytes and 1) or a byte (kPuzzles: 0 after a use, 1 the
	// host's record's, 2 they moved on), then the group: a count
	// (1 to MAX_PUZZLE_PARTS) of things, each its ref, its cell and a count (1 to MAX_PUZZLE_SCRIPTS) of scripts, each its type, its
	// state and a count (to MAX_PUZZLE_VALUES) of values: name, kind, and 4 bytes. None for a group that does not fit (PuzzleFits).
	inline void WriteGroup(Writer& a_w, const PuzzleGroup& a_group)
	{
		a_w.U8(static_cast<std::uint8_t>(a_group.parts.size()));
		for (const auto& part : a_group.parts) {
			a_w.U32(part.ref);
			a_w.U32(part.cell);
			a_w.U8(static_cast<std::uint8_t>(part.scripts.size()));
			for (const auto& script : part.scripts) {
				a_w.Str(script.type, MAX_PUZZLE_NAME);
				a_w.Str(script.state, MAX_PUZZLE_NAME);
				a_w.U8(static_cast<std::uint8_t>(script.values.size()));
				for (const auto& value : script.values) {
					a_w.Str(value.name, MAX_PUZZLE_NAME);
					a_w.U8(value.kind);
					if (value.kind == PuzzleValue::kFloat) {
						a_w.F32(value.real);
					} else {
						a_w.U32(static_cast<std::uint32_t>(value.whole));
					}
				}
			}
		}
	}
	inline std::optional<PuzzleGroup> ReadGroup(Reader& a_r)
	{
		PuzzleGroup group;
		const auto  parts = a_r.U8();
		if (!a_r.Ok() || parts > MAX_PUZZLE_PARTS) {
			return std::nullopt;
		}
		for (std::uint8_t p = 0; p < parts && a_r.Ok(); ++p) {
			PuzzlePart part;
			part.ref = a_r.U32();
			part.cell = a_r.U32();
			const auto scripts = a_r.U8();
			if (scripts > MAX_PUZZLE_SCRIPTS) {
				return std::nullopt;
			}
			for (std::uint8_t s = 0; s < scripts && a_r.Ok(); ++s) {
				PuzzleScript script;
				script.type = PuzzleName(a_r.Str(MAX_PUZZLE_NAME));
				script.state = PuzzleName(a_r.Str(MAX_PUZZLE_NAME));
				const auto values = a_r.U8();
				if (values > MAX_PUZZLE_VALUES) {
					return std::nullopt;
				}
				for (std::uint8_t v = 0; v < values && a_r.Ok(); ++v) {
					PuzzleValue value;
					value.name = PuzzleName(a_r.Str(MAX_PUZZLE_NAME));
					value.kind = a_r.U8();
					if (value.kind == PuzzleValue::kFloat) {
						value.real = a_r.F32();
					} else {
						value.whole = static_cast<std::int32_t>(a_r.U32());
					}
					script.values.push_back(std::move(value));
				}
				part.scripts.push_back(std::move(script));
			}
			group.parts.push_back(std::move(part));
		}
		return a_r.Ok() && PuzzleFits(group) ? std::optional{ std::move(group) } : std::nullopt;
	}

	inline std::vector<std::uint8_t> Encode(const Puzzles& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kPuzzleWords) {
			w.U32(a_msg.playerId);
			w.U8(a_msg.moved ? 1 : 0);
		} else {
			w.U8(a_msg.moved ? 2 : a_msg.record ? 1 : 0);
		}
		WriteGroup(w, a_msg.group);
		return w.Data();
	}

	inline std::optional<Puzzles> DecodePuzzles(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if ((type != MessageType::kPuzzles && type != MessageType::kPuzzleWords) || a_data.size() > MAX_PUZZLE_BYTES) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		Puzzles msg;
		if (type == MessageType::kPuzzleWords) {
			msg.playerId = r.U32();
			const auto moved = r.U8();
			if (moved > 1) {
				return std::nullopt;
			}
			msg.moved = moved == 1;
		} else {
			const auto kind = r.U8();
			if (kind > 2) {
				return std::nullopt;
			}
			msg.record = kind == 1;
			msg.moved = kind == 2;
		}
		auto group = ReadGroup(r);
		if (!group || !r.AtEnd()) {
			return std::nullopt;
		}
		msg.group = std::move(*group);
		return msg;
	}

	// kQuests, kQuestWorld, kRemoteQuests, kQuestAnswer: playerId (kRemoteQuests only), a count (1 to MAX_QUEST_BATCH), then each
	// entry: questId, kind, index, value, stage. None for an empty batch, a kind not known, an objective state past
	// OBJECTIVE_STATE_MAX, or an answer past ANSWER_MAX. Encode writes at most MAX_QUEST_BATCH entries (Batches splits).
	inline std::vector<std::uint8_t> Encode(const QuestBatch& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteQuests) {
			w.U32(a_msg.playerId);
		}
		const auto count = (std::min)(a_msg.entries.size(), MAX_QUEST_BATCH);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& e = a_msg.entries[i];
			w.U32(e.questId);
			w.U8(e.kind);
			w.U16(e.index);
			w.U8(e.value);
			w.U16(e.stage);
		}
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const QuestBatch& a_msg) { return Encode(a_msg, MessageType::kQuests); }

	// a_entries in batches of MAX_QUEST_BATCH, in order, each encoded as a_type with a_playerId (none for no entries).
	inline std::vector<std::vector<std::uint8_t>> Batches(const std::vector<QuestEntry>& a_entries, MessageType a_type, std::uint32_t a_playerId = 0)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_entries.size(); at += MAX_QUEST_BATCH) {
			QuestBatch batch{ a_playerId, {} };
			const auto end = (std::min)(a_entries.size(), at + MAX_QUEST_BATCH);
			batch.entries.assign(a_entries.begin() + static_cast<std::ptrdiff_t>(at), a_entries.begin() + static_cast<std::ptrdiff_t>(end));
			out.push_back(Encode(batch, a_type));
		}
		return out;
	}

	inline std::optional<QuestBatch> DecodeQuestBatch(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kQuests && type != MessageType::kQuestWorld && type != MessageType::kRemoteQuests && type != MessageType::kQuestAnswer) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		QuestBatch msg;
		if (type == MessageType::kRemoteQuests) {
			msg.playerId = r.U32();
		}
		const auto count = r.U8();
		if (count == 0 || count > MAX_QUEST_BATCH) {
			return std::nullopt;
		}
		msg.entries.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			QuestEntry e;
			e.questId = r.U32();
			e.kind = r.U8();
			e.index = r.U16();
			e.value = r.U8();
			e.stage = r.U16();
			if (e.kind > QuestEntry::KIND_MAX) {
				return std::nullopt;
			}
			const bool badValue = type == MessageType::kQuestAnswer ? e.value > QuestEntry::ANSWER_MAX
			                                                         : (e.kind == QuestEntry::kObjective && e.value > QuestEntry::OBJECTIVE_STATE_MAX);
			if (badValue) {
				return std::nullopt;
			}
			msg.entries.push_back(e);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kQuestPlan: a count (1 to MAX_QUEST_PLAN), then each quest and its number.
	inline std::vector<std::uint8_t> Encode(const QuestPlan& a_msg)
	{
		Writer     w{ MessageType::kQuestPlan };
		const auto count = (std::min)(a_msg.entries.size(), MAX_QUEST_PLAN);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.entries[i].questId);
			w.U64(a_msg.entries[i].print);
		}
		return w.Data();
	}

	// a_prints in messages of MAX_QUEST_PLAN (none for none).
	inline std::vector<std::vector<std::uint8_t>> PlanBatches(const std::vector<QuestPrint>& a_prints)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_prints.size(); at += MAX_QUEST_PLAN) {
			const auto end = (std::min)(a_prints.size(), at + MAX_QUEST_PLAN);
			out.push_back(Encode(QuestPlan{ { a_prints.begin() + static_cast<std::ptrdiff_t>(at), a_prints.begin() + static_cast<std::ptrdiff_t>(end) } }));
		}
		return out;
	}

	inline std::optional<QuestPlan> DecodeQuestPlan(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kQuestPlan) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (count == 0 || count > MAX_QUEST_PLAN) {
			return std::nullopt;
		}
		QuestPlan msg;
		msg.entries.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			QuestPrint e;
			e.questId = r.U32();
			e.print = r.U64();
			msg.entries.push_back(e);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kQuestRules: whether it begins the set, a count (0 only in a message that begins it), then each rule.
	inline std::vector<std::uint8_t> Encode(const QuestRuleSet& a_msg)
	{
		Writer     w{ MessageType::kQuestRules };
		const auto count = (std::min)(a_msg.rules.size(), MAX_QUEST_RULES);
		w.U8(a_msg.first ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& r = a_msg.rules[i];
			w.U32(r.questId);
			w.U16(r.first);
			w.U16(r.last);
			w.U8(r.word);
			w.U8(r.warn);
			w.U8(r.all ? 1 : 0);
		}
		return w.Data();
	}

	// A whole set in messages of MAX_QUEST_RULES, the first of them beginning it (one for an empty set).
	inline std::vector<std::vector<std::uint8_t>> RuleBatches(const std::vector<QuestRule>& a_rules)
	{
		std::vector<std::vector<std::uint8_t>> out;
		std::size_t                            at = 0;
		do {
			const auto end = (std::min)(a_rules.size(), at + MAX_QUEST_RULES);
			out.push_back(Encode(QuestRuleSet{ at == 0, { a_rules.begin() + static_cast<std::ptrdiff_t>(at), a_rules.begin() + static_cast<std::ptrdiff_t>(end) } }));
			at = end;
		} while (at < a_rules.size());
		return out;
	}

	inline std::optional<QuestRuleSet> DecodeQuestRules(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kQuestRules) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		QuestRuleSet msg;
		const auto first = r.U8();
		const auto count = r.U8();
		if (first > 1 || count > MAX_QUEST_RULES || (count == 0 && first == 0)) {
			return std::nullopt;
		}
		msg.first = first != 0;
		msg.rules.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			QuestRule e;
			e.questId = r.U32();
			e.first = r.U16();
			e.last = r.U16();
			e.word = r.U8();
			e.warn = r.U8();
			const auto all = r.U8();
			if (e.first > e.last || e.word >= QuestRule::WORDS || e.warn > QuestRule::MAX_WARN || all > 1) {
				return std::nullopt;
			}
			e.all = all != 0;
			msg.rules.push_back(e);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kSideRows: whether it begins the set, a count (0 only in a message that begins it), then each mark.
	inline std::vector<std::uint8_t> Encode(const SideRows& a_msg)
	{
		Writer     w{ MessageType::kSideRows };
		const auto count = (std::min)(a_msg.marks.size(), MAX_SIDE_MARKS);
		w.U8(a_msg.first ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& m = a_msg.marks[i];
			w.U8(m.story);
			w.U8(m.kind);
			w.U16(m.stage);
			w.U32(m.questId);
		}
		return w.Data();
	}

	// A whole set in messages of MAX_SIDE_MARKS, the first of them beginning it (one for an empty set).
	inline std::vector<std::vector<std::uint8_t>> SideRowBatches(const std::vector<SideMark>& a_marks)
	{
		std::vector<std::vector<std::uint8_t>> out;
		std::size_t                            at = 0;
		do {
			const auto end = (std::min)(a_marks.size(), at + MAX_SIDE_MARKS);
			out.push_back(Encode(SideRows{ at == 0, { a_marks.begin() + static_cast<std::ptrdiff_t>(at), a_marks.begin() + static_cast<std::ptrdiff_t>(end) } }));
			at = end;
		} while (at < a_marks.size());
		return out;
	}

	inline std::optional<SideRows> DecodeSideRows(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kSideRows) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		SideRows   msg;
		const auto first = r.U8();
		const auto count = r.U8();
		if (first > 1 || count > MAX_SIDE_MARKS || (count == 0 && first == 0)) {
			return std::nullopt;
		}
		msg.first = first != 0;
		msg.marks.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			SideMark m;
			m.story = r.U8();
			m.kind = r.U8();
			m.stage = r.U16();
			m.questId = r.U32();
			if (m.story >= MAX_SIDE_STORIES || m.kind >= SideMark::kKinds || m.questId == 0) {
				return std::nullopt;
			}
			msg.marks.push_back(m);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kOwnSides: the turn, whether it is a base, a count, then each story's side, the stories in order.
	inline std::vector<std::uint8_t> Encode(const OwnSides& a_msg)
	{
		Writer     w{ MessageType::kOwnSides };
		const auto count = (std::min)(a_msg.sides.size(), MAX_SIDE_STORIES);
		w.U32(a_msg.turn);
		w.U8(a_msg.base ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U8(a_msg.sides[i].story);
			w.U8(a_msg.sides[i].side);
		}
		return w.Data();
	}

	inline std::optional<OwnSides> DecodeOwnSides(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kOwnSides) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		OwnSides msg;
		msg.turn = r.U32();
		const auto base = r.U8();
		const auto count = r.U8();
		if (base > 1 || count > MAX_SIDE_STORIES) {
			return std::nullopt;
		}
		msg.base = base != 0;
		for (std::uint8_t i = 0; i < count; ++i) {
			OwnSide one;
			one.story = r.U8();
			one.side = r.U8();
			if (one.story >= MAX_SIDE_STORIES || one.side > kBothSides || (!msg.sides.empty() && one.story <= msg.sides.back().story)) {
				return std::nullopt;
			}
			msg.sides.push_back(one);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kSides: the turn of the player's word it answers, a count, then each story, in order.
	inline std::vector<std::uint8_t> Encode(const Sides& a_msg)
	{
		Writer     w{ MessageType::kSides };
		const auto count = (std::min)(a_msg.sides.size(), MAX_SIDE_STORIES);
		w.U32(a_msg.turn);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& s = a_msg.sides[i];
			w.U8(s.story);
			w.U8(s.side);
			w.U8(static_cast<std::uint8_t>((s.apart ? 1 : 0) | (s.split ? 2 : 0)));
			w.U32(s.by);
		}
		return w.Data();
	}

	inline std::optional<Sides> DecodeSides(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kSides) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		Sides msg;
		msg.turn = r.U32();
		const auto count = r.U8();
		if (count > MAX_SIDE_STORIES) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count; ++i) {
			GroupSide s;
			s.story = r.U8();
			s.side = r.U8();
			const auto stands = r.U8();
			s.by = r.U32();
			if (s.story >= MAX_SIDE_STORIES || s.side > kBothSides || stands > 3 || (!msg.sides.empty() && s.story <= msg.sides.back().story)) {
				return std::nullopt;
			}
			s.apart = (stands & 1) != 0;
			s.split = (stands & 2) != 0;
			msg.sides.push_back(s);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kSideAsk: the player (0 from their own game), the story, whether it is a change of sides.
	inline std::vector<std::uint8_t> Encode(const SideAsk& a_msg)
	{
		Writer w{ MessageType::kSideAsk };
		w.U32(a_msg.playerId);
		w.U8(a_msg.story);
		w.U8(a_msg.crown ? 1 : 0);
		return w.Data();
	}

	inline std::optional<SideAsk> DecodeSideAsk(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kSideAsk) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		SideAsk msg;
		msg.playerId = r.U32();
		msg.story = r.U8();
		const auto crown = r.U8();
		if (!r.AtEnd() || msg.story >= MAX_SIDE_STORIES || crown > 1) {
			return std::nullopt;
		}
		msg.crown = crown != 0;
		return msg;
	}

	// kQuestReset: from the host, nothing more; from the server, the host's player id.
	inline std::vector<std::uint8_t> Encode(const QuestReset& a_msg, bool a_fromServer)
	{
		Writer w{ MessageType::kQuestReset };
		if (a_fromServer) {
			w.U32(a_msg.playerId);
		}
		return w.Data();
	}

	inline std::optional<QuestReset> DecodeQuestReset(std::span<const std::uint8_t> a_data, bool a_fromServer)
	{
		if (PeekType(a_data) != MessageType::kQuestReset) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		QuestReset msg;
		if (a_fromServer) {
			msg.playerId = r.U32();
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kQuestReward (no player id: the server knows whose it is) or kRemoteQuestReward (that player's id first): questId,
	// itemId, count. None for no quest or no item, a count of 0 or past MAX_REWARD_COUNT, or bytes after it.
	inline std::vector<std::uint8_t> Encode(const QuestReward& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteQuestReward) {
			w.U32(a_msg.playerId);
		}
		w.U32(a_msg.questId);
		w.U32(a_msg.itemId);
		w.U32(a_msg.count);
		return w.Data();
	}

	inline std::optional<QuestReward> DecodeQuestReward(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kQuestReward && type != MessageType::kRemoteQuestReward) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		QuestReward msg;
		if (type == MessageType::kRemoteQuestReward) {
			msg.playerId = r.U32();
		}
		msg.questId = r.U32();
		msg.itemId = r.U32();
		msg.count = r.U32();
		if (!r.Ok() || !r.AtEnd() || msg.questId == 0 || msg.itemId == 0 || msg.count == 0 || msg.count > MAX_REWARD_COUNT) {
			return std::nullopt;
		}
		return msg;
	}

	// kQuestGifts (whether it is the world's past) or kRemoteQuestGifts (the player id first, 0 for the past): a count (1 to
	// MAX_QUEST_GIFTS), then each gift. None for an entry with no quest or item, a count of 0 or past MAX_REWARD_COUNT, or
	// a flag not known.
	inline std::vector<std::uint8_t> Encode(const QuestGifts& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteQuestGifts) {
			w.U32(a_msg.playerId);
		} else {
			w.U8(a_msg.past ? 1 : 0);
		}
		const auto count = (std::min)(a_msg.gifts.size(), MAX_QUEST_GIFTS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& g = a_msg.gifts[i];
			w.U32(g.questId);
			w.U16(g.stage);
			w.U32(g.itemId);
			w.U32(g.count);
			w.U32(g.giver);
			w.U32(g.placed);
			w.U8(g.flags);
		}
		return w.Data();
	}

	inline std::optional<QuestGifts> DecodeQuestGifts(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kQuestGifts && type != MessageType::kRemoteQuestGifts) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		QuestGifts msg;
		if (type == MessageType::kRemoteQuestGifts) {
			msg.playerId = r.U32();
			msg.past = msg.playerId == 0;
		} else {
			const auto past = r.U8();
			if (past > 1) {
				return std::nullopt;
			}
			msg.past = past != 0;
		}
		const std::size_t count = r.U8();
		if (!r.Ok() || count == 0 || count > MAX_QUEST_GIFTS) {
			return std::nullopt;
		}
		for (std::size_t i = 0; i < count; ++i) {
			QuestGift g;
			g.questId = r.U32();
			g.stage = r.U16();
			g.itemId = r.U32();
			g.count = r.U32();
			g.giver = r.U32();
			g.placed = r.U32();
			g.flags = r.U8();
			if (!r.Ok() || g.questId == 0 || g.itemId == 0 || g.count == 0 || g.count > MAX_REWARD_COUNT || (g.flags & ~QuestGift::kKnownFlags) != 0) {
				return std::nullopt;
			}
			msg.gifts.push_back(g);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// Gifts in messages of MAX_QUEST_GIFTS; none for none.
	inline std::vector<std::vector<std::uint8_t>> GiftBatches(const std::vector<QuestGift>& a_gifts, MessageType a_type, std::uint32_t a_playerId, bool a_past)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_gifts.size(); at += MAX_QUEST_GIFTS) {
			const auto end = (std::min)(a_gifts.size(), at + MAX_QUEST_GIFTS);
			out.push_back(Encode(QuestGifts{ a_playerId, a_past, { a_gifts.begin() + static_cast<std::ptrdiff_t>(at), a_gifts.begin() + static_cast<std::ptrdiff_t>(end) } }, a_type));
		}
		return out;
	}

	// kQuestRun (no player id: the server knows whose it is) or kRemoteQuestRun (the host's player id first): questId,
	// run, flags, then with kFilled a count (0 to MAX_ALIAS_FILLS) and each fill: aliasId, refId, kind. Without kFilled no
	// fills are written. None for no quest, run 0, a flag not known, kFilled with kStopped, a kind not known, a form with
	// a kind that names none (or none with kRef or kLoc), or a count past MAX_ALIAS_FILLS. Encode writes at most
	// MAX_ALIAS_FILLS fills.
	inline std::vector<std::uint8_t> Encode(const QuestRun& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteQuestRun || a_type == MessageType::kFriendRun) {
			w.U32(a_msg.playerId);
		}
		w.U32(a_msg.questId);
		w.U32(a_msg.run);
		w.U8(a_msg.flags);
		if ((a_msg.flags & QuestRun::kFilled) != 0) {
			const auto count = (std::min)(a_msg.fills.size(), MAX_ALIAS_FILLS);
			w.U16(static_cast<std::uint16_t>(count));
			for (std::size_t i = 0; i < count; ++i) {
				const auto& f = a_msg.fills[i];
				w.U32(f.aliasId);
				w.U32(f.refId);
				w.U8(f.kind);
			}
		}
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const QuestRun& a_msg) { return Encode(a_msg, MessageType::kQuestRun); }

	inline std::optional<QuestRun> DecodeQuestRun(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kQuestRun && type != MessageType::kRemoteQuestRun && type != MessageType::kFriendRun) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		QuestRun msg;
		if (type == MessageType::kRemoteQuestRun || type == MessageType::kFriendRun) {
			msg.playerId = r.U32();
		}
		msg.questId = r.U32();
		msg.run = r.U32();
		msg.flags = r.U8();
		if (!r.Ok() || msg.questId == 0 || msg.run == 0 || (msg.flags & ~QuestRun::FLAGS_ALL) != 0 ||
			((msg.flags & QuestRun::kFilled) != 0 && (msg.flags & QuestRun::kStopped) != 0)) {
			return std::nullopt;
		}
		if ((msg.flags & QuestRun::kFilled) != 0) {
			const auto count = r.U16();
			if (!r.Ok() || count > MAX_ALIAS_FILLS) {
				return std::nullopt;
			}
			msg.fills.reserve(count);
			for (std::uint16_t i = 0; i < count; ++i) {
				AliasFill f;
				f.aliasId = r.U32();
				f.refId = r.U32();
				f.kind = r.U8();
				if (!r.Ok() || f.kind > AliasFill::KIND_MAX || (f.kind == AliasFill::kRef || f.kind == AliasFill::kLoc) != (f.refId != 0)) {
					return std::nullopt;
				}
				msg.fills.push_back(f);
			}
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kFriendRunAnswer: the friend's player id, the quest, their number, the answer.
	inline std::vector<std::uint8_t> Encode(const FriendRunAnswer& a_msg)
	{
		Writer w{ MessageType::kFriendRunAnswer };
		w.U32(a_msg.playerId);
		w.U32(a_msg.questId);
		w.U32(a_msg.run);
		w.U8(a_msg.answer);
		return w.Data();
	}

	inline std::optional<FriendRunAnswer> DecodeFriendRunAnswer(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kFriendRunAnswer) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		FriendRunAnswer msg;
		msg.playerId = r.U32();
		msg.questId = r.U32();
		msg.run = r.U32();
		msg.answer = r.U8();
		if (!r.AtEnd() || msg.questId == 0 || msg.run == 0 || msg.answer > FriendRunAnswer::ANSWER_MAX) {
			return std::nullopt;
		}
		return msg;
	}

	// A text with nothing to read in it (empty, or only spaces and the control characters the Reader drops).
	[[nodiscard]] inline bool BlankText(std::string_view a_text)
	{
		return std::ranges::all_of(a_text, [](char a_c) { return a_c == ' ' || static_cast<unsigned char>(a_c) < 0x20; });
	}

	inline std::vector<std::uint8_t> Encode(const ChatSay& a_msg)
	{
		Writer w{ MessageType::kChat };
		w.U32(a_msg.number);
		w.LongStr(a_msg.text, MAX_CHAT_TEXT);
		return w.Data();
	}

	// What a text may hold is ChatText.h's: here only its size, and that there is one.
	inline std::optional<ChatSay> DecodeChatSay(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kChat) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		ChatSay msg;
		msg.number = r.U32();
		msg.text = r.LongStr(MAX_CHAT_TEXT);
		if (!r.AtEnd() || msg.number == 0 || msg.text.empty()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const ChatLine& a_msg)
	{
		Writer w{ MessageType::kRemoteChat };
		w.U32(a_msg.playerId);
		w.LongStr(a_msg.text, MAX_CHAT_TEXT);
		return w.Data();
	}

	inline std::optional<ChatLine> DecodeChatLine(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kRemoteChat) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		ChatLine msg;
		msg.playerId = r.U32();
		msg.text = r.LongStr(MAX_CHAT_TEXT);
		if (!r.AtEnd() || msg.playerId == 0 || msg.text.empty()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const ChatRefusal& a_msg)
	{
		Writer w{ MessageType::kChatRefused };
		w.U32(a_msg.number);
		w.U8(a_msg.reason);
		return w.Data();
	}

	inline std::optional<ChatRefusal> DecodeChatRefusal(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kChatRefused) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		ChatRefusal msg;
		msg.number = r.U32();
		msg.reason = r.U8();
		if (!r.AtEnd() || msg.number == 0 || msg.reason > ChatRefusal::kNotAllowed) {
			return std::nullopt;
		}
		return msg;
	}

	// kLine (no player id: the server knows whose it is) or kRemoteLine (the talker's player id first): kind, speakerKind,
	// speaker, info, response, seq, then the name (Str), the text and the voice (LongStr). None for a kind or speaker kind
	// not known; a kSay with a blank text; a kEnd with a text, a recording or no line number; a line of the talker
	// themselves naming a reference, an info, a response, a name or a recording (their own line is the topic's text alone);
	// an end of a line said near (kNear); a response with no info; any text past its MAX_*.
	inline std::vector<std::uint8_t> Encode(const Line& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteLine) {
			w.U32(a_msg.playerId);
		}
		w.U8(a_msg.kind);
		w.U8(a_msg.speakerKind);
		w.U32(a_msg.speaker);
		w.U32(a_msg.info);
		w.U8(a_msg.response);
		w.U32(a_msg.seq);
		w.Str(a_msg.name, MAX_SPEAKER_NAME);
		w.LongStr(a_msg.text, MAX_LINE_TEXT);
		w.LongStr(a_msg.voice, MAX_VOICE_PATH);
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const Line& a_msg) { return Encode(a_msg, MessageType::kLine); }

	inline std::optional<Line> DecodeLine(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kLine && type != MessageType::kRemoteLine) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		Line msg;
		if (type == MessageType::kRemoteLine) {
			msg.playerId = r.U32();
		}
		msg.kind = r.U8();
		msg.speakerKind = r.U8();
		msg.speaker = r.U32();
		msg.info = r.U32();
		msg.response = r.U8();
		msg.seq = r.U32();
		msg.name = r.Str(MAX_SPEAKER_NAME);
		msg.text = r.LongStr(MAX_LINE_TEXT);
		msg.voice = r.LongStr(MAX_VOICE_PATH);
		if (!r.AtEnd() || msg.seq == 0 || (msg.kind != Line::kSay && msg.kind != Line::kEnd) ||
			(msg.speakerKind != Line::kTalker && msg.speakerKind != Line::kRef && msg.speakerKind != Line::kNear)) {
			return std::nullopt;
		}
		if (msg.speakerKind == Line::kNear && msg.kind != Line::kSay) {
			return std::nullopt;
		}
		if (msg.kind == Line::kSay ? BlankText(msg.text) : (!msg.text.empty() || !msg.voice.empty())) {
			return std::nullopt;
		}
		if (msg.speakerKind == Line::kTalker && (msg.speaker != 0 || msg.info != 0 || msg.response != 0 || !msg.name.empty() || !msg.voice.empty())) {
			return std::nullopt;
		}
		if (msg.response != 0 && msg.info == 0) {
			return std::nullopt;
		}
		return msg;
	}

	// kTalk: ref, on (0 or 1). None for no NPC or an "on" that is neither.
	inline std::vector<std::uint8_t> Encode(const Talk& a_msg)
	{
		Writer w{ MessageType::kTalk };
		w.U32(a_msg.ref);
		w.U8(a_msg.on ? 1 : 0);
		return w.Data();
	}

	inline std::optional<Talk> DecodeTalk(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kTalk) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		Talk msg;
		msg.ref = r.U32();
		const auto on = r.U8();
		if (!r.AtEnd() || msg.ref == 0 || on > 1) {
			return std::nullopt;
		}
		msg.on = on == 1;
		return msg;
	}

	// kTalkAnswer: ref, holderId. None for no NPC or no holder (an answer always names who has it).
	inline std::vector<std::uint8_t> Encode(const TalkAnswer& a_msg)
	{
		Writer w{ MessageType::kTalkAnswer };
		w.U32(a_msg.ref);
		w.U32(a_msg.holderId);
		return w.Data();
	}

	inline std::optional<TalkAnswer> DecodeTalkAnswer(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kTalkAnswer) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		TalkAnswer msg;
		msg.ref = r.U32();
		msg.holderId = r.U32();
		if (!r.AtEnd() || msg.ref == 0 || msg.holderId == 0) {
			return std::nullopt;
		}
		return msg;
	}

	// kClock (no player id: the server knows whose it is) or kRemoteClock (the owner's player id first).
	inline std::vector<std::uint8_t> Encode(const ClockState& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteClock) {
			w.U32(a_msg.playerId);
		}
		w.F32(a_msg.gameHour);
		w.F32(a_msg.daysPassed);
		w.F32(a_msg.timeScale);
		w.U32(a_msg.worldspace);
		w.U32(a_msg.weather);
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const ClockState& a_msg) { return Encode(a_msg, MessageType::kClock); }

	// A clock no game could have (an hour out of the day, a day count or timescale out of range, not a number) is no
	// message: a game never moves its clock by it.
	inline std::optional<ClockState> DecodeClockState(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kClock && type != MessageType::kRemoteClock) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		ClockState msg;
		if (type == MessageType::kRemoteClock) {
			msg.playerId = r.U32();
		}
		msg.gameHour = r.F32();
		msg.daysPassed = r.F32();
		msg.timeScale = r.F32();
		msg.worldspace = r.U32();
		msg.weather = r.U32();
		if (!r.AtEnd() || !std::isfinite(msg.gameHour) || msg.gameHour < 0.0f || msg.gameHour >= 24.0f || !std::isfinite(msg.daysPassed) ||
			msg.daysPassed < 0.0f || msg.daysPassed > MAX_DAYS_PASSED || !std::isfinite(msg.timeScale) || msg.timeScale < 0.0f ||
			msg.timeScale > MAX_TIME_SCALE) {
			return std::nullopt;
		}
		return msg;
	}

	// A list of made parts: a count (0 to MAX_MADE_PARTS) and each effect.
	inline void WriteMade(Writer& a_w, std::span<const MadePart> a_made)
	{
		const auto count = (std::min)(a_made.size(), MAX_MADE_PARTS);
		a_w.U8(static_cast<std::uint8_t>(count));
		for (const auto& part : a_made.first(count)) {
			a_w.U32(part.effect);
			a_w.F32(part.magnitude);
			a_w.U32(part.area);
			a_w.U32(part.duration);
		}
	}
	// False: more than MAX_MADE_PARTS, or cut short.
	[[nodiscard]] inline bool ReadMade(Reader& a_r, std::vector<MadePart>& a_out)
	{
		const auto count = a_r.U8();
		if (!a_r.Ok() || count > MAX_MADE_PARTS) {
			return false;
		}
		for (std::uint8_t i = 0; i < count; ++i) {
			MadePart part;
			part.effect = a_r.U32();
			part.magnitude = a_r.F32();
			part.area = a_r.U32();
			part.duration = a_r.U32();
			a_out.push_back(part);
		}
		return a_r.Ok();
	}

	// An item's marks: 0 for a plain one, else 1 and all of them.
	inline void WriteMarks(Writer& a_w, const ItemMarks& a_marks)
	{
		a_w.U8(a_marks.Plain() ? 0 : 1);
		if (a_marks.Plain()) {
			return;
		}
		a_w.F32(a_marks.health);
		a_w.U32(a_marks.enchantment);
		a_w.U16(a_marks.enchantmentMax);
		a_w.F32(a_marks.charge);
		a_w.U32(a_marks.poison);
		a_w.U16(static_cast<std::uint16_t>((std::min<std::uint32_t>)(a_marks.poisonCount, 0xFFFF)));
		a_w.U8(a_marks.soul);
		a_w.Str(a_marks.name, MAX_ITEM_NAME_LENGTH);
		WriteMade(a_w, a_marks.made);
		WriteMade(a_w, a_marks.poisonMade);
	}
	// False: cut short, or no marks a game could have (MarksHold; said to be there, they are not plain).
	[[nodiscard]] inline bool ReadMarks(Reader& a_r, ItemMarks& a_out)
	{
		const auto has = a_r.U8();
		if (!a_r.Ok() || has > 1) {
			return false;
		}
		if (has == 0) {
			return true;
		}
		a_out.health = a_r.F32();
		a_out.enchantment = a_r.U32();
		a_out.enchantmentMax = a_r.U16();
		a_out.charge = a_r.F32();
		a_out.poison = a_r.U32();
		a_out.poisonCount = a_r.U16();
		a_out.soul = a_r.U8();
		a_out.name = a_r.Str(MAX_ITEM_NAME_LENGTH);
		return ReadMade(a_r, a_out.made) && ReadMade(a_r, a_out.poisonMade) && !a_out.Plain() && MarksHold(a_out);
	}

	// kLoot: a count (1 to MAX_LOOT_BATCH), then each move: tag, holderId, itemId, count, spawner, stolenFrom, life, house, undo, kind, marks. kRemoteLoot: the ask it
	// answers (0: none, moves passed on as they came), the count, then each: number, playerId, tag, holderId, itemId,
	// count, spawner, stolenFrom, life, house, undo, kind, marks. kLootAnswer: the count, then each move as kLoot has it and its answer. None for an empty batch, a kind not known, an answer past ANSWER_MAX, a take or
	// put of a count out of 1 to MAX_LOOT_COUNT (or of no item, in kRemoteLoot), an emptied marker that names an item,
	// or a kRemoteLoot move with no number. Encode writes at most MAX_LOOT_BATCH moves (LootBatches splits).
	inline std::vector<std::uint8_t> Encode(const LootBatch& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteLoot) {
			w.U32(a_msg.ask);
		}
		const auto count = (std::min)(a_msg.entries.size(), MAX_LOOT_BATCH);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& e = a_msg.entries[i];
			if (a_type == MessageType::kRemoteLoot) {
				w.U32(e.number);
				w.U32(e.playerId);
			}
			w.U32(e.tag);
			w.U32(e.holderId);
			w.U32(e.itemId);
			w.U32(e.count);
			w.U32(e.spawner);
			w.U32(e.stolenFrom);
			w.U32(e.life);
			w.U32(e.house);
			w.U8(static_cast<std::uint8_t>((e.undo ? 1 : 0) | (e.back ? 2 : 0)));
			w.U8(e.kind);
			WriteMarks(w, e.marks);
			if (a_type == MessageType::kLootAnswer) {
				w.U8(e.answer);
			}
		}
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const LootBatch& a_msg) { return Encode(a_msg, MessageType::kLoot); }

	// a_entries in batches of MAX_LOOT_BATCH, in order, each encoded as a_type (none for no entries); a_ask: the ask a
	// kRemoteLoot catch-up answers (0: moves passed on as they came).
	inline std::vector<std::vector<std::uint8_t>> LootBatches(const std::vector<LootEntry>& a_entries, MessageType a_type, std::uint32_t a_ask = 0)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_entries.size();) {
			LootBatch batch{ a_ask, {} };
			for (std::size_t marked = 0; at < a_entries.size() && batch.entries.size() < MAX_LOOT_BATCH; ++at) {
				if (!a_entries[at].marks.Plain() && ++marked > MAX_MARKED_BATCH) {
					break;
				}
				batch.entries.push_back(a_entries[at]);
			}
			out.push_back(Encode(batch, a_type));
		}
		return out;
	}

	// Whether a move says something a game could make: a take or a put of an item, 1 to MAX_LOOT_COUNT of it; an emptied
	// marker of no item. The holder is not judged here (FormTranslate may have made it 0: the server refuses that).
	[[nodiscard]] inline bool LootMoveReadable(const LootEntry& a_e)
	{
		if (a_e.kind > LootEntry::KIND_MAX) {
			return false;
		}
		if (a_e.kind == LootEntry::kEmptied) {
			return a_e.itemId == 0 && a_e.marks.Plain();
		}
		if (!a_e.marks.Plain() && (a_e.Pocket() || a_e.spawner != 0 || !MarksHold(a_e.marks))) {
			return false;
		}
		if (a_e.back && (a_e.kind != LootEntry::kTake || a_e.marks.Plain() || a_e.undo)) {
			return false;
		}
		return a_e.itemId != 0 && a_e.count != 0 && a_e.count <= MAX_LOOT_COUNT;
	}

	inline std::optional<LootBatch> DecodeLootBatch(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kLoot && type != MessageType::kRemoteLoot && type != MessageType::kLootAnswer) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		LootBatch msg;
		if (type == MessageType::kRemoteLoot) {
			msg.ask = r.U32();
		}
		const auto count = r.U8();
		if (count == 0 || count > MAX_LOOT_BATCH) {
			return std::nullopt;
		}
		msg.entries.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			LootEntry e;
			if (type == MessageType::kRemoteLoot) {
				e.number = r.U32();
				e.playerId = r.U32();
			}
			e.tag = r.U32();
			e.holderId = r.U32();
			e.itemId = r.U32();
			e.count = r.U32();
			e.spawner = r.U32();
			e.stolenFrom = r.U32();
			e.life = r.U32();
			e.house = r.U32();
			const auto how = r.U8();
			e.undo = (how & 1) != 0;
			e.back = (how & 2) != 0;
			e.kind = r.U8();
			if (!ReadMarks(r, e.marks)) {
				return std::nullopt;
			}
			if (type == MessageType::kLootAnswer) {
				e.answer = r.U8();
				if (e.answer > LootEntry::ANSWER_MAX) {
					return std::nullopt;
				}
			}
			// A game's move and its answer are read even for an item no form names (0: FormTranslate found none on the
			// other side): the server refuses it, and every move a game sends is answered once.
			auto judged = e;
			if (type != MessageType::kRemoteLoot && judged.kind != LootEntry::kEmptied && judged.itemId == 0) {
				judged.itemId = 1;
			}
			if (!LootMoveReadable(judged) || (type == MessageType::kRemoteLoot && e.number == 0)) {
				return std::nullopt;
			}
			msg.entries.push_back(e);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const LootAsk& a_msg)
	{
		Writer w{ MessageType::kAskLoot };
		w.U32(a_msg.ask);
		w.U64(a_msg.logId);
		w.U32(a_msg.from);
		return w.Data();
	}

	// None for an ask of 0 or a from of 0 (the log's numbers start at 1).
	inline std::optional<LootAsk> DecodeLootAsk(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kAskLoot) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		LootAsk msg;
		msg.ask = r.U32();
		msg.logId = r.U64();
		msg.from = r.U32();
		if (!r.AtEnd() || msg.ask == 0 || msg.from == 0) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const LootCaughtUp& a_msg)
	{
		Writer w{ MessageType::kLootCaughtUp };
		w.U32(a_msg.ask);
		w.U64(a_msg.logId);
		w.U32(a_msg.from);
		w.U32(a_msg.next);
		return w.Data();
	}

	// None for an ask of 0, a number of 0 (the log's numbers start at 1) or a from past next.
	inline std::optional<LootCaughtUp> DecodeLootCaughtUp(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kLootCaughtUp) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		LootCaughtUp msg;
		msg.ask = r.U32();
		msg.logId = r.U64();
		msg.from = r.U32();
		msg.next = r.U32();
		if (!r.AtEnd() || msg.ask == 0 || msg.next == 0 || msg.from == 0 || msg.from > msg.next) {

			return std::nullopt;
		}
		return msg;
	}

	// ---- dropped items ----------------------------------------------------------------------------------------------

	namespace detail
	{
		// All of a drop but a made enchantment. A save keeps an item so too (DropToSave): it stays as it is.
		inline void WritePlainDrop(Writer& a_w, const DroppedItem& a_d)
		{
			a_w.U32(a_d.dropId);
			a_w.U32(a_d.ownerId);
			a_w.U64(a_d.nonce);
			a_w.U32(a_d.base);
			a_w.U16(static_cast<std::uint16_t>((std::min)(a_d.count, MAX_DROP_COUNT)));
			a_w.F32(a_d.health);
			a_w.U32(a_d.enchantment);
			a_w.U16(a_d.enchantmentMax);
			a_w.F32(a_d.charge);
			a_w.U32(a_d.poison);
			a_w.U16(static_cast<std::uint16_t>((std::min<std::uint32_t>)(a_d.poisonCount, 0xFFFF)));
			a_w.U8(a_d.soul);
			a_w.Str(a_d.name, MAX_ITEM_NAME_LENGTH);
			a_w.U32(a_d.cell);
			a_w.U32(a_d.worldspace);
			a_w.F32(a_d.x);
			a_w.F32(a_d.y);
			a_w.F32(a_d.z);
			a_w.F32(a_d.angle);
		}

		// Whether a_v is none (-1) or an amount a game holds (a tempered item's health, a weapon's charge).
		[[nodiscard]] inline bool DropAmount(float a_v)
		{
			return a_v == -1.0f || (std::isfinite(a_v) && a_v >= 0.0f && a_v < 1.0e6f);
		}

		// None for a drop no game could place: no nonce, a count out of 1 to MAX_DROP_COUNT, a soul past MAX_SOUL, a
		// health or charge that is neither none (-1) nor an amount, a place out of the world, or a heading that is no
		// number. A base of 0 is read (FormTranslate's "this game lacks it"): the server refuses such a report, and a game
		// places no copy of it.
		inline std::optional<DroppedItem> ReadPlainDrop(Reader& a_r)
		{
			DroppedItem d;
			d.dropId = a_r.U32();
			d.ownerId = a_r.U32();
			d.nonce = a_r.U64();
			d.base = a_r.U32();
			d.count = a_r.U16();
			d.health = a_r.F32();
			d.enchantment = a_r.U32();
			d.enchantmentMax = a_r.U16();
			d.charge = a_r.F32();
			d.poison = a_r.U32();
			d.poisonCount = a_r.U16();
			d.soul = a_r.U8();
			d.name = a_r.Str(MAX_ITEM_NAME_LENGTH);
			d.cell = a_r.U32();
			d.worldspace = a_r.U32();
			d.x = a_r.F32();
			d.y = a_r.F32();
			d.z = a_r.F32();
			d.angle = a_r.F32();
			if (!a_r.Ok() || d.nonce == 0 || d.count == 0 || d.count > MAX_DROP_COUNT || d.soul > MAX_SOUL || !DropAmount(d.health) ||
				!DropAmount(d.charge) || !InWorld(d.x) || !InWorld(d.y) || !InWorld(d.z) || !Numbers::AllAngles(d.angle)) {
				return std::nullopt;
			}
			return d;
		}

		// A drop as the wire has it: then its made enchantment, a count (0 to MAX_MADE_PARTS) and each effect; then whom it is for.
		inline void WriteDrop(Writer& a_w, const DroppedItem& a_d)
		{
			WritePlainDrop(a_w, a_d);
			WriteMade(a_w, a_d.made);
			a_w.U32(a_d.receiverId);
		}

		// None too for a made enchantment past the limits, or on an item that has another.
		inline std::optional<DroppedItem> ReadDrop(Reader& a_r)
		{
			auto drop = ReadPlainDrop(a_r);
			if (!drop) {
				return std::nullopt;
			}
			if (!ReadMade(a_r, drop->made) || !MadeHolds(drop->made) || (!drop->made.empty() && (drop->enchantment != 0 || drop->charge > MAX_MADE_CHARGE))) {
				return std::nullopt;
			}
			drop->receiverId = a_r.U32();
			if (!a_r.Ok()) {
				return std::nullopt;
			}
			return drop;
		}
	}

	// An item as a save keeps it: without its made enchantment, which has a record of its own (DropRules::MadeToBytes).
	[[nodiscard]] inline std::vector<std::uint8_t> DropToSave(const DroppedItem& a_item)
	{
		Writer w{ MessageType::kReportDrop };
		detail::WritePlainDrop(w, a_item);
		return w.Data();
	}
	[[nodiscard]] inline std::optional<DroppedItem> DropFromSave(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		if (r.U8() != static_cast<std::uint8_t>(MessageType::kReportDrop)) {
			return std::nullopt;
		}
		auto drop = detail::ReadPlainDrop(r);
		return drop && r.AtEnd() ? drop : std::nullopt;
	}

	// kReportDrop, kDropPlaced, kDropYours: one drop.
	inline std::vector<std::uint8_t> Encode(const DroppedItem& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		detail::WriteDrop(w, a_msg);
		return w.Data();
	}

	inline std::optional<DroppedItem> DecodeDroppedItem(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kReportDrop && type != MessageType::kDropPlaced && type != MessageType::kDropYours) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		auto drop = detail::ReadDrop(r);
		if (!drop || !r.AtEnd()) {
			return std::nullopt;
		}
		return drop;
	}

	inline std::vector<std::uint8_t> Encode(const ClaimDrop& a_msg)
	{
		Writer w{ MessageType::kClaimDrop };
		w.U32(a_msg.dropId);
		w.U8(static_cast<std::uint8_t>(a_msg.op));
		w.U32(a_msg.nonce);
		return w.Data();
	}

	// None for a drop ID of 0 or a claim not known.
	inline std::optional<ClaimDrop> DecodeClaimDrop(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kClaimDrop) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		ClaimDrop  msg;
		msg.dropId = r.U32();
		const auto op = r.U8();
		msg.nonce = r.U32();
		if (!r.AtEnd() || msg.dropId == 0 || op > static_cast<std::uint8_t>(DropClaim::kKept)) {
			return std::nullopt;
		}
		msg.op = static_cast<DropClaim>(op);
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const DropGone& a_msg)
	{
		Writer w{ MessageType::kDropGone };
		w.U32(a_msg.dropId);
		w.U32(a_msg.takerId);
		w.U32(a_msg.nonce);
		return w.Data();
	}

	inline std::optional<DropGone> DecodeDropGone(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kDropGone) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		DropGone msg;
		msg.dropId = r.U32();
		msg.takerId = r.U32();
		msg.nonce = r.U32();
		if (!r.AtEnd() || msg.dropId == 0) {
			return std::nullopt;
		}
		return msg;
	}

	// kDropRecord: the session, then the made (at most MAX_DROP_RECORD, the newest kept), then the taken (likewise).
	inline std::vector<std::uint8_t> Encode(const DropRecord& a_msg)
	{
		Writer     w{ MessageType::kDropRecord };
		const auto newest = [](std::size_t a_size) { return a_size > MAX_DROP_RECORD ? a_size - MAX_DROP_RECORD : 0; };
		w.U64(a_msg.sessionId);
		const auto madeFrom = newest(a_msg.made.size());
		w.U16(static_cast<std::uint16_t>(a_msg.made.size() - madeFrom));
		for (std::size_t i = madeFrom; i < a_msg.made.size(); ++i) {
			w.U64(a_msg.made[i]);
		}
		const auto takenFrom = newest(a_msg.taken.size());
		w.U16(static_cast<std::uint16_t>(a_msg.taken.size() - takenFrom));
		for (std::size_t i = takenFrom; i < a_msg.taken.size(); ++i) {
			w.U32(a_msg.taken[i]);
		}
		return w.Data();
	}

	inline std::optional<DropRecord> DecodeDropRecord(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kDropRecord) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		DropRecord msg;
		msg.sessionId = r.U64();
		const auto made = r.U16();
		if (!r.Ok() || made > MAX_DROP_RECORD) {
			return std::nullopt;
		}
		msg.made.reserve(made);
		for (std::uint16_t i = 0; i < made; ++i) {
			msg.made.push_back(r.U64());
		}
		const auto taken = r.U16();
		if (!r.Ok() || taken > MAX_DROP_RECORD) {
			return std::nullopt;
		}
		msg.taken.reserve(taken);
		for (std::uint16_t i = 0; i < taken; ++i) {
			msg.taken.push_back(r.U32());
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kDropList: last (0 or 1), a count (0 to MAX_DROPS_PER_PACKET), each drop. Encode writes at most
	// MAX_DROPS_PER_PACKET drops (DropLists splits).
	inline std::vector<std::uint8_t> Encode(const DropBook& a_msg)
	{
		Writer w{ MessageType::kDropBook };
		w.U64(a_msg.id);
		return w.Data();
	}

	inline std::optional<DropBook> DecodeDropBook(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kDropBook) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		const DropBook msg{ r.U64() };
		return r.AtEnd() && msg.id != 0 ? std::optional{ msg } : std::nullopt;
	}

	inline std::vector<std::uint8_t> Encode(const DropsSaved& a_msg)
	{
		Writer     w{ MessageType::kDropsSaved };
		const auto from = a_msg.ids.size() > MAX_DROP_RECORD ? a_msg.ids.size() - MAX_DROP_RECORD : 0;
		w.U16(static_cast<std::uint16_t>(a_msg.ids.size() - from));
		for (std::size_t i = from; i < a_msg.ids.size(); ++i) {
			w.U32(a_msg.ids[i]);
		}
		return w.Data();
	}

	inline std::optional<DropsSaved> DecodeDropsSaved(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kDropsSaved) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		const auto count = r.U16();
		if (!r.Ok() || count > MAX_DROP_RECORD) {
			return std::nullopt;
		}
		DropsSaved msg;
		msg.ids.reserve(count);
		for (std::uint16_t i = 0; i < count; ++i) {
			msg.ids.push_back(r.U32());
		}
		return r.AtEnd() ? std::optional{ std::move(msg) } : std::nullopt;
	}

	inline std::vector<std::uint8_t> Encode(const DropList& a_msg, MessageType a_type = MessageType::kDropList)
	{
		Writer     w{ a_type };
		const auto count = (std::min)(a_msg.drops.size(), MAX_DROPS_PER_PACKET);
		w.U8(a_msg.last ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			detail::WriteDrop(w, a_msg.drops[i]);
		}
		return w.Data();
	}

	// None for a drop in it that has no number.
	inline std::optional<DropList> DecodeDropList(std::span<const std::uint8_t> a_data)
	{
		if (const auto type = PeekType(a_data); type != MessageType::kDropList && type != MessageType::kDropsLent) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		DropList   msg;
		const auto last = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || last > 1 || count > MAX_DROPS_PER_PACKET) {
			return std::nullopt;
		}
		msg.last = last == 1;
		msg.drops.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			auto drop = detail::ReadDrop(r);
			if (!drop || drop->dropId == 0) {
				return std::nullopt;
			}
			msg.drops.push_back(std::move(*drop));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// a_drops in packets of MAX_DROPS_PER_PACKET, the last marked last; one empty packet for none (the list's end still
	// says nothing lies there).
	inline std::vector<std::vector<std::uint8_t>> DropLists(const std::vector<DroppedItem>& a_drops, MessageType a_type = MessageType::kDropList)
	{
		std::vector<std::vector<std::uint8_t>> out;
		std::size_t                            at = 0;
		do {
			DropList   list;
			const auto end = (std::min)(a_drops.size(), at + MAX_DROPS_PER_PACKET);
			list.drops.assign(a_drops.begin() + static_cast<std::ptrdiff_t>(at), a_drops.begin() + static_cast<std::ptrdiff_t>(end));
			list.last = end == a_drops.size();
			out.push_back(Encode(list, a_type));
			at = end;
		} while (at < a_drops.size());
		return out;
	}

	inline void WriteKey(Writer& a_writer, const NpcKey& a_key)
	{
		a_writer.U32(a_key.id);
		a_writer.U32(a_key.spawner);
	}

	inline NpcKey ReadKey(Reader& a_reader)
	{
		NpcKey key;
		key.id = a_reader.U32();
		key.spawner = a_reader.U32();
		return key;
	}

	inline std::vector<std::uint8_t> Encode(const NpcClaims& a_msg)
	{
		Writer     w{ MessageType::kNpcClaims };
		const auto count = (std::min)(a_msg.claims.size(), MAX_NPC_CLAIMS);
		w.U16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.claims[i].key);
			w.U8(static_cast<std::uint8_t>(a_msg.claims[i].why));
		}
		return w.Data();
	}

	// None for more than MAX_NPC_CLAIMS, a claim of no NPC (id 0) or a reason this version does not know.
	inline std::optional<NpcClaims> DecodeNpcClaims(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto count = r.U16();
		if (!r.Ok() || count > MAX_NPC_CLAIMS) {
			return std::nullopt;
		}
		NpcClaims msg;
		msg.claims.reserve(count);
		for (std::uint16_t i = 0; i < count && r.Ok(); ++i) {
			NpcClaim claim;
			claim.key = ReadKey(r);
			const auto why = r.U8();
			if (claim.key.id == 0 || why >= CLAIM_WHY_COUNT) {
				return std::nullopt;
			}
			claim.why = static_cast<ClaimWhy>(why);
			msg.claims.push_back(claim);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcOwners& a_msg)
	{
		Writer     w{ MessageType::kNpcOwners };
		const auto count = (std::min)(a_msg.owners.size(), MAX_NPCS);
		w.U8(a_msg.full ? 1 : 0);
		w.U16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.owners[i].key);
			w.U32(a_msg.owners[i].owner);
		}
		const auto gone = (std::min)(a_msg.gone.size(), MAX_NPC_CLAIMS);
		w.U8(static_cast<std::uint8_t>(gone));
		for (std::size_t i = 0; i < gone; ++i) {
			WriteKey(w, a_msg.gone[i]);
		}
		return w.Data();
	}

	inline std::optional<NpcOwners> DecodeNpcOwners(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto full = r.U8();
		const auto count = r.U16();
		if (!r.Ok() || full > 1 || count > MAX_NPCS) {
			return std::nullopt;
		}
		NpcOwners msg;
		msg.full = full == 1;
		msg.owners.reserve(count);
		for (std::uint16_t i = 0; i < count && r.Ok(); ++i) {
			NpcOwner owner;
			owner.key = ReadKey(r);
			owner.owner = r.U32();
			if (owner.key.id == 0) {
				return std::nullopt;
			}
			msg.owners.push_back(owner);
		}
		const auto gone = r.U8();
		if (!r.Ok() || gone > MAX_NPC_CLAIMS) {
			return std::nullopt;
		}
		msg.gone.reserve(gone);
		for (std::uint8_t i = 0; i < gone && r.Ok(); ++i) {
			const auto key = ReadKey(r);
			if (r.Ok() && (key.id == 0 || !key.IsSpawn())) {
				return std::nullopt;
			}
			msg.gone.push_back(key);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcStates& a_msg)
	{
		Writer     w{ MessageType::kNpcStates };
		const auto count = (std::min)(a_msg.npcs.size(), MAX_NPC_STATES);
		w.U32(a_msg.runner);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.npcs[i].key);
			w.U32(a_msg.npcs[i].base);
			WriteState(w, a_msg.npcs[i].state);
			const auto& graph = a_msg.npcs[i].graph;
			w.U16(static_cast<std::uint16_t>(graph.turnDelta));
			w.U16(static_cast<std::uint16_t>(graph.pitchDelta));
			w.U16(static_cast<std::uint16_t>(graph.targetSpeed));
			w.U8(static_cast<std::uint8_t>((graph.crash ? 1 : 0) | (graph.landing ? 2 : 0) | (graph.mark ? 4 | (std::min)(*graph.mark, MOST_MARK) << 3 : 0)));
		}
		return w.Data();
	}

	// None for more than MAX_NPC_STATES, an NPC of id 0 or a place no game could be at.
	inline std::optional<NpcStates> DecodeNpcStates(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcStates msg;
		msg.runner = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_NPC_STATES) {
			return std::nullopt;
		}
		msg.npcs.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			NpcState npc;
			npc.key = ReadKey(r);
			npc.base = r.U32();
			npc.state = ReadState(r);
			npc.graph.turnDelta = static_cast<std::int16_t>(r.U16());
			npc.graph.pitchDelta = static_cast<std::int16_t>(r.U16());
			npc.graph.targetSpeed = static_cast<std::int16_t>(r.U16());
			const auto bits = r.U8();
			npc.graph.crash = (bits & 1) != 0;
			npc.graph.landing = (bits & 2) != 0;
			if ((bits & 4) != 0) {
				npc.graph.mark = static_cast<std::uint8_t>(bits >> 3);
			}
			if (r.Ok() && (npc.key.id == 0 || !npc.state.IsFinite())) {
				return std::nullopt;
			}
			msg.npcs.push_back(npc);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// An action's stagger: a byte 0 for none, 1 for one, then its size and way.
	inline void WriteStagger(Writer& a_writer, const std::optional<Stagger>& a_stagger)
	{
		a_writer.U8(a_stagger ? 1 : 0);
		if (a_stagger) {
			a_writer.U8(a_stagger->magnitude);
			a_writer.U8(a_stagger->direction);
		}
	}

	// False for a mark that is neither.
	inline bool ReadStagger(Reader& a_reader, std::optional<Stagger>& a_stagger)
	{
		const auto mark = a_reader.U8();
		if (mark > 1) {
			return false;
		}
		if (mark == 1) {
			Stagger stagger;
			stagger.magnitude = a_reader.U8();
			stagger.direction = a_reader.U8();
			a_stagger = stagger;
		}
		return true;
	}

	inline std::vector<std::uint8_t> Encode(const NpcActions& a_msg)
	{
		Writer     w{ MessageType::kNpcActions };
		const auto count = (std::min)(a_msg.actions.size(), MAX_NPC_ACTIONS);
		w.U32(a_msg.runner);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.actions[i].key);
			w.U32(a_msg.actions[i].sentMs);
			w.Str(a_msg.actions[i].event, MAX_EVENT_NAME);
			WriteStagger(w, a_msg.actions[i].stagger);
		}
		return w.Data();
	}

	// None for more than MAX_NPC_ACTIONS, an NPC of id 0, an empty or too long event name, or a stagger mark past 1.
	inline std::optional<NpcActions> DecodeNpcActions(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcActions msg;
		msg.runner = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_NPC_ACTIONS) {
			return std::nullopt;
		}
		msg.actions.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			NpcAction action;
			action.key = ReadKey(r);
			action.sentMs = r.U32();
			action.event = r.Str(MAX_EVENT_NAME);
			if (!ReadStagger(r, action.stagger)) {
				return std::nullopt;
			}
			if (r.Ok() && (action.key.id == 0 || action.event.empty())) {
				return std::nullopt;
			}
			msg.actions.push_back(std::move(action));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcGear& a_msg)
	{
		Writer w{ MessageType::kNpcGear };
		w.U32(a_msg.runner);
		WriteKey(w, a_msg.key);
		const auto count = (std::min)(a_msg.worn.size(), MAX_WORN);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.worn[i].id);
			w.U32(a_msg.worn[i].slots);
		}
		w.U32(a_msg.right);
		w.U32(a_msg.left);
		w.U32(a_msg.ammo);
		w.U32(a_msg.voice);
		w.U8(a_msg.unnamed);
		w.U32(a_msg.unnamedSlots);
		return w.Data();
	}

	// None for more than MAX_WORN worn items, or an unknown unnamed bit. An NPC of id 0 reads: the translation left it
	// out (FormTranslate.h), and the reader skips it.
	inline std::optional<NpcGear> DecodeNpcGear(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcGear msg;
		msg.runner = r.U32();
		msg.key = ReadKey(r);
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_WORN) {
			return std::nullopt;
		}
		msg.worn.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			const auto id = r.U32();
			msg.worn.push_back({ id, r.U32() });
		}
		msg.right = r.U32();
		msg.left = r.U32();
		msg.ammo = r.U32();
		msg.voice = r.U32();
		msg.unnamed = r.U8();
		msg.unnamedSlots = r.U32();
		if (!r.AtEnd() || (msg.unnamed & ~kAllLooksUnnamed) != 0) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcHits& a_msg)
	{
		Writer     w{ MessageType::kNpcHits };
		const auto count = (std::min)(a_msg.hits.size(), MAX_NPC_HITS);
		w.U32(a_msg.hitter);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.hits[i].key);
			w.U32(a_msg.hits[i].seq);
			w.F32(a_msg.hits[i].share);
			w.U8(a_msg.hits[i].flags);
			w.F32(a_msg.hits[i].points);
		}
		return w.Data();
	}

	// None for more than MAX_NPC_HITS, a hit of no NPC or numbered 0, a share that is no share, points below 0 or not a
	// number, or an unknown flag. An
	// empty list reads (the translation may leave every hit out).
	inline std::optional<NpcHits> DecodeNpcHits(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcHits msg;
		msg.hitter = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_NPC_HITS) {
			return std::nullopt;
		}
		msg.hits.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			NpcHit hit;
			hit.key = ReadKey(r);
			hit.seq = r.U32();
			hit.share = r.F32();
			hit.flags = r.U8();
			hit.points = (std::min)(r.F32(), MAX_HIT_POINTS);
			if (r.Ok() && (hit.key.id == 0 || hit.seq == 0 || !IsShare(hit.share) || !std::isfinite(hit.points) || hit.points < 0.0f || (hit.flags & ~kHitAllFlags) != 0 ||
			                (hit.flags & (kHitScript | kHitEssential)) == kHitEssential)) {
				return std::nullopt;
			}
			msg.hits.push_back(hit);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const SneakSelf& a_msg)
	{
		Writer w{ MessageType::kSneakSelf };
		w.U32(a_msg.player);
		for (const auto v : { a_msg.skill, a_msg.noise, a_msg.weight, a_msg.light, a_msg.lightTimes, a_msg.lightPlus, a_msg.moving }) {
			w.F32(v);
		}
		w.U8(a_msg.flags);
		return w.Data();
	}

	// None for a number that is none or past MOST, a flag this version does not know, or a byte too many or few.
	inline std::optional<SneakSelf> DecodeSneakSelf(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		SneakSelf msg;
		msg.player = r.U32();
		for (const auto v : { &msg.skill, &msg.noise, &msg.weight, &msg.light, &msg.lightTimes, &msg.lightPlus, &msg.moving }) {
			*v = r.F32();
			if (!(*v >= -SneakSelf::MOST && *v <= SneakSelf::MOST)) {
				return std::nullopt;
			}
		}
		msg.flags = r.U8();
		if (!r.AtEnd() || (msg.flags & ~SneakSelf::kKinds) != 0) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const SneakSeen& a_msg)
	{
		Writer     w{ MessageType::kSneakSeen };
		const auto count = (std::min)(a_msg.npcs.size(), MAX_SNEAK_SEEN);
		w.U32(a_msg.player);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.npcs[i].key);
			w.U8(static_cast<std::uint8_t>(a_msg.npcs[i].level + MAX_SNEAK_LEVEL));
		}
		return w.Data();
	}

	// None for more than MAX_SNEAK_SEEN, an NPC of id 0, a level past MAX_SNEAK_LEVEL, or a byte too many. An empty list
	// reads (the translation may leave every NPC out).
	inline std::optional<SneakSeen> DecodeSneakSeen(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		SneakSeen msg;
		msg.player = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_SNEAK_SEEN) {
			return std::nullopt;
		}
		msg.npcs.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			const auto key = ReadKey(r);
			const int  level = r.U8() - MAX_SNEAK_LEVEL;
			if (!r.Ok() || key.id == 0 || level > MAX_SNEAK_LEVEL) {
				return std::nullopt;
			}
			msg.npcs.push_back({ key, static_cast<std::int8_t>(level) });
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcReactions& a_msg)
	{
		Writer     w{ MessageType::kNpcReactions };
		const auto count = (std::min)(a_msg.reactions.size(), MAX_NPC_REACTIONS);
		w.U32(a_msg.player);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.reactions[i].key);
			w.Str(a_msg.reactions[i].event, MAX_EVENT_NAME);
			WriteStagger(w, a_msg.reactions[i].stagger);
		}
		return w.Data();
	}

	// None for more than MAX_NPC_REACTIONS, an NPC of id 0, an empty or too long event name, a stagger mark past 1, or a
	// byte too many. An empty list reads (the translation may leave every reaction out).
	inline std::optional<NpcReactions> DecodeNpcReactions(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcReactions msg;
		msg.player = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_NPC_REACTIONS) {
			return std::nullopt;
		}
		msg.reactions.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			NpcReaction reaction;
			reaction.key = ReadKey(r);
			reaction.event = r.Str(MAX_EVENT_NAME);
			if (!ReadStagger(r, reaction.stagger)) {
				return std::nullopt;
			}
			if (r.Ok() && (reaction.key.id == 0 || reaction.event.empty())) {
				return std::nullopt;
			}
			msg.reactions.push_back(std::move(reaction));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcHitAnswers& a_msg)
	{
		Writer     w{ MessageType::kNpcHitAnswers };
		const auto count = (std::min)(a_msg.answers.size(), MAX_NPC_HITS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.answers[i].key);
			w.U32(a_msg.answers[i].hitter);
			w.U32(a_msg.answers[i].seq);
			w.U8(static_cast<std::uint8_t>(a_msg.answers[i].verdict));
			w.F32(a_msg.answers[i].share);
			w.F32(a_msg.answers[i].blow);
			w.U8(a_msg.answers[i].flags);
		}
		return w.Data();
	}

	// None for more than MAX_NPC_HITS, an answer of no NPC, no hitter or no hit, an unknown verdict, a share or a blow that
	// is no share.
	inline std::optional<NpcHitAnswers> DecodeNpcHitAnswers(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_NPC_HITS) {
			return std::nullopt;
		}
		NpcHitAnswers msg;
		msg.answers.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			NpcHitAnswer answer;
			answer.key = ReadKey(r);
			answer.hitter = r.U32();
			answer.seq = r.U32();
			const auto verdict = r.U8();
			answer.share = r.F32();
			answer.blow = r.F32();
			answer.flags = r.U8();
			if (r.Ok() && (answer.key.id == 0 || answer.hitter == 0 || answer.seq == 0 || verdict >= HIT_VERDICT_COUNT || !IsShare(answer.share) || !IsShare(answer.blow))) {
				return std::nullopt;
			}
			answer.verdict = static_cast<HitVerdict>(verdict);
			msg.answers.push_back(answer);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcHealths& a_msg)
	{
		Writer     w{ MessageType::kNpcHealths };
		const auto count = (std::min)(a_msg.npcs.size(), MAX_NPCS);
		w.U32(a_msg.runner);
		w.U16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.npcs[i].key);
			w.F32(a_msg.npcs[i].share);
		}
		return w.Data();
	}

	// None for more than MAX_NPCS, an NPC of id 0, or a share that is no share (or 0: a death is said as one).
	inline std::optional<NpcHealths> DecodeNpcHealths(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcHealths msg;
		msg.runner = r.U32();
		const auto count = r.U16();
		if (!r.Ok() || count > MAX_NPCS) {
			return std::nullopt;
		}
		msg.npcs.reserve(count);
		for (std::uint16_t i = 0; i < count && r.Ok(); ++i) {
			NpcHealth npc;
			npc.key = ReadKey(r);
			npc.share = r.F32();
			if (r.Ok() && (npc.key.id == 0 || !IsShare(npc.share) || npc.share <= 0.0f)) {
				return std::nullopt;
			}
			msg.npcs.push_back(npc);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcDeaths& a_msg)
	{
		Writer     w{ MessageType::kNpcDeaths };
		const auto count = (std::min)(a_msg.deaths.size(), MAX_NPCS);
		w.U32(a_msg.runner);
		w.U8(a_msg.full ? 1 : 0);
		w.U16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.deaths[i].key);
			w.U32(a_msg.deaths[i].killer);
			w.U8(a_msg.deaths[i].flags);
			w.U32(a_msg.deaths[i].life);
			w.U32(a_msg.deaths[i].ago);
		}
		return w.Data();
	}

	// None for more than MAX_NPCS, an NPC of id 0, or an unknown flag.
	inline std::optional<NpcDeaths> DecodeNpcDeaths(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcDeaths msg;
		msg.runner = r.U32();
		const auto full = r.U8();
		const auto count = r.U16();
		if (!r.Ok() || full > 1 || count > MAX_NPCS) {
			return std::nullopt;
		}
		msg.full = full == 1;
		msg.deaths.reserve(count);
		for (std::uint16_t i = 0; i < count && r.Ok(); ++i) {
			NpcDeath death;
			death.key = ReadKey(r);
			death.killer = r.U32();
			death.flags = r.U8();
			death.life = r.U32();
			death.ago = r.U32();
			if (r.Ok() && (death.key.id == 0 || (death.flags & ~kDeathAllFlags) != 0)) {
				return std::nullopt;
			}
			msg.deaths.push_back(death);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const Rides& a_msg)
	{
		Writer     w{ MessageType::kRides };
		const auto count = (std::min)(a_msg.rides.size(), MAX_RIDES);
		w.U32(a_msg.sender);
		w.U8(a_msg.full ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& ride = a_msg.rides[i];
			w.U32(ride.player);
			WriteKey(w, ride.player != 0 ? NpcKey{} : ride.rider);
			WriteKey(w, ride.mount);
			w.U8(ride.on ? 1 : 0);
		}
		return w.Data();
	}

	// Whether a ride names one rider and a mount that can be: a player (and no NPC) or an NPC of id != 0, and a mount of id
	// 0 only with no spawner.
	[[nodiscard]] inline bool RideHolds(const Ride& a_ride)
	{
		const bool rider = a_ride.player != 0 ? a_ride.rider == NpcKey{} : a_ride.rider.id != 0;
		return rider && (a_ride.mount.id != 0 || a_ride.mount.spawner == 0);
	}

	// None for more than MAX_RIDES, a ride that does not hold (RideHolds), or an on that is not 0 or 1. A mount of id 0
	// reads: none, or one the reader lacks.
	inline std::optional<Rides> DecodeRides(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Rides msg;
		msg.sender = r.U32();
		const auto full = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || full > 1 || count > MAX_RIDES) {
			return std::nullopt;
		}
		msg.full = full == 1;
		msg.rides.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			Ride ride;
			ride.player = r.U32();
			ride.rider = ReadKey(r);
			ride.mount = ReadKey(r);
			const auto on = r.U8();
			ride.on = on == 1;
			if (r.Ok() && (on > 1 || !RideHolds(ride))) {
				return std::nullopt;
			}
			msg.rides.push_back(ride);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t MAX_RIDES_SIZE = 1 + 4 + 1 + 1 + MAX_RIDES * (4 + 8 + 8 + 1);
	static_assert(MAX_RIDES <= 0xFF && MAX_RIDES_SIZE <= 2048, "a message of rides stays small");

	inline std::vector<std::uint8_t> Encode(const Shots& a_msg)
	{
		Writer     w{ MessageType::kShots };
		const auto count = (std::min)(a_msg.shots.size(), MAX_SHOTS);
		w.U32(a_msg.sender);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& shot = a_msg.shots[i];
			w.U32(shot.player);
			WriteKey(w, shot.player != 0 ? NpcKey{} : shot.npc);
			w.U32(shot.sentMs);
			for (const auto id : { shot.projectile, shot.weapon, shot.ammo, shot.spell, shot.enchant, shot.poison }) {
				w.U32(id);
			}
			w.U8(static_cast<std::uint8_t>(shot.kind));
			w.U8(shot.source);
			w.U8(shot.flags);
			for (const auto v : { shot.x, shot.y, shot.z, shot.pitch, shot.heading, shot.power, shot.scale }) {
				w.F32(v);
			}
		}
		return w.Data();
	}

	// None for more than MAX_SHOTS, or a shot that does not hold (ShotHolds).
	inline std::optional<Shots> DecodeShots(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Shots msg;
		msg.sender = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_SHOTS) {
			return std::nullopt;
		}
		msg.shots.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			Shot shot;
			shot.player = r.U32();
			shot.npc = ReadKey(r);
			shot.sentMs = r.U32();
			for (auto* id : { &shot.projectile, &shot.weapon, &shot.ammo, &shot.spell, &shot.enchant, &shot.poison }) {
				*id = r.U32();
			}
			shot.kind = static_cast<ShotKind>(r.U8());
			shot.source = r.U8();
			shot.flags = r.U8();
			for (auto* v : { &shot.x, &shot.y, &shot.z, &shot.pitch, &shot.heading, &shot.power, &shot.scale }) {
				*v = r.F32();
			}
			if (r.Ok() && !ShotHolds(shot)) {
				return std::nullopt;
			}
			msg.shots.push_back(shot);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t SHOT_BYTES = 4 + 8 + 4 + 6 * 4 + 3 + 7 * 4;
	inline constexpr std::size_t MAX_SHOTS_SIZE = 1 + 4 + 1 + MAX_SHOTS * SHOT_BYTES;
	static_assert(MAX_SHOTS <= 0xFF && MAX_SHOTS_SIZE <= 4096, "a message of shots stays small");

	inline std::vector<std::uint8_t> Encode(const Sits& a_msg)
	{
		Writer     w{ MessageType::kSits };
		const auto count = (std::min)(a_msg.sits.size(), MAX_SITS);
		w.U32(a_msg.sender);
		w.U8(a_msg.full ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& sit = a_msg.sits[i];
			w.U32(sit.player);
			WriteKey(w, sit.player != 0 ? NpcKey{} : sit.rider);
			// An end names no furniture: whatever the caller left in it is not written.
			w.U32(sit.on ? sit.furniture : 0);
			w.U32(sit.on ? sit.base : 0);
			for (const auto v : { sit.x, sit.y, sit.z }) {
				w.F32(v);
			}
			w.U8(sit.marker);
			w.U8(static_cast<std::uint8_t>(sit.kind));
			w.U8(sit.on ? 1 : 0);
		}
		return w.Data();
	}

	// None for more than MAX_SITS, a sit that does not hold (SitHolds), or an on or a full that is not 0 or 1.
	inline std::optional<Sits> DecodeSits(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Sits msg;
		msg.sender = r.U32();
		const auto full = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || full > 1 || count > MAX_SITS) {
			return std::nullopt;
		}
		msg.full = full == 1;
		msg.sits.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			Sit sit;
			sit.player = r.U32();
			sit.rider = ReadKey(r);
			sit.furniture = r.U32();
			sit.base = r.U32();
			for (auto* v : { &sit.x, &sit.y, &sit.z }) {
				*v = r.F32();
			}
			sit.marker = r.U8();
			sit.kind = static_cast<SitKind>(r.U8());
			const auto on = r.U8();
			sit.on = on == 1;
			if (r.Ok() && (on > 1 || !SitHolds(sit))) {
				return std::nullopt;
			}
			msg.sits.push_back(sit);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t SIT_BYTES = 4 + 8 + 4 + 4 + 3 * 4 + 3;
	inline constexpr std::size_t MAX_SITS_SIZE = 1 + 4 + 1 + 1 + MAX_SITS * SIT_BYTES;
	static_assert(MAX_SITS <= 0xFF && MAX_SITS_SIZE <= 2048, "a message of sits stays small");

	inline void WritePairSide(Writer& a_writer, const PairSide& a_side)
	{
		a_writer.U32(a_side.player);
		WriteKey(a_writer, a_side.player != 0 ? NpcKey{} : a_side.npc);  // a player's side names no NPC
	}

	inline PairSide ReadPairSide(Reader& a_reader)
	{
		PairSide side;
		side.player = a_reader.U32();
		side.npc = ReadKey(a_reader);
		return side;
	}

	inline std::vector<std::uint8_t> Encode(const Pairs& a_msg)
	{
		Writer     w{ MessageType::kPairs };
		const auto count = (std::min)(a_msg.pairs.size(), MAX_PAIRS);
		w.U32(a_msg.sender);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& pair = a_msg.pairs[i];
			WritePairSide(w, pair.attacker);
			WritePairSide(w, pair.victim);
			w.U32(pair.sentMs);
			w.U32(pair.idle);
			w.Str(pair.event, MAX_EVENT_NAME);
			w.U8(pair.flags);
			for (const auto v : { pair.x, pair.y, pair.z, pair.heading }) {
				w.F32(v);
			}
		}
		return w.Data();
	}

	// None for more than MAX_PAIRS, or a pair that does not hold (PairHolds).
	inline std::optional<Pairs> DecodePairs(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Pairs msg;
		msg.sender = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_PAIRS) {
			return std::nullopt;
		}
		msg.pairs.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			Pair pair;
			pair.attacker = ReadPairSide(r);
			pair.victim = ReadPairSide(r);
			pair.sentMs = r.U32();
			pair.idle = r.U32();
			pair.event = r.Str(MAX_EVENT_NAME);
			pair.flags = r.U8();
			for (auto* v : { &pair.x, &pair.y, &pair.z, &pair.heading }) {
				*v = r.F32();
			}
			if (r.Ok() && !PairHolds(pair)) {
				return std::nullopt;
			}
			msg.pairs.push_back(std::move(pair));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// ---- player status (protocol 28) ------------------------------------------------------------------------------

	enum StatusFlags : std::uint8_t
	{
		kStatusTravelling = 1 << 0,  // a load door, a fast travel or a loading screen is taking them away from where they stand
		kStatusInside = 1 << 1,      // in an interior: the map spot is the way in (mapWorld 0: no way in known)
		kStatusOpening = 1 << 2,     // still in the game's opening (Helgen): their level counts in no average (catch-up XP)
		kStatusInMenu = 1 << 3,      // a menu that pauses the game is up: their world, and every NPC their game runs, stands still
	};
	inline constexpr std::uint8_t kStatusAllFlags = kStatusTravelling | kStatusInside | kStatusOpening | kStatusInMenu;

	// A player's status: what the others need beside the 20 states a second to show them where the states can't (the
	// compass and the maps, while far or inside) and to put their health on the name over their head. Sent reliably when
	// it changes (StatusRules::Worth), kept by the server for a joiner.
	// health: percent, 0 to 100. location: the place (BGSLocation) they are in, none 0. mapWorld, mapX/Y/Z: inside, the
	// way in on the map (the worldspace and where they were last outside, or the door out of where they are); outside,
	// none (their states say where they are). A form the reader lacks reads 0. level: their character's level, for catch-up XP;
	// 0: not known (none loaded yet).
	struct PlayerStatus
	{
		std::uint8_t  health = 100;
		std::uint8_t  flags = 0;
		std::uint32_t location = 0;
		std::uint32_t mapWorld = 0;
		float         mapX = 0, mapY = 0, mapZ = 0;
		std::uint16_t level = 0;
		bool operator==(const PlayerStatus&) const = default;
	};

	struct RemoteStatus
	{
		std::uint32_t playerId = 0;
		PlayerStatus  status;
		bool operator==(const RemoteStatus&) const = default;
	};

	// Whether a status can be: a health of at most 100, known flags, a map spot a game can hold and none when there is no
	// map world.
	[[nodiscard]] inline bool StatusHolds(const PlayerStatus& a_status)
	{
		const bool spot = InWorld(a_status.mapX) && InWorld(a_status.mapY) && InWorld(a_status.mapZ);
		const bool none = a_status.mapWorld != 0 || (a_status.mapX == 0.0f && a_status.mapY == 0.0f && a_status.mapZ == 0.0f);
		return a_status.health <= 100 && (a_status.flags & ~kStatusAllFlags) == 0 && spot && none;
	}

	inline void WriteStatus(Writer& a_writer, const PlayerStatus& a_status)
	{
		a_writer.U8(a_status.health);
		a_writer.U8(a_status.flags);
		a_writer.U32(a_status.location);
		a_writer.U32(a_status.mapWorld);
		for (const auto v : { a_status.mapX, a_status.mapY, a_status.mapZ }) {
			a_writer.F32(v);
		}
		a_writer.U16(a_status.level);
	}

	inline std::optional<PlayerStatus> ReadStatus(Reader& a_reader)
	{
		PlayerStatus status;
		status.health = a_reader.U8();
		status.flags = a_reader.U8();
		status.location = a_reader.U32();
		status.mapWorld = a_reader.U32();
		for (auto* v : { &status.mapX, &status.mapY, &status.mapZ }) {
			*v = a_reader.F32();
		}
		status.level = (std::min)(a_reader.U16(), MAX_LEVEL);
		if (!a_reader.Ok() || !StatusHolds(status)) {
			return std::nullopt;
		}
		return status;
	}

	inline std::vector<std::uint8_t> Encode(const PlayerStatus& a_msg)
	{
		Writer w{ MessageType::kPlayerStatus };
		WriteStatus(w, a_msg);
		return w.Data();
	}

	// None for a status that does not hold (StatusHolds).
	inline std::optional<PlayerStatus> DecodePlayerStatus(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		auto status = ReadStatus(r);
		if (!status || !r.AtEnd()) {
			return std::nullopt;
		}
		return status;
	}

	inline std::vector<std::uint8_t> Encode(const RemoteStatus& a_msg)
	{
		Writer w{ MessageType::kRemoteStatus };
		w.U32(a_msg.playerId);
		WriteStatus(w, a_msg.status);
		return w.Data();
	}

	inline std::optional<RemoteStatus> DecodeRemoteStatus(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RemoteStatus msg;
		msg.playerId = r.U32();
		auto status = ReadStatus(r);
		if (!status || !r.AtEnd()) {
			return std::nullopt;
		}
		msg.status = *status;
		return msg;
	}

	inline constexpr std::size_t STATUS_BYTES = 1 + 1 + 4 + 4 + 3 * 4 + 2;

	// ---- combat skill XP shared with the group (protocol 49) ---------------------------------------------------------

	// What a player's own use of combat skills earned since the last one: skill XP as the game counts it, before their
	// standing stones, their rest and any catch-up. Each friend's game gives its own player the host's share of it
	// (CatchUpXp::SharedPoints). Never kept: a joiner gets only what is earned after.
	struct SkillShare
	{
		std::uint32_t player = 0;  // who earned it (the server's word; 0 from a game)
		float         xp = 0;      // above 0, at most MAX_SHARED_XP
		bool operator==(const SkillShare&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const SkillShare& a_msg)
	{
		Writer w{ MessageType::kSkillShare };
		w.U32(a_msg.player);
		w.F32(a_msg.xp);
		return w.Data();
	}

	// None for an amount that is no number or not above 0; one past MAX_SHARED_XP is read as that.
	inline std::optional<SkillShare> DecodeSkillShare(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		SkillShare msg;
		msg.player = r.U32();
		msg.xp = r.F32();
		if (!r.AtEnd() || !std::isfinite(msg.xp) || msg.xp <= 0.0f) {
			return std::nullopt;
		}
		msg.xp = (std::min)(msg.xp, MAX_SHARED_XP);
		return msg;
	}

	// ---- map markers (protocol 30) --------------------------------------------------------------------------------

	enum MarkerFlags : std::uint8_t
	{
		kMarkerVisible = 1 << 0,  // on the map
		kMarkerTravel = 1 << 1,   // discovered: it can be fast travelled to
	};
	inline constexpr std::uint8_t kMarkerAllFlags = kMarkerVisible | kMarkerTravel;
	inline constexpr std::size_t  MAX_MARKERS = 256;

	// A map marker (a reference of the load order with a map marker on it) and what a player has of it.
	struct MapMarker
	{
		std::uint32_t ref = 0;
		std::uint8_t  flags = 0;
		bool operator==(const MapMarker&) const = default;
	};

	// Map markers a player gained (docs/DESIGN.md, "Map markers shared"). Sent by a game with finder 0; the server passes
	// them on with the finder's player id, or 0 for what the session had before (a joiner's whole book).
	struct MapMarkers
	{
		std::uint32_t          finder = 0;
		std::vector<MapMarker> markers;
		bool operator==(const MapMarkers&) const = default;
	};

	// A marker names a reference and has some known flag, and only known flags.
	[[nodiscard]] inline bool MarkerHolds(const MapMarker& a_marker)
	{
		return a_marker.ref != 0 && a_marker.flags != 0 && (a_marker.flags & ~kMarkerAllFlags) == 0;
	}

	inline std::vector<std::uint8_t> Encode(const MapMarkers& a_msg)
	{
		Writer w{ MessageType::kMapMarkers };
		w.U32(a_msg.finder);
		const auto count = (std::min)(a_msg.markers.size(), MAX_MARKERS);
		w.U16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.markers[i].ref);
			w.U8(a_msg.markers[i].flags);
		}
		return w.Data();
	}

	// None for more than MAX_MARKERS markers, or one that does not hold (MarkerHolds).
	inline std::optional<MapMarkers> DecodeMapMarkers(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		MapMarkers msg;
		msg.finder = r.U32();
		const auto count = r.U16();
		if (!r.Ok() || count > MAX_MARKERS) {
			return std::nullopt;
		}
		msg.markers.reserve(count);
		for (std::uint16_t i = 0; i < count && r.Ok(); ++i) {
			MapMarker marker;
			marker.ref = r.U32();
			marker.flags = r.U8();
			if (r.Ok() && !MarkerHolds(marker)) {
				return std::nullopt;
			}
			msg.markers.push_back(marker);
		}
		if (!r.Ok() || !r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t MAX_MAP_MARKERS_SIZE = 1 + 4 + 2 + MAX_MARKERS * (4 + 1);

	// ---- fast travel together (protocol 31) -----------------------------------------------------------------------

	// A player's trip began (docs/DESIGN.md, "Fast travel together"): the reference they travel to (a map marker, or the
	// marker a carriage takes them to) and where they left from, so a friend near there may follow. Sent by a game with
	// traveller 0; the server passes it on with the traveller's player id. Not kept: an offer to follow is for then.
	struct Trip
	{
		std::uint32_t traveller = 0;
		std::uint32_t destination = 0;
		std::uint32_t fromCell = 0;
		std::uint32_t fromWorld = 0;
		float         x = 0, y = 0, z = 0;
		bool operator==(const Trip&) const = default;
	};

	// A trip goes somewhere and left from a spot a game can hold (a place the reader lacks reads none: no one is near it).
	[[nodiscard]] inline bool TripHolds(const Trip& a_trip)
	{
		return a_trip.destination != 0 && InWorld(a_trip.x) && InWorld(a_trip.y) && InWorld(a_trip.z);
	}

	inline std::vector<std::uint8_t> Encode(const Trip& a_msg)
	{
		Writer w{ MessageType::kTrip };
		w.U32(a_msg.traveller);
		w.U32(a_msg.destination);
		w.U32(a_msg.fromCell);
		w.U32(a_msg.fromWorld);
		for (const auto v : { a_msg.x, a_msg.y, a_msg.z }) {
			w.F32(v);
		}
		return w.Data();
	}

	// None for a trip that does not hold (TripHolds).
	inline std::optional<Trip> DecodeTrip(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Trip msg;
		msg.traveller = r.U32();
		msg.destination = r.U32();
		msg.fromCell = r.U32();
		msg.fromWorld = r.U32();
		for (auto* v : { &msg.x, &msg.y, &msg.z }) {
			*v = r.F32();
		}
		if (!r.Ok() || !r.AtEnd() || !TripHolds(msg)) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t TRIP_SIZE = 1 + 4 * 4 + 3 * 4;

	// ---- bring my friends (protocol 45) ----------------------------------------------------------------------------

	// A player asks every other player to come to them (kAsk, with where the asker stands: an interior cell, or a
	// worldspace, and the spot), or a friend answers an ask (kAnswer, to the asker alone: came, or why not, as
	// BringRules::Answer). Sent with from 0; the server names the sender. Not kept.
	struct Bring
	{
		enum Kind : std::uint8_t
		{
			kAsk = 0,
			kAnswer = 1,
		};
		std::uint8_t  kind = kAsk;
		std::uint32_t from = 0;    // the sender (the server's word)
		std::uint32_t to = 0;      // an answer's asker; 0 in an ask (every other player)
		std::uint8_t  answer = 0;  // an answer's BringRules::Answer
		std::uint32_t cell = 0;    // an ask's interior cell, or 0 outside
		std::uint32_t world = 0;   // an ask's worldspace, or 0 inside
		float         x = 0, y = 0, z = 0;
		float         heading = 0;
		bool operator==(const Bring&) const = default;
	};

	inline constexpr std::uint8_t BRING_ANSWERS = 16;  // answers a reader takes (BringRules::Answer's are fewer)

	[[nodiscard]] inline bool BringHolds(const Bring& a_msg)
	{
		if (a_msg.kind == Bring::kAsk) {
			return InWorld(a_msg.x) && InWorld(a_msg.y) && InWorld(a_msg.z) && Numbers::AllAngles(a_msg.heading);
		}
		return a_msg.kind == Bring::kAnswer && a_msg.to != 0 && a_msg.answer < BRING_ANSWERS;
	}

	inline std::vector<std::uint8_t> Encode(const Bring& a_msg)
	{
		Writer w{ MessageType::kBring };
		w.U8(a_msg.kind);
		w.U32(a_msg.from);
		w.U32(a_msg.to);
		w.U8(a_msg.answer);
		w.U32(a_msg.cell);
		w.U32(a_msg.world);
		for (const auto v : { a_msg.x, a_msg.y, a_msg.z, a_msg.heading }) {
			w.F32(v);
		}
		return w.Data();
	}

	// None for one that does not hold (BringHolds).
	inline std::optional<Bring> DecodeBring(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Bring msg;
		msg.kind = r.U8();
		msg.from = r.U32();
		msg.to = r.U32();
		msg.answer = r.U8();
		msg.cell = r.U32();
		msg.world = r.U32();
		for (auto* v : { &msg.x, &msg.y, &msg.z, &msg.heading }) {
			*v = r.F32();
		}
		if (!r.Ok() || !r.AtEnd() || !BringHolds(msg)) {
			return std::nullopt;
		}
		return msg;
	}

	// ---- pings and shared waypoints (protocol 49) -------------------------------------------------------------------

	enum class PingKind : std::uint8_t
	{
		kSpot = 0,    // a point
		kThing = 1,   // target: a reference (an actor, a door, an item), which the mark goes with
		kPlayer = 2,  // target: a player's number
	};

	// What the server passes on of one player: a burst, then so many a second. A game's own gap between two pings
	// (PingRules::MIN_GAP) keeps to it, with the burst for what the way there does to their spacing.
	inline constexpr double PING_BURST = 2.0;
	inline constexpr double PING_PER_SECOND = 1.0;
	// Waypoints: past it the newest is owed, never dropped.
	inline constexpr double WAYPOINT_BURST = 4.0;
	inline constexpr double WAYPOINT_PER_SECOND = 1.0;

	// Something a player points out: where it is (cell inside, worldspace outside; both 0: somewhere the reading game
	// lacks) and what it is. Sent by a game with playerId 0; the server names the player. Not kept: it lasts seconds.
	struct Ping
	{
		std::uint32_t playerId = 0;
		PingKind      kind = PingKind::kSpot;
		std::uint32_t target = 0;
		std::uint32_t cell = 0;
		std::uint32_t worldspace = 0;
		float         x = 0, y = 0, z = 0;
		bool operator==(const Ping&) const = default;
	};

	// A spot a game can hold, in one place at most, and a target when and only when the kind has one.
	[[nodiscard]] inline bool PingHolds(const Ping& a_ping)
	{
		return a_ping.kind <= PingKind::kPlayer && (a_ping.kind == PingKind::kSpot) == (a_ping.target == 0) && (a_ping.cell == 0 || a_ping.worldspace == 0) &&
		       InWorld(a_ping.x) && InWorld(a_ping.y) && InWorld(a_ping.z);
	}

	inline std::vector<std::uint8_t> Encode(const Ping& a_msg)
	{
		Writer w{ MessageType::kPing };
		w.U32(a_msg.playerId);
		w.U8(static_cast<std::uint8_t>(a_msg.kind));
		w.U32(a_msg.target);
		w.U32(a_msg.cell);
		w.U32(a_msg.worldspace);
		for (const auto v : { a_msg.x, a_msg.y, a_msg.z }) {
			w.F32(v);
		}
		return w.Data();
	}

	// None for a ping that does not hold (PingHolds).
	inline std::optional<Ping> DecodePing(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Ping msg;
		msg.playerId = r.U32();
		msg.kind = static_cast<PingKind>(r.U8());
		msg.target = r.U32();
		msg.cell = r.U32();
		msg.worldspace = r.U32();
		for (auto* v : { &msg.x, &msg.y, &msg.z }) {
			*v = r.F32();
		}
		if (!r.Ok() || !r.AtEnd() || !PingHolds(msg)) {
			return std::nullopt;
		}
		return msg;
	}

	// A word about a player's last ping: what it means, or that they took it away. It names no ping: it is of the last kPing
	// before it from the same player, since both go over the one reliable stream of a connection, in order, and the server
	// passes on none whose ping it did not (Server.cpp). So one is never read for a later ping. Below kGone it is a meaning
	// (src/game/PingGestures.h, Meaning); one a game does not know is a plain ping. Sent by a game with playerId 0; the
	// server names the player.
	// With about it is an answer to that player's ping instead: kOnMyWay, which is said of no ping of one's own. It goes to its sender too,
	// whose game shows it only then: so one that crosses with the ping's end reads the same on every screen.
	struct PingWord
	{
		static constexpr std::uint8_t kOnMyWay = 253;
		static constexpr std::uint8_t kGone = 254;
		static constexpr std::uint8_t kPassedOn = 255;  // the server to a game that comes into the world (playerId 0): it passes these on

		std::uint32_t playerId = 0;
		std::uint8_t  word = 0;
		std::uint32_t about = 0;  // whose ping it answers; 0: it is of the sender's own
		bool operator==(const PingWord&) const = default;
	};

	// An answer names a ping, and nothing else does.
	[[nodiscard]] constexpr bool PingWordHolds(const PingWord& a_word)
	{
		return (a_word.word == PingWord::kOnMyWay) == (a_word.about != 0);
	}

	// What the server passes on of one player: a ping has two at most (its meaning, and that it is gone), so twice the pings'.
	inline constexpr double PING_WORD_BURST = 2.0 * PING_BURST;
	inline constexpr double PING_WORDS_PER_SECOND = 2.0 * PING_PER_SECOND;

	inline std::vector<std::uint8_t> Encode(const PingWord& a_msg)
	{
		Writer w{ MessageType::kPingWord };
		w.U32(a_msg.playerId);
		w.U8(a_msg.word);
		w.U32(a_msg.about);
		return w.Data();
	}

	// None for a word that does not hold (PingWordHolds).
	inline std::optional<PingWord> DecodePingWord(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		PingWord msg;
		msg.playerId = r.U32();
		msg.word = r.U8();
		msg.about = r.U32();
		if (!r.Ok() || !r.AtEnd() || !PingWordHolds(msg)) {
			return std::nullopt;
		}
		return msg;
	}

	// A player's own custom map marker: the worldspace it is in and where, or none (worldspace 0 and nothing else: they
	// have none, or it is somewhere the reading game lacks). Sent by a game with playerId 0; the server names the player.
	struct Waypoint
	{
		std::uint32_t playerId = 0;
		std::uint32_t worldspace = 0;
		float         x = 0, y = 0, z = 0;
		bool operator==(const Waypoint&) const = default;
	};

	[[nodiscard]] inline bool WaypointHolds(const Waypoint& a_point)
	{
		return InWorld(a_point.x) && InWorld(a_point.y) && InWorld(a_point.z) && (a_point.worldspace != 0 || (a_point.x == 0 && a_point.y == 0 && a_point.z == 0));
	}

	inline std::vector<std::uint8_t> Encode(const Waypoint& a_msg)
	{
		Writer w{ MessageType::kWaypoint };
		w.U32(a_msg.playerId);
		w.U32(a_msg.worldspace);
		for (const auto v : { a_msg.x, a_msg.y, a_msg.z }) {
			w.F32(v);
		}
		return w.Data();
	}

	// None for a waypoint that does not hold (WaypointHolds).
	inline std::optional<Waypoint> DecodeWaypoint(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Waypoint msg;
		msg.playerId = r.U32();
		msg.worldspace = r.U32();
		for (auto* v : { &msg.x, &msg.y, &msg.z }) {
			*v = r.F32();
		}
		if (!r.Ok() || !r.AtEnd() || !WaypointHolds(msg)) {
			return std::nullopt;
		}
		return msg;
	}

	static_assert(MAX_MARKERS <= 0xFFFF && MAX_MAP_MARKERS_SIZE <= 2048, "a message of map markers stays small");

	inline constexpr std::size_t PAIR_BYTES = 2 * (4 + 8) + 4 + 4 + 1 + MAX_EVENT_NAME + 1 + 4 * 4;
	inline constexpr std::size_t MAX_PAIRS_SIZE = 1 + 4 + 1 + MAX_PAIRS * PAIR_BYTES;
	static_assert(MAX_PAIRS <= 0xFF && MAX_PAIRS_SIZE <= 2048, "a message of pairs stays small");

	// ---- magic on NPCs another game runs, and Slow Time (protocol 29) ----
	// A player's spell, shout, enchantment or poison on a copy of an NPC another game runs takes hold in that game, on the
	// real NPC, effect by effect (docs/DESIGN.md, "Magic on NPCs"): the copy here only shows what its runner's game makes
	// of it. What an effect takes from health is not in it: the copy's own health share goes as a hit (kNpcHits).

	// At most this many in one message (a game sends what a tick saw).
	inline constexpr std::size_t MAX_NPC_EFFECTS = 16;

	enum NpcEffectFlags : std::uint8_t
	{
		kEffectDual = 1 << 0,  // dual cast
		kEffectArea = 1 << 1,  // it reached the NPC as an area's (an explosion's, a cone's) target
		kEffectMet = 1 << 2,   // its conditions ask of its caster (a perk): judged, and met, in the caster's game (protocol 49)
	};
	inline constexpr std::uint8_t kEffectAllFlags = kEffectDual | kEffectArea | kEffectMet;
	// MagicSystem::CastingSource: left hand, right hand, other (a voice, a power), instant (a scroll, a potion, a trap).
	inline constexpr std::uint8_t MAX_CASTING_SOURCE = 3;

	// One effect: key, the NPC as the session names it; item, the magic item it is of (a spell, a shout's word's spell, an
	// enchantment, a poison, a potion, a scroll, an ingredient); index, which of its effects; source, what dealt it (a
	// weapon an enchantment or a poison is on; 0: none); magnitude and power as the game reckoned them as it put the
	// effect on the copy (the caster's skill and perks in them).
	struct NpcEffect
	{
		NpcKey        key;
		std::uint32_t item = 0;
		std::uint8_t  index = 0;
		std::uint32_t source = 0;
		float         magnitude = 0;
		float         power = 1;
		std::uint8_t  castingSource = 0;
		std::uint8_t  flags = 0;
		bool operator==(const NpcEffect&) const = default;
	};

	// caster: 0 from a game; the server names the game that sent them (its player cast them).
	struct NpcEffects
	{
		std::uint32_t          caster = 0;
		std::vector<NpcEffect> effects;
		bool operator==(const NpcEffects&) const = default;
	};

	// A magnitude or a power the game could have reckoned: finite, not below 0, and below a bound no effect reaches.
	[[nodiscard]] inline bool IsEffectAmount(float a_value)
	{
		return std::isfinite(a_value) && a_value >= 0.0f && a_value <= 1.0e6f;
	}

	[[nodiscard]] inline bool NpcEffectHolds(const NpcEffect& a_effect)
	{
		return a_effect.key.id != 0 && a_effect.item != 0 && IsEffectAmount(a_effect.magnitude) && IsEffectAmount(a_effect.power) &&
		       a_effect.castingSource <= MAX_CASTING_SOURCE && (a_effect.flags & ~kEffectAllFlags) == 0;
	}

	inline std::vector<std::uint8_t> Encode(const NpcEffects& a_msg)
	{
		Writer     w{ MessageType::kNpcEffects };
		const auto count = (std::min)(a_msg.effects.size(), MAX_NPC_EFFECTS);
		w.U32(a_msg.caster);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& effect = a_msg.effects[i];
			WriteKey(w, effect.key);
			w.U32(effect.item);
			w.U8(effect.index);
			w.U32(effect.source);
			w.F32(effect.magnitude);
			w.F32(effect.power);
			w.U8(effect.castingSource);
			w.U8(effect.flags);
		}
		return w.Data();
	}

	// None for more than MAX_NPC_EFFECTS, or an effect that does not hold (NpcEffectHolds). An empty list reads (the
	// translation may leave every effect out).
	inline std::optional<NpcEffects> DecodeNpcEffects(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcEffects msg;
		msg.caster = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_NPC_EFFECTS) {
			return std::nullopt;
		}
		msg.effects.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			NpcEffect effect;
			effect.key = ReadKey(r);
			effect.item = r.U32();
			effect.index = r.U8();
			effect.source = r.U32();
			effect.magnitude = r.F32();
			effect.power = r.F32();
			effect.castingSource = r.U8();
			effect.flags = r.U8();
			if (r.Ok() && !NpcEffectHolds(effect)) {
				return std::nullopt;
			}
			msg.effects.push_back(effect);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t NPC_EFFECT_BYTES = 8 + 4 + 1 + 4 + 4 + 4 + 1 + 1;
	inline constexpr std::size_t MAX_NPC_EFFECTS_SIZE = 1 + 4 + 1 + MAX_NPC_EFFECTS * NPC_EFFECT_BYTES;
	static_assert(MAX_NPC_EFFECTS <= 0xFF && MAX_NPC_EFFECTS_SIZE <= 1200, "a message of effects stays one datagram");

	// A player's Slow Time (the game's slow-time kind of effect, on themselves): every other game whose player is near
	// that player's stand-in puts the same effect on its own player, so the world slows in every game and every player has
	// the edge (a world slowed in one game only would leave the NPCs other games run at full speed there). player: 0 from a
	// game; the server names it. item and index as NpcEffect's; magnitude, the time's rate (0.3: three tenths).
	struct SlowTime
	{
		std::uint32_t player = 0;
		std::uint32_t item = 0;
		std::uint8_t  index = 0;
		float         magnitude = 0;
		float         power = 1;
		bool operator==(const SlowTime&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const SlowTime& a_msg)
	{
		Writer w{ MessageType::kSlowTimes };
		w.U32(a_msg.player);
		w.U32(a_msg.item);
		w.U8(a_msg.index);
		w.F32(a_msg.magnitude);
		w.F32(a_msg.power);
		return w.Data();
	}

	// None for no item, or a rate or power that is no amount.
	inline std::optional<SlowTime> DecodeSlowTime(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		SlowTime msg;
		msg.player = r.U32();
		msg.item = r.U32();
		msg.index = r.U8();
		msg.magnitude = r.F32();
		msg.power = r.F32();
		if (!r.AtEnd() || msg.item == 0 || !IsEffectAmount(msg.magnitude) || !IsEffectAmount(msg.power)) {
			return std::nullopt;
		}
		return msg;
	}

	// ---- effects of what a player made, the look of effects, and friends' companions (protocol 38) ----
	// docs/DESIGN.md, "Combat" and "Magic on NPCs".

	// The game's longest effects are days; anything past this is no duration (and no area) a game made.
	inline constexpr std::uint32_t MAX_EFFECT_SECONDS = 1000000;
	inline constexpr std::uint32_t MAX_EFFECT_AREA = 100000;
	// MagicSystem::SpellType's highest and CastingType's: a scroll's.
	inline constexpr std::uint8_t MAX_SPELL_TYPE = 13;
	inline constexpr std::uint8_t MAX_CASTING_TYPE = 3;

	// One effect of an enchantment or a poison its player made: no other game has that item, so it is said by what it is
	// made of. base: the magic effect; type and casting: the item's kind (an enchantment, a poison) and how it is cast, as
	// the engine asks them of the item an effect came with; the rest as NpcEffect's.
	struct MadeEffect
	{
		NpcKey        key;
		std::uint32_t base = 0;
		std::uint32_t source = 0;
		float         magnitude = 0;
		float         power = 1;
		std::uint32_t seconds = 0;
		std::uint32_t area = 0;
		std::uint8_t  type = 0;
		std::uint8_t  casting = 0;
		std::uint8_t  castingSource = 0;
		std::uint8_t  flags = 0;
		bool operator==(const MadeEffect&) const = default;
	};

	// caster: 0 from a game; the server names the game that sent them.
	struct MadeEffects
	{
		std::uint32_t           caster = 0;
		std::vector<MadeEffect> effects;
		bool operator==(const MadeEffects&) const = default;
	};

	[[nodiscard]] inline bool MadeEffectHolds(const MadeEffect& a_effect)
	{
		return a_effect.key.id != 0 && a_effect.base != 0 && IsEffectAmount(a_effect.magnitude) && IsEffectAmount(a_effect.power) && a_effect.seconds <= MAX_EFFECT_SECONDS &&
		       a_effect.area <= MAX_EFFECT_AREA && a_effect.type <= MAX_SPELL_TYPE && a_effect.casting <= MAX_CASTING_TYPE && a_effect.castingSource <= MAX_CASTING_SOURCE &&
		       (a_effect.flags & ~kEffectAllFlags) == 0;
	}

	inline std::vector<std::uint8_t> Encode(const MadeEffects& a_msg)
	{
		Writer     w{ MessageType::kMadeEffects };
		const auto count = (std::min)(a_msg.effects.size(), MAX_NPC_EFFECTS);
		w.U32(a_msg.caster);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& effect = a_msg.effects[i];
			WriteKey(w, effect.key);
			w.U32(effect.base);
			w.U32(effect.source);
			w.F32(effect.magnitude);
			w.F32(effect.power);
			w.U32(effect.seconds);
			w.U32(effect.area);
			w.U8(effect.type);
			w.U8(effect.casting);
			w.U8(effect.castingSource);
			w.U8(effect.flags);
		}
		return w.Data();
	}

	// None for more than MAX_NPC_EFFECTS, or an effect that does not hold (MadeEffectHolds).
	inline std::optional<MadeEffects> DecodeMadeEffects(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		MadeEffects msg;
		msg.caster = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_NPC_EFFECTS) {
			return std::nullopt;
		}
		msg.effects.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			MadeEffect effect;
			effect.key = ReadKey(r);
			effect.base = r.U32();
			effect.source = r.U32();
			effect.magnitude = r.F32();
			effect.power = r.F32();
			effect.seconds = r.U32();
			effect.area = r.U32();
			effect.type = r.U8();
			effect.casting = r.U8();
			effect.castingSource = r.U8();
			effect.flags = r.U8();
			if (r.Ok() && !MadeEffectHolds(effect)) {
				return std::nullopt;
			}
			msg.effects.push_back(effect);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t MADE_EFFECT_BYTES = 8 + 4 * 2 + 4 * 2 + 4 * 2 + 4;
	inline constexpr std::size_t MAX_MADE_EFFECTS_SIZE = 1 + 4 + 1 + MAX_NPC_EFFECTS * MADE_EFFECT_BYTES;
	static_assert(MAX_MADE_EFFECTS_SIZE <= 1200, "a message of made effects stays one datagram");

	inline constexpr std::size_t MAX_LOOKS = 32;
	// A look is shown at most this long at a time; a longer burn is said again as it nears its end.
	inline constexpr float MAX_LOOK_SECONDS = 15.0f;

	enum LookFlags : std::uint8_t
	{
		kLookRunnerHas = 1 << 0,  // the effect itself went to the NPC's runner too (kNpcEffects): its look shows there by itself
	};

	// The look of one effect that took hold where it was said from: player, whom it is on when that is a player (else 0 and
	// key the NPC); base, the magic effect whose shader and art show; seconds, how long.
	struct Look
	{
		std::uint32_t player = 0;
		NpcKey        key;
		std::uint32_t base = 0;
		float         seconds = 0;
		std::uint8_t  flags = 0;
		bool operator==(const Look&) const = default;
	};

	// sender: 0 from a game; the server names it.
	struct Looks
	{
		std::uint32_t     sender = 0;
		std::vector<Look> looks;
		bool operator==(const Looks&) const = default;
	};

	[[nodiscard]] inline bool LookHolds(const Look& a_look)
	{
		return (a_look.player != 0) != (a_look.key.id != 0) && a_look.base != 0 && std::isfinite(a_look.seconds) && a_look.seconds > 0.0f && a_look.seconds <= MAX_LOOK_SECONDS &&
		       (a_look.flags & ~kLookRunnerHas) == 0;
	}

	inline std::vector<std::uint8_t> Encode(const Looks& a_msg)
	{
		Writer     w{ MessageType::kLooks };
		const auto count = (std::min)(a_msg.looks.size(), MAX_LOOKS);
		w.U32(a_msg.sender);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& look = a_msg.looks[i];
			w.U32(look.player);
			WriteKey(w, look.key);
			w.U32(look.base);
			w.F32(look.seconds);
			w.U8(look.flags);
		}
		return w.Data();
	}

	// None for more than MAX_LOOKS, or a look that does not hold (LookHolds).
	inline std::optional<Looks> DecodeLooks(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Looks msg;
		msg.sender = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_LOOKS) {
			return std::nullopt;
		}
		msg.looks.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			Look look;
			look.player = r.U32();
			look.key = ReadKey(r);
			look.base = r.U32();
			look.seconds = r.F32();
			look.flags = r.U8();
			if (r.Ok() && !LookHolds(look)) {
				return std::nullopt;
			}
			msg.looks.push_back(look);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t LOOK_BYTES = 4 + 8 + 4 + 4 + 1;
	inline constexpr std::size_t MAX_LOOKS_SIZE = 1 + 4 + 1 + MAX_LOOKS * LOOK_BYTES;
	static_assert(MAX_LOOKS <= 0xFF && MAX_LOOKS_SIZE <= 1200, "a message of looks stays one datagram");

	// Beast forms (docs/DESIGN.md, "Beast forms"). player: 0 from a game, and for an NPC (key) always; the server names one.
	struct Hover
	{
		std::uint32_t player = 0;
		NpcKey        key;
		bool          hovers = false;
		bool operator==(const Hover&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const Hover& a_msg)
	{
		Writer w{ MessageType::kHover };
		w.U32(a_msg.player);
		WriteKey(w, a_msg.key);
		w.U8(a_msg.hovers ? 1 : 0);
		return w.Data();
	}

	inline std::optional<Hover> DecodeHover(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Hover msg;
		msg.player = r.U32();
		msg.key = ReadKey(r);
		const auto hovers = r.U8();
		msg.hovers = hovers == 1;
		return r.AtEnd() && hovers <= 1 && (msg.player == 0 || msg.key.id == 0) ? std::optional{ msg } : std::nullopt;
	}

	// From the game that runs the NPC. race: 0 is its own again. player 0: from nobody in the session now.
	struct NpcRace
	{
		std::uint32_t player = 0;
		NpcKey        key;
		std::uint32_t race = 0;
		bool operator==(const NpcRace&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const NpcRace& a_msg)
	{
		Writer w{ MessageType::kNpcRace };
		w.U32(a_msg.player);
		WriteKey(w, a_msg.key);
		w.U32(a_msg.race);
		return w.Data();
	}

	inline std::optional<NpcRace> DecodeNpcRace(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcRace msg;
		msg.player = r.U32();
		msg.key = ReadKey(r);
		msg.race = r.U32();
		return r.AtEnd() && msg.key.id != 0 ? std::optional{ msg } : std::nullopt;
	}

	// More companions than a player can have by far (followers, a horse, summons, raised dead).
	inline constexpr std::size_t MAX_ALLIES = 32;

	// player: 0 from a game; the server names it. npcs: every NPC its game runs that follows its player (none: none does).
	struct Allies
	{
		std::uint32_t       player = 0;
		std::vector<NpcKey> npcs;
		bool operator==(const Allies&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const Allies& a_msg)
	{
		Writer     w{ MessageType::kAllies };
		const auto count = (std::min)(a_msg.npcs.size(), MAX_ALLIES);
		w.U32(a_msg.player);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.npcs[i]);
		}
		return w.Data();
	}

	// None for more than MAX_ALLIES, or an NPC of no id.
	inline std::optional<Allies> DecodeAllies(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Allies msg;
		msg.player = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_ALLIES) {
			return std::nullopt;
		}
		msg.npcs.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			const auto key = ReadKey(r);
			if (r.Ok() && key.id == 0) {
				return std::nullopt;
			}
			msg.npcs.push_back(key);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// ---- followers (docs/DESIGN.md, "Followers") ----

	inline constexpr std::size_t MAX_FOLLOWERS = 16;
	inline constexpr std::size_t MAX_FOLLOWER_OWNERS = 128;

	// Load-order NPCs, by reference: every one that is the player's follower in their game (none: none is).
	struct Followers
	{
		std::vector<std::uint32_t> ids;
		bool operator==(const Followers&) const = default;
	};
	struct FollowerOwner
	{
		std::uint32_t id = 0;
		std::uint32_t player = 0;
		bool operator==(const FollowerOwner&) const = default;
	};
	// All there are: one not among them is nobody's.
	struct FollowerOwners
	{
		std::vector<FollowerOwner> owners;
		bool operator==(const FollowerOwners&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const Followers& a_msg)
	{
		Writer     w{ MessageType::kFollowers };
		const auto count = (std::min)(a_msg.ids.size(), MAX_FOLLOWERS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.ids[i]);
		}
		return w.Data();
	}

	inline std::optional<Followers> DecodeFollowers(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Followers  msg;
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_FOLLOWERS) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			msg.ids.push_back(r.U32());
			if (r.Ok() && msg.ids.back() == 0) {
				return std::nullopt;
			}
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const FollowerOwners& a_msg)
	{
		Writer     w{ MessageType::kFollowerOwners };
		const auto count = (std::min)(a_msg.owners.size(), MAX_FOLLOWER_OWNERS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.owners[i].id);
			w.U32(a_msg.owners[i].player);
		}
		return w.Data();
	}

	inline std::optional<FollowerOwners> DecodeFollowerOwners(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		FollowerOwners msg;
		const auto     count = r.U8();
		if (!r.Ok() || count > MAX_FOLLOWER_OWNERS) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			FollowerOwner owner;
			owner.id = r.U32();
			owner.player = r.U32();
			if (r.Ok() && (owner.id == 0 || owner.player == 0)) {
				return std::nullopt;
			}
			msg.owners.push_back(owner);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	static_assert(1 + 1 + MAX_FOLLOWER_OWNERS * 8 <= 1200, "a message of followers stays one datagram");

	// ---- a player's own horses (docs/DESIGN.md, "Your own horse") ----

	inline constexpr std::size_t MAX_HORSES = 16;  // one player's
	inline constexpr std::size_t MAX_HORSE_OWNERS = 96;

	// kHorses: every living horse that is the player's, by their own game's reference: of the load order, or made as it ran.
	struct Horses
	{
		std::vector<std::uint32_t> ids;
		bool                       anew = false;  // the first since that game loaded a world: a horse of the same ID may be another
		bool                       keeps = false;  // none is lent: that game can't have its own out of sight meanwhile, and would see two
		bool operator==(const Horses&) const = default;
	};
	struct HorseOwner
	{
		std::uint32_t player = 0;
		std::uint32_t id = 0;  // in that player's game
		std::uint32_t by = 0;  // the friend who has borrowed it; 0: nobody
		bool operator==(const HorseOwner&) const = default;
	};
	// kHorseOwners: all there are.
	struct HorseOwners
	{
		std::vector<HorseOwner> horses;
		bool operator==(const HorseOwners&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const Horses& a_msg)
	{
		Writer     w{ MessageType::kHorses };
		w.U8(static_cast<std::uint8_t>((a_msg.anew ? 1 : 0) | (a_msg.keeps ? 2 : 0)));
		const auto count = (std::min)(a_msg.ids.size(), MAX_HORSES);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.ids[i]);
		}
		return w.Data();
	}

	inline std::optional<Horses> DecodeHorses(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Horses     msg;
		const auto flags = r.U8();
		const auto count = r.U8();
		msg.anew = (flags & 1) != 0;
		msg.keeps = (flags & 2) != 0;
		if (!r.Ok() || flags > 3 || count > MAX_HORSES) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			msg.ids.push_back(r.U32());
			if (r.Ok() && msg.ids.back() == 0) {
				return std::nullopt;
			}
		}
		return r.AtEnd() ? std::optional{ std::move(msg) } : std::nullopt;
	}

	inline std::vector<std::uint8_t> Encode(const HorseOwners& a_msg)
	{
		Writer     w{ MessageType::kHorseOwners };
		const auto count = (std::min)(a_msg.horses.size(), MAX_HORSE_OWNERS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.horses[i].player);
			w.U32(a_msg.horses[i].id);
			w.U32(a_msg.horses[i].by);
		}
		return w.Data();
	}

	inline std::optional<HorseOwners> DecodeHorseOwners(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		HorseOwners msg;
		const auto  count = r.U8();
		if (!r.Ok() || count > MAX_HORSE_OWNERS) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			HorseOwner one;
			one.player = r.U32();
			one.id = r.U32();
			one.by = r.U32();
			if (r.Ok() && (one.player == 0 || one.id == 0)) {
				return std::nullopt;
			}
			msg.horses.push_back(one);
		}
		return r.AtEnd() ? std::optional{ std::move(msg) } : std::nullopt;
	}

	static_assert(1 + 1 + MAX_HORSE_OWNERS * 12 <= 1200, "a message of horses stays one datagram");

	// kHorseAsk: the horse a_owner's game calls `id`; both 0: the one the sender has goes back; the sender's own: called back from
	// whoever rides it.
	struct HorseAsk
	{
		std::uint32_t owner = 0;
		std::uint32_t id = 0;
		[[nodiscard]] bool GivesBack() const { return owner == 0; }
		bool operator==(const HorseAsk&) const = default;
	};
	enum class HorseWord : std::uint8_t
	{
		kLent = 0,
		kUnknown = 1,  // no such horse (any more), or called back from them a moment ago
		kOwn = 2,      // it is the asker's own: nothing to borrow
		kRidden = 3,   // its owner is on it
		kTaken = 4,    // another friend has it
		kEnded = 5,    // never an answer: the loan is over: the owner has the horse no more, loaded another world, rides it or called it back
	};
	inline constexpr std::uint8_t HORSE_WORD_COUNT = 6;
	struct HorseAnswer
	{
		std::uint32_t owner = 0;
		std::uint32_t id = 0;
		HorseWord     word = HorseWord::kUnknown;
		bool operator==(const HorseAnswer&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const HorseAsk& a_msg)
	{
		Writer w{ MessageType::kHorseAsk };
		w.U32(a_msg.owner);
		w.U32(a_msg.id);
		return w.Data();
	}

	inline std::optional<HorseAsk> DecodeHorseAsk(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		HorseAsk msg;
		msg.owner = r.U32();
		msg.id = r.U32();
		return r.AtEnd() && (msg.owner == 0) == (msg.id == 0) ? std::optional{ msg } : std::nullopt;
	}

	inline std::vector<std::uint8_t> Encode(const HorseAnswer& a_msg)
	{
		Writer w{ MessageType::kHorseAnswer };
		w.U32(a_msg.owner);
		w.U32(a_msg.id);
		w.U8(static_cast<std::uint8_t>(a_msg.word));
		return w.Data();
	}

	inline std::optional<HorseAnswer> DecodeHorseAnswer(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		HorseAnswer msg;
		msg.owner = r.U32();
		msg.id = r.U32();
		const auto word = r.U8();
		if (!r.AtEnd() || msg.owner == 0 || msg.id == 0 || word >= HORSE_WORD_COUNT) {
			return std::nullopt;
		}
		msg.word = static_cast<HorseWord>(word);
		return msg;
	}

	inline constexpr std::size_t MAX_ALLIES_SIZE = 1 + 4 + 1 + MAX_ALLIES * 8;
	static_assert(MAX_ALLIES <= 0xFF && MAX_ALLIES_SIZE <= 1200, "a message of companions stays one datagram");

	// ---- the session's levelled NPCs (kMyLevel ... kSessionRolls, protocol 49; docs/DESIGN.md "Shared enemy rolls") ----

	// The highest level anything here may say. The game keeps an actor's level in 16 bits; its own content ends near 100.
	inline constexpr std::uint16_t MAX_ROLL_LEVEL = 1000;

	// Whose level the session's levelled NPCs are rolled at (SessionLevel.h, sNpcLevel).
	enum class NpcLevelRule : std::uint8_t
	{
		kAverage = 0,
		kHighest = 1,
		kHost = 2,
		kOwn = 3,  // nobody's: each game its own player's, as before protocol 49
	};
	inline constexpr std::uint8_t NPC_LEVEL_RULES = 4;

	struct MyLevel
	{
		std::uint16_t level = 1;      // 1 to MAX_ROLL_LEVEL
		bool          ourWay = false;  // this game rolls with the session's dice (all its hooks are in)
		bool operator==(const MyLevel&) const = default;
	};

	struct SessionLevelIs
	{
		std::uint16_t level = 0;  // 0: none (the rule is kOwn, or nobody's level is known yet): each game rolls its own
		NpcLevelRule  rule = NpcLevelRule::kAverage;
		bool operator==(const SessionLevelIs&) const = default;
	};

	struct ZoneLevel
	{
		std::uint32_t zone = 0;
		std::uint16_t level = 0;
		bool operator==(const ZoneLevel&) const = default;
	};
	inline constexpr std::size_t MAX_ZONE_LEVELS = 128;

	struct ZoneLevels
	{
		bool                   saved = false;  // from a game: these are locked in its save (only the host's are taken)
		std::vector<ZoneLevel> zones;
		bool operator==(const ZoneLevels&) const = default;
	};

	enum RollFlags : std::uint8_t
	{
		kRollOurWay = 1 << 0,  // rolled with the session's dice and level
		kRollSaved = 1 << 1,   // not rolled now: what this game's save already held
		kRollDead = 1 << 2,    // from the server: the session has it dead (its next roll is its next life)
	};
	inline constexpr std::uint8_t kRollAllFlags = kRollOurWay | kRollSaved | kRollDead;

	// Roll::wait of one whose wait is not known.
	inline constexpr std::uint32_t WAIT_UNKNOWN = 0xFFFFFFFF;

	// One levelled NPC's roll. ref: the reference as its plugin placed it; original: the NPC it was placed as; pick: the NPC
	// its list gave. life: which of its lives in the session, from 0: one rolled again after it died is the next.
	struct Roll
	{
		std::uint32_t ref = 0;
		std::uint32_t original = 0;
		std::uint32_t pick = 0;  // as read by a game that lacks it (FormTranslate.h): 0
		std::uint32_t life = 0;
		std::uint8_t  flags = 0;
		std::uint32_t wait = WAIT_UNKNOWN;  // from a game, of a life that follows a death: the game hours the engine waits before it brings one back (protocol 50)
		bool operator==(const Roll&) const = default;
	};
	inline constexpr std::size_t MAX_ROLLS_SENT = 56;

	// kRolls and kSessionRolls.
	struct Rolls
	{
		std::vector<Roll> rolls;
		float             day = 0;  // from a game: its GameDaysPassed as it says them (0: not said) (protocol 50)
		bool operator==(const Rolls&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const MyLevel& a_msg)
	{
		Writer w{ MessageType::kMyLevel };
		w.U16(a_msg.level);
		w.U8(a_msg.ourWay ? 1 : 0);
		return w.Data();
	}

	inline std::optional<MyLevel> DecodeMyLevel(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		MyLevel msg;
		msg.level = r.U16();
		const auto way = r.U8();
		if (!r.AtEnd() || msg.level == 0 || msg.level > MAX_ROLL_LEVEL || way > 1) {
			return std::nullopt;
		}
		msg.ourWay = way == 1;
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const SessionLevelIs& a_msg)
	{
		Writer w{ MessageType::kSessionLevel };
		w.U16(a_msg.level);
		w.U8(static_cast<std::uint8_t>(a_msg.rule));
		return w.Data();
	}

	inline std::optional<SessionLevelIs> DecodeSessionLevel(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		SessionLevelIs msg;
		msg.level = r.U16();
		const auto rule = r.U8();
		if (!r.AtEnd() || msg.level > MAX_ROLL_LEVEL || rule >= NPC_LEVEL_RULES) {
			return std::nullopt;
		}
		msg.rule = static_cast<NpcLevelRule>(rule);
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const ZoneLevels& a_msg)
	{
		Writer     w{ MessageType::kZoneLevels };
		const auto count = (std::min)(a_msg.zones.size(), MAX_ZONE_LEVELS);
		w.U8(a_msg.saved ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.zones[i].zone);
			w.U16(a_msg.zones[i].level);
		}
		return w.Data();
	}

	// None for more than MAX_ZONE_LEVELS, or a zone of no id or no level a game can have.
	inline std::optional<ZoneLevels> DecodeZoneLevels(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		ZoneLevels msg;
		const auto saved = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || saved > 1 || count > MAX_ZONE_LEVELS) {
			return std::nullopt;
		}
		msg.saved = saved == 1;
		msg.zones.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			ZoneLevel zone;
			zone.zone = r.U32();
			zone.level = r.U16();
			if (r.Ok() && (zone.zone == 0 || zone.level == 0 || zone.level > MAX_ROLL_LEVEL)) {
				return std::nullopt;
			}
			msg.zones.push_back(zone);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// a_type: kRolls or kSessionRolls.
	inline std::vector<std::uint8_t> Encode(const Rolls& a_msg, MessageType a_type)
	{
		Writer     w{ a_type };
		const auto count = (std::min)(a_msg.rolls.size(), MAX_ROLLS_SENT);
		w.F32(a_msg.day);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& roll = a_msg.rolls[i];
			w.U32(roll.ref);
			w.U32(roll.original);
			w.U32(roll.pick);
			w.U32(roll.life);
			w.U8(roll.flags);
			w.U32(roll.wait);
		}
		return w.Data();
	}

	// None for more than MAX_ROLLS_SENT, a roll of no reference, flags this version does not know, or a day no calendar says.
	inline std::optional<Rolls> DecodeRolls(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Rolls      msg;
		msg.day = r.F32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_ROLLS_SENT || !(msg.day >= 0.0f && msg.day <= MAX_DAYS_PASSED)) {
			return std::nullopt;
		}
		msg.rolls.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			Roll roll;
			roll.ref = r.U32();
			roll.original = r.U32();
			roll.pick = r.U32();
			roll.life = r.U32();
			roll.flags = r.U8();
			roll.wait = r.U32();
			if (r.Ok() && (roll.ref == 0 || (roll.flags & ~kRollAllFlags) != 0)) {
				return std::nullopt;
			}
			msg.rolls.push_back(roll);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	static_assert(6 + MAX_ROLLS_SENT * 21 <= 1200 && 3 + MAX_ZONE_LEVELS * 6 <= 1200, "a message of rolls stays one datagram");

	// A list of any length in messages of at most the most one holds.
	[[nodiscard]] inline std::vector<std::vector<std::uint8_t>> RollBatches(const std::vector<Roll>& a_rolls, MessageType a_type, float a_day = 0)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t first = 0; first < a_rolls.size(); first += MAX_ROLLS_SENT) {
			const auto end = (std::min)(a_rolls.size(), first + MAX_ROLLS_SENT);
			out.push_back(Encode(Rolls{ { a_rolls.begin() + static_cast<std::ptrdiff_t>(first), a_rolls.begin() + static_cast<std::ptrdiff_t>(end) }, a_day }, a_type));
		}
		return out;
	}

	[[nodiscard]] inline std::vector<std::vector<std::uint8_t>> ZoneBatches(const std::vector<ZoneLevel>& a_zones, bool a_saved)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t first = 0; first < a_zones.size(); first += MAX_ZONE_LEVELS) {
			const auto end = (std::min)(a_zones.size(), first + MAX_ZONE_LEVELS);
			out.push_back(Encode(ZoneLevels{ a_saved, { a_zones.begin() + static_cast<std::ptrdiff_t>(first), a_zones.begin() + static_cast<std::ptrdiff_t>(end) } }));
		}
		return out;
	}

	// ---- what an NPC does to a player, sent to that player's game (protocol 39; docs/DESIGN.md "Combat") ----
	// An NPC's effect on a friend's stand-in that no copy of the NPC replays in the friend's game (a target-actor spell) is
	// refused on the stand-in and goes to the friend's game, which puts it on its own player: its armor, resistances, wards,
	// perks and god mode are its own. Each hit is numbered by its sender (seq, within one run of the sender's game: run), so
	// one heard twice is put on once.

	inline constexpr std::size_t MAX_PLAYER_HITS = 16;

	// One hit: attacker, the NPC as the session names it, or none (0, protocol 48): the sending player itself, an effect of
	// theirs that helps (Healing Hands, Heal Other); item, index, source, magnitude, power, castingSource and flags as
	// NpcEffect's (the runner's game reckoned magnitude and power as it put the effect on the stand-in).
	struct PlayerHit
	{
		std::uint32_t seq = 0;
		NpcKey        attacker;
		std::uint32_t item = 0;
		std::uint8_t  index = 0;
		std::uint32_t source = 0;
		float         magnitude = 0;
		float         power = 1;
		std::uint8_t  castingSource = 0;
		std::uint8_t  flags = 0;
		bool operator==(const PlayerHit&) const = default;
	};

	// sender: 0 from a game; the server names it. victim: the player whose stand-in it landed on. run: the sender's own
	// number for this run of its game (its seq starts again with it).
	struct PlayerHits
	{
		std::uint32_t          sender = 0;
		std::uint32_t          victim = 0;
		std::uint32_t          run = 0;
		std::vector<PlayerHit> hits;
		bool operator==(const PlayerHits&) const = default;
	};

	// The sending player's own effect, not an NPC's.
	[[nodiscard]] inline bool FromSender(const PlayerHit& a_hit)
	{
		return a_hit.attacker == NpcKey{};
	}

	[[nodiscard]] inline bool PlayerHitHolds(const PlayerHit& a_hit)
	{
		return a_hit.seq != 0 && (a_hit.attacker.id != 0 || FromSender(a_hit)) && a_hit.item != 0 && IsEffectAmount(a_hit.magnitude) && IsEffectAmount(a_hit.power) &&
		       a_hit.castingSource <= MAX_CASTING_SOURCE && (a_hit.flags & ~kEffectAllFlags) == 0;
	}

	inline std::vector<std::uint8_t> Encode(const PlayerHits& a_msg)
	{
		Writer     w{ MessageType::kPlayerHits };
		const auto count = (std::min)(a_msg.hits.size(), MAX_PLAYER_HITS);
		w.U32(a_msg.sender);
		w.U32(a_msg.victim);
		w.U32(a_msg.run);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& hit = a_msg.hits[i];
			w.U32(hit.seq);
			WriteKey(w, hit.attacker);
			w.U32(hit.item);
			w.U8(hit.index);
			w.U32(hit.source);
			w.F32(hit.magnitude);
			w.F32(hit.power);
			w.U8(hit.castingSource);
			w.U8(hit.flags);
		}
		return w.Data();
	}

	// None for more than MAX_PLAYER_HITS, a hit that does not hold (PlayerHitHolds), or bytes left over. An empty list
	// reads (the translation may leave every hit out).
	inline std::optional<PlayerHits> DecodePlayerHits(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		PlayerHits msg;
		msg.sender = r.U32();
		msg.victim = r.U32();
		msg.run = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_PLAYER_HITS) {
			return std::nullopt;
		}
		msg.hits.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			PlayerHit hit;
			hit.seq = r.U32();
			hit.attacker = ReadKey(r);
			hit.item = r.U32();
			hit.index = r.U8();
			hit.source = r.U32();
			hit.magnitude = r.F32();
			hit.power = r.F32();
			hit.castingSource = r.U8();
			hit.flags = r.U8();
			if (r.Ok() && !PlayerHitHolds(hit)) {
				return std::nullopt;
			}
			msg.hits.push_back(hit);
		}
		if (!r.Ok() || !r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// ---- what looks mods add to a character (common/ModLooks.h) ---------------------

	// The kinds, in the order they are sent: small and seen at once first.
	enum class ModLookKind : std::uint8_t
	{
		kSliders = 0,   // the body's sliders
		kOverlays = 1,  // pictures laid over the skin (tattoos, paint)
		kHead = 2,      // the shape of the head
		kBones = 3,     // its bones moved, turned or made larger
		kSkin = 4,      // what its skin is drawn with, by the slots of the body
		kDyes = 5,      // the colours of the pieces it wears
		kShapes = 6,    // which meshes it wears, and a fingerprint of their shape (common/BodyShapes.h)
		// From one game to another, through the server, which keeps neither:
		kShapeWanted = 7,  // the shape of a mesh asked for
		kShapePlaces = 8,  // its vertices' places, to who asked
	};
	inline constexpr std::uint8_t MOD_LOOK_KINDS = 9;

	// One part's most bytes: small, so that what else a game says goes between them.
	inline constexpr std::size_t MAX_MOD_LOOK_PART = 4096;

	// kModLook: one part of a kind's run of bytes. A game sends it with player 0; the server puts the whole run together,
	// reads it, keeps it and sends it on, the player named, at a pace of its own to each game. The two kinds
	// from one game to another name the player they are for instead, and go to that game alone.
	struct ModLookPart
	{
		std::uint32_t             player = 0;
		ModLookKind               kind = ModLookKind::kSliders;
		std::uint16_t             index = 0;  // 0 starts the run
		std::uint16_t             count = 1;  // of the whole run
		std::vector<std::uint8_t> bytes;      // at most MAX_MOD_LOOK_PART

		bool operator==(const ModLookPart&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const ModLookPart& a_part)
	{
		Writer     w{ MessageType::kModLook };
		const auto size = (std::min)(a_part.bytes.size(), MAX_MOD_LOOK_PART);
		w.U32(a_part.player);
		w.U8(static_cast<std::uint8_t>(a_part.kind));
		w.U16(a_part.index);
		w.U16(a_part.count);
		w.U16(static_cast<std::uint16_t>(size));
		w.Bytes(std::span{ a_part.bytes }.first(size));
		return w.Data();
	}

	// None for an unknown kind, an index past the count, more bytes than a part holds, or bytes left over.
	inline std::optional<ModLookPart> DecodeModLookPart(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		ModLookPart part;
		part.player = r.U32();
		const auto kind = r.U8();
		part.index = r.U16();
		part.count = r.U16();
		const auto size = r.U16();
		if (!r.Ok() || kind >= MOD_LOOK_KINDS || part.index >= part.count || size > MAX_MOD_LOOK_PART) {
			return std::nullopt;
		}
		part.kind = static_cast<ModLookKind>(kind);
		part.bytes = r.Bytes(size);
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return part;
	}

	inline constexpr std::size_t PLAYER_HIT_BYTES = 4 + 8 + 4 + 1 + 4 + 4 + 4 + 1 + 1;
	inline constexpr std::size_t MAX_PLAYER_HITS_SIZE = 1 + 4 + 4 + 4 + 1 + MAX_PLAYER_HITS * PLAYER_HIT_BYTES;
	static_assert(MAX_PLAYER_HITS <= 0xFF && MAX_PLAYER_HITS_SIZE <= 1200, "a message of players' hits stays one datagram");

	// ---- what a friend's heals restored, said to the healer's game (protocol 49; docs/DESIGN.md "Healing a friend") ----
	// Only the game a heal took hold in knows whether its player was hurt. It says each heal that restored something once, by
	// the number the healer's game gave it (PlayerHit::seq, of its run). One that restored nothing is not said.

	inline constexpr std::size_t MAX_HEALS_RESTORED = 16;
	inline constexpr float       MAX_HEAL_SHARE = 1.0f;

	// share: of what the effect gives, 1 for all of it; for a held spell, the seconds of it. A message of a held spell lasts a
	// second at most, so MAX_HEAL_SHARE is the most of either (what is over it is read as that much).
	struct HealRestored
	{
		std::uint32_t seq = 0;
		float         share = 0;
		bool operator==(const HealRestored&) const = default;
	};

	// sender: 0 from a game; the server names it. healer: the player whose heals they were. run: of the healer's game.
	struct HealsRestored
	{
		std::uint32_t             sender = 0;
		std::uint32_t             healer = 0;
		std::uint32_t             run = 0;
		std::vector<HealRestored> heals;
		bool operator==(const HealsRestored&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const HealsRestored& a_msg)
	{
		Writer     w{ MessageType::kHealsRestored };
		const auto count = (std::min)(a_msg.heals.size(), MAX_HEALS_RESTORED);
		w.U32(a_msg.sender);
		w.U32(a_msg.healer);
		w.U32(a_msg.run);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.heals[i].seq);
			w.F32(a_msg.heals[i].share);
		}
		return w.Data();
	}

	// None for no heal or more than MAX_HEALS_RESTORED, one with no number, a share that is none, or bytes left over.
	inline std::optional<HealsRestored> DecodeHealsRestored(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		HealsRestored msg;
		msg.sender = r.U32();
		msg.healer = r.U32();
		msg.run = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count == 0 || count > MAX_HEALS_RESTORED) {
			return std::nullopt;
		}
		msg.heals.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			HealRestored heal;
			heal.seq = r.U32();
			heal.share = (std::min)(r.F32(), MAX_HEAL_SHARE);
			if (r.Ok() && (heal.seq == 0 || !std::isfinite(heal.share) || heal.share <= 0.0f)) {
				return std::nullopt;
			}
			msg.heals.push_back(heal);
		}
		if (!r.Ok() || !r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t MAX_HEALS_RESTORED_SIZE = 1 + 4 + 4 + 4 + 1 + MAX_HEALS_RESTORED * 8;

	// ---- run-time NPCs (kNpcMades, kNpcMadeAnswers; docs/DESIGN.md "Run-time NPCs") ----

	// At most this many in one message (a game's scan finds a few at a time; a joiner's list goes in several).
	inline constexpr std::size_t MAX_NPC_MADES = 32;

	enum MadeFlags : std::uint8_t
	{
		kMadeByAlias = 1 << 0,  // a quest's alias created it (quest, alias name it); else a script or the engine placed it
		kMadeGone = 1 << 1,     // from its maker: it is gone from its world (deleted or disabled), not only unloaded
	};
	inline constexpr std::uint8_t kMadeAllFlags = kMadeByAlias | kMadeGone;

	// What made an NPC a game made as it ran, as every game can name it, and where it stands. quest and alias: the quest
	// whose "create reference" alias holds it (0 when the reader lacks the quest's plugin), with kMadeByAlias. made: what
	// it was made as (the alias's created object, or the NPC or leveled NPC a script placed: the same in every game, its
	// leveled roll aside); pick: the NPC its game rolled (what a copy is placed from); body: its race, or
	// BODY_PERSON for any person (people of every race move alike). Any of the three may be 0 (not known, or a form the
	// reader lacks). cell, worldspace, x y z: where it stands (as a PlayerState's place: both 0, nowhere the reader has).
	struct MadeSource
	{
		std::uint8_t  flags = 0;
		std::uint32_t quest = 0;
		std::uint32_t alias = 0;
		std::uint32_t made = 0;
		std::uint32_t pick = 0;
		std::uint32_t body = 0;
		std::uint32_t cell = 0;
		std::uint32_t worldspace = 0;
		float         x = 0, y = 0, z = 0;

		[[nodiscard]] bool ByAlias() const { return (flags & kMadeByAlias) != 0; }
		[[nodiscard]] bool Gone() const { return (flags & kMadeGone) != 0; }
		bool operator==(const MadeSource&) const = default;
	};

	// Skyrim.esm's ActorTypeNPC keyword: as a body, any person.
	inline constexpr std::uint32_t BODY_PERSON = 0x00013794;

	// key: the NPC as its maker's game keys it (a spawn: its own id, spawner the maker).
	struct NpcMade
	{
		NpcKey     key;
		MadeSource source;
		bool operator==(const NpcMade&) const = default;
	};

	// sender: 0 from a game; the server names the maker. full: every one shared (a joiner's first).
	struct NpcMades
	{
		std::uint32_t        sender = 0;
		bool                 full = false;
		std::vector<NpcMade> mades;
		bool operator==(const NpcMades&) const = default;
	};

	enum class MadeVerdict : std::uint8_t
	{
		kShared = 0,   // the maker runs it, shared as its spawn: the server has granted it (kNpcOwners said so first)
		kTwin = 1,     // another game made the same one first (twin names it): the maker's shows that one
		kFull = 2,     // past the maker's or the session's number of made NPCs: asked again later
		kRefused = 3,  // not the maker's spawn to say
	};
	inline constexpr std::uint8_t MADE_VERDICT_COUNT = 4;

	struct NpcMadeAnswer
	{
		NpcKey      key;
		MadeVerdict verdict = MadeVerdict::kShared;
		NpcKey      twin;  // kTwin: the one it shows; else none
		bool operator==(const NpcMadeAnswer&) const = default;
	};

	struct NpcMadeAnswers
	{
		std::vector<NpcMadeAnswer> answers;
		bool operator==(const NpcMadeAnswers&) const = default;
	};

	// Whether a made NPC can be: a spawn (no other game has it), known flags, an alias only with its flag, a place a game
	// can hold.
	[[nodiscard]] inline bool MadeHolds(const NpcMade& a_made)
	{
		const auto& s = a_made.source;
		return a_made.key.id != 0 && a_made.key.IsSpawn() && (s.flags & ~kMadeAllFlags) == 0 && (s.ByAlias() || (s.quest == 0 && s.alias == 0)) && InWorld(s.x) &&
		       InWorld(s.y) && InWorld(s.z);
	}

	inline void WriteMadeSource(Writer& a_writer, const MadeSource& a_source)
	{
		a_writer.U8(a_source.flags);
		for (const auto v : { a_source.quest, a_source.alias, a_source.made, a_source.pick, a_source.body, a_source.cell, a_source.worldspace }) {
			a_writer.U32(v);
		}
		for (const auto v : { a_source.x, a_source.y, a_source.z }) {
			a_writer.F32(v);
		}
	}

	inline MadeSource ReadMadeSource(Reader& a_reader)
	{
		MadeSource source;
		source.flags = a_reader.U8();
		for (auto* v : { &source.quest, &source.alias, &source.made, &source.pick, &source.body, &source.cell, &source.worldspace }) {
			*v = a_reader.U32();
		}
		for (auto* v : { &source.x, &source.y, &source.z }) {
			*v = a_reader.F32();
		}
		return source;
	}

	inline std::vector<std::uint8_t> Encode(const NpcMades& a_msg)
	{
		Writer     w{ MessageType::kNpcMades };
		const auto count = (std::min)(a_msg.mades.size(), MAX_NPC_MADES);
		w.U32(a_msg.sender);
		w.U8(a_msg.full ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.mades[i].key);
			WriteMadeSource(w, a_msg.mades[i].source);
		}
		return w.Data();
	}

	// None for more than MAX_NPC_MADES, or a made NPC that does not hold (MadeHolds).
	inline std::optional<NpcMades> DecodeNpcMades(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcMades msg;
		msg.sender = r.U32();
		const auto full = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || full > 1 || count > MAX_NPC_MADES) {
			return std::nullopt;
		}
		msg.full = full == 1;
		msg.mades.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			NpcMade made;
			made.key = ReadKey(r);
			made.source = ReadMadeSource(r);
			if (r.Ok() && !MadeHolds(made)) {
				return std::nullopt;
			}
			msg.mades.push_back(made);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const NpcMadeAnswers& a_msg)
	{
		Writer     w{ MessageType::kNpcMadeAnswers };
		const auto count = (std::min)(a_msg.answers.size(), MAX_NPC_MADES);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& answer = a_msg.answers[i];
			WriteKey(w, answer.key);
			w.U8(static_cast<std::uint8_t>(answer.verdict));
			WriteKey(w, answer.verdict == MadeVerdict::kTwin ? answer.twin : NpcKey{});
		}
		return w.Data();
	}

	// None for more than MAX_NPC_MADES, an answer of no spawn, an unknown verdict, or a twin that is no other spawn.
	inline std::optional<NpcMadeAnswers> DecodeNpcMadeAnswers(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_NPC_MADES) {
			return std::nullopt;
		}
		NpcMadeAnswers msg;
		msg.answers.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			NpcMadeAnswer answer;
			answer.key = ReadKey(r);
			const auto verdict = r.U8();
			answer.twin = ReadKey(r);
			if (!r.Ok()) {
				break;
			}
			if (!answer.key.IsSpawn() || answer.key.id == 0 || verdict >= MADE_VERDICT_COUNT) {
				return std::nullopt;
			}
			answer.verdict = static_cast<MadeVerdict>(verdict);
			const bool twin = answer.verdict == MadeVerdict::kTwin;
			if (twin ? (!answer.twin.IsSpawn() || answer.twin.id == 0 || answer.twin.spawner == answer.key.spawner) : answer.twin != NpcKey{}) {
				return std::nullopt;
			}
			msg.answers.push_back(answer);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t MADE_BYTES = 8 + 1 + 7 * 4 + 3 * 4;
	inline constexpr std::size_t MAX_NPC_MADES_SIZE = 1 + 4 + 1 + 1 + MAX_NPC_MADES * MADE_BYTES;
	static_assert(MAX_NPC_MADES <= 0xFF && MAX_NPC_MADES_SIZE <= 2048, "a message of made NPCs stays small");

	// ---- a player brought down and helped up (docs/DESIGN.md, "Downed and helped up") ----
	// With a friend in the session, a blow that would kill a player brings them down instead (src/game/DownRules.h). Their
	// game says so (kDowned: waiting for help, getting up, up), each change and every few seconds while they wait; the
	// server names the sender, passes it on and keeps a waiting one for a joiner. A friend's game whose player stays near
	// one that waits asks the server to help them up (kHelpUp naming the downed player); the server passes it to that
	// player alone, naming the helper, and the downed player's game decides (a help that comes while it does not wait
	// does nothing).

	// state: DownRules::Said (0 up, 1 waiting for help, 2 getting up). secondsLeft: of the wait, while waiting (else 0).
	// player: 0 from a game; the server names the sender. sentMs: when it was so (SentMs, on the sender's clock, which their
	// Pair::sentMs is by too; 0: not known), so it can be told from a kill move of theirs whether it came after (SentAfter).
	// Two limits: Pair::sentMs is when the move began, not its end; and only times one game sent are on one clock (a move by
	// an NPC another game runs carries that game's: both through SenderTime first).
	struct Downed
	{
		std::uint32_t player = 0;
		std::uint8_t  state = 0;
		std::uint16_t secondsLeft = 0;
		std::uint32_t sentMs = 0;
		bool operator==(const Downed&) const = default;
	};
	inline constexpr std::uint8_t DOWNED_STATES = 3;

	// player: from a game, the downed player it helps; from the server, the player who helped.
	struct HelpUp
	{
		std::uint32_t player = 0;
		bool operator==(const HelpUp&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const Downed& a_msg)
	{
		Writer w{ MessageType::kDowned };
		w.U32(a_msg.player);
		w.U8(a_msg.state);
		w.U16(a_msg.secondsLeft);
		w.U32(a_msg.sentMs);
		return w.Data();
	}

	// None for a state past DOWNED_STATES, seconds left while not waiting, or a byte too many.
	inline std::optional<Downed> DecodeDowned(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Downed msg;
		msg.player = r.U32();
		msg.state = r.U8();
		msg.secondsLeft = r.U16();
		msg.sentMs = r.U32();
		if (!r.Ok() || !r.AtEnd() || msg.state >= DOWNED_STATES || (msg.state != 1 && msg.secondsLeft != 0)) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const HelpUp& a_msg)
	{
		Writer w{ MessageType::kHelpUp };
		w.U32(a_msg.player);
		return w.Data();
	}

	// None for player 0 (nobody to help, or nobody who helped) or a byte too many.
	inline std::optional<HelpUp> DecodeHelpUp(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		HelpUp msg;
		msg.player = r.U32();
		if (!r.Ok() || !r.AtEnd() || msg.player == 0) {
			return std::nullopt;
		}
		return msg;
	}

	// ---- the whole group down (protocol 50; docs/DESIGN.md, "The whole group down"; the server's book: common/GroupBook.h) ----

	struct GroupPoint
	{
		float x = 0, y = 0, z = 0;
		bool operator==(const GroupPoint&) const = default;
	};

	// kOffer, from a game whose player is down: the interior cell or the worldspace they lie in (as Bring's), where in it,
	// and the last safe spot there its game knows (spot; at and heading), which may be on this side of something that shut
	// behind them (shut). Said again when it changes. kStart, from the server to one player: start again at that spot, or,
	// with none, get up where you lie; the place is theirs. A place the reader lacks reads 0 and 0. down: which of its player's
	// downs it is about, as their own game counts them; the start says the offer's again, so one that comes late is not taken
	// for the next down's.
	struct GroupDown
	{
		enum Kind : std::uint8_t
		{
			kOffer = 0,
			kStart = 1,
		};
		std::uint8_t  kind = kOffer;
		std::uint32_t cell = 0;
		std::uint32_t world = 0;
		GroupPoint    lies;
		bool          spot = false;
		bool          shut = false;
		GroupPoint    at;
		float         heading = 0;
		std::uint32_t down = 0;
		bool operator==(const GroupDown&) const = default;
	};

	[[nodiscard]] inline bool GroupDownHolds(const GroupDown& a_msg)
	{
		const auto in = [](const GroupPoint& a_at) { return InWorld(a_at.x) && InWorld(a_at.y) && InWorld(a_at.z); };
		return a_msg.kind <= GroupDown::kStart && in(a_msg.lies) && in(a_msg.at) && Numbers::AllAngles(a_msg.heading);
	}

	inline std::vector<std::uint8_t> Encode(const GroupDown& a_msg)
	{
		Writer w{ MessageType::kGroupDown };
		w.U8(a_msg.kind);
		w.U32(a_msg.cell);
		w.U32(a_msg.world);
		w.U8(static_cast<std::uint8_t>((a_msg.spot ? 1 : 0) | (a_msg.shut ? 2 : 0)));
		for (const auto v : { a_msg.lies.x, a_msg.lies.y, a_msg.lies.z, a_msg.at.x, a_msg.at.y, a_msg.at.z, a_msg.heading }) {
			w.F32(v);
		}
		w.U32(a_msg.down);
		return w.Data();
	}

	// None for one that does not hold (GroupDownHolds), or a byte too many.
	inline std::optional<GroupDown> DecodeGroupDown(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		GroupDown msg;
		msg.kind = r.U8();
		msg.cell = r.U32();
		msg.world = r.U32();
		const auto flags = r.U8();
		msg.spot = (flags & 1) != 0;
		msg.shut = (flags & 2) != 0;
		for (auto* v : { &msg.lies.x, &msg.lies.y, &msg.lies.z, &msg.at.x, &msg.at.y, &msg.at.z, &msg.heading }) {
			*v = r.F32();
		}
		msg.down = r.U32();
		if (!r.Ok() || !r.AtEnd() || flags > 3 || !GroupDownHolds(msg)) {
			return std::nullopt;
		}
		return msg;
	}

	// ---- crime (docs/DESIGN.md, "Crime and bounty") ----
	// What the others are told of a player's trouble with the law, for a notice and nothing else: the bounty is that
	// player's own, in their own game.

	// player: 0 from a game (kCrimeNews); the server names whose it is (kRemoteCrimeNews). hold: the crime faction, as each
	// game names it; 0 when the reader's game has none by that id (its notice leaves the place out).
	struct CrimeNews
	{
		enum Kind : std::uint8_t
		{
			kBounty = 0,   // their bounty there is `gold` now, more than it was
			kCleared = 1,  // they have none there any more (paid, served, or forgiven)
			kJailed = 2,   // they are in that hold's jail
		};
		static constexpr std::uint8_t KIND_COUNT = 3;

		std::uint32_t player = 0;
		std::uint8_t  kind = kBounty;
		std::uint32_t hold = 0;
		std::uint32_t gold = 0;
		bool operator==(const CrimeNews&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const CrimeNews& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		w.U32(a_msg.player);
		w.U8(a_msg.kind);
		w.U32(a_msg.hold);
		w.U32(a_msg.gold);
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const CrimeNews& a_msg) { return Encode(a_msg, MessageType::kCrimeNews); }

	// Either of the two. None for a kind past KIND_COUNT, a bounty of nothing, gold with a kind that has none, or a byte too many.
	inline std::optional<CrimeNews> DecodeCrimeNews(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kCrimeNews && type != MessageType::kRemoteCrimeNews) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		CrimeNews msg;
		msg.player = r.U32();
		msg.kind = r.U8();
		msg.hold = r.U32();
		msg.gold = r.U32();
		if (!r.Ok() || !r.AtEnd() || msg.kind >= CrimeNews::KIND_COUNT || (msg.kind == CrimeNews::kBounty) != (msg.gold != 0)) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const Knocks& a_msg)
	{
		Writer     w{ MessageType::kKnocks };
		const auto count = (std::min)(a_msg.knocks.size(), MAX_KNOCKS);
		w.U32(a_msg.sender);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& knock = a_msg.knocks[i];
			WritePairSide(w, knock.actor);
			w.U32(knock.sentMs);
			w.U8(static_cast<std::uint8_t>(knock.phase));
			w.U8(static_cast<std::uint8_t>(knock.kind));
			for (const auto v : { knock.x, knock.y, knock.z, knock.vx, knock.vy, knock.vz }) {
				w.F32(v);
			}
		}
		return w.Data();
	}

	// None for more than MAX_KNOCKS, or a knock that does not hold (KnockHolds).
	inline std::optional<Knocks> DecodeKnocks(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Knocks msg;
		msg.sender = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_KNOCKS) {
			return std::nullopt;
		}
		msg.knocks.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			Knock knock;
			knock.actor = ReadPairSide(r);
			knock.sentMs = r.U32();
			knock.phase = static_cast<KnockPhase>(r.U8());
			knock.kind = static_cast<KnockKind>(r.U8());
			for (auto* v : { &knock.x, &knock.y, &knock.z, &knock.vx, &knock.vy, &knock.vz }) {
				*v = r.F32();
			}
			if (r.Ok() && !KnockHolds(knock)) {
				return std::nullopt;
			}
			msg.knocks.push_back(knock);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t KNOCK_BYTES = (4 + 8) + 4 + 1 + 1 + 6 * 4;
	inline constexpr std::size_t MAX_KNOCKS_SIZE = 1 + 4 + 1 + MAX_KNOCKS * KNOCK_BYTES;
	static_assert(MAX_KNOCKS <= 0xFF && MAX_KNOCKS_SIZE <= 2048, "a message of knocks stays small");

	inline void WriteObjectKey(Writer& a_writer, const ObjectKey& a_key)
	{
		a_writer.U8(static_cast<std::uint8_t>(a_key.kind));
		a_writer.U32(a_key.id);
	}
	inline ObjectKey ReadObjectKey(Reader& a_reader)
	{
		ObjectKey key;
		key.kind = static_cast<ObjectKind>(a_reader.U8());
		key.id = a_reader.U32();
		return key;
	}
	inline void WriteQuat(Writer& a_writer, const Quat& a_q)
	{
		for (const auto v : { a_q.x, a_q.y, a_q.z, a_q.w }) {
			a_writer.F32(v);
		}
	}
	inline Quat ReadQuat(Reader& a_reader)
	{
		Quat q;
		for (auto* v : { &q.x, &q.y, &q.z, &q.w }) {
			*v = a_reader.F32();
		}
		return q;
	}

	inline std::vector<std::uint8_t> Encode(const ObjectHolds& a_msg)
	{
		Writer     w{ MessageType::kObjectHolds };
		const auto count = (std::min)(a_msg.holds.size(), MAX_OBJECT_HOLDS);
		w.U32(a_msg.sender);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& hold = a_msg.holds[i];
			WriteObjectKey(w, hold.key);
			for (const auto v : { hold.right, hold.ahead, hold.up }) {
				w.F32(v);
			}
			WriteQuat(w, hold.rot);
		}
		return w.Data();
	}

	// None for more than MAX_OBJECT_HOLDS, or a hold that does not hold (ObjectHoldHolds).
	inline std::optional<ObjectHolds> DecodeObjectHolds(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		ObjectHolds msg;
		msg.sender = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_OBJECT_HOLDS) {
			return std::nullopt;
		}
		msg.holds.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			ObjectHold hold;
			hold.key = ReadObjectKey(r);
			for (auto* v : { &hold.right, &hold.ahead, &hold.up }) {
				*v = r.F32();
			}
			hold.rot = ReadQuat(r);
			if (r.Ok() && !ObjectHoldHolds(hold)) {
				return std::nullopt;
			}
			msg.holds.push_back(hold);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t OBJECT_HOLD_BYTES = 5 + 3 * 4 + 4 * 4;
	inline constexpr std::size_t MAX_OBJECT_HOLDS_SIZE = 1 + 4 + 1 + MAX_OBJECT_HOLDS * OBJECT_HOLD_BYTES;
	static_assert(MAX_OBJECT_HOLDS_SIZE <= 1200, "holds stay one datagram");

	inline std::vector<std::uint8_t> Encode(const ObjectRests& a_msg)
	{
		Writer     w{ MessageType::kObjectRests };
		const auto count = ObjectRestsFit(a_msg.rests, 0);
		w.U32(a_msg.sender);
		w.U8(a_msg.full ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& rest = a_msg.rests[i];
			WriteObjectKey(w, rest.key);
			w.U8(static_cast<std::uint8_t>(rest.kind));
			w.U32(rest.cell);
			w.U32(rest.worldspace);
			for (const auto v : { rest.x, rest.y, rest.z }) {
				w.F32(v);
			}
			WriteQuat(w, rest.rot);
			// Only a let-go flies: whatever the caller left in the others' velocity is not written.
			const bool flies = rest.kind == RestKind::kLetGo;
			for (const auto v : { rest.vx, rest.vy, rest.vz }) {
				w.F32(flies ? v : 0.0f);
			}
			// Only a rest has parts.
			const auto parts = rest.kind == RestKind::kRest ? (std::min)(rest.parts.size(), MAX_OBJECT_PARTS) : 0;
			w.U8(static_cast<std::uint8_t>(parts));
			for (std::size_t p = 0; p < parts; ++p) {
				const auto& part = rest.parts[p];
				w.U32(part.name);
				for (const auto v : { part.x, part.y, part.z }) {
					w.F32(v);
				}
				WriteQuat(w, part.rot);
			}
		}
		return w.Data();
	}

	// None for more than MAX_OBJECT_RESTS or MAX_PARTS_PER_MESSAGE, a rest that does not hold (ObjectRestHolds), or a full
	// that is not 0 or 1.
	inline std::optional<ObjectRests> DecodeObjectRests(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		ObjectRests msg;
		msg.sender = r.U32();
		const auto full = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || full > 1 || count > MAX_OBJECT_RESTS) {
			return std::nullopt;
		}
		msg.full = full == 1;
		msg.rests.reserve(count);
		std::size_t partsRead = 0;
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			ObjectRest rest;
			rest.key = ReadObjectKey(r);
			rest.kind = static_cast<RestKind>(r.U8());
			rest.cell = r.U32();
			rest.worldspace = r.U32();
			for (auto* v : { &rest.x, &rest.y, &rest.z }) {
				*v = r.F32();
			}
			rest.rot = ReadQuat(r);
			for (auto* v : { &rest.vx, &rest.vy, &rest.vz }) {
				*v = r.F32();
			}
			const auto parts = r.U8();
			partsRead += parts;
			if (!r.Ok() || parts > MAX_OBJECT_PARTS || partsRead > MAX_PARTS_PER_MESSAGE) {
				return std::nullopt;
			}
			rest.parts.resize(parts);
			for (auto& part : rest.parts) {
				part.name = r.U32();
				for (auto* v : { &part.x, &part.y, &part.z }) {
					*v = r.F32();
				}
				part.rot = ReadQuat(r);
			}
			if (r.Ok() && !ObjectRestHolds(rest)) {
				return std::nullopt;
			}
			msg.rests.push_back(rest);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t OBJECT_REST_BYTES = 5 + 1 + 4 + 4 + 3 * 4 + 4 * 4 + 3 * 4 + 1;  // and its parts
	inline constexpr std::size_t OBJECT_PART_BYTES = 4 + 3 * 4 + 4 * 4;
	inline constexpr std::size_t MAX_OBJECT_RESTS_SIZE = 1 + 4 + 1 + 1 + MAX_OBJECT_RESTS * OBJECT_REST_BYTES + MAX_PARTS_PER_MESSAGE * OBJECT_PART_BYTES;
	static_assert(MAX_OBJECT_RESTS <= 0xFF && MAX_OBJECT_PARTS <= 0xFF && MAX_OBJECT_PARTS <= MAX_PARTS_PER_MESSAGE && MAX_OBJECT_RESTS_SIZE <= 16384,
		"a message of rests stays small");

	// After a load: every place the session keeps, again (the type alone).
	inline std::vector<std::uint8_t> EncodeAskObjectRests()
	{
		return Writer{ MessageType::kAskObjectRests }.Data();
	}
	[[nodiscard]] inline bool DecodeAskObjectRests(std::span<const std::uint8_t> a_data)
	{
		return a_data.size() == 1 && a_data[0] == static_cast<std::uint8_t>(MessageType::kAskObjectRests);
	}

	// ---- bodies of the dead (docs/DESIGN.md, "Bodies") ----
	// The runner of an NPC says how its body fell at its death (kFall: the pelvis's velocity from the killing blow) and,
	// once its ragdoll settled, where its bones lie (kRest: each bone named by a hash of its node's name, the skeleton
	// being the race's and the same in every game). A copy's body falls the same way and is laid the same.

	// At most this many bones of a body (a person's ragdoll has about 15, a dragon's several times that; a body with more is
	// never sent: a body is laid whole or not at all).
	inline constexpr std::size_t MAX_BONES = 96;
	// At most this many bodies in one message.
	inline constexpr std::size_t MAX_BODIES = 4;
	// A bone farther than this from its body's place does not hold (a dragon's wings reach far, a body never this far).
	inline constexpr float MAX_BONE_REACH = 4096.0f;

	enum class BodyKind : std::uint8_t
	{
		kFall = 0,  // it died now and falls with this velocity (no bones)
		kRest = 1,  // its ragdoll came to rest: its bones
	};
	inline constexpr std::uint8_t BODY_KIND_COUNT = 2;

	struct Bone
	{
		std::uint32_t name = 0;  // BodyRules::NameHash of the bone's node name
		float         x = 0, y = 0, z = 0;
		Quat          rot;
		bool operator==(const Bone&) const = default;
	};

	struct Body
	{
		NpcKey            key;
		BodyKind          kind = BodyKind::kRest;
		std::uint32_t     cell = 0;        // its interior cell, or 0 outside
		std::uint32_t     worldspace = 0;  // its worldspace outside, or 0
		float             x = 0, y = 0, z = 0;  // the reference's place
		float             vx = 0, vy = 0, vz = 0;  // kFall only
		std::vector<Bone> bones;                // kRest only
		std::uint32_t     life = 0;             // a levelled NPC's: the life whose body it is (Roll::life) (protocol 50)
		bool operator==(const Body&) const = default;
	};

	struct Bodies
	{
		std::uint32_t     sender = 0;
		bool              full = false;
		std::vector<Body> bodies;
		bool operator==(const Bodies&) const = default;
	};

	[[nodiscard]] inline bool BoneHolds(const Bone& a_bone, float a_x, float a_y, float a_z)
	{
		if (a_bone.name == 0 || !InWorld(a_bone.x) || !InWorld(a_bone.y) || !InWorld(a_bone.z) || !QuatHolds(a_bone.rot)) {
			return false;
		}
		const auto dx = a_bone.x - a_x;
		const auto dy = a_bone.y - a_y;
		const auto dz = a_bone.z - a_z;
		return dx * dx + dy * dy + dz * dz <= MAX_BONE_REACH * MAX_BONE_REACH;
	}

	[[nodiscard]] inline bool BodyHolds(const Body& a_body)
	{
		if (a_body.key.id == 0 || static_cast<std::uint8_t>(a_body.kind) >= BODY_KIND_COUNT) {
			return false;
		}
		if (!InWorld(a_body.x) || !InWorld(a_body.y) || !InWorld(a_body.z)) {
			return false;
		}
		if (!std::isfinite(a_body.vx) || !std::isfinite(a_body.vy) || !std::isfinite(a_body.vz)) {
			return false;
		}
		const auto speed2 = a_body.vx * a_body.vx + a_body.vy * a_body.vy + a_body.vz * a_body.vz;
		if (a_body.kind == BodyKind::kFall) {
			return speed2 <= MAX_OBJECT_SPEED * MAX_OBJECT_SPEED && a_body.bones.empty();
		}
		if (speed2 != 0.0f || a_body.bones.empty() || a_body.bones.size() > MAX_BONES) {
			return false;
		}
		for (const auto& bone : a_body.bones) {
			if (!BoneHolds(bone, a_body.x, a_body.y, a_body.z)) {
				return false;
			}
		}
		return true;
	}

	inline std::vector<std::uint8_t> Encode(const Bodies& a_msg)
	{
		Writer     w{ MessageType::kBodies };
		const auto count = (std::min)(a_msg.bodies.size(), MAX_BODIES);
		w.U32(a_msg.sender);
		w.U8(a_msg.full ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& body = a_msg.bodies[i];
			const bool  falls = body.kind == BodyKind::kFall;
			WriteKey(w, body.key);
			w.U8(static_cast<std::uint8_t>(body.kind));
			w.U32(body.life);
			w.U32(body.cell);
			w.U32(body.worldspace);
			for (const auto v : { body.x, body.y, body.z }) {
				w.F32(v);
			}
			for (const auto v : { body.vx, body.vy, body.vz }) {
				w.F32(falls ? v : 0.0f);
			}
			const auto bones = falls ? 0 : (std::min)(body.bones.size(), MAX_BONES);
			w.U8(static_cast<std::uint8_t>(bones));
			for (std::size_t b = 0; b < bones; ++b) {
				const auto& bone = body.bones[b];
				w.U32(bone.name);
				for (const auto v : { bone.x, bone.y, bone.z }) {
					w.F32(v);
				}
				WriteQuat(w, bone.rot);
			}
		}
		return w.Data();
	}

	inline std::optional<Bodies> DecodeBodies(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Bodies msg;
		msg.sender = r.U32();
		const auto full = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || full > 1 || count > MAX_BODIES) {
			return std::nullopt;
		}
		msg.full = full == 1;
		msg.bodies.reserve(count);
		for (std::uint8_t i = 0; i < count && r.Ok(); ++i) {
			Body body;
			body.key = ReadKey(r);
			body.kind = static_cast<BodyKind>(r.U8());
			body.life = r.U32();
			body.cell = r.U32();
			body.worldspace = r.U32();
			for (auto* v : { &body.x, &body.y, &body.z, &body.vx, &body.vy, &body.vz }) {
				*v = r.F32();
			}
			const auto bones = r.U8();
			if (!r.Ok() || bones > MAX_BONES) {
				return std::nullopt;
			}
			body.bones.reserve(bones);
			for (std::uint8_t b = 0; b < bones && r.Ok(); ++b) {
				Bone bone;
				bone.name = r.U32();
				for (auto* v : { &bone.x, &bone.y, &bone.z }) {
					*v = r.F32();
				}
				bone.rot = ReadQuat(r);
				body.bones.push_back(bone);
			}
			if (r.Ok() && !BodyHolds(body)) {
				return std::nullopt;
			}
			msg.bodies.push_back(std::move(body));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t BONE_BYTES = 4 + 3 * 4 + 4 * 4;
	inline constexpr std::size_t BODY_BYTES = 8 + 1 + 4 + 4 + 4 + 3 * 4 + 3 * 4 + 1;  // and its bones
	inline constexpr std::size_t MAX_BODIES_SIZE = 1 + 4 + 1 + 1 + MAX_BODIES * (BODY_BYTES + MAX_BONES * BONE_BYTES);
	static_assert(MAX_BONES <= 0xFF && MAX_BODIES <= 0xFF && MAX_BODIES_SIZE <= 16384, "a message of bodies stays small");

	inline void WritePlayerActions(Writer& a_writer, const std::vector<PlayerAction>& a_actions)
	{
		const auto count = (std::min)(a_actions.size(), MAX_PLAYER_ACTIONS);
		a_writer.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			a_writer.U32(a_actions[i].sentMs);
			a_writer.Str(a_actions[i].event, MAX_EVENT_NAME);
			WriteStagger(a_writer, a_actions[i].stagger);
		}
	}

	// None for more than MAX_PLAYER_ACTIONS, an empty or too long event name, or a stagger mark past 1.
	inline std::optional<std::vector<PlayerAction>> ReadPlayerActions(Reader& a_reader)
	{
		const auto count = a_reader.U8();
		if (!a_reader.Ok() || count > MAX_PLAYER_ACTIONS) {
			return std::nullopt;
		}
		std::vector<PlayerAction> out;
		out.reserve(count);
		for (std::uint8_t i = 0; i < count && a_reader.Ok(); ++i) {
			PlayerAction action;
			action.sentMs = a_reader.U32();
			action.event = a_reader.Str(MAX_EVENT_NAME);
			if (!ReadStagger(a_reader, action.stagger)) {
				return std::nullopt;
			}
			if (a_reader.Ok() && action.event.empty()) {
				return std::nullopt;
			}
			out.push_back(std::move(action));
		}
		if (!a_reader.Ok()) {
			return std::nullopt;
		}
		return out;
	}

	inline std::vector<std::uint8_t> Encode(const PlayerActions& a_msg)
	{
		Writer w{ MessageType::kPlayerActions };
		WritePlayerActions(w, a_msg.actions);
		return w.Data();
	}

	inline std::optional<PlayerActions> DecodePlayerActions(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		auto actions = ReadPlayerActions(r);
		if (!actions || !r.AtEnd()) {
			return std::nullopt;
		}
		return PlayerActions{ std::move(*actions) };
	}

	inline std::vector<std::uint8_t> Encode(const RemoteActions& a_msg)
	{
		Writer w{ MessageType::kRemoteActions };
		w.U32(a_msg.playerId);
		WritePlayerActions(w, a_msg.actions);
		return w.Data();
	}

	inline std::optional<RemoteActions> DecodeRemoteActions(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RemoteActions msg;
		msg.playerId = r.U32();
		auto actions = ReadPlayerActions(r);
		if (!actions || !r.AtEnd()) {
			return std::nullopt;
		}
		msg.actions = std::move(*actions);
		return msg;
	}

	inline constexpr std::size_t MAX_PLAYER_ACTIONS_SIZE = 1 + 4 + 1 + MAX_PLAYER_ACTIONS * (4 + 1 + MAX_EVENT_NAME + 3);
	static_assert(MAX_PLAYER_ACTIONS_SIZE <= 2048, "a message of a player's actions stays small");

	// The most bytes each NPC message can be, every list at its longest (the tests encode those): each fits one message.
	inline constexpr std::size_t KEY_BYTES = 8;
	inline constexpr std::size_t STATE_BYTES = 4 + 4 + 4 + 4 * 5 + 1 + 4 + 1 + 1;
	inline constexpr std::size_t MAX_NPC_OWNERS_SIZE = 1 + 1 + 2 + MAX_NPCS * (KEY_BYTES + 4) + 1 + MAX_NPC_CLAIMS * KEY_BYTES;
	inline constexpr std::size_t GRAPH_BYTES = 2 * 3 + 1;
	inline constexpr std::size_t MAX_NPC_STATES_SIZE = 1 + 4 + 1 + MAX_NPC_STATES * (KEY_BYTES + 4 + STATE_BYTES + GRAPH_BYTES);
	inline constexpr std::size_t MAX_NPC_ACTIONS_SIZE = 1 + 4 + 1 + MAX_NPC_ACTIONS * (KEY_BYTES + 4 + 1 + MAX_EVENT_NAME + 3);
	static_assert(MAX_NPC_OWNERS_SIZE <= MAX_MESSAGE_SIZE && MAX_NPC_ACTIONS_SIZE <= MAX_MESSAGE_SIZE);
	static_assert(MAX_NPC_STATES_SIZE <= 1200, "a batch of NPC states stays about one datagram");
	static_assert(MAX_NPCS <= 0xFFFF && MAX_NPC_CLAIMS <= 0xFFFF && MAX_NPC_STATES <= 0xFF && MAX_NPC_ACTIONS <= 0xFF);
	inline constexpr std::size_t MAX_NPC_HITS_SIZE = 1 + 4 + 1 + MAX_NPC_HITS * (KEY_BYTES + 4 + 4 + 1 + 4);
	inline constexpr std::size_t MAX_NPC_HIT_ANSWERS_SIZE = 1 + 1 + MAX_NPC_HITS * (KEY_BYTES + 4 + 4 + 1 + 4 + 4 + 1);
	inline constexpr std::size_t MAX_NPC_REACTIONS_SIZE = 1 + 4 + 1 + MAX_NPC_REACTIONS * (KEY_BYTES + 1 + MAX_EVENT_NAME + 3);
	static_assert(MAX_NPC_REACTIONS_SIZE <= 1200, "a batch of reactions stays about one datagram");
	inline constexpr std::size_t MAX_NPC_HEALTHS_SIZE = 1 + 4 + 2 + MAX_NPCS * (KEY_BYTES + 4);
	inline constexpr std::size_t MAX_NPC_DEATHS_SIZE = 1 + 4 + 1 + 2 + MAX_NPCS * (KEY_BYTES + 4 + 1 + 4 + 4);
	static_assert(MAX_NPC_HEALTHS_SIZE <= MAX_MESSAGE_SIZE && MAX_NPC_DEATHS_SIZE <= MAX_MESSAGE_SIZE);
	static_assert(MAX_NPC_HITS <= 0xFF && MAX_NPC_HEALTHS <= MAX_NPCS);

	// kWeatherAsk (no player id: the server knows whose it is) or kRemoteWeatherAsk (the asker's player id first). Flags:
	// bit 0 held, bit 1 release.
	inline std::vector<std::uint8_t> Encode(const WeatherAsk& a_msg, MessageType a_type)
	{
		Writer w{ a_type };
		if (a_type == MessageType::kRemoteWeatherAsk) {
			w.U32(a_msg.playerId);
		}
		w.U32(a_msg.release ? 0 : a_msg.worldspace);
		w.U32(a_msg.release ? 0 : a_msg.weather);
		w.U8(static_cast<std::uint8_t>(a_msg.release ? 2 : (a_msg.held ? 1 : 0)));  // a release is never held
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const WeatherAsk& a_msg) { return Encode(a_msg, MessageType::kWeatherAsk); }

	// An ask to set nothing (no worldspace or weather), a release naming forms, or unknown flags is no message.
	inline std::optional<WeatherAsk> DecodeWeatherAsk(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kWeatherAsk && type != MessageType::kRemoteWeatherAsk) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		WeatherAsk msg;
		if (type == MessageType::kRemoteWeatherAsk) {
			msg.playerId = r.U32();
		}
		msg.worldspace = r.U32();
		msg.weather = r.U32();
		const auto flags = r.U8();
		msg.held = (flags & 1) != 0;
		msg.release = (flags & 2) != 0;
		if (!r.AtEnd() || (flags & ~3) != 0) {
			return std::nullopt;
		}
		if (msg.release ? (msg.worldspace != 0 || msg.weather != 0 || msg.held) : (msg.worldspace == 0 || msg.weather == 0)) {
			return std::nullopt;
		}
		return msg;
	}

	// kPickups: a count (1 to MAX_PICKUP_BATCH), then each entry: ref, base, kind. kRemotePickups: a flags byte (1: catchUp)
	// first, and each entry with playerId and ageHours after its kind. None for no entry, an entry of no reference or no
	// base, a kind not known, or an age that is no number, below 0 and not AGE_UNKNOWN, or past MAX_PICKUP_AGE_HOURS.
	inline std::vector<std::uint8_t> Encode(const PickupBatch& a_msg, MessageType a_type)
	{
		Writer     w{ a_type };
		const bool remote = a_type == MessageType::kRemotePickups;
		if (remote) {
			w.U8(a_msg.catchUp ? 1 : 0);
		}
		const auto count = (std::min)(a_msg.entries.size(), MAX_PICKUP_BATCH);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& entry = a_msg.entries[i];
			w.U32(entry.ref);
			w.U32(entry.base);
			w.U8(entry.kind);
			if (remote) {
				w.U32(entry.playerId);
				w.F32(entry.ageHours);
			}
		}
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const PickupBatch& a_msg) { return Encode(a_msg, MessageType::kPickups); }

	[[nodiscard]] inline bool PickupAgeFits(float a_age)
	{
		return std::isfinite(a_age) && (a_age == Pickup::AGE_UNKNOWN || (a_age >= 0.0f && a_age <= MAX_PICKUP_AGE_HOURS));
	}

	inline std::optional<PickupBatch> DecodePickupBatch(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kPickups && type != MessageType::kRemotePickups) {
			return std::nullopt;
		}
		const bool remote = type == MessageType::kRemotePickups;
		Reader     r{ a_data };
		r.U8();
		PickupBatch msg;
		if (remote) {
			const auto flags = r.U8();
			if (flags > 1) {
				return std::nullopt;
			}
			msg.catchUp = flags == 1;
		}
		const auto count = r.U8();
		if (!r.Ok() || count == 0 || count > MAX_PICKUP_BATCH) {
			return std::nullopt;
		}
		msg.entries.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			Pickup entry;
			entry.ref = r.U32();
			entry.base = r.U32();
			entry.kind = r.U8();
			if (remote) {
				entry.playerId = r.U32();
				entry.ageHours = r.F32();
			}
			if (!r.Ok() || entry.ref == 0 || entry.base == 0 || entry.kind > Pickup::KIND_MAX || !PickupAgeFits(entry.ageHours)) {
				return std::nullopt;
			}
			msg.entries.push_back(entry);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// a_entries in batches of MAX_PICKUP_BATCH, each encoded as a_type (marked catchUp for kRemotePickups); none for none.
	inline std::vector<std::vector<std::uint8_t>> PickupBatches(const std::vector<Pickup>& a_entries, MessageType a_type, bool a_catchUp = false)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_entries.size(); at += MAX_PICKUP_BATCH) {
			PickupBatch batch;
			batch.catchUp = a_catchUp;
			const auto end = (std::min)(a_entries.size(), at + MAX_PICKUP_BATCH);
			batch.entries.assign(a_entries.begin() + static_cast<std::ptrdiff_t>(at), a_entries.begin() + static_cast<std::ptrdiff_t>(end));
			out.push_back(Encode(batch, a_type));
		}
		return out;
	}

	// kTraps: a count (1 to MAX_TRAP_BATCH), then each entry: ref, base, kind, phase, cell (kHostTraps too). kRemoteTraps: a flags byte (1:
	// catchUp) first, and each entry with playerId after its phase. None for no entry, an entry of no reference or no base,
	// or a kind and phase the session can't hold (TrapWordFits).
	inline std::vector<std::uint8_t> Encode(const TrapBatch& a_msg, MessageType a_type)
	{
		Writer     w{ a_type };
		const bool remote = a_type == MessageType::kRemoteTraps;
		if (remote) {
			w.U8(a_msg.catchUp ? 1 : 0);
		}
		const auto count = (std::min)(a_msg.entries.size(), MAX_TRAP_BATCH);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& entry = a_msg.entries[i];
			w.U32(entry.ref);
			w.U32(entry.base);
			w.U8(static_cast<std::uint8_t>(entry.kind));
			w.U8(entry.phase);
			w.U32(entry.cell);
			if (remote) {
				w.U32(entry.playerId);
			}
		}
		return w.Data();
	}
	inline std::vector<std::uint8_t> Encode(const TrapBatch& a_msg) { return Encode(a_msg, MessageType::kTraps); }

	inline std::optional<TrapBatch> DecodeTrapBatch(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kTraps && type != MessageType::kRemoteTraps && type != MessageType::kHostTraps) {
			return std::nullopt;
		}
		const bool remote = type == MessageType::kRemoteTraps;
		Reader     r{ a_data };
		r.U8();
		TrapBatch msg;
		if (remote) {
			const auto flags = r.U8();
			if (flags > 1) {
				return std::nullopt;
			}
			msg.catchUp = flags == 1;
		}
		const auto count = r.U8();
		if (!r.Ok() || count == 0 || count > MAX_TRAP_BATCH) {
			return std::nullopt;
		}
		msg.entries.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			Trap entry;
			entry.ref = r.U32();
			entry.base = r.U32();
			entry.kind = static_cast<TrapKind>(r.U8());
			entry.phase = r.U8();
			entry.cell = r.U32();
			if (remote) {
				entry.playerId = r.U32();
			}
			if (!r.Ok() || entry.ref == 0 || entry.base == 0 || !TrapWordFits(entry.kind, entry.phase)) {
				return std::nullopt;
			}
			msg.entries.push_back(entry);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// a_entries in batches of MAX_TRAP_BATCH, each encoded as a_type (marked catchUp for kRemoteTraps); none for none.
	inline std::vector<std::vector<std::uint8_t>> TrapBatches(const std::vector<Trap>& a_entries, MessageType a_type, bool a_catchUp = false)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_entries.size(); at += MAX_TRAP_BATCH) {
			TrapBatch batch;
			batch.catchUp = a_catchUp;
			const auto end = (std::min)(a_entries.size(), at + MAX_TRAP_BATCH);
			batch.entries.assign(a_entries.begin() + static_cast<std::ptrdiff_t>(at), a_entries.begin() + static_cast<std::ptrdiff_t>(end));
			out.push_back(Encode(batch, a_type));
		}
		return out;
	}

	// kAltars, kRemoteAltars: a flags byte (1: record, 2: last, 4: all), of all: ask, session, then a count (0 to MAX_ALTAR_BATCH; 0
	// only for the last), then each altar: ref, via. kRemoteAltars: playerId, a count of things (0 to MAX_ALTAR_THINGS), each: base,
	// count, via, playerId, stamp. kAltars: cell, stamp, a count of things laid and one of things taken, each: base, count, via, and of
	// one taken playerId, stamp. The last ends with stamp, a count of what is handed (0 to MAX_ALTAR_HANDED), each: base, count. None
	// for an altar of no reference, a thing of no form or no count, a form twice (laid and taken included), or a change that is none.
	// After ref and via a byte: 1 for a thing every world has its own of (Altar::each), then of a kRemoteAltars its turn. Such a one
	// has at most one thing, no stamp and none taken, and says so when it holds nothing.
	inline std::vector<std::uint8_t> Encode(const AltarBatch& a_msg, MessageType a_type)
	{
		Writer     w{ a_type };
		const bool remote = a_type == MessageType::kRemoteAltars;
		w.U8(static_cast<std::uint8_t>(remote ? (a_msg.last ? 2 : 0) | (a_msg.all ? 4 : 0) : (a_msg.record ? 1 : 0)));
		if (remote && a_msg.all) {
			w.U32(a_msg.ask);
			w.U64(a_msg.session);
		}
		const auto count = (std::min)(a_msg.altars.size(), MAX_ALTAR_BATCH);
		w.U8(static_cast<std::uint8_t>(count));
		const auto list = [&](const std::vector<AltarThing>& a_things, bool a_whose) {
			const auto things = (std::min)(a_things.size(), MAX_ALTAR_THINGS);
			w.U8(static_cast<std::uint8_t>(things));
			for (std::size_t k = 0; k < things; ++k) {
				w.U32(a_things[k].base);
				w.U32(a_things[k].count);
				w.U32(a_things[k].via);
				if (a_whose) {
					w.U32(a_things[k].playerId);
					w.U32(a_things[k].stamp);
				}
			}
		};
		for (std::size_t i = 0; i < count; ++i) {
			const auto& altar = a_msg.altars[i];
			w.U32(altar.ref);
			w.U32(altar.via);
			w.U8(altar.each ? 1 : 0);
			if (remote && altar.each) {
				w.U32(altar.turn);
			}
			if (remote) {
				w.U32(altar.playerId);
				list(altar.things, true);
			} else {
				w.U32(altar.cell);
				w.U32(altar.stamp);
				list(altar.things, false);
				list(altar.took, true);
			}
		}
		if (remote && a_msg.last) {
			w.U32(a_msg.stamp);
			const auto handed = (std::min)(a_msg.handed.size(), MAX_ALTAR_HANDED);
			w.U8(static_cast<std::uint8_t>(handed));
			for (std::size_t i = 0; i < handed; ++i) {
				w.U32(a_msg.handed[i].base);
				w.U32(a_msg.handed[i].count);
			}
		}
		return w.Data();
	}

	inline std::optional<AltarBatch> DecodeAltarBatch(std::span<const std::uint8_t> a_data)
	{
		const auto type = PeekType(a_data);
		if (type != MessageType::kAltars && type != MessageType::kRemoteAltars) {
			return std::nullopt;
		}
		const bool remote = type == MessageType::kRemoteAltars;
		Reader     r{ a_data };
		r.U8();
		const auto flags = r.U8();
		if (remote ? flags != 0 && flags != 4 && flags != 6 : flags > 1) {
			return std::nullopt;
		}
		AltarBatch msg{ .record = flags == 1, .last = flags == 6, .all = flags >= 4 };
		if (msg.all) {
			msg.ask = r.U32();
			msg.session = r.U64();
		}
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_ALTAR_BATCH || (count == 0 && !msg.last)) {
			return std::nullopt;
		}
		const auto list = [&](std::vector<AltarThing>& a_out, const std::vector<AltarThing>& a_other, bool a_whose) {
			const auto things = r.U8();
			if (!r.Ok() || things > MAX_ALTAR_THINGS) {
				return false;
			}
			for (std::uint8_t k = 0; k < things; ++k) {
				AltarThing thing;
				thing.base = r.U32();
				thing.count = r.U32();
				thing.via = r.U32();
				if (a_whose) {
					thing.playerId = r.U32();
					thing.stamp = r.U32();
				}
				const auto same = [&](const AltarThing& a_t) { return a_t.base == thing.base; };
				if (!r.Ok() || thing.base == 0 || thing.count == 0 || std::ranges::any_of(a_out, same) || std::ranges::any_of(a_other, same)) {
					return false;
				}
				a_out.push_back(thing);
			}
			return true;
		};
		for (std::uint8_t i = 0; i < count; ++i) {
			Altar altar;
			altar.ref = r.U32();
			altar.via = r.U32();
			const auto each = r.U8();
			altar.each = each == 1;
			if (each > 1) {
				return std::nullopt;
			}
			if (remote && altar.each) {
				altar.turn = r.U32();
			}
			if (remote) {
				altar.playerId = r.U32();
			} else {
				altar.cell = r.U32();
				altar.stamp = r.U32();
			}
			if (!r.Ok() || altar.ref == 0 || !list(altar.things, {}, remote) || (!remote && !list(altar.took, altar.things, true))) {
				return std::nullopt;
			}
			if (altar.each) {
				if (altar.things.size() > 1 || !altar.took.empty() || altar.stamp != 0) {
					return std::nullopt;
				}
				msg.altars.push_back(std::move(altar));
				continue;
			}
			if (!remote && altar.things.empty() && altar.took.empty()) {
				return std::nullopt;
			}
			if (!remote && msg.record != (altar.stamp == 0)) {
				return std::nullopt;  // the record is no change of its player's
			}
			if (msg.record && !altar.took.empty()) {
				return std::nullopt;
			}
			msg.altars.push_back(std::move(altar));
		}
		if (msg.last) {
			msg.stamp = r.U32();
			const auto handed = r.U8();
			if (!r.Ok() || handed > MAX_ALTAR_HANDED) {
				return std::nullopt;
			}
			for (std::uint8_t i = 0; i < handed; ++i) {
				AltarThing thing;
				thing.base = r.U32();
				thing.count = r.U32();
				if (!r.Ok() || thing.base == 0 || thing.count == 0) {
					return std::nullopt;
				}
				msg.handed.push_back(thing);
			}
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// kAskAltars: ask, a count (0 to MAX_ALTAR_SESSIONS), each: session, stamp.
	inline std::vector<std::uint8_t> Encode(const AltarAsk& a_msg)
	{
		Writer w{ MessageType::kAskAltars };
		w.U32(a_msg.ask);
		const auto count = (std::min)(a_msg.known.size(), MAX_ALTAR_SESSIONS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U64(a_msg.known[i].session);
			w.U32(a_msg.known[i].stamp);
		}
		return w.Data();
	}

	inline std::optional<AltarAsk> DecodeAltarAsk(std::span<const std::uint8_t> a_data)
	{
		if (PeekType(a_data) != MessageType::kAskAltars) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		AltarAsk   msg{ .ask = r.U32() };
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_ALTAR_SESSIONS) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count; ++i) {
			AltarAsk::Known one;
			one.session = r.U64();
			one.stamp = r.U32();
			msg.known.push_back(one);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// a_altars in batches of MAX_ALTAR_BATCH, each encoded as a_type. a_record: the host's. a_answer (kRemoteAltars):
	// they are all of them, for an ask: each batch says so, the last with the rest of the answer, and there is one with none in it too.
	inline std::vector<std::vector<std::uint8_t>> AltarBatches(const std::vector<Altar>& a_altars, MessageType a_type, bool a_record = false, const AltarBatch* a_answer = nullptr)
	{
		std::vector<std::vector<std::uint8_t>> out;
		const bool                             all = a_answer && a_type == MessageType::kRemoteAltars;
		for (std::size_t at = 0; at < a_altars.size() || (all && out.empty()); at += MAX_ALTAR_BATCH) {
			const auto end = (std::min)(a_altars.size(), at + MAX_ALTAR_BATCH);
			AltarBatch batch{ .record = a_record && !all, .last = all && end == a_altars.size(), .all = all };
			if (all) {
				batch.ask = a_answer->ask;
				batch.session = a_answer->session;
			}
			if (batch.last) {
				batch.stamp = a_answer->stamp;
				batch.handed = a_answer->handed;
			}
			batch.altars.assign(a_altars.begin() + static_cast<std::ptrdiff_t>(at), a_altars.begin() + static_cast<std::ptrdiff_t>(end));
			out.push_back(Encode(batch, a_type));
		}
		return out;
	}

	// ---- what is on an NPC's mind (protocol 49) ----
	// docs/DESIGN.md, "Magic on NPCs", "In every game". Which effects: src/game/MindRules.h.

	inline constexpr std::size_t MAX_MINDS = 8;      // effects of one NPC in a message
	inline constexpr std::size_t MAX_MIND_NPCS = 4;  // NPCs in a message

	// One effect in force. item and index: of which magic item, and which of its effects; item 0: of one the other games
	// lack (a player's own poison or enchantment), which base, type, casting and area make again. base: the magic effect,
	// always. magnitude: the item's (a calm's highest level), or the change itself of one that changes a value by it.
	// seconds: how long it holds from its start; left: how much of that is left, as it is said. caster: the player whose
	// it is (0: no player's).
	struct MindEffect
	{
		std::uint32_t item = 0;
		std::uint8_t  index = 0;
		std::uint32_t base = 0;
		float         magnitude = 0;
		std::uint32_t area = 0;
		std::uint8_t  type = 0;
		std::uint8_t  casting = 0;
		std::uint8_t  castingSource = 0;
		float         seconds = 0;
		float         left = 0;
		std::uint32_t caster = 0;
		bool operator==(const MindEffect&) const = default;
	};

	// All that is on one NPC's mind (none: nothing any more).
	struct NpcMind
	{
		NpcKey                  key;
		std::vector<MindEffect> effects;
		bool                    lacks = false;    // its runner's game was told of effects it does not have (a mod's): they may still hold
		bool                    leftOut = false;  // such were left out here, for the reader (never from a game: FormTranslate sets it)
		bool operator==(const NpcMind&) const = default;
	};

	inline constexpr std::size_t MAX_CHANGED = 64;

	// runner: 0 from a game, and when the word is the session's.
	struct NpcChanged
	{
		std::uint32_t runner = 0;
		NpcKey        key;
		bool          changed = false;
		bool operator==(const NpcChanged&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const NpcChanged& a_msg)
	{
		Writer w{ MessageType::kNpcChanged };
		w.U32(a_msg.runner);
		WriteKey(w, a_msg.key);
		w.U8(a_msg.changed ? 1 : 0);
		return w.Data();
	}

	inline std::optional<NpcChanged> DecodeNpcChanged(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcChanged msg;
		msg.runner = r.U32();
		msg.key = ReadKey(r);
		const auto changed = r.U8();
		msg.changed = changed == 1;
		return r.AtEnd() && changed <= 1 && msg.key.id != 0 ? std::optional{ msg } : std::nullopt;
	}

	// A scene one game leads has at most this many of its cast held for it.
	inline constexpr std::size_t MAX_SCENE_CAST = 32;

	enum class SceneWhat : std::uint8_t
	{
		kPlays,    // client -> server: it plays here, this far, with this cast; said again every 2 s and at each new phase
		kOver,     // client -> server: it is over here. Server -> the others: it is over in the game that led it
		kLeads,    // server -> the game that said it: it leads, and runs these
		kFollows,  // server -> the game that said it, or everyone: another game leads it, and is this far
		kWaits,    // server -> the game that said it: another game leads it, on another way through the quest
		kRefused,  // server -> the game that said it: it leads as many scenes as one game does
		kLost,     // server -> everyone: the game that led it left, or fell silent. Client -> server: it was cut off here before its end
	};

	// player: 0 from a game; the server names who leads. round counts the times it began in the leader's game.
	struct Scene
	{
		std::uint32_t       player = 0;
		std::uint32_t       scene = 0;
		std::uint32_t       quest = 0;
		SceneWhat           what = SceneWhat::kPlays;
		std::uint16_t       round = 0;
		std::uint16_t       phase = 0;
		std::vector<NpcKey> cast;
		bool operator==(const Scene&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const Scene& a_msg)
	{
		Writer     w{ MessageType::kScene };
		const auto count = (std::min)(a_msg.cast.size(), MAX_SCENE_CAST);
		w.U32(a_msg.player);
		w.U32(a_msg.scene);
		w.U32(a_msg.quest);
		w.U8(static_cast<std::uint8_t>(a_msg.what));
		w.U16(a_msg.round);
		w.U16(a_msg.phase);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.cast[i]);
		}
		return w.Data();
	}

	// None for a scene of no id, more than MAX_SCENE_CAST, or an NPC of no id. The server's own words name no quest.
	inline std::optional<Scene> DecodeScene(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Scene msg;
		msg.player = r.U32();
		msg.scene = r.U32();
		msg.quest = r.U32();
		const auto what = r.U8();
		msg.what = static_cast<SceneWhat>(what);
		msg.round = r.U16();
		msg.phase = r.U16();
		const std::size_t count = r.U8();
		if (!r.Ok() || what > static_cast<std::uint8_t>(SceneWhat::kLost) || msg.scene == 0 || count > MAX_SCENE_CAST) {
			return std::nullopt;
		}
		for (std::size_t i = 0; i < count; ++i) {
			const auto key = ReadKey(r);
			if (key.id == 0) {
				return std::nullopt;
			}
			msg.cast.push_back(key);
		}
		return r.AtEnd() ? std::optional{ std::move(msg) } : std::nullopt;
	}

	enum class Guard : std::uint8_t
	{
		kGhost,         // Actor.SetGhost
		kInvulnerable,  // ActorBase.SetInvulnerable
		kEssential,     // ActorBase.SetEssential
	};
	inline constexpr std::uint8_t GUARDS = 3;

	// player: 0 from a game, and from the server when it is the session's word and nobody's news. The host's own number from its
	// game: how the NPC stands in the world it loaded, not what a script just did.
	struct NpcGuard
	{
		std::uint32_t player = 0;
		NpcKey        key;
		Guard         guard = Guard::kGhost;
		bool          on = false;
		bool operator==(const NpcGuard&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const NpcGuard& a_msg)
	{
		Writer w{ MessageType::kNpcGuard };
		w.U32(a_msg.player);
		WriteKey(w, a_msg.key);
		w.U8(static_cast<std::uint8_t>(a_msg.guard));
		w.U8(a_msg.on ? 1 : 0);
		return w.Data();
	}

	inline std::optional<NpcGuard> DecodeNpcGuard(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcGuard msg;
		msg.player = r.U32();
		msg.key = ReadKey(r);
		const auto guard = r.U8();
		const auto on = r.U8();
		msg.guard = static_cast<Guard>(guard);
		msg.on = on == 1;
		return r.AtEnd() && guard < GUARDS && on <= 1 && msg.key.id != 0 ? std::optional{ msg } : std::nullopt;
	}

	enum class UpWhat : std::uint8_t
	{
		kReads,  // of no NPC: a game reads these words; the server passes them on (its answer, before those up now)
		kUp,     // it is up, or its health while it is
		kDown,   // it fell, or lies again
		kTaken,  // server -> the game that said it is up: another player's is up already
		kLives,  // server -> the game that said it is up: it lives in another game, so the sender's is theirs alone
	};
	enum class UpEnd : std::uint8_t
	{
		kFell,  // its time ran out or it was killed
		kLeft,  // its caster left, or their world went (a load)
		kLast = kLeft,
	};

	// player: 0 from a game; the server names whose it is. share: of its most health, more than 0 while it is up. end: of kDown.
	struct NpcUp
	{
		std::uint32_t player = 0;
		NpcKey        key;
		UpWhat        what = UpWhat::kReads;
		float         share = 1;
		UpEnd         end = UpEnd::kFell;
		std::uint32_t life = 0;  // of kUp, a levelled NPC's: the life whose body it is (Roll::life) (protocol 50)
		bool operator==(const NpcUp&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const NpcUp& a_msg)
	{
		Writer w{ MessageType::kNpcUp };
		w.U32(a_msg.player);
		WriteKey(w, a_msg.key);
		w.U8(static_cast<std::uint8_t>(a_msg.what));
		w.F32(a_msg.share);
		w.U8(static_cast<std::uint8_t>(a_msg.end));
		w.U32(a_msg.life);
		return w.Data();
	}

	inline std::optional<NpcUp> DecodeNpcUp(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcUp msg;
		msg.player = r.U32();
		msg.key = ReadKey(r);
		const auto what = r.U8();
		msg.share = r.F32();
		const auto end = r.U8();
		msg.life = r.U32();
		if (!r.AtEnd() || what > static_cast<std::uint8_t>(UpWhat::kLives) || end > static_cast<std::uint8_t>(UpEnd::kLast) || !(msg.share > 0.0f && msg.share <= 1.0f)) {
			return std::nullopt;
		}
		msg.what = static_cast<UpWhat>(what);
		msg.end = static_cast<UpEnd>(end);
		return (msg.key.id == 0) == (msg.what == UpWhat::kReads) ? std::optional{ msg } : std::nullopt;
	}

	// runner: 0 from a game; the server names the game that said it (0 to a joiner: the session's word). last: the word of
	// the game that ran the NPC until a moment ago, set by the server.
	struct NpcMinds
	{
		std::uint32_t        runner = 0;
		bool                 last = false;
		std::vector<NpcMind> npcs;
		bool operator==(const NpcMinds&) const = default;
	};

	[[nodiscard]] inline bool MindEffectHolds(const MindEffect& a_effect)
	{
		return a_effect.base != 0 && IsEffectAmount(a_effect.magnitude) && a_effect.area <= MAX_EFFECT_AREA && a_effect.type <= MAX_SPELL_TYPE &&
		       a_effect.casting <= MAX_CASTING_TYPE && a_effect.castingSource <= MAX_CASTING_SOURCE && std::isfinite(a_effect.seconds) && std::isfinite(a_effect.left) &&
		       a_effect.seconds > 0.0f && a_effect.seconds <= static_cast<float>(MAX_EFFECT_SECONDS) && a_effect.left >= 0.0f && a_effect.left <= a_effect.seconds;
	}

	inline std::vector<std::uint8_t> Encode(const NpcMinds& a_msg)
	{
		Writer     w{ MessageType::kNpcMinds };
		const auto count = (std::min)(a_msg.npcs.size(), MAX_MIND_NPCS);
		w.U32(a_msg.runner);
		w.U8(a_msg.last ? 1 : 0);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& npc = a_msg.npcs[i];
			const auto  effects = (std::min)(npc.effects.size(), MAX_MINDS);
			WriteKey(w, npc.key);
			w.U8(static_cast<std::uint8_t>((npc.lacks ? 1 : 0) | (npc.leftOut ? 2 : 0)));
			w.U8(static_cast<std::uint8_t>(effects));
			for (std::size_t j = 0; j < effects; ++j) {
				const auto& effect = npc.effects[j];
				w.U32(effect.item);
				w.U8(effect.index);
				w.U32(effect.base);
				w.F32(effect.magnitude);
				w.U32(effect.area);
				w.U8(effect.type);
				w.U8(effect.casting);
				w.U8(effect.castingSource);
				w.F32(effect.seconds);
				w.F32(effect.left);
				w.U32(effect.caster);
			}
		}
		return w.Data();
	}

	// None for more than MAX_MIND_NPCS or MAX_MINDS, no NPC, or an effect that does not hold (MindEffectHolds).
	inline std::optional<NpcMinds> DecodeNpcMinds(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		NpcMinds msg;
		msg.runner = r.U32();
		const auto last = r.U8();
		const auto count = r.U8();
		if (!r.Ok() || last > 1 || count > MAX_MIND_NPCS) {
			return std::nullopt;
		}
		msg.last = last != 0;
		msg.npcs.reserve(count);
		for (std::uint8_t i = 0; i < count; ++i) {
			NpcMind npc;
			npc.key = ReadKey(r);
			const auto flags = r.U8();
			const auto effects = r.U8();
			if (!r.Ok() || npc.key.id == 0 || flags > 3 || effects > MAX_MINDS) {
				return std::nullopt;
			}
			npc.lacks = (flags & 1) != 0;
			npc.leftOut = (flags & 2) != 0;
			npc.effects.reserve(effects);
			for (std::uint8_t j = 0; j < effects; ++j) {
				MindEffect effect;
				effect.item = r.U32();
				effect.index = r.U8();
				effect.base = r.U32();
				effect.magnitude = r.F32();
				effect.area = r.U32();
				effect.type = r.U8();
				effect.casting = r.U8();
				effect.castingSource = r.U8();
				effect.seconds = r.F32();
				effect.left = r.F32();
				effect.caster = r.U32();
				if (!r.Ok() || !MindEffectHolds(effect)) {
					return std::nullopt;
				}
				npc.effects.push_back(effect);
			}
			msg.npcs.push_back(std::move(npc));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t MIND_EFFECT_BYTES = 4 + 1 + 4 + 4 + 4 + 1 + 1 + 1 + 4 + 4 + 4;
	inline constexpr std::size_t MAX_NPC_MINDS_SIZE = 1 + 4 + 1 + 1 + MAX_MIND_NPCS * (8 + 1 + 1 + MAX_MINDS * MIND_EFFECT_BYTES);
	static_assert(MAX_NPC_MINDS_SIZE <= 1200, "a message of minds stays one datagram");

	// a_npcs in as many messages as they take.
	[[nodiscard]] inline std::vector<std::vector<std::uint8_t>> MindMessages(const std::vector<NpcMind>& a_npcs, std::uint32_t a_runner = 0, bool a_last = false)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_npcs.size(); at += MAX_MIND_NPCS) {
			NpcMinds   msg{ .runner = a_runner, .last = a_last };
			const auto end = (std::min)(a_npcs.size(), at + MAX_MIND_NPCS);
			msg.npcs.assign(a_npcs.begin() + static_cast<std::ptrdiff_t>(at), a_npcs.begin() + static_cast<std::ptrdiff_t>(end));
			out.push_back(Encode(msg));
		}
		return out;
	}

	// ---- dragon attacks (protocol 49) ----
	// docs/DESIGN.md, "Dragon attacks"; the rules are src/game/DragonRules.h and common/DragonBook.h.

	inline constexpr std::size_t MAX_DRAGON_ATTACKS = 16;  // in a message; a session's past it wait for the next joiner's
	inline constexpr std::size_t MAX_DRAGONS_UP = 32;
	inline constexpr float       MAX_DRAGON_WAIT = 60.0f;  // days: the game's own is at most 6; a mod's longer

	// player: whose game started it (the server names them). quest: the quest that did (0: one the reader's game lacks);
	// key: its dragon; world, x, y: where it began.
	struct DragonAttack
	{
		std::uint32_t player = 0;
		std::uint32_t quest = 0;
		NpcKey        key;
		std::uint32_t world = 0;
		float         x = 0.0f;
		float         y = 0.0f;
		bool          over = false;
		bool operator==(const DragonAttack&) const = default;
	};
	struct DragonAttacks
	{
		std::vector<DragonAttack> attacks;
		bool operator==(const DragonAttacks&) const = default;
	};
	inline constexpr std::size_t DRAGON_ATTACK_BYTES = 4 + 4 + 8 + 4 + 4 + 4 + 1;
	static_assert(2 + MAX_DRAGON_ATTACKS * DRAGON_ATTACK_BYTES <= 1200, "a message of attacks stays one datagram");

	inline std::vector<std::uint8_t> Encode(const DragonAttacks& a_msg)
	{
		Writer     w{ MessageType::kDragonAttacks };
		const auto count = (std::min)(a_msg.attacks.size(), MAX_DRAGON_ATTACKS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& attack = a_msg.attacks[i];
			w.U32(attack.player);
			w.U32(attack.quest);
			WriteKey(w, attack.key);
			w.U32(attack.world);
			w.F32(attack.x);
			w.F32(attack.y);
			w.U8(attack.over ? 1 : 0);
		}
		return w.Data();
	}

	inline std::optional<DragonAttacks> DecodeDragonAttacks(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_DRAGON_ATTACKS) {
			return std::nullopt;
		}
		DragonAttacks msg;
		for (std::uint8_t i = 0; i < count; ++i) {
			DragonAttack attack;
			attack.player = r.U32();
			attack.quest = r.U32();
			attack.key = ReadKey(r);
			attack.world = r.U32();
			attack.x = r.F32();
			attack.y = r.F32();
			const auto over = r.U8();
			if (!r.Ok() || attack.key.id == 0 || over > 1 || !InWorld(attack.x) || !InWorld(attack.y)) {
				return std::nullopt;
			}
			attack.over = over != 0;
			msg.attacks.push_back(attack);
		}
		return r.AtEnd() ? std::optional{ msg } : std::nullopt;
	}

	// quest, key: the reader's own attack; by: whose stands there.
	struct DragonStandDown
	{
		std::uint32_t by = 0;
		std::uint32_t quest = 0;
		NpcKey        key;
		bool operator==(const DragonStandDown&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const DragonStandDown& a_msg)
	{
		Writer w{ MessageType::kDragonStandDown };
		w.U32(a_msg.by);
		w.U32(a_msg.quest);
		WriteKey(w, a_msg.key);
		return w.Data();
	}

	inline std::optional<DragonStandDown> DecodeDragonStandDown(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		DragonStandDown msg;
		msg.by = r.U32();
		msg.quest = r.U32();
		msg.key = ReadKey(r);
		return r.AtEnd() && msg.key.id != 0 ? std::optional{ msg } : std::nullopt;
	}

	struct DragonWait
	{
		std::uint32_t player = 0;
		float         days = 0.0f;
		bool operator==(const DragonWait&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const DragonWait& a_msg)
	{
		Writer w{ MessageType::kDragonWait };
		w.U32(a_msg.player);
		w.F32(a_msg.days);
		return w.Data();
	}

	inline std::optional<DragonWait> DecodeDragonWait(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		DragonWait msg;
		msg.player = r.U32();
		msg.days = r.F32();
		return r.AtEnd() && msg.days > 0.0f && msg.days <= MAX_DRAGON_WAIT ? std::optional{ msg } : std::nullopt;
	}

	// mayFly: its runner's game lets it fly (a quest can keep one on the ground through a fight). held: a quest there holds it
	// again (a trap). raised: said by a game that does not run it, whose mound lets it out.
	struct DragonUp
	{
		NpcKey key;
		bool   mayFly = true;
		bool   held = false;
		bool   raised = false;
		bool operator==(const DragonUp&) const = default;
	};
	struct DragonsUp
	{
		std::uint32_t         runner = 0;
		std::vector<DragonUp> dragons;
		bool operator==(const DragonsUp&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const DragonsUp& a_msg)
	{
		Writer     w{ MessageType::kDragonsUp };
		const auto count = (std::min)(a_msg.dragons.size(), MAX_DRAGONS_UP);
		w.U32(a_msg.runner);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			WriteKey(w, a_msg.dragons[i].key);
			const auto& up = a_msg.dragons[i];
			w.U8(static_cast<std::uint8_t>((up.mayFly ? 1 : 0) | (up.held ? 2 : 0) | (up.raised ? 4 : 0)));
		}
		return w.Data();
	}

	inline std::optional<DragonsUp> DecodeDragonsUp(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		DragonsUp msg;
		msg.runner = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_DRAGONS_UP) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count; ++i) {
			DragonUp   up{ .key = ReadKey(r) };
			const auto flags = r.U8();
			if (!r.Ok() || up.key.id == 0 || flags > 7 || (flags & 6) == 6) {
				return std::nullopt;
			}
			up.mayFly = (flags & 1) != 0;
			up.held = (flags & 2) != 0;
			up.raised = (flags & 4) != 0;
			msg.dragons.push_back(up);
		}
		return r.AtEnd() ? std::optional{ msg } : std::nullopt;
	}

	// ---- trigger areas ---------------------------------------------------------------

	// The trigger areas the group has set off (common/TriggerBook.h), in the session's numbering, a batch at a time: the server's
	// (kTriggersDone), and the host's own from before the session (kHostTriggers).
	struct TriggersDone
	{
		std::vector<std::uint32_t> refs;

		bool operator==(const TriggersDone&) const = default;
	};
	inline constexpr std::size_t MAX_TRIGGER_BATCH = 250;
	inline constexpr std::size_t MAX_TRIGGERS = 8192;  // the most a session keeps

	// A count (1 to MAX_TRIGGER_BATCH), then each reference. None for no reference, one of 0, or a byte too many.
	inline std::vector<std::uint8_t> Encode(const TriggersDone& a_msg, MessageType a_type = MessageType::kTriggersDone)
	{
		Writer     w{ a_type };
		const auto count = (std::min)(a_msg.refs.size(), MAX_TRIGGER_BATCH);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.refs[i]);
		}
		return w.Data();
	}

	inline std::optional<TriggersDone> DecodeTriggersDone(std::span<const std::uint8_t> a_data)
	{
		if (const auto type = PeekType(a_data); type != MessageType::kTriggersDone && type != MessageType::kHostTriggers) {
			return std::nullopt;
		}
		Reader r{ a_data };
		r.U8();
		const auto count = r.U8();
		if (!r.Ok() || count == 0 || count > MAX_TRIGGER_BATCH) {
			return std::nullopt;
		}
		TriggersDone msg;
		for (std::uint8_t i = 0; i < count; ++i) {
			msg.refs.push_back(r.U32());
			if (!r.Ok() || msg.refs.back() == 0) {
				return std::nullopt;
			}
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	// a_refs in batches, each encoded; none for none.
	inline std::vector<std::vector<std::uint8_t>> TriggerBatches(std::span<const std::uint32_t> a_refs, MessageType a_type = MessageType::kTriggersDone)
	{
		std::vector<std::vector<std::uint8_t>> out;
		for (std::size_t at = 0; at < a_refs.size(); at += MAX_TRIGGER_BATCH) {
			const auto part = a_refs.subspan(at, (std::min)(MAX_TRIGGER_BATCH, a_refs.size() - at));
			out.push_back(Encode(TriggersDone{ .refs = { part.begin(), part.end() } }, a_type));
		}
		return out;
	}

	// ---- sleep and wait together (protocol 49; docs/DESIGN.md, "Sleep and wait together") --------------------------

	inline constexpr std::uint8_t MAX_REST_HOURS = 24;  // the most the game's own Sleep/Wait menu lets pass at once

	// A player would sleep or wait `hours` hours. Whose ask it is the server knows by the connection.
	struct RestAsk
	{
		std::uint8_t hours = 0;  // 1 to MAX_REST_HOURS
		bool operator==(const RestAsk&) const = default;
	};

	// What a player says to an ask, and what an ask's entry for that player says.
	enum class RestWord : std::uint8_t
	{
		kNone = 0,     // not answered yet (never sent by a game)
		kNo = 1,       // refused; from the asker: given up
		kYes = 2,      // the hours may pass
		kYesRest = 3,  // the same, and this player sleeps or waits too (the asker's own entry always says so)
	};
	inline constexpr std::uint8_t REST_WORDS = 4;

	struct RestAnswer
	{
		std::uint32_t ask = 0;  // the ask's number: an answer that comes late never answers the next one
		RestWord      word = RestWord::kNone;
		bool operator==(const RestAnswer&) const = default;
	};

	// What keeps a player from agreed hours passing now. The hours begin only while everyone's is kFree.
	enum class RestBlock : std::uint8_t
	{
		kFree = 0,
		kFight = 1,
		kTalk = 2,
		kMenu = 3,     // a menu that pauses, or a scene that took the controls
		kLoading = 4,  // a loading screen, or no world at all
		kDown = 5,     // brought down, or dead (the server knows a down by itself: kDowned)
		kUnknown = 6,  // that game has not said (never sent by a game)
	};
	inline constexpr std::uint8_t REST_BLOCKS = 7;

	struct RestSelf
	{
		RestBlock block = RestBlock::kFree;
		bool operator==(const RestSelf&) const = default;
	};

	struct RestDo
	{
		enum What : std::uint8_t
		{
			kBegun = 0,   // our player's Sleep/Wait menu is up, by the ask everyone agreed to
			kDone = 1,    // it shut: `hours` passed there (0: cancelled)
			kPassed = 2,  // the clock's owner: the session's clock has moved by the hours of kRestState's kPassed
		};
		static constexpr std::uint8_t WHAT_MAX = kPassed;

		std::uint32_t ask = 0;
		std::uint8_t  what = kBegun;
		float         hours = 0.0f;  // kDone only; the server takes no more than the hours agreed
		bool operator==(const RestDo&) const = default;
	};

	// The ask as it stands.
	struct RestState
	{
		enum Phase : std::uint8_t
		{
			kAsking = 0,   // not everyone has agreed, or someone who has is not free yet
			kOpen = 1,     // everyone agreed and is free: who rests may begin
			kResting = 2,  // someone sleeps or waits
			kPassed = 3,   // over: `passed` hours went by, `by` moves the session's clock (its owner)
			kEnded = 4,    // over, and no hours passed: `end` says why
		};
		static constexpr std::uint8_t PHASE_MAX = kEnded;

		enum End : std::uint8_t
		{
			kNotEnded = 0,
			kRefused = 1,   // `by` said no
			kNoAnswer = 2,  // not everyone agreed (or was free) in time
			kGivenUp = 3,   // by the asker
			kLeft = 4,      // the asker left the session
			kUnused = 5,    // everyone agreed, and nobody slept or waited
			kTooSoon = 6,   // to the asker alone: this ask was not taken (ask 0); again in `seconds`
		};
		static constexpr std::uint8_t END_MAX = kTooSoon;

		struct Entry
		{
			std::uint32_t player = 0;
			RestWord      word = RestWord::kNone;
			RestBlock     block = RestBlock::kFree;
			bool operator==(const Entry&) const = default;
		};

		std::uint32_t      ask = 0;
		std::uint32_t      asker = 0;
		std::uint8_t       hours = 0;
		std::uint8_t       phase = kAsking;
		std::uint8_t       end = kNotEnded;
		std::uint32_t      by = 0;
		float              passed = 0.0f;   // kPassed only: above 0, at most `hours`
		std::uint16_t      seconds = 0;     // what is left of the ask's time
		std::vector<Entry> players;         // everyone in the session, the asker too; at most MAX_PLAYERS
		bool operator==(const RestState&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const RestAsk& a_msg)
	{
		Writer w{ MessageType::kRestAsk };
		w.U8(a_msg.hours);
		return w.Data();
	}

	// None for no hours or more than the game lets pass at once.
	inline std::optional<RestAsk> DecodeRestAsk(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const RestAsk msg{ r.U8() };
		if (!r.AtEnd() || msg.hours == 0 || msg.hours > MAX_REST_HOURS) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const RestAnswer& a_msg)
	{
		Writer w{ MessageType::kRestAnswer };
		w.U32(a_msg.ask);
		w.U8(static_cast<std::uint8_t>(a_msg.word));
		return w.Data();
	}

	// None for an answer to no ask, or one that says nothing.
	inline std::optional<RestAnswer> DecodeRestAnswer(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RestAnswer msg;
		msg.ask = r.U32();
		const auto word = r.U8();
		if (!r.AtEnd() || msg.ask == 0 || word == 0 || word >= REST_WORDS) {
			return std::nullopt;
		}
		msg.word = static_cast<RestWord>(word);
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const RestSelf& a_msg)
	{
		Writer w{ MessageType::kRestSelf };
		w.U8(static_cast<std::uint8_t>(a_msg.block));
		return w.Data();
	}

	// None for a block no game says (kUnknown is the server's).
	inline std::optional<RestSelf> DecodeRestSelf(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto block = r.U8();
		if (!r.AtEnd() || block >= static_cast<std::uint8_t>(RestBlock::kUnknown)) {
			return std::nullopt;
		}
		return RestSelf{ static_cast<RestBlock>(block) };
	}

	inline std::vector<std::uint8_t> Encode(const RestDo& a_msg)
	{
		Writer w{ MessageType::kRestDo };
		w.U32(a_msg.ask);
		w.U8(a_msg.what);
		w.F32(a_msg.hours);
		return w.Data();
	}

	// None for no ask, an unknown word, hours that are no number or below 0, or hours with anything but kDone. Hours past
	// the ones agreed are read: the server takes the agreed ones of them (a wait's clock runs on a little).
	inline std::optional<RestDo> DecodeRestDo(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RestDo msg;
		msg.ask = r.U32();
		msg.what = r.U8();
		msg.hours = (std::min)(r.F32(), static_cast<float>(MAX_REST_HOURS));
		if (!r.AtEnd() || msg.ask == 0 || msg.what > RestDo::WHAT_MAX || !std::isfinite(msg.hours) || msg.hours < 0.0f || (msg.what != RestDo::kDone && msg.hours != 0.0f)) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const RestState& a_msg)
	{
		Writer w{ MessageType::kRestState };
		w.U32(a_msg.ask);
		w.U32(a_msg.asker);
		w.U8(a_msg.hours);
		w.U8(a_msg.phase);
		w.U8(a_msg.end);
		w.U32(a_msg.by);
		w.F32(a_msg.passed);
		w.U16(a_msg.seconds);
		const auto count = (std::min)(a_msg.players.size(), MAX_PLAYERS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			w.U32(a_msg.players[i].player);
			w.U8(static_cast<std::uint8_t>(a_msg.players[i].word));
			w.U8(static_cast<std::uint8_t>(a_msg.players[i].block));
		}
		return w.Data();
	}

	// None for a state that does not hold: no ask (but kTooSoon's), no asker, hours out of range, an end without its phase,
	// passed hours without theirs or past the ones agreed: a changed server can move no game's clock by more than was asked.
	inline std::optional<RestState> DecodeRestState(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RestState msg;
		msg.ask = r.U32();
		msg.asker = r.U32();
		msg.hours = r.U8();
		msg.phase = r.U8();
		msg.end = r.U8();
		msg.by = r.U32();
		msg.passed = r.F32();
		msg.seconds = r.U16();
		const auto count = r.U8();
		if (!r.Ok() || count > MAX_PLAYERS) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < count; ++i) {
			RestState::Entry entry;
			entry.player = r.U32();
			const auto word = r.U8();
			const auto block = r.U8();
			if (!r.Ok() || entry.player == 0 || word >= REST_WORDS || block >= REST_BLOCKS) {
				return std::nullopt;
			}
			entry.word = static_cast<RestWord>(word);
			entry.block = static_cast<RestBlock>(block);
			msg.players.push_back(entry);
		}
		if (!r.AtEnd() || msg.asker == 0 || msg.hours == 0 || msg.hours > MAX_REST_HOURS || msg.phase > RestState::PHASE_MAX || msg.end > RestState::END_MAX ||
			(msg.phase == RestState::kEnded) != (msg.end != RestState::kNotEnded) || (msg.ask == 0) != (msg.end == RestState::kTooSoon)) {
			return std::nullopt;
		}
		if (msg.phase == RestState::kPassed ? !(msg.passed > 0.0f && msg.passed <= static_cast<float>(msg.hours) && msg.by != 0) : msg.passed != 0.0f) {
			return std::nullopt;
		}
		return msg;
	}

	inline constexpr std::size_t MAX_REST_STATE_SIZE = 1 + 4 + 4 + 1 + 1 + 1 + 4 + 4 + 2 + 1 + MAX_PLAYERS * (4 + 1 + 1);

	// ---- load orders ---------------------------------------------------------------

	// In a hello's load order, between the full plugins and the light ones (.esl files, and plugins flagged light).
	// The two kinds are numbered apart: a full plugin's form IDs start with its place among the full ones (09000004),
	// a light one's with FE and its place among the light ones.
	inline constexpr std::string_view LIGHT_PLUGINS = "--light--";

	[[nodiscard]] inline bool SamePluginName(std::string_view a_a, std::string_view a_b)
	{
		return std::ranges::equal(a_a, a_b, [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
	}

	// A plugin's name as SamePluginName compares it, for looking names up rather than searching a list for them.
	[[nodiscard]] inline std::string LowerPluginName(std::string_view a_name)
	{
		std::string out(a_name);
		for (auto& c : out) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		return out;
	}

	// A game's load order as its hello carries it: the full plugins, LIGHT_PLUGINS, the light ones.
	[[nodiscard]] inline std::vector<std::string> ComparedLoadOrder(std::vector<std::string> a_full, const std::vector<std::string>& a_light)
	{
		auto out = std::move(a_full);
		out.emplace_back(LIGHT_PLUGINS);
		out.insert(out.end(), a_light.begin(), a_light.end());
		return out;
	}

	// FNV-1a over a load order (ComparedLoadOrder), names in any case: the hello's content hash. Players whose hashes
	// match play together without the lists being compared.
	[[nodiscard]] inline std::uint32_t LoadOrderHash(const std::vector<std::string>& a_plugins)
	{
		std::uint32_t hash = 2166136261u;
		for (const auto& name : a_plugins) {
			for (const char c : name) {
				hash ^= static_cast<std::uint8_t>(std::tolower(static_cast<unsigned char>(c)));
				hash *= 16777619u;
			}
			hash ^= '|';
			hash *= 16777619u;
		}
		return hash;
	}

	// ---- a new game together (docs/DESIGN.md, "Start new with friends"; common/RoomBook.h) ----------------------------

	// The most players a waiting room lists (the server takes at most MAX_PLAYERS; room to spare should interest management raise it).
	inline constexpr std::size_t MAX_ROOM_MEMBERS = 64;

	// A game's word on the waiting room (kRoomWord): the host's game opens it (or closes it); every game says whether its
	// player is ready. The server takes open only from the host.
	struct RoomWord
	{
		bool open = false;
		bool ready = false;
		bool operator==(const RoomWord&) const = default;
	};

	struct RoomMember
	{
		std::uint32_t playerId = 0;
		bool          ready = false;
		bool          host = false;
		std::string   name;
		bool operator==(const RoomMember&) const = default;
	};

	// The waiting room as the server keeps it (kRoom): to everyone at each change, and to a joiner.
	struct Room
	{
		bool                    open = false;
		bool                    started = false;
		std::uint32_t           run = 0;  // the started run's number (0: none)
		std::vector<RoomMember> members;
		bool operator==(const Room&) const = default;
	};

	// Start the new game (kRoomStart): from the host's game with run 0; from the server with the run's number.
	struct RoomStart
	{
		std::uint32_t run = 0;
		bool operator==(const RoomStart&) const = default;
	};

	// A game apart from the session's world (kApart; common/ApartRules.h): its player plays their own opening. From a game:
	// playerId 0, on or off, and turn, its own count of such words. From the server: the player named, the same turn back.
	struct Apart
	{
		std::uint32_t playerId = 0;
		bool          on = false;
		std::uint32_t turn = 0;
		bool operator==(const Apart&) const = default;
	};

	// What a player in their own opening is like, for the figure others in theirs show of them (kOpening): one whole message
	// of those a player's stand-in is made of (OpeningCarries), and how the player goes about just then. From a game:
	// playerId 0; from the server: the player named.
	struct OpeningPart
	{
		enum Place : std::uint8_t
		{
			kOnFoot = 0,
			kRiding = 1,  // on the cart; one this version doesn't know passes, and is shown nowhere
			kMaking = 2,  // on foot, as the rest: their character is being made
			kKeep = 3,    // in Helgen Keep
			kCave = 4,    // in the cave under it
			kOutside = 5,  // out of it again, until the opening is over
		};
		std::uint32_t             playerId = 0;
		std::uint8_t              place = kOnFoot;
		std::vector<std::uint8_t> said;
		bool operator==(const OpeningPart&) const = default;
	};

	inline std::vector<std::uint8_t> Encode(const RoomWord& a_msg)
	{
		Writer w{ MessageType::kRoomWord };
		w.U8(static_cast<std::uint8_t>((a_msg.open ? 1 : 0) | (a_msg.ready ? 2 : 0)));
		return w.Data();
	}

	inline std::optional<RoomWord> DecodeRoomWord(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		const auto bits = r.U8();
		if (!r.AtEnd() || (bits & ~3) != 0) {
			return std::nullopt;
		}
		return RoomWord{ (bits & 1) != 0, (bits & 2) != 0 };
	}

	inline std::vector<std::uint8_t> Encode(const Room& a_msg)
	{
		Writer w{ MessageType::kRoom };
		w.U8(static_cast<std::uint8_t>((a_msg.open ? 1 : 0) | (a_msg.started ? 2 : 0)));
		w.U32(a_msg.run);
		const auto count = (std::min)(a_msg.members.size(), MAX_ROOM_MEMBERS);
		w.U8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i) {
			const auto& member = a_msg.members[i];
			w.U32(member.playerId);
			w.U8(static_cast<std::uint8_t>((member.ready ? 1 : 0) | (member.host ? 2 : 0)));
			w.Str(member.name, MAX_NAME_LENGTH);
		}
		return w.Data();
	}

	inline std::optional<Room> DecodeRoom(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Room       msg;
		const auto bits = r.U8();
		msg.open = (bits & 1) != 0;
		msg.started = (bits & 2) != 0;
		msg.run = r.U32();
		const auto count = r.U8();
		if (!r.Ok() || (bits & ~3) != 0 || count > MAX_ROOM_MEMBERS) {
			return std::nullopt;
		}
		for (std::size_t i = 0; i < count && r.Ok(); ++i) {
			RoomMember member;
			member.playerId = r.U32();
			const auto flags = r.U8();
			member.ready = (flags & 1) != 0;
			member.host = (flags & 2) != 0;
			member.name = r.Str(MAX_NAME_LENGTH);
			if ((flags & ~3) != 0 || member.playerId == 0) {
				return std::nullopt;
			}
			msg.members.push_back(std::move(member));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const RoomStart& a_msg)
	{
		Writer w{ MessageType::kRoomStart };
		w.U32(a_msg.run);
		return w.Data();
	}

	inline std::optional<RoomStart> DecodeRoomStart(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		RoomStart msg{ r.U32() };
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const Apart& a_msg)
	{
		Writer w{ MessageType::kApart };
		w.U32(a_msg.playerId);
		w.U8(a_msg.on ? 1 : 0);
		w.U32(a_msg.turn);
		return w.Data();
	}

	inline std::optional<Apart> DecodeApart(std::span<const std::uint8_t> a_data)
	{
		Reader r{ a_data };
		r.U8();
		Apart      msg{ .playerId = r.U32() };
		const auto on = r.U8();
		msg.on = on == 1;
		msg.turn = r.U32();
		if (!r.AtEnd() || on > 1) {
			return std::nullopt;
		}
		return msg;
	}

	inline std::vector<std::uint8_t> Encode(const OpeningPart& a_msg)
	{
		Writer w{ MessageType::kOpening };
		w.U32(a_msg.playerId);
		w.U8(a_msg.place);
		w.Bytes(a_msg.said);
		return w.Data();
	}

	// Whether a_said is one of the messages an OpeningPart takes, whole: a player's place, looks, face, actions, or a part of
	// what mods add to their looks. Nothing of the world is among them: no NPC, quest, door, item or hit.
	inline bool OpeningCarries(std::span<const std::uint8_t> a_said)
	{
		const auto type = PeekType(a_said);
		if (!type) {
			return false;
		}
		switch (*type) {
		case MessageType::kPlayerState:
			return DecodePlayerState(a_said).has_value();
		case MessageType::kPlayerLooks:
			return DecodePlayerLooks(a_said).has_value();
		case MessageType::kPlayerFace:
			return DecodePlayerFace(a_said).has_value();
		case MessageType::kPlayerActions:
			return DecodePlayerActions(a_said).has_value();
		case MessageType::kModLook:
			return DecodeModLookPart(a_said).has_value();
		default:
			return false;
		}
	}

	inline std::optional<OpeningPart> DecodeOpeningPart(std::span<const std::uint8_t> a_data)
	{
		constexpr std::size_t HEAD = 1 + 4 + 1;
		Reader                r{ a_data };
		r.U8();
		OpeningPart msg{ .playerId = r.U32() };
		msg.place = r.U8();
		if (!r.Ok() || !OpeningCarries(a_data.subspan(HEAD))) {
			return std::nullopt;
		}
		msg.said = r.Bytes(a_data.size() - HEAD);
		return msg;
	}
}
