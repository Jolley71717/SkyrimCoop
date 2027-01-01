#pragma once

// SkyrimCoopBot's scenario: a timed list of what the fake friend does, from --script <file> and from the bot's flags
// (each flag is a line of it, at its time). The fast lane's scenarios start the bot with one or the other.
//
// A script is one action a line, '#' starts a comment:
//
//   <seconds> <verb> [args...]
//
// seconds is from the bot's first welcome (decimals allowed); "+S" is S after the line before. Lines run in time order,
// each once, and the bot prints "do <line>" as it runs one. With --live 1 it also takes lines from its standard input,
// "<verb> [args...]" with no time, each run as it comes (tools/fastlane/soak.ps1 drives its friends so).
// Verbs (form ids in hex, in the session's numbering: the
// host's load order, which is the bot's own as it brings no plugins):
//
//   at X Y Z [HEADING]     stand there now (a fake player is put, never walked), facing HEADING degrees
//   goto X Y Z             walk straight there at the speed, then stand
//   path X Y Z X Y Z ...   walk through the points in turn, then stand
//   loop X Y Z X Y Z ...   walk through the points round and round
//   circle RADIUS          walk a circle from where it stands (what the bot does at its start, about --x --y --z)
//   stand                  stop where it is
//   speed N                units a second (the game walks below 200 and runs above; RUN_SPEED is a run)
//   race HEX               it is of that race from now on (a vampire's, a werewolf's), and says so as a game does: its
//                          looks, and a plain face for that race (its preset's head parts, no tints, a body of A7867A)
//   mirror                 with --mirror: looks from now on as the player it mirrors does now
//   wear HEX|-SLOT... | none | theirs     its clothes from now on are those items (its looks said again)
//   hold RIGHT [LEFT]      what its hands hold from now on (a weapon, a spell; 0: a fist); its looks said again
//   sneak on|off           sneaking          (PlayerState kSneaking)
//   sprint on|off          sprinting         (kSprinting)
//   draw on|off            weapon drawn      (kWeaponDrawn)
//   jump [HEIGHT]          one jump: in the air (kJumping) along a fall's arc HEIGHT high (JUMP_HEIGHT)
//   jumpevery SECONDS      a jump every SECONDS (0: no more)
//   fall HEIGHT            in the air (kJumping) from HEIGHT above, falling (off a cliff, no jump first)
//   swim on|off|under      swimming (kSwimming); under: its head under water too (kUnderwater)
//   depth D                while swimming, its z is D below the bot's path (the water's surface, when the path is on it)
//   mount HEX [PLAYER]     rides that horse (Rides, the bot's own player; kMounted); PLAYER: one that player's game made
//   mount spawn            rides the last its game made (spawn), which goes along under it
//   horse ask PLAYER HEX   asks to borrow that player's horse (kHorseAsk); the answer and the book of whose each is are printed.
//                          Lent one, its game makes a mount of its own to ride: spawn the horse's base, then mount spawn
//   horse back             gives back what it borrowed: dismount and despawn come before
//   horse mine [anew]      its spawns are its player's own horses (kHorses), for others to borrow; one lent to somebody is
//                          let go of until it is back. anew: its game has just loaded a world
//   horse none             it has none
//   horse call             calls its lent horses back
//   dismount               gets off
//   hit HEX POINTS [power|sneak|bash|spell|killing|script|lifted ...]   hits that NPC (NpcHits): POINTS off its health in its
//                          runner's game; script: a kill no blow explains (a quest's), the bot's own only with killing;
//                          lifted: one whose script took the NPC's protection off first (kHitLifted)
//   hitplayer ID HEX ITEM MAGNITUDE [INDEX]       an NPC the bot runs (HEX: claim it first) puts effect INDEX of magic
//                                                 item ITEM on that player, at MAGNITUDE (PlayerHits)
//   healplayer ID ITEM MAGNITUDE [INDEX]          the bot's own spell ITEM helps that player: effect INDEX (PlayerHits, its
//                                                 attacker none); ID 0: the first other player in the session
//   cast HEX ITEM INDEX MAGNITUDE [met]           its player's spell on that NPC, which another game runs (NpcEffects):
//                                                 effect INDEX of magic item ITEM; met: its conditions were met in the bot's game
//   mind HEX|spawn none                           nothing is on that NPC's mind any more (NpcMinds), an NPC the bot runs, or
//                                                 ran until a moment ago; spawn: the last its game made
//   mind HEX|spawn ITEM INDEX BASE MAGNITUDE SECONDS LEFT   that effect (its magic effect BASE) holds on it, LEFT of SECONDS left
//   dragonattack HEX|spawn QUEST WORLD X Y  its game's QUEST sent the dragon HEX there (DragonAttacks)
//   dragonover HEX QUEST              and that is over
//   dragonwait DAYS                   the next dragon may come in its game in DAYS days (DragonWait)
//   dragonup HEX fly|ground|held|raised  the dragon HEX, which the bot runs (claim it first), is up and fights, or is held
//                                     again; or one it does not run is let out by a mound there (DragonsUp)
//   healsback SHARE                   from now on says of each heal another player puts on the bot that it restored SHARE of it
//                                     (HealsRestored: 0 to 1; 0: says nothing, as it begins)
//   clock WORLD WEATHER [HOUR]        says the session's clock from now on, as the clock's owner does: under WORLD's sky the
//                                     weather is WEATHER. A friend's weather magic asked of it is its sky until let go
//                                     (what the owner's game does: ClockRules::AskKeeper), printed each time
//   askweather WORLD WEATHER [held|once]   its own weather magic, asked of the clock's owner (WeatherAsk; held by default)
//   endweather                        its held weather magic ended
//   changed HEX on|off     that NPC, which the bot runs, is out of its world, something else in its place (NpcChanged)
//   scene HEX QUEST ROUND PHASE [NPC ...]   the scene HEX of that quest plays in its game, this far, with those of its cast
//                          there: said every 2 s as a game does, until said anew or over (Scene). The server's words are printed
//   sceneover HEX          it is over in its game
//   scenesilent HEX        it still plays, but its game says no more of it (a load, a freeze)
//   guard HEX ghost|invulnerable|essential on|off   a script in its game made that NPC so, or took it off (NpcGuard)
//   mark HEX 0..31|off     that NPC, one it keeps, is hidden by this value of its script's in its game (NpcGraph::mark)
//   raise HEX [SHARE]   its player's spell has that body up again, at SHARE of its health (1) (NpcUp); said again: its health.
//                          Its game runs it then: keep HEX BASE has it stand beside the bot
//   fell HEX               and it lies again
//   claim HEX [have|fight|follower|crime|scene|change]   asks to run that NPC (NpcClaims; fight by default: as a player fighting or talking)
//   keep HEX BASE          runs that NPC (claim it first), made of BASE, as its game does: it stands beside the bot, whole (its
//                          states and its health), until it died, was released or another player got it
//   ally HEX               that NPC goes with the bot's player, as a follower (kAllies, again every 5 s), until it was released
//   crime bounty|cleared|jailed FACTION [GOLD]   its player's trouble with the law, told to the others (kCrimeNews)
//   release HEX            lets go of it, for another game to run (a hand-over)
//   died HEX [PLAYER]      that NPC, which the bot runs (claim it first), died in its game, by the bot's hand or that player's
//                          (0: nobody's) (NpcDeaths); HEX spawn: the last NPC its game made (spawn)
//   layas HEX OTHER DX DY DZ   that NPC's body lies in its game as OTHER's last heard at rest, that far from it (Bodies)
//   follower HEX           that NPC is its player's follower (kFollowers: whose each is comes back, printed), run or not
//   dismiss HEX            and no longer
//   talk HEX               talks with that NPC (Talk on, again every 2 s)
//   untalk HEX             no longer (Talk off)
//   place CELL WORLD X Y Z stands in that cell, or outside in that worldspace (hex, the other 0), now: as after a journey
//   spawn BASE             its game makes an NPC of that base (a summon), which stands (or swims) beside the bot until despawn or the
//                          bot leaves; the other games show a copy
//   despawn                its spawns are gone from its world, those that died there too (ClaimWhy::kGone, each printed)
//   respawn BASE [silent]  its newest spawn is deleted and its game gives the id to a new NPC of BASE: said gone, then run
//                          again; silent: with no word of it, as for one it had only let go of
//   drop BASE COUNT [HEALTH ENCH CHARGE NAME]   drops that item where it stands, for the others to take: tempered to HEALTH
//                          (1.6), with that enchantment (hex) and charge, called NAME (one word).
//                          ENCH as EFFECT/SIZE/AREA/SECONDS, + before each further one: one the bot's player made
//   drop BASE COUNT EFFECT/SIZE/AREA/SECONDS[+...]   potions or poisons the bot's player brewed (BASE: the plugin's one brews start from)
//   give PLAYER BASE COUNT hands that item to one player: a drop where it stands with their name on it. What a player hands to the
//                          bot it takes by itself, as a game does
//   pickup REF BASE        took that loose thing out of its world (kPickups)
//   takedrops on|off       takes each item another player drops, and those they dropped since it joined that still lie there
//   helpall on|off         helps up each player that says it is down
//   door HEX open|close|lock|keylock|unlock   opened, closed, locked or unlocked that door (kRefState); keylock: with a lock
//                          that needs its key, as a quest does
//   castat PROJECTILE SPELL [DEGREES UP]   sends a spell's ball or bolt the way it faces, level unless said (kShots)
//   shoot PROJECTILE WEAPON AMMO [N [DEGREES UP]]   looses N arrows (1) the way it faces, 8.6 degrees up unless said (kShots)
//   swing                  swings its weapon (the graph event attackStart)
//   use HEX [ITEM:COUNT ...]   uses that mechanism (kActivate), lending those items as a player who holds them does
//   trigger HEX                walks into a trigger area (a use of kind trigger): the other games set it off
//   piece HEX on|off|EVENT CELL [quest|later|by:HEX]   says a use of its own enabled or disabled that wall or bridge, or played that
//                          animation on that pillar or gate (kUseEffects), which stands in CELL; quest: a quest holds it;
//                          later: no use did, the piece changed by itself since (kPieceChanges); by: it was that mechanism that was used
//   trap HEX BASE KIND PHASE   says what became of a trap or a claw door's puzzle (kTraps): KIND tripwire, hinge, rockfall,
//                          breakaway, bear, soulgem, ring or clawdoor; PHASE fired, disarmed or armed, and for a ring
//                          its position, 1 to 3
//   altar HEX ITEM:COUNT|-ITEM:COUNT[:own] ...   says its player laid those on that altar, or (-) took them off, as a game does
//                          after its player's use (kAltars), in the cell the bot is in. What is taken is the one the session has
//                          there; own: one of the bot's own that it does not count
//   altar HEX each [ITEM:COUNT]   says that thing, of whose item every world has its own (a cube's pedestal), is full now, of
//                          ITEM, or without one empty, as a game does a moment after its player's use of it
//   askaltars [N]          asks for all the session has on altars again, as a game does after a load: of a save from before its
//                          player's last N changes to altars since it last asked, else of one that holds them all. The first ask
//                          tells the bot which session it is in, so one goes before any with an N
//   rolllevel N [own]      its player is level N (kMyLevel), which the session's enemies are rolled at with the others'; own:
//                          its game can't roll the session's way
//   rolled HEX BASE PICK [LIFE]   its game rolled that levelled NPC, placed as BASE, as PICK (kRolls), in its life LIFE (0)
//   take HEX ITEM COUNT [FROM | of PLAYER]   takes COUNT of ITEM out of that container (kLoot); FROM: they were stolen from that
//                          NPC or faction; of PLAYER: it is the body of a spawn of that player's game
//   put HEX ITEM COUNT [FROM | of PLAYER]    puts them in
//   take|put HEX ITEM COUNT as MADE          ... a brew: ITEM the game's base potion or poison, MADE EFFECT/SIZE/AREA/SECONDS[+...]
//   take|put HEX ITEM COUNT as HEALTH ENCH|MADE CHARGE NAME [MADE]   ... one tempered (above 1), enchanted (0: not), named, and
//                          with that brewed poison on it
//   ready [off]            is ready in the waiting room of a new game together, each time one is open (RoomWord)
//   opening SECONDS        when that new game starts, it plays its own opening for SECONDS: apart from the world (Apart), then
//                          back in it where it stands (without one it goes on in the world, as a bot has no opening)
//   apart on|off           apart from the world now, or back
//   cart on|off            in its own opening, it rides the cart to Helgen, or is on foot (kOpening, said each second while apart)
//   cart making|keep|cave|out  ... or is there: makes its character, is in the keep, in the cave under it, outside again. From the keep on it is
//                          said twenty times a second and walks there as in the world; what it does and wears is said there too
//   room                   opens the waiting room (the server takes it only from the host: --host-identity, --identity)
//   start                  starts the new game once everyone in the room is ready (the host's)
//   sit HEX BASE           sits in that furniture (Sits, the bot's own player), of base record BASE, which is where the bot
//                          is: put it at the furniture's place first (at)
//   say HEX TEXT...        a line of the NPC the bot talks with (Line kRef; talk HEX first: the session passes no other's)
//                          (a comma is a blank in a script: --say keeps it)
//   chat TEXT...           types a line of the text chat (kChat), sent as it stands: one that breaks the rules is refused
//                          (a comma is a blank in a script: --chat keeps it)
//   house own HEX...       its player owns those houses (their locations: kHouses), or none: house own none
//   house rule session|everyone|chosen|owner [ID...]   who may use their chests (chosen: those players)
//   house needs HEX...|none   its game's quests need those containers in houses, whoever's they are
//   house claim HEX everyone|chosen|owner [HOUSE]   its player claims that container (in that house), as just now; everyone
//                          gives up one in no house. house claim none: gives up all. What is claimed and refused is printed
//   house chests HOUSE HEX...   the containers of a house its player owns (kHouseChests)
//   house at HEX|none      its takes and puts from now on say they are at a chest of that house, as a game does. What may be
//                          of the houses, and a move the session did not take, are printed; it owns none until it says so
//   ping [HEX]             points out where the bot is, or HEX there (kPing)
//   pingplayer ID          points out that player, where the bot is
//   pinganswer ID          says it is on its way to that player's last ping (kPingWord)
//   pingword WORD          of its last ping: enemy, going, look or gone, or a number (kPingWord)
//   waypoint [X Y Z]       puts its own map marker there (none given: where the bot is), in the worldspace it is in (kWaypoint)
//   nowaypoint             takes it off its map
//   failquest HEX          that quest failed in the bot's game (a quest's end, kFailed)
//   endquest HEX           that quest was completed in the bot's game (a quest's end, kCompleted)
//   queststage HEX STAGE   that quest's stage was set in the bot's game
//   questgift HEX STAGE ITEM [REF|alias [FROM]]   an object of that quest gave the bot's player that item as it set that stage
//                          (kQuestGifts), or, with REF, put that reference in its world (alias: it is a thing one of the
//                          quest's aliases holds); FROM: the object
//   queststart HEX [ALIAS=HEX ...]   that quest was started in the bot's game, those references in its aliases (kFriendRun)
//   questrun HEX [ALIAS=[L]HEX ...]   the bot is the host: that quest runs in its game, its aliases holding those references
//                          (L: a location) (kQuestRun)
//   questlooks HEX HEX     what that quest looks like in the bot's game (kQuestPlan)
//   side STORY a|b|none [was]   the side the bot's own world is on in that story with two (kOwnSides): sworn now, or (was) before
//                          it came (docs/DESIGN.md, "One side for the group"; 0 the civil war, 1 Dawnguard, 2 Thirsk)
//   siderows [STORY=KIND=STAGE=HEX ...]   the bot is the host: the marks of the stories with two sides (kSideRows; KIND: Protocol::SideMark::Kind);
//                          none: the rule is off
//   sideask STORY [crown]  the bot's player is about to choose there (crown: has the crown)
//   act EVENT [MAGNITUDE [DIRECTION]]        its graph takes EVENT, as a player's does (PlayerActions: staggerStart, recoilStart,
//                                            blockHitStart...); a stagger's size (0 to 2) and way (0 to 1 of a turn)
//   react HEX EVENT [MAGNITUDE [DIRECTION]]  its blow gave that NPC, which another game runs, a hit reaction (NpcReactions)
//   hover up|down          it rises or lands, as a vampire lord does (Hover)
//   npcrace HEX RACEHEX|0  a script in its game gave that NPC that race, or its own back (NpcRace)
//   killmove HEX IDLE EVENT [BY]   it begins that kill move on that NPC (Pairs: the idle's record and its graph event), where it
//                          stands; BY: an NPC the bot keeps begins it, not the bot's player
//   finish HEX             that kill move's end in its game: the killing blow of the NPC's whole health (NpcHits)
//   knock push|paralysis   it is knocked down where it is (Knocks, the bot's own player)
//   getup                  gets up: from the furniture it sits in (Sits), from its knock (Knocks), from both when it is in
//                          both; in neither it is refused, and the bot's exit code is 6 (Held)
//   down waiting|gettingup|up   it is downed and waits for help, gets up, is up (Downed); with everybody down it starts again where
//                          the server says (GroupDown), and is up; waiting spot X Y Z [shut]: its game knows that safe spot (on
//                          the inner side of something that shut)
//   help ID                helps that downed player up (HelpUp)
//   bring                  asks the others to come to where it stands (Bring); each one's answer is printed: "player ID answers
//                          bring NUMBER" (BringRules::Answer)
//   duel ask|yes|no ID     asks that player for a duel, or answers theirs; duel stop: takes it back, or ends it (kDuel)
//   rules on|off SECONDS DIFFICULTY|own [duels|norestart]   the host's rules (Rules: friendly fire, how long one who is down waits, the
//                          difficulty 0 to 5), as the host's game says them: the server takes them from its host alone
//                          (SkyrimCoopServer --host-identity HEX, the bot's --identity the same)
//   blows RIGHT LEFT       what its blows do with each hand (BlowDamage), as a game says it with friendly fire on
//   sneakself SKILL NOISE WEIGHT LIGHT [moving|running] [unseen]   how its character sneaks, as the game's detection
//                          reads it (SneakSelf); neither moving nor running: standing still, whatever its path; unseen: invisible
//   seen HEX ID LEVEL|off  that NPC, which the bot runs, has noticed that player so far (SneakSeen: -100 to 100, above 0
//                          noticed), said again every 2 s, as a game does, until off
//   allies on|off          its spawns follow it, as summons do (Allies, again every 5 s)
//   level N [opening]      its character is level N (PlayerStatus: catch-up XP; not said until then); opening: still in Helgen
//   earnxp XP              its use of combat skills earned that much skill XP (SkillShare: shared when the host shares it)
//   rest HOURS             asks to sleep or wait that many hours, 1 to 24 (RestAsk; docs/DESIGN.md, "Sleep and wait together")
//   restanswer yes|too|no  answers the ask that stands (RestAnswer; no from its asker gives it up)
//   restall yes|too|no|off   answers each ask of another's so as it comes
//   restself free|fight|talk|menu|loading|down   what keeps its player from now on, said with every ask (free by default)
//   restbegin              its Sleep/Wait menu is up (RestDo; once it heard "phase 1", as a game does)
//   restdone HOURS         ... and shut, that many hours passed there; as the clock's owner (clock) it moves its own clock by
//                          hours everyone agreed to, by itself
//   leave                  leaves the session (a goodbye, as a player quitting does)
//   lose                   ends its connection with no goodbye, as one that is lost; the server hears of it at once
//   rejoin                 joins again, with the same identity
//   quit                   ends the bot now (its exit code as at --seconds)
//
// No game or network dependency: tests/BotTests.cpp.

#include "MadeWords.h"
#include "Protocol.h"
#include "Replay.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace BotScript
{
	inline constexpr float RUN_SPEED = 370.0f;   // well past Gait's walk/run line (200)
	inline constexpr float JUMP_HEIGHT = 70.0f;  // about a standing jump's height in Skyrim's units

	struct Point
	{
		float x = 0, y = 0, z = 0;
		bool operator==(const Point&) const = default;
	};

	enum class Verb : std::uint8_t
	{
		kAt,
		kGoto,
		kPath,
		kLoop,
		kCircle,
		kStand,
		kSpeed,
		kFace,
		kRace,
		kMirror,
		kWear,
		kHold,
		kSneak,
		kSprint,
		kDraw,
		kJump,
		kJumpEvery,
		kFall,
		kSwim,
		kDepth,
		kMount,
		kDismount,
		kHorse,
		kHit,
		kHitPlayer,
		kHealPlayer,
		kCast,
		kMind,
		kDragonAttack,
		kDragonWait,
		kDragonUp,
		kHealsBack,
		kClock,
		kAskWeather,
		kEndWeather,
		kClaim,
		kRelease,
		kDied,
		kLayAs,
		kFollower,
		kDismiss,
		kTalk,
		kUntalk,
		kUse,
		kPlace,
		kSpawn,
		kDespawn,
		kKeep,
		kAlly,
		kCrime,
		kRespawn,
		kDrop,
		kGive,
		kPickUp,
		kTakeDrops,
		kHelpAll,
		kDoor,
		kShoot,
		kCastAt,
		kSwing,
		kTrap,
		kAltar,
		kAskAltars,
		kRollLevel,
		kRolled,
		kTrigger,
		kPiece,
		kTake,
		kPut,
		kReady,
		kOpening,
		kApart,
		kCart,
		kRoom,
		kStart,
		kSit,
		kSay,
		kChat,
		kPing,
		kPingWord,
		kHouse,
		kWaypoint,
		kNoWaypoint,
		kFailQuest,
		kEndQuest,
		kQuestStage,
		kQuestGift,
		kQuestStart,
		kQuestRun,
		kQuestLooks,
		kSide,
		kSideRows,
		kSideAsk,
		kAct,
		kReact,
		kKillMove,
		kFinish,
		kKnock,
		kHover,
		kNpcRace,
		kRaise,
		kFell,
		kChanged,
		kScene,
		kSceneOver,
		kSceneSilent,
		kGuard,
		kMark,
		kGetUp,
		kDown,
		kHelp,
		kBring,
		kRules,
		kDuel,
		kBlows,
		kSneakSelf,
		kSeen,
		kAllies,
		kLevel,
		kEarnXp,
		kRest,
		kRestAnswer,
		kRestAll,
		kRestSelf,
		kRestBegin,
		kRestDone,
		kLeave,
		kLose,
		kRejoin,
		kQuit,
	};

	// Milliseconds from a_from to a_now, 0 when a_now is the earlier: the bot reads its clock before it hears the welcome its
	// script starts at, and a negative time taken as unsigned made every action of the script due at once.
	[[nodiscard]] constexpr std::uint64_t MsSince(std::chrono::steady_clock::time_point a_from, std::chrono::steady_clock::time_point a_now)
	{
		return a_now <= a_from ? 0 : static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(a_now - a_from).count());
	}

	struct Action
	{
		std::uint32_t      ms = 0;
		Verb               verb = Verb::kStand;
		std::vector<Point> points;      // at, goto (one), waypoint (one or none); path, loop (two or more... or one)
		float              value = 0;   // earnxp: the XP; at: heading degrees; circle: radius; speed; face: degrees; jump: height; jumpevery: seconds; depth;
		                                // hit: points; hitplayer, healplayer: magnitude; healsback: the share; clock: hour; rest, restdone: hours; act, react: a stagger's size; blows: the right hand's; shoot: degrees up; drop: how far it is tempered
		float              way = 0;     // act, react: a stagger's way, a share of a turn; blows: the left hand's
		std::string        event;       // act, react: the graph event; killmove: the idle's (ref: the victim, item: the idle, player: BY)
		bool               on = false;  // ready, apart, sneak, sprint, draw, swim, face (off: facing the way it goes); rolllevel: rolls the session's way; takedrops, helpall, door; level: in the opening; act, react: a size is given;
		                                // askweather: held; knock: a paralysis; respawn: said; died: a player is named
		bool               under = false;  // swim under
		// cast: ref the NPC, item, index, value the magnitude, on: met. mind: ref the NPC (0: its last spawn), on: an effect holds. mount: ref 0: its last spawn. horse: event what, player and ref whose and which, on: anew
		// (item, index, ammo its magic effect, value its magnitude, count its seconds, way what is left)
		std::uint32_t      ref = 0;     // hold: its right hand's; mount, hit, claim, keep, ally, release, died, talk, untalk, use, sit, say, failquest, door, ping; hitplayer: the attacker; place: the cell; spawn, respawn, drop: the base; shoot: the projectile; rolled: the reference; clock, askweather: the worldspace
		std::uint32_t      player = 0;  // hitplayer, healplayer: the victim; help: who is helped; take, put: whose spawn's body; pingplayer: who is pointed out; piece: the mechanism (0: itself)
		std::uint32_t      item = 0;    // hold: its left hand's; hitplayer, healplayer: the magic item; clock, askweather: the weather; trap: the trap's base; take, put: the item; drop: its enchantment; rolled: what it was placed as; sit: the furniture's base record;
		                                // place: the worldspace; shoot: the weapon; mount: whose made one (0: a placed one); keep: the NPC's base; died: whose hand (0: nobody's)
		std::uint32_t      ammo = 0;    // shoot; drop: the enchantment's charge; rolled: the pick
		std::uint32_t      count = 1;   // take, put, drop, shoot; queststage, questgift: the stage (questgift: item, ammo the reference, player who gave it); rules: the seconds; level, rolllevel: the level; rolled: the life
		std::uint8_t       index = 0;   // hitplayer, healplayer: its effect; trap: its kind (Protocol::TrapKind); rules: the difficulty
		std::uint8_t       flags = 0;   // hit: Protocol::NpcHitFlags; claim: Protocol::ClaimWhy; sneakself: Protocol::SneakSelf's; trap: its phase; down: Protocol::Downed::state; questgift: Protocol::QuestGift's; restanswer, restall: Protocol::RestWord; restself: Protocol::RestBlock
		std::vector<Protocol::AltarThing> took;  // altar: what it took off, and whose
		std::vector<Protocol::LentItem> lent;  // use; wear: what it puts on; altar: what it laid
		std::uint32_t      lacks = 0;   // wear: the slots of pieces from a mod no game here has, a bit each from slot 30
		std::vector<Protocol::AliasFill> fills;  // queststart, questrun
		std::uint64_t      print = 0;   // questlooks
		std::vector<Protocol::SideMark> marks;  // siderows
		std::vector<std::uint32_t> ids;  // house: the houses, containers or players (event what, index the rule, ref the house of chests and at)
		std::string        said;        // say, chat: the line; drop: the item's name
		std::vector<Protocol::MadePart> made;  // drop: an enchantment of its dropper's own
		Protocol::ItemMarks             itemMarks;  // take, put: what makes the item that one
		std::string        text;        // the line as written (the verb and its words), for the bot's log

		bool operator==(const Action&) const = default;
	};

	// What holds the bot's player where it is, and what a getup ends of it: all there is, or nothing, which is a mistake of
	// the script's (a sit or a knock that was never sent), never a get-up that passes on nothing.
	class Held
	{
	public:
		struct Up
		{
			bool seat = false;
			bool knock = false;

			[[nodiscard]] bool Refused() const { return !seat && !knock; }
			bool               operator==(const Up&) const = default;
		};

		void Sat() { held.seat = true; }
		void Knocked() { held.knock = true; }
		void Left() { held = {}; }  // out of the session: nobody there knows of it any more
		Up   GetUp() { return std::exchange(held, Up{}); }

	private:
		Up held;
	};

	struct Parsed
	{
		std::vector<Action> actions;
		std::string         error;  // empty when it read; else "line N: why"
	};

	namespace detail
	{
		using Words = std::vector<std::string_view>;

		inline std::string Join(const Words& a_words, std::size_t a_from = 0)
		{
			std::string out;
			for (auto i = a_from; i < a_words.size(); ++i) {
				out += (out.empty() ? "" : " ") + std::string(a_words[i]);
			}
			return out;
		}

		inline bool Hex(std::string_view a_text, std::uint32_t& a_out)
		{
			return Replay::detail::Number(a_text, a_out, 16) && a_out != 0;
		}

		// What a hand holds: a form id, or 0 for nothing (Hex takes no 0).
		inline bool Hand(std::string_view a_text, std::uint32_t& a_out) { return Replay::detail::Number(a_text, a_out, 16); }

		inline bool Float(std::string_view a_text, float& a_out) { return Replay::detail::Number(a_text, a_out); }

		// ITEM:COUNT, or ITEM alone for one.
		inline bool Lent(std::string_view a_text, Protocol::LentItem& a_out)
		{
			const auto    at = a_text.find(':');
			std::uint32_t count = 1;
			if (!Hex(a_text.substr(0, at), a_out.base) || (at != std::string_view::npos && !Replay::detail::Number(a_text.substr(at + 1), count)) || count == 0 || count > 0xFFFF) {
				return false;
			}
			a_out.count = static_cast<std::uint16_t>(count);
			return true;
		}

		// The words after "as" of a take or put: a brew's effects, or a smithed, enchanted, named (and poisoned) thing. ENCH 0: none.
		inline bool ItemMarksOf(const Words& a_words, Protocol::ItemMarks& a_out)
		{
			const auto first = MadeWords::Read(a_words[5]);
			if (a_words.size() == 6) {
				a_out.made = first ? *first : std::vector<Protocol::MadePart>{};
				return first.has_value() && Protocol::MarksHold(a_out);
			}
			std::uint32_t charge = 0;
			if ((a_words.size() != 9 && a_words.size() != 10) || !Float(a_words[5], a_out.health) || !(a_out.health > 1.0f) || !Replay::detail::Number(a_words[7], charge) || charge > 0xFFFF) {
				return false;
			}
			if (auto made = MadeWords::Read(a_words[6])) {
				a_out.made = std::move(*made);
			} else if (!Hand(a_words[6], a_out.enchantment)) {
				return false;
			}
			if (a_out.enchantment != 0 || !a_out.made.empty()) {
				a_out.enchantmentMax = static_cast<std::uint16_t>(charge);
				a_out.charge = static_cast<float>(charge);
			}
			a_out.name = a_words[8];
			if (a_words.size() == 10) {
				const auto poison = MadeWords::Read(a_words[9]);
				a_out.poisonMade = poison ? *poison : std::vector<Protocol::MadePart>{};
				a_out.poisonCount = poison ? 1 : 0;
				return poison && Protocol::MarksHold(a_out);
			}
			return Protocol::MarksHold(a_out);
		}

		inline std::optional<Protocol::TrapKind> TrapKindOf(std::string_view a_text)
		{
			using K = Protocol::TrapKind;
			constexpr std::pair<std::string_view, K> KINDS[] = { { "tripwire", K::kTripwire }, { "hinge", K::kHinge }, { "rockfall", K::kRockfall },
				{ "breakaway", K::kBreakaway }, { "bear", K::kBearTrap }, { "soulgem", K::kSoulGem }, { "ring", K::kPuzzleRing }, { "clawdoor", K::kPuzzleDoor } };
			for (const auto& [name, kind] : KINDS) {
				if (name == a_text) {
					return kind;
				}
			}
			return std::nullopt;
		}

		// A trap's phase by its name; a ring's position by its number (0: neither).
		inline std::uint8_t TrapPhaseOf(Protocol::TrapKind a_kind, std::string_view a_text)
		{
			if (a_kind == Protocol::TrapKind::kPuzzleRing) {
				return a_text.size() == 1 && a_text[0] >= '1' && a_text[0] <= '3' ? static_cast<std::uint8_t>(a_text[0] - '0') : std::uint8_t{ 0 };
			}
			return a_text == "fired" ? Protocol::Trap::kFired : a_text == "disarmed" ? Protocol::Trap::kDisarmed : a_text == "armed" ? Protocol::Trap::kArmed : std::uint8_t{ 0 };
		}

		inline std::optional<bool> OnOff(std::string_view a_text)
		{
			if (a_text == "on" || a_text == "1") {
				return true;
			}
			if (a_text == "off" || a_text == "0") {
				return false;
			}
			return std::nullopt;
		}

		// Points from words three at a time.
		inline bool Points(const Words& a_words, std::size_t a_from, std::vector<Point>& a_out)
		{
			if (a_words.size() <= a_from || (a_words.size() - a_from) % 3 != 0) {
				return false;
			}
			for (auto i = a_from; i < a_words.size(); i += 3) {
				Point p;
				if (!Float(a_words[i], p.x) || !Float(a_words[i + 1], p.y) || !Float(a_words[i + 2], p.z) || !Protocol::InWorld(p.x) || !Protocol::InWorld(p.y) ||
					!Protocol::InWorld(p.z)) {
					return false;
				}
				a_out.push_back(p);
			}
			return true;
		}
	}

	// One action from its words (the verb first, no time): the action, or why not.
	inline std::optional<Action> ParseAction(const detail::Words& a_words, std::string& a_why)
	{
		using namespace detail;
		if (a_words.empty()) {
			a_why = "no verb";
			return std::nullopt;
		}
		Action     a;
		const auto verb = a_words[0];
		const auto n = a_words.size() - 1;  // the verb's words
		a.text = Join(a_words);
		const auto bad = [&](std::string_view a_usage) -> std::optional<Action> {
			a_why = std::format("wants {}", a_usage);
			return std::nullopt;
		};
		if (verb == "at") {
			a.verb = Verb::kAt;
			if ((n != 3 && n != 4) || !Points({ a_words.begin(), a_words.begin() + 4 }, 1, a.points) || (n == 4 && !Float(a_words[4], a.value))) {
				return bad("at X Y Z [HEADING]");
			}
		} else if (verb == "goto") {
			a.verb = Verb::kGoto;
			if (n != 3 || !Points(a_words, 1, a.points)) {
				return bad("goto X Y Z");
			}
		} else if (verb == "path" || verb == "loop") {
			a.verb = verb == "path" ? Verb::kPath : Verb::kLoop;
			if (!Points(a_words, 1, a.points)) {
				return bad(std::format("{} X Y Z [X Y Z ...]", verb));
			}
		} else if (verb == "circle") {
			a.verb = Verb::kCircle;
			if (n != 1 || !Float(a_words[1], a.value) || a.value <= 0.0f) {
				return bad("circle RADIUS (above 0)");
			}
		} else if (verb == "stand" || verb == "dismount" || verb == "getup" || verb == "endweather" || verb == "leave" || verb == "lose" || verb == "rejoin" || verb == "quit") {
			a.verb = verb == "stand" ? Verb::kStand : verb == "dismount" ? Verb::kDismount : verb == "getup" ? Verb::kGetUp : verb == "endweather" ? Verb::kEndWeather : verb == "leave" ? Verb::kLeave : verb == "lose" ? Verb::kLose : verb == "rejoin" ? Verb::kRejoin : Verb::kQuit;
			if (n != 0) {
				return bad(std::string(verb));
			}
		} else if (verb == "level") {
			a.verb = Verb::kLevel;
			if (n < 1 || n > 2 || !Replay::detail::Number(a_words[1], a.count) || a.count == 0 || a.count > 0xFFFF || (n == 2 && a_words[2] != "opening")) {
				return bad("level N (1 to 65535) [opening]");  // past MAX_LEVEL too: what a changed game could say
			}
			a.on = n == 2;
		} else if (verb == "earnxp") {
			a.verb = Verb::kEarnXp;
			if (n != 1 || !Float(a_words[1], a.value) || !std::isfinite(a.value) || a.value <= 0.0f) {
				return bad("earnxp XP (above 0)");
			}

		} else if (verb == "ready") {
			a.verb = Verb::kReady;
			const auto on = n == 0 ? std::optional{ true } : n == 1 ? OnOff(a_words[1]) : std::nullopt;
			if (!on) {
				return bad("ready [on|off]");
			}
			a.on = *on;
		} else if (verb == "opening") {
			a.verb = Verb::kOpening;
			if (n != 1 || !Float(a_words[1], a.value) || a.value < 0.0f || a.value > 86400.0f) {
				return bad("opening SECONDS");
			}
		} else if (const auto place = verb == "cart" && n == 1 ? std::string{ a_words[1] } : std::string{}; place == "making" || place == "keep" || place == "cave" || place == "out") {
			using Part = Protocol::OpeningPart;
			a.verb = Verb::kCart;
			a.on = false;
			a.value = place == "making" ? Part::kMaking : place == "keep" ? Part::kKeep : place == "cave" ? Part::kCave : Part::kOutside;
		} else if (verb == "apart" || verb == "cart") {
			a.verb = verb == "apart" ? Verb::kApart : Verb::kCart;
			const auto on = n == 1 ? OnOff(a_words[1]) : std::nullopt;
			if (!on) {
				return bad(std::string(verb) + (verb == "cart" ? " on|off|making|keep|cave|out" : " on|off"));
			}
			a.on = *on;
		} else if (verb == "room" || verb == "start") {
			a.verb = verb == "room" ? Verb::kRoom : Verb::kStart;
			if (n != 0) {
				return bad(std::string(verb));
			}
		} else if (verb == "speed") {
			a.verb = Verb::kSpeed;
			if (n != 1 || !Float(a_words[1], a.value) || a.value < 0.0f || a.value > 5000.0f) {
				return bad("speed N (0 to 5000)");
			}
		} else if (verb == "face") {
			// face DEG: it keeps facing DEG (0 north, 90 east) whichever way it goes, so going sideways is a strafe and going
			// back a backpedal (PlayerState::direction says which); face off: it faces the way it goes again
			a.verb = Verb::kFace;
			if (n == 1 && a_words[1] == "off") {
				a.on = false;
			} else if (n == 1 && Float(a_words[1], a.value)) {
				a.on = true;
			} else {
				return bad("face DEGREES|off");
			}
		} else if (verb == "race") {
			a.verb = Verb::kRace;
			if (n != 1 || !Hex(a_words[1], a.ref) || a.ref == 0) {
				return bad("race RACEHEX");
			}
		} else if (verb == "mirror") {
			a.verb = Verb::kMirror;
			if (n != 0) {
				return bad("mirror, and nothing after it");
			}
		} else if (verb == "wear") {
			a.verb = Verb::kWear;
			bool read = n >= 1;
			a.on = n == 1 && a_words[1] == "theirs";
			for (std::size_t i = 1; read && !a.on && !(n == 1 && a_words[1] == "none") && i <= n; ++i) {
				if (a_words[i].starts_with('-')) {
					std::uint32_t slot = 0;
					const auto    digits = a_words[i].substr(1);
					const auto    [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), slot);
					read = error == std::errc{} && end == digits.data() + digits.size() && slot >= 30 && slot <= 61;
					a.lacks |= read ? 1u << (slot - 30) : 0;
					continue;
				}
				Protocol::LentItem item{ .count = 1 };
				read = Hex(a_words[i], item.base);
				a.lent.push_back(item);
			}
			if (!read) {
				return bad("wear HEX|-SLOT... | none | theirs");
			}
		} else if (verb == "hold") {
			a.verb = Verb::kHold;
			if ((n != 1 && n != 2) || !Hand(a_words[1], a.ref) || (n == 2 && !Hand(a_words[2], a.item))) {
				return bad("hold HEX [HEX]");
			}
		} else if (verb == "sneak" || verb == "sprint" || verb == "draw") {
			a.verb = verb == "sneak" ? Verb::kSneak : verb == "sprint" ? Verb::kSprint : Verb::kDraw;
			const auto on = n == 1 ? OnOff(a_words[1]) : std::nullopt;
			if (!on) {
				return bad(std::format("{} on|off", verb));
			}
			a.on = *on;
		} else if (verb == "jump") {
			a.verb = Verb::kJump;
			a.value = JUMP_HEIGHT;
			if (n > 1 || (n == 1 && (!Float(a_words[1], a.value) || a.value <= 0.0f || a.value > 2000.0f))) {
				return bad("jump [HEIGHT] (above 0, at most 2000)");
			}
		} else if (verb == "fall") {
			a.verb = Verb::kFall;
			if (n != 1 || !Float(a_words[1], a.value) || a.value <= 0.0f || a.value > 3000.0f) {
				return bad("fall HEIGHT (above 0, at most 3000)");
			}
		} else if (verb == "jumpevery") {
			a.verb = Verb::kJumpEvery;
			if (n != 1 || !Float(a_words[1], a.value) || a.value < 0.0f) {
				return bad("jumpevery SECONDS (0: none)");
			}
		} else if (verb == "swim") {
			a.verb = Verb::kSwim;
			if (n == 1 && a_words[1] == "under") {
				a.on = a.under = true;
			} else if (const auto on = n == 1 ? OnOff(a_words[1]) : std::nullopt) {
				a.on = *on;
			} else {
				return bad("swim on|off|under");
			}
		} else if (verb == "depth") {
			a.verb = Verb::kDepth;
			if (n != 1 || !Float(a_words[1], a.value) || a.value < 0.0f || a.value > 10000.0f) {
				return bad("depth D (0 to 10000)");
			}
		} else if (verb == "mount") {
			a.verb = Verb::kMount;
			if (n == 1 && a_words[1] == "spawn") {
				a.ref = 0;
			} else if (n < 1 || n > 2 || !Hex(a_words[1], a.ref) || a.ref == 0 || (n == 2 && (!Replay::detail::Number(a_words[2], a.item) || a.item == 0))) {
				return bad("mount HEX [PLAYER], or mount spawn");
			}
		} else if (verb == "horse") {
			a.verb = Verb::kHorse;
			const auto what = n >= 1 ? a_words[1] : std::string_view{};
			a.event = what;
			a.on = what == "mine" && n == 2 && a_words[2] == "anew";
			const bool ask = what == "ask" && n == 3 && Replay::detail::Number(a_words[2], a.player) && a.player != 0 && Hex(a_words[3], a.ref) && a.ref != 0;
			if (!ask && !a.on && (n != 1 || (what != "back" && what != "mine" && what != "none" && what != "call"))) {
				return bad("horse ask PLAYER HEX, or horse back|mine [anew]|none|call");
			}
		} else if (verb == "release" || verb == "talk" || verb == "untalk" || verb == "failquest" || verb == "endquest") {
			a.verb = verb == "failquest" ? Verb::kFailQuest : verb == "endquest" ? Verb::kEndQuest : verb == "release" ? Verb::kRelease : verb == "talk" ? Verb::kTalk : Verb::kUntalk;
			if (n != 1 || !Hex(a_words[1], a.ref)) {
				return bad(std::format("{} HEX", verb));
			}
		} else if (verb == "layas") {
			a.verb = Verb::kLayAs;
			if (n != 5 || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || a.ref == a.item || !Points(a_words, 3, a.points)) {
				return bad("layas HEX OTHER DX DY DZ");
			}
		} else if (verb == "ping") {
			a.verb = Verb::kPing;
			if (n > 1 || (n == 1 && !Hex(a_words[1], a.ref))) {
				return bad("ping [HEX]");
			}
		} else if (verb == "pingplayer") {
			a.verb = Verb::kPing;
			if (n != 1 || !Replay::detail::Number(a_words[1], a.player) || a.player == 0) {
				return bad("pingplayer ID");
			}
		} else if (verb == "pinganswer") {
			a.verb = Verb::kPingWord;
			a.ref = Protocol::PingWord::kOnMyWay;
			if (n != 1 || !Replay::detail::Number(a_words[1], a.player) || a.player == 0) {
				return bad("pinganswer ID");
			}
		} else if (verb == "pingword") {
			a.verb = Verb::kPingWord;
			const auto word = n == 1 ? a_words[1] : std::string_view{};
			a.ref = word == "enemy" ? 1 : word == "going" ? 2 : word == "gone" ? Protocol::PingWord::kGone : 0;
			if (n != 1 || (a.ref == 0 && word != "look" && !Replay::detail::Number(word, a.ref)) || a.ref > 0xFF) {
				return bad("pingword enemy|going|look|gone|NUMBER");
			}
		} else if (verb == "house") {
			a.verb = Verb::kHouse;
			const auto what = n >= 1 ? a_words[1] : std::string_view{};
			a.event = what;
			constexpr std::array<std::string_view, Protocol::HOUSE_RULES> RULES{ "session", "everyone", "chosen", "owner" };
			const auto rule = n >= 2 ? std::ranges::find(RULES, a_words[2]) : RULES.end();
			const auto read = [&](std::size_t a_from, bool a_hex) {
				for (std::size_t i = a_from; i <= n; ++i) {
					if (std::uint32_t id = 0; a_hex ? Hex(a_words[i], id) : Replay::detail::Number(a_words[i], id) && id != 0) {
						a.ids.push_back(id);
					} else {
						return false;
					}
				}
				return true;
			};
			const bool none = n == 2 && a_words[2] == "none";
			const bool ok = what == "own" || what == "needs" ? none || (n >= 2 && read(2, true)) :
			                what == "rule"                   ? rule != RULES.end() && (n == 2 || a_words[2] == "chosen") && read(3, false) :
			                what == "chests"                 ? n >= 3 && Hex(a_words[2], a.ref) && read(3, true) :
			                what == "claim"                  ? none || (n >= 3 && n <= 4 && Hex(a_words[2], a.ref) && std::ranges::find(RULES.begin() + 1, RULES.end(), a_words[3]) != RULES.end() && read(4, true)) :
			                what == "at"                     ? none || (n == 2 && Hex(a_words[2], a.ref)) :
			                                                   false;
			if (!ok) {
				return bad("house own|needs HEX...|none, house rule session|everyone|chosen|owner [ID...], house claim HEX everyone|chosen|owner [HOUSE]|none, house chests HOUSE HEX..., or house at HEX|none");
			}
			if (what == "claim" && !none) {
				a.index = static_cast<std::uint8_t>(std::ranges::find(RULES, a_words[3]) - RULES.begin());
			}
			if (what == "rule") {
				a.index = static_cast<std::uint8_t>(rule - RULES.begin());
			}
		} else if (verb == "waypoint") {
			a.verb = Verb::kWaypoint;
			if (n != 0 && (n != 3 || !Points(a_words, 1, a.points))) {
				return bad("waypoint [X Y Z]");
			}
		} else if (verb == "nowaypoint") {
			a.verb = Verb::kNoWaypoint;
			if (n != 0) {
				return bad("nowaypoint alone");
			}
		} else if (verb == "follower" || verb == "dismiss") {
			a.verb = verb == "follower" ? Verb::kFollower : Verb::kDismiss;
			if (n != 1 || !Hex(a_words[1], a.ref)) {
				return bad(std::format("{} HEX", verb));
			}
		} else if (verb == "died") {
			a.verb = Verb::kDied;
			a.on = n == 2;  // a player is named (item; 0: nobody), else the bot's own
			// (ref 0: its last spawn)
			if (n < 1 || n > 2 || (a_words[1] != "spawn" && (!Hex(a_words[1], a.ref) || a.ref == 0)) || (n == 2 && !Replay::detail::Number(a_words[2], a.item))) {
				return bad("died HEX|spawn [PLAYER]");
			}
		} else if (verb == "queststage") {
			a.verb = Verb::kQuestStage;
			if (n != 2 || !Hex(a_words[1], a.ref) || !Replay::detail::Number(a_words[2], a.count) || a.count > 0xFFFF) {
				return bad("queststage HEX STAGE (0 to 65535)");
			}
		} else if (verb == "questgift") {
			a.verb = Verb::kQuestGift;
			if (n < 3 || n > 5 || !Hex(a_words[1], a.ref) || !Replay::detail::Number(a_words[2], a.count) || a.count > 0xFFFF || !Hex(a_words[3], a.item) ||
				(n > 3 && a_words[4] != "alias" && !Hex(a_words[4], a.ammo)) || (n > 4 && !Hex(a_words[5], a.player))) {
				return bad("questgift HEX STAGE ITEM [REF|alias [FROM]]");
			}
			a.flags = n > 3 && a_words[4] == "alias" ? std::uint8_t{ Protocol::QuestGift::kFromAlias } : std::uint8_t{ 0 };
		} else if (verb == "questlooks") {
			a.verb = Verb::kQuestLooks;
			if (n != 2 || !Hex(a_words[1], a.ref) || !Replay::detail::Number(a_words[2], a.print, 16)) {
				return bad("questlooks HEX HEX");
			}
		} else if (verb == "side") {
			a.verb = Verb::kSide;
			const auto side = n >= 2 ? a_words[2] : std::string_view{};
			a.on = n == 3 && a_words[3] == "was";
			a.flags = side == "a" ? std::uint8_t{ Protocol::kSideA } : side == "b" ? std::uint8_t{ Protocol::kSideB } : std::uint8_t{ Protocol::kNoSide };
			if (n < 2 || n > 3 || (n == 3 && !a.on) || (a.flags == Protocol::kNoSide && side != "none") || !Replay::detail::Number(a_words[1], a.count) ||
				a.count >= Protocol::MAX_SIDE_STORIES) {
				return bad("side STORY a|b|none [was]");
			}
		} else if (verb == "siderows") {
			a.verb = Verb::kSideRows;
			for (std::size_t i = 1; i < a_words.size(); ++i) {
				std::uint32_t            field[3]{};
				Protocol::SideMark       mark;
				std::string_view         rest = a_words[i];
				bool                     ok = i <= Protocol::MAX_SIDE_MARKS;
				for (std::size_t f = 0; ok && f < 3; ++f) {
					const auto at = rest.find('=');
					ok = at != std::string_view::npos && Replay::detail::Number(rest.substr(0, at), field[f]);
					rest = ok ? rest.substr(at + 1) : rest;
				}
				if (!ok || field[0] >= Protocol::MAX_SIDE_STORIES || field[1] >= Protocol::SideMark::kKinds || field[2] > 0xFFFF || !Hex(rest, mark.questId)) {
					return bad("siderows [STORY=KIND=STAGE=HEX ...]");
				}
				mark.story = static_cast<std::uint8_t>(field[0]);
				mark.kind = static_cast<std::uint8_t>(field[1]);
				mark.stage = static_cast<std::uint16_t>(field[2]);
				a.marks.push_back(mark);
			}
		} else if (verb == "sideask") {
			a.verb = Verb::kSideAsk;
			a.on = n == 2 && a_words[2] == "crown";
			if (n < 1 || n > 2 || (n == 2 && !a.on) || !Replay::detail::Number(a_words[1], a.count) || a.count >= Protocol::MAX_SIDE_STORIES) {
				return bad("sideask STORY [crown]");
			}
		} else if (verb == "queststart" || verb == "questrun") {
			const bool run = verb == "questrun";
			a.verb = run ? Verb::kQuestRun : Verb::kQuestStart;
			bool ok = n >= 1 && Hex(a_words[1], a.ref);
			for (std::size_t i = 2; ok && i < a_words.size(); ++i) {
				const auto          at = a_words[i].find('=');
				Protocol::AliasFill fill;
				fill.kind = Protocol::AliasFill::kRef;
				auto                form = at != std::string_view::npos ? a_words[i].substr(at + 1) : std::string_view{};
				if (run && form.starts_with('L')) {
					fill.kind = Protocol::AliasFill::kLoc;
					form.remove_prefix(1);
				}
				ok = at != std::string_view::npos && Replay::detail::Number(a_words[i].substr(0, at), fill.aliasId) && Hex(form, fill.refId) && fill.refId != 0;
				a.fills.push_back(fill);
			}
			if (!ok) {
				return bad(run ? "questrun HEX [ALIAS=[L]HEX ...]" : "queststart HEX [ALIAS=HEX ...]");
			}
		} else if (verb == "use") {
			a.verb = Verb::kUse;
			bool ok = n >= 1 && n <= 1 + Protocol::MAX_LENT && Hex(a_words[1], a.ref);
			for (std::size_t i = 2; ok && i < a_words.size(); ++i) {
				ok = Lent(a_words[i], a.lent.emplace_back());
			}
			if (!ok) {
				return bad("use HEX [ITEM:COUNT ...]");
			}
		} else if (verb == "trigger") {
			a.verb = Verb::kTrigger;
			if (n != 1 || !Hex(a_words[1], a.ref)) {
				return bad("trigger HEX");
			}
		} else if (verb == "trap") {
			a.verb = Verb::kTrap;
			const auto kind = n == 4 ? TrapKindOf(a_words[3]) : std::nullopt;
			if (!kind || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || !Protocol::TrapWordFits(*kind, TrapPhaseOf(*kind, a_words[4]))) {
				return bad("trap HEX BASE tripwire|hinge|rockfall|breakaway|bear|soulgem|ring|clawdoor fired|disarmed|armed (a ring: 1|2|3)");
			}
			a.index = static_cast<std::uint8_t>(*kind);
			a.flags = TrapPhaseOf(*kind, a_words[4]);
		} else if (verb == "altar") {
			a.verb = Verb::kAltar;
			bool ok = n >= 2 && n <= 1 + Protocol::MAX_ALTAR_THINGS && Hex(a_words[1], a.ref);
			a.on = ok && a_words[2] == "each";
			for (std::size_t i = a.on ? 3 : 2; ok && i < a_words.size(); ++i) {
				std::string_view word = a_words[i];
				if (!word.starts_with('-')) {
					ok = Lent(word, a.lent.emplace_back());
					continue;
				}
				word.remove_prefix(1);
				auto& took = a.took.emplace_back();
				if (word.ends_with(":own")) {
					took.stamp = Protocol::NO_ALTAR_STAMP;
					word.remove_suffix(4);
				}
				Protocol::LentItem item;
				ok = ok && Lent(word, item);
				took.base = item.base;
				took.count = item.count;
			}
			if (!ok || (a.on && (a.lent.size() > 1 || !a.took.empty()))) {
				return bad("altar HEX ITEM:COUNT|-ITEM:COUNT[:own] ... | altar HEX each [ITEM:COUNT]");
			}
		} else if (verb == "askaltars") {
			a.verb = Verb::kAskAltars;
			a.on = n == 1;
			if (n > 1 || (n == 1 && !Replay::detail::Number(a_words[1], a.count))) {
				return bad("askaltars [N]");
			}
		} else if (verb == "piece") {
			a.verb = Verb::kPiece;
			const bool by = n == 4 && a_words[4].starts_with("by:") && Hex(a_words[4].substr(3), a.player);
			if (n < 3 || n > 4 || !Hex(a_words[1], a.ref) || !Hex(a_words[3], a.item) || a_words[2].empty() || a_words[2].size() > Protocol::MAX_ANIM_EVENT ||
				(n == 4 && !by && a_words[4] != "quest" && a_words[4] != "later")) {
				return bad("piece HEX on|off|EVENT CELL [quest|later|by:HEX]");
			}
			a.said = std::string{ a_words[2] };
			a.on = n == 4 && a_words[4] == "quest";
			a.flags = n == 4 && a_words[4] == "later" ? 1 : 0;
		} else if (verb == "rolllevel") {
			a.verb = Verb::kRollLevel;
			a.on = n == 1;
			if (n < 1 || n > 2 || (n == 2 && a_words[2] != "own") || !Replay::detail::Number(a_words[1], a.count) || a.count == 0 || a.count > Protocol::MAX_ROLL_LEVEL) {
				return bad("rolllevel N [own] (1 to 1000)");
			}
		} else if (verb == "rolled") {
			a.verb = Verb::kRolled;
			a.count = 0;
			if (n < 3 || n > 4 || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || !Hex(a_words[3], a.ammo) || (n == 4 && !Replay::detail::Number(a_words[4], a.count))) {
				return bad("rolled HEX BASE PICK [LIFE]");
			}
		} else if (verb == "take" || verb == "put") {
			a.verb = verb == "take" ? Verb::kTake : Verb::kPut;
			const bool of = n == 5 && a_words[4] == "of";
			const bool as = n >= 5 && a_words[4] == "as";
			if (as && !ItemMarksOf(a_words, a.itemMarks)) {
				return bad(std::format("{} HEX ITEM COUNT as EFFECT/SIZE/AREA/SECONDS[+...] | as HEALTH (above 1) ENCH|EFFECT/SIZE/AREA/SECONDS[+...] CHARGE NAME [POISON'S EFFECT/SIZE/AREA/SECONDS[+...]]", verb));
			}
			if ((n != 3 && n != 4 && !of && !as) || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || !Replay::detail::Number(a_words[3], a.count) || a.count == 0 ||
				a.count > Protocol::MAX_LOOT_COUNT || (n == 4 && !Hex(a_words[4], a.ammo)) || (of && (!Replay::detail::Number(a_words[5], a.player) || a.player == 0))) {
				return bad(std::format("{} HEX ITEM COUNT [FROM | of PLAYER | as ...]", verb));
			}
		} else if (verb == "sit") {
			a.verb = Verb::kSit;
			if (n != 2 || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item)) {
				return bad("sit HEX BASE");
			}
		} else if (verb == "say") {
			a.verb = Verb::kSay;
			a.said = Join(a_words, 2);
			if (n < 2 || !Hex(a_words[1], a.ref) || a.said.size() > Protocol::MAX_LINE_TEXT) {
				return bad("say HEX TEXT");
			}
		} else if (verb == "chat") {
			a.verb = Verb::kChat;
			a.said = Join(a_words, 1);
			if (n < 1 || a.said.empty() || a.said.size() > Protocol::MAX_CHAT_TEXT) {
				return bad("chat TEXT");
			}
		} else if (verb == "claim") {
			a.verb = Verb::kClaim;
			a.flags = static_cast<std::uint8_t>(Protocol::ClaimWhy::kFight);
			if (n < 1 || n > 2 || !Hex(a_words[1], a.ref)) {
				return bad("claim HEX [have|fight|follower|crime|scene]");
			}
			if (n == 2) {
				const auto why = a_words[2];
				if (why == "have") {
					a.flags = static_cast<std::uint8_t>(Protocol::ClaimWhy::kHave);
				} else if (why == "follower") {
					a.flags = static_cast<std::uint8_t>(Protocol::ClaimWhy::kFollower);
				} else if (why == "crime") {
					a.flags = static_cast<std::uint8_t>(Protocol::ClaimWhy::kCrime);
				} else if (why == "scene") {
					a.flags = static_cast<std::uint8_t>(Protocol::ClaimWhy::kScene);
				} else if (why == "change") {
					a.flags = static_cast<std::uint8_t>(Protocol::ClaimWhy::kChange);
				} else if (why != "fight") {
					return bad("claim HEX [have|fight|follower|crime|scene|change]");
				}
			}
		} else if (verb == "hit") {
			a.verb = Verb::kHit;
			if (n < 2 || !Hex(a_words[1], a.ref) || !Float(a_words[2], a.value) || a.value < 0.0f) {
				return bad("hit HEX POINTS [power|sneak|bash|spell|killing|script|lifted ...]");
			}
			for (std::size_t i = 3; i < a_words.size(); ++i) {
				const auto w = a_words[i];
				a.flags |= w == "power" ? Protocol::kHitPower : w == "sneak" ? Protocol::kHitSneak : w == "bash" ? Protocol::kHitBash : w == "spell" ? Protocol::kHitSpell :
				           w == "killing" ? Protocol::kHitKilling : w == "script" ? Protocol::kHitScript : w == "lifted" ? Protocol::kHitLifted : w == "essential" ? Protocol::kHitEssential : 0;
				if (w != "power" && w != "sneak" && w != "bash" && w != "spell" && w != "killing" && w != "script" && w != "lifted" && w != "essential") {
					return bad("hit HEX POINTS [power|sneak|bash|spell|killing|script|lifted ...]");
				}
			}
		} else if (verb == "hitplayer") {
			a.verb = Verb::kHitPlayer;
			std::uint32_t index = 0;
			if ((n != 4 && n != 5) || !Replay::detail::Number(a_words[1], a.player) || a.player == 0 || !Hex(a_words[2], a.ref) || !Hex(a_words[3], a.item) ||
				!Float(a_words[4], a.value) || !Protocol::IsEffectAmount(a.value) || (n == 5 && (!Replay::detail::Number(a_words[5], index) || index > 0xFF))) {
				return bad("hitplayer ID HEX ITEM MAGNITUDE [INDEX]");
			}
			a.index = static_cast<std::uint8_t>(index);
		} else if (verb == "killmove") {
			a.verb = Verb::kKillMove;
			if ((n != 3 && n != 4) || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || a_words[3].size() > Protocol::MAX_EVENT_NAME ||
				(n == 4 && (!Hex(a_words[4], a.player) || a.player == a.ref))) {
				return bad("killmove HEX IDLE EVENT [BY]");
			}
			a.event = std::string(a_words[3]);
		} else if (verb == "finish") {
			a.verb = Verb::kFinish;
			if (n != 1 || !Hex(a_words[1], a.ref)) {
				return bad("finish HEX");
			}
		} else if (verb == "despawn" || verb == "swing") {
			a.verb = verb == "despawn" ? Verb::kDespawn : Verb::kSwing;
			if (n != 0) {
				return bad(std::string(verb));
			}
		} else if (verb == "takedrops" || verb == "helpall") {
			a.verb = verb == "helpall" ? Verb::kHelpAll : Verb::kTakeDrops;
			const auto on = n == 1 ? OnOff(a_words[1]) : std::nullopt;
			if (!on) {
				return bad(std::format("{} on|off", verb));
			}
			a.on = *on;
		} else if (verb == "place") {
			a.verb = Verb::kPlace;
			const auto form = [](std::string_view a_text, std::uint32_t& a_out) { return Replay::detail::Number(a_text, a_out, 16); };
			if (n != 5 || !form(a_words[1], a.ref) || !form(a_words[2], a.item) || (a.ref == 0) == (a.item == 0) || !Points(a_words, 3, a.points)) {
				return bad("place CELL WORLD X Y Z (one of the two 0)");
			}
		} else if (verb == "spawn") {
			a.verb = Verb::kSpawn;
			if (n != 1 || !Hex(a_words[1], a.ref)) {
				return bad("spawn BASE");
			}
		} else if (verb == "keep") {
			a.verb = Verb::kKeep;
			if (n != 2 || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item)) {
				return bad("keep HEX BASE");
			}
		} else if (verb == "ally") {
			a.verb = Verb::kAlly;
			if (n != 1 || !Hex(a_words[1], a.ref)) {
				return bad("ally HEX");
			}
		} else if (verb == "crime") {
			a.verb = Verb::kCrime;
			const auto kind = n >= 1 ? a_words[1] : std::string_view{};
			const bool bounty = kind == "bounty";
			a.flags = bounty ? Protocol::CrimeNews::kBounty : kind == "cleared" ? Protocol::CrimeNews::kCleared : Protocol::CrimeNews::kJailed;
			if ((!bounty && kind != "cleared" && kind != "jailed") || n != (bounty ? 3u : 2u) || !Hex(a_words[2], a.ref) ||
				(bounty && (!Replay::detail::Number(a_words[3], a.count) || a.count == 0))) {
				return bad("crime bounty|cleared|jailed FACTION [GOLD]");
			}
			if (!bounty) {
				a.count = 0;  // gold with either is no news: refused by whoever reads it
			}
		} else if (verb == "respawn") {
			a.verb = Verb::kRespawn;
			if ((n != 1 && n != 2) || !Hex(a_words[1], a.ref) || (n == 2 && a_words[2] != "silent")) {
				return bad("respawn BASE [silent]");
			}
			a.on = n == 1;
		} else if (verb == "pickup") {
			a.verb = Verb::kPickUp;
			if (n != 2 || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item)) {
				return bad("pickup REF BASE");
			}
		} else if (verb == "give") {
			a.verb = Verb::kGive;
			if (n != 3 || !Replay::detail::Number(a_words[1], a.item) || a.item == 0 || !Hex(a_words[2], a.ref) || !Replay::detail::Number(a_words[3], a.count) || a.count == 0 || a.count > 1000) {
				return bad("give PLAYER BASE COUNT (1 to 1000)");
			}
		} else if (verb == "drop") {
			a.verb = Verb::kDrop;
			if (n == 6 || n == 3) {
				if (auto made = MadeWords::Read(a_words[n == 3 ? 3 : 4])) {  // an enchantment or a brew of the bot's own, by what it does
					a.made = std::move(*made);
				}
			}
			if ((n != 2 && n != 3 && n != 6) || (n == 3 && a.made.empty()) || !Hex(a_words[1], a.ref) || !Replay::detail::Number(a_words[2], a.count) || a.count == 0 || a.count > 1000 ||
				(n == 6 && (!Replay::detail::Number(a_words[3], a.value) || !(a.value > 1.0f && a.value < 100.0f) || (a.made.empty() && !Hex(a_words[4], a.item)) ||
							   !Replay::detail::Number(a_words[5], a.ammo) || a.ammo == 0 || a.ammo > 0xFFFF))) {
				return bad("drop BASE COUNT (1 to 1000) [EFFECT/SIZE/AREA/SECONDS[+...] | HEALTH (above 1) ENCH|EFFECT/SIZE/AREA/SECONDS[+...] CHARGE NAME]");
			}
			if (n == 6) {
				a.said = a_words[6];
			}
		} else if (verb == "door") {
			a.verb = Verb::kDoor;
			const bool key = n >= 2 && a_words[2] == "keylock";
			const bool lock = key || (n >= 2 && (a_words[2] == "lock" || a_words[2] == "unlock"));
			if (n < 2 || n > 3 || !Hex(a_words[1], a.ref) || (a_words[2] != "open" && a_words[2] != "close" && !lock) || (n == 3 && !Hex(a_words[3], a.item))) {
				return bad("door HEX open|close|lock|keylock|unlock [CELL]");
			}
			a.on = a_words[2] == "open" || a_words[2] == "lock" || key;
			a.index = key ? 2 : lock ? 1 : 0;
		} else if (verb == "shoot") {
			a.verb = Verb::kShoot;
			a.value = 8.6f;
			if (n < 3 || n > 5 || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || !Hex(a_words[3], a.ammo) ||
				(n >= 4 && (!Replay::detail::Number(a_words[4], a.count) || a.count == 0 || a.count > 16)) ||
				(n == 5 && (!Float(a_words[5], a.value) || !(a.value >= -90.0f && a.value <= 90.0f)))) {
				return bad("shoot PROJECTILE WEAPON AMMO [N [DEGREES UP]] (1 to 16, -90 to 90)");
			}
		} else if (verb == "castat") {
			a.verb = Verb::kCastAt;
			if ((n != 2 && n != 3) || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) ||
				(n == 3 && (!Float(a_words[3], a.value) || !(a.value >= -90.0f && a.value <= 90.0f)))) {
				return bad("castat PROJECTILE SPELL [DEGREES UP] (-90 to 90)");
			}
		} else if (verb == "healplayer") {
			a.verb = Verb::kHealPlayer;
			std::uint32_t index = 0;
			if ((n != 3 && n != 4) || !Replay::detail::Number(a_words[1], a.player) || !Hex(a_words[2], a.item) || !Float(a_words[3], a.value) ||
				!Protocol::IsEffectAmount(a.value) || (n == 4 && (!Replay::detail::Number(a_words[4], index) || index > 0xFF))) {
				return bad("healplayer ID ITEM MAGNITUDE [INDEX]");
			}
			a.index = static_cast<std::uint8_t>(index);
		} else if (verb == "cast") {
			a.verb = Verb::kCast;
			std::uint32_t index = 0;
			a.on = n == 5 && a_words[5] == "met";
			if ((n != 4 && !a.on) || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || !Replay::detail::Number(a_words[3], index) || index > 0xFF ||
				!Float(a_words[4], a.value) || !Protocol::IsEffectAmount(a.value)) {
				return bad("cast HEX ITEM INDEX MAGNITUDE [met]");
			}
			a.index = static_cast<std::uint8_t>(index);
		} else if (verb == "mind") {
			a.verb = Verb::kMind;
			std::uint32_t index = 0;
			const bool    npc = n >= 2 && (a_words[1] == "spawn" || Hex(a_words[1], a.ref));
			a.on = n == 7;
			if (!npc || (n == 2 ? a_words[2] != "none" : n != 7) ||
				(a.on && (!Hex(a_words[2], a.item) || !Replay::detail::Number(a_words[3], index) || index > 0xFF || !Hex(a_words[4], a.ammo) || !Float(a_words[5], a.value) ||
							 !Protocol::IsEffectAmount(a.value) || !Replay::detail::Number(a_words[6], a.count) || a.count == 0 || a.count > Protocol::MAX_EFFECT_SECONDS ||
							 !Float(a_words[7], a.way) || a.way < 0.0f || a.way > static_cast<float>(a.count)))) {
				return bad("mind HEX|spawn none, or mind HEX|spawn ITEM INDEX BASE MAGNITUDE SECONDS LEFT (at most SECONDS)");
			}
			a.index = static_cast<std::uint8_t>(index);
		} else if (verb == "dragonattack" || verb == "dragonover") {
			a.verb = Verb::kDragonAttack;
			a.on = verb == "dragonattack";
			if (n != (a.on ? 5u : 2u) || !(a_words[1] == "spawn" || Hex(a_words[1], a.ref)) || !Hex(a_words[2], a.item) ||
				(a.on && (!Hex(a_words[3], a.ammo) || !Float(a_words[4], a.value) || !Float(a_words[5], a.way) || !Protocol::InWorld(a.value) || !Protocol::InWorld(a.way)))) {
				return bad(a.on ? "dragonattack HEX|spawn QUEST WORLD X Y" : "dragonover HEX|spawn QUEST");
			}
		} else if (verb == "dragonwait") {
			a.verb = Verb::kDragonWait;
			if (n != 1 || !Float(a_words[1], a.value) || a.value <= 0.0f || a.value > Protocol::MAX_DRAGON_WAIT) {
				return bad("dragonwait DAYS (above 0, 60 at most)");
			}
		} else if (verb == "dragonup") {
			a.verb = Verb::kDragonUp;
			if (n != 2 || !Hex(a_words[1], a.ref) || (a_words[2] != "fly" && a_words[2] != "ground" && a_words[2] != "held" && a_words[2] != "raised")) {
				return bad("dragonup HEX fly|ground|held|raised");
			}
			a.on = a_words[2] == "fly";
			a.index = a_words[2] == "held" ? 1 : a_words[2] == "raised" ? 2 : 0;
		} else if (verb == "healsback") {
			a.verb = Verb::kHealsBack;
			if (n != 1 || !Float(a_words[1], a.value) || !(a.value >= 0.0f && a.value <= Protocol::MAX_HEAL_SHARE)) {
				return bad("healsback SHARE (0 to 1)");
			}
		} else if (verb == "clock") {
			a.verb = Verb::kClock;
			a.value = 12.0f;
			if ((n != 2 && n != 3) || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || (n == 3 && (!Float(a_words[3], a.value) || a.value < 0.0f || a.value >= 24.0f))) {
				return bad("clock WORLD WEATHER [HOUR] (0 to under 24)");
			}
		} else if (verb == "askweather") {
			a.verb = Verb::kAskWeather;
			a.on = n < 3 || a_words[3] == "held";
			if ((n != 2 && n != 3) || !Hex(a_words[1], a.ref) || !Hex(a_words[2], a.item) || (n == 3 && a_words[3] != "held" && a_words[3] != "once")) {
				return bad("askweather WORLD WEATHER [held|once]");
			}
		} else if (verb == "act" || verb == "react") {
			const bool        on = verb == "react";  // on an NPC: its id first
			const std::size_t at = on ? 2 : 1;
			a.verb = on ? Verb::kReact : Verb::kAct;
			const auto words = a_words.size();
			if (words <= at || words > at + 3 || (on && !Hex(a_words[1], a.ref)) || a_words[at].size() > Protocol::MAX_EVENT_NAME ||
				(words > at + 1 && (!Float(a_words[at + 1], a.value) || a.value < 0.0f || a.value > Protocol::STAGGER_MOST)) ||
				(words > at + 2 && (!Float(a_words[at + 2], a.way) || a.way < 0.0f || a.way >= 1.0f))) {
				return bad(on ? "react HEX EVENT [MAGNITUDE (0 to 2) [DIRECTION (0 to below 1)]]" : "act EVENT [MAGNITUDE (0 to 2) [DIRECTION (0 to below 1)]]");
			}
			a.event = std::string(a_words[at]);
			a.on = words > at + 1;
		} else if (verb == "hover") {
			a.verb = Verb::kHover;
			if (n != 1 || (a_words[1] != "up" && a_words[1] != "down")) {
				return bad("hover up|down");
			}
			a.on = a_words[1] == "up";
		} else if (verb == "npcrace") {
			a.verb = Verb::kNpcRace;
			if (n != 2 || !Hex(a_words[1], a.ref) || (a_words[2] != "0" && !Hex(a_words[2], a.item))) {
				return bad("npcrace HEX RACEHEX|0");
			}
		} else if (verb == "changed") {
			a.verb = Verb::kChanged;
			if (n != 2 || !Hex(a_words[1], a.ref) || a.ref == 0 || (a_words[2] != "on" && a_words[2] != "off")) {
				return bad("changed HEX on|off");
			}
			a.on = a_words[2] == "on";
		} else if (verb == "scene") {
			a.verb = Verb::kScene;
			bool ok = n >= 4 && n <= 4 + Protocol::MAX_SCENE_CAST && Hex(a_words[1], a.ref) && Hex(a_words[2], a.item) && Replay::detail::Number(a_words[3], a.count) &&
					  Replay::detail::Number(a_words[4], a.ammo) && a.count <= 0xFFFF && a.ammo <= 0xFFFF;
			for (std::size_t i = 5; ok && i < a_words.size(); ++i) {
				ok = Hex(a_words[i], a.ids.emplace_back());
			}
			if (!ok) {
				return bad("scene HEX QUESTHEX ROUND PHASE [NPCHEX ...]");
			}
		} else if (verb == "sceneover" || verb == "scenesilent") {
			a.verb = verb == "sceneover" ? Verb::kSceneOver : Verb::kSceneSilent;
			if (n != 1 || !Hex(a_words[1], a.ref)) {
				return bad("sceneover HEX, scenesilent HEX");
			}
		} else if (verb == "guard") {
			a.verb = Verb::kGuard;
			constexpr std::string_view kinds[]{ "ghost", "invulnerable", "essential" };
			const auto                 kind = n == 3 ? std::ranges::find(kinds, a_words[2]) : std::end(kinds);
			if (kind == std::end(kinds) || !Hex(a_words[1], a.ref) || (a_words[3] != "on" && a_words[3] != "off")) {
				return bad("guard HEX ghost|invulnerable|essential on|off");
			}
			a.index = static_cast<std::uint8_t>(kind - std::begin(kinds));
			a.on = a_words[3] == "on";
		} else if (verb == "mark") {
			a.verb = Verb::kMark;
			a.on = n == 2 && a_words[2] != "off";
			if (n != 2 || !Hex(a_words[1], a.ref) || a.ref == 0 || (a.on && (!Replay::detail::Number(a_words[2], a.count) || a.count > Protocol::MOST_MARK))) {
				return bad("mark HEX 0..31|off");
			}
		} else if (verb == "raise" || verb == "fell") {
			a.verb = verb == "raise" ? Verb::kRaise : Verb::kFell;
			const bool share = verb == "raise" && n == 2;
			if ((n != 1 && !share) || !Hex(a_words[1], a.ref) || a.ref == 0 || (share && (!Float(a_words[2], a.value) || !(a.value > 0.0f && a.value <= 1.0f)))) {
				return bad("raise HEX [SHARE] (more than 0 to 1), fell HEX");
			}
			if (!share) {
				a.value = 1.0f;
			}
		} else if (verb == "knock") {
			a.verb = Verb::kKnock;
			if (n != 1 || (a_words[1] != "push" && a_words[1] != "paralysis")) {
				return bad("knock push|paralysis");
			}
			a.on = a_words[1] == "paralysis";
		} else if (verb == "down") {
			a.verb = Verb::kDown;
			const auto what = n >= 1 ? a_words[1] : std::string_view{};
			const bool spot = what == "waiting" && (n == 5 || (n == 6 && a_words[6] == "shut")) && a_words[2] == "spot" && Points({ a_words.begin() + 2, a_words.begin() + 6 }, 1, a.points);
			if ((what != "waiting" && what != "gettingup" && what != "up") || (n != 1 && !spot)) {
				return bad("down waiting|gettingup|up, or down waiting spot X Y Z [shut]");
			}
			a.on = n == 6;
			a.flags = what == "up" ? 0 : what == "waiting" ? 1 : 2;  // DownRules::Said
		} else if (verb == "help") {
			a.verb = Verb::kHelp;
			if (n != 1 || !Replay::detail::Number(a_words[1], a.player) || a.player == 0) {
				return bad("help ID");
			}
		} else if (verb == "bring") {
			a.verb = Verb::kBring;
			if (n != 0) {
				return bad("bring");
			}
		} else if (verb == "rules") {
			using R = Protocol::Rules;
			a.verb = Verb::kRules;
			const bool    duels = n == 4 && a_words[4] == "duels";
			const bool    alone = n == 4 && a_words[4] == "norestart";
			const auto    on = n == 3 || duels || alone ? OnOff(a_words[1]) : std::nullopt;
			std::uint32_t difficulty = R::OWN_DIFFICULTY;
			if (!on || !Replay::detail::Number(a_words[2], a.count) || a.count < R::MIN_DOWN || a.count > R::MAX_DOWN ||
				(a_words[3] != "own" && (!Replay::detail::Number(a_words[3], difficulty) || difficulty > R::MAX_DIFFICULTY))) {
				return bad("rules on|off SECONDS DIFFICULTY|own [duels|norestart] (15 to 600 s, 0 to 5)");
			}
			a.on = *on;
			a.flags = duels ? 1 : alone ? 2 : 0;
			a.index = static_cast<std::uint8_t>(difficulty);
		} else if (verb == "duel") {
			using W = Protocol::DuelWord;
			a.verb = Verb::kDuel;
			const auto word = n == 0 ? std::string_view{} : std::string_view{ a_words[1] };
			a.index = static_cast<std::uint8_t>(word == "ask" ? W::kAsk : word == "yes" ? W::kYes : word == "no" ? W::kNo : W::kStop);
			if (word == "stop" ? n != 1 : ((word != "ask" && word != "yes" && word != "no") || n != 2 || !Replay::detail::Number(a_words[2], a.player) || a.player == 0)) {
				return bad("duel ask|yes|no ID, or duel stop");
			}
		} else if (verb == "blows") {
			a.verb = Verb::kBlows;
			const auto sound = [](float a_v) { return a_v >= 0.0f && a_v <= Protocol::BlowDamage::MOST; };
			if (n != 2 || !Float(a_words[1], a.value) || !Float(a_words[2], a.way) || !sound(a.value) || !sound(a.way)) {
				return bad("blows RIGHT LEFT");
			}
		} else if (verb == "sneakself") {
			a.verb = Verb::kSneakSelf;
			Point      p;
			const auto sound = [](float a_v) { return a_v >= -Protocol::SneakSelf::MOST && a_v <= Protocol::SneakSelf::MOST; };
			if (n < 4 || n > 6 || !Float(a_words[1], a.value) || !Float(a_words[2], p.x) || !Float(a_words[3], p.y) || !Float(a_words[4], p.z) || !sound(a.value) ||
				!sound(p.x) || !sound(p.y) || !sound(p.z)) {
				return bad("sneakself SKILL NOISE WEIGHT LIGHT [moving|running] [unseen]");
			}
			a.points = { p };
			auto next = std::size_t{ 5 };
			if (next <= n && (a_words[next] == "moving" || a_words[next] == "running")) {
				a.flags = Protocol::SneakSelf::kMoving | (a_words[next] == "running" ? Protocol::SneakSelf::kRunning : 0);
				++next;
			}
			if (next <= n && a_words[next] == "unseen") {
				a.flags |= Protocol::SneakSelf::kUnseen;
				++next;
			}
			if (next <= n) {
				return bad("sneakself SKILL NOISE WEIGHT LIGHT [moving|running] [unseen]");
			}
		} else if (verb == "seen") {
			a.verb = Verb::kSeen;
			float player = 0.0f;
			a.on = n == 3 && a_words[3] != "off";
			if (n != 3 || !Hex(a_words[1], a.ref) || !Float(a_words[2], player) || player < 1.0f || player != std::floor(player) || player > 255.0f ||
				(a.on && (!Float(a_words[3], a.value) || a.value != std::floor(a.value) || std::fabs(a.value) > Protocol::MAX_SNEAK_LEVEL))) {
				return bad("seen HEX ID LEVEL|off (-100 to 100)");
			}
			a.player = static_cast<std::uint32_t>(player);
		} else if (verb == "allies") {
			a.verb = Verb::kAllies;
			const auto on = n == 1 ? OnOff(a_words[1]) : std::nullopt;
			if (!on) {
				return bad("allies on|off");
			}
			a.on = *on;
		} else if (verb == "rest" || verb == "restdone") {
			a.verb = verb == "rest" ? Verb::kRest : Verb::kRestDone;
			if (n != 1 || !Float(a_words[1], a.value) || a.value < 0.0f || a.value > Protocol::MAX_REST_HOURS || (verb == "rest" && (a.value < 1.0f || a.value != std::floor(a.value)))) {
				return bad(verb == "rest" ? "rest HOURS (1 to 24)" : "restdone HOURS (0 to 24)");
			}
		} else if (verb == "restanswer") {
			a.verb = Verb::kRestAnswer;
			constexpr std::string_view words[] = { "no", "yes", "too" };  // Protocol::RestWord, from kNo
			const auto it = std::ranges::find(words, n == 1 ? a_words[1] : std::string_view{});
			if (it == std::end(words)) {
				return bad("restanswer yes|too|no");
			}
			a.flags = static_cast<std::uint8_t>(1 + (it - std::begin(words)));
		} else if (verb == "restall") {
			a.verb = Verb::kRestAll;
			constexpr std::string_view words[] = { "off", "no", "yes", "too" };  // Protocol::RestWord
			const auto it = std::ranges::find(words, n == 1 ? a_words[1] : std::string_view{});
			if (it == std::end(words)) {
				return bad("restall yes|too|no|off");
			}
			a.flags = static_cast<std::uint8_t>(it - std::begin(words));
		} else if (verb == "restself") {
			a.verb = Verb::kRestSelf;
			constexpr std::string_view words[] = { "free", "fight", "talk", "menu", "loading", "down" };  // Protocol::RestBlock
			const auto it = std::ranges::find(words, n == 1 ? a_words[1] : std::string_view{});
			if (it == std::end(words)) {
				return bad("restself free|fight|talk|menu|loading|down");
			}
			a.flags = static_cast<std::uint8_t>(it - std::begin(words));
		} else if (verb == "restbegin") {
			a.verb = Verb::kRestBegin;
			if (n != 0) {
				return bad("restbegin");
			}
		} else {
			a_why = std::format("no verb {}", verb);
			return std::nullopt;
		}
		return a;
	}

	// --relative 1: every point of at, goto, path, loop and waypoint is an offset from the bot's --x --y --z, so a lane can say
	// "200 units east of where it stands" without knowing where that is. Not layas's: that is how far one body lies from another already, wherever the bot is.
	// Nor sneakself's, which are no point at all: its noise, weight and light.
	inline void Offset(Action& a_action, const Point& a_from)
	{
		if (a_action.verb == Verb::kLayAs || a_action.verb == Verb::kSneakSelf) {
			return;
		}
		for (auto& p : a_action.points) {
			p = { p.x + a_from.x, p.y + a_from.y, p.z + a_from.z };
		}
	}
	inline void Offset(std::vector<Action>& a_actions, const Point& a_from)
	{
		for (auto& a : a_actions) {
			Offset(a, a_from);
		}
	}

	// The actions in time order, those of one time in the order given.
	inline void Sort(std::vector<Action>& a_actions)
	{
		std::stable_sort(a_actions.begin(), a_actions.end(), [](const Action& a_l, const Action& a_r) { return a_l.ms < a_r.ms; });
	}

	// A script's text, read (sorted). Empty actions with an error when a line is wrong.
	inline Parsed Parse(std::string_view a_text)
	{
		Parsed        out;
		std::size_t   lineNo = 0;
		std::uint32_t last = 0;
		while (!a_text.empty()) {
			const auto eol = a_text.find('\n');
			auto       line = a_text.substr(0, eol);
			a_text = eol == std::string_view::npos ? std::string_view{} : a_text.substr(eol + 1);
			++lineNo;
			if (const auto hash = line.find('#'); hash != std::string_view::npos) {
				line = line.substr(0, hash);
			}
			auto w = Replay::detail::Words(line);
			if (w.empty()) {
				continue;
			}
			const auto fail = [&](std::string_view a_why) {
				out.actions.clear();
				out.error = std::format("line {}: {}", lineNo, a_why);
				return out;
			};
			auto       time = w[0];
			const bool after = time.starts_with('+');
			if (after) {
				time.remove_prefix(1);
			}
			float seconds = 0;
			if (!Replay::detail::Number(time, seconds) || seconds < 0.0f || seconds > 86400.0f) {
				return fail("wants <seconds> <verb> [args...]");
			}
			const auto ms = static_cast<std::uint32_t>(std::lround(seconds * 1000.0f)) + (after ? last : 0);
			w.erase(w.begin());
			std::string why;
			auto        action = ParseAction(w, why);
			if (!action) {
				return fail(why);
			}
			action->ms = ms;
			last = ms;
			out.actions.push_back(std::move(*action));
		}
		if (out.actions.empty() && out.error.empty()) {
			out.error = "no actions";
		}
		Sort(out.actions);
		return out;
	}

	enum class FlagResult
	{
		kNotOurs,  // not a script flag (the bot's own: --server, --name...)
		kBad,      // ours, but its value is wrong
		kAdded,
	};

	// A bot flag that is an action, added to a_out (unsorted). Values split on ':' (fields) and ';' (points, each "X,Y,Z").
	//
	//   --at X,Y,Z  --goto X,Y,Z  --path X,Y,Z;X,Y,Z...  --loop X,Y,Z;X,Y,Z...  --run 1  --sneak 1  --sprint 1  --draw 1
	//   --sneak-until SECONDS  (sneaking off then)  --fall HEIGHT  (it comes in falling from that high)
	//   --jump-every SECONDS  --jump-at SECONDS  --swim on|under  --depth D  --mount HEX  --dismount-at SECONDS
	//   --hit-npc HEX:POINTS[:power|sneak|bash|spell...]  --hit-player ID:ATTACKERHEX:ITEMHEX:MAGNITUDE[:INDEX]
	//   --heal-player SECONDS:ID:ITEMHEX:MAGNITUDE[:INDEX]  --clock WORLDHEX:WEATHERHEX[:HOUR]
	//   --ask-weather SECONDS:WORLDHEX:WEATHERHEX[:held|once]  --end-weather-at SECONDS
	//   --claim HEX[:have|fight|follower]  --release HEX:SECONDS  --talk HEX  --leave-at SECONDS
	//   --rejoin-at SECONDS  --use HEX[:SECONDS[:ITEM[:COUNT]]]  --trap HEX:BASE:KIND:PHASE[:SECONDS]
	//   --take HEX:ITEM:COUNT[:SECONDS]  --put HEX:ITEM:COUNT[:SECONDS]
	//   --sit HEX:BASE  --getup-at SECONDS  --say HEX:SECONDS:TEXT  --chat SECONDS:TEXT  --fail-quest HEX:SECONDS
	//   --quest-stage HEX:STAGE:SECONDS
	//   --ready 1  --opening SECONDS
	//   --do SECONDS:VERB[:WORD...][;SECONDS:VERB...]   any lines of a script, ':' for a blank and ';' for a new line
	inline FlagResult FromFlag(std::string_view a_key, std::string_view a_value, std::vector<Action>& a_out)
	{
		const auto split = [](std::string_view a_text, char a_on) {
			std::vector<std::string_view> out;
			while (true) {
				const auto at = a_text.find(a_on);
				out.push_back(a_text.substr(0, at));
				if (at == std::string_view::npos) {
					return out;
				}
				a_text = a_text.substr(at + 1);
			}
		};
		const auto seconds = [](std::string_view a_text) -> std::optional<std::uint32_t> {
			float s = 0;
			if (!Replay::detail::Number(a_text, s) || s < 0.0f || s > 86400.0f) {
				return std::nullopt;
			}
			return static_cast<std::uint32_t>(std::lround(s * 1000.0f));
		};
		// The verb's words, at a time.
		const auto add = [&](detail::Words a_words, std::uint32_t a_ms = 0) {
			std::string why;
			auto        action = ParseAction(a_words, why);
			if (!action) {
				return FlagResult::kBad;
			}
			action->ms = a_ms;
			a_out.push_back(std::move(*action));
			return FlagResult::kAdded;
		};
		const auto points = [&](std::string_view a_verb) {
			detail::Words words{ a_verb };
			for (const auto point : split(a_value, ';')) {
				for (const auto coordinate : split(point, ',')) {
					words.push_back(coordinate);
				}
			}
			return add(words);
		};
		const auto fields = [&](std::string_view a_verb) {
			detail::Words words{ a_verb };
			for (const auto field : split(a_value, ':')) {
				words.push_back(field);
			}
			return add(words);
		};
		const auto at = [&](std::string_view a_verb) {
			const auto ms = seconds(a_value);
			return ms ? add({ a_verb }, *ms) : FlagResult::kBad;
		};
		// The verb's words after the time: SECONDS:field:field...
		const auto timed = [&](std::string_view a_verb) {
			const auto colon = a_value.find(':');
			const auto ms = colon == std::string_view::npos ? std::nullopt : seconds(a_value.substr(0, colon));
			if (!ms) {
				return FlagResult::kBad;
			}
			detail::Words words{ a_verb };
			for (const auto field : split(a_value.substr(colon + 1), ':')) {
				words.push_back(field);
			}
			return add(words, *ms);
		};
		const auto onOff = [&](std::string_view a_verb) { return add({ a_verb, a_value }); };

		if (a_key == "--at") {
			return points("at");
		} else if (a_key == "--goto") {
			return points("goto");
		} else if (a_key == "--path") {
			return points("path");
		} else if (a_key == "--loop") {
			return points("loop");
		} else if (a_key == "--run") {
			const auto on = detail::OnOff(a_value);
			return !on ? FlagResult::kBad : *on ? add({ "speed", "370" }) : FlagResult::kAdded;
		} else if (a_key == "--face") {
			return add({ "face", a_value });
		} else if (a_key == "--sneak") {
			return onOff("sneak");
		} else if (a_key == "--sneak-until") {
			const auto ms = seconds(a_value);
			return ms ? add({ "sneak", "off" }, *ms) : FlagResult::kBad;
		} else if (a_key == "--sprint") {
			return onOff("sprint");
		} else if (a_key == "--draw") {
			return onOff("draw");
		} else if (a_key == "--jump-every") {
			return add({ "jumpevery", a_value });
		} else if (a_key == "--level") {
			return add({ "level", a_value });
		} else if (a_key == "--jump-at") {
			return at("jump");
		} else if (a_key == "--fall") {
			return add({ "fall", a_value });
		} else if (a_key == "--swim") {
			return onOff("swim");
		} else if (a_key == "--depth") {
			return add({ "depth", a_value });
		} else if (a_key == "--mount") {
			return add({ "mount", a_value });
		} else if (a_key == "--dismount-at") {
			return at("dismount");
		} else if (a_key == "--hit-npc") {
			return fields("hit");
		} else if (a_key == "--hit-player") {
			return fields("hitplayer");
		} else if (a_key == "--heal-player") {
			return timed("healplayer");
		} else if (a_key == "--clock") {
			return fields("clock");
		} else if (a_key == "--ask-weather") {
			return timed("askweather");
		} else if (a_key == "--end-weather-at") {
			return at("endweather");
		} else if (a_key == "--claim") {
			return fields("claim");
		} else if (a_key == "--release") {
			const auto f = split(a_value, ':');
			const auto ms = f.size() == 2 ? seconds(f[1]) : std::nullopt;
			return ms ? add({ "release", f[0] }, *ms) : FlagResult::kBad;
		} else if (a_key == "--talk") {
			return add({ "talk", a_value });
		} else if (a_key == "--use") {
			const auto f = split(a_value, ':');
			const auto ms = f.size() > 1 ? seconds(f[1]) : std::optional<std::uint32_t>{ 0 };
			if (!ms || f.size() > 4) {
				return FlagResult::kBad;
			}
			const auto lent = f.size() > 2 ? std::format("{}{}{}", f[2], f.size() > 3 ? ":" : "", f.size() > 3 ? f[3] : std::string_view{}) : std::string{};
			return lent.empty() ? add({ "use", f[0] }, *ms) : add({ "use", f[0], lent }, *ms);
		} else if (a_key == "--trap" || a_key == "--take" || a_key == "--put") {
			// The verb's words, then the time it is said at (none: at once).
			detail::Words     words{ a_key.substr(2) };
			const std::size_t takes = a_key == "--trap" ? 4 : 3;
			auto              f = split(a_value, ':');
			const auto        ms = f.size() == takes + 1 ? seconds(f.back()) : std::optional<std::uint32_t>{ 0 };
			if (!ms || f.size() < takes || f.size() > takes + 1) {
				return FlagResult::kBad;
			}
			words.insert(words.end(), f.begin(), f.begin() + static_cast<std::ptrdiff_t>(takes));
			return add(words, *ms);
		} else if (a_key == "--ready") {
			return onOff("ready");
		} else if (a_key == "--opening") {
			return add({ "opening", a_value });
		} else if (a_key == "--sit") {
			return fields("sit");
		} else if (a_key == "--getup-at") {
			return at("getup");
		} else if (a_key == "--say") {
			const auto f = split(a_value, ':');
			const auto ms = f.size() == 3 ? seconds(f[1]) : std::nullopt;
			return ms ? add({ "say", f[0], f[2] }, *ms) : FlagResult::kBad;
		} else if (a_key == "--chat") {  // the text is all after the first ':'
			const auto colon = a_value.find(':');
			const auto ms = colon == std::string_view::npos ? std::nullopt : seconds(a_value.substr(0, colon));
			return ms ? add({ "chat", a_value.substr(colon + 1) }, *ms) : FlagResult::kBad;
		} else if (a_key == "--fail-quest") {
			const auto f = split(a_value, ':');
			const auto ms = f.size() == 2 ? seconds(f[1]) : std::nullopt;
			return ms ? add({ "failquest", f[0] }, *ms) : FlagResult::kBad;
		} else if (a_key == "--quest-stage") {
			const auto f = split(a_value, ':');
			const auto ms = f.size() == 3 ? seconds(f[2]) : std::nullopt;
			return ms ? add({ "queststage", f[0], f[1] }, *ms) : FlagResult::kBad;
		} else if (a_key == "--leave-at") {
			return at("leave");
		} else if (a_key == "--rejoin-at") {
			return at("rejoin");
		} else if (a_key == "--do") {
			std::string text{ a_value };
			std::ranges::replace(text, ':', ' ');
			std::ranges::replace(text, ';', '\n');
			auto parsed = Parse(text);
			if (!parsed.error.empty()) {
				return FlagResult::kBad;
			}
			a_out.insert(a_out.end(), parsed.actions.begin(), parsed.actions.end());
			return FlagResult::kAdded;
		}
		return FlagResult::kNotOurs;
	}
}
