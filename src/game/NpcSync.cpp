#include "game/ApocryphaRules.h"
#include "game/NpcSync.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/ActorEngine.h"
#include "game/CellKeep.h"
#include "game/CellLists.h"
#include "game/Bosses.h"
#include "game/Changes.h"
#include "game/Conversations.h"
#include "game/Crime.h"
#include "game/CopyBack.h"
#include "game/CopyHealth.h"
#include "game/Allies.h"
#include "game/Bodies.h"
#include "game/Damage.h"
#include "game/EntryHook.h"
#include "game/FightRules.h"
#include "game/Fights.h"
#include "game/Followers.h"
#include "game/HorseRules.h"
#include "game/HitWord.h"
#include "game/HitWordRules.h"
#include "game/Horses.h"
#include "game/Furniture.h"
#include "game/Guards.h"
#include "game/PairRules.h"
#include "game/Pairs.h"
#include "game/Reactions.h"
#include "game/Knocks.h"
#include "game/Gait.h"
#include "game/GameThread.h"
#include "game/Gear.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/MadeRules.h"
#include "game/Marks.h"
#include "game/Minds.h"
#include "game/MoveActions.h"
#include "game/NpcRules.h"
#include "game/Party.h"
#include "game/PeaceRules.h"
#include "game/PlaceRules.h"
#include "game/QuestFlags.h"
#include "game/QuestSync.h"
#include "game/OutOfSight.h"
#include "game/RaisedRules.h"
#include "game/RemotePlayers.h"
#include "game/Riding.h"
#include "game/Scenes.h"
#include "game/SharedRolls.h"
#include "game/SpaceRules.h"
#include "game/SpellRules.h"
#include "game/StandInPeace.h"
#include "game/StandInRules.h"
#include "game/StateBuffer.h"
#include "game/StoryLives.h"
#include "game/VtableHook.h"
#include "game/Water.h"
#include "net/FormsCommand.h"

#include <array>
#include <atomic>
#include <charconv>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

// Windows' headers name GetObjectA GetObject; BGSDefaultObjectManager's GetObject is meant here.
#ifdef GetObject
#	undef GetObject
#endif

namespace NpcSync
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Key = Protocol::NpcKey;

		constexpr auto SCAN_EVERY = 250ms;   // the loaded NPCs are looked over this often
		constexpr auto GEAR_EVERY = 1s;      // what an NPC we run wears is read this often, and sent when it changed
		constexpr auto FORGET_COPY = 10s;    // a copy with no state for this long, that nobody else runs, is forgotten
		constexpr auto RESPAWN_AFTER = 1s;   // a spawn's copy taken away is placed again no sooner than this
		// A copy's gear is read back this long after it was dressed (the game's equips may land a frame or two later), and
		// this often after that (its own scripts may change it).
		constexpr auto WEAR_CHECK_AFTER = 500ms;
		constexpr auto WEAR_CHECK_EVERY = 2s;
		// A mirrored copy holding a spell or a voice has the magicka it spent here given back this often (SpellRules::MagickaBack).
		constexpr auto MAGICKA_EVERY = 250ms;
		constexpr std::size_t MAX_PENDING_EVENTS = 512;
		// Skyrim.esm's keyword for people (every race a person is of has it).
		constexpr RE::FormID ACTOR_TYPE_NPC = 0x00013794;

		std::atomic<bool> active{ false };  // read by the hit sink
		std::uint32_t ourId = 0;
		std::uint32_t hostId = 0;

		// Every NPC this game has loaded and shares, whoever runs it (main thread).
		struct Loaded
		{
			RE::ActorHandle                  handle;
			RE::FormID                       id = 0;
			NpcRules::LeftSpawn              asLeft;  // a spawn of ours: as the last scan saw it
			NpcRules::Kind                   kind = NpcRules::Kind::kCreature;
			Clock::time_point                seen{};
			std::optional<Clock::time_point> unownedSince;
			std::optional<Clock::time_point> lastClaim;
			Clock::time_point                nextState{};
			bool                             alone = false;  // no friend was in its space at its last state
			std::optional<Clock::time_point> saidFollows;  // NpcRules::Facts::saidFollows
			std::optional<Protocol::NpcGear> sentGear;
			Clock::time_point                nextGear{};
			// Its health and death, while we run it (CopyHealth::Reporter; deathSent: its death went out).
			CopyHealth::Reporter             reporter;
			bool                             deathSent = false;
			std::optional<std::uint32_t>     life;  // a levelled one's, as it was last seen alive here (its death is of that one)
			std::uint32_t                    lastHitter = 0;  // the friend whose hit we applied last, and when
			Clock::time_point                lastHitAt{};
			std::optional<Clock::time_point> killMoveAt;  // last seen in a kill move
			PairRules::MoveOwner             killMoveBy;  // ... and whose it is (NamedKiller)
			struct MoveKill
			{
				std::uint32_t     by = 0;  // the player whose kill it is (0: nobody's)
				Clock::time_point until{};  // when it is killed here if the move did not do it
			};
			std::optional<MoveKill>          moveKill;    // a friend's kill move still plays here on it: it dies in it
			bool                             aliveUnrun = false;  // last seen alive while no other game ran it (a death here after is ours to say)
			bool                             deathOwed = false;    // it died in a cell our player left, not said yet (NpcRules::LeftBehind)
			bool                             raisedUnrun = false;  // raised here on purpose while another game ran it: asked for until it is ours
			std::uint64_t                    castsSent = 0;  // its graph's cast events said (SpellRules::CastEvent), while we ran it
			bool                             flying = false;  // the last state sent of it said it flies
			bool                             landing = false;  // ... and that it lands
			NpcRules::Crash                  crash;           // its body's fall, once it died flying
			std::optional<PlaceRules::Space> space;           // where the last scan saw it
		};
		std::map<Key, Loaded> loaded;
		// One place for each NPC (PlaceRules.h; main thread). Those we run that went out of our loaded world by themselves; what is
		// known of where each NPC another game ran is; and those whose place here our own quest made, which we ask for.
		struct AwayOne
		{
			RE::ActorHandle   handle;
			RE::FormID        id = 0;
			Clock::time_point nextState{};
		};
		std::map<Key, AwayOne>          away;
		std::map<Key, PlaceRules::Word> places;
		std::set<Key>                   sentHere;
		PlaceRules::Homes               homes;      // under homesLock; outlives the session until each is back, and is in the co-save
		std::mutex                      homesLock;  // (a load reads its record on a thread of its own)
		Clock::time_point               nextHomes{};
		PlaceRules::Stops               stops;      // under stopsLock: ours whose day stands still (PlaceRules::Word::Rests), and those owed it back
		std::mutex                      stopsLock;  // (as homesLock, and taken last: nothing else is locked under it)
		std::set<RE::FormID>            restAgain;  // under stopsLock: those of them awake for a save being written
		bool                            mayRest = false;  // every way the game writes a save is one that wakes them first (SaveCall)
		std::atomic<Clock::rep>         stageMade{ 0 };  // when a quest's stage was last made here
		std::set<Key>                   placeOwed;  // to be put where its last runner had it, and not yet: not asked for from here meanwhile
		NpcRules::LeftBehind  leftBehind;  // the load order's NPCs still in the engine's buffer, in a cell our player left
		// Our own spawns (a summon of our player's) gone from `loaded` because our engine deleted them, not unloaded: their
		// release says so (ClaimWhy::kGone, protocol 45), so the others' copies go at once. Filled by Scan, sent by Frame.
		std::set<Key> deletedSpawns;
		// Our own spawns that only unloaded, or were of the world before a load: watched, for one deleted later ends then
		// (NpcRules::LeftSpawns, by form id). endedSpawns: those ends, said by Frame before anything is said of the next one.
		NpcRules::LeftSpawns<std::uint32_t> leftSpawns;  // by native handle; 0: none
		std::set<Key>                       endedSpawns;
		// The numbers of the states of every NPC we ran this session (not forgotten with its loaded entry).
		NpcRules::Sequences sequences;
		// Who runs each NPC, as the server said (0 is never kept: nobody).
		std::map<Key, std::uint32_t> owners;
		Clock::time_point            nextScan{};

		// The copies of NPCs other games run that this game knows states of. The hook reads them, so under copyLock.
		struct Copy
		{
			NpcRules::Feed        feed;  // whose states it holds
			std::uint32_t         base = 0;
			NpcRules::KeyHolder   holder;
			bool                  replace = false;  // its key is another NPC's now: the actor placed for the old one goes (TendCopies)
			// The actor here is no longer its key's NPC, though it may stand here yet (our player's container menu shows it): nothing
			// done to it is done to that NPC, nor the other way round.
			[[nodiscard]] bool    OldBody() const { return gone || replace; }
			StateBuffer::Buffer   buffer;
			Gait::Shown           shown;
			Gait::Told            told;  // the graph that was told it
			Gait::Air             air;  // how it goes up and down while off the ground
			NpcRules::ActionQueue actions;
			NpcRules::Mode        mode = NpcRules::Mode::kSilent;
			bool                  mirror = false;  // the hook moves it now
			std::optional<Protocol::PlayerState> still;  // where it stands while it is something else in its runner's game (Stand)
			Clock::time_point     nextCellCheck{};  // when a mirrored copy is next checked to be in the cell under it (CellKeep.h)
			Clock::time_point     nextFarSnap{};    // when a far copy loaded here may next be placed at its runner's (NpcRules::FarSnaps)
			RE::FormID            actorId = 0;     // the actor that shows it here (0: none)
			RE::ActorHandle       handle;
			bool                  spawned = false;  // that actor is one this game placed (a spawn's copy)
			// that actor is our own NPC, made here as the game ran, that shows a friend's made NPC (its twin: MadeRules.h);
			// never placed, never taken out, only let go of
			bool                  twin = false;
			Clock::time_point     placedAt{};
			RE::FormID            placedBase = 0;  // the base of the actor we placed, as the game made it
			Clock::time_point     placeAfter{};
			RE::FormID            leftId = 0;  // the copy that left with its cell while it showed this NPC (CopyBack.h); 0: none, or another shows it since
			std::optional<Clock::time_point> comesSince;  // since when that one is made again, its cell still loading (CopyBack::Awaited)
			bool                  cellOwed = false;  // placed far off, and could not be moved into the cell under it yet (CellKeep::Keep)
			bool                  takenUp = false;  // the actor came back so, and its runner's states have not moved it yet (NpcRules::SpawnLeaves)
			// a body owed: taken out for a save (BeforeSave), or left behind by our player
			// (NpcRules::OwesBody). Placed again where it lay (NpcRules::PlacesBody). Its runner sends no states of a body, so it is
			// never mirrored back; the rig saw a spawn's searched body gone for good after a save.
			std::optional<Protocol::PlayerState> bodyAt;
			std::optional<Protocol::PlayerState> bodyLies;  // where the copy we placed lies dead, at the last look (none: it is not dead)
			bool                  bodyBack = false;  // placed again as that body and not dead here yet (NpcRules::BODY_BACK_WAIT)
			bool                  asBody = false;    // that actor was placed as a body: with no scripts, and its kill counts nowhere (NpcRules::TakesScripts)
			// Its key is another NPC's now, or the world is another: no body of the old one is owed, nor is its copy taken up again.
			void NoBody()
			{
				leftId = 0;
				comesSince.reset();
				bodyAt.reset();
				bodyLies.reset();
				bodyBack = false;
			}
			std::optional<Protocol::NpcGear> gear;
			bool                  geared = false;
			std::size_t           gearLacks = 0;  // what its last dressing counted missing (PlanGear)
			std::uint8_t          handRedresses = 0;  // dressed again for this gear as its hands held other than its runner's (NpcRules::RedressesHands)
			std::optional<NpcRules::GearShown> wears;  // its gear read back after it was dressed (none: not yet)
			NpcRules::Dressing    dressing;  // a body is not dressed; dressed again once it stands
			bool                  opened = false;  // its activation block lifted as a body (NpcRules::BlocksAgain)
			bool                  pressable = false;  // ... or as a friend's living horse, for our player's press (Horses::MayPress)
			bool                  gone = false;    // a spawn its runner's engine deleted (protocol 45): it goes at once, a body too
			Clock::time_point     nextWearCheck{};
			bool                  saidLook = false;
			std::string           saidWhyNone;  // why it is not shown here, as last logged (a load-order NPC's)
			std::optional<Clock::time_point> comingSince;  // since when our own is about to be drawn (NpcRules::OURS_WAITS)
			Protocol::PlayerState lastDrawn;
			bool                  hasDrawn = false;
			std::uint64_t         waitPlaced = 0;  // frames placed while the furniture held it only waiting by, far off its runner (NpcRules::FurnitureHolds)
			std::uint64_t         drawn = 0;
			std::uint64_t         played = 0;   // runner's events its graph took
			std::uint64_t         refused = 0;  // runner's events its graph turned away
			std::uint64_t         walkRefused = 0;  // the walk's own events (Gait.h) its graph turned away
			WaterRules::SwimTold  swimTold;         // what its graph has taken of the swims below
			EngineDrive::HandBack handBack;         // how far a pair's end left it off its place
			std::uint64_t         swimTaken = 0;    // the engine's swim starts and stops SetSwimming made (Water::SwimPlaced)
			std::uint64_t         swimRefused = 0;  // ... of those, the actions not performed
			std::uint64_t         swimNone = 0;     // ... and those the game's data has none for (a cow's: WaterRules::SwimAnswer)
			std::uint64_t         refloats = 0;  // the engine's update moved it off the height it is shown at (RemotePlayers::OffDepth)
			float                 drift = 0.0f;  // the engine's last update's move off its height while swimming
			std::string           lastRefused;
			NpcRules::RecentNames refusedRecent;       // the last few of them (the dev reply's refusedLast=)
			std::uint64_t         refusalsLogged = 0;  // of them, logged with its graph state (NpcRules::RefusalsToLog)
			// Its weapon drawn or put away as its runner's state says (StandInRules::DrawFix, DrawWeaponMagicHands, as a
			// stand-in's), for when its runner's own draw event never reached its graph or was turned away there.
			StandInRules::DrawFix drawFix;
			// Spells (SpellRules.h): another game runs its NPC (the effect hook refuses what such a copy makes); it holds a
			// spell or a voice (its magicka is kept up while mirrored); its runner's cast events its graph took and turned
			// away, and the last cast it played; the magicka given back.
			bool                  othersRun = false;
			bool                  holdsMagic = false;
			std::uint64_t         castsPlayed = 0;
			std::uint64_t         castsRefused = 0;
			std::string           lastCast;
			float                 magickaBack = 0.0f;
			// A flyer's (NpcRules::Crash, Protocol::NpcGraph): its runner's latest graph values, and when a state last said its
			// body crashes (its runner's death is held meanwhile: NpcRules::HoldsDeath).
			Protocol::NpcGraph               graph;
			std::optional<Clock::time_point> crashAt;
			std::optional<Clock::time_point> flyingAt;  // when a state last said it flies
			std::uint64_t                    crashStates = 0;
			NpcRules::FlightMend             flightMend;  // a landing or a take-off it missed
			RE::FLY_STATE                    flew = RE::FLY_STATE::kNone;  // its fly state last tick (LandCopies)
			Clock::time_point                nextFlightLog{};              // UpdateCopy
		};
		std::mutex                                copyLock;
		std::map<Key, Copy>                       copies;
		std::unordered_map<RE::Actor*, Key>       copyByActor;
		std::uint64_t                             refusalsLoggedAll = 0;  // under copyLock: copies' turned-away events logged this session

		// The graph events of the NPCs we run, as the hook heard them (any thread).
		struct Heard
		{
			RE::FormID    id = 0;
			std::uint32_t sentMs = 0;
			std::string   event;
			std::optional<Protocol::Stagger> stagger;  // a stagger's size and way (Reactions::StaggerOf)
		};
		std::mutex                    eventLock;
		std::unordered_set<RE::FormID> runIds;  // the actors whose events are kept: those we run
		std::vector<Heard>            heard;
		std::atomic<std::size_t>      recording{ 0 };
		std::atomic<std::uint64_t>    eventsLost{ 0 };
		std::atomic<std::uint64_t>    heldActionsDropped{ 0 };  // a copy's runner's actions dropped while a pair held it (Pairs::Held)
		std::uint64_t                 pairActionsSent = 0;      // events of a pair's (PairRules::PairEvent) sent as an NPC's actions: none should be

		// The last moment our player fought each actor: a blow either way, or its combat target was our player (any thread).
		std::mutex                                   fightLock;
		std::unordered_map<RE::FormID, Clock::time_point> fights;
		// Our player's last hit on each actor, from its hit event (under fightLock): what a drop on a copy is judged by.
		std::unordered_map<RE::FormID, CopyHealth::OurHit> ourHits;
		// Our player's last blow on each actor (under fightLock), its fight for FIGHT_HOLD: a copy's blow lands on our player
		// only when it fights them here (PlayerHitRules::CopyBlowLands); its own blow on us does not make it our fight.
		std::unordered_map<RE::FormID, Clock::time_point> struck;

		// ---- health and deaths (docs/DESIGN.md, "NPC health and deaths"; main thread) ----
		std::map<Key, CopyHealth::Copy>  health;  // each copy's (CopyHealth.h), by its NPC
		CopyHealth::Counts               healthCounts;
		std::uint64_t                    healthLooks = 0;  // looks over every copy so far (TendCopyHealth), a world's going counted as one
		std::uint32_t                    hitSeq = 0;      // our hits on copies, numbered for the session
		Protocol::NpcHitAnswers          answersOwed;     // to friends' hits on NPCs we run: sent next frame, before healths
		std::set<Key>                    hitApplied;      // NPCs we run whose health goes out at once (a friend's hit applied)
		CopyHealth::SessionDead          theDead;         // every NPC the session has dead
		auto&                            sessionDead = theDead.dead;  // its runner's word, and how
		auto&                            ourDeaths = theDead.ours;    // of those, the ones this game said
		// Raised dead (docs/DESIGN.md, "Raised dead"; RaisedRules.h; main thread).
		struct OurUp
		{
			RE::ActorHandle      handle;
			RE::FormID           id = 0;
			RaisedRules::Ours    rules;
			CopyHealth::Reporter reporter;
			bool                 said = false;
			bool                 alone = false;  // it lives in another game: up in our world only, no word of it goes out
			std::uint32_t        life = 0;       // whose body it is (Roll::life)
		};
		std::map<Key, OurUp> ourUps;    // up by our player's spell, or one of an NPC we run
		std::set<Key>        wereUp;    // those of this world, fallen since too: no fall of theirs is a death to say
		std::vector<Key>     ourDowns;  // up as their world went (a load): said down next frame
		bool                 upsAsked = false;   // the server was told that this game reads of them
		bool                 upsPassed = false;  // and passes them on
		struct TheirUp
		{
			std::uint32_t                    player = 0;
			std::optional<Clock::time_point> noStatesSince;
			bool                             waitsForMenu = false;  // said once: our player looks into the body
		};
		std::map<Key, TheirUp> theirUps;  // up by a friend's
		struct Stood
		{
			RE::ActorHandle handle;
			RE::FormID      id = 0;
			bool            placed = false;  // a copy placed for it, not our own body
			bool            unseen = false;  // our own, lying out of sight while it is elsewhere with its caster
			bool            inSave = false;  // written dead into a save: up again next frame
		};
		std::map<Key, Stood> stood;  // the actors here that show those
		constexpr std::size_t          MAX_STOOD_IDS = 512;
		PeaceRules::IdSet<MAX_STOOD_IDS> stoodIds;  // ... for the hooks on any thread (NoteStood)
		std::vector<Key>                 deathsSaid;      // said since Bodies last took them (TakeDeathsSaid)
		std::vector<Protocol::NpcDeath>  diedBefore;      // hosting: deaths heard of whom our save had dead already, and since when (not sent yet)
		auto&                            deadHere = theDead.here;     // the session's dead killed here, since the world loaded
		StoryLives::Left                 storyLeft;                   // the session's dead that live on here, by the load order's id: leaders of a story that is each world's own
		NpcRules::StoppedClock           stoppedClock;    // how long a menu has had our world stand still
		std::mutex                       raiseLock;
		CopyHealth::Raises               raises;          // under raiseLock: deliberate raises seen here (ResurrectHook, the scan)

		// Counts for the developer channel.
		struct Counts
		{
			std::uint64_t claims = 0, granted = 0, refused = 0, released = 0, hands = 0, handedInMenu = 0, letGo = 0, graphsReset = 0;
			std::uint64_t landingsTold = 0, landingsForced = 0;  // of copies that flew while their runners stood (LandCopies)
			std::uint64_t takeOffsTold = 0, takeOffsForced = 0;  // ... and that stood while they flew
			std::uint64_t landingsEnded = 0;                     // of NPCs taken over as they landed (TendTakenLandings)
			std::uint64_t statesSent = 0, statesIn = 0, actionsSent = 0, actionsIn = 0, echoesSkipped = 0, gearSent = 0, gearIn = 0, gearMissing = 0, gearSkipped = 0, gearTakenOff = 0;
			std::uint64_t spawnsEnded = 0, spawnsGone = 0;  // our spawns our engine deleted, said; friends' said so, heard
			std::uint64_t spawnsEndedLate = 0;  // our spawns let go of first, their end seen and said after
			std::uint64_t keysReused = 0;  // copies taken away because their spawn's id was given to another NPC
			std::uint64_t spawnsPlaced = 0, spawnsTaken = 0, spawnsBack = 0, bodiesOpened = 0, bodiesClosed = 0, unshared = 0, lookDiffers = 0;
			std::uint64_t fallbackSilent = 0, fallbackElsewhere = 0, fallbackFar = 0, fallbackTalking = 0;
			// Flyers shot down (NpcRules::Crash): bodies we ran followed to where they lay still; crash states of others' came.
			std::uint64_t crashes = 0, crashStatesIn = 0;
			// Mirrored copies moved into the cell under them (CellKeep.h), and copies in the saddle whose mount was moved.
			std::uint64_t recelled = 0, recelledMounts = 0;
			// Far copies loaded here placed where their runners have them (NpcRules::FarSnaps).
			std::uint64_t farSnaps = 0;
			// Our own put where their runner has them; those we run that went away by themselves, still run here (PlaceRules.h).
			std::uint64_t placesTaken = 0, wentAway = 0;
			// Our player's commanded actors (its process' list) at the last scan, and of those, how many neither process list held.
			std::size_t ourCommanded = 0, ourCommandedOutside = 0;
			// A friend's hits on NPCs we run: came, applied; the healths and deaths we said and heard; NPCs killed as
			// they loaded for the session's word; copies set to a share.
			std::uint64_t ownBlowsSaid = 0;  // our player's blows on NPCs we run, said as our own applied answers
			std::uint64_t hitsIn = 0, hitsApplied = 0, healthsSent = 0, healthsIn = 0, deathsSent = 0, deathsIn = 0, killsOnLoad = 0, healthSets = 0;
			std::uint64_t nextLives = 0;      // the session's dead their cell brought back, here or in a friend's game (NextLives)
			std::uint64_t sessionRaises = 0;  // the session's dead raised on purpose here (CopyHealth::Raises)
			// Spells (SpellRules.h): a copy's voice readied as its runner's, or not known here; magicka given back to copies
			// (times); actors a stand-in or another game's NPC's copy made here, ended by their effect's dispel or taken out.
			// madeEnded: found (each once); madeDispelled: its making effect dispelled (each try that found one);
			// madeRemoved: a runtime one handed to the way out (RemotePlayers::TakeOut); madeRaised: a load-order one (a
			// raised corpse of the world, a thrall), never deleted. madeQuiet: a summon ended with no death (released,
			// its effect ended naming no actor, then taken out: SpellRules, step 0); counted in madeRemoved too. handRedresses: a copy dressed again as its hands
			// held other than its runner's (NpcRules::RedressesHands).
			std::uint64_t voicesSet = 0, voicesLacked = 0, magickaTopUps = 0, madeEnded = 0, madeDispelled = 0, madeRemoved = 0, madeRaised = 0, madeQuiet = 0, handRedresses = 0;
		};
		Counts counts;
		// A copy's effects refused by kind (SpellRules::CopyMagic; any thread: the effect hook), and whether they are
		// (`npcs spells refuse off`: the rig lets one through to see the scan end what it made).
		std::array<std::atomic<std::uint64_t>, static_cast<std::size_t>(SpellRules::CopyMagic::kCount)> copyMagicRefused{};
		std::atomic<bool>                                                                               refuseCopyMagic{ true };
		bool                                                                                            magicHookAsked = false;
		// The copies of NPCs another game runs, by form id, for the effect hook on any thread (no lock: PeaceRules::IdSet,
		// written by TendCopies when the copies change). Far above any scene's; past it, the rest are not judged (said once).
		constexpr std::size_t                                                                           MAX_COPY_IDS = 512;
		PeaceRules::IdSet<MAX_COPY_IDS>                                                                 othersCopyIds;
		PeaceRules::IdSet<MAX_COPY_IDS>                                                                 storyCopyIds;   // ... the ones of our own world that are leaders of a story each world has to itself (StoryLives.h; NoteStory)
		PeaceRules::IdSet<MAX_COPY_IDS>                                                                 storyGuardedIds;  // ... of them, those essential here at some time of this session
		PeaceRules::IdSet<MAX_COPY_IDS>                                                                 placedCopyIds;  // of them, the copies placed for NPCs of the load order (NpcRules::WhoShows) and the bodies placed again (Copy::asBody)
		PeaceRules::IdSet<MAX_COPY_IDS>                                                                 followingIds;  // the copies that follow their runners (Copy::mirror): Adrift
		// This thread places a copy for an NPC of the load order, or a body again: its base, and whether the scripts of that base were kept off
		// it yet (ScriptsHook).
		struct Placing
		{
			const RE::TESForm* base = nullptr;
			bool               kept = false;
		};
		thread_local Placing placingOurs;
		bool                 scriptsHooked = false;  // main thread; false: no such copy is placed
		// This thread kills a copy on its runner's (or the session's) word: the kill hook lets it through (KillHook).
		thread_local bool killingOnWord = false;
		class OnWord
		{
		public:
			OnWord() { killingOnWord = true; }
			~OnWord() { killingOnWord = false; }
			OnWord(const OnWord&) = delete;
			OnWord& operator=(const OnWord&) = delete;
		};
		std::vector<std::uint32_t>                                                                      othersCopyList;
		bool                                                                                            saidCopyIdsFull = false;
		// Actors a stand-in or a copy made here, on their way out (SpellRules::NextMade): when their effect's dispel was
		// last tried, whether it found one, and whether a runtime one was handed to the way out.
		struct MadeEnding
		{
			std::optional<Clock::time_point> triedAt;
			bool                             dispelled = false;
			bool                             takenOut = false;
		};
		std::unordered_map<RE::FormID, MadeEnding>                                                       madeEnding;
		Clock::time_point                                                                               nextMagicka{};
		// What `npcs spells arm` taught an NPC we run (its form id, the spell's), taken back by `arm ... 0`.
		std::set<std::pair<RE::FormID, RE::FormID>>                                                    armTaught;

		// ---- run-time NPCs (MadeRules.h, common/MadeBook.h; docs/DESIGN.md "Run-time NPCs"; main thread) ----
		// The NPCs our game made as it ran that nobody commands, by their id: said to the server, shared as our spawn, or
		// the twin of a friend's.
		struct OurMade
		{
			RE::ActorHandle  handle;
			MadeRules::Ours  rules;
			bool             saidNoSource = false;  // logged once: it can't be said (no race, nowhere)
		};
		std::map<RE::FormID, OurMade> ourMade;
		// What made each made NPC of a friend's (kNpcMades), and when nobody ran it and no copy stood here since.
		struct TheirMade
		{
			Protocol::MadeSource             source;
			std::optional<Clock::time_point> unusedSince;
		};
		std::map<Key, TheirMade> theirMade;
		// Copies we placed of a friend's made NPC, ours since its maker let go of it while it stood here (MadeRules::
		// LetGo::kAdopt): placed by this game, so taken out before every save, when it leaves our loaded world, and at the
		// session's end, as a copy is.
		struct Adoptee
		{
			RE::ActorHandle handle;
			RE::FormID      base = 0;  // of the actor as it was placed (RemotePlayers::PutBy)
		};
		std::map<RE::FormID, Adoptee> adopted;
		// The copy we placed of a friend's horse that our player has borrowed (Horses), and those given back that aren't out of
		// our world yet (our player gets off first): nobody's, and said gone.
		struct Borrowing
		{
			RE::ActorHandle   handle;
			RE::FormID        id = 0;
			RE::FormID        base = 0;
			Clock::time_point placedAt{};
		};
		std::optional<Borrowing>              borrowing;
		std::map<RE::FormID, RE::ActorHandle> givenBack;
		std::vector<Protocol::NpcMade>        madeToSay;  // said with the next frame's messages
		struct MadeCounts
		{
			std::uint64_t said = 0, shared = 0, twins = 0, waits = 0, paired = 0, unpaired = 0, copiesReplaced = 0, adopted = 0, adoptedOut = 0, gone = 0, theirsGone = 0,
						  theirsHeard = 0, noSource = 0, staleAnswers = 0;
		};
		MadeCounts madeCounts;

		// ---- the graph's names (a BSFixedString takes the game's string cache's lock) ----
		const RE::BSFixedString& Name(std::string_view a_text)
		{
			static std::mutex                                            namesLock;
			static std::map<std::string, RE::BSFixedString, std::less<>> names;
			std::scoped_lock                                             l{ namesLock };
			auto                                                         it = names.find(a_text);
			if (it == names.end()) {
				it = names.emplace(std::string{ a_text }, RE::BSFixedString{ a_text }).first;
			}
			return it->second;
		}

		// A body a spell or an effect has up again for a while (Raise Zombie, Dead Thrall, Reanimate Corpse, the Vampire
		// Lord's raise: life state kReanimate): its caster's summon, which ends as ash, never the NPC living again. The
		// session's dead are never killed again for it, and its runner never says it lives (CopyHealth::DeadHere).
		bool Reanimated(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			return state && state->GetLifeState() == RE::ACTOR_LIFE_STATE::kReanimate;
		}

		// Game hours since the engine killed it, by its own note (whole hours; written by the kill, +6AAFA5, read by GetTimeDead,
		// +3387C0); 0: a moment ago, or it does not say.
		std::uint32_t DeadFor(RE::Actor* a_actor)
		{
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			const auto calendar = RE::Calendar::GetSingleton();
			const auto hours = process && calendar && process->deathTime > 0.0f ? std::floor(calendar->GetDaysPassed() * 24.0f) - process->deathTime : 0.0f;
			return hours > 0.0f && hours < 1.0e9f ? static_cast<std::uint32_t>(hours) : 0;
		}

		std::uint32_t LifeOf(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			return state ? std::to_underlying(state->GetLifeState()) : RaisedRules::LIFE_DEAD;
		}

		// The engine's setter of the life state (hooked below, which lets these two pass): SE 1.7.104 +693200; 1.5.97 +5EDEF0.
		void SetLife(RE::Actor* a_actor, std::uint32_t a_life)
		{
			using SetFn = void(RE::Actor*, std::uint32_t);
			static REL::Relocation<SetFn> set{ REL::RelocationID(36604, 37612) };  // +693200; SE +5EDEF0
			set(a_actor, a_life);
		}

		// A raised body's copy lies again. Not killed: the engine's kill (+6A9E50, ID 37896; SE +603B30, 36872) tells every
		// quest and script of a death, which this NPC had long ago, and counts it. The state goes from 4 to 2 as the engine
		// itself puts one down that loads (+69A5A0, 37652), and it drops as the engine drops a body whose spell ended (+671DC0,
		// 37186, called by the effect's end, +5DAA70, 34751; SE +5CED30, 36207, and +55B440, 33951). Nothing it carries is touched.
		void LayDown(RE::Actor* a_actor)
		{
			ActionLog::Did("stop the combat of", a_actor);
			a_actor->StopCombat();
			SetLife(a_actor, RaisedRules::LIFE_DEAD);
			if (a_actor->Is3DLoaded()) {
				struct Drop
				{
					void* target = nullptr;
					bool  animated = true;
					bool  variables = true;
					bool  unk0A = true;
				} drop;
				using DropFn = void(RE::Actor*, Drop*);
				static REL::Relocation<DropFn> fall{ REL::RelocationID(36207, 37186) };  // +671DC0; SE +5CED30
				fall(a_actor, &drop);
			}
		}

		// The engine's resurrect takes one off the count of a unique NPC's deaths (+678560, ID 37321; SE +5D5290, 36331: its base's
		// unique flag asked), which quests read. A body raised by a spell stays counted, as the effect itself leaves it: the
		// flag is off for the call alone.
		class StaysCounted
		{
		public:
			explicit StaysCounted(RE::Actor* a_actor)
			{
				const auto npc = a_actor ? a_actor->GetActorBase() : nullptr;
				if (npc && npc->actorData.actorBaseFlags.all(RE::ACTOR_BASE_DATA::Flag::kUnique)) {
					base = npc;
					base->actorData.actorBaseFlags.reset(RE::ACTOR_BASE_DATA::Flag::kUnique);
				}
			}
			~StaysCounted()
			{
				if (base) {
					base->actorData.actorBaseFlags.set(RE::ACTOR_BASE_DATA::Flag::kUnique);
				}
			}
			StaysCounted(const StaysCounted&) = delete;
			StaysCounted& operator=(const StaysCounted&) = delete;

		private:
			RE::TESNPC* base = nullptr;
		};

		// ---- the engine's resurrect: Actor::Resurrect, hooked in Character's vtable (any thread) ----
		// Papyrus's Actor.Resurrect and the console's `resurrect` both end in it. A dead actor raised through it while its 3D
		// is loaded is noted (CopyHealth::Raises): the scan has it as a deliberate raise, the session's, in whichever game,
		// never killed again for the session's death. Our own raise of a copy (its runner's NPC lives) is not one.
		using ResurrectFn = void (*)(RE::Actor*, bool, bool);
		constexpr std::size_t      RESURRECT_INDEX = 0xAB;  // Actor::Resurrect
		ResurrectFn                originalResurrect = nullptr;
		std::atomic<std::uint64_t> raisesHooked{ 0 };
		thread_local bool          ourRaise = false;
		class OurRaise
		{
		public:
			OurRaise() { ourRaise = true; }
			~OurRaise() { ourRaise = false; }
			OurRaise(const OurRaise&) = delete;
			OurRaise& operator=(const OurRaise&) = delete;
		};

		void ResurrectHook(RE::Actor* a_this, bool a_resetInventory, bool a_attach3D)
		{
			if (a_this && !ourRaise && a_this->IsDead() && a_this->Is3DLoaded() && !a_this->IsPlayerRef()) {
				++raisesHooked;
				std::scoped_lock l{ raiseLock };
				raises.Hooked(a_this->GetFormID(), Clock::now());
			}
			originalResurrect(a_this, a_resetInventory, a_attach3D);
		}

		// ---- the engine's life state setter, hooked at its start (any thread) ----
		// Papyrus's SetRestrained (+A02B20, ID 54760; SE +94CF10, 53936), SetDontMove (+A02B60, 54761; SE +94CF50, 53937) and
		// SetUnconscious (+A02CA0, 54763; SE +94D090, 53939), and the console's first and last, set the life state whatever it was
		// (+687B40, 37488, +687BA0, 37489, +687B10, 37487; SE +5E32D0, 36489, +5E3330, 36490, +5E32A0, 36488), of a dying or
		// dead actor too: it stands up, and a death not finished is never told to its quest. In a
		// session the NPCs another player killed die here as they load, just as their quest restrains them, so in a session
		// the state of a dying or dead one stays (CopyHealth::StaysDead). No other caller of the setter asks for one of those
		// three states (all 34 calls read; SE too). Never our player: Downed has their life state.
		using LifeStateFn = void (*)(RE::Actor*, std::uint32_t);
		constexpr std::array<std::uint8_t, 5> LIFE_STATE_START{ 0x48, 0x8B, 0xC4, 0x55, 0x56 };     // mov rax, rsp; push rbp; push rsi (Skyrim SE 1.7.104)
		constexpr std::array<std::uint8_t, 5> LIFE_STATE_START_SE{ 0x40, 0x55, 0x53, 0x56, 0x57 };  // push rbp; push rbx; push rsi; push rdi
		LifeStateFn                originalLifeState = nullptr;
		std::atomic<std::uint64_t> keptDead{ 0 };
		constexpr std::uint64_t    KEPT_DEAD_SAID = 64;  // logged that often a launch: a script can ask every frame

		void LifeStateHook(RE::Actor* a_this, std::uint32_t a_state)
		{
			if (active && a_this && !a_this->IsPlayerRef()) {
				const auto state = a_this->AsActorState();
				const auto now = state ? std::to_underlying(state->GetLifeState()) : 0u;
				if (CopyHealth::StaysDead(now, a_state)) {
					if (++keptDead <= KEPT_DEAD_SAID) {
						logs::info("NPCs: {:08X} stays dead: a script asked for life state {} while it was {}", a_this->GetFormID(), a_state,
							now == CopyHealth::LIFE_DEAD ? "dead" : "dying");
					}
					return;
				}
			}
			originalLifeState(a_this, a_state);
		}

		// ---- the graph event hook: IAnimationGraphManagerHolder::NotifyAnimationGraph of every Character ----
		// The holder's vtable in Character's is its fourth (VTABLE_Character[3]: TESObjectREFR's bases are TESForm,
		// BSHandleRefObject, BSTEventSink<BSAnimationGraphEvent>, IAnimationGraphManagerHolder); slot 1 is the notify.
		// Every event an NPC's AI sends its graph goes through it, on whatever thread sends it.
		using NotifyFn = bool (*)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&);
		NotifyFn originalNotify = nullptr;

		bool NotifyHook(RE::IAnimationGraphManagerHolder* a_this, const RE::BSFixedString& a_event)
		{
			if (Pairs::KeptFromAttacker(static_cast<RE::TESObjectREFR*>(a_this)->GetFormID(), a_event.c_str()) ||
				RemotePlayers::HoldsOffSheathe(static_cast<RE::TESObjectREFR*>(a_this), a_event.c_str()) ||
				RemotePlayers::KeepsDriven(static_cast<RE::TESObjectREFR*>(a_this), a_event.c_str())) {
				return false;
			}
			const bool taken = originalNotify(a_this, a_event);
			Pairs::Answered(static_cast<RE::TESObjectREFR*>(a_this)->GetFormID(), a_event.c_str(), taken);
			RemotePlayers::TraceEvent(static_cast<RE::TESObjectREFR*>(a_this), a_event.c_str(), taken);
			// A copy's hit reaction our player may have caused, kept for its runner (Reactions; it filters the rest).
			if (taken) {
				if (const auto name = a_event.c_str()) {
					Reactions::HeardGraph(static_cast<RE::Actor*>(static_cast<RE::TESObjectREFR*>(a_this)), name);
				}
			}
			if (!taken || recording.load(std::memory_order_relaxed) == 0) {
				return taken;
			}
			const auto ref = static_cast<RE::TESObjectREFR*>(a_this);
			const auto id = ref->GetFormID();
			const auto name = a_event.c_str();
			if (!name || !NpcRules::Replayed(name)) {
				return taken;
			}
			std::scoped_lock l{ eventLock };
			// The engine's furniture play (sitting down, the idle, getting up) is not sent: each game plays its own
			// (Furniture.h; it takes no lock). Nor is a paired animation's (a kill move): its beginning is said as a pair, and
			// every game plays the whole pair itself (Pairs.h; its lock is taken after this one, never before).
			const auto actor = static_cast<RE::Actor*>(ref);
			if (runIds.contains(id)) {
				Pairs::Noted(actor, name);
			}
			if (runIds.contains(id) && !Furniture::EngineOwnsEvents(actor) && !Pairs::EventsStay(actor) && !Knocks::EventsStay(actor)) {
				if (heard.size() < MAX_PENDING_EVENTS) {
					heard.push_back({ id, Protocol::SentMs(Clock::now()), std::string{ name }, Reactions::StaggerOf(actor, name) });
				} else {
					eventsLost.fetch_add(1, std::memory_order_relaxed);
				}
			}
			return taken;
		}

		// ---- fights ----
		struct HitSink final : RE::BSTEventSink<RE::TESHitEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				if (!a_event || !active) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto target = a_event->target.get();
				const auto cause = a_event->cause.get();
				if (!target || !cause) {
					return RE::BSEventNotifyControl::kContinue;
				}
				// Our player hit it, or it hit our player.
				const RE::TESObjectREFR* other = cause->IsPlayerRef() ? target : target->IsPlayerRef() ? cause : nullptr;
				if (other && other->IsActor()) {
					const auto now = Clock::now();
					std::scoped_lock l{ fightLock };
					fights[other->GetFormID()] = now;
					if (other == target) {
						// Our player's hit: a drop on a copy of it is that hit's (CopyHealth::Copy::Look).
						ourHits[target->GetFormID()] = { now, FlagsOf(*a_event) };
						struck[target->GetFormID()] = now;
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			// The hit's kind, as Protocol::NpcHitFlags: a spell's (a spell, a scroll, an enchantment, a poison, an
			// ingredient, or a staff's) is said so. How much our player took is counted apart, as the engine takes it (Damage.h).
			static std::uint8_t FlagsOf(const RE::TESHitEvent& a_event)
			{
				using Flag = RE::TESHitEvent::Flag;
				std::uint8_t flags = 0;
				flags |= a_event.flags.all(Flag::kPowerAttack) ? Protocol::kHitPower : 0;
				flags |= a_event.flags.all(Flag::kSneakAttack) ? Protocol::kHitSneak : 0;
				flags |= a_event.flags.all(Flag::kBashAttack) ? Protocol::kHitBash : 0;
				if (const auto source = a_event.source != 0 ? RE::TESForm::LookupByID(a_event.source) : nullptr) {
					using FT = RE::FormType;
					const auto type = source->GetFormType();
					const auto weapon = source->As<RE::TESObjectWEAP>();
					if (type == FT::Spell || type == FT::Scroll || type == FT::Enchantment || type == FT::AlchemyItem || type == FT::Ingredient || (weapon && weapon->IsStaff())) {
						flags |= Protocol::kHitSpell;
					}
				}
				return flags;
			}
		};
		HitSink hitSink;

		// How often the engine told of each one's death (the event behind the scripts' OnDeath: a kill's first word, that it is
		// dying, is not counted), for `npcs deaths`.
		class DeathSink final : public RE::BSTEventSink<RE::TESDeathEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* a_event, RE::BSTEventSource<RE::TESDeathEvent>*) override
			{
				if (a_event && a_event->dead && a_event->actorDying) {
					std::scoped_lock l{ lock };
					if (const auto id = a_event->actorDying->GetFormID(); told.size() < MOST || told.contains(id)) {
						++told[id];
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			// ... since the last call.
			std::uint32_t Take(RE::FormID a_id)
			{
				std::scoped_lock l{ lock };
				const auto       it = told.find(a_id);
				const auto       n = it == told.end() ? 0u : it->second;
				told.clear();
				return n;
			}

		private:
			static constexpr std::size_t                  MOST = 1024;
			std::mutex                                    lock;
			std::unordered_map<RE::FormID, std::uint32_t> told;
		};
		DeathSink deathSink;

		bool FoughtLately(RE::FormID a_id, Clock::time_point a_now, std::optional<Clock::duration> a_stopped = std::nullopt)
		{
			std::scoped_lock l{ fightLock };
			const auto       it = fights.find(a_id);
			return it != fights.end() && NpcRules::FoughtLately(it->second, a_now, a_stopped);
		}

		void NoteFight(RE::FormID a_id, Clock::time_point a_now)
		{
			std::scoped_lock l{ fightLock };
			fights[a_id] = a_now;
		}

		std::set<Key> kept;      // Hold
		std::set<Key> casts;     // HoldCast
		std::set<Key> standing;  // Stand

		// Our world goes on after a menu that had it stand still for a_stood.
		void FightsGoOn(Clock::time_point a_now, Clock::duration a_stood)
		{
			std::scoped_lock l{ fightLock };
			for (auto* const one : { &fights, &struck }) {
				for (auto& [id, last] : *one) {
					last = NpcRules::FightGoesOn(last, a_now, a_stood);
				}
			}
		}

		void ForgetOldFights(Clock::time_point a_now, std::optional<Clock::duration> a_stopped)
		{
			std::scoped_lock l{ fightLock };
			std::erase_if(fights, [&](const auto& a_entry) { return !NpcRules::FoughtLately(a_entry.second, a_now, a_stopped); });
			std::erase_if(ourHits, [&](const auto& a_entry) { return a_now - a_entry.second.at > CopyHealth::HIT_REACH; });
			std::erase_if(struck, [&](const auto& a_entry) { return !NpcRules::FoughtLately(a_entry.second, a_now, a_stopped); });
		}

		std::optional<CopyHealth::OurHit> OurHitOn(RE::FormID a_id)
		{
			std::scoped_lock l{ fightLock };
			const auto       it = ourHits.find(a_id);
			return it == ourHits.end() ? std::nullopt : std::optional{ it->second };
		}

		// A form id as the console shows it (hex, an 0x before it or not).
		std::optional<std::uint32_t> FormId(std::string_view a_text)
		{
			if (a_text.starts_with("0x") || a_text.starts_with("0X")) {
				a_text.remove_prefix(2);
			}
			std::uint32_t value = 0;
			const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value, 16);
			if (a_text.empty() || error != std::errc{} || end != a_text.data() + a_text.size()) {
				return std::nullopt;
			}
			return value;
		}

		// ---- reading an actor ----
		std::optional<Protocol::PlayerState> Space(const RE::Actor* a_actor)
		{
			const auto cell = a_actor->GetParentCell();
			if (!cell) {
				return std::nullopt;
			}
			Protocol::PlayerState state;
			if (cell->IsInteriorCell()) {
				state.cell = cell->GetFormID();
			} else if (const auto world = a_actor->GetWorldspace()) {
				state.worldspace = world->GetFormID();
			} else {
				state.cell = cell->GetFormID();
			}
			return state;
		}

		bool SameSpace(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b)
		{
			return a_a.cell == a_b.cell && a_a.worldspace == a_b.worldspace;
		}

		float Distance(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b)
		{
			return std::hypot(a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z);
		}

		float GraphFloat(RE::Actor* a_actor, std::string_view a_name, float a_default)
		{
			float value = a_default;
			if (!a_actor->GetGraphVariableFloat(Name(a_name), value) || !std::isfinite(value)) {
				return a_default;
			}
			return value;
		}

		// What the log says of flights, for a test that reads it: so many lines a session.
		constexpr std::uint64_t    FLIGHTS_LOGGED = 400;
		constexpr auto             FLIGHT_LOG_EVERY = 1s;
		std::atomic<std::uint64_t> flightsLogged{ 0 };

		static_assert(std::to_underlying(NpcRules::Fly::kNone) == std::to_underlying(RE::FLY_STATE::kNone) &&
		              std::to_underlying(NpcRules::Fly::kLanding) == std::to_underlying(RE::FLY_STATE::kLanding) &&
		              std::to_underlying(NpcRules::Fly::kPerching) == std::to_underlying(RE::FLY_STATE::kPerching) &&
		              std::to_underlying(NpcRules::Fly::kAction) == std::to_underlying(RE::FLY_STATE::kAction));

		bool Flying(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			if (!state) {
				return false;
			}
			return NpcRules::InTheAir(static_cast<NpcRules::Fly>(std::to_underlying(state->GetFlyState())));
		}

		// How far a_at is from our player, none in another space or not known.
		std::optional<float> FromUs(const std::optional<Protocol::PlayerState>& a_at, const std::optional<Protocol::PlayerState>& a_here)
		{
			return a_at && a_here && SameSpace(*a_at, *a_here) ? std::optional{ Distance(*a_at, *a_here) } : std::nullopt;
		}

		// Whether a state's place is in a cell this game has loaded: inside, its cell is; outside, the exterior cell under it
		// is attached (within the loaded grid).
		bool OverLoadedCell(const Protocol::PlayerState& a_state)
		{
			if (a_state.cell != 0) {
				return true;
			}
			const auto tes = RE::TES::GetSingleton();
			const auto cell = tes ? tes->GetCell(RE::NiPoint3{ a_state.x, a_state.y, a_state.z }) : nullptr;
			return cell && cell->IsAttached();
		}

		// Whether an actor outside, in a cell let go under it, stands over an attached one of our player's worldspace.
		bool OverHere(RE::Actor* a_actor, RE::TESObjectCELL* a_cell)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto tes = RE::TES::GetSingleton();
			if (!player || !tes || a_cell->IsInteriorCell() || !player->GetParentCell() || player->GetParentCell()->IsInteriorCell() ||
				a_actor->GetWorldspace() != player->GetWorldspace()) {
				return false;
			}
			const auto under = tes->GetCell(a_actor->GetPosition());
			return under && under->IsAttached();
		}

		// What NpcRules::OursHere asks of this game's own reference (none: not in memory).
		NpcRules::OursRead ReadOurs(RE::Actor* a_actor)
		{
			const auto cell = a_actor ? a_actor->GetParentCell() : nullptr;
			const bool on = cell && !a_actor->IsDeleted() && !a_actor->IsDisabled() && !a_actor->IsPlayerRef();
			return { .on = on,
				.has3D = on && a_actor->Is3DLoaded(),
				.attached = on && cell->IsAttached(),
				.attaching = on && cell->cellState == RE::TESObjectCELL::CellState::kAttaching,
				.overHere = on && !cell->IsAttached() && OverHere(a_actor, cell),
				.dead = a_actor && a_actor->IsDead() };
		}

		std::optional<Protocol::PlayerState> Read(RE::Actor* a_actor)
		{
			auto state = Space(a_actor);
			if (!state) {
				return std::nullopt;
			}
			const auto at = a_actor->GetPosition();
			state->x = at.x;
			state->y = at.y;
			state->z = at.z;
			state->heading = a_actor->GetAngleZ();
			state->speed = GraphFloat(a_actor, "Speed", 0.0f);
			state->direction = Protocol::PackDirection(GraphFloat(a_actor, "Direction", 0.0f));
			state->pitch = Protocol::PackPitch(-a_actor->GetAngleX() * 180.0f / std::numbers::pi_v<float>);
			std::uint8_t flags = Protocol::kNone;
			const auto   actorState = a_actor->AsActorState();
			flags |= a_actor->IsSneaking() ? Protocol::kSneaking : 0;
			flags |= actorState && actorState->IsSprinting() ? Protocol::kSprinting : 0;
			flags |= actorState && actorState->IsWeaponDrawn() ? Protocol::kWeaponDrawn : 0;
			flags |= actorState && actorState->IsSwimming() ? Protocol::kSwimming : 0;
			flags |= Water::Under(a_actor, (flags & Protocol::kSwimming) != 0) ? Protocol::kUnderwater : 0;
			flags |= a_actor->IsInMidair() ? Protocol::kJumping : 0;
			flags |= a_actor->IsOnMount() ? Protocol::kMounted : 0;
			flags |= Flying(a_actor) ? Protocol::kFlying : 0;
			state->flags = flags;
			if (!state->IsFinite()) {
				return std::nullopt;
			}
			return state;
		}

		// The NPC it was made of: its own base, or for one placed from a leveled list (whose base is a form made as the
		// game ran) the leveled pick; 0 when that is a runtime form too.
		std::uint32_t BaseOf(RE::Actor* a_actor)
		{
			const auto base = a_actor->GetActorBase();
			if (base && !FormIds::IsRuntime(base->GetFormID())) {
				return base->GetFormID();
			}
			const auto pick = a_actor->GetTemplateBase();
			return pick && !FormIds::IsRuntime(pick->GetFormID()) ? pick->GetFormID() : 0;
		}

		bool FollowsUs(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			if ((a_actor->IsPlayerTeammate() && !Followers::IsFriends(a_actor->GetFormID())) || a_actor->GetCommandingActor().get() == a_player) {
				return true;
			}
			RE::NiPointer<RE::Actor> mount;
			return a_player->GetMount(mount) && mount.get() == a_actor;
		}

		// A flyer's graph's flight values, as its copies' graphs are given them (Protocol::NpcGraph); none for an NPC whose
		// race does not fly. a_crash: it is a body that died flying and still falls.
		Protocol::NpcGraph GraphOf(RE::Actor* a_actor, NpcRules::Kind a_kind, bool a_crash)
		{
			Protocol::NpcGraph graph;
			graph.crash = a_crash;
			graph.mark = Marks::Of(a_actor);
			if (a_kind == NpcRules::Kind::kDragon) {
				graph.turnDelta = Protocol::PackGraphValue(GraphFloat(a_actor, "TurnDelta", 0.0f), Protocol::GRAPH_DELTA_SCALE);
				graph.pitchDelta = Protocol::PackGraphValue(GraphFloat(a_actor, "PitchDelta", 0.0f), Protocol::GRAPH_DELTA_SCALE);
				graph.targetSpeed = Protocol::PackGraphValue(GraphFloat(a_actor, "TargetSpeed", 0.0f), Protocol::GRAPH_SPEED_SCALE);
				const auto state = a_actor->AsActorState();
				graph.landing = !a_crash && state && state->GetFlyState() == RE::FLY_STATE::kLanding;
			}
			return graph;
		}

		NpcRules::Kind KindOf(RE::Actor* a_actor)
		{
			const auto race = a_actor->GetRace();
			const auto editorId = race ? std::string_view{ race->GetFormEditorID() ? race->GetFormEditorID() : "" } : std::string_view{};
			const bool commanded = a_actor->GetCommandingActor() != nullptr;
			const bool flies = race && race->data.flags.all(RE::RACE_DATA::Flag::kFlies);
			const bool mount = a_actor->IsAMount() || a_actor->IsBeingRidden() || editorId.find("Horse") != std::string_view::npos;
			const bool person = race && race->HasKeywordID(ACTOR_TYPE_NPC);
			return NpcRules::KindOf(commanded, a_actor->IsPlayerTeammate(), flies, mount, person);
		}

		// What it wears and holds, as the others are told: a runtime armor as the plugin armor it was made from
		// (FormIds::Shareable), or left out with its body slots said; a runtime weapon or spell as an unnamed hand, never
		// as an empty one (the others' copies keep their own there: NpcRules::PlanGear).
		Protocol::NpcGear GearOf(RE::Actor* a_actor, const Key& a_key)
		{
			Protocol::NpcGear gear;
			gear.key = a_key;
			for (const auto& [item, data] : a_actor->GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsArmor(); })) {
				const auto& [count, entry] = data;
				if (count <= 0 || !entry || !entry->IsWorn()) {
					continue;
				}
				const auto slots = Gear::SlotsOf(item);
				const auto shared = FormIds::Shareable(item->GetFormID(), Gear::ArmorTemplateOf);
				if (!shared || gear.worn.size() >= Protocol::MAX_WORN) {
					gear.unnamedSlots |= slots;
				} else if (std::ranges::none_of(gear.worn, [&](const Protocol::WornItem& a_w) { return a_w.id == *shared; })) {
					gear.worn.push_back({ *shared, slots });
				}
			}
			std::ranges::sort(gear.worn);
			const auto held = [&](const RE::TESForm* a_form, std::uint8_t a_unnamedBit) -> std::uint32_t {
				if (!a_form) {
					return 0;
				}
				if (FormIds::IsRuntime(a_form->GetFormID())) {
					gear.unnamed |= a_unnamedBit;
					return 0;
				}
				return a_form->GetFormID();
			};
			const auto [right, left] = Gear::HeldObjects(a_actor);
			gear.right = held(right, Protocol::kRightUnnamed);
			gear.left = held(left, Protocol::kLeftUnnamed);
			gear.ammo = held(a_actor->GetCurrentAmmo(), Protocol::kAmmoUnnamed);
			gear.voice = held(Gear::VoiceOf(a_actor), Protocol::kVoiceUnnamed);  // the shout or power it has ready
			return gear;
		}

		// ---- moving a copy (the hook) ----
		// The state of a copy's graph that decides whether it takes its runner's event, for the log of one it turned away.
		// The event goes to the graph manager's graphs as it is (IAnimationGraphManagerHolder::NotifyAnimationGraph,
		// SE 1.7.104 +554220, into +BC0C90): taken when a graph's current state has a transition for it. Which states those
		// are is the behavior files' (data, not code): a swing, say, has one only once the weapon is out.
		std::string CopyGraphState(RE::Actor* a_actor, bool a_runnerDrawn)
		{
			const auto graphInt = [&](std::string_view a_name) {
				int value = 0;
				return a_actor->GetGraphVariableInt(Name(a_name), value) ? std::to_string(value) : std::string{ "?" };
			};
			const auto graphBool = [&](std::string_view a_name) {
				bool value = false;
				return a_actor->GetGraphVariableBool(Name(a_name), value) ? std::string{ value ? "1" : "0" } : std::string{ "?" };
			};
			const auto state = a_actor->AsActorState();
			const auto right = a_actor->GetEquippedObject(false);
			return std::format("weapon state {} (its runner's drawn={}), iState={} bAnimationDriven={} IsAttacking={} IsEquipping={} iRightHandType={} combat={} sit={} bleedout={} right={:08X} 3D={}",
				state ? static_cast<int>(std::to_underlying(state->GetWeaponState())) : -1, a_runnerDrawn ? 1 : 0, graphInt("iState"), graphBool("bAnimationDriven"),
				graphBool("IsAttacking"), graphBool("IsEquipping"), graphInt("iRightHandType"), a_actor->IsInCombat() ? 1 : 0,
				state ? static_cast<int>(std::to_underlying(state->GetSitSleepState())) : -1, state && state->IsBleedingOut() ? 1 : 0, right ? right->GetFormID() : 0,
				a_actor->Is3DLoaded() ? 1 : 0);
		}

		// Tells a copy's graph its walk's events (a_step's) and its runner's (a_events), and counts what it took and turned
		// away. A walk event turned away is not asked again (a creature's graph may have no sneak or sprint at all). Its swim
		// is the engine's (Water::SwimPlaced), not an event. Of its runner's events turned away, the first
		// a_logLeft are logged with its graph's state (NpcRules::RefusalsToLog).
		void TellCopy(RE::Actor* a_actor, const Key& a_key, const Gait::Step& a_step, const std::vector<NpcRules::Event>& a_events, bool a_runnerDrawn, std::size_t a_logLeft)
		{
			std::vector<std::string>                         refusedNames;  // the runner's events turned away
			std::vector<std::pair<std::string, std::string>> turnedAway;    // the first a_logLeft of them, each with the graph's state then
			std::uint64_t played = 0;
			std::uint64_t refused = 0;
			std::uint64_t walkRefused = 0;
			std::uint64_t castsPlayed = 0;
			std::uint64_t castsRefused = 0;
			std::string   lastRefused;
			std::string   lastCast;
			std::vector<std::pair<std::string_view, bool>> results;
			results.reserve(a_step.events.size());
			for (const auto event : a_step.events) {
				// Its sneak and its sprint are the engine's actions, as a stand-in's. Its jumps are still events: it is placed
				// each frame, so its controller neither jumps nor lands.
				const auto teller = Gait::TellerOf(event);
				ActionLog::Often("animation event or action by", a_actor);
				const bool ok = teller == Gait::Teller::kSneak  ? MoveActions::Sneak(a_actor, event == Gait::SNEAK_START, true) :
				                teller == Gait::Teller::kSprint ? MoveActions::Sprint(a_actor, event == Gait::SPRINT_START) :
				                                                  a_actor->NotifyAnimationGraph(Name(event));  // engine-direct: a copy is placed each frame, so the controller's jump (+675110) can't carry it: its jump is shown by events
				results.emplace_back(event, ok);
				if (!ok) {
					++walkRefused;
				}
			}
			for (const auto& event : a_events) {
				const bool cast = SpellRules::CastEvent(event.name);
				if (Reactions::Play(a_actor, event)) {
					++played;
					if (cast) {
						++castsPlayed;
						lastCast = event.name;
					}
				} else {
					++refused;
					lastRefused = event.name;
					castsRefused += cast ? 1 : 0;
					refusedNames.push_back(event.name);
					if (turnedAway.size() < a_logLeft) {
						turnedAway.emplace_back(event.name, CopyGraphState(a_actor, a_runnerDrawn));
					}
				}
			}
			std::size_t   toLog = 0;
			std::uint32_t runner = 0;
			if (played == 0 && refused == 0 && results.empty()) {
				return;
			}
			const auto settled = Gait::Settle(a_step.shown, results, false);
			{
				std::scoped_lock l{ copyLock };
				const auto       it = copies.find(a_key);
				if (it == copies.end()) {
					return;
				}
				auto& copy = it->second;
				for (const auto& name : refusedNames) {
					copy.refusedRecent.Add(name);
				}
				runner = copy.feed.runner;
				toLog = NpcRules::RefusalsToLog(copy.refusalsLogged, refusalsLoggedAll, turnedAway.size());
				copy.refusalsLogged += toLog;
				refusalsLoggedAll += toLog;
				copy.played += played;
				copy.refused += refused;
				copy.walkRefused += walkRefused;
				copy.castsPlayed += castsPlayed;
				copy.castsRefused += castsRefused;
				if (!lastCast.empty()) {
					copy.lastCast = lastCast;
				}
				if (copy.actorId == a_actor->GetFormID()) {
					copy.shown = settled;
				}
				if (!lastRefused.empty()) {
					copy.lastRefused = lastRefused;
				}
			}
			for (std::size_t i = 0; i < toLog && i < turnedAway.size(); ++i) {
				logs::info("NPCs: copy {:08X} of {:08X} turned away its runner's (player {}) {}: {}", a_actor->GetFormID(), a_key.id, runner,
					turnedAway[i].first, turnedAway[i].second);
			}
		}

		// A copy's weapon, spells or fists drawn or put away as its runner's state says (a_wanted), the game's own way, as a
		// stand-in's (StandInRules::DrawFix). Its runner's AI drew with Actor::DrawWeaponMagicHands (SE 1.7.104 +675930,
		// Character's vfunc 0xA6): the game's draw action asked of the graph, the weapon state then kDrawing, or kWantToDraw
		// when the graph turned it away; its sheathe the same. Its copy gets that action's graph event, if its runner's graph
		// event hook heard it, and if it came while the copy was drawn (a copy not drawn yet, or one whose events went stale,
		// never gets it); a graph that turned it away, or never had it, stays put away, and every swing and block of its
		// runner's after that has no way into it. The runner's drawn flag (Actor::IsWeaponDrawn: kDrawn to kSheathing) is
		// set only once its draw is done, after its draw event, so a copy whose graph took that event is on its way already
		// and is not told twice. Not for a copy that is dead or has no 3D.
		void DrawAsRunner(RE::Actor* a_actor, const Key& a_key, bool a_wanted, Clock::time_point a_now)
		{
			const auto state = a_actor->AsActorState();
			if (!state || a_actor->IsDead() || !a_actor->Is3DLoaded()) {
				return;
			}
			const auto weapon = static_cast<StandInRules::Weapon>(std::to_underlying(state->GetWeaponState()));
			using A = StandInRules::DrawFix::Ask;
			auto          ask = A::kNone;
			std::uint64_t told = 0;
			std::uint32_t runner = 0;
			{
				std::scoped_lock l{ copyLock };
				const auto       it = copies.find(a_key);
				if (it == copies.end() || it->second.actorId != a_actor->GetFormID()) {
					return;
				}
				ask = it->second.drawFix.Due(a_wanted, weapon, true, a_now);
				told = it->second.drawFix.asks + it->second.drawFix.fixes;
				runner = it->second.feed.runner;
			}
			if (ask == A::kNone) {
				return;
			}
			a_actor->DrawWeaponMagicHands(a_wanted);
			if (told <= 3) {
				const auto after = state->GetWeaponState();
				logs::info("NPCs: copy {:08X} of {:08X} told to {} as its runner (player {}) has it ({}; its weapon state {} -> {})", a_actor->GetFormID(), a_key.id,
					a_wanted ? "draw" : "put away", runner, ask == A::kFirst ? "its runner's state changed" : "the last time did not hold", std::to_underlying(weapon),
					std::to_underlying(after));
			}
		}

		// ---- letting go of a copy's actor (main thread, under copyLock): a spawn's copy taken out of the world, an NPC's legs its own ----

		// A load-order NPC's copy let go of: the hook no longer moves it, and its own AI runs it again from where it
		// stands. What the hook left on it is not the AI's: the move flags SetMoveFlags wrote, and a graph in whatever
		// state its runner's last events put it in (a furniture idle with no furniture, a stagger, a kneel), which an AI
		// that did not enter it has no way out of, and which a load-order NPC would keep in the save. So its legs are freed
		// at once, and once copyLock is let go (ResetLetGo) its move flags are cleared and its graph sent back to its
		// default state, unless its own state says it really sits, sleeps, rides, bleeds out or is dead: that graph is
		// the AI's. Its weapon is left as it is: a copy's weapon state follows its graph (as a stand-in's does), so the
		// AI sees it drawn and puts it away itself.
		std::vector<RE::ActorHandle> letGoPending;  // main thread
		// When each actor was last let go of: once a second at most, so a hand-over (its copy let go of as the NPC turns
		// nobody's, and again as it is granted here) resets its graph once, not again over what its own AI just began.
		std::unordered_map<RE::FormID, Clock::time_point> letGoAt;  // main thread
		constexpr auto                                     LET_GO_AGAIN = std::chrono::seconds(1);

		void LetCopyGo(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return;
			}
			Marks::LetGo(a_actor);
			RemotePlayers::StopLegs(a_actor);
			const auto now = Clock::now();
			if (const auto last = letGoAt.find(a_actor->GetFormID()); last != letGoAt.end() && now - last->second < LET_GO_AGAIN) {
				return;
			}
			if (letGoAt.size() >= Protocol::MAX_NPCS) {
				std::erase_if(letGoAt, [&](const auto& a_entry) { return now - a_entry.second >= LET_GO_AGAIN; });
			}
			letGoAt[a_actor->GetFormID()] = now;
			++counts.letGo;
			if (letGoPending.size() < Protocol::MAX_NPCS) {
				letGoPending.push_back(a_actor->GetHandle());
			}
		}

		// Since when our player is in the world without a break (NpcRules::GraphResetWaits): none, not in it now.
		std::optional<Clock::time_point> inWorldSince;

		// Changes an actor's flight in the engine: its fly state, and its controller flying or on the ground with it, as the
		// graph's own words of a flight do (FlightLandHandler, +7CD760; SE +721AE0). Main thread: those handlers put it off to
		// there themselves.
		void SetFlight(RE::Actor* a_actor, RE::FLY_STATE a_state)
		{
			using func_t = bool (*)(RE::Actor*, std::uint32_t);
			static REL::Relocation<func_t> setFlyState{ RELOCATION_ID(36922, 37947) };  // +6AE9C0; SE +608560
			ActionLog::Did(a_state == RE::FLY_STATE::kNone ? "end the flight of" : "begin the flight of", a_actor);
			setFlyState(a_actor, std::to_underlying(a_state));
		}
		void EndFlight(RE::Actor* a_actor) { SetFlight(a_actor, RE::FLY_STATE::kNone); }

		RE::FLY_STATE FlyStateOf(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			return state ? state->GetFlyState() : RE::FLY_STATE::kNone;
		}

		// NPCs let go of as they landed (NpcRules::AfterTakeOver). Main thread.
		struct TakenLanding
		{
			RE::ActorHandle   actor;
			Clock::time_point since{};
			float             heightSeen = 0.0f;  // as last looked at ...
			Clock::time_point moved{};        // ... and when it last changed
		};
		std::unordered_map<RE::FormID, TakenLanding> takenLandings;

		// Main thread, outside copyLock (it calls the game: a graph's notify, which the graph event hook hears).
		// a_ending: the session is over: no pair is waited for, nobody would look again.
		void ResetLetGo(bool a_ending = false)
		{
			const auto now = Clock::now();
			if (!LocalPlayer::InWorld()) {
				inWorldSince.reset();
			} else if (!inWorldSince) {
				inWorldSince = now;
			}
			if (NpcRules::GraphResetWaits(inWorldSince.has_value(), inWorldSince ? now - *inWorldSince : Clock::duration::zero())) {
				return;  // kept pending (LetCopyGo bounds it)
			}
			auto pending = std::move(letGoPending);
			letGoPending.clear();
			for (const auto& handle : pending) {
				const auto actor = handle.get();
				if (!actor || actor->IsDeleted()) {
					continue;
				}
				{
					// mirrored again meanwhile (another game took it on): the hook moves it, and its graph is its runner's
					std::scoped_lock l{ copyLock };
					if (const auto byActor = copyByActor.find(actor.get()); byActor != copyByActor.end()) {
						if (const auto copy = copies.find(byActor->second); copy != copies.end() && copy->second.mirror) {
							continue;
						}
					}
				}
				if (!a_ending && NpcRules::ResetWaitsForPair(!actor->IsDead(), actor->IsInKillMove(), Pairs::Held(actor.get()))) {
					letGoPending.push_back(handle);  // no more than were pending
					continue;
				}
				const auto state = actor->AsActorState();
				if (!state) {
					continue;
				}
				// The flags the hook wrote, cleared whether or not it is loaded (an unloaded NPC keeps them in the save);
				// the graph only when it has one to send back, and its own state does not hold it there.
				auto& flags = state->actorState1;
				if (state->IsSneaking()) {
					MoveActions::SetSneaking(actor.get(), false);
				}
				flags.sprinting = 0;
				flags.running = 0;
				flags.walking = 0;
				flags.movingForward = 0;
				MoveActions::DropSpeeds(actor.get());
				if (actor->IsDisabled() || !actor->Is3DLoaded() || actor->IsDead() || actor->IsOnMount() || state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal ||
					state->IsBleedingOut()) {
					continue;
				}
				// One in the air: its graph's flight is what its own AI goes on with. Its default state is one on the ground, and
				// the word that ends a landing would never come from there: its fly state would say so for good.
				if (Flying(actor.get())) {
					if (FlyStateOf(actor.get()) != RE::FLY_STATE::kLanding) {
						continue;
					}
					if (!a_ending) {
						takenLandings.insert_or_assign(actor->GetFormID(), TakenLanding{ handle, now, actor->GetPositionZ(), now });
						continue;
					}
					EndFlight(actor.get());  // nobody would look again
				}
				GameThread::Stage("NpcSync::ResetLetGo", actor->GetFormID());
				ActionLog::Often("animation event to", actor);
				if (actor->NotifyAnimationGraph(Name("IdleForceDefaultState"))) {
					++counts.graphsReset;
				}
			}
		}

		// Each tick: the landings of NPCs that were copies as they began.
		void TendTakenLandings(Clock::time_point a_now)
		{
			for (auto it = takenLandings.begin(); it != takenLandings.end();) {
				auto&      taken = it->second;
				const auto actor = taken.actor.get();
				const bool here = actor && actor->GetFormID() == it->first && !actor->IsDeleted() && !actor->IsDead() && actor->Is3DLoaded();
				bool       copyAgain = false;
				if (here) {
					if (const auto height = actor->GetPositionZ(); std::abs(height - taken.heightSeen) > 1.0f) {
						taken.heightSeen = height;
						taken.moved = a_now;
					}
					std::scoped_lock l{ copyLock };
					const auto byActor = copyByActor.find(actor.get());
					const auto copy = byActor == copyByActor.end() ? copies.end() : copies.find(byActor->second);
					copyAgain = copy != copies.end() && copy->second.mirror;
				}
				const auto what = NpcRules::AfterTakeOver(here && FlyStateOf(actor.get()) == RE::FLY_STATE::kLanding, copyAgain, a_now - taken.since, a_now - taken.moved);
				if (what == NpcRules::Landing::kWait) {
					++it;
					continue;
				}
				if (what == NpcRules::Landing::kEnd) {
					EndFlight(actor.get());
					ActionLog::Often("animation event to", actor.get());
					actor->NotifyAnimationGraph(Name("IdleForceDefaultState"));  // engine-direct: its AI ends a landing nowhere, +722E10
					++counts.landingsEnded;
					logs::info("NPCs: {:08X} was taken over as it landed and never got down: its flight ended", it->first);
				}
				it = takenLandings.erase(it);
			}
		}

		std::mutex            heldLock;  // taken after copyLock, never before it
		CopyHealth::HeldKills held;      // under heldLock: what is owed of the kills held here (KillHook)
		CopyHealth::ScriptLifts  lifts;    // under heldLock: the scripts' runs that end an NPC's protection and kill it
		CopyHealth::NobodysKills nobodys;  // under heldLock: kills with nobody behind them, of NPCs we run and of copies
		std::unordered_map<RE::FormID, Clock::time_point> npcMoves;  // under heldLock: copies a kill move of an NPC we run killed here, not said yet

		// A spawn of ours is no more: its id may be the next one's.
		void OurIdGone(RE::FormID a_id)
		{
			Minds::SpawnGone({ a_id, ourId });
			std::scoped_lock l{ heldLock };
			CopyHealth::IdGone(a_id, held, lifts, nobodys, npcMoves);
		}

		// The NPC a copy shows, for the log.
		std::string KeyText(const Key& a_key)
		{
			return a_key.IsSpawn() ? std::format("player {}'s spawn {:08X}", a_key.spawner, a_key.id) : std::format("{:08X}", a_key.id);
		}

		bool IdHeld(RE::FormID a_id);  // below

		void TakeAwaySpawn(const Key& a_key, Copy& a_copy, std::string_view a_why)
		{
			const bool bare = NpcRules::OfLoadOrder(a_key) || a_copy.asBody;  // placed with no scripts: nor may its cell's next load give it any
			if (a_copy.spawned && a_copy.actorId != 0) {
				std::scoped_lock l{ heldLock };
				if (!a_copy.OldBody()) {  // (a kill of the old one is not owed by the next under its key)
					held.Away(a_copy.actorId, { a_key.id, a_key.spawner });
				}
				CopyHealth::IdGone(a_copy.actorId, held, lifts, nobodys, npcMoves);  // its id may be the next copy's
			}
			const auto actor = a_copy.handle.get();
			if (a_copy.spawned && actor && actor->GetFormID() == a_copy.actorId) {
				RemotePlayers::TakeOut(actor.get(), a_copy.placedAt, bare);
				++counts.spawnsTaken;
				logs::info("NPCs: the copy {:08X} of {} taken away ({})", a_copy.actorId, KeyText(a_key), a_why);
			} else if (actor) {
				LetCopyGo(actor.get());
			} else if (a_copy.spawned && a_copy.actorId != 0) {
				// Gone from our world already. Taken away all the same: it was counted nowhere, and the rig read spawnsTaken
				// 0 -> 0 with the copy gone from the list.
				++counts.spawnsTaken;
				const auto there = RE::TESForm::LookupByID(a_copy.actorId);
				if (CopyBack::HowItWent({ .form = there != nullptr, .deleted = there && there->IsDeleted(), .held = IdHeld(a_copy.actorId) }) == CopyBack::Went::kEnded) {
					// The game itself took it out (a summon's copy, dead with its runner's summon, dissolved and deleted as any
					// dead summon is) before its runner's word came.
					logs::info("NPCs: the copy {:08X} of {} was gone from our world already ({})", a_copy.actorId, KeyText(a_key), a_why);
				} else {
					RemotePlayers::PutBy(a_copy.actorId, a_copy.placedBase, bare);
					a_copy.leftId = a_copy.actorId;
					a_copy.comesSince.reset();
					logs::info("NPCs: the copy {:08X} of {} left with its cell ({}): taken up again or out if it comes back", a_copy.actorId, KeyText(a_key), a_why);
				}
			}
			copyByActor.erase(actor.get());
			a_copy.handle = {};
			a_copy.actorId = 0;
			a_copy.spawned = false;
			a_copy.asBody = false;
			a_copy.takenUp = false;
			a_copy.opened = false;
			a_copy.pressable = false;
			a_copy.twin = false;  // our own NPC that showed it: only let go of (above), never taken out
			a_copy.mirror = false;
			a_copy.geared = false;
			a_copy.placeAfter = Clock::now() + RESPAWN_AFTER;
		}

		// Under copyLock: each of them is mirrored at one place, its own when it began, as if its runner said so all the time.
		void TendStanding(Clock::time_point a_now)
		{
			for (const auto& key : standing) {
				const auto owner = owners.find(key);
				if (owner != owners.end() && owner->second != ourId) {
					copies.try_emplace(key);  // its game may never have sent a state of it
				}
			}
			for (auto& [key, copy] : copies) {
				const auto actor = standing.contains(key) ? RE::TESForm::LookupByID<RE::Actor>(key.id) : nullptr;
				if (!actor || !actor->Is3DLoaded() || actor->IsDisabled()) {
					if (copy.still) {
						copy.still.reset();
						copy.buffer.Clear();
					}
					continue;
				}
				if (!copy.still) {
					const auto at = Read(actor);
					if (!at) {
						continue;
					}
					copy.still = Protocol::PlayerState{ .cell = at->cell, .worldspace = at->worldspace, .x = at->x, .y = at->y, .z = at->z, .heading = at->heading };
				}
				copy.buffer.Clear();
				copy.buffer.snapshots.push_back({ a_now, *copy.still });
			}
		}

		// Where this game's own of a load-order NPC is while a copy shows a friend's, for the log.
		std::string OursText(RE::FormID a_id)
		{
			const auto own = RE::TESForm::LookupByID<RE::Actor>(a_id);
			if (!own) {
				return ", ours not in memory";
			}
			const auto cell = own->GetParentCell();
			return std::format(", ours left as it is ({}{}{})", own->IsDisabled() ? "switched off" : own->IsDead() ? "dead" : "elsewhere", cell ? ", cell " : "",
				cell ? std::format("{:08X}", cell->GetFormID()) : std::string{});
		}

		// The ids the hooks on any thread know the copies by (under copyLock): those another game runs, and of them the ones
		// placed for NPCs of the load order. (Such a one stays among them while nobody runs it a moment: nothing here kills it.)
		bool KeptOurs(const Key& a_key, RE::Actor* a_actor, bool a_placed);
		void NoteCopyIds()
		{
			std::vector<std::uint32_t> others;
			std::vector<std::uint32_t> placedOurs;
			std::vector<std::uint32_t> following;
			for (const auto& [key, copy] : copies) {
				if (copy.actorId == 0) {
					continue;
				}
				const bool placed = copy.spawned && (NpcRules::OfLoadOrder(key) || copy.asBody);
				const auto shows = copy.handle.get();
				if (RaisedRules::OthersCopy(copy.othersRun, placed, shows && KeptOurs(key, shows.get(), copy.spawned))) {
					others.push_back(copy.actorId);
				}
				if (placed) {
					placedOurs.push_back(copy.actorId);
				}
				if (copy.mirror && copy.othersRun) {
					following.push_back(copy.actorId);
				}
			}
			std::ranges::sort(placedOurs);
			placedCopyIds.Assign(placedOurs);
			std::ranges::sort(following);
			followingIds.Assign(following);
			std::ranges::sort(others);
			if (others != othersCopyList) {
				if (!othersCopyIds.Assign(others) && !saidCopyIdsFull) {
					saidCopyIdsFull = true;
					logs::warn("NPCs: more than {} copies: the effects of the rest are not judged (what they make here is still ended by the scan)", MAX_COPY_IDS);
				}
				othersCopyList = std::move(others);
			}
		}

		// A copy blocked to activation: our player can neither talk to it, pickpocket it nor open it (TESObjectREFR::ActivateRef
		// +2F11B0, ID 19796, refuses a reference whose ExtraFlags hold kBlockActivate), and the crosshair names nothing on it.
		void BlockActivation(RE::Actor* a_actor, bool a_on = true)
		{
			a_actor->extraList.SetExtraFlags(static_cast<RE::ExtraFlags::Flag>(
				std::to_underlying(RE::ExtraFlags::Flag::kBlockActivate) | std::to_underlying(RE::ExtraFlags::Flag::kBlockPlayerActivate) |
				std::to_underlying(RE::ExtraFlags::Flag::kBlockActivateText)), a_on);
		}

		// A new actor of a_base where a_at says (outside copyLock: the game's update of it may run at once on a job thread).
		RE::Actor* PlaceActor(std::uint32_t a_base, const Protocol::PlayerState& a_at)
		{
			const auto base = a_base == 0 || FormIds::IsRuntime(a_base) ? nullptr : RE::TESForm::LookupByID<RE::TESNPC>(a_base);
			if (!base) {
				return nullptr;
			}
			ActionLog::Did("place a copy of", base);
			const auto placed = CellLists::PlaceActor(base);
			const auto actor = placed.get();
			if (!actor) {
				return nullptr;
			}
			RemotePlayers::NotPutBy(actor->GetFormID());
			ActionLog::Did("move", actor);
			actor->SetPosition(Numbers::Point(RE::NiPoint3{ a_at.x, a_at.y, a_at.z }, actor->GetPosition(), "a new copy's place"), true);  // engine-direct: the game's own placing, +6770A0
			ActorEngine::NotePlaced(actor);
			actor->SetHeading(Numbers::Angle(a_at.heading, actor->GetAngleZ(), "a new copy's heading"));
			// Another game's summon: nothing to say to it here.
			BlockActivation(actor);
			return actor;
		}

		// ---- the loaded NPCs (main thread) ----

		// What the session calls an NPC of this game's own: one of the load order by its reference, one made as the game ran, and our
		// player's own horse, with us as well.
		Key OwnKey(RE::FormID a_id) { return { a_id, FormIds::IsRuntime(a_id) || Horses::Named(a_id) ? ourId : 0 }; }

		// Who commands an actor: our player, an NPC this game runs (a load-order one by its own id, a runtime one as our
		// spawn), or anyone else.
		NpcRules::Commander CommanderOf(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			const auto commander = a_actor->GetCommandingActor();
			if (!commander) {
				return NpcRules::Commander::kNobody;
			}
			if (commander.get() == a_player) {
				return NpcRules::Commander::kOurPlayer;
			}
			const auto id = commander->GetFormID();
			const auto key = OwnKey(id);
			const auto owner = owners.find(key);
			return owner != owners.end() && owner->second == ourId ? NpcRules::Commander::kOurNpc : NpcRules::Commander::kOther;
		}

		// Who rides a mount here (docs/DESIGN.md, "Riding"): our player or an NPC we run (kOurs), a friend's stand-in or a
		// copy of an NPC another game runs (kTheirs), or nobody (an NPC nobody runs is nobody's word).
		enum class RiddenBy
		{
			kNobody,
			kOurs,
			kTheirs,
		};

		RiddenBy RiddenByOf(RE::Actor* a_mount, RE::PlayerCharacter* a_player)
		{
			RE::NiPointer<RE::Actor> rider;
			if (!a_mount->GetMountedBy(rider) || !rider) {
				return RiddenBy::kNobody;
			}
			if (rider.get() == a_player) {
				return RiddenBy::kOurs;
			}
			if (RemotePlayers::IsOurs(rider.get())) {
				return RiddenBy::kTheirs;
			}
			// The NPC the rider shows, as the session keys it: a copy of another game's spawn by that game's key (its id
			// here is ours, its spawner theirs), an NPC of ours by its own.
			const auto key = KeyOf(rider.get());
			const auto owner = key ? owners.find(*key) : owners.end();
			if (owner == owners.end()) {
				return RiddenBy::kNobody;
			}
			return owner->second == ourId ? RiddenBy::kOurs : RiddenBy::kTheirs;
		}

		// A mount of ours to share as our spawn when it is a runtime reference: ridden by ours, or our player's last horse.
		bool OurMount(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			if (RiddenByOf(a_actor, a_player) == RiddenBy::kOurs) {
				return true;
			}
			const auto last = a_player ? a_player->QLastRiddenMount().get() : RE::NiPointer<RE::Actor>{};
			return last && last.get() == a_actor;
		}

		// ---- what made a run-time NPC (MadeRules.h; main thread) ----

		// The quest whose "create reference" alias holds it and that alias, and what the alias creates (none: no quest's
		// created alias holds it; a script or the engine placed it).
		struct AliasMade
		{
			RE::FormID    quest = 0;
			std::uint32_t alias = 0;
			RE::FormID    object = 0;
		};

		std::optional<AliasMade> CreatedAliasOf(RE::Actor* a_actor)
		{
			const auto aliases = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!aliases) {
				return std::nullopt;
			}
			RE::BSReadLockGuard l{ aliases->lock };
			for (const auto* instance : aliases->aliases) {
				if (!instance || !instance->quest || !instance->alias || FormIds::IsRuntime(instance->quest->GetFormID())) {
					continue;
				}
				const auto alias = instance->alias;
				if (alias->GetVMTypeID() != RE::BGSRefAlias::VMTYPEID || alias->fillType != RE::BGSBaseAlias::FILL_TYPE::kCreated) {
					continue;
				}
				AliasMade out{ instance->quest->GetFormID(), alias->aliasID, 0 };
				const auto object = static_cast<const RE::BGSRefAlias*>(alias)->fillData.created.object;
				out.object = object && !FormIds::IsRuntime(object->GetFormID()) ? object->GetFormID() : 0;
				return out;
			}
			return std::nullopt;
		}

		// What made a_actor, and where it stands, as the server is told (Protocol::MadeSource); none when it has no race of
		// a plugin, or stands nowhere a state can say.
		std::optional<Protocol::MadeSource> SourceOf(RE::Actor* a_actor)
		{
			const auto at = Read(a_actor);
			const auto race = a_actor->GetRace();
			if (!at || !race) {
				return std::nullopt;
			}
			Protocol::MadeSource source;
			source.body = race->HasKeywordID(ACTOR_TYPE_NPC) ? Protocol::BODY_PERSON : FormIds::IsRuntime(race->GetFormID()) ? 0 : race->GetFormID();
			if (source.body == 0) {
				return std::nullopt;
			}
			if (const auto alias = CreatedAliasOf(a_actor)) {
				source.flags = static_cast<std::uint8_t>(source.flags | Protocol::kMadeByAlias);
				source.quest = alias->quest;
				source.alias = alias->alias;
				source.made = alias->object;
			}
			if (source.made == 0) {
				// What a script placed it as: the leveled actor it was rolled from, else its own base (a plugin's).
				const auto leveled = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>();
				const auto original = leveled ? leveled->originalBase : nullptr;
				const auto base = a_actor->GetActorBase();
				if (original && !FormIds::IsRuntime(original->GetFormID())) {
					source.made = original->GetFormID();
				} else if (base && !FormIds::IsRuntime(base->GetFormID())) {
					source.made = base->GetFormID();
				}
			}
			source.pick = BaseOf(a_actor);
			source.cell = at->cell;
			source.worldspace = at->worldspace;
			source.x = at->x;
			source.y = at->y;
			source.z = at->z;
			return source;
		}

		// ---- spells (SpellRules.h; main thread) ----

		// Who made an actor this game made as it ran, of those the scan does not share: a friend's stand-in, a copy of an
		// NPC another game runs, or anyone else.
		SpellRules::MadeBy MadeByOf(RE::Actor* a_commander)
		{
			if (!a_commander) {
				return SpellRules::MadeBy::kNobody;
			}
			if (RemotePlayers::IsOurs(a_commander)) {
				return SpellRules::MadeBy::kStandIn;
			}
			std::scoped_lock l{ copyLock };
			const auto       byActor = copyByActor.find(a_commander);
			const auto       copy = byActor != copyByActor.end() ? copies.find(byActor->second) : copies.end();
			return copy != copies.end() && copy->second.othersRun && copy->second.actorId == a_commander->GetFormID() ? SpellRules::MadeBy::kOthersCopy :
			                                                                                                            SpellRules::MadeBy::kOther;
		}

		// The effect that made a_made: a summon's (on its caster), or a raised corpse's or a command's (on itself). Read on
		// the main thread and used at once: never kept (the engine frees an effect as it ends).
		struct Maker
		{
			RE::ActiveEffect*          effect = nullptr;
			RE::SummonCreatureEffect* summon = nullptr;  // set when it is a summon's
		};

		Maker FindMaker(RE::Actor* a_made, RE::Actor* a_commander)
		{
			for (auto* holder : { a_commander, a_made }) {
				const auto target = holder ? holder->AsMagicTarget() : nullptr;
				const auto list = target ? target->GetActiveEffectList() : nullptr;
				if (!list) {
					continue;
				}
				for (auto* effect : *list) {
					if (!effect) {
						continue;
					}
					RE::ActorHandle commanded;
					const auto      summon = skyrim_cast<RE::SummonCreatureEffect*>(effect);
					if (summon) {
						commanded = summon->commandedActor;
					} else if (const auto command = skyrim_cast<RE::CommandEffect*>(effect)) {
						commanded = command->commandedActor;
					} else {
						continue;
					}
					if (const auto actor = commanded.get(); actor && actor.get() == a_made) {
						return { effect, summon };
					}
				}
			}
			return {};
		}

		// A summon ended with no death (SpellRules, "How such an actor is ended", step 0). The effect's own end
		// (SummonCreatureEffect::Finish, SE 1.7.104 +5E3540) kills a summon loaded near (+6779C0) and so sets off whatever its
		// death does (a Flame Atronach's burst); it takes the other way, its release, a delete and its unpinning, only
		// for one in a lower process. So the parts of that other way that touch the caster are run here, as Finish runs
		// them: the summon's release from its caster (+6D8AC0, Finish's first call either way: the caster's commanded list
		// and the summon's commanding actor emptied, through +726CE0), and its pin to its caster undone (+204BA0, Finish's
		// last; the pin, +2049C0, was put when the summon was made, +5E3A50). Then the effect's handle of the summon is
		// cleared, so its dispel's Finish finds no actor (it looks the handle up first and, with none, only ends the
		// summoning light), and the actor itself goes the stand-ins' way out (disabled, then deleted: Retire.h). Main thread.
		void EndSummonQuietly(RE::SummonCreatureEffect* a_effect, RE::Actor* a_summon, RE::Actor* a_caster)
		{
			using ReleaseFn = void (*)(RE::Actor*, RE::ActiveEffect*);
			using UnpinFn = bool (*)(void*, RE::TESObjectREFR*, RE::TESObjectREFR*, bool);
			static REL::Relocation<ReleaseFn>     release{ REL::RelocationID(37846, 38800) };  // +6D8AC0; SE +633E90
			static REL::Relocation<UnpinFn>       unpin{ REL::RelocationID(15158, 15331) };    // +204BA0; SE +1B2910
			static REL::Relocation<std::uintptr_t> pins{ REL::RelocationID(514177, 400326) };  // +219E5B8; SE +1EBEB18, its first argument (unused by it)
			release(a_summon, a_effect);
			if (a_caster) {
				static_cast<void>(unpin(*reinterpret_cast<void* const*>(pins.address()), a_summon, a_caster, false));
			}
			a_effect->commandedActor.reset();
			a_effect->Dispel(true);
		}

		// Whether an actor stands in the world as one alive (a raised corpse is: its life state is the raise's, not death).
		bool Up(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			return !a_actor->IsDead() || (state && state->IsReanimated());
		}

		// An actor a stand-in or another game's NPC's copy made here, as the scan found it: ended after the scan's loop
		// over the process lists (EndMades), never inside it.
		struct Made
		{
			RE::ActorHandle    actor;
			RE::FormID         id = 0;
			RE::ActorHandle    commander;
			SpellRules::MadeBy by = SpellRules::MadeBy::kNobody;
		};

		// Who made it, as an actor that made one (an actor this game shows for another game) is said.
		std::string_view MadeByName(SpellRules::MadeBy a_by)
		{
			return a_by == SpellRules::MadeBy::kStandIn ? "the stand-in" : "the copy";
		}

		// Each actor a stand-in or another game's NPC's copy made here, a step further out (SpellRules::NextMade): its
		// making effect dispelled; a runtime one with none, or still there after, handed to the stand-ins' way out
		// (RemotePlayers::TakeOut: disabled, deleted only once the game has taken it out); a load-order one never deleted.
		void EndMades(const std::vector<Made>& a_made, Clock::time_point a_now)
		{
			for (const auto& made : a_made) {
				const auto actor = made.actor.get();
				if (!actor || actor->GetFormID() != made.id || actor->IsDeleted() || actor->IsDisabled()) {
					continue;
				}
				const bool loadOrder = !FormIds::IsRuntime(made.id);
				const auto commander = made.commander.get();
				auto [it, fresh] = madeEnding.try_emplace(made.id);
				auto& ending = it->second;
				if (fresh) {
					++counts.madeEnded;
					counts.madeRaised += loadOrder ? 1 : 0;
				}
				const auto maker = ending.takenOut ? Maker{} : FindMaker(actor.get(), commander.get());
				const auto facts = [&] {
					return SpellRules::MadeFacts{ .loadOrder = loadOrder,
						.sinceTried = ending.triedAt ? std::optional{ a_now - *ending.triedAt } : std::nullopt,
						.dispelled = ending.dispelled,
						.takenOut = ending.takenOut,
						.summon = maker.summon != nullptr };
				};
				auto step = SpellRules::NextMade(facts());
				if (step == SpellRules::MadeStep::kQuiet) {
					ending.triedAt = a_now;
					ending.takenOut = true;
					++counts.madeQuiet;
					++counts.madeRemoved;
					logs::info("NPCs: {:08X} (made as the game ran, made here by {} {:08X}): its summon ended with no death (released, its effect ended, taken out "
							   "of the world): its game makes the real one",
						made.id, MadeByName(made.by), commander ? commander->GetFormID() : 0);
					EndSummonQuietly(maker.summon, actor.get(), commander.get());
					RemotePlayers::TakeOut(actor.get(), {});
					continue;
				}
				if (step == SpellRules::MadeStep::kDispel) {
					const bool first = !ending.triedAt;
					ending.triedAt = a_now;
					ending.dispelled = maker.effect != nullptr;
					if (maker.effect) {
						maker.effect->Dispel(true);
					}
					counts.madeDispelled += ending.dispelled ? 1 : 0;
					if (first || !ending.dispelled) {
						logs::info("NPCs: {:08X} ({}, made here by {} {:08X}) {}: its game makes the real one", made.id, loadOrder ? "of the load order" : "made as the game ran",
							MadeByName(made.by), commander ? commander->GetFormID() : 0,
							ending.dispelled ? "ended by its effect's dispel" : loadOrder ? "has no effect of it found; left (never deleted), tried again" : "has no effect of it found; taken out");
					}
					step = SpellRules::NextMade(facts());
				}
				if (step == SpellRules::MadeStep::kTakeOut) {
					ending.takenOut = true;
					++counts.madeRemoved;
					logs::info("NPCs: {:08X} (made here by {} {:08X}) taken out of the world{}", made.id, MadeByName(made.by), commander ? commander->GetFormID() : 0,
						ending.dispelled ? ": still there after its effect's dispel" : "");
					RemotePlayers::TakeOut(actor.get(), {});
				}
			}
		}

		// A copy's voice readied as its runner's NPC's (a shout or a power): one it does not know is not taught to a copy
		// of a load-order NPC (it stays in its save), only to a spawn's copy (a_mayAdd); an unnamed one leaves its own.
		void ReadyVoice(const Protocol::NpcGear& a_gear, bool a_mayAdd, RE::Actor* a_actor)
		{
			if ((a_gear.unnamed & Protocol::kVoiceUnnamed) != 0) {
				return;
			}
			const auto held = Gear::VoiceOf(a_actor);
			if ((held ? held->GetFormID() : 0u) == a_gear.voice) {
				return;
			}
			if (a_gear.voice != 0 && !a_mayAdd && !Gear::Knows(a_actor, a_gear.voice)) {
				++counts.voicesLacked;
				return;
			}
			if (Gear::SetVoice(a_actor, a_gear.voice, a_mayAdd)) {
				counts.voicesSet += a_gear.voice != 0 ? 1 : 0;
			} else {
				++counts.voicesLacked;
			}
		}

		bool Runs(const Key& a_key);  // below

		// Whether the engine counts a run-time form id as somebody's: its own two questions before it gives one out (+1BDA30: a
		// form has it, +1E5860, or the save's change records keep one for it, +618130, as they do for an unloaded reference).
		bool IdHeld(RE::FormID a_id)
		{
			if (RE::TESForm::LookupByID(a_id)) {
				return true;
			}
			using func_t = bool(RE::BGSSaveLoadGame*, RE::FormID);
			static REL::Relocation<func_t> hasRecord{ RELOCATION_ID(34670, 35593) };  // +618130; SE +57CB90
			const auto saves = RE::BGSSaveLoadGame::GetSingleton();
			return saves && hasRecord(saves, a_id);
		}

		// Our spawn's end, seen later than it came (LeftSpawn::Ended).
		void EndedSince(const Key& a_key)
		{
			endedSpawns.insert(a_key);
			theDead.Ended(a_key);
			OurIdGone(a_key.id);
			if (const auto made = ourMade.find(a_key.id); made != ourMade.end() && made->second.rules.phase == MadeRules::Phase::kShared) {
				MadeRules::Again(made->second.rules);  // the server forgets what made it with the end: said again if it stands
			}
		}

		// Our spawns let go of: still somewhere, or ended with nothing under their id.
		void TendLeft()
		{
			for (const auto id : leftSpawns.Ends(
					 // its release goes first: a friend's game may keep its copy of a made one as its own by that
					 [](std::uint32_t a_id) { return Runs(Key{ a_id, ourId }); },
					 [](std::uint32_t a_id, std::uint32_t a_handle) {
						 const auto held = a_handle != 0 ? RE::TESObjectREFR::LookupByHandle(a_handle) : nullptr;
						 return held && held->GetFormID() == a_id && !held->IsDeleted();
					 },
					 [](std::uint32_t a_id) { return !FormIds::IsRuntime(a_id) || IdHeld(a_id); })) {
				EndedSince(Key{ id, ourId });
			}
		}

		// The magicka a mirrored copy spent here given back (SpellRules::MagickaBack): its runner's NPC is the truth of it.
		void GiveMagickaBack(const Key& a_key)
		{
			RE::NiPointer<RE::Actor> actor;
			bool                     mirror = false;
			bool                     magic = false;
			{
				std::scoped_lock l{ copyLock };
				const auto       it = copies.find(a_key);
				if (it == copies.end() || it->second.actorId == 0) {
					return;
				}
				actor = it->second.handle.get();
				mirror = it->second.mirror;
				magic = it->second.holdsMagic;
				if (!actor || actor->GetFormID() != it->second.actorId) {
					return;
				}
			}
			const auto values = actor->AsActorValueOwner();
			if (!values || actor->IsDead()) {
				return;
			}
			const float back = SpellRules::MagickaBack(mirror, magic, -actor->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kMagicka));
			if (back <= 0.0f) {
				return;
			}
			values->RestoreActorValue(RE::ActorValue::kMagicka, Numbers::Or(back, 0.0f, "magicka given back"));
			++counts.magickaTopUps;
			std::scoped_lock l{ copyLock };
			if (const auto it = copies.find(a_key); it != copies.end()) {
				it->second.magickaBack += back;
			}
		}

		// One of our run-time NPCs that nobody commands, seen loaded by the scan: said to the server when it is time
		// (MadeRules::SayNow; with what made it, where it stands now), and what the scan does with it.
		MadeRules::Seen SeeMade(RE::Actor* a_actor, Clock::time_point a_now)
		{
			const auto id = a_actor->GetFormID();
			auto       it = ourMade.find(id);
			if (it == ourMade.end()) {
				if (ourMade.size() >= MadeRules::MAX_OURS) {
					// the ones no longer loaded make room (they are seen again, and said again, if they load)
					std::erase_if(ourMade, [](const auto& a_entry) {
						const auto actor = a_entry.second.handle.get();
						return a_entry.second.rules.phase != MadeRules::Phase::kTwin && !adopted.contains(a_entry.first) && (!actor || !actor->Is3DLoaded());
					});
					if (ourMade.size() >= MadeRules::MAX_OURS) {
						return MadeRules::Seen::kWait;
					}
				}
				it = ourMade.emplace(id, OurMade{ .handle = a_actor->GetHandle() }).first;
			}
			auto& made = it->second;
			if (MadeRules::SayNow(made.rules, !a_actor->IsDead(), a_now)) {
				std::optional<Protocol::MadeSource> source;
				if (made.rules.adopted) {
					// said as its maker said it, where it stands here now
					if (const auto at = Read(a_actor)) {
						source = MadeRules::Adopted(made.rules.source, *at, BaseOf(a_actor));
					}
				} else {
					source = SourceOf(a_actor);
				}
				if (!source) {
					if (!made.saidNoSource) {
						made.saidNoSource = true;
						++madeCounts.noSource;
						const auto race = a_actor->GetRace();
						logs::info("NPCs: {:08X}, made here as the game ran, is not shared: its race {:08X} is no plugin's, or it stands nowhere a state can say", id,
							race ? race->GetFormID() : 0);
					}
					return MadeRules::Seen::kWait;
				}
				MadeRules::Said(made.rules, *source, a_now);
				madeToSay.push_back({ Key{ id, ourId }, *source });
				++madeCounts.said;
			}
			return MadeRules::SeenAs(made.rules);
		}

		// Our made NPCs gone from our world (deleted or disabled: its quest or script done with it) are forgotten, and the
		// end of a shared one is said, so the friends' copies go rather than stay as theirs; an adopted copy that left our
		// loaded world (not seen by this scan) is taken out, as a copy is (a_seen: the run-time NPCs the scan saw).
		void TendOurMade(const std::set<RE::FormID>& a_seen, Clock::time_point a_now)
		{
			for (auto it = ourMade.begin(); it != ourMade.end();) {
				auto&      made = it->second;
				const auto actor = made.handle.get();
				const bool gone = !actor || actor->GetFormID() != it->first || actor->IsDeleted() || actor->IsDisabled();
				if (gone) {
					theDead.Ended(Key{ it->first, ourId });  // (one not loaded any more too: a body left behind)
					OurIdGone(it->first);
				}
				if (gone && MadeRules::SayGone(made.rules)) {
					made.rules.goneSaid = true;
					auto source = made.rules.source;
					source.flags = static_cast<std::uint8_t>(source.flags | Protocol::kMadeGone);
					madeToSay.push_back({ Key{ it->first, ourId }, source });
					++madeCounts.gone;
					logs::info("NPCs: our made NPC {:08X} is gone from our world: its end is said", it->first);
				}
				if (const auto adoptedIt = adopted.find(it->first); adoptedIt != adopted.end() && made.rules.phase != MadeRules::Phase::kTwin &&
																	(gone || !a_seen.contains(it->first))) {
					if (actor && !gone) {
						RemotePlayers::TakeOut(actor.get(), a_now);
						logs::info("NPCs: {:08X}, a friend's made NPC kept here, left our loaded world: taken out", it->first);
					} else if (!actor) {
						RemotePlayers::PutBy(it->first, adoptedIt->second.base);
					}
					++madeCounts.adoptedOut;
					adopted.erase(adoptedIt);
					OurIdGone(it->first);
					if (made.rules.phase == MadeRules::Phase::kShared && !made.rules.goneSaid) {
						made.rules.goneSaid = true;
						auto source = made.rules.source;
						source.flags = static_cast<std::uint8_t>(source.flags | Protocol::kMadeGone);
						madeToSay.push_back({ Key{ it->first, ourId }, source });
						++madeCounts.gone;
					}
					it = ourMade.erase(it);
					continue;
				}
				if (gone) {
					it = ourMade.erase(it);
					continue;
				}
				++it;
			}
		}

		void SendMades(const SendFn& a_send)
		{
			for (std::size_t first = 0; first < madeToSay.size(); first += Protocol::MAX_NPC_MADES) {
				Protocol::NpcMades msg;
				const auto         end = (std::min)(madeToSay.size(), first + Protocol::MAX_NPC_MADES);
				msg.mades.assign(madeToSay.begin() + static_cast<std::ptrdiff_t>(first), madeToSay.begin() + static_cast<std::ptrdiff_t>(end));
				a_send(Protocol::Encode(msg), true);
			}
			madeToSay.clear();
		}

		// What keeps a load-order NPC this game's though its cell has left the scene (NpcRules::Held).
		NpcRules::Held HeldHere(RE::Actor* a_actor, RE::PlayerCharacter* a_player, Clock::time_point a_now)
		{
			const Key  key{ a_actor->GetFormID(), 0 };
			const auto owner = owners.find(key);
			const auto npc = loaded.find(key);
			return { .followsUs = FollowsUs(a_actor, a_player),
				.runHere = owner != owners.end() && owner->second == ourId,
				.fighting = FoughtLately(key.id, a_now),
				.ridden = RiddenByOf(a_actor, a_player) == RiddenBy::kOurs,
				.inPair = (!a_actor->IsDead() && (a_actor->IsInKillMove() || Pairs::Held(a_actor))) || (npc != loaded.end() && npc->second.moveKill),
				.crashing = npc != loaded.end() && npc->second.crash.Active() };
		}

		NpcRules::Kill LastKill(RE::FormID a_id);  // the kill hook's, below

		// ---- one place for each NPC (PlaceRules.h) ----
		std::optional<PlaceRules::Space> SpaceNow(RE::Actor* a_actor)
		{
			const auto space = Space(a_actor);
			return space ? std::optional{ PlaceRules::SpaceOf(*space) } : std::nullopt;
		}

		// Its place alone, for one that need not be loaded (Read asks its graph and its water too).
		std::optional<Protocol::PlayerState> PlaceOf(RE::Actor* a_actor)
		{
			auto state = Space(a_actor);
			if (state) {
				const auto at = a_actor->GetPosition();
				state->x = at.x;
				state->y = at.y;
				state->z = at.z;
				state->heading = a_actor->GetAngleZ();
			}
			return state && state->IsFinite() ? state : std::nullopt;
		}

		// The game's clock, in hours.
		float HoursNow()
		{
			const auto calendar = RE::Calendar::GetSingleton();
			return calendar ? calendar->GetHoursPassed() : 0.0f;
		}

		// One the scan finds in our loaded world no more: kept as ours when it went by itself.
		void GoesAway(const Key& a_key, const Loaded& a_npc)
		{
			const auto actor = a_npc.handle.get();
			if (a_key.IsSpawn() || !Runs(a_key) || away.size() >= PlaceRules::MOST_AWAY || !actor || actor->GetFormID() != a_npc.id || actor->IsDeleted() ||
				actor->IsDisabled() || actor->IsDead()) {
				return;
			}
			const auto now = SpaceNow(actor.get());
			if (PlaceRules::WentAway(a_npc.space, now) && away.try_emplace(a_key, AwayOne{ .handle = a_npc.handle, .id = a_npc.id }).second) {
				++counts.wentAway;
				logs::info("NPCs: {:08X} went to cell {:08X} world {:08X} by itself: still run here, and said to be there", a_key.id, now->cell, now->worldspace);
			}
		}

		// After each scan, before its releases: where those are, and which a friend has come to (let go of below, for their game).
		void TendAway(const SendFn& a_send, Clock::time_point a_now, const std::vector<Protocol::PlayerState>& a_friends)
		{
			Protocol::NpcStates states;
			const auto          flush = [&] {
				if (!states.npcs.empty()) {
					counts.statesSent += states.npcs.size();
					a_send(Protocol::Encode(states), false);
					states.npcs.clear();
				}
			};
			for (auto it = away.begin(); it != away.end();) {
				auto& [key, one] = *it;
				if (!Runs(key) || loaded.contains(key)) {
					it = away.erase(it);  // another game's now, or seen here again
					continue;
				}
				const auto actor = one.handle.get();
				PlaceRules::AwayFacts facts;
				facts.there = actor && actor->GetFormID() == one.id && !actor->IsDeleted() && !actor->IsDisabled();
				const auto at = facts.there ? PlaceOf(actor.get()) : std::nullopt;
				facts.there = at.has_value();
				facts.alive = facts.there && !actor->IsDead();
				for (const auto& state : a_friends) {
					if (const auto apart = at ? PlaceRules::Apart(*at, state) : std::nullopt) {
						facts.nearestFriend = (std::min)(facts.nearestFriend.value_or(*apart), *apart);
					}
				}
				const bool stays = PlaceRules::StaysOurs(facts);
				if (facts.alive && (!stays || a_now >= one.nextState)) {
					one.nextState = a_now + PlaceRules::AWAY_EVERY;
					auto state = *at;
					state.sequence = sequences.Next(key);
					state.sentMs = Protocol::SentMs(a_now);
					states.npcs.push_back({ .key = key, .base = BaseOf(actor.get()), .state = state });
					if (states.npcs.size() >= Protocol::MAX_NPC_STATES) {
						flush();
					}
				}
				if (!stays) {
					logs::info("NPCs: {:08X}, away from here, is let go of: {}", key.id, facts.alive ? "a friend is where it is" : "it is not there any more");
				}
				it = stays ? std::next(it) : away.erase(it);
			}
			flush();
		}

		// Whether a quest that runs here says what it does: it plays in a scene, or its package is the quest's, or one of those the
		// quest gave it as it filled an alias with it (a package need not name its quest). A quest's script that only moved it
		// leaves nothing to see here.
		bool QuestSends(RE::Actor* a_actor)
		{
			const auto package = a_actor->GetCurrentPackage();
			if (a_actor->GetCurrentScene() || (package && package->ownerQuest && QuestFlags::Runs(*package->ownerQuest))) {
				return true;
			}
			const auto held = package ? a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>() : nullptr;
			if (!held) {
				return false;
			}
			RE::BSReadLockGuard l{ held->lock };
			return std::ranges::any_of(held->aliases, [&](const RE::BGSRefAliasInstanceData* a_one) {
				return a_one && a_one->quest && a_one->instancedPackages && QuestFlags::Runs(*a_one->quest) && std::ranges::find(*a_one->instancedPackages, package) != a_one->instancedPackages->end();
			});
		}

		bool PutAt(RE::Actor* a_actor, const Protocol::PlayerState& a_at)
		{
			ActionLog::Did("move", a_actor);
			if (!CellKeep::PutInto(a_actor, a_at.cell, a_at.worldspace, Numbers::Point(RE::NiPoint3{ a_at.x, a_at.y, a_at.z }, a_actor->GetPosition(), "an NPC's place"),
					Numbers::Or(a_at.heading, a_actor->GetAngleZ(), "an NPC's heading"))) {
				return false;
			}
			ActorEngine::NotePlaced(a_actor);
			return true;
		}

		// Whether ours may be put somewhere else now: nothing here holds it or would be cut off.
		bool FreeToGo(const Key& a_key, RE::Actor* a_actor, Clock::time_point a_now)
		{
			return !a_actor->IsDeleted() && !a_actor->IsDisabled() && !a_actor->IsDead() && !Reanimated(a_actor) && !a_actor->IsOnMount() &&
			       RiddenByOf(a_actor, RE::PlayerCharacter::GetSingleton()) == RiddenBy::kNobody &&
			       !a_actor->IsPlayerTeammate() && !a_actor->GetCommandingActor() && !Followers::IsFollower(a_key.id) && !Followers::IsUnseen(a_key.id) && !Horses::IsUnseen(a_key.id) &&
			       !Horses::Named(a_key.id) && !a_actor->GetCurrentScene() && !a_actor->IsInCombat() && !a_actor->AsActorState()->IsBleedingOut() && !a_actor->IsInKillMove() && !Pairs::Held(a_actor) && !Knocks::Held(a_actor) && Conversations::TalkTarget() != a_key.id &&
			       !FoughtLately(a_key.id, a_now) && !LootSync::MenuShows(a_key.id) && !Changes::Told(a_key) && !kept.contains(a_key) && !standing.contains(a_key) && !stood.contains(a_key) &&
			       !storyLeft.Has(a_key.id) && !sessionDead.contains(a_key);
		}

		// The update hook still moves it as a copy: let go of at the next look over the copies.
		bool MovedAsCopy(const Key& a_key)
		{
			std::scoped_lock l{ copyLock };
			const auto       copy = copies.find(a_key);
			return copy != copies.end() && copy->second.mirror && !copy->second.spawned;
		}

		// Whether the engine does its day, but for our own stopping it: scripts and the console have that flag off for reasons of
		// their own (the one that sets it is +688FB0; its callers are theirs), and those stand.
		bool Awake(RE::Actor* a_actor)
		{
			std::scoped_lock l{ stopsLock };
			return stops.ByUs(a_actor->GetFormID()) || a_actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kProcessMe);
		}

		// Put there, and its first place kept; not moved when that can't be kept.
		bool PutAndNote(RE::Actor* a_actor, const Protocol::PlayerState& a_at, const Protocol::PlayerState& a_was, bool a_host)
		{
			std::scoped_lock l{ homesLock };
			const bool awake = Awake(a_actor);
			if (!homes.Room(a_actor->GetFormID(), a_host) || !PutAt(a_actor, a_at)) {
				return false;
			}
			homes.Moved(a_actor->GetFormID(), a_was, a_at, awake, a_host);
			return true;
		}

		// What quests here hold it with packages of theirs, and its scene, as one number.
		std::uint64_t QuestsOf(RE::Actor* a_actor)
		{
			std::uint64_t out = a_actor->GetCurrentScene() ? 1 : 0;
			if (const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard l{ held->lock };
				for (const auto* one : held->aliases) {
					if (one && one->quest && one->alias && one->instancedPackages && !one->instancedPackages->empty() && QuestFlags::Runs(*one->quest)) {
						out += ((static_cast<std::uint64_t>(one->quest->GetFormID()) << 32) | one->alias->aliasID) * 0x9E3779B97F4A7C15ull;  // in any order
					}
				}
			}
			return out;
		}

		bool MayStop(RE::Actor* a_actor)
		{
			return PlaceRules::MayStop({
				.persistent = (a_actor->GetFormFlags() & RE::TESForm::RecordFlags::kPersistent) != 0,
				.byRecord = a_actor->inGameFormFlags.all(RE::TESForm::InGameFormFlag::kRefOriginalPersistent),
				.goesOn = a_actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kProcessMe),
			});
		}

		// Its day stands still, or goes on. The three loops over the actors that are not loaded (+77BE80, +77C280, +77C5F0) and
		// what they call for each (+679D50) pass one without this flag by. Never left off: not in a save, nor after the session;
		// one that can't be found is owed it (PlaceRules::Stops).
		void SetRest(RE::FormID a_id, RE::Actor* a_actor, bool a_rest)
		{
			std::scoped_lock l{ stopsLock };
			if (a_rest == stops.Stopped(a_id) || (a_rest && !mayRest)) {
				return;
			}
			const auto actor = a_actor ? a_actor : RE::TESForm::LookupByID<RE::Actor>(a_id);
			if (!a_rest) {
				if (actor) {
					actor->GetActorRuntimeData().boolBits.set(RE::Actor::BOOL_BITS::kProcessMe);  // engine-direct: the flag alone, as the engine reads it, +679D50
				}
				stops.GoesOn(a_id, actor != nullptr);
			} else if (actor && MayStop(actor)) {
				stops.Stop(a_id);
				actor->GetActorRuntimeData().boolBits.reset(RE::Actor::BOOL_BITS::kProcessMe);  // engine-direct: the flag alone, as the engine reads it, +679D50
			}
		}
		void WakeAll()
		{
			std::set<RE::FormID> now;
			{
				std::scoped_lock l{ stopsLock };
				restAgain.clear();
				now = stops.Now();
			}
			for (const auto id : now) {
				SetRest(id, nullptr, false);
			}
		}

		// Whoever is owed its day: one we could not find as it was to go on, and those a save names. One of these that sleeps was
		// saved while we had its day stopped, by a way of saving we do not know. (One in memory at a time, as each comes.)
		void WakeLoaded()
		{
			std::scoped_lock l{ stopsLock };
			stops.GiveBack([](RE::FormID a_id) {
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
				if (!actor) {
					return false;
				}
				if (!actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kProcessMe)) {
					actor->GetActorRuntimeData().boolBits.set(RE::Actor::BOOL_BITS::kProcessMe);  // engine-direct: the flag alone, as the engine reads it, +679D50
					logs::warn("NPCs: our {:08X} was out of memory, or saved, with its day stopped: it goes on", a_id);
				}
				return true;
			});
		}

		// Before each scan, so none is asked for from a place its last runner did not have it in: our own of each NPC another game
		// runs, or ran last, put there when it is seen here, or is about to be run here, somewhere else.
		void TendPlaces(Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here)
		{
			sentHere.clear();
			placeOwed.clear();
			if (!LocalPlayer::InWorld()) {
				return;
			}
			std::size_t hostMoves = 0;
			const auto  hours = HoursNow();
			const auto  madeAt = stageMade.load(std::memory_order_relaxed);
			const auto  stage = madeAt != 0 ? std::optional{ Clock::time_point{ Clock::duration{ madeAt } } } : std::nullopt;
			for (auto& [key, word] : places) {
				if (!word.Open()) {
					SetRest(key.id, nullptr, false);
					continue;
				}
				const auto owner = owners.find(key);
				PlaceRules::Facts facts;
				facts.owner = owner == owners.end() ? PlaceRules::Owner::kNobody : owner->second == ourId ? PlaceRules::Owner::kUs : PlaceRules::Owner::kOther;
				const auto own = facts.owner == PlaceRules::Owner::kUs ? nullptr : RE::TESForm::LookupByID<RE::Actor>(key.id);
				if (own) {
					facts.ours = PlaceOf(own);
					facts.drawn = NpcRules::OursHere(ReadOurs(own)).drawn;
					facts.theirsFromUs = a_here && OverLoadedCell(word.At()) ? PlaceRules::Apart(word.At(), *a_here) : std::nullopt;
					if (facts.drawn || facts.theirsFromUs) {  // else it stays where it is, whatever these say
						facts.host = ourId == hostId;
						facts.sent = QuestSends(own);
						facts.ledElsewhere = facts.host && Scenes::LedElsewhere(own);
						facts.free = FreeToGo(key, own, a_now);
					}
				}
				if (own && facts.owner == PlaceRules::Owner::kOther && MovedAsCopy(key)) {
					std::scoped_lock l{ homesLock };
					homes.Stands(key.id, *facts.ours);
				}
				if (word.StoryMoved(facts.owner, facts.ours, stage, a_now)) {
					logs::info("NPCs: our {:08X} was moved by a quest's stage made here: where its last runner had it holds no more", key.id);
				}
				switch (word.Judge(facts, a_now, hours)) {
				case PlaceRules::Do::kNothing:
					break;
				case PlaceRules::Do::kAsk:
					sentHere.insert(key);
					break;
				case PlaceRules::Do::kFollow:
					{
						const auto& at = word.At();
						GameThread::Stage("NpcSync::TendPlaces", key.id);
						if (!MovedAsCopy(key) && !(facts.host && hostMoves++ >= PlaceRules::HOST_FOLLOWS) && PutAndNote(own, at, *facts.ours, facts.host)) {
							word.Followed(a_now);
							++counts.placesTaken;
							logs::info("NPCs: our {:08X} goes from cell {:08X} world {:08X} to where {} it, cell {:08X} world {:08X} ({:.0f},{:.0f},{:.0f})", key.id, facts.ours->cell,
								facts.ours->worldspace, facts.owner == PlaceRules::Owner::kOther ? "its runner has" : "its last runner had", at.cell, at.worldspace, at.x, at.y, at.z);
						} else {
							placeOwed.insert(key);
						}
						break;
					}
				}
				const auto stands = ReadOurs(own);
				SetRest(key.id, own, word.Rests(facts.owner, !stands.on || stands.has3D || stands.attached || stands.attaching, own ? QuestsOf(own) : 0, a_now));
			}
		}

		// The actors that show friends' spawns here.
		std::set<RE::FormID> SpawnCopies()
		{
			std::set<RE::FormID> spawnCopies;
			{
				std::scoped_lock l{ copyLock };
				for (const auto& [key, copy] : copies) {
					if ((copy.spawned || copy.twin) && copy.actorId != 0) {
						spawnCopies.insert(copy.actorId);  // a twin too: our own NPC, showing a friend's
					}
				}
			}
			return spawnCopies;
		}

		// The actors in high and middle-high process, and our player's commanded actors as its own process lists them
		// (MiddleHighProcessData::commandedActors, +0x100: every summon, raised corpse and thrall the engine counts as
		// the player's), so a summon not in either process list yet is found all the same (the rig's summons were
		// in no `npcs list` after the pad's cast and the console's).
		std::vector<RE::ActorHandle> ActorsToScan(RE::ProcessLists* lists, RE::PlayerCharacter* player)
		{
			std::vector<RE::ActorHandle> scanned;
			scanned.reserve(lists->highActorHandles.size() + lists->middleHighActorHandles.size() + 8);
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				scanned.insert(scanned.end(), handles->begin(), handles->end());
			}
			std::size_t commanded = 0, commandedOutside = 0;
			if (const auto process = player->GetActorRuntimeData().currentProcess; process && process->middleHigh) {
				for (const auto& data : process->middleHigh->commandedActors) {
					++commanded;
					if (std::ranges::none_of(scanned, [&](const RE::ActorHandle& a_h) { return a_h.native_handle() == data.commandedActor.native_handle(); })) {
						++commandedOutside;
						scanned.push_back(data.commandedActor);
					}
				}
			}
			counts.ourCommanded = commanded;
			counts.ourCommandedOutside = commandedOutside;
			return scanned;
		}

		// Whether one made as this game ran, or a horse of ours, is shared as our spawn now. madeSeen: ours that nobody commands, seen loaded.
		// madeHere: ends one a friend's NPC's copy made here.
		bool SharesMade(const RE::NiPointer<RE::Actor>& actor, RE::FormID id, bool ourHorse, bool lentToUs, RE::PlayerCharacter* player, std::set<RE::FormID>& madeSeen,
			const std::function<bool(RE::Actor*)>& madeHere, Clock::time_point a_now)
		{
			// Another being under the form id of one of ours that the engine deleted since the last scan: not that one.
			// The old one goes now, as deleted, and its end is said; the next scan finds the new one.
			const auto before = loaded.find(Key{ id, ourId });
			const auto madeBefore = ourMade.find(id);
			if ((before != loaded.end() && NpcRules::Reborn(before->second.handle.get().get(), actor.get())) ||
				(madeBefore != ourMade.end() && NpcRules::Reborn(madeBefore->second.handle.get().get(), actor.get()))) {
				logs::info("NPCs: {:08X} is another NPC now, made under the form id of a spawn of ours that is gone: the old one's end first", id);
				return false;
			}
			// Another NPC than the one of ours let go of under this id: that one's end goes out this frame, before
			// anything of this one, which may not be shared yet.
			if (leftSpawns.Seen(id, actor->GetHandle().native_handle(), BaseOf(actor.get()), actor->IsDead())) {
				EndedSince(Key{ id, ourId });
			}
			// Made as this game ran: shared as our spawn when our player or an NPC we run commands it (every
			// summon, raised corpse and thrall, whoever cast it), or a horse of ours (NpcRules::SharedRuntime).
			// One nobody commands (a quest's created alias, an encounter's, a script's) is said to the server
			// with what made it first (SeeMade): shared as our spawn once it answers so, or left showing the
			// friend's NPC it is the twin of (docs/DESIGN.md, "Run-time NPCs").
			const auto commander = CommanderOf(actor.get(), player);
			if (!ourHorse && !lentToUs && !loaded.contains(Key{ id, ourId }) && !NpcRules::SharedRuntime(commander, OurMount(actor.get(), player))) {
				if (commander == NpcRules::Commander::kNobody) {
					madeSeen.insert(id);
					if (SeeMade(actor.get(), a_now) != MadeRules::Seen::kShare) {
						return false;
					}
				} else {
					// One a stand-in or another game's NPC's copy made here: ended after the loop, never shared.
					if (commander != NpcRules::Commander::kOther || !madeHere(actor.get())) {
						++counts.unshared;
					}
					return false;
				}
			} else if (commander == NpcRules::Commander::kNobody && ourMade.contains(id)) {
				madeSeen.insert(id);
				static_cast<void>(SeeMade(actor.get(), a_now));  // shared: kept, nothing to say
			}
			return true;
		}

		// One found loaded here, as it is now.
		void NoteLoaded(const Key& key, RE::FormID id, const RE::NiPointer<RE::Actor>& actor, bool deathOwed, Clock::time_point a_now)
		{
			auto& npc = loaded[key];
			const NpcRules::LeftSpawn asIs{ key.IsSpawn() ? BaseOf(actor.get()) : 0, key.IsSpawn() && actor->IsDead() };
			if (npc.id != id) {
				npc = Loaded{ .handle = actor->GetHandle(), .id = id };
			}
			npc.asLeft = asIs;
			npc.kind = KindOf(actor.get());
			npc.seen = a_now;
			if (!npc.space || NpcRules::OursHere(ReadOurs(actor.get())).drawn) {
				npc.space = SpaceNow(actor.get());  // not as it goes: one held here a while may still be listed on the other side of its door
			}
			npc.deathOwed = deathOwed;
			if (!actor->IsDead() && !Reanimated(actor.get())) {
				const auto owner = owners.find(key);
				npc.aliveUnrun = owner == owners.end() || owner->second == ourId;
				npc.life = key.IsSpawn() ? 0 : SharedRolls::AliveHere(id);
			}
		}

		// Gone from this game's loaded world: one we ran is let go of (the next scan of the others' games claims it), but for
		// one that went by itself.
		void ForgetUnseen(const std::set<Key>& found)
		{
			for (auto it = loaded.begin(); it != loaded.end();) {
				if (!found.contains(it->first)) {
					GoesAway(it->first, it->second);
					{
						std::scoped_lock l{ raiseLock };
						raises.Unloaded(it->second.id);
					}
					// Our own spawn deleted by our engine, not unloaded: a summon's end (SummonCreatureEffect::Finish +5E3540,
					// AE ID 34991, SetDelete at once for one in a lower process; for one in a high process the fade it starts,
					// +6FE170, AE ID 39456, does it as the fade ends, +6FE1F0, AE ID 39457). Its handle no longer finds it
					// once the reference is freed (its form id may be another spawn's by then), or finds it flagged deleted.
					if (it->first.IsSpawn() && it->first.spawner == ourId) {
						const auto held = it->second.handle.get();
						// One of the load order out of memory is only not loaded.
						const bool lost = !held || held->GetFormID() != it->second.id;
						if (lost ? !NpcRules::OfLoadOrder(it->first) : held->IsDeleted() || givenBack.contains(it->second.id)) {
							leftSpawns.Forget(it->second.id);
							if (Runs(it->first)) {
								deletedSpawns.insert(it->first);  // said with its release
								theDead.Ended(it->first);
								OurIdGone(it->second.id);
							} else {
								EndedSince(it->first);  // let go of, come back to and not run again (a dead horse of ours)
							}
						} else {
							leftSpawns.Leave(it->second.id, it->second.handle.native_handle(), it->second.asLeft);
						}
					}
					it = loaded.erase(it);
				} else {
					++it;
				}
			}
		}

		void Scan(Clock::time_point a_now)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!lists || !player) {
				return;
			}
			std::erase_if(givenBack, [](const auto& a_one) {
				const auto actor = a_one.second.get();
				return !actor || actor->GetFormID() != a_one.first;  // its id may be another's next
			});
			const auto spawnCopies = SpawnCopies();
			std::set<RE::FormID> madeSeen;  // our run-time NPCs nobody commands, seen loaded (TendOurMade)
			std::set<Key>     found;
			std::vector<Made> made;  // ended after the loop (EndMades): nothing in it changes the lists it walks
			// One a stand-in or another game's NPC's copy commands here (its own AI's conjuring, reanimating or commanding, a
			// cast the effect hook did not see) is ended: that game makes the real one (SpellRules::EndsMade).
			const auto madeHere = [&](RE::Actor* a_actor) {
				if (!Up(a_actor)) {
					return false;
				}
				const auto by = a_actor->GetCommandingActor();
				if (!by || by.get() == player) {
					return false;
				}
				const auto kind = MadeByOf(by.get());
				if (!SpellRules::EndsMade(kind)) {
					return false;
				}
				if (made.size() < Protocol::MAX_NPCS) {
					made.push_back({ a_actor->GetHandle(), a_actor->GetFormID(), by->GetHandle(), kind });
				}
				return true;
			};
			const auto scanned = ActorsToScan(lists, player);
			{
				for (const auto& handle : scanned) {
					const auto actor = handle.get();
					if (!actor || actor.get() == player || actor->IsDeleted() || actor->IsDisabled() || !actor->Is3DLoaded()) {
						continue;
					}
					const auto id = actor->GetFormID();
					if (spawnCopies.contains(id) || RemotePlayers::IsOurs(actor.get()) || RemotePlayers::IsPutBy(id)) {
						continue;  // our stand-ins and the copies we placed are no NPC of this game's, nor is one that left with its cell
					}
					if (givenBack.contains(id) || Horses::IsLent(id)) {
						continue;  // a friend's we rode, on its way out; or our own while a friend rides it: their game says that one
					}
					const bool lentToUs = borrowing && borrowing->id == id;
					const bool ourHorse = Horses::Name(actor.get());
					if (!ourHorse && Horses::IsUnseen(id)) {
						continue;  // a friend's own is seen in its place: nobody's to run here
					}
					bool deathOwed = false;
					if (!FormIds::IsRuntime(id)) {
						const auto read = ReadOurs(actor.get());
						auto       holds = HeldHere(actor.get(), player, a_now);
						if (!NpcRules::HereToRun(read, holds)) {
							const auto before = loaded.find(OwnKey(id));
							const bool dead = actor->IsDead() && !Reanimated(actor.get());
							const auto owner = owners.find(OwnKey(id));
							const bool friendRuns = owner != owners.end() && owner->second != ourId;
							holds.deathOwed = deathOwed = leftBehind.Owes(id, dead, before != loaded.end() && before->second.aliveUnrun, dead ? LastKill(id) : NpcRules::Kill{}, friendRuns, sessionDead.contains(OwnKey(id)), a_now);
							if (!NpcRules::HereToRun(read, holds)) {
								continue;  // in a cell our player left, which the engine only keeps in its buffer: let go of below
							}
						}
					}
					Key key{ id, 0 };
					if (FormIds::IsRuntime(id) || ourHorse) {
						if (!SharesMade(actor, id, ourHorse, lentToUs, player, madeSeen, madeHere, a_now)) {
							continue;
						}
						key.spawner = ourId;
					} else {
						// An NPC of the load order (a corpse of the world raised, a thrall, a commanded creature) that a
						// stand-in or another game's NPC's copy commands here: its raise or command ended after the loop,
						// never the NPC (it stays this world's, found and shared as any other).
						static_cast<void>(madeHere(actor.get()));
					}
					found.insert(key);
					NoteLoaded(key, id, actor, deathOwed, a_now);
				}
			}
			leftBehind.ScanDone();
			std::erase_if(madeEnding, [&](const auto& a_entry) { return std::ranges::none_of(made, [&](const Made& a_m) { return a_m.id == a_entry.first; }); });
			EndMades(made, a_now);
			TendOurMade(madeSeen, a_now);
			TendLeft();
			ForgetUnseen(found);
		}

		bool Runs(const Key& a_key)
		{
			const auto it = owners.find(a_key);
			return it != owners.end() && it->second == ourId;
		}

		std::optional<bool> OwedKill(RE::FormID a_id, bool a_dead, Clock::time_point a_now);  // the kill hook's, below
		void EndDeferredKill(RE::Actor* a_actor);
		void NobodyKills(RE::FormID a_id, Clock::time_point a_now);
		bool EssentialNow(RE::Actor* a_actor);
		RE::TESActorBase* EssentialBase(RE::Actor* a_actor);

		// What becomes of a_actor, alive here and dead in the session, when it may be a leader of a story somebody stands apart in
		// (StoryLives.h). Asked before every kill for the session's word: the engine's kill that ignores the essential flag
		// (+6A1170), and the plain one, which knocks an essential one down each time.
		StoryLives::Word StoryWord(const Key& a_key, RE::Actor* a_actor)
		{
			if (a_key.IsSpawn() || a_actor->GetFormID() != a_key.id) {
				return StoryLives::Word::kKills;  // another's, or a copy placed for one who is elsewhere: no one of our world
			}
			const bool before = storyLeft.Has(a_key.id);
			const bool essential = EssentialNow(a_actor);
			const auto base = EssentialBase(a_actor);
			const auto word = storyLeft.Judge(a_key.id, QuestSync::StoryHolds(a_actor, essential), essential, base && base->IsEssential());
			if (before && word == StoryLives::Word::kKills) {
				logs::info("NPCs: {:08X}, dead in the session and left alive here, is protected here no more, and our player is on the group's side: the session's word counts", a_key.id);
			}
			if (word == StoryLives::Word::kLeaves && !before) {
				logs::info("NPCs: {:08X} is dead in the session and lives here: left alive, never run. A story of two sides holds it, and not everybody is on one side of it", a_key.id);
			}
			return word;
		}

		// Of the NPCs here, who was seen essential, and which copies are of a story each world has to itself: for the kill hook. Main
		// thread, not under copyLock (QuestSync::StoryHolds takes the lock of an actor's aliases).
		void NoteStory()
		{
			std::vector<std::uint32_t> story, guarded;
			if (QuestSync::AnyStoryPeople()) {
				std::vector<RE::NiPointer<RE::Actor>> shown;
				{
					std::scoped_lock l{ copyLock };
					for (const auto& [key, copy] : copies) {
						if (copy.actorId != 0 && !copy.spawned && copy.actorId == key.id) {
							if (auto actor = copy.handle.get(); actor && actor->GetFormID() == copy.actorId) {
								shown.push_back(std::move(actor));
							}
						}
					}
				}
				for (const auto& [key, npc] : loaded) {
					if (const auto actor = npc.handle.get(); actor && actor->GetFormID() == npc.id && !key.IsSpawn()) {
						static_cast<void>(QuestSync::StoryHolds(actor.get(), EssentialNow(actor.get())));  // remembered, whoever runs it
					}
				}
				for (const auto& actor : shown) {
					if (const auto hold = QuestSync::StoryHolds(actor.get(), EssentialNow(actor.get())); hold.whose == StoryLives::Whose::kWorlds) {
						story.push_back(actor->GetFormID());
						if (hold.guarded) {
							guarded.push_back(actor->GetFormID());
						}
					}
				}
			}
			static_cast<void>(storyCopyIds.Assign(story));  // (past its room: held for the runner's word, as any other)
			static_cast<void>(storyGuardedIds.Assign(guarded));
		}

		// Our copy of a_key follows its runner's crashing body (NpcRules::HoldsDeath): the session's death waits for the crash.
		bool CrashHeld(const Key& a_key, Clock::time_point a_now)
		{
			std::scoped_lock l{ copyLock };
			const auto       it = copies.find(a_key);
			return it != copies.end() && NpcRules::HoldsDeath(it->second.crashAt, it->second.flyingAt, a_now);
		}

		// The NPCs our player's open menus are about, which stay with this game however long its world stands still
		// (NpcRules::Facts::held): whom they talk with (a merchant's or a trainer's menu opens over the talk), the merchant,
		// and whose things the container menu shows (a pocket, a follower's).
		std::unordered_set<RE::FormID> HeldByMenus()
		{
			std::unordered_set<RE::FormID> out;
			if (const auto target = Conversations::TalkTarget(); target != 0) {
				out.insert(target);
			}
			if (const auto topics = RE::MenuTopicManager::GetSingleton()) {
				if (const auto speaker = topics->speaker.get()) {
					out.insert(speaker->GetFormID());
				}
			}
			const auto ui = RE::UI::GetSingleton();
			const auto add = [&](RE::RefHandle a_handle) {
				if (const auto ref = RE::TESObjectREFR::LookupByHandle(a_handle)) {
					out.insert(ref->GetFormID());
				}
			};
			if (ui && ui->IsMenuOpen(RE::BarterMenu::MENU_NAME)) {
				add(RE::BarterMenu::GetTargetRefHandle());
			}
			if (ui && ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME)) {
				add(RE::ContainerMenu::GetTargetRefHandle());
			}
			return out;
		}

		// What the session makes of one that lives or lies here, and what follows of it: a raise on purpose ends the session's death, and a spawn
		// under a dead one's form id has no part in that death.
		CopyHealth::DeadLooks LooksHere(const Key& key, Loaded& npc, const RE::NiPointer<RE::Actor>& actor, bool ours, bool reanimated, Clock::time_point a_now)
		{
			bool       raisedHere = false;
			std::optional<CopyHealth::Raises::Word> word;
			{
				std::scoped_lock l{ raiseLock };
				raisedHere = raises.Look(npc.id, actor->IsDead(), reanimated, a_now);
				word = raises.Told(npc.id, actor->IsDead(), reanimated, sessionDead.contains(key), a_now);
			}
			if (word && sessionDead.contains(key)) {
				const bool shared = QuestSync::SharesQuest(word->quest);
				const bool counts = theDead.RaisedBy(key, *word, shared);
				logs::info("NPCs: {:08X} lives here by a stage of the quest {:08X} ({}){}", key.id, word->quest, word->friends ? "a friend's" : "ours",
					counts ? "" : shared ? ": not the session's raise" : ": a quest of one's own, so what was seen here tells");
				raisedHere = CopyHealth::RaisedOnPurpose(raisedHere, counts, shared);
			}
			const auto looks = CopyHealth::LookOfDead(actor->IsDead(), reanimated, ours, npc.deathSent, raisedHere);
			// Raised here on purpose (a quest's Resurrect, the console's resurrect: CopyHealth::Raises), in whichever game:
			// the session's raise. It lives here from now; this game asks to run it (as a fight) and, once it does, its
			// health says it lives, which ends the session's death in every game (the server's too) and raises its copies.
			if (raisedHere && looks == CopyHealth::DeadLooks::kSessionsRaise && sessionDead.contains(key)) {
				++counts.sessionRaises;
				logs::info("NPCs: {:08X} is dead in the session and was raised here (a script's or the console's): the session's raise{}", key.id,
					ours ? ", said now" : ", said once this game runs it");
				theDead.Rose(key);
				deadHere.Forget(npc.id);
				SharedRolls::Lives(key.id);
				health.erase(key);  // a copy's runner's death kills it here no more
				npc.deathSent = false;
				npc.reporter.Reset();
				npc.raisedUnrun = !ours;
			}
			if (theDead.Born(key, looks, ourId)) {
				logs::info("NPCs: our spawn {:08X} lives under the form id of one that died before: that death is not its own", key.id);
			}
			if (npc.raisedUnrun) {
				if (ours || actor->IsDead()) {
					npc.raisedUnrun = false;
				} else {
					NoteFight(npc.id, a_now);  // asked for until it is ours
				}
			}
			return looks;
		}

		// One the session has dead that lives here is killed. True: it is not asked for this time.
		bool KillsForSession(const Key& key, const Loaded& npc, const RE::NiPointer<RE::Actor>& actor, CopyHealth::DeadLooks looks, bool reanimated, Clock::time_point a_now)
		{
			// The session has it dead (a death said while it was not loaded here, or before we joined) and it lives
			// here: killed, not asked for (CopyHealth::KillsOnLoad: the host's game keeps its own save's word). A kill
			// that does not take is tried again, the engine's kill then the one that ignores the essential flag; one seen
			// dead here that lives again by no word of the session's (this game's respawn of its cell, a script's or the
			// console's raise in a game that does not run it) is killed again (CopyHealth::DeadHere). Never killed again:
			// - a deliberate raise in any game (CopyHealth::Raises: the engine's resurrect, or one seen dead here that
			//   rose while it stayed loaded), or a raise in the game that runs it of one it saw die while it ran it: the
			//   session's raise, which SendFates says (its health) once this game runs it, and the session has it alive
			//   again;
			// - a body a spell or an effect has up for a while (Reanimated: a thrall, a zombie): the caster's summon,
			//   looked at as the body it still is, and never run.
			// (CopyHealth::LookOfDead)
			if (theDead.Kills(key, looks, ourId == hostId)) {
				const bool alive = looks == CopyHealth::DeadLooks::kRisen;
				if (alive && StoryWord(key, actor.get()) != StoryLives::Word::kKills) {
					return true;  // our own story's: never asked for, as one given up
				}
				// A copy here its runner's death just found alive: TendCopyHealth kills it, this same frame, by whom its runner
				// said (once out of a kill move or a crash). Killed here first it would die by nobody when it was our player's.
				if (const auto copy = health.find(key); CopyHealth::LeftToCopy(alive, copy != health.end() ? &copy->second : nullptr, healthLooks)) {
					return true;
				}
				// (one in a kill move or another pair is left to it, and a copy whose runner's body crashes is left to its
				// crash, and either is killed after if it lives; meanwhile it stays here, never asked for, so nobody takes
				// over a falling body)
				if (!alive || NpcRules::KillsSessionDeadNow(actor->IsInKillMove() || Pairs::Held(actor.get()), CrashHeld(key, a_now))) {
					const auto risenBefore = deadHere.risen;
					switch (deadHere.Look(npc.id, alive, a_now)) {
					case CopyHealth::DeadDo::kKill:
						{
							++counts.killsOnLoad;
							const auto& death = sessionDead[key];
							const auto  by = RemotePlayers::StandInOf(death.killer);
							const auto  tries = deadHere.Tries(npc.id);
							if (tries == 1) {
								logs::info("NPCs: {:08X} is dead in the session (player {}'s kill) and lives here{}: killed", key.id, death.killer,
									deadHere.risen != risenBefore ? " again (it rose here after it died)" : " as it loaded");
							} else {
								logs::warn("NPCs: {:08X} is dead in the session and still lives here: killed again (try {} of {})", key.id, tries, CopyHealth::KILL_TRIES);
							}
							OnWord word;  // the session's word (a copy's kill passes the kill hook as its runner's death does)
							EndDeferredKill(actor.get());
							if (tries % 2 == 1) {
								ActionLog::Did("kill", actor);
								actor->KillImpl(by.get(), 0.0f, true, false);
							} else {
								ActionLog::Did("kill", actor);
								actor->KillImmediate();
							}
							break;
						}
					case CopyHealth::DeadDo::kGiveUp:
						logs::warn("NPCs: {:08X} is dead in the session but this game keeps it alive after {} kills: left alive here, never run (is it essential here only?)", key.id,
							CopyHealth::KILL_TRIES);
						break;
					case CopyHealth::DeadDo::kNothing:
						break;
					}
				}
				if (alive || reanimated) {
					return true;  // (a reanimated body is its caster's: never asked for, never run)
				}
			} else {
				deadHere.Forget(npc.id);
			}
			return false;
		}

		// A kill held here while another game ran it, which no blow explains (a script's: a quest here waits on that
		// death), and its runner never dealt: this game runs it now, so it is put on here. (Our own world's word, not the
		// session's: also for a leader of a story each world has to itself.)
		void PutOwedKill(const Key& key, const Loaded& npc, const RE::NiPointer<RE::Actor>& actor, RE::PlayerCharacter* player, Clock::time_point a_now)
		{
			if (const auto owed = OwedKill(npc.id, actor->IsDead(), a_now)) {
				logs::info("NPCs: {:08X} is ours now, and a script's kill held here while another game ran it is still owed: killed", key.id);
				if (!*owed) {
					NobodyKills(npc.id, a_now);
				}
				OnWord word;
				ActionLog::Did("kill", actor);
				actor->KillImpl(*owed ? player : nullptr, 0.0f, true, false);
			}
		}

		// All that is asked of one before it is decided whether to run it (NpcRules::Decide). held: whom an open menu of ours holds.
		NpcRules::Facts ClaimFacts(const Key& key, Loaded& npc, const RE::NiPointer<RE::Actor>& actor, std::map<Key, std::uint32_t>::const_iterator owner, bool sayDeath, RE::PlayerCharacter* player,
			const std::unordered_set<RE::FormID>& held, Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here, const std::vector<Protocol::PlayerState>& a_friends,
			std::optional<Clock::duration> a_stopped)
		{
			NpcRules::Facts facts;
			facts.owner = owner == owners.end() ? NpcRules::Owner::kNobody : owner->second == ourId ? NpcRules::Owner::kUs : NpcRules::Owner::kOther;
			if (facts.owner == NpcRules::Owner::kNobody) {
				npc.unownedSince = npc.unownedSince.value_or(a_now);
			} else {
				npc.unownedSince.reset();
			}
			facts.unownedSince = npc.unownedSince;
			facts.lastClaim = npc.lastClaim;
			facts.saidFollows = npc.saidFollows;
			const auto at = Read(actor.get());
			if (at && a_here && SameSpace(*at, *a_here)) {
				facts.ours = Distance(*at, *a_here);
			}
			for (const auto& state : a_friends) {
				if (at && SameSpace(*at, state)) {
					const auto d = Distance(*at, state);
					facts.nearestFriend = facts.nearestFriend ? (std::min)(*facts.nearestFriend, d) : d;
				}
			}
			const auto target = actor->GetActorRuntimeData().currentCombatTarget.get();
			// Not in a cell our player left: there it may have them as its target for as long as the buffer keeps it.
			if (target && target.get() == player && (key.IsSpawn() || NpcRules::OursHere(ReadOurs(actor.get())).drawn)) {
				NoteFight(npc.id, a_now);
			}
			// (or a script leads its boss here, and moves it too: one game runs both)
			const bool shaped = (actor->IsInCombat() || Bosses::AtRefuge(actor.get())) && Bosses::Shaped(actor.get());  // how far his script has come is known where he is run
			const bool ledHere = Fights::LeadsHere(actor.get()) || (shaped && facts.owner == NpcRules::Owner::kUs);
			facts.fighting = sayDeath || FoughtLately(npc.id, a_now, a_stopped) || ledHere;
			facts.ledThere = facts.fighting && !ledHere && facts.owner == NpcRules::Owner::kOther &&
							 FightRules::StaysInFight(Fights::Led(actor.get()) || Bosses::Shaped(actor.get()), Fights::Owed(npc.id) || actor->AsActorState()->IsWeaponDrawn());
			facts.sought = Crime::Concerned(npc.id);
			facts.sent = sentHere.contains(key);
			facts.staged = facts.owner == NpcRules::Owner::kUs && actor->IsGuard() && actor->GetCurrentScene() != nullptr;
			const auto ridden = RiddenByOf(actor.get(), player);
			facts.ridden = ridden == RiddenBy::kOurs;
			facts.riddenThere = ridden == RiddenBy::kTheirs;
			facts.followsUs = facts.ridden || (player && FollowsUs(actor.get(), player));
			facts.spawn = key.IsSpawn();
			facts.crashing = npc.crash.Active();
			facts.stopped = a_stopped;
			facts.held = sayDeath || held.contains(npc.id) || (a_stopped && facts.owner == NpcRules::Owner::kUs && actor->GetCurrentScene() != nullptr);
			// Our horse too, got off or not: a friend's game would have it on its own feet, and it would be gone from beside us.
			facts.held = facts.held || (a_stopped && facts.owner == NpcRules::Owner::kUs && OurMount(actor.get(), player));
			facts.cast = casts.contains(key);
			facts.inPair = !actor->IsDead() && (actor->IsInKillMove() || Pairs::Held(actor.get()));
			return facts;
		}

		// a_friends: those whose own world does not stand still (one in a menu takes no NPC over). a_stopped: how long ours has.
		void SendClaims(const SendFn& a_send, Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here, const std::vector<Protocol::PlayerState>& a_friends,
			std::optional<Clock::duration> a_stopped)
		{
			const auto held = a_stopped ? HeldByMenus() : std::unordered_set<RE::FormID>{};
			std::size_t handedOver = 0;
			{
				std::scoped_lock l{ raiseLock };
				raises.Forget(a_now);
			}
			const auto           player = RE::PlayerCharacter::GetSingleton();
			Protocol::NpcClaims  msg;
			const auto           flush = [&] {
				if (!msg.claims.empty()) {
					counts.claims += msg.claims.size();
					a_send(Protocol::Encode(msg), true);
					msg.claims.clear();
				}
			};
			// The dialogue's speaker counts as a fight: talking takes an NPC over.
			if (const auto topics = RE::MenuTopicManager::GetSingleton()) {
				if (const auto speaker = topics->speaker.get()) {
					NoteFight(speaker->GetFormID(), a_now);
				}
			}
			for (auto& [key, npc] : loaded) {
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id) {
					continue;
				}
				const auto owner = owners.find(key);
				const bool ours = owner != owners.end() && owner->second == ourId;
				const bool reanimated = Reanimated(actor.get());
				const auto looks = LooksHere(key, npc, actor, ours, reanimated, a_now);
				if (KillsForSession(key, npc, actor, looks, reanimated, a_now)) {
					continue;
				}
				if (reanimated) {
					continue;  // the same of one the session has no death of, or whose death this game said (KillsOnLoad)
				}
				if (ours) {
					PutOwedKill(key, npc, actor, player, a_now);
				}
				// A body is nobody's to run, unless we ran it as it died (its death is ours to say), or it died here while
				// nobody ran it, after this game saw it alive this session (whoever's blow it was: our player's, an NPC's we
				// run, a trap's): then its death is this game's to say, so it is asked for as a fight and said once granted
				// (SendFates). Refused, another game runs it: a copy here, whose killing blow goes there if our player
				// killed it (CopyHealth::Seen::killedByUs), and which is raised if not. One that died here as a copy is
				// its runner's to say, never ours. One that died in a cell our player left is asked for whoever runs it.
				bool sayDeath = false;
				if (actor->IsDead() && !ours) {
					if (!NpcRules::SaysDeath(owner != owners.end(), npc.aliveUnrun, sessionDead.contains(key), npc.deathOwed)) {
						continue;
					}
					sayDeath = true;
				}
				const auto facts = ClaimFacts(key, npc, actor, owner, sayDeath, player, held, a_now, a_here, a_friends, a_stopped);
				if (facts.owner == NpcRules::Owner::kNobody && placeOwed.contains(key)) {
					continue;
				}
				const auto ask = NpcRules::Decide(facts, a_now);
				if (ask == NpcRules::Ask::kNone) {
					continue;
				}
				npc.lastClaim = a_now;
				if (ask == NpcRules::Ask::kFollower) {
					npc.saidFollows = a_now;
				} else if (ask == NpcRules::Ask::kHave || ask == NpcRules::Ask::kRelease) {
					npc.saidFollows.reset();  // the book holds it as no follower of ours after this
				}
				if (ask == NpcRules::Ask::kRelease && a_stopped) {
					++handedOver;
				}
				msg.claims.push_back({ key, NpcRules::WhyOf(ask) });
				if (msg.claims.size() >= Protocol::MAX_NPC_CLAIMS) {
					flush();
				}
			}
			flush();
			if (handedOver != 0) {
				counts.handedInMenu += handedOver;
				logs::info("NPCs: our world has stood still for {:.0f} s (a menu): {} NPC(s) near a friend let go of for their game to run", std::chrono::duration<float>(*a_stopped).count(),
					handedOver);
			}
		}

		bool WithAFriend(RE::Actor* a_actor, const std::vector<Protocol::PlayerState>& a_friends)
		{
			const auto at = a_friends.empty() ? std::nullopt : Space(a_actor);
			return at && std::ranges::any_of(a_friends, [&](const Protocol::PlayerState& a_friend) { return SameSpace(*at, a_friend); });
		}

		// The NPCs we run: their states at their rate, their gear when it changed, and their events as they came.
		void SendOurs(const SendFn& a_send, Clock::time_point a_now, const std::vector<Protocol::PlayerState>& a_friends)
		{
			Protocol::NpcStates states;
			const auto          flush = [&] {
				if (!states.npcs.empty()) {
					counts.statesSent += states.npcs.size();
					a_send(Protocol::Encode(states), false);
					states.npcs.clear();
				}
			};
			std::unordered_set<RE::FormID> run;
			for (auto& [key, npc] : loaded) {
				if (!Runs(key)) {
					continue;
				}
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id) {
					continue;
				}
				run.insert(npc.id);
				if (a_now >= npc.nextGear) {
					npc.nextGear = a_now + GEAR_EVERY;
					auto gear = GearOf(actor.get(), key);
					if (gear != npc.sentGear) {
						a_send(Protocol::Encode(gear), true);
						npc.sentGear = std::move(gear);
						++counts.gearSent;
					}
				}
				// A body's place is its fall's (shared with deaths), not a walk's; but one that died flying is followed while
				// it falls and slides (NpcRules::Crash), so its copies die where it comes to rest.
				const bool dead = actor->IsDead();
				if (dead) {
					if (!npc.crash.Started() && npc.flying) {
						logs::info("NPCs: {:08X} died flying: its copies follow its body until it lies still", npc.id);
					}
					npc.crash.Died(npc.flying, a_now);
				} else {
					npc.flying = Flying(actor.get());  // each frame, not with its states: they are a second apart where no friend is
					if (npc.crash.Started()) {
						npc.crash.Reset();
					}
				}
				const bool due = a_now >= npc.nextState;
				if ((dead && !npc.crash.Active()) || !NpcRules::SendsNow(due, npc.alone, !due && npc.alone && WithAFriend(actor.get(), a_friends))) {
					continue;
				}
				auto state = Read(actor.get());
				if (!state) {
					continue;
				}
				if (dead && !npc.crash.Follow(state->x, state->y, state->z, a_now)) {
					++counts.crashes;
					logs::info("NPCs: {:08X}'s body lies still: its copies die there", npc.id);
					continue;
				}
				const auto graph = GraphOf(actor.get(), npc.kind, dead);
				if (std::exchange(npc.landing, graph.landing) != graph.landing && flightsLogged++ < FLIGHTS_LOGGED) {
					logs::info("NPCs: {:08X}, run here, {}", npc.id, graph.landing ? "lands" : npc.flying ? "lands no more, and flies" : "is down");
				}
				std::optional<float> nearest;
				const auto           consider = [&](const Protocol::PlayerState& a_player) {
					if (SameSpace(*state, a_player)) {
						const auto d = Distance(*state, a_player);
						nearest = nearest ? (std::min)(*nearest, d) : d;
					}
				};
				for (const auto& friendState : a_friends) {
					consider(friendState);
				}
				const auto every = NpcRules::SendEvery(actor->IsInCombat(), nearest, npc.crash.Active());
				npc.alone = !nearest;
				npc.nextState = NpcRules::NextState(a_now, npc.nextState, every);
				state->sequence = sequences.Next(key);
				state->sentMs = Protocol::SentMs(a_now);
				states.npcs.push_back({ key, BaseOf(actor.get()), *state, graph });
				if (states.npcs.size() >= Protocol::MAX_NPC_STATES) {
					flush();
				}
			}
			flush();

			// The events the hook heard of the ones we run, and from now on those of the ones we run now.
			std::vector<Heard> events;
			{
				std::scoped_lock l{ eventLock };
				events.swap(heard);
				runIds = std::move(run);
				recording.store(runIds.size(), std::memory_order_relaxed);
			}
			if (events.empty()) {
				return;
			}
			std::unordered_map<RE::FormID, Key> keyOf;
			for (const auto& [key, npc] : loaded) {
				keyOf.emplace(npc.id, key);
			}
			Protocol::NpcActions actions;
			for (auto& event : events) {
				const auto key = keyOf.find(event.id);
				if (key == keyOf.end() || !Runs(key->second)) {
					continue;
				}
				if (SpellRules::CastEvent(event.event)) {
					++loaded[key->second].castsSent;
				}
				pairActionsSent += PairRules::PairEvent(event.event) ? 1 : 0;  // (Pairs::EventsStay keeps them: the rig reads 0)
				actions.actions.push_back({ key->second, event.sentMs, std::move(event.event), event.stagger });
				if (actions.actions.size() >= Protocol::MAX_NPC_ACTIONS) {
					counts.actionsSent += actions.actions.size();
					a_send(Protocol::Encode(actions), true);
					actions.actions.clear();
				}
			}
			if (!actions.actions.empty()) {
				counts.actionsSent += actions.actions.size();
				a_send(Protocol::Encode(actions), true);
			}
		}

		// ---- raised dead (RaisedRules.h) ----
		float HealthOf(RE::Actor* a_actor);
		// Ours, or one that lives here while a friend's world has it dead and raised: no copy of theirs, whatever their game says.
		bool KeptOurs(const Key& a_key, RE::Actor* a_actor, bool a_placed)
		{
			return ourUps.contains(a_key) || (!a_placed && !a_key.IsSpawn() && storyLeft.Has(a_key.id)) ||
			       (theirUps.contains(a_key) && !a_placed && !a_key.IsSpawn() && !stood.contains(a_key) && !a_actor->IsDead() && !Reanimated(a_actor));
		}

		// At each change of `stood`.
		void NoteStood()
		{
			std::vector<std::uint32_t> ids;
			for (const auto& [key, one] : stood) {
				if (!one.unseen) {
					ids.push_back(one.id);
				}
			}
			std::ranges::sort(ids);
			static_cast<void>(stoodIds.Assign(ids));  // (the rest: a kill move's kill on it is held all the same, KillHook)
		}

		void KeepBodiesUnseen()
		{
			NoteStood();
			std::set<std::uint32_t> ids;
			for (const auto& [key, one] : stood) {
				if (one.unseen) {
					ids.insert(one.id);
				}
			}
			OutOfSight::KeepBodies(ids);
		}

		RE::NiPointer<RE::Actor> ActorOfStood(const Stood& a_one)
		{
			auto actor = a_one.handle.get();
			return actor && actor->GetFormID() == a_one.id && !actor->IsDeleted() ? actor : nullptr;
		}

		// What showed a friend's raised body lies again (none here any more: nothing).
		RE::NiPointer<RE::Actor> LayStood(const Stood& a_one)
		{
			auto actor = ActorOfStood(a_one);
			if (actor) {
				if (a_one.inSave) {
					SetLife(actor.get(), RaisedRules::LIFE_RAISED);  // dead for the save alone: it still stands
				}
				if (!actor->IsDead()) {
					LayDown(actor.get());
				}
			}
			return actor;
		}

		// a_actor, alive, shows a friend's raised body from now, in the state the engine has such a one in. a_told: its death had
		// been told before it was raised here (RaisedRules::DeathTold).
		void StandUp(const Key& a_key, RE::Actor* a_actor, bool a_placed, bool a_told)
		{
			if (const auto it = stood.find(a_key); it != stood.end() && it->second.id != a_actor->GetFormID()) {
				static_cast<void>(LayStood(it->second));  // another actor showed it till now (our own, a placed copy from here)
			}
			SetLife(a_actor, RaisedRules::LIFE_RAISED);
			if (RaisedRules::DeathTold(a_told, a_placed)) {
				a_actor->GetActorRuntimeData().boolBits.set(RE::Actor::BOOL_BITS::kSetOnDeath);  // engine-direct: no call sets it but the end of a dying, which tells of the death, +6A1170
			}
			stood[a_key] = { .handle = a_actor->GetHandle(), .id = a_actor->GetFormID(), .placed = a_placed };
			NoteStood();
			logs::info("NPCs: {}, which player {}'s spell raised, stands here (our {:08X})", KeyText(a_key), theirUps[a_key].player, a_actor->GetFormID());
		}

		// Each look at the actor that shows a friend's raised body: false while it is to be left lying (its caster is elsewhere
		// with it, and it is seen there, not here as well).
		bool ShowsRaised(const Key& a_key, RE::Actor* a_actor, bool a_placed, bool a_noStates, Clock::time_point a_now)
		{
			const auto up = theirUps.find(a_key);
			if (up == theirUps.end()) {
				return true;
			}
			auto& since = up->second.noStatesSince;
			since = a_noStates ? std::optional{ since.value_or(a_now) } : std::nullopt;
			const auto it = stood.find(a_key);
			if (since && RaisedRules::LiesUnseen(a_placed, a_noStates, a_now - *since)) {
				if (it == stood.end() || !it->second.unseen) {
					if (!a_actor->IsDead()) {
						LayDown(a_actor);
					}
					stood[a_key] = { .handle = a_actor->GetHandle(), .id = a_actor->GetFormID(), .unseen = true };
					KeepBodiesUnseen();
					logs::info("NPCs: {} is elsewhere with player {}, who raised it: our body {:08X} is out of sight till it falls or is back", KeyText(a_key), up->second.player,
						a_actor->GetFormID());
				}
				return false;
			}
			if (a_noStates && !a_placed) {
				return false;  // not raised before its game says where it is
			}
			if (it != stood.end() && it->second.unseen) {
				stood.erase(it);
				KeepBodiesUnseen();
			}
			if (RaisedRules::StandsAsRaised(LifeOf(a_actor), false, a_placed)) {
				StandUp(a_key, a_actor, a_placed, false);
			}
			return true;
		}

		// A friend's raised body fell, or its caster is gone: what showed it here lies as a body again.
		void FriendsFell(const Key& a_key)
		{
			if (theirUps.erase(a_key) == 0) {
				return;
			}
			const auto it = stood.find(a_key);
			if (it != stood.end()) {
				if (const auto actor = LayStood(it->second)) {
					logs::info("NPCs: {}, raised by a friend, lies again here (our {:08X})", KeyText(a_key), actor->GetFormID());
				}
				stood.erase(it);
				KeepBodiesUnseen();
			}
			const auto own = a_key.IsSpawn() ? nullptr : RE::TESForm::LookupByID<RE::Actor>(a_key.id);
			if (RaisedRules::StaysDead(a_key.IsSpawn(), sessionDead.contains(a_key), own && own->IsDead())) {
				if (health.size() < Protocol::MAX_NPCS || health.contains(a_key)) {
					auto& copy = health[a_key] = {};  // what it took and showed while it was up is over
					copy.Died(true);                  // an old death: nobody's kill now
				}
				return;
			}
			health.erase(a_key);
			std::scoped_lock l{ copyLock };
			if (const auto copy = copies.find(a_key); copy != copies.end() && copy->second.spawned) {
				TakeAwaySpawn(a_key, copy->second, "a friend's raised body, no death of this world's");
			}
		}

		// Ours was raised by a friend too, whose word came first: ours lies again and its spell ends, with nothing it carries
		// touched. It lies before the effect ends, which would kill it otherwise (+5DAA70, ID 34751).
		void GiveUpOurs(const Key& a_key)
		{
			const auto it = ourUps.find(a_key);
			if (it == ourUps.end()) {
				return;
			}
			const auto actor = it->second.handle.get();
			ourUps.erase(it);
			if (!actor || actor->IsDeleted()) {
				return;
			}
			const auto commander = actor->GetCommandingActor();
			const auto maker = FindMaker(actor.get(), commander.get());
			if (Reanimated(actor.get())) {
				LayDown(actor.get());
			}
			if (maker.effect) {
				maker.effect->Dispel(true);
			}
			logs::info("NPCs: {} was raised by a friend first: our spell on it ended", KeyText(a_key));
		}

		// Those our player's spells, and those of the NPCs we run, have up: said as they stand, their health, their fall.
		void TendOurUps(const SendFn& a_send, Clock::time_point a_now)
		{
			using What = Protocol::UpWhat;
			if (!upsAsked) {
				upsAsked = true;
				a_send(Protocol::Encode(Protocol::NpcUp{}), true);
			}
			const auto down = [&](const Key& a_key, Protocol::UpEnd a_end) {
				a_send(Protocol::Encode(Protocol::NpcUp{ .key = a_key, .what = What::kDown, .end = a_end }), true);
			};
			for (const auto& key : std::exchange(ourDowns, {})) {
				down(key, Protocol::UpEnd::kLeft);
			}
			const auto       player = RE::PlayerCharacter::GetSingleton();
			std::vector<Key> taken;
			for (const auto& [key, npc] : loaded) {
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id || !Reanimated(actor.get()) || ourUps.contains(key) || stood.contains(key)) {
					continue;
				}
				const auto by = CommanderOf(actor.get(), player);
				if (by != NpcRules::Commander::kOurPlayer && by != NpcRules::Commander::kOurNpc) {
					continue;
				}
				const auto life = key.IsSpawn() ? 0 : SharedRolls::LifeHere(npc.id, true);
				const bool old = !key.IsSpawn() && life < SharedRolls::SessionLife(npc.id);  // its cell brought it back elsewhere since
				ourUps[key] = { .handle = npc.handle, .id = npc.id, .alone = old, .life = life };
				Allies::LookSoon();
				logs::info("NPCs: {} is up here by a spell of {}{}", KeyText(key), by == NpcRules::Commander::kOurPlayer ? "our player's" : "an NPC's we run",
					upsPassed ? "" : " (this session's server passes no such word on)");
				wereUp.insert(key);
				if (!old && theirUps.contains(key)) {
					taken.push_back(key);
				}
			}
			for (const auto& key : taken) {
				GiveUpOurs(key);
			}
			for (auto it = ourUps.begin(); it != ourUps.end();) {
				auto&      up = it->second;
				const auto actor = up.handle.get();
				RaisedRules::Seen seen{ .there = actor && actor->GetFormID() == up.id && !actor->IsDeleted() };
				if (seen.there) {
					seen.life = LifeOf(actor.get());
					seen.has3D = actor->Is3DLoaded();
					const auto commander = actor->GetCommandingActor();
					seen.effect = seen.life != RaisedRules::LIFE_RAISED && FindMaker(actor.get(), commander.get()).effect != nullptr;
				}
				if (up.rules.Fell(seen, a_now)) {
					if (up.said) {
						down(it->first, Protocol::UpEnd::kFell);
					}
					logs::info("NPCs: {}, up by a spell here, fell", KeyText(it->first));
					it = ourUps.erase(it);
					continue;
				}
				if (upsPassed && !up.alone && seen.life == RaisedRules::LIFE_RAISED) {
					const auto max = actor->GetActorValueMax(RE::ActorValue::kHealth);
					const auto share = CopyHealth::LivingShare(CopyHealth::ShareOf(HealthOf(actor.get()), max));
					if (up.reporter.Due(share, hitApplied.contains(it->first), a_now)) {
						up.reporter.Sent(share, a_now);
						a_send(Protocol::Encode(Protocol::NpcUp{ .key = it->first, .what = What::kUp, .share = share, .life = up.life }), true);
						if (!std::exchange(up.said, true)) {
							logs::info("NPCs: {} is up by a spell here: said to the session", KeyText(it->first));
						}
					}
				}
				++it;
			}
		}

		// What TendCopies found to do for a copy while it held copyLock, done after it: these call the game at length. Each takes the
		// lock itself, and only for as long as it says.
		struct Work
		{
			Key                   key;
			bool                  place = false;
			bool                  body = false;   // ... as a body: with no scripts, killed as it stands there
			bool                  check = false;  // read its gear back (else: dress it)
			bool                  magicka = false;  // give back the magicka it spent here (else: its gear)
			bool                  recell = false;   // keep it in the cell under it (CellKeep.h)
			bool                  snap = false;     // a far copy: placed at its runner's (at), its AI left running (NpcRules::FarSnaps)
			std::uint32_t         base = 0;
			Protocol::PlayerState at;
		};

		// Places a copy, or a body that is owed. copyLock once the game has placed it, or not.
		void PlaceCopy(const Work& job, Clock::time_point a_now)
		{
			GameThread::Stage("NpcSync::PlaceActor", job.base);
			const bool bare = NpcRules::OfLoadOrder(job.key) || job.body;
			placingOurs = { .base = bare ? RE::TESForm::LookupByID(job.base) : nullptr };
			const auto actor = PlaceActor(job.base, job.at);
			const bool kept = placingOurs.kept;
			placingOurs = {};
			if (actor && bare && !kept) {
				std::scoped_lock l{ copyLock };
				const bool       empty = actor->IsDeleted();
				RemotePlayers::TakeOut(actor, a_now, bare);
				if (empty) {
					// Its base's leveled list gave nobody: made deleted (+1DCBA0), and no event is sent for such a one (+2E7400).
					logs::warn("NPCs: the game made nobody for {} (base {:08X})", KeyText(job.key), job.base);
					if (const auto it = copies.find(job.key); it != copies.end()) {
						it->second.placeAfter = a_now + 10s;
					}
					return;
				}
				// The game took another way than the one read: its story's scripts may be on it. Out, and no more of them.
				scriptsHooked = false;
				logs::error("NPCs: the copy of {} was made without the scripts hook seeing it: taken out, and no friend's NPC whose own is elsewhere here is shown from now on, nor any body placed again",
					KeyText(job.key));
				return;
			}
			std::scoped_lock l{ copyLock };
			const auto       it = copies.find(job.key);
			if (!actor) {
				logs::warn("NPCs: the game placed no actor for {} (base {:08X})", KeyText(job.key), job.base);
				if (it != copies.end()) {
					it->second.placeAfter = a_now + 10s;
				}
				return;
			}
			if (it == copies.end() || it->second.actorId != 0) {
				RemotePlayers::TakeOut(actor, a_now, bare);  // no longer wanted, or shown already
				return;
			}
			auto& copy = it->second;
			copy.handle = actor->GetHandle();
			copy.actorId = actor->GetFormID();
			Allies::LookSoon();
			copy.takenUp = false;
			copy.leftId = 0;  // one that left with its cell goes when it is back
			copy.spawned = true;
			copy.placedAt = a_now;
			copy.placedBase = actor->GetObjectReference() ? actor->GetObjectReference()->GetFormID() : 0;
			copy.geared = false;
			copy.mirror = !job.body;
			copy.bodyBack = job.body;
			copy.asBody = job.body;
			if (job.body) {
				logs::info("NPCs: the body of {} placed again where it lay", KeyText(job.key));
			}
			copy.bodyAt.reset();
			copyByActor[actor] = job.key;
			{
				std::scoped_lock h{ heldLock };
				CopyHealth::IdGone(copy.actorId, held, lifts, nobodys, npcMoves);  // (whatever had this id before)
				held.Back(copy.actorId, { job.key.id, job.key.spawner });
			}
			NoteCopyIds();  // before its first kill, which may come this frame (a body back after a save)
			RemotePlayers::SetCopies(copyByActor.size());
			++counts.spawnsPlaced;
			logs::info("NPCs: {} shown by a copy {:08X} of {:08X} at ({:.0f},{:.0f},{:.0f}){}", KeyText(job.key), copy.actorId, job.base, job.at.x, job.at.y, job.at.z,
				job.key.IsSpawn() ? std::string{} : OursText(job.key.id));
		}

		// Puts a far copy at its runner's, its AI left running. copyLock to find its actor, and again to note its cell; never while it is moved.
		void SnapCopy(const Work& job, Clock::time_point a_now)
		{
			RE::NiPointer<RE::Actor> actor;
			{
				std::scoped_lock l{ copyLock };
				if (const auto it = copies.find(job.key); it != copies.end() && !it->second.mirror && it->second.mode == NpcRules::Mode::kFar && it->second.actorId != 0) {
					actor = it->second.handle.get();
				}
			}
			if (actor && actor->Is3DLoaded() && !actor->IsDead()) {
				ActionLog::Did("move", actor);
				actor->SetPosition(Numbers::Point(RE::NiPoint3{ job.at.x, job.at.y, job.at.z }, actor->GetPosition(), "a far copy's place"), true);  // engine-direct: the game's own placing, +6770A0
				ActorEngine::NotePlaced(actor.get());
				actor->SetHeading(Numbers::Angle(job.at.heading, actor->GetAngleZ(), "a far copy's heading"));
				++counts.farSnaps;
				bool waits = false;
				CellKeep::Keep(actor.get(), &waits);
				std::scoped_lock l{ copyLock };
				if (const auto it = copies.find(job.key); it != copies.end()) {
					it->second.cellOwed = waits;
					it->second.nextCellCheck = a_now + SpaceRules::CELL_CHECK_EVERY;
				}
			}
		}

		// Keeps a copy in the cell under it (CellKeep.h). copyLock to find its actor, and again to note its cell; never while it is moved.
		void KeepCopysCell(const Work& job)
		{
			RE::NiPointer<RE::Actor> actor;
			{
				std::scoped_lock l{ copyLock };
				if (const auto it = copies.find(job.key); it != copies.end() && (it->second.mirror || it->second.cellOwed) && it->second.actorId != 0) {
					actor = it->second.handle.get();
				}
			}
			bool       waits = false;
			const auto moved = actor ? CellKeep::Keep(actor.get(), &waits) : std::nullopt;
			{
				std::scoped_lock l{ copyLock };
				if (const auto it = copies.find(job.key); it != copies.end()) {
					it->second.cellOwed = it->second.cellOwed && waits;
				}
			}
			if (moved) {
				++(moved->mount ? counts.recelledMounts : counts.recelled);
				logs::info("NPCs: copy {:08X} of {:08X}{} moved from cell {:08X} into {:08X}, the one under it", actor->GetFormID(), job.key.id,
					moved->mount ? std::format(" (its mount {:08X})", moved->actor) : "", moved->from, moved->to);
			}
		}

		// Reads back what a copy wears and holds. copyLock once that is read.
		void CheckCopysGear(const Work& job, const RE::NiPointer<RE::Actor>& actor, const Protocol::NpcGear& gear)
		{
			// Read back what it wears and holds now, a while after it was dressed.
			const auto shown = Gear::Check(gear, actor.get());
			const bool magic = Gear::HoldsMagic(actor.get());
			std::scoped_lock l{ copyLock };
			if (const auto it = copies.find(job.key); it != copies.end() && it->second.actorId == actor->GetFormID()) {
				it->second.holdsMagic = magic;
			}
			if (const auto it = copies.find(job.key); it != copies.end() && it->second.actorId == actor->GetFormID() && it->second.gear == gear && it->second.geared) {
				if (!shown.Complete(it->second.gearLacks) && (!it->second.wears || it->second.wears->Complete(it->second.gearLacks))) {
					logs::info("NPCs: copy {:08X} of {:08X} does not show its runner's gear: wears {}/{} of it, {} left on, hands {}/{}, ammo {} ({} it lacks)", actor->GetFormID(),
						job.key.id, shown.matched, shown.named, shown.extra, shown.right ? "ok" : "differ", shown.left ? "ok" : "differ", shown.ammo ? "ok" : "differs",
						it->second.gearLacks);
				}
				it->second.wears = shown;
				if (NpcRules::RedressesHands(shown, it->second.handRedresses)) {
					++it->second.handRedresses;
					it->second.geared = false;  // dressed again by the next pass (only its hands change: PlanGear)
					++counts.handRedresses;
					logs::info("NPCs: copy {:08X} of {:08X} holds other than its runner's NPC (hands {}/{}): dressed again ({} of {})", actor->GetFormID(), job.key.id,
						shown.right ? "ok" : "differ", shown.left ? "ok" : "differ", it->second.handRedresses, NpcRules::HAND_REDRESSES);
				}
			}
		}

		// Dresses a copy as its runner's NPC is. copyLock once it is dressed.
		void DressCopy(const Work& job, Clock::time_point a_now, const RE::NiPointer<RE::Actor>& actor, const Protocol::NpcGear& gear, bool mayAdd)
		{
			const auto dressed = Gear::Dress(gear, mayAdd, actor.get());
			ReadyVoice(gear, mayAdd, actor.get());
			const bool       magic = Gear::HoldsMagic(actor.get());
			std::scoped_lock l{ copyLock };
			if (const auto it = copies.find(job.key); it != copies.end() && it->second.actorId == actor->GetFormID() && it->second.gear == gear) {
				it->second.holdsMagic = magic;
				it->second.geared = true;
				it->second.gearLacks = dressed.missing;
				it->second.wears.reset();
				it->second.nextWearCheck = a_now + WEAR_CHECK_AFTER;
			}
			counts.gearMissing += dressed.missing;
			counts.gearSkipped += dressed.skipped;
			counts.gearTakenOff += dressed.unequipped;
			logs::debug("NPCs: copy {:08X} of {:08X} took off {} and put on {} of its runner's items ({} it lacks, {} left to its runner)", actor->GetFormID(), job.key.id, dressed.unequipped, dressed.equipped,
				dressed.missing, dressed.skipped);
		}

		// A copy's gear: read back, or put on. copyLock to find its actor and its gear.
		void TendCopysGear(const Work& job, Clock::time_point a_now)
		{
			RE::NiPointer<RE::Actor> actor;
			Protocol::NpcGear        gear;
			bool                     mayAdd = false;
			{
				std::scoped_lock l{ copyLock };
				const auto       it = copies.find(job.key);
				if (it == copies.end() || !it->second.gear || it->second.actorId == 0) {
					return;
				}
				actor = it->second.handle.get();
				gear = *it->second.gear;
				mayAdd = it->second.spawned;
			}
			if (!actor || !actor->Is3DLoaded()) {
				return;
			}
			if (!magicHookAsked) {
				// The effect hook that keeps a copy from making anything here goes in with the first copy dressed, if
				// no stand-in put it in yet.
				magicHookAsked = true;
				RemotePlayers::HookMagic(actor.get());
			}
			if (job.check) {
				CheckCopysGear(job, actor, gear);
			} else {
				DressCopy(job, a_now, actor, gear, mayAdd);
			}
		}

		// Its body, and what is owed of one: whether the copy stays for its body. a_here: our player. Under copyLock.
		bool KeepsBody(const Key& key, Copy& copy, bool theirs, const std::optional<Protocol::PlayerState>& a_here)
		{
			// A spawn's copy lying dead near our player is kept (NpcRules::KeepsSpawnBody): its death scripts run.
			bool keepBody = false;
			if (key.IsSpawn() || copy.spawned) {
				const auto held = copy.handle.get();
				const auto body = held && held->GetFormID() == copy.actorId && !held->IsDeleted() && held->IsDead() ? held.get() : nullptr;
				if (body) {
					// A load-order NPC's stays shut: the session has its things as that reference's, not this copy's, and
					// what this copy carries is no one's to take.
					// Nor before it holds what the spawn's body held when a copy of it lay here before.
					if (!copy.opened && copy.spawned && key.IsSpawn() && LootSync::BodyHolds(key, body)) {
						// Placed blocked to activation (PlaceActor: a living copy is nothing to say to here). A body
						// is searched by activating it (TESObjectREFR::ActivateRef +2F11B0, ID 19796, refuses a
						// reference whose ExtraFlags hold kBlockActivate), and its loot is the session's
						// (LootSync names the spawn, protocol 43): let it be searched from now.
						body->extraList.SetExtraFlags(static_cast<RE::ExtraFlags::Flag>(
							std::to_underlying(RE::ExtraFlags::Flag::kBlockActivate) | std::to_underlying(RE::ExtraFlags::Flag::kBlockPlayerActivate) |
							std::to_underlying(RE::ExtraFlags::Flag::kBlockActivateText)), false);
						copy.opened = true;
						++counts.bodiesOpened;
						logs::info("NPCs: the copy {:08X} of player {}'s spawn {:08X} lies dead here: it may be searched (its loot the session's)", copy.actorId, key.spawner, key.id);
					}
					copy.bodyBack = false;  // dead here: the body keep holds it from now
					if (const auto at = Read(body); at && copy.spawned) {
						copy.bodyLies = at;
					}
					const auto fromUs = FromUs(Read(body), a_here);
					// Kept while our player's container menu shows it, however long (finding F3 of the TLA+ specs).
					keepBody = NpcRules::KeepsSpawnBody(true, fromUs, LootSync::MenuShows(copy.actorId), copy.gone);
					// Owed if it goes below, our player far from it.
					copy.bodyAt = !keepBody && copy.spawned && NpcRules::OwesBody(true, theirs, copy.OldBody(), fromUs) ? copy.bodyLies : std::nullopt;
				} else if (!held || held->GetFormID() != copy.actorId || held->IsDeleted()) {
					// Gone from our world, its cell let go of behind our player: they come back to it.
					if (copy.bodyLies && NpcRules::OwesBody(true, theirs, copy.OldBody(), FromUs(copy.bodyLies, a_here))) {
						copy.bodyAt = copy.bodyLies;
					}
					copy.bodyLies.reset();
				} else {
					copy.bodyLies.reset();
					// It lives, raised before it was killed here or after: its next death is one, and counts.
					if (const auto told = health.find(key); told != health.end() && !told->second.RunnerDead()) {
						copy.bodyBack = false;
					}
					copy.asBody = copy.asBody && copy.bodyBack;
					// Raised (TendCopyHealth's kRevive blocks it at once; this catches any other way back to life).
					if (held && held->GetFormID() == copy.actorId && !held->IsDeleted() && NpcRules::BlocksAgain(copy.opened, held->IsDead())) {
						BlockActivation(held.get());
						copy.opened = false;
						copy.pressable = false;
						++counts.bodiesClosed;
						logs::info("NPCs: the copy {:08X} of player {}'s spawn {:08X} lives again: blocked to activation again", copy.actorId, key.spawner, key.id);
					}
				}
			}
			return keepBody;
		}

		// A friend's made NPC that nobody runs now: ours again, or kept as ours. False: neither, its copy goes as any other's. True: this
		// copy is to be forgotten. Under copyLock.
		bool LetMadeGo(const Key& key, Copy& copy)
		{
			const auto held = copy.handle.get();
			const bool there = held && held->GetFormID() == copy.actorId && !held->IsDeleted() && held->Is3DLoaded();
			const auto their = theirMade.find(key);
			const auto letGo = MadeRules::OnLetGo({ .placed = copy.spawned,
				.twin = copy.twin,
				.known = !Horses::Friends(key) && their != theirMade.end() && !their->second.source.Gone() && !copy.OldBody(),
				.there = there,
				.body = copy.bodyBack || (held && held->IsDead()),
				.doubled = there && Bosses::IsDouble(copy.placedBase) });
			if (letGo != MadeRules::LetGo::kTakeAway) {
				if (held) {
					copyByActor.erase(held.get());
					LetCopyGo(held.get());
				}
				health.erase(key);
				if (letGo == MadeRules::LetGo::kUnpair) {
					if (const auto m = ourMade.find(copy.actorId); m != ourMade.end()) {
						MadeRules::Again(m->second.rules);
					}
					++madeCounts.unpaired;
					logs::info("NPCs: player {}'s made NPC {:08X} is nobody's now: our own {:08X} that showed it is ours again", key.spawner, key.id, copy.actorId);
				} else {
					OurMade adoptee{ .handle = held->GetHandle() };
					adoptee.rules.source = their->second.source;
					adoptee.rules.adopted = true;
					ourMade[copy.actorId] = adoptee;
					adopted[copy.actorId] = { held->GetHandle(), copy.placedBase };
					++madeCounts.adopted;
					logs::info("NPCs: player {}'s made NPC {:08X} is nobody's now and stands here: our copy {:08X} of it is kept as ours{}", key.spawner, key.id,
						copy.actorId, held->IsDead() ? " (a body)" : "");
				}
				return true;
			}
			return false;
		}

		// One no other game runs: whether its copy is to be forgotten; what is to be done with its actor is done. Under copyLock.
		bool UnrunGoes(const Key& key, Copy& copy, bool nobody, bool keepBody, Clock::time_point a_now, std::size_t& unrunBodies)
		{
			// A friend's made NPC nobody runs now (its maker's game let it go, or the maker left): our own NPC
			// that showed it is ours again (said as our made NPC), and a copy we placed of it that stands here
			// is kept as ours (docs/DESIGN.md, "Run-time NPCs"; MadeRules::OnLetGo).
			if (key.IsSpawn() && nobody && (copy.twin || copy.spawned)) {
				if (LetMadeGo(key, copy)) {
					return true;
				}
			}
			const bool fresh = !copy.buffer.snapshots.empty() && a_now - copy.buffer.snapshots.back().stamp < FORGET_COPY;
			const bool owed = nobody && key.IsSpawn() && NpcRules::KeepsUnrunBody(copy.OldBody(), copy.bodyAt.has_value(), copy.bodyBack, a_now - copy.placedAt, unrunBodies);
			unrunBodies += owed ? 1 : 0;
			if (NpcRules::CopyGoes(nobody, fresh, copy.gone, keepBody || owed)) {
				const auto held = copy.handle.get();
				TakeAwaySpawn(key, copy, copy.gone ? "deleted in its runner's game" : nobody ? "nobody runs it" : "run here now");
				if (held) {
					RemotePlayers::StopLegs(held.get());
				}
				return true;
			}
			return false;
		}

		// What shows a copy here.
		struct Showing
		{
			RE::Actor*     actor = nullptr;
			NpcRules::Ours ours;  // a load-order NPC's own reference here
			bool           changed = false;  // ... which is something else in its runner's game
		};

		// The actor that shows a spawn here; none: it is gone, or not drawn. Under copyLock.
		RE::Actor* ShowsSpawn(const Key& key, Copy& copy, std::set<std::uint32_t>& horsesNear, std::vector<std::uint32_t>& openHorses)
		{
			RE::Actor* actor = nullptr;
			const auto held = copy.handle.get();
			actor = held && held->GetFormID() == copy.actorId && !held->IsDeleted() ? held.get() : nullptr;
			if (copy.twin) {
				if (!actor) {
					// our own NPC that showed it is gone (its quest done with it here): a copy may be placed now
					++madeCounts.unpaired;
					logs::info("NPCs: our own {:08X} that showed player {}'s made NPC {:08X} is gone from our world", copy.actorId, key.spawner, key.id);
					copy.twin = false;
					copy.handle = {};
					copy.actorId = 0;
					copy.mirror = false;
					copy.geared = false;
				} else if (!actor->Is3DLoaded() || actor->IsDisabled()) {
					actor = nullptr;  // not drawn here now: neither moved nor stood in for
				}
			} else if (!actor && copy.actorId != 0) {
				TakeAwaySpawn(key, copy, "gone from the world");
			}
			if (actor && copy.spawned && NpcRules::OfLoadOrder(key)) {
				horsesNear.insert(key.id);
			}
			if (actor && copy.spawned && !actor->IsDead()) {
				if (const bool open = Horses::MayPress() && Horses::Friends(key); open != copy.pressable) {
					BlockActivation(actor, !open);
					copy.pressable = open;
				}
				if (copy.pressable) {
					openHorses.push_back(copy.actorId);
				}
			}
			return actor;
		}

		// What shows an NPC of the load order here: our own, a copy we placed, or nothing. Under copyLock.
		void ShowsOfLoadOrder(const Key& key, Copy& copy, bool othersRun, bool keepBody, const std::optional<StateBuffer::Sampled>& sample, Clock::time_point a_now,
			const std::optional<Protocol::PlayerState>& a_here, std::set<std::uint32_t>& apartNear, Showing& showing)
		{
			auto& [actor, ours, changed] = showing;
			const auto found = othersRun ? RE::TESForm::LookupByID<RE::Actor>(key.id) : nullptr;
			auto read = ReadOurs(found);
			if (!NpcRules::OursHere(read).coming) {
				copy.comingSince.reset();
			} else if (!copy.comingSince) {
				copy.comingSince = a_now;
			}
			read.waited = copy.comingSince ? a_now - *copy.comingSince : NpcRules::Clock::duration::zero();
			ours = NpcRules::OursHere(read);
			// A friend's follower: a placed copy shows them, and ours stays where it is, out of sight while that
			// copy is near (FollowerRules::Apart). No copy is placed without the scripts' hook: ours shows them then.
			if (scriptsHooked && othersRun && !ours.dead && Followers::Apart(key.id)) {
				const auto cell = found ? found->GetParentCell() : nullptr;
				const bool here = sample && a_here && SameSpace(sample->state, *a_here) && NpcRules::CopyMode(true, true, Distance(sample->state, *a_here)) == NpcRules::Mode::kMirror;
				if ((here || keepBody) && cell && cell->IsAttached()) {
					apartNear.insert(key.id);
				}
				ours.coming = (ours.drawn || ours.coming) && !Followers::IsUnseen(key.id);  // placed once ours is out of sight
				ours.drawn = false;
			}
			// A horse of everybody's world that is our player's own in ours: a placed copy shows it, never ours. And none does
			// while a friend's own of the same is seen here.
			const bool unseen = Horses::IsUnseen(key.id);
			if (unseen || Horses::Named(key.id)) {
				ours = {};
			}
			const auto by = NpcRules::WhoShows(ours, keepBody, othersRun && (Changes::Told(key) || unseen));
			changed = by == NpcRules::ShownBy::kNobody;
			if (by == NpcRules::ShownBy::kOurs) {
				actor = found;
				if (copy.spawned) {
					TakeAwaySpawn(key, copy, "our own is here now");
				}
				copy.bodyAt.reset();
				copy.bodyLies.reset();
			} else if (changed) {
				if (copy.spawned) {
					TakeAwaySpawn(key, copy, "something else in its runner's game");
				}
			} else if (copy.spawned) {
				const auto held = copy.handle.get();
				actor = held && held->GetFormID() == copy.actorId && !held->IsDeleted() ? held.get() : nullptr;
				if (!actor) {
					TakeAwaySpawn(key, copy, "gone from the world");
				}
			}
			if (copy.spawned) {
				// a copy placed for it: as a spawn's from here
			} else if (actor && copy.actorId != actor->GetFormID()) {
				copy.handle = actor->GetHandle();
				copy.actorId = actor->GetFormID();
				copy.geared = false;
			} else if (!actor && copy.actorId != 0) {
				if (const auto was = copy.handle.get()) {
					LetCopyGo(was.get());
				}
				copy.handle = {};
				copy.actorId = 0;
			}
		}

		// What the round over the copies finds to do, done after copyLock.
		struct DueWork
		{
			std::vector<Work> work;
			std::size_t       placing = 0;  // copies of load-order NPCs placed this tick (NpcRules::PLACED_A_TICK)
		};

		// Why nothing shows one of the load order here, said once for each reason. Under copyLock.
		void SayWhyNone(const Key& key, Copy& copy, std::map<Key, std::uint32_t>::const_iterator owner, const std::optional<float>& fromUs, const NpcRules::PlaceFacts& facts)
		{
			std::string why;
			if (facts.mode == NpcRules::Mode::kMirror && !facts.here) {
				why = !facts.made ? std::format("its base {:08X} is no NPC of this game's", copy.base) :
				      Horses::IsUnseen(key.id) ? "a friend's own of the same is seen here" :
				      facts.changed ? "it is something else in its runner's game" :
				      facts.oursComing ? "our own is being drawn" :
				      !facts.scriptsHooked ? "the game would run its story's scripts on a copy (their hook is not set)" :
				      !facts.overLoaded ? "the cell it is in is not loaded" :
				                                       "";
			}
			if (!why.empty() && why != copy.saidWhyNone) {
				logs::info("NPCs: {:08X}, run by player {} {:.0f} u from us, is not shown here: {}", key.id, owner->second, fromUs.value_or(0.0f), why);
			}
			copy.saidWhyNone = std::move(why);
		}

#ifdef SKYRIMCOOP_COMPARE_RULES
		// A build for testing alone (xmake.lua, compare_rules): what NpcSync decided before NpcRules::WhatToPlace, asked beside it with
		// its own questions to the game.
#	include "game/NpcPlaceOld.inl"

		// A difference is said once per kind, with the facts. So is the first time both give an answer: a run in which one never
		// came up has shown nothing of it. Under copyLock.
		void ComparePlaces(const Key& key, NpcRules::Placing before, NpcRules::Placing now, const NpcRules::PlaceFacts& f)
		{
			static std::set<std::pair<NpcRules::Placing, NpcRules::Placing>> said;
			if (!said.emplace(before, now).second) {
				return;
			}
			if (before == now) {
				logs::info("NPCs: rules compared: both say \"{}\" (first of {})", NpcRules::PlacingName(now), KeyText(key));
				return;
			}
			const auto ms = [](Clock::duration a_time) { return std::chrono::duration_cast<std::chrono::milliseconds>(a_time).count(); };
			std::string facts;
			for (const auto& [name, is] : std::initializer_list<std::pair<std::string_view, bool>>{
					 { "want", f.want }, { "spawn", f.spawn }, { "loadOrder", f.loadOrder }, { "here", f.here },
					 { "horseHeld", f.horseHeld }, { "scriptsHooked", f.scriptsHooked }, { "mayPlace", f.mayPlace }, { "made", f.made },
					 { "overLoaded", f.overLoaded }, { "changed", f.changed }, { "oursComing", f.oursComing }, { "comesBack", f.comesBack },
					 { "bodyOwed", f.bodyOwed }, { "hasBase", f.hasBase }, { "cutShort", f.cutShort }, { "bodyOverLoaded", f.bodyOverLoaded },
					 { "keepBody", f.keepBody }, { "bodyLies", f.bodyLies }, { "bodyBack", f.bodyBack }, { "takenUp", f.takenUp } }) {
				facts += is ? std::format(" {}", name) : "";
			}
			logs::warn("NPCs: rules compared: DIFFERENT for {}: before \"{}\", now \"{}\"; {}, placing {}, body {:.0f} u, last state {} ms, placed {} ms,{}", KeyText(key),
				NpcRules::PlacingName(before), NpcRules::PlacingName(now), NpcRules::ModeName(f.mode), f.placing, f.bodyFrom.value_or(-1.0f), f.sinceState ? ms(*f.sinceState) : -1,
				ms(f.placedFor), facts);
		}
#endif

		// A copy only we can show it by: to be placed, alive or as the body it left, or taken away. Under copyLock.
		void PlaceOrTakeAway(const Key& key, Copy& copy, std::map<Key, std::uint32_t>::const_iterator owner, const std::optional<StateBuffer::Sampled>& sample, HorseRules::CopyIs horseIs,
			NpcRules::Mode mode, bool keepBody, const std::optional<float>& fromUs, Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here,
			const LootRules::SpawnBook::Cut& cutShort, Showing& showing, DueWork& due)
		{
			auto& [actor, ours, changed] = showing;
			auto& [work, placing] = due;
			const auto told = health.find(key);
			const bool want = horseIs == HorseRules::CopyIs::kShown && NpcRules::PlacesLiving(mode == NpcRules::Mode::kMirror && copy.base != 0, copy.bodyAt.has_value(), told != health.end() && told->second.RunnerDead());
			const bool body = actor && actor->IsDead() && theirMade.contains(key);
			if (copy.leftId == 0 || !RemotePlayers::IsPutBy(copy.leftId) || !RE::TESForm::LookupByID(copy.leftId)) {
				copy.comesSince.reset();
			} else if (!copy.comesSince) {
				copy.comesSince = a_now;
			}
			const bool comes = CopyBack::Awaited(copy.comesSince ? std::optional{ a_now - *copy.comesSince } : std::nullopt);
			const bool owed = copy.bodyAt.has_value();
			// The game is asked of its base and of cells only while no actor shows it.
			const NpcRules::PlaceFacts facts{
				.want = want,
				.spawn = key.IsSpawn(),
				.loadOrder = NpcRules::OfLoadOrder(key),
				.mode = mode,
				.here = actor != nullptr,
				.horseHeld = horseIs == HorseRules::CopyIs::kHeld,
				.scriptsHooked = scriptsHooked,
				.mayPlace = a_now >= copy.placeAfter,
				.placing = placing,
				.made = want && !actor && !key.IsSpawn() && !FormIds::IsRuntime(copy.base) && RE::TESForm::LookupByID<RE::TESNPC>(copy.base),
				.overLoaded = !actor && mode == NpcRules::Mode::kMirror && (!key.IsSpawn() || NpcRules::OfLoadOrder(key)) && OverLoadedCell(sample->state),
				.changed = changed,
				.oursComing = ours.coming,
				.comesBack = comes,
				.bodyOwed = owed,
				.hasBase = copy.base != 0,
				.cutShort = owed && key.IsSpawn() && cutShort.Has({ key.id, key.spawner }),
				.bodyFrom = owed && !want && !actor ? FromUs(copy.bodyAt, a_here) : std::nullopt,
				.bodyOverLoaded = owed && !want && !actor && OverLoadedCell(*copy.bodyAt),
				.keepBody = keepBody,
				.bodyLies = body,
				.sinceState = copy.buffer.snapshots.empty() ? std::nullopt : std::optional<Clock::duration>{ a_now - copy.buffer.snapshots.back().stamp },
				.placedFor = a_now - copy.placedAt,
				.bodyBack = copy.bodyBack,
				.takenUp = copy.takenUp,
			};
			const auto what = NpcRules::WhatToPlace(facts);
#ifdef SKYRIMCOOP_COMPARE_RULES
			ComparePlaces(key, OldPlaces::Answer(key, copy, sample, horseIs, mode, keepBody, a_now, a_here, cutShort, showing, placing), what, facts);
#endif
			if (want) {
				copy.bodyAt.reset();
			}
			if (!key.IsSpawn()) {
				SayWhyNone(key, copy, owner, fromUs, facts);
			}
			switch (what) {
			case NpcRules::Placing::kNothing:
				break;
			case NpcRules::Placing::kPlace:
				placing += key.IsSpawn() ? 0 : 1;
				work.push_back({ .key = key, .place = true, .base = copy.base, .at = sample->state });
				break;
			case NpcRules::Placing::kPlaceBody:
				++placing;
				work.push_back({ .key = key, .place = true, .body = true, .base = copy.base, .at = *copy.bodyAt });
				break;
			case NpcRules::Placing::kForgetBody:
				copy.bodyAt.reset();
				logs::info("NPCs: the body of {} does not come back: more was taken from it, or put into it, than is remembered for a new one", KeyText(key));
				break;
			case NpcRules::Placing::kTakeAway:
				TakeAwaySpawn(key, copy,
					sample && a_here ? std::format("{}: its runner's at cell {:08X} world {:08X}, ours cell {:08X} world {:08X}", NpcRules::ModeName(mode), sample->state.cell,
										   sample->state.worldspace, a_here->cell, a_here->worldspace) :
									   std::string{ NpcRules::ModeName(mode) });
				actor = nullptr;
				break;
			}
		}

		// Its hook moves it from now, or no more. Under copyLock.
		void TendMirror(Copy& copy, RE::Actor* actor, bool mirror)
		{
			if (copy.mirror && !mirror) {
				copy.actions.Clear();
				if (actor) {
					LetCopyGo(actor);
				}
			}
			if (mirror && !copy.mirror) {
				// Its own AI may have changed what it wears and holds meanwhile (a torch lit, a weapon drawn): its
				// runner's gear is put on again.
				copy.geared = false;
				copy.told.Forget();  // its graph was its own AI's, or sent back to its default state (ResetLetGo)
			}
			copy.mirror = mirror;
			copy.takenUp = copy.takenUp && !mirror;
		}

		// Whether it is time to look that it is in the cell under it. Under copyLock.
		void DueCell(const Key& key, Copy& copy, const RE::Actor* actor, bool mirror, NpcRules::Mode mode, Clock::time_point a_now, std::vector<Work>& work)
		{
			// Moved by its position alone, as a stand-in is: kept in the cell under it, or the cell it was in is let
			// go under it as the group walks on (a friend's follower, the horse a stand-in rides).
			if (mirror && a_now >= copy.nextCellCheck) {
				copy.nextCellCheck = a_now + SpaceRules::CELL_CHECK_EVERY;
				work.push_back({ .key = key, .recell = true });
			}
			// Placed far off by the snap below, and not in the cell under it yet: asked again while it is far.
			copy.cellOwed = copy.cellOwed && actor && mode == NpcRules::Mode::kFar;
			if (copy.cellOwed && a_now >= copy.nextCellCheck) {
				copy.nextCellCheck = a_now + SpaceRules::CELL_CHECK_EVERY;
				work.push_back({ .key = key, .recell = true });
			}
		}

		// Whether a far copy is to be put at its runner's. Under copyLock.
		void DueSnap(const Key& key, Copy& copy, RE::Actor* actor, const std::optional<StateBuffer::Sampled>& sample, NpcRules::Mode mode, bool keptOurs, Clock::time_point a_now,
			std::vector<Work>& work)
		{
			// Far, but loaded here: placed at its runner's once it strayed (NpcRules::FarSnaps), then kept in the cell under it.
			if (actor && sample && a_now >= copy.nextFarSnap) {
				const auto p = actor->GetPosition();
				const float off = std::hypot(p.x - sample->state.x, p.y - sample->state.y, p.z - sample->state.z);
				if (NpcRules::FarSnaps(mode, !actor->IsDead() && !keptOurs, off, !key.IsSpawn() && (Followers::IsFollower(key.id) || actor->IsPlayerTeammate()))) {
					copy.nextFarSnap = a_now + NpcRules::FAR_SNAP_EVERY;
					work.push_back({ .key = key, .snap = true, .at = sample->state });
				}
			}
		}

		// Whether it is to be dressed, or its gear read back; and whether it looks as in its runner's game, said once. Under copyLock.
		void DueGear(const Key& key, Copy& copy, RE::Actor* actor, bool keptOurs, Clock::time_point a_now, std::vector<Work>& work)
		{
			// A body keeps what its own game's death scripts put on it (NpcRules::Dressing).
			const bool dress = !keptOurs && copy.dressing.Allowed(Up(actor), copy.geared);
			if (dress && copy.gear && !copy.geared) {
				work.push_back({ .key = key });
			} else if (dress && copy.gear && a_now >= copy.nextWearCheck) {
				copy.nextWearCheck = a_now + WEAR_CHECK_EVERY;
				work.push_back({ .key = key, .check = true });
			}
			if (!copy.saidLook && copy.base != 0 && !key.IsSpawn()) {
				copy.saidLook = true;
				if (const auto here = BaseOf(actor); here != copy.base) {
					++counts.lookDiffers;
					logs::info("NPCs: {:08X} is made of {:08X} here and of {:08X} in its runner's game (a leveled pick of its own): it looks as this game made it", key.id,
						here, copy.base);
				}
			}
		}

		// The copies: each one's actor here found (a load-order NPC's own reference, or a spawn's copy placed), whether
		// the hook moves it now, and its gear put on.
		void TendCopies(Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here)
		{
			DueWork due;
			auto&   work = due.work;
			std::vector<std::uint32_t> openHorses;  // copies of friends' horses open to our player's press (Horses::KeepOpen)
			std::set<std::uint32_t> horsesNear;  // horses of the load order whose copy, a friend's own, stands here (Horses::KeepUnseen)
			std::set<std::uint32_t> apartNear;  // friends' followers a copy near our player shows, ours loaded too (Followers::KeepUnseen)
			// The speaker of our player's conversation (its Dialogue Menu open), or the actor our player just activated (its
			// greeting begins on the activation, before the menu opens: Conversations::TalkTarget): a copy of it runs its own
			// AI for the talk, so it says its lines here (NpcRules::CopyMode, kTalking).
			RE::Actor* talkingWith = nullptr;
			if (const auto target = Conversations::TalkTarget(); target != 0) {
				talkingWith = RE::TESForm::LookupByID<RE::Actor>(target);
			}
			std::size_t unrunBodies = 0;  // friends' spawns nobody runs, kept for their bodies (NpcRules::KeepsUnrunBody)
			const auto  cutShort = LootSync::BodiesCutShort();  // its lock first, never under copyLock
			{
				std::scoped_lock l{ copyLock };
				TendStanding(a_now);
				for (auto it = copies.begin(); it != copies.end();) {
					auto& [key, copy] = *it;
					const auto owner = owners.find(key);
					const bool nobody = owner == owners.end();
					const bool othersRun = !nobody && owner->second != ourId;
					const bool theirs = othersRun || (nobody && key.IsSpawn());  // whose body may be owed (NpcRules::OwesBody)
					copy.othersRun = othersRun;
					copy.buffer.Frame(a_now);
					const auto sample = copy.buffer.Sample(a_now);
					// Its key is another NPC's now: the actor placed for the old one goes, a body too (not from under our player's
					// open container menu), and one is placed for the new one.
					if (copy.replace && !LootSync::MenuShows(copy.actorId)) {
						if (copy.spawned) {
							TakeAwaySpawn(key, copy, "its id is another NPC's now");
							++counts.keysReused;
						}
						copy.replace = false;
						copy.NoBody();
					}
					const bool keepBody = KeepsBody(key, copy, theirs, a_here);
					// A friend's own horse that is lent out: whoever rides it says it as theirs, and this copy would stand beside it.
					const auto horseIs = key.IsSpawn() ? HorseRules::CopyWhile(Horses::LentTo(key), ourId) : HorseRules::CopyIs::kShown;
					if (horseIs == HorseRules::CopyIs::kGone && copy.spawned && !keepBody) {
						TakeAwaySpawn(key, copy, "lent to a friend, who rides it");
					}
					// Ours now, or nobody's for a while: forgotten (a spawn's copy goes with it). Nobody's a short while:
					// kept (its own AI shows it) until another game takes it.
					if (!othersRun && UnrunGoes(key, copy, nobody, keepBody, a_now, unrunBodies)) {
						it = copies.erase(it);
						continue;
					}
					// Nobody runs it, and our own is here again (put where its last runner had it): never both.
					if (nobody && copy.spawned && !key.IsSpawn() && !keepBody && NpcRules::OursHere(ReadOurs(RE::TESForm::LookupByID<RE::Actor>(key.id))).drawn) {
						TakeAwaySpawn(key, copy, "our own is here now");
					}
					// The actor that shows it here.
					Showing showing;
					if (key.IsSpawn()) {
						showing.actor = ShowsSpawn(key, copy, horsesNear, openHorses);
					} else {
						ShowsOfLoadOrder(key, copy, othersRun, keepBody, sample, a_now, a_here, apartNear, showing);
					}
					auto*& actor = showing.actor;
					const bool sameSpace = sample && a_here && SameSpace(sample->state, *a_here);
					const bool inTheAir = sample && ((sample->state.flags & Protocol::kFlying) != 0 || NpcRules::HoldsDeath(copy.crashAt, copy.flyingAt, a_now));
					const auto fromUs = sameSpace ? std::optional{ Distance(sample->state, *a_here) } : std::nullopt;
					// A flyer past MIRROR_WITHIN is followed only over cells this game has loaded (NpcRules::FLYER_MIRROR_WITHIN).
					const bool overLoaded = !(inTheAir && fromUs && *fromUs > NpcRules::MIRROR_WITHIN) || OverLoadedCell(sample->state);
					const auto mode = NpcRules::CopyMode(sample.has_value() && othersRun, sameSpace, fromUs, inTheAir, overLoaded,
						NpcRules::TalksWithUs(actor && actor == talkingWith, key.IsSpawn(), copy.spawned));
					if (mode != copy.mode && copy.mode == NpcRules::Mode::kMirror) {
						counts.fallbackSilent += mode == NpcRules::Mode::kSilent ? 1 : 0;
						counts.fallbackElsewhere += mode == NpcRules::Mode::kElsewhere ? 1 : 0;
						counts.fallbackFar += mode == NpcRules::Mode::kFar ? 1 : 0;
						counts.fallbackTalking += mode == NpcRules::Mode::kTalking ? 1 : 0;
					}
					copy.mode = mode;
					if (key.IsSpawn() ? !copy.twin : copy.spawned || !actor) {
						PlaceOrTakeAway(key, copy, owner, sample, horseIs, mode, keepBody, fromUs, a_now, a_here, cutShort, showing, due);
					}
					// A body is never moved: it lies where its death left it (ragdolled by its own game).
					const bool keptOurs = actor && KeptOurs(key, actor, copy.spawned);
					const bool mirror = actor && mode == NpcRules::Mode::kMirror && !actor->IsDead() && !keptOurs;
					TendMirror(copy, actor, mirror);
					DueCell(key, copy, actor, mirror, mode, a_now, work);
					DueSnap(key, copy, actor, sample, mode, keptOurs, a_now, work);
					if (actor) {
						DueGear(key, copy, actor, keptOurs, a_now, work);
					}
					++it;
				}
				// Which actor shows which copy, made again (an actor's pointer is looked at, never followed: it may be gone).
				copyByActor.clear();
				for (const auto& [key, copy] : copies) {
					if (copy.actorId == 0) {
						continue;
					}
					if (const auto held = copy.handle.get(); held && held->GetFormID() == copy.actorId) {
						copyByActor[held.get()] = key;
					}
				}
				RemotePlayers::SetCopies(copyByActor.size());
				NoteCopyIds();
				if (a_now >= nextMagicka) {
					nextMagicka = a_now + MAGICKA_EVERY;
					for (const auto& [key, copy] : copies) {
						if (copy.mirror && copy.holdsMagic && copy.actorId != 0) {
							work.push_back({ .key = key, .magicka = true });
						}
					}
				}
			}
			ResetLetGo();
			Followers::KeepUnseen(apartNear);
			Horses::KeepUnseen(horsesNear);
			Horses::KeepOpen(openHorses);
			// What calls the game at length (placing, equipping) runs outside the lock: the hook takes it on job threads,
			// and a placed actor's first update may come at once.
			for (const auto& job : work) {
				if (job.place) {
					PlaceCopy(job, a_now);
				} else if (job.magicka) {
					GiveMagickaBack(job.key);
				} else if (job.snap) {
					SnapCopy(job, a_now);
				} else if (job.recell) {
					KeepCopysCell(job);
				} else {
					TendCopysGear(job, a_now);
				}
			}
		}

		// ---- health and deaths (main thread) ----
		float HealthOf(RE::Actor* a_actor)
		{
			const auto values = a_actor->AsActorValueOwner();
			return values ? values->GetActorValue(RE::ActorValue::kHealth) : 0.0f;
		}

		// The engine's damage to health with no attacker. ActorValueOwner::ModActorValue (vtable slot 6: Character's thunk
		// +6C51F0 to +6C5220) takes a fifth argument the library's declaration leaves out: the attacker +6C5220 hands
		// Actor::HandleHealthDamage (slot 0x104, +6CC3D0) whenever health falls. Left out, it is whatever the caller's stack
		// holds there; a friend's stand-in read there is that stand-in's blow, which RemotePlayers gives back at once, and a
		// friend's hit applied here takes nothing. Named here: none.
		void DamageHealth(RE::Actor* a_actor, float a_points)
		{
			const auto values = a_actor ? a_actor->AsActorValueOwner() : nullptr;
			if (!values || !std::isfinite(a_points) || a_points <= 0.0f) {
				return;
			}
			using ModFn = void (*)(RE::ActorValueOwner*, RE::ACTOR_VALUE_MODIFIER, RE::ActorValue, float, RE::Actor*);
			const auto mod = reinterpret_cast<ModFn>((*reinterpret_cast<std::uintptr_t* const*>(values))[6]);
			mod(values, RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth, -a_points, nullptr);
		}

		// Its health set to a_share of its most (a damage or a restore: no hit, no event).
		void SetShare(RE::Actor* a_actor, float a_share, float a_max)
		{
			const auto values = a_actor->AsActorValueOwner();
			if (!values) {
				return;
			}
			const Damage::OnWord word;  // no one's damage
			const auto           change = CopyHealth::ChangeTo(a_share, a_max, values->GetActorValue(RE::ActorValue::kHealth));
			if (change > 0.0f) {
				values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(change, 0.0f, "a copy's health"));
			} else if (change < 0.0f) {
				DamageHealth(a_actor, -change);
			}
		}

		// The actor that shows a player here: our player, or a friend's stand-in (none: not placed, or no player).
		RE::Actor* ActorOfPlayer(std::uint32_t a_playerId, RE::NiPointer<RE::Actor>& a_hold)
		{
			if (a_playerId == 0) {
				return nullptr;
			}
			if (a_playerId == ourId) {
				return RE::PlayerCharacter::GetSingleton();
			}
			a_hold = RemotePlayers::StandInOf(a_playerId);
			return a_hold.get();
		}

		// What our player took from a_actor since the last look, as shares of a_most (Damage.h; none: not counted here).
		std::optional<CopyHealth::OurDamage> OursOn(const RE::Actor* a_actor, float a_most)
		{
			auto ours = Damage::TakeOurs(a_actor->GetFormID());
			if (ours) {
				ours->blow /= a_most;
				ours->effect /= a_most;
			}
			return ours;
		}

		// Our player and a_actor in one kill move together: each in a kill move, one the other's partner (its process's
		// target, or our player the one the engine marked as the victim's killer as the move began: SetInKillMove, +6CC740,
		// ID 37659 +6280D0). A follower's kill move on a_actor, or our player's on another NPC, is not this.
		bool InKillMoveWith(RE::PlayerCharacter* a_player, RE::Actor* a_actor)
		{
			if (!a_player || !a_actor || !a_player->IsInKillMove() || !a_actor->IsInKillMove()) {
				return false;
			}
			const auto targetOf = [](RE::Actor* a_of) -> RE::RefHandle {
				const auto process = a_of->GetActorRuntimeData().currentProcess;
				return process ? process->target : 0;
			};
			const auto playerTarget = targetOf(a_player);
			const auto actorTarget = targetOf(a_actor);
			return (playerTarget != 0 && playerTarget == a_actor->GetHandle().native_handle()) || (actorTarget != 0 && actorTarget == a_player->GetHandle().native_handle()) ||
			       a_actor->GetActorRuntimeData().myKiller.get().get() == a_player;
		}

		// ---- a copy dies here only on its runner's word (CopyHealth::DiesHere) ----

		// Actor::KillImpl, hooked in Character's vtable (any thread: the engine's damage jobs, scripts). A copy of an NPC
		// another game runs that something here would kill (an NPC's blow of this game, a friend's stand-in's shot, a fall,
		// a script's Kill, our player's blow) is held at one point of health instead: its own death scripts would run at
		// once (a dragon's soul given and its skin turned to bones, a kill counted, a quest stage) for an NPC that lives in
		// its runner's game, and it would be raised REVIVE_AFTER later. Our player's held blow goes to the runner as a
		// killing blow (CopyHealth::Seen::heldByUs); the copy dies when its runner says its NPC died (killed OnWord). A kill
		// no blow explains (its health not brought to nothing: a script's Kill or KillEssential, a scene's execution, the
		// console's kill) is owed until the NPC dies (CopyHealth::HeldKills): sent to its runner as a death, and put on here
		// if this game comes to run it. A kill move of ours with it (our player's, an NPC's we run) is let through: the paired
		// move kills its victim, and its runner is told (our player's killing blow as ever; our NPC's as a death that names
		// nobody). The engine deals that kill after the move, its flag down and the victim's health untouched: Pairs::KillBy
		// tells it from a script's. A friend's kill move played here kills no copy: its runner's word does, and until it comes
		// the copy is laid down where this kill would have dropped it (Knocks::StayDown). No kill move kills a
		// stand-in, which is no NPC any game runs.
		using KillFn = void (*)(RE::Actor*, RE::Actor*, float, bool, bool);
		constexpr std::size_t       KILL_INDEX = 0x10E;  // Actor::KillImpl
		KillFn                      originalKill = nullptr;
		std::atomic<std::uint64_t>  deathsHeld{ 0 };        // kills of copies held here
		std::atomic<std::uint64_t>  deathsHeldOurs{ 0 };    // of them, our player's blow
		std::atomic<std::uint64_t>  deathsLetMoves{ 0 };    // our player's kill moves on copies, let through
		std::atomic<std::uint64_t>  deathsHeldScript{ 0 };  // of them, kills no blow explains (a script's, the console's)
		std::atomic<std::uint64_t>  owedKillsPut{ 0 };      // of those, put on here when this game came to run the NPC
		std::atomic<std::uint64_t>  deathsHeldEssential{ 0 };  // kills no blow explains of copies essential here: refused, owing nothing
		std::atomic<std::uint64_t>  scriptKillsRefused{ 0 };   // a friend's such kill of an NPC we run, essential here, refused
		std::atomic<std::uint64_t>  killsLeftAlive{ 0 };       // a friend's killing blow on an NPC we run that left it alive here
		std::atomic<std::uint64_t>  hitsThrough{ 0 };          // a friend's blows on a ghost we run
		std::atomic<std::uint64_t>  killsOutlived{ 0 };        // a friend's blow that killed their copy, less than the NPC's health here
		// The base record the engine reads whether the NPC is essential from (+673F30): the one its extra data names, else its own.
		RE::TESActorBase* EssentialBase(RE::Actor* a_actor)
		{
			const auto leveled = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>();
			return leveled && leveled->originalBase ? leveled->originalBase : a_actor->GetActorBase();
		}

		// Whether the scripts' Kill refuses it before any kill is asked for (+A0E5A0, SE +95D0E0): invulnerable, and no ghost.
		bool NativeRefusesKill(RE::Actor* a_actor)
		{
			return a_actor->AsMagicTarget()->IsInvulnerable() && !a_actor->IsGhost();
		}

		// Whether it is essential by what the engine's kill reads as it starts (+673F30, called by +6A9E50). Actor::IsEssential
		// is what it read last, a frame ago or longer for one far away: too old just after a script took the protection off.
		bool EssentialNow(RE::Actor* a_actor)
		{
			if (const auto base = EssentialBase(a_actor); base && base->IsEssential()) {
				return true;
			}
			const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!held) {
				return false;
			}
			RE::BSReadLockGuard l{ held->lock };
			return std::ranges::any_of(held->aliases, [](const auto* a_instance) { return a_instance && a_instance->alias && a_instance->alias->IsEssential(); });
		}

		std::unordered_map<RE::FormID, NpcRules::Kill> lastKills;  // under heldLock: the load order's NPCs whose last kill here was a script's or our player's
		std::atomic<std::uint64_t>  standInMoves{ 0 };  // kill moves' kills of stand-ins, never dealt

		// The engine's count of the dead of a_base (GetDeadCount; TES+0x150, a list of base and count, which the save keeps,
		// +1A73E0): none, no one of it died.
		std::uint16_t* DeadCountOf(const RE::TESForm* a_base)
		{
			const auto tes = a_base ? RE::TES::GetSingleton() : nullptr;
			if (tes) {
				for (const auto entry : tes->GetRuntimeData2().deadCount) {
					if (entry && entry->first == a_base) {
						return &entry->second;
					}
				}
			}
			return nullptr;
		}

		// The kill of a body placed again (Copy::asBody), which died and counted before; or of a copy placed for an NPC of the load
		// order (NpcRules::WhoShows): our own dies of the same death when it
		// loads, and that is the one that counts, for the dead of its base (+1A4A30, KillImpl's last step but the scripts', of
		// the leveled creature's base or its own) and for the Story Manager's kill event (a_sendEvent), as without a copy.
		void KillPlaced(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage, bool a_ragdollInstant)
		{
			const auto                            leveled = a_this->extraList.GetByType<RE::ExtraLeveledCreature>();
			std::array<const RE::TESForm*, 3>     bases{ a_this->GetObjectReference(), leveled ? leveled->originalBase : nullptr, leveled ? leveled->templateBase : nullptr };
			std::array<std::uint16_t, 3>          before{};
			for (std::size_t i = 0; i < bases.size(); ++i) {
				if (std::find(bases.begin(), bases.begin() + static_cast<std::ptrdiff_t>(i), bases[i]) != bases.begin() + static_cast<std::ptrdiff_t>(i)) {
					bases[i] = nullptr;  // looked at once
				}
				const auto count = DeadCountOf(bases[i]);
				before[i] = count ? *count : std::uint16_t{ 0 };
			}
			originalKill(a_this, a_attacker, a_damage, false, a_ragdollInstant);
			for (std::size_t i = 0; i < bases.size(); ++i) {
				if (const auto count = DeadCountOf(bases[i])) {
					*count = NpcRules::DeadCountKept(before[i], *count);  // engine-direct: its own call (+1A4A30) has no id
				}
			}
		}

		// The script machine's part of TESInitScriptEvent (SkyrimVM's sink of it, +9DCF60; SE +927340, ID 53164), which binds the
		// scripts of a reference's base to it. The event is sent (+2E7400; SE +28D120, ID 19245) inside the call that places a reference
		// (CreateReferenceAtLocation, +1BC1C0; SE +16C210), so one refused here never has a script: no OnInit, OnLoad, OnDeath or OnUnload.
		using ScriptsFn = RE::BSEventNotifyControl (*)(void*, const RE::TESInitScriptEvent*, RE::BSTEventSource<RE::TESInitScriptEvent>*);
		constexpr std::size_t      SCRIPTS_SINK = 18;  // which of SkyrimVM's vtables: 1991768 (SE 16CDF88)
		ScriptsFn                  originalScripts = nullptr;
		std::atomic<std::uint32_t> scriptsKept{ 0 };

		// Whether a_made is the copy this thread places right now, and no other reference made inside that call.
		bool IsPlacing(RE::TESObjectREFR* a_made)
		{
			if (!placingOurs.base || !a_made->As<RE::Actor>()) {
				return false;
			}
			const auto leveled = a_made->extraList.GetByType<RE::ExtraLeveledCreature>();
			return a_made->GetObjectReference() == placingOurs.base || (leveled && (leveled->originalBase == placingOurs.base || leveled->templateBase == placingOurs.base));
		}

		RE::BSEventNotifyControl ScriptsHook(void* a_this, const RE::TESInitScriptEvent* a_event, RE::BSTEventSource<RE::TESInitScriptEvent>* a_source)
		{
			const auto made = a_event ? a_event->objectInitialized.get() : nullptr;
			const bool placing = made && IsPlacing(made);
			if (made && !NpcRules::TakesScripts(placing, placedCopyIds.Contains(made->GetFormID()) || RemotePlayers::MadeAgainBare(made->GetFormID()))) {
				if (placing) {
					placingOurs.kept = true;
				}
				++scriptsKept;
				return RE::BSEventNotifyControl::kContinue;
			}
			return originalScripts(a_this, a_event, a_source);
		}

		// Whether a kill of an NPC that lives, about to go through, is one no blow explains: a blow, a burn or a fall brings its
		// health to nothing before the kill, a script's or the console's leaves it as it was. One in a kill move is the move's.
		bool NoBlowBefore(RE::Actor* a_this)
		{
			const auto  values = a_this->AsActorValueOwner();
			const float health = values ? values->GetActorValue(RE::ActorValue::kHealth) : 0.0f;
			return std::isfinite(health) && health > 0.0f && !a_this->IsInKillMove();
		}

		// A kill that goes through here of an NPC of the load order: whether no blow explains it, or it is our player's (both told
		// as a copy's are, below: a blow brings the health to nothing before the kill, a script's or the console's leaves it).
		// a_word: the session's word, or a pair's kill, which is said another way.
		void NoteKill(RE::Actor* a_this, RE::Actor* a_attacker, bool a_word)
		{
			const auto     player = RE::PlayerCharacter::GetSingleton();
			NpcRules::Kill kill;
			kill.noBlow = !a_word && NoBlowBefore(a_this);
			kill.ours = !killingOnWord && player && (a_attacker == player || (!a_attacker && Damage::InOurEffect())) && !Allies::IsFriends(a_this->GetFormID());
			std::scoped_lock l{ heldLock };
			if (kill.noBlow || kill.ours) {
				lastKills[a_this->GetFormID()] = kill;
			} else {
				lastKills.erase(a_this->GetFormID());
			}
		}

		void KillHook(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage, bool a_sendEvent, bool a_ragdollInstant)
		{
			const auto move = a_this && a_attacker && !killingOnWord ? Pairs::KillBy(a_this, a_attacker) : PairRules::Whose::kNone;
			if (move != PairRules::Whose::kNone && RemotePlayers::PlayerOf(a_this) != 0) {
				if (standInMoves.fetch_add(1) < 20) {
					logs::info("NPCs: a kill move's kill of the stand-in {:08X} is not dealt: its player's game says what became of them", a_this->GetFormID());
				}
				return;
			}
			if (a_this && !killingOnWord && othersCopyIds.Contains(a_this->GetFormID()) && !a_this->IsDead()) {
				const auto player = RE::PlayerCharacter::GetSingleton();
				const bool friends = Allies::IsFriends(a_this->GetFormID());
				const auto moveKill = PairRules::OnMoveKill(move, false, friends);
				const bool raised = Reanimated(a_this);  // a friend's spell, or their NPC's, has it up
				const bool ourMove = moveKill == PairRules::MoveKill::kDies || InKillMoveWith(player, a_this);
				// A leader of a story each world has to itself, whom our world's story lets die: at once, as alone. (Not by a blow of
				// a stand-in's or another game's copy, which may have missed there, unless the story had it essential here before.)
				const bool friendsBlow = a_attacker && a_attacker != player && (RemotePlayers::PlayerOf(a_attacker) != 0 || othersCopyIds.Contains(a_attacker->GetFormID()));
				const bool ourStory = !friends && !raised && storyCopyIds.Contains(a_this->GetFormID()) &&
				                      StoryLives::DiesInOurs(true, storyGuardedIds.Contains(a_this->GetFormID()), EssentialNow(a_this),
										  move != PairRules::Whose::kNone && moveKill != PairRules::MoveKill::kDies, friendsBlow);
				if (!ourStory && !CopyHealth::DiesHere(false, ourMove, friends, raised)) {
					// A blow brings its health to nothing before the kill; a script's (or the console's) kill leaves it as it
					// was. One in a kill move (a friend's stand-in's) is the move's, whose killing blow its runner gets.
					const bool noBlow = NoBlowBefore(a_this) && moveKill == PairRules::MoveKill::kNotOne;
					if (const auto values = a_this->AsActorValueOwner()) {
						const float health = values->GetActorValue(RE::ActorValue::kHealth);
						if (std::isfinite(health) && health < 1.0f) {
							values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(1.0f - health, 0.0f, "a copy's last health"));
						}
					}
					// Our player's: their blow, or a burn of theirs the engine names no attacker for (an effect not flagged hostile).
					// Never on a friend's companion (friendly fire is off): no blow there is owed.
					const bool ours = player && (a_attacker == player || (!a_attacker && Damage::InOurEffect())) && !friends;
					const bool ourNpcs = raised && moveKill == PairRules::MoveKill::kDies && a_attacker != player;
					// Essential here (read after a KillEssential has taken the flag off): the engine's refusal, owing
					// nothing; Skyrim alone would only knock it down.
					bool lifted = false;
					if (noBlow) {
						std::scoped_lock l{ heldLock };
						lifted = lifts.Take(a_this->GetFormID(), Clock::now());
					}
					const bool refusedHere = noBlow && !CopyHealth::OwesScriptKill(lifted ? EssentialNow(a_this) : a_this->IsEssential());
					bool       dropped = false;
					{
						std::scoped_lock l{ heldLock };
						if (refusedHere) {
							++deathsHeldEssential;
						} else if (noBlow) {
							dropped = !held.Script(a_this->GetFormID(), ours, lifted);
							++deathsHeldScript;
						} else if (ours) {
							held.Blow(a_this->GetFormID(), Clock::now());
							++deathsHeldOurs;
						} else if (ourNpcs) {
							(void)held.Script(a_this->GetFormID(), false, false);  // its runner hears of a death that names nobody
						}
					}
					if (PairRules::StaysDown(move)) {
						Knocks::StayDown(a_this->GetFormID());  // this kill is what would have dropped it
					} else if (raised && ourMove && !friends) {
						Knocks::StayDown(a_this->GetFormID(), a_attacker ? a_attacker : player);  // ... once they are out of the move
					}
					const auto n = deathsHeld.fetch_add(1);
					if (refusedHere) {
						logs::info("NPCs: copy {:08X} is essential here: a kill no blow explains (a script's or the console's) is refused, as alone, and owes nothing",
							a_this->GetFormID());
					} else if (dropped) {
						logs::warn("NPCs: copy {:08X}: a kill no blow explains is held but not owed: {} kills owed already", a_this->GetFormID(), CopyHealth::HeldKills::MOST);
					} else if (n < 20 || noBlow) {
						logs::info("NPCs: copy {:08X} would have died here ({}): held at one point until its runner says it died", a_this->GetFormID(),
							moveKill == PairRules::MoveKill::kHeld ? "a kill move's end: its runner's word kills it" :
							noBlow ? "a kill no blow explains, a script's or the console's: sent to its runner as a death" :
							ours   ? "our player's blow, sent as a killing blow" :
							a_attacker ? "another's blow, its runner's to deal" : "no attacker");
					}
					return;
				}
				const bool byStory = ourStory && !ourMove;
				if (byStory) {
					logs::info("NPCs: copy {:08X} dies here of our own world's story, which not everybody is on one side of: its runner is told, and may keep it alive there", a_this->GetFormID());
				} else {
					++deathsLetMoves;
					logs::info("NPCs: copy {:08X} dies here in the kill move of {:08X}, ours: its runner is told", a_this->GetFormID(), a_attacker ? a_attacker->GetFormID() : 0);
				}
				if ((moveKill == PairRules::MoveKill::kDies || byStory) && (a_attacker != player || (byStory && NoBlowBefore(a_this)))) {
					std::scoped_lock l{ heldLock };
					npcMoves[a_this->GetFormID()] = Clock::now();
				}
			}
			// A kill no blow explains that names nobody (a quest's, the console's), of an NPC no other game runs: its death is
			// nobody's, though a friend hit it a moment ago. (One with no health left, an essential one down, is not told from
			// a burn's death: its death still names who hit it last.)
			if (a_this && active && !killingOnWord && !a_attacker && !a_this->IsDead()) {
				if (CopyHealth::IsNobodysKill(NoBlowBefore(a_this), false, Damage::InOurEffect())) {
					std::scoped_lock l{ heldLock };
					nobodys.Add(a_this->GetFormID(), Clock::now());
				}
			}
			if (a_this && placedCopyIds.Contains(a_this->GetFormID()) && !a_this->IsDead()) {
				KillPlaced(a_this, a_attacker, a_damage, a_ragdollInstant);
				return;
			}
			if (a_this && !FormIds::IsRuntime(a_this->GetFormID()) && !a_this->IsDead() && !Reanimated(a_this)) {
				NoteKill(a_this, a_attacker, killingOnWord || move != PairRules::Whose::kNone);
			}
			originalKill(a_this, a_attacker, a_damage, a_sendEvent, a_ragdollInstant);
		}

		// The natives a script ends an NPC's protection and kills it with, seen as they are called with the stack that calls
		// them (NativeFunctionBase::MarshallAndDispatch, slot 0x16; the ordinary call gives it the stack's id, +14A9C10,
		// SE +12507F0): ActorBase.SetEssential (+A3E0B0, SE +98C1A0), ReferenceAlias.Clear (+A1B5D0, SE +969F60), Actor.Kill and
		// KillSilent (+A0E5A0, SE +95D0E0). One vtable serves every native of its shape: the name tells. What happened is read,
		// not what was asked: a flag that was on and is off, an alias that held it and does not.
		using DispatchFn = bool (*)(const RE::BSScript::NF_util::NativeFunctionBase*, RE::BSScript::Variable&, RE::BSScript::Internal::VirtualMachine&, RE::VMStackID,
			RE::BSScript::Variable&, const RE::BSScript::StackFrame&);
		constexpr std::size_t DISPATCH_INDEX = 0x16;
		DispatchFn            originalBase = nullptr;
		DispatchFn            originalAlias = nullptr;
		DispatchFn            originalKillNative = nullptr;

		bool BaseHook(const RE::BSScript::NF_util::NativeFunctionBase* a_this, RE::BSScript::Variable& a_self, RE::BSScript::Internal::VirtualMachine& a_vm, RE::VMStackID a_stack,
			RE::BSScript::Variable& a_result, const RE::BSScript::StackFrame& a_frame)
		{
			const bool invulnerable = active && a_this->GetName() == "SetInvulnerable";
			const auto base = active && (invulnerable || a_this->GetName() == "SetEssential") ? a_self.Unpack<RE::TESNPC*>() : nullptr;
			const bool was = base && base->IsEssential();
			const bool did = originalBase(a_this, a_self, a_vm, a_stack, a_result, a_frame);
			if (base) {
				Guards::Called(invulnerable ? Protocol::Guard::kInvulnerable : Protocol::Guard::kEssential, base->GetFormID(),
					base->actorData.actorBaseFlags.all(invulnerable ? RE::ACTOR_BASE_DATA::Flag::kInvulnerable : RE::ACTOR_BASE_DATA::Flag::kEssential));
			}
			if (was && !base->IsEssential()) {
				std::scoped_lock l{ heldLock };
				lifts.Lifted(a_stack, base->GetFormID());
			}
			return did;
		}

		bool AliasHook(const RE::BSScript::NF_util::NativeFunctionBase* a_this, RE::BSScript::Variable& a_self, RE::BSScript::Internal::VirtualMachine& a_vm, RE::VMStackID a_stack,
			RE::BSScript::Variable& a_result, const RE::BSScript::StackFrame& a_frame)
		{
			const auto alias = active && a_this->GetName() == "Clear" ? a_self.Unpack<RE::BGSRefAlias*>() : nullptr;
			const auto held = alias && alias->IsEssential() ? alias->GetReference() : nullptr;
			const auto id = held ? held->GetFormID() : 0;
			const bool did = originalAlias(a_this, a_self, a_vm, a_stack, a_result, a_frame);
			if (id != 0 && !alias->GetReference()) {
				std::scoped_lock l{ heldLock };
				lifts.Lifted(a_stack, id);
			}
			return did;
		}

		bool KillNativeHook(const RE::BSScript::NF_util::NativeFunctionBase* a_this, RE::BSScript::Variable& a_self, RE::BSScript::Internal::VirtualMachine& a_vm,
			RE::VMStackID a_stack, RE::BSScript::Variable& a_result, const RE::BSScript::StackFrame& a_frame)
		{
			if (active && (a_this->GetName() == "Kill" || a_this->GetName() == "KillSilent")) {
				if (const auto actor = a_self.Unpack<RE::Actor*>(); actor && !NativeRefusesKill(actor)) {
					std::array<std::uint32_t, 4> ids{ actor->GetFormID() };
					std::size_t                  count = 1;
					const auto                   add = [&](const RE::TESActorBase* a_base) {
						if (a_base) {
							ids[count++] = a_base->GetFormID();
						}
					};
					add(actor->GetActorBase());
					if (const auto leveled = actor->extraList.GetByType<RE::ExtraLeveledCreature>()) {
						add(leveled->templateBase);
						add(leveled->originalBase);
					}
					std::scoped_lock l{ heldLock };
					// Before the call: the engine may kill at once.
					if (lifts.Kill(a_stack, actor->GetFormID(), std::span{ ids }.first(count), Clock::now())) {
						auto caller = a_frame.previousFrame;
						if (caller && caller->owningFunction && caller->owningFunction->GetName() == "KillEssential") {
							caller = caller->previousFrame;
						}
						logs::info("NPCs: script {} took {:08X}'s protection off and kills it", caller && caller->owningObjectType ? caller->owningObjectType->GetName() : "?",
							actor->GetFormID());
					}
				}
			}
			return originalKillNative(a_this, a_self, a_vm, a_stack, a_result, a_frame);
		}

		void NobodyKills(RE::FormID a_id, Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			nobodys.Add(a_id, a_now);
		}

		bool TakeNobodys(RE::FormID a_id, Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			return nobodys.Take(a_id, a_now);
		}

		// What is owed of the kills held of a living copy, at a look with (a_canSend) or without its runner's word.
		CopyHealth::HeldKills::Due LookHeld(RE::FormID a_id, bool a_canSend, Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			return held.Look(a_id, a_canSend, a_now);
		}

		// Whether a kill move of an NPC we run just killed the copy a_id here; taken.
		bool TakeNpcMove(RE::FormID a_id)
		{
			std::scoped_lock l{ heldLock };
			return npcMoves.erase(a_id) != 0;
		}

		void HeldDead(RE::FormID a_id)
		{
			std::scoped_lock l{ heldLock };
			held.Dead(a_id);
		}

		// The actor that shows a copy here (0: none), and the form id a load-order NPC has whether shown or not.
		std::array<RE::FormID, 2> CopyIdsOf(const Key& a_key)
		{
			std::array<RE::FormID, 2> ids{ a_key.IsSpawn() ? 0 : a_key.id, 0 };
			std::scoped_lock          l{ copyLock };
			if (const auto it = copies.find(a_key); it != copies.end() && it->second.actorId != ids[0]) {
				ids[1] = it->second.actorId;
			}
			return ids;
		}

		void HeldDeadKey(const Key& a_key)
		{
			const auto       ids = CopyIdsOf(a_key);
			std::scoped_lock l{ heldLock };
			for (const auto id : ids) {
				if (id != 0) {
					held.Dead(id);
				}
			}
			held.Ended({ a_key.id, a_key.spawner });
		}

		// This game runs the NPC now: a kill held here no blow explained, still owed (true: our player its killer).
		std::optional<bool> OwedKill(RE::FormID a_id, bool a_dead, Clock::time_point a_now)
		{
			std::scoped_lock l{ heldLock };
			const auto       owed = held.Run(a_id, a_dead, a_now);
			if (owed) {
				++owedKillsPut;
			}
			return owed;
		}

		// Kills an NPC essential here as the game's own KillEssential does, whose script takes the flag off a unique NPC's base
		// record and calls the ordinary kill (CopyHealth::OnLiftedKill). Empty: it took; else why not, and its flag
		// and health are as they were (one only our player may kill the engine itself has put down). The flag is written as it is because the engine's setter (+1DD2C0) records the change for the save at once, and
		// this one is recorded only once the kill took.
		// A quest's script may hold an actor's death back (its StartDeferredKill) until it says so, a boss's in every game as his hall
		// loads: the engine's kill only counts then and leaves it alive (+6A9E50, ID 37896; SE +603B30, ID 36872). For one that died
		// in its runner's game the script here never says so: ended by the engine's own function, as the script's end is, before
		// the kill, so that one names its killer. A hold that is not a script's is left as it is (CopyHealth::HeldByScript).
		void EndDeferredKill(RE::Actor* a_actor)
		{
			using EndFn = void (*)(RE::Actor*, std::uint8_t);
			static REL::Relocation<EndFn> end{ REL::RelocationID(37664, 38618) };  // +6CC950; SE +6282A0
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			const auto high = process ? process->middleHigh : nullptr;
			if (high && CopyHealth::HeldByScript(high->unk2F8, *reinterpret_cast<const std::uint8_t*>(&high->inDeferredKill))) {
				logs::info("NPCs: {:08X}'s death was held back by a script here: it dies as its runner says", a_actor->GetFormID());
				high->unk2F8 = 1;  // engine-direct: the hold alone. With a kill waiting its end kills at once, in our own player's name (+728620); the kill after this names who did it
				end(a_actor, CopyHealth::SCRIPTS_HOLD);
			}
		}

		std::string KillEssential(RE::Actor* a_actor, RE::Actor* a_killer, float a_damage)
		{
			if (NativeRefusesKill(a_actor)) {
				return "it is invulnerable";
			}
			const auto  base = EssentialBase(a_actor);
			const bool  ofBase = base && base->IsEssential();
			std::string holds;
			if (const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard l{ held->lock };
				for (const auto* instance : held->aliases) {
					if (instance && instance->alias && instance->alias->IsEssential()) {
						holds += std::format("{}alias {} of quest {:08X}", holds.empty() ? "" : ", ", instance->alias->aliasID, instance->quest ? instance->quest->GetFormID() : 0);
					}
				}
			}
			switch (CopyHealth::OnLiftedKill(ofBase, base && base->IsUnique(), !holds.empty())) {
			case CopyHealth::LiftedKill::kQuestHolds:
				return "a running quest here needs it alive: " + holds;
			case CopyHealth::LiftedKill::kSharedRecord:
				return "its base record protects other NPCs too";
			case CopyHealth::LiftedKill::kKill:
				break;
			}
			if (ofBase) {
				base->actorData.actorBaseFlags.reset(RE::ACTOR_BASE_DATA::Flag::kEssential);
			}
			const bool down = a_actor->AsActorState()->GetLifeState() == RE::ACTOR_LIFE_STATE::kEssentialDown;
			if (down) {
				a_actor->SetLifeState(RE::ACTOR_LIFE_STATE::kAlive);  // stood up first, as the scripts' Kill does (+A0E5A0)
			}
			{
				const OnWord word;
				ActionLog::Did("kill", a_actor);
				a_actor->KillImpl(a_killer, a_damage, true, false);
			}
			if (!a_actor->IsDead()) {
				if (ofBase) {
					base->actorData.actorBaseFlags.set(RE::ACTOR_BASE_DATA::Flag::kEssential);
				}
				if (down) {
					a_actor->SetLifeState(RE::ACTOR_LIFE_STATE::kEssentialDown);
				}
				return "the engine did not let it die (a child, one only our player may kill, or a kill it defers)";
			}
			if (ofBase) {
				base->AddChange(RE::TESNPC::ChangeFlags::kBaseData);
			}
			logs::info("NPCs: {:08X}, essential here, killed as a friend's quest's script did it", a_actor->GetFormID());
			return {};
		}

		// Whom the engine has as a_actor's killer, living or dead (none: nobody). The field itself: the library's GetKiller answers
		// nobody for anyone dead. The engine's kill writes it, empty when it was given no killer, before it marks the actor dying
		// (+6A9E50 writes +108, then calls +693200; SE +603B30, ID 36872, writes +100, then calls +5EDEF0). It names our player for a
		// kill by their follower (the teammate bit) or their summon (its commander), as Skyrim counts it. KillImmediate (+6A1170;
		// SE +5FB640) and the few deaths the engine marks without that kill leave the field as it was: nobody, nearly always.
		RE::NiPointer<RE::Actor> KillerRef(RE::Actor* a_actor)
		{
			return a_actor->GetActorRuntimeData().myKiller.get();
		}

		// What the last kill here of an NPC of the load order was (NoteKill).
		NpcRules::Kill LastKill(RE::FormID a_id)
		{
			std::scoped_lock l{ heldLock };
			const auto       it = lastKills.find(a_id);
			return it != lastKills.end() ? it->second : NpcRules::Kill{};
		}

		// ... by their player: ours, a friend's (their stand-in), 0 for an NPC; none: nobody.
		std::optional<std::uint32_t> NamedKiller(RE::Actor* a_actor)
		{
			const auto killer = KillerRef(a_actor);
			if (!killer) {
				return std::nullopt;
			}
			return killer->IsPlayerRef() ? ourId : RemotePlayers::PlayerOf(killer.get());
		}

		// Who killed an NPC we ran, by their player; 0: no player (CopyHealth::Killer). The note of a kill by nobody is taken every
		// time, whoever is named, so none is left for a later death.
		std::uint32_t KillerOf(RE::Actor* a_actor, const Loaded& a_npc, Clock::time_point a_now)
		{
			const bool nobodys = TakeNobodys(a_npc.id, a_now);
			return CopyHealth::Killer(NamedKiller(a_actor), a_npc.killMoveBy.Whose(a_now), nobodys, a_npc.lastHitter, a_now - a_npc.lastHitAt);
		}

		// Our player's blows on the NPCs we run, said as applied answers of our own (numbered as our hits on copies
		// are), ahead of their health: should another game have taken one over meanwhile, the server passes the blow on
		// to it, as its health from here is no longer the session's (NpcFates::RouteAnswer; finding F7 of the TLA+ specs).
		void SayOwnBlows()
		{
			for (auto& [key, npc] : loaded) {
				if (!Runs(key)) {
					continue;
				}
				const auto actor = npc.handle.get();
				const auto points = actor && actor->GetFormID() == npc.id ? Damage::TakeOursOnRun(npc.id) : 0.0f;
				if (points <= 0.0f || actor->IsDead()) {
					continue;
				}
				const auto max = actor->GetActorValueMax(RE::ActorValue::kHealth);
				if (!std::isfinite(max) || max <= 0.0f) {
					continue;
				}
				if (++hitSeq == 0) {
					++hitSeq;  // 0 is no hit
				}
				answersOwed.answers.push_back({ .key = key,
					.hitter = ourId,
					.seq = hitSeq,
					.verdict = Protocol::HitVerdict::kApplied,
					.share = CopyHealth::LivingShare(CopyHealth::ShareOf(HealthOf(actor.get()), max)),
					.blow = (std::min)(points / max, 1.0f) });
				hitApplied.insert(key);  // its health goes out with it (Reporter::Due)
				++counts.ownBlowsSaid;
			}
		}

		// The answers to friends' hits, and to our own blows, sent.
		void SendAnswers(const SendFn& a_send)
		{
			for (std::size_t i = 0; i < answersOwed.answers.size(); i += Protocol::MAX_NPC_HITS) {
				Protocol::NpcHitAnswers chunk;
				const auto              begin = answersOwed.answers.begin() + static_cast<std::ptrdiff_t>(i);
				chunk.answers.assign(begin, begin + static_cast<std::ptrdiff_t>((std::min)(Protocol::MAX_NPC_HITS, answersOwed.answers.size() - i)));
				a_send(Protocol::Encode(chunk), true);
			}
			answersOwed.answers.clear();
		}

		// The deaths from before this session, sent.
		void SendDiedBefore(const SendFn& a_send)
		{
			for (std::size_t first = 0; first < diedBefore.size(); first += Protocol::MAX_NPC_HEALTHS) {
				const auto end = (std::min)(diedBefore.size(), first + Protocol::MAX_NPC_HEALTHS);
				a_send(Protocol::Encode(Protocol::NpcDeaths{ .deaths = { diedBefore.begin() + static_cast<std::ptrdiff_t>(first), diedBefore.begin() + static_cast<std::ptrdiff_t>(end) } }), true);
			}
			diedBefore.clear();
		}

		// A friend's kill move on it, whose killing blow came while the move still plays here: the move kills it at its end
		// (their stand-in its killer), and it is killed here only when it did not. Nothing is said of its health meanwhile.
		// True: the move still plays.
		bool MoveStillPlays(const Key& key, Loaded& npc, const RE::NiPointer<RE::Actor>& actor, Clock::time_point a_now)
		{
			npc.moveKill->until = PairRules::LateKillAt(npc.moveKill->until, Pairs::Held(actor.get()), a_now);
			const auto late = PairRules::LateKill(npc.moveKill->until, actor->IsDead(), actor->IsEssential(), a_now);
			if (late == PairRules::Late::kWait) {
				return true;
			}
			const auto kill = *std::exchange(npc.moveKill, std::nullopt);
			if (late == PairRules::Late::kKill) {
				const OnWord             word;  // the friend's kill: no script's, whoever is named
				RE::NiPointer<RE::Actor> hold;
				const bool died = Pairs::KillForMove(actor.get(), ActorOfPlayer(kill.by, hold));
				logs::info("NPCs: {:08X} outlived player {}'s kill move here: {}", key.id, kill.by, died ? "killed for it" : "its kill was refused");
			}
			return false;
		}

		// One we run died here: its death into what is sent, to be said once.
		void SayDeath(const Key& key, Loaded& npc, const RE::NiPointer<RE::Actor>& actor, Protocol::NpcDeaths& deaths, Clock::time_point a_now)
		{
			npc.deathSent = true;
			HeldDead(npc.id);  // a kill still on its way as this game took it over: raised before the next scan, it lives
			const bool killMove = npc.killMoveAt && a_now - *npc.killMoveAt <= 3s;
			const bool follower = !key.IsSpawn() && Followers::IsFollower(key.id);
			const Protocol::NpcDeath death{ .key = key, .killer = KillerOf(actor.get(), npc, a_now),
				.flags = static_cast<std::uint8_t>((killMove ? Protocol::kDeathKillMove : 0) | (follower ? Protocol::kDeathFollower : 0)),
				.life = key.IsSpawn() ? 0 : npc.life ? *npc.life : SharedRolls::LifeHere(key.id, true),
				.ago = key.IsSpawn() || ourId != hostId ? 0 : DeadFor(actor.get()) };
			deaths.deaths.push_back(death);
			if (!key.IsSpawn()) {
				SharedRolls::Died(key.id, death.life, death.ago, true);
			}
			theDead.Said(death, a_now);
			if (deathsSaid.size() < 256) {
				deathsSaid.push_back(key);
			}
			// With what the engine named its killer and the friend's hit it last took, so a death no player is named for
			// tells what took it (an NPC's, a hazard's, or a friend's hit older than CopyHealth::KILLER_HOLD).
			const auto killerRef = KillerRef(actor.get());
			const auto hitAgo = npc.lastHitter != 0 ? std::format("player {}'s {} ms ago", npc.lastHitter,
			                                                      std::chrono::duration_cast<std::chrono::milliseconds>(a_now - npc.lastHitAt).count()) :
			                                          std::string("none");
			logs::info("NPCs: {:08X}{} died here (killer: player {}{}; the engine's killer {:08X}, the last friend's hit {})", key.id,
				key.IsSpawn() ? std::format(" (player {}'s spawn)", key.spawner) : "", death.killer, killMove ? ", a kill move" : "",
				killerRef ? killerRef->GetFormID() : 0, hitAgo);
		}

		// The answers to friends' hits, then the health and deaths of the NPCs we run.
		void SendFates(const SendFn& a_send, Clock::time_point a_now)
		{
			SayOwnBlows();
			SendAnswers(a_send);
			SendDiedBefore(a_send);

			Protocol::NpcHealths healths;
			Protocol::NpcDeaths  deaths;
			const auto           flush = [&] {
				if (!healths.npcs.empty()) {
					counts.healthsSent += healths.npcs.size();
					a_send(Protocol::Encode(healths), true);
					healths.npcs.clear();
				}
				if (!deaths.deaths.empty()) {
					counts.deathsSent += deaths.deaths.size();
					a_send(Protocol::Encode(deaths), true);
					deaths.deaths.clear();
				}
			};
			for (auto& [key, npc] : loaded) {
				if (!Runs(key)) {
					continue;
				}
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id) {
					continue;
				}
				const bool inMove = actor->IsInKillMove();
				if (inMove) {
					npc.killMoveAt = a_now;
				}
				// Its killer in it is the move's attacker (SetInKillMove, +6CC740, ID 37659; SE +6280D0); the kill itself can name none.
				npc.killMoveBy.Seen(inMove, inMove && !actor->IsDead() ? NamedKiller(actor.get()) : std::nullopt, a_now);
				if (npc.moveKill && MoveStillPlays(key, npc, actor, a_now)) {
					continue;
				}
				if (Reanimated(actor.get())) {
					npc.deathSent = true;  // up as a thrall or a zombie: still dead to the session, whenever it died, never said alive (TendOurUps)
					continue;
				}
				if (actor->IsDead()) {
					if (!RaisedRules::SaysDeath(wereUp.contains(key), npc.deathSent)) {
						npc.deathSent = true;
					}
					if (!npc.deathSent) {
						SayDeath(key, npc, actor, deaths, a_now);
					}
					continue;
				}
				wereUp.erase(key);  // it lives: its next death is one
				if (npc.deathSent) {
					// Raised (a quest's Resurrect, a script, the console): its health says so, and the session has it alive
					// again.
					npc.deathSent = false;
					npc.reporter.Reset();
					theDead.Rose(key);
					if (!key.IsSpawn()) {
						SharedRolls::Lives(key.id);
					}
				}
				// The session has it dead and it lives here till the next look kills it (its next life was refused after this game came to
				// run it): its health would be a raise to the server, for everyone, and its death would start anew.
				if (theDead.Kills(key, CopyHealth::DeadLooks::kRisen, ourId == hostId)) {
					continue;
				}
				const auto max = actor->GetActorValueMax(RE::ActorValue::kHealth);
				// A living NPC's share is never said as 0 (that is a death): one down at none (an essential one) is at least this.
				const auto share = CopyHealth::LivingShare(CopyHealth::ShareOf(HealthOf(actor.get()), max));
				if (npc.reporter.Due(share, hitApplied.contains(key), a_now)) {
					npc.reporter.Sent(share, a_now);
					healths.npcs.push_back({ key, share });
				}
				if (healths.npcs.size() >= Protocol::MAX_NPC_HEALTHS || deaths.deaths.size() >= Protocol::MAX_NPC_HEALTHS) {
					flush();
				}
			}
			hitApplied.clear();
			flush();
		}

		// Whether something else than its runner's states moves a copy now.
		bool ElseMoves(RE::Actor* a_actor)
		{
			RE::NiPointer<RE::Actor> rider;
			return Furniture::Held(a_actor) || Furniture::Assisted(a_actor) || Riding::Seated(a_actor) || Pairs::Held(a_actor) || Knocks::Held(a_actor) ||
			       (a_actor->GetMountedBy(rider) && rider && rider->IsPlayerRef());
		}

		// A copy that stands while its runner flies: the next step of its take-off.
		void LiftCopy(const Key& a_key, RE::Actor* a_actor, NpcRules::TakingOff::Step a_step, Clock::time_point a_now)
		{
			using Step = NpcRules::TakingOff::Step;
			if (a_step == Step::kState) {
				SetFlight(a_actor, RE::FLY_STATE::kCruising);
				++counts.takeOffsForced;
				logs::info("NPCs: copy {:08X} stood on while its runner flies: its flight begun", a_actor->GetFormID());
				return;
			}
			const std::string_view event = a_step == Step::kStraight ? "TakeOff_Vertical" : "TakeOff";
			ActionLog::Often("animation event to", a_actor);
			const bool taken = a_actor->NotifyAnimationGraph(Name(event));  // engine-direct: a copy's flight is its graph's events; the AI's own take-off (+6A42F0) needs a path of its own
			++counts.takeOffsTold;
			logs::info("NPCs: copy {:08X} stands while its runner flies: told to take off ({}, {})", a_actor->GetFormID(), event, taken ? "taken" : "turned away");
			if (!taken) {
				std::scoped_lock l{ copyLock };
				if (const auto it = copies.find(a_key); it != copies.end()) {
					it->second.flightMend.TurnedAway(a_now);
				}
			}
		}

		// How far a copy is from where its graph was told a landing goes, for the log.
		std::string GlideText(RE::Actor* a_actor)
		{
			RE::NiPoint3 to;
			if (!a_actor->GetGraphVariableNiPoint3(Name("TweenPosition"), to)) {
				return "its graph has no place for it";
			}
			return std::format("to ({:.0f},{:.0f},{:.0f}), {:.0f} u from it", to.x, to.y, to.z, a_actor->GetPosition().GetDistance(to));
		}

		// The copies that fly on while their runners stand, told to land (NpcRules::Grounding), and those that stand while their
		// runners fly, told to take off (NpcRules::TakingOff), unless either is landing (NpcRules::FlightMend). A runner on a
		// perch, or getting on or off it, does neither.
		void LandCopies(Clock::time_point a_now)
		{
			struct Flyer
			{
				Key                      key;
				RE::NiPointer<RE::Actor> actor;
				bool                     stands = false;  // its runner
				bool                     lands = false;   // its runner
				NpcRules::Fly            fly{};           // the copy
			};
			std::vector<Flyer> flyers;
			std::vector<std::pair<RE::NiPointer<RE::Actor>, bool>> landing;  // begun since the last tick; whether its runner stands
			std::vector<std::pair<RE::NiPointer<RE::Actor>, std::optional<std::uint8_t>>> marks;  // copies and the value their runner's script hides them by; none: no longer
			{
				std::scoped_lock l{ copyLock };
				for (auto& [key, copy] : copies) {
					if (copy.actorId == 0 || !copy.mirror || !copy.othersRun || !copy.hasDrawn) {
						copy.flightMend = {};
						continue;
					}
					const auto actor = copy.handle.get();
					const bool there = actor && actor->GetFormID() == copy.actorId && actor->Is3DLoaded() && !actor->IsDead();
					const bool flies = there && Flying(actor.get());
					const bool runnerFlies = (copy.lastDrawn.flags & Protocol::kFlying) != 0;
					const auto fly = there ? FlyStateOf(actor.get()) : RE::FLY_STATE::kNone;
					if (there && (copy.graph.mark || Marks::Follows(copy.actorId))) {
						marks.emplace_back(actor, copy.graph.mark);
					}
					if (there) {
						if (const auto was = std::exchange(copy.flew, fly); fly == RE::FLY_STATE::kLanding && was != fly) {
							landing.emplace_back(actor, !runnerFlies);
						}
					}
					if (there && (flies || (runnerFlies && !NpcRules::HoldsDeath(copy.crashAt, std::nullopt, a_now)))) {
						flyers.push_back({ key, actor, !runnerFlies && !NpcRules::HoldsDeath(copy.crashAt, copy.flyingAt, a_now), copy.graph.landing,
							static_cast<NpcRules::Fly>(std::to_underlying(fly)) });
					} else {
						copy.flightMend = {};
					}
				}
			}
			for (const auto& [actor, mark] : marks) {
				Marks::Follow(actor.get(), mark);
			}
			for (const auto& [actor, stands] : landing) {
				if (flightsLogged++ < FLIGHTS_LOGGED) {
					logs::info("NPCs: copy {:08X} lands while its runner {}: its graph glides {}", actor->GetFormID(), stands ? "stands" : "flies", GlideText(actor.get()));
				}
			}
			using Step = NpcRules::Grounding::Step;
			using Rise = NpcRules::TakingOff::Step;
			for (const auto& [key, actor, stands, lands, fly] : flyers) {
				const bool held = ElseMoves(actor.get()) || Furniture::RunnerSits(key);
				NpcRules::FlightMend::Told told;
				{
					std::scoped_lock l{ copyLock };
					if (const auto it = copies.find(key); it != copies.end() && it->second.actorId == actor->GetFormID()) {
						told = it->second.flightMend.Next(stands, lands, fly, held, a_now);
					}
				}
				const auto [step, rise] = told;
				if (rise != Rise::kNone) {
					LiftCopy(key, actor.get(), rise, a_now);
					continue;
				}
				if (step == Step::kNone) {
					continue;
				}
				if (step == Step::kState) {
					EndFlight(actor.get());
					++counts.landingsForced;
					logs::info("NPCs: copy {:08X} flew on while its runner stands: its flight ended", actor->GetFormID());
					continue;
				}
				const std::string_view event = step == Step::kStraight ? "FlyStopHastyVertical" : "FlyStopHasty";
				ActionLog::Often("animation event to", actor.get());
				const bool taken = actor->NotifyAnimationGraph(Name(event));  // engine-direct: a copy's flight is its graph's events, as its runner's are played on it; the AI's own landing (+6A4C70) needs a path of its own
				++counts.landingsTold;
				logs::info("NPCs: copy {:08X} flies while its runner stands: told to land ({}, {})", actor->GetFormID(), event, taken ? "taken" : "turned away");
			}
		}

		// A copy whose health is looked at.
		struct Shown
		{
			Key             key;
			RE::ActorHandle handle;
			RE::FormID      id = 0;
			std::uint32_t   runner = 0;
			bool            crashing = false;  // NpcRules::HoldsDeath
			bool            placed = false;
			bool            noStates = false;  // its runner is elsewhere, or silent
		};

		// The copies another game runs, and the bodies placed again whose kill is still to come.
		std::vector<Shown> ShownCopies(Clock::time_point a_now)
		{
			std::vector<Shown> shown;
			{
				std::scoped_lock l{ copyLock };
				for (const auto& [key, copy] : copies) {
					const auto owner = owners.find(key);
					// (A body placed again that nobody runs any more too: its last runner's word kills it.)
					const auto runner = owner != owners.end() ? owner->second : 0;
					if (copy.actorId != 0 && !copy.OldBody() && runner != ourId && (runner != 0 || copy.bodyBack)) {
						shown.push_back({ key, copy.handle, copy.actorId, runner, NpcRules::HoldsDeath(copy.crashAt, copy.flyingAt, a_now), copy.spawned,
							copy.mode == NpcRules::Mode::kSilent || copy.mode == NpcRules::Mode::kElsewhere });
					}
				}
			}
			return shown;
		}

		// How a copy is here, as CopyHealth::Copy::Look asks it. owed: what a kill held here still owes.
		CopyHealth::Seen SeenOf(const Shown& one, const RE::NiPointer<RE::Actor>& actor, CopyHealth::Copy& copy, RE::PlayerCharacter* player, bool dead, float max, Clock::time_point a_now,
			CopyHealth::HeldKills::Due& owed)
		{
			// So killedByUs, below, is not set for a copy dead here: the library's GetKiller names nobody for the dead. (It answers for
			// one reanimated, of which CopyHealth::Copy::Look asks nothing: its runner has it dead.) Left so on purpose. A copy dead
			// here by our player while its runner's NPC lives would be sent as a killing blow, and it may be dead here only because
			// its runner has just raised it: that needs a rule of its own. Our blows on a copy go by the kill hook, before it dies.
			// engine-direct: not the killer's field, which the engine's kill sets (+6A9E50), for that reason
			const auto killer = dead ? actor->GetKiller() : nullptr;
			if (!dead) {
				copy.Lived(healthLooks);
			}
			const bool npcMove = dead && TakeNpcMove(one.id);
			// What is owed of a kill held here: sent once its runner's word is here, nothing once it is dead.
			if (dead || copy.RunnerDead()) {
				HeldDead(one.id);
			} else {
				owed = LookHeld(one.id, copy.RunnersWord().has_value(), a_now);
			}
			// What our player took from it, and whether our player killed it: only what is ours counts.
			const CopyHealth::Seen seen{ .share = CopyHealth::ShareOf(HealthOf(actor.get()), max),
				.dead = dead,
				.inKillMove = actor->IsInKillMove(),
				.laid = Knocks::LaidByMove(one.id),
				.crashing = one.crashing,
				.floor = 1.0f / max,
				.ourDamage = OursOn(actor.get(), max),
				.killedByUs = killer && player && killer == player && !Allies::IsFriends(one.id),
				.killedByOurNpc = npcMove,
				.heldByUs = owed.byUs,
				.heldScript = owed.script,
				.heldEssential = owed.essential };
			return seen;
		}

		// A hit of ours on a copy, before it goes to its runner: its points, and what is noted of it here.
		void NoteHit(const Shown& one, CopyHealth::Step& step, const CopyHealth::Seen& seen, const CopyHealth::HeldKills::Due& owed, float max, Clock::time_point a_now)
		{
			// What it took here, in points: its runner takes that off its own health (CopyHealth::PointsOf). A killing blow
			// held at a point of health took all the copy had and more: the blow as the engine dealt it, if counted.
			step.hit.points = CopyHealth::HitPoints(step.hit.share, step.hit.flags, seen.ourDamage, max);
			// Said for the first few and then every 100th (the rig reads them: a hit of ours on a copy has a line).
			if (healthCounts.sent <= 40 || healthCounts.sent % 100 == 0) {
				logs::info("NPCs: our hit {} on copy {:08X} of {:08X} sent to its runner (player {}): {:.1f}% of its health, flags {:02X} ({} sent in all)", step.hit.seq,
					one.id, one.key.id, one.runner, step.hit.share * 100.0f, step.hit.flags, healthCounts.sent);
			}
			if (!CopyHealth::IsHittersOwn(step.hit.flags)) {
				NobodyKills(one.id, a_now);
			}
			if (owed.script && (step.hit.flags & Protocol::kHitScript) != 0) {
				std::scoped_lock l{ heldLock };
				held.Sent(one.id, step.hit.seq, owed.essential);
			}
		}

		// A copy's runner said it died: killed here, by whom its runner said.
		void KillCopy(const Shown& one, const RE::NiPointer<RE::Actor>& actor, const CopyHealth::Step& step, Clock::time_point a_now)
		{
			const auto               death = sessionDead.find(one.key);
			RE::NiPointer<RE::Actor> hold;
			const auto               said = death != sessionDead.end() ? death->second.killer : 0;
			const auto               killer = CopyHealth::CopysKiller(said, ourId, TakeNobodys(one.id, a_now), step.old);
			const auto               by = ActorOfPlayer(killer, hold);
			logs::info("NPCs: copy {:08X} of {:08X} killed: its runner (player {}) said it died{} (killer said: player {}, here: player {})", one.id, one.key.id, one.runner,
				step.old ? " before" : "", said, killer);
			if (Flying(actor.get())) {
				EndFlight(actor.get());  // its runner's body lies: seen in a game, one that died flying fell through the ground
			}
			OnWord word;
			EndDeferredKill(actor.get());
			ActionLog::Did("kill", actor);
			actor->KillImpl(by, 0.0f, true, false);
		}

		// A copy whose runner's NPC lives, raised here at its health.
		void RaiseCopy(const Shown& one, const RE::NiPointer<RE::Actor>& actor, const CopyHealth::Step& step, float max)
		{
			logs::info("NPCs: copy {:08X} of {:08X} raised: it lives in its runner's game (player {}) at {:.0f}%", one.id, one.key.id, one.runner, step.share * 100.0f);
			{
				OurRaise           raise;  // not a deliberate raise of the session's dead (ResurrectHook)
				const bool         up = theirUps.contains(one.key);
				const StaysCounted counted{ up ? actor.get() : nullptr };
				const bool         told = actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kSetOnDeath);
				ActionLog::Did("resurrect", actor);
				actor->Resurrect(false, true);
				if (up) {
					StandUp(one.key, actor.get(), one.placed, told);
				}
			}
			SetShare(actor.get(), step.share, max);
			{
				// A spawn's body opened to be searched is blocked to activation again with its raise, in the same
				// tick: never a living copy our player could open as a container (NpcRules::BlocksAgain, finding F5).
				std::scoped_lock l{ copyLock };
				if (const auto it = copies.find(one.key); it != copies.end() && it->second.actorId == one.id && NpcRules::BlocksAgain(it->second.opened, actor->IsDead())) {
					BlockActivation(actor.get());
					it->second.opened = false;
					it->second.pressable = false;
					it->second.bodyLies.reset();
					it->second.bodyAt.reset();
					++counts.bodiesClosed;
					logs::info("NPCs: the copy {:08X} of player {}'s spawn {:08X} raised: blocked to activation again", one.id, one.key.spawner, one.key.id);
				}
			}
		}

		// Each copy's health and death (CopyHealth::Copy): our player's hits on it sent to its runner, what nothing of
		// ours explains set back, killed for its runner's death, raised for its runner's NPC living.
		void TendCopyHealth(const SendFn& a_send, Clock::time_point a_now)
		{
			++healthLooks;
			const auto shown = ShownCopies(a_now);
			const auto      player = RE::PlayerCharacter::GetSingleton();
			Protocol::NpcHits hits;
			const auto      flush = [&] {
				if (!hits.hits.empty()) {
					a_send(Protocol::Encode(hits), true);
					hits.hits.clear();
				}
			};
			const auto nextSeq = [] {
				if (++hitSeq == 0) {
					++hitSeq;  // 0 is no hit
				}
				return hitSeq;
			};
			for (const auto& one : shown) {
				const auto actor = one.handle.get();
				if (!actor || actor->GetFormID() != one.id || !actor->Is3DLoaded()) {
					continue;
				}
				if (KeptOurs(one.key, actor.get(), one.placed) || !ShowsRaised(one.key, actor.get(), one.placed, one.noStates, a_now)) {
					continue;
				}
				// Its runner said it died: not here, when it is a leader our own world's story still needs.
				if (const auto word = health.find(one.key); !actor->IsDead() && (sessionDead.contains(one.key) || (word != health.end() && word->second.RunnerDead())) &&
					StoryWord(one.key, actor.get()) != StoryLives::Word::kKills) {
					continue;
				}
				const auto max = actor->GetActorValueMax(RE::ActorValue::kHealth);
				if (!std::isfinite(max) || max <= 0.0f) {
					continue;
				}
				if (health.size() >= Protocol::MAX_NPCS && !health.contains(one.key)) {
					continue;
				}
				auto& copy = health[one.key];
				if (!one.key.IsSpawn()) {
					copy.ShownBy(one.id);
				}
				// ... and one our world's story killed, now or before this session, is not raised for the runner's, nor does our save's
				// body kill theirs.
				const bool storys = actor->IsDead() && !one.placed && !one.key.IsSpawn() &&
				                    !StoryLives::MayRise(QuestSync::StoryHolds(actor.get(), EssentialNow(actor.get())), copy.SeenAlive());
				// A copy whose runner has it dead and that a spell here has up as a thrall or a zombie (Reanimated) is still
				// the body: never killed again for it, the caster's summon until it ends.
				const bool dead = actor->IsDead() || (copy.RunnerDead() && Reanimated(actor.get()));
				CopyHealth::HeldKills::Due owed;
				const auto seen = SeenOf(one, actor, copy, player, dead, max, a_now, owed);
				// Nothing of ours is sent of a friend's companion: what it lost here is set back.
				const bool friends = Allies::IsFriends(one.id);
				auto       ourHit = friends ? std::nullopt : OurHitOn(one.id);
				if (!friends && (InKillMoveWith(player, actor.get()) || (dead && Pairs::KillBy(actor.get(), player) == PairRules::Whose::kOurs))) {
					// Our player's kill move on this copy (the paired move has no hit event); a follower's kill move on it,
					// or ours on another NPC, is not ours.
					ourHit = CopyHealth::OurHit{ a_now, static_cast<std::uint8_t>((ourHit ? ourHit->flags : 0) | Protocol::kHitKillMove) };
				}
				// Raised when its runner's NPC lives: in every game but the host's, whose save is the truth of who is dead
				// (a body there that was never alive this session is killed in its runner's game instead).
				const bool hostsSave = ourId == hostId;
				// A body a friend's spell has up stands at once: there is no word about it to wait for, as there is of one that died here.
				const bool standsUp = actor->IsDead() && theirUps.contains(one.key) && !stood.contains(one.key);
				const bool mayRise = !actor->IsDead() || RaisedRules::MayRise(LootSync::MenuShows(one.id));
				if (standsUp && !mayRise) {
					if (!std::exchange(theirUps[one.key].waitsForMenu, true)) {
						logs::info("NPCs: copy {:08X} is not raised while our player looks into it", one.id);
					}
					continue;
				}
				auto       step = standsUp ? CopyHealth::Step{ .what = CopyHealth::Do::kRevive, .share = copy.RunnersWord().value_or(1.0f) } :
											 copy.Look(one.key, seen, ourHit, nextSeq, !storys && mayRise && (copy.SeenAlive() || !hostsSave), hostsSave && !storys, a_now, healthCounts);
				switch (step.what) {
				case CopyHealth::Do::kSend:
					NoteHit(one, step, seen, owed, max, a_now);
					hits.hits.push_back(step.hit);
					if (hits.hits.size() >= Protocol::MAX_NPC_HITS) {
						flush();
					}
					break;
				case CopyHealth::Do::kSet:
					SetShare(actor.get(), step.share, max);
					++counts.healthSets;
					break;
				case CopyHealth::Do::kKill:
					KillCopy(one, actor, step, a_now);
					break;
				case CopyHealth::Do::kRevive:
					RaiseCopy(one, actor, step, max);
					break;
				case CopyHealth::Do::kNothing:
					break;
				}
			}
			flush();
			std::scoped_lock l{ heldLock };
			held.Forget(a_now);
			nobodys.Forget(a_now);
			lifts.Forget(a_now);
			std::erase_if(npcMoves, [&](const auto& a_move) { return a_now - a_move.second > PairRules::KILL_AFTER; });
		}

		Copy& CopyOf(const Key& a_key, std::uint32_t a_runner)  // under copyLock
		{
			auto& copy = copies[a_key];
			if (copy.feed.From(a_runner)) {
				// A new runner, or its runner again after it changed hands: its states count and its clock start over.
				copy.buffer.Clear();
				copy.actions.Clear();
				copy.shown = {};
			}
			return copy;
		}

		// A spawn's key is run again: no longer gone, and another NPC's if it was. Under copyLock.
		void RunAgain(Copy& a_copy)
		{
			if (a_copy.gone) {
				a_copy.NoBody();  // shown by a copy now or not: a body that waits to be placed was the old one's
			}
			if (NpcRules::KeyHolder::Granted(a_copy.gone, a_copy.spawned)) {
				a_copy.replace = true;
				a_copy.buffer.Clear();  // the old one's place: the new one is placed at its own first state
			}
			a_copy.gone = false;
		}

		// A key is another NPC's now (KeyHolder): what this game kept of the old one is not the new one's. Not under copyLock.
		void NewHolder(const Key& a_key)
		{
			// a dead one's only: the runner sends states and health of a living one, which may have come already
			if (const auto it = health.find(a_key); it != health.end() && it->second.RunnerDead()) {
				health.erase(it);
			}
			LootSync::SpawnGone(a_key);
			HeldDeadKey(a_key);
		}

		// Our made NPC a_id shows a friend's (a_theirs, its twin: the server heard theirs first). It is no NPC of ours to
		// run from now (a shared one is let go of: the server took it back as it said so); a copy we placed of theirs
		// goes, and ours is the copy, moved by their states, never placed nor taken out.
		void PairTwin(RE::FormID a_id, OurMade& a_made, const Key& a_theirs)
		{
			const auto actor = a_made.handle.get();
			if (!actor || actor->GetFormID() != a_id || actor->IsDeleted()) {
				MadeRules::Again(a_made.rules);
				return;
			}
			loaded.erase(Key{ a_id, ourId });
			{
				std::scoped_lock l{ copyLock };
				auto&            copy = CopyOf(a_theirs, a_theirs.spawner);
				if (copy.actorId != 0 && copy.actorId != a_id) {
					if (copy.spawned) {
						++madeCounts.copiesReplaced;
						TakeAwaySpawn(a_theirs, copy, "our own made NPC shows it now");
					} else if (const auto was = copy.handle.get()) {
						copyByActor.erase(was.get());
						LetCopyGo(was.get());
					}
				}
				copy.handle = actor->GetHandle();
				copy.actorId = a_id;
				copy.twin = true;
				copy.spawned = false;
				copy.mirror = false;
				copy.geared = false;
				copyByActor[actor.get()] = a_theirs;
				RemotePlayers::SetCopies(copyByActor.size());
			}
			++madeCounts.paired;
			const auto& s = a_made.rules.source;
			logs::info("NPCs: our made NPC {:08X} ({}{}) is the twin of player {}'s {:08X}: it shows that one", a_id,
				s.ByAlias() ? std::format("quest {:08X} alias {}", s.quest, s.alias) : std::format("made of {:08X}", s.made), s.pick != 0 ? std::format(", rolled {:08X}", s.pick) : "",
				a_theirs.spawner, a_theirs.id);
		}
	}

	bool Install()
	{
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESHitEvent>(&hitSink);
			events->AddEventSink<RE::TESDeathEvent>(&deathSink);
		}
		REL::Relocation<std::uintptr_t> holder{ RE::VTABLE_Character[3] };
		REL::Relocation<std::uintptr_t> character{ RE::VTABLE_Character[0] };
		if (!VtableHook::Slot<ResurrectFn>(character.address(), RESURRECT_INDEX, &ResurrectHook, originalResurrect, "NPCs", "Character's resurrect")) {
			logs::warn("NPCs: without the resurrect hook, a raise of the session's dead counts only once this game saw the body rise while loaded");
		}
		EntryHook::Hook<LifeStateFn>(REL::RelocationID(36604, 37612).address(),  // +693200; SE +5EDEF0
			REL::Module::IsSE() ? LIFE_STATE_START_SE : LIFE_STATE_START, &LifeStateHook, originalLifeState, "NPCs", "actor's life state setter",
			"an NPC a script restrains as it dies stands up again, in every game");
		// The three natives' calls (SE slot 0x16 too: +98CB20, +96AE60, +95DEC0). Without one of them no kill is known to end a
		// protection, and an essential NPC stays alive in its runner's game, as before.
		const auto native = [](const auto& a_vtable, DispatchFn a_hook, DispatchFn& a_original, std::string_view a_what) {
			VtableHook::Slot<DispatchFn>(REL::Relocation<std::uintptr_t>{ a_vtable[0] }.address(), DISPATCH_INDEX, a_hook, a_original, "NPCs", a_what);
		};
		native(RE::VTABLE_BSScript__NativeFunction1_TESNPC_void_bool_, &BaseHook, originalBase, "scripts' SetEssential and SetInvulnerable");
		native(RE::VTABLE_BSScript__NativeFunction0_BGSRefAlias_void_, &AliasHook, originalAlias, "scripts' alias Clear");
		native(RE::VTABLE_BSScript__NativeFunction1_Actor_void_Actor___, &KillNativeHook, originalKillNative, "scripts' Kill");
		if (!VtableHook::Slot<KillFn>(character.address(), KILL_INDEX, &KillHook, originalKill, "NPCs", "Character's kill")) {
			logs::warn("NPCs: without the kill hook, a copy something here kills dies here before its runner's NPC (and is raised after)");
		}
		scriptsHooked = VtableHook::Slot<ScriptsFn>(RE::VTABLE_SkyrimVM[SCRIPTS_SINK].address(), 1, &ScriptsHook, originalScripts, "NPCs", "script machine's binding of scripts");
		if (!scriptsHooked) {
			logs::warn("NPCs: without the scripts hook, a friend's NPC whose own is elsewhere here is not shown");
		}
		if (!VtableHook::Slot<NotifyFn>(holder.address(), 1, &NotifyHook, originalNotify, "NPCs", "Character's graph notify")) {
			logs::warn("NPCs: without the graph notify hook, copies of the NPCs this game runs show their walk but not their attacks or other actions");
			return false;
		}
		return true;
	}

	void Started(std::uint32_t a_ourId, std::uint32_t a_hostId)
	{
		Clear();
		ourId = a_ourId;
		hostId = a_hostId;
		active = true;
		logs::info("NPCs: in a session as player {}: the NPCs near us are shared", ourId);
	}

	void Frame(const SendFn& a_send)
	{
		if (!active) {
			return;
		}
		std::set<RE::FormID> again;
		{
			std::scoped_lock l{ stopsLock };
			again.swap(restAgain);
		}
		for (const auto id : again) {
			SetRest(id, nullptr, true);  // the save is written; at the next scan it would have walked out
		}
		NextLives();  // those this game rolled: before anything is done with one the session had dead
		const auto now = Clock::now();
		const auto here = LocalPlayer::Read();
		if (!here) {
			return;  // a loading screen or a menu with no world: nothing loaded to share
		}
		for (auto& [key, one] : stood) {
			if (std::exchange(one.inSave, false)) {
				if (const auto actor = ActorOfStood(one); actor && actor->IsDead()) {
					SetLife(actor.get(), RaisedRules::LIFE_RAISED);  // the save is written: up again
				}
			}
		}
		// One of our own whose place we left lies there: no cell of ours, and no save, keeps it up. It stands again as it loads.
		const auto fewer = std::erase_if(stood, [](const auto& a_one) {
			const auto actor = a_one.second.placed || a_one.second.unseen ? nullptr : ActorOfStood(a_one.second);
			if (!actor || actor->Is3DLoaded()) {
				return false;
			}
			if (!actor->IsDead()) {
				LayDown(actor.get());
			}
			return true;
		});
		if (fewer != 0) {
			NoteStood();
		}
		TendOurUps(a_send, now);  // before their health is asked of, below
		const auto friends = RemotePlayers::FriendStates();
		const auto stopped = stoppedClock.See(Party::Stopped(), now);
		if (const auto stood = stoppedClock.Over(); stood > Clock::duration::zero()) {
			FightsGoOn(now, stood);  // before anything asks whether one is on
		}
		// The answers to friends' hits and the deaths of the NPCs we run go first, before this frame's releases and claims:
		// a death the server reads after we let go of its NPC is taken only for a moment (NpcFates::DEATH_GRACE).
		SendFates(a_send, now);
		if (now >= nextScan) {
			nextScan = now + SCAN_EVERY;
			// What we ran and no longer have loaded: let go of.
			std::vector<Key> before;
			for (const auto& [key, owner] : owners) {
				if (owner == ourId) {
					before.push_back(key);
				}
			}
			TendPlaces(now, here);
			Scan(now);
			TendAway(a_send, now, friends);
			ForgetOldFights(now, stopped);
			// Ends seen late go first: the next one under such an id may be said in this same frame.
			while (!endedSpawns.empty()) {
				Protocol::NpcClaims ended;
				while (!endedSpawns.empty() && ended.claims.size() < Protocol::MAX_NPC_CLAIMS) {
					const auto key = endedSpawns.extract(endedSpawns.begin()).value();
					ended.claims.push_back({ key, Protocol::ClaimWhy::kGone });
					++counts.spawnsEndedLate;
					logs::info("NPCs: our spawn {:08X}, let go of before, is no more: said gone", key.id);
				}
				counts.claims += ended.claims.size();
				a_send(Protocol::Encode(ended), true);
			}
			std::vector<Protocol::NpcClaim> releases;
			for (const auto& key : before) {
				const auto made = key.spawner == ourId ? ourMade.find(key.id) : ourMade.end();
				if (made != ourMade.end() && made->second.rules.phase == MadeRules::Phase::kAsked) {
					continue;  // granted as it was said (kNpcOwners came before its answer): the answer comes next
				}
				if (!loaded.contains(key) && !away.contains(key) && !kept.contains(key) && !ourUps.contains(key)) {
					// Our spawn our engine deleted (not one of our made NPCs: those end by their kMadeGone): said gone.
					const bool deleted = made == ourMade.end() && deletedSpawns.contains(key);
					releases.push_back({ key, deleted ? Protocol::ClaimWhy::kGone : Protocol::ClaimWhy::kRelease });
					if (deleted) {
						++counts.spawnsEnded;
						logs::info("NPCs: our spawn {:08X} was deleted by our engine (its summon ended): said gone, the friends' copies of it go at once", key.id);
					}
					// A made NPC of ours we let go of (unloaded here): the server forgets it, so it is said again as it
					// loads again (a friend's game may show it by then: it is the twin of theirs then).
					if (made != ourMade.end() && made->second.rules.phase == MadeRules::Phase::kShared) {
						MadeRules::Again(made->second.rules);
					}
				}
			}
			// The ends of our made NPCs go before their releases (so the friends' copies of them go, not kept as theirs),
			// and what we say of new ones before the claims.
			deletedSpawns.clear();
			SendMades(a_send);
			// All of them now, in as many messages as it takes: a deleted one's end is known in this frame alone.
			for (std::size_t first = 0; first < releases.size(); first += Protocol::MAX_NPC_CLAIMS) {
				const auto          end = (std::min)(releases.size(), first + Protocol::MAX_NPC_CLAIMS);
				Protocol::NpcClaims some;
				some.claims.assign(releases.begin() + static_cast<std::ptrdiff_t>(first), releases.begin() + static_cast<std::ptrdiff_t>(end));
				counts.claims += some.claims.size();
				a_send(Protocol::Encode(some), true);
			}
			SendClaims(a_send, now, here, RemotePlayers::FriendStates(true), stopped);
		}
		SendOurs(a_send, now, friends);
		TendCopies(now, here);
		NoteStory();
		LandCopies(now);
		TendTakenLandings(now);
		TendCopyHealth(a_send, now);
	}

	void Clear()
	{
		Marks::LetAllGo();
		WakeAll();
		nextHomes = {};  // back at once, before their own day takes them on
		EndBorrowed();
		givenBack.clear();
		// Friends' raised bodies lie again as we go on alone; ours stay up, as their spells have them.
		for (const auto& [key, one] : stood) {
			static_cast<void>(LayStood(one));
		}
		stood.clear();
		KeepBodiesUnseen();
		theirUps.clear();
		ourUps.clear();
		wereUp.clear();
		ourDowns.clear();
		upsAsked = false;
		upsPassed = false;
		{
			std::scoped_lock l{ copyLock };
			for (auto& [key, copy] : copies) {
				TakeAwaySpawn(key, copy, "the session ended");
			}
			copies.clear();
			stoppedClock = {};
			refusalsLoggedAll = 0;
			copyByActor.clear();
			RemotePlayers::SetCopies(0);
			othersCopyIds.Assign({});
			storyCopyIds.Assign({});
			storyGuardedIds.Assign({});
			placedCopyIds.Assign({});
			followingIds.Assign({});
			othersCopyList.clear();
		}
		{
			std::scoped_lock l{ heldLock };
			held.Clear();
			nobodys.Clear();
			lifts.Clear();
			npcMoves.clear();
		}
		madeEnding.clear();
		deletedSpawns.clear();
		leftSpawns.Clear();
		endedSpawns.clear();
		// Copies of friends' made NPCs kept as ours were placed by this game: they go as copies do. Our own made NPCs stay
		// our world's (each its quest's or script's), never touched.
		const auto now = Clock::now();
		for (const auto& [id, kept] : adopted) {
			const auto actor = kept.handle.get();
			if (!actor) {
				RemotePlayers::PutBy(id, kept.base);
			} else if (actor->GetFormID() == id && !actor->IsDeleted()) {
				RemotePlayers::TakeOut(actor.get(), now);
			}
		}
		adopted.clear();
		ourMade.clear();
		theirMade.clear();
		madeToSay.clear();
		ResetLetGo(true);
		for (const auto& [id, taken] : takenLandings) {  // nobody would look again
			if (const auto actor = taken.actor.get(); actor && actor->GetFormID() == id && !actor->IsDeleted() && !actor->IsDead() && FlyStateOf(actor.get()) == RE::FLY_STATE::kLanding) {
				EndFlight(actor.get());
			}
		}
		takenLandings.clear();
		flightsLogged = 0;
		{
			std::scoped_lock l{ eventLock };
			runIds.clear();
			heard.clear();
			recording = 0;
		}
		{
			std::scoped_lock l{ fightLock };
			fights.clear();
			ourHits.clear();
			struck.clear();
		}
		loaded.clear();
		leftBehind.Clear();
		{
			std::scoped_lock l{ heldLock };
			lastKills.clear();
		}
		sequences.Clear();
		away.clear();
		places.clear();
		sentHere.clear();
		placeOwed.clear();
		owners.clear();
		active = false;
		ourId = 0;
		hostId = 0;
		health.clear();
		healthCounts = {};
		hitSeq = 0;
		answersOwed.answers.clear();
		hitApplied.clear();
		theDead.Clear();
		storyLeft.Clear();
		diedBefore.clear();
		deathsSaid.clear();
		std::scoped_lock r{ raiseLock };
		raises.Clear();
	}

	void Owners(const Protocol::NpcOwners& a_msg)
	{
		if (!active) {
			return;
		}
		std::map<Key, std::uint32_t> before;  // a full list's: who ran each before it
		if (a_msg.full) {
			before.swap(owners);
		}
		for (const auto& [key, owner] : a_msg.owners) {
			const auto it = owners.find(key);
			const auto was = it == owners.end() ? 0u : it->second;
			{
				// Changed hands (through nobody too): its copy's states start over with the next runner's next state,
				// whatever that runner numbers it (NpcRules::Feed).
				const auto old = before.find(key);
				const auto previous = a_msg.full ? (old == before.end() ? 0u : old->second) : was;
				if (previous != owner) {
					std::scoped_lock l{ copyLock };
					if (const auto copy = copies.find(key); copy != copies.end()) {
						copy->second.feed.HandsChanged();
					}
				}
			}
			if (owner == 0) {
				owners.erase(key);
				// Its next runner says its health (a dead one's copy stays dead).
				if (const auto h = health.find(key); h != health.end() && !h->second.RunnerDead()) {
					health.erase(h);
				}
				counts.released += was != 0 ? 1 : 0;
				continue;
			}
			owners[key] = owner;
			{
				// Run again (its spawner's next spawn, under the same form id): no longer gone.
				std::scoped_lock l{ copyLock };
				if (const auto copy = copies.find(key); copy != copies.end()) {
					RunAgain(copy->second);
				}
			}
			if (was == owner) {
				// a refused claim's answer: someone else runs it
				counts.refused += owner != ourId ? 1 : 0;
				continue;
			}
			++counts.granted;
			Allies::LookSoon();  // it may be a summon just made: told whose before the first blow
			if (was != 0) {
				++counts.hands;
			}
			if (owner == ourId || was == ourId) {
				if (const auto npc = loaded.find(key); npc != loaded.end()) {
					npc->second.sentGear.reset();  // the new runner's gear goes out at once
					npc->second.nextGear = {};
					npc->second.reporter.Reset();  // and its health (CopyHealth::Reporter)
				}
				logs::info("NPCs: {:08X}{} is run {} now{}", key.id, key.IsSpawn() ? std::format(" (player {}'s spawn)", key.spawner) : "",
					owner == ourId ? "here" : std::format("by player {}", owner), was != 0 ? std::format(" (was player {})", was) : "");
			}
			if (owner == ourId) {
				// Ours now: its copy, if this game showed one, is let go of; its AI runs here from where it stands, at the
				// health it shows (our hits on it still in flight stand: CopyHealth::Copy::Answer's kYours).
				health.erase(key);
				std::scoped_lock l{ copyLock };
				if (const auto copy = copies.find(key); copy != copies.end()) {
					if (copy->second.spawned && !key.IsSpawn()) {
						TakeAwaySpawn(key, copy->second, "run here now");  // our own is run, not the copy placed for a friend's
					}
					if (const auto actor = copy->second.handle.get()) {
						copyByActor.erase(actor.get());
						if (copy->second.spawned) {
							RemotePlayers::StopLegs(actor.get());
						} else if (!ourUps.contains(key)) {  // a body our spell has just raised was moved by nobody
							LetCopyGo(actor.get());
						}
					}
					copies.erase(copy);
					RemotePlayers::SetCopies(copyByActor.size());
				}
			}
		}
		// Spawns their spawner's engine deleted (protocol 45; each released above): the copy goes at once, a body too
		// (NpcRules::CopyGoes, TendCopies), and its health with it (its form id may be its spawner's next spawn's).
		for (const auto& key : a_msg.gone) {
			if (key.spawner == ourId) {
				continue;
			}
			health.erase(key);
			Minds::SpawnGone(key);
			LootSync::SpawnGone(key);
			HeldDeadKey(key);
			++counts.spawnsGone;
			std::scoped_lock l{ copyLock };
			if (const auto copy = copies.find(key); copy != copies.end()) {
				copy->second.gone = true;
				copy->second.bodyAt.reset();
				if (owners.contains(key)) {
					// The next one under its id came in the same word (a gone key is nobody's: who runs it now was granted after).
					RunAgain(copy->second);
				}
				logs::info("NPCs: player {}'s spawn {:08X} was deleted in its game (its summon ended): our copy {:08X} goes at once", key.spawner, key.id, copy->second.actorId);
			}
		}
		ResetLetGo();
	}

	void States(const Protocol::NpcStates& a_msg)
	{
		if (!active || a_msg.runner == ourId) {
			return;
		}
		const auto       now = Clock::now();
		const auto       hours = HoursNow();
		std::vector<Key> another;  // keys that are another NPC's now, by their spawner's own word
		std::unique_lock l{ copyLock };
		for (const auto& npc : a_msg.npcs) {
			if (Runs(npc.key) || (copies.size() >= Protocol::MAX_NPCS && !copies.contains(npc.key))) {
				continue;  // ours now (an old runner's last states), or too many
			}
			auto& copy = CopyOf(npc.key, a_msg.runner);
			copy.base = npc.base;
			// (a state older than the newest says nothing of whose the key is now)
			const bool newer = copy.buffer.Push(npc.state, now);
			if (newer && !npc.key.IsSpawn() && (places.size() < Protocol::MAX_NPCS || places.contains(npc.key))) {
				places[npc.key].Said(npc.state, a_msg.runner, now, hours);
			}
			if (newer && copy.holder.Said(npc.base, a_msg.runner, npc.key.spawner)) {
				copy.replace = copy.spawned;
				copy.NoBody();
				another.push_back(npc.key);
				copy.buffer.Clear();  // the old one's places
				copy.buffer.Push(npc.state, now);
			}
			copy.graph = npc.graph;
			if ((npc.state.flags & Protocol::kFlying) != 0 && !npc.graph.crash) {
				copy.flyingAt = now;
			}
			if (npc.graph.crash) {
				copy.crashAt = now;
				++copy.crashStates;
				++counts.crashStatesIn;
			}
			++counts.statesIn;
		}
		l.unlock();
		for (const auto& key : another) {
			NewHolder(key);
		}
	}

	void Actions(const Protocol::NpcActions& a_msg)
	{
		if (!active || a_msg.runner == ourId) {
			return;
		}
		const auto       now = Clock::now();
		std::scoped_lock l{ copyLock };
		for (const auto& action : a_msg.actions) {
			const auto it = copies.find(action.key);
			if (it == copies.end() || it->second.feed.runner != a_msg.runner || !NpcRules::Replayed(action.event)) {
				continue;
			}
			// Our own reaction on this copy coming back from its runner: the copy played it already (Reactions).
			if (Reactions::Echo(action.key, action.event, now)) {
				++counts.echoesSkipped;
				continue;
			}
			it->second.actions.Push(NpcRules::Event{ action.event, action.stagger }, it->second.buffer.sender.At(action.sentMs), now);
			++counts.actionsIn;
		}
	}

	void Gear(const Protocol::NpcGear& a_msg)
	{
		if (!active || a_msg.runner == ourId || a_msg.key.id == 0) {
			return;  // id 0: an NPC this game lacks (FormTranslate.h)
		}
		std::scoped_lock l{ copyLock };
		if (Runs(a_msg.key) || (copies.size() >= Protocol::MAX_NPCS && !copies.contains(a_msg.key))) {
			return;  // ours now, or too many (as States: a join's replay of the session's gear makes no more copies than states would)
		}
		auto& copy = CopyOf(a_msg.key, a_msg.runner);
		copy.gear = a_msg;
		copy.geared = false;
		copy.handRedresses = 0;
		++counts.gearIn;
	}

	void Hits(const Protocol::NpcHits& a_msg)
	{
		if (!active || a_msg.hitter == 0 || a_msg.hitter == ourId) {
			return;
		}
		const auto now = Clock::now();
		for (const auto& hit : a_msg.hits) {
			++counts.hitsIn;
			Protocol::NpcHitAnswer   answer{ .key = hit.key, .hitter = a_msg.hitter, .seq = hit.seq, .verdict = Protocol::HitVerdict::kNotHere };
			const auto               npc = Runs(hit.key) ? loaded.find(hit.key) : loaded.end();
			RE::NiPointer<RE::Actor> actor;
			if (npc != loaded.end()) {
				actor = npc->second.handle.get();
			}
			if (!actor || actor->GetFormID() != npc->second.id) {
				answersOwed.answers.push_back(answer);  // not loaded here, or not ours (an old book's): the hitter gives it back
				continue;
			}
			if (actor->IsDead()) {
				answer.verdict = Protocol::HitVerdict::kDead;
				answersOwed.answers.push_back(answer);
				continue;
			}
			// The health it took off the friend's copy, taken off this NPC's own (CopyHealth::PointsOf). The friend's stand-in
			// is its attacker (its killer when it dies of it: CopyHealth::DiesOf, of its own health here gone).
			auto&                    run = npc->second;
			RE::NiPointer<RE::Actor> hold;
			const auto               by = ActorOfPlayer(a_msg.hitter, hold);
			const auto               max = actor->GetActorValueMax(RE::ActorValue::kHealth);
			const bool               script = (hit.flags & Protocol::kHitScript) != 0;
			// (nothing of one that nothing may hurt here now: FightRules::BlowLands; the answer gives the friend's copy its health back)
			const bool               lands = FightRules::BlowLands(NativeRefusesKill(actor.get()), script);
			const auto               damage = lands ? CopyHealth::PointsOf(hit.share, hit.points, max) : 0.0f;
			// A kill no blow explains in the hitter's game (a script's, the console's), by the hitter's player only if the
			// script named them: it dies of it unless it is essential here; an essential one dies only of one whose
			// script took its protection off there (kHitLifted), and refuses any other, as Skyrim alone would only knock it
			// down. Refused, it is left as it is and the answer says it lives, so the hitter sends it no more (CopyHealth::OnScriptKill).
			// (But one a story holds that not everybody is on one side of is each world's own: theirs is dead there already.)
			const auto               storyKill = script && !hit.key.IsSpawn() ? StoryLives::OnScriptKill(QuestSync::StoryHolds(actor.get(), EssentialNow(actor.get())).whose, EssentialNow(actor.get())) : StoryLives::Word::kKills;
			if (storyKill == StoryLives::Word::kWaits) {
				answersOwed.answers.push_back(answer);  // not said yet how the players stand: as not loaded here, so it is sent again
				continue;
			}
			const auto               scriptKill = storyKill == StoryLives::Word::kLeaves ? CopyHealth::ScriptKill::kRefuse : script ? CopyHealth::OnScriptKill(actor->IsEssential(), (hit.flags & Protocol::kHitLifted) == Protocol::kHitLifted) : CopyHealth::ScriptKill::kKill;
			if (script && scriptKill == CopyHealth::ScriptKill::kRefuse) {
				if (scriptKillsRefused.fetch_add(1) < 20) {
					logs::info("NPCs: player {}'s script kill of {:08X} refused: it is essential here, and {}", a_msg.hitter, hit.key.id,
						storyKill == StoryLives::Word::kLeaves ? "a story of two sides holds it, which not everybody is on one side of" : "no script there is known to have taken its protection off");
				}
				answer.verdict = Protocol::HitVerdict::kApplied;
				answer.share = CopyHealth::LivingShare(CopyHealth::ShareOf(HealthOf(actor.get()), max));
				answersOwed.answers.push_back(answer);
				continue;
			}
			// A ghost here: it goes through, as our own player's does. The answer gives their copy its health back.
			if (ApocryphaRules::PassesThrough(actor->IsGhost(), script)) {
				if (hitsThrough.fetch_add(1) < 20) {
					logs::info("NPCs: player {}'s hit {} on {:08X} goes through it: it is a ghost here", a_msg.hitter, hit.seq, hit.key.id);
				}
				answer.verdict = Protocol::HitVerdict::kApplied;
				answer.share = CopyHealth::LivingShare(CopyHealth::ShareOf(HealthOf(actor.get()), max));
				answersOwed.answers.push_back(answer);
				continue;
			}
			const bool killing = lands && CopyHealth::DiesOf(hit.flags, HealthOf(actor.get()), damage);
			if (!killing && (hit.flags & Protocol::kHitKilling) != 0 && killsOutlived.fetch_add(1) < 20) {
				logs::info("NPCs: player {}'s killing blow {} on {:08X} ({:.1f} points) left it alive here: its own health {:.1f} of {:.1f} outlasts their copy's",
					a_msg.hitter, hit.seq, hit.key.id, damage, HealthOf(actor.get()), max);
			}
			// A kill no blow explains that named no killer is nobody's here and in every game: never the hitter's player's, whose
			// murder it would be there (CopyHealth::NobodysKills).
			const bool theirs = CopyHealth::IsHittersOwn(hit.flags);
			if (theirs) {
				run.lastHitter = a_msg.hitter;
				run.lastHitAt = now;
				TakeNobodys(run.id, now);  // a kill of nobody's the engine refused a moment ago says nothing of this one's
			} else {
				NobodyKills(run.id, now);
			}
			if ((hit.flags & Protocol::kHitKillMove) != 0) {
				run.killMoveAt = now;
				// Their kill move still plays here on it (their word came ahead of the move, which is played the stand-ins' delay
				// behind): it dies in it, once, not in the middle of it (SendFates).
				if (killing && Pairs::Held(actor.get()) && !actor->IsEssential()) {
					run.moveKill = Loaded::MoveKill{ .by = script ? 0 : a_msg.hitter, .until = PairRules::LateKillAt(now, true, now) };
					answer.verdict = Protocol::HitVerdict::kApplied;
					answer.share = 0.0f;
					answer.blow = hit.share;
					answer.flags = hit.flags;
					answersOwed.answers.push_back(answer);
					++counts.hitsApplied;
					logs::info("NPCs: player {}'s kill move {} on {:08X} plays here: it dies in it", a_msg.hitter, hit.seq, hit.key.id);
					continue;
				}
			}
			bool told = false;
			if (script && scriptKill == CopyHealth::ScriptKill::kKillEssential) {
				if (const auto why = KillEssential(actor.get(), theirs ? by : nullptr, damage); !why.empty()) {
					TakeNobodys(run.id, now);
					logs::warn("NPCs: player {}'s quest's kill of {:08X}, essential here, refused: {}", a_msg.hitter, hit.key.id, why);
					answer.verdict = Protocol::HitVerdict::kApplied;  // it lives, and nothing was taken
					answer.share = CopyHealth::LivingShare(CopyHealth::ShareOf(HealthOf(actor.get()), max));
					answersOwed.answers.push_back(answer);
					continue;
				}
			} else if (killing && (script || !actor->IsEssential())) {
				const OnWord word;  // the friend's: with no stand-in of theirs here it names no killer, and is still theirs
				ActionLog::Did("kill", actor);
				told = HitWord::Kills(actor.get(), by, hit.flags);
				actor->KillImpl(theirs ? by : nullptr, damage, true, false);  // killed first, so the friend is its killer
			}
			if (damage > 0.0f) {
				const Damage::OnWord word;          // the friend's, counted in their game
				DamageHealth(actor.get(), damage);  // an essential one goes down
			}
			if (killing && !actor->IsDead() && killsLeftAlive.fetch_add(1) < 20) {
				logs::info("NPCs: player {}'s killing blow {} on {:08X} left it alive here: health {:.1f} of {:.1f}, essential={} protected={} life state {}", a_msg.hitter,
					hit.seq, hit.key.id, HealthOf(actor.get()), max, actor->IsEssential() ? 1 : 0, actor->IsProtected() ? 1 : 0,
					static_cast<int>(actor->AsActorState()->GetLifeState()));
			}
			// An enemy of the players struck by the friend turns on them here, as it would on our player (StandInPeace::
			// TurnOn: the friend's stand-in made its combat target); its blows pass through the stand-in here, and the
			// friend's game lands them on the friend, once. Counted in `peace` (turnedOn=).
			Changes::Struck(actor.get());
			if (!told) {  // one that kills was told before it did, and not again where it left him alive
				HitWord::Landed(actor.get(), by, hit.flags);  // after what it took, as its scripts would find it
			}
			if (HitWordRules::IsStrike(hit.flags, actor->IsGhost()) && !actor->IsDead()) {
				Bosses::Struck(actor.get());
			}
			if (theirs && !actor->IsDead()) {  // no stand-in of the hitter here: counted in `peace` (turnNoStandIn=)
				StandInPeace::TurnOn(actor.get(), by);
			}
			answer.verdict = Protocol::HitVerdict::kApplied;
			answer.share = actor->IsDead() ? 0.0f : CopyHealth::LivingShare(CopyHealth::ShareOf(HealthOf(actor.get()), max));
			// What was dealt for it, for the server to pass on should this game have lost the NPC meanwhile (NpcFates::
			// RouteAnswer, protocol 44).
			answer.blow = max > 0.0f && std::isfinite(max) ? std::clamp(damage / max, 0.0f, 1.0f) : hit.share;
			answer.flags = hit.flags;
			answersOwed.answers.push_back(answer);
			hitApplied.insert(hit.key);
			if (++counts.hitsApplied <= 40 || counts.hitsApplied % 100 == 0) {
				logs::info("NPCs: player {}'s hit {} on {:08X} applied: {:.1f} of {:.1f} health taken, flags {:02X}, {} left ({} applied in all)", a_msg.hitter, hit.seq,
					hit.key.id, damage, max, hit.flags, HealthOf(actor.get()), counts.hitsApplied);
			}
		}
	}

	void HitAnswers(const Protocol::NpcHitAnswers& a_msg)
	{
		if (!active) {
			return;
		}
		for (const auto& answer : a_msg.answers) {
			if (answer.hitter != ourId) {
				continue;  // not our hit
			}
			const auto it = health.find(answer.key);  // (none: ours now, and what the copy took stands)
			const auto refusedBefore = healthCounts.refused;
			{
				std::scoped_lock l{ heldLock };
				CopyHealth::TakeAnswer(held, it != health.end() ? &it->second : nullptr, answer, Runs(answer.key), healthCounts);
			}
			// The first refusals, then one in a hundred: a refused hit is given back, which a player sees.
			if (healthCounts.refused != refusedBefore && (healthCounts.refused <= 20 || healthCounts.refused % 100 == 0)) {
				logs::info("NPCs: our hit {} on {:08X} was refused ({}): given back ({} refused in all)", answer.seq, answer.key.id, static_cast<int>(answer.verdict), healthCounts.refused);
			}
		}
	}

	void Healths(const Protocol::NpcHealths& a_msg)
	{
		if (!active || (a_msg.runner != 0 && a_msg.runner == ourId)) {
			return;
		}
		for (const auto& npc : a_msg.npcs) {
			++counts.healthsIn;
			if (Runs(npc.key) || (health.size() >= Protocol::MAX_NPCS && !health.contains(npc.key))) {
				continue;  // ours now (an old runner's last word), or too many
			}
			auto& copy = health[npc.key];
			copy.Word(npc.share);
			// It lives: the session has it dead no more (its runner raised it, or a game that raised it runs it now). A body
			// here is raised for it, the host's included (CopyHealth::Copy::SessionRaised). So is one of a life before the one its
			// cell brought back in its runner's game: no kill of the host's save's.
			if (sessionDead.contains(npc.key) || (!npc.key.IsSpawn() && SharedRolls::Back(npc.key.id))) {
				copy.SessionRaised();
			}
			theDead.Rose(npc.key);
			if (!npc.key.IsSpawn()) {
				storyLeft.Forget(npc.key.id);
				SharedRolls::Lives(npc.key.id);
			}
		}
	}

	void Deaths(const Protocol::NpcDeaths& a_msg)
	{
		if (!active || (a_msg.runner != 0 && a_msg.runner == ourId)) {
			return;
		}
		for (const auto& death : a_msg.deaths) {
			++counts.deathsIn;
			const bool news = !sessionDead.contains(death.key);
			if (!theDead.Word(death, ourId, death.key.IsSpawn() ? 0 : SharedRolls::SessionLife(death.key.id), Clock::now())) {
				continue;  // of a life that is over; or a spawn of our own: this game said it, and what lives here under its id by now is another one
			}
			if (news) {
				std::scoped_lock l{ raiseLock };
				raises.Died(death.key.id, Clock::now());
			}
			if (!death.key.IsSpawn()) {
				// Our save is the session's world: one it had dead before a friend's game said so has been dead since then.
				auto older = death;
				if (const auto own = ourId == hostId ? RE::TESForm::LookupByID<RE::Actor>(death.key.id) : nullptr;
					own && own->IsDead() && SharedRolls::LifeHere(death.key.id, true) == death.life) {
					older.ago = DeadFor(own);
				}
				if (older.ago > death.ago) {
					diedBefore.push_back(older);
				}
				SharedRolls::Died(death.key.id, death.life, (std::max)(older.ago, death.ago), false);
			}
			// A copy here dies with it (CopyHealth::Copy::Look); one we run and have alive is killed as SendClaims finds it
			// (our game ran it after its death was said: a hand-over on its way).
			if (!Runs(death.key) && (health.size() < Protocol::MAX_NPCS || health.contains(death.key))) {
				health[death.key].Died(a_msg.full);
			}
			// Whatever kill of it was held here is owed no more, loaded or not: one left over would kill it again if it is
			// raised and this game comes to run it.
			HeldDeadKey(death.key);
		}
	}

	void StageRaised(RE::FormID a_id, RE::FormID a_quest, bool a_friends, Clock::time_point a_heard)
	{
		std::scoped_lock l{ raiseLock };
		raises.Asked(a_id, a_quest, a_friends, Clock::now(), a_heard);
	}

	void NextLives()
	{
		const auto begun = SharedRolls::TakeBegun();
		if (!active) {
			return;
		}
		for (const auto& one : begun) {
			const Key key{ one.ref, 0 };
			if (one.here) {
				LootSync::NextLife(one.ref);
				wereUp.erase(key);  // the old one's fall was no death to say; the new one's is
			}
			// A body of the old one that a spell has up: a friend's lies again here, ours is up in our world alone.
			// (The actor here that showed the friend's, when our cell has just brought it back, is the new one: not laid down.)
			if (const auto it = stood.find(key); one.here && it != stood.end() && it->second.id == one.ref) {
				stood.erase(it);
				KeepBodiesUnseen();
			}
			FriendsFell(key);
			if (const auto up = ourUps.find(key); up != ourUps.end()) {
				up->second.alone = true;
				up->second.said = false;
			}
			if (!theDead.NextLife(key, one.life)) {
				continue;
			}
			++counts.nextLives;
			storyLeft.Forget(one.ref);
			// What was heard of the dead one: its runner's death would kill the living one here as its copy.
			if (const auto it = health.find(key); it != health.end() && it->second.RunnerDead()) {
				health.erase(it);
			}
			HeldDeadKey(key);
			Minds::SpawnGone(key);
			Bodies::NextLife(key);
			Guards::NextLife(key);
			{
				// A copy we placed for it is the old one's, dead or owed as a body: it goes (not from under our player's open menu), and
				// the new one gets its own. A body of our own stays where it lies.
				std::scoped_lock l{ copyLock };
				if (const auto it = copies.find(key); it != copies.end()) {
					it->second.replace = it->second.spawned;
					it->second.NoBody();
					it->second.buffer.Clear();
				}
			}
			// Its body here, if it lies here still, is said by nobody again: that death was said, and is over.
			if (const auto it = loaded.find(key); it != loaded.end()) {
				if (const auto actor = it->second.handle.get(); actor && (actor->IsDead() || Reanimated(actor.get()))) {
					it->second.aliveUnrun = false;
					it->second.deathOwed = false;
				}
			}
			logs::info("NPCs: {:08X} was dead in the session, and its cell brought it back in {}: it lives, in life {}", key.id, one.here ? "this game" : "a friend's game", one.life);
		}
	}

	void Raised(const Protocol::NpcUp& a_msg)
	{
		if (!active) {
			return;
		}
		using What = Protocol::UpWhat;
		switch (a_msg.what) {
		case What::kReads:
			upsPassed = true;
			break;
		case What::kUp:
			if (a_msg.player == ourId || a_msg.player == 0 || (!a_msg.key.IsSpawn() && a_msg.life < SharedRolls::SessionLife(a_msg.key.id))) {
				break;
			}
			if (const auto up = ourUps.find(a_msg.key); up != ourUps.end() && up->second.life == a_msg.life) {
				GiveUpOurs(a_msg.key);  // (one of an older life is another body: it stays up in our world)
			}
			if (theirUps.size() < Protocol::MAX_NPCS || theirUps.contains(a_msg.key)) {
				theirUps[a_msg.key].player = a_msg.player;
				Allies::LookSoon();
				if (health.size() < Protocol::MAX_NPCS || health.contains(a_msg.key)) {
					// Shown at that health as one that lives is; the session has it dead all the same.
					auto& copy = health[a_msg.key];
					copy.Word(a_msg.share);
					copy.SessionRaised();
				}
			}
			break;
		case What::kDown:
			if (a_msg.player != ourId) {
				FriendsFell(a_msg.key);
			}
			break;
		case What::kTaken:
			GiveUpOurs(a_msg.key);
			break;
		case What::kLives:
			if (const auto it = ourUps.find(a_msg.key); it != ourUps.end()) {
				it->second.alone = true;
				it->second.said = false;
				logs::info("NPCs: {}, up by a spell here, lives in player {}'s game: it stays up in our world only", KeyText(a_msg.key), a_msg.player);
			}
			break;
		}
	}

	namespace
	{
		// The runner's actions a copy held in a pair, or knocked down, does not play.
		void DropActions(RE::Actor* a_actor)
		{
			std::scoped_lock l{ copyLock };
			if (const auto byActor = copyByActor.find(a_actor); byActor != copyByActor.end()) {
				if (const auto it = copies.find(byActor->second); it != copies.end() && it->second.actorId == a_actor->GetFormID()) {
					heldActionsDropped.fetch_add(it->second.actions.Size(), std::memory_order_relaxed);
					it->second.actions.Clear();
					if (Pairs::Held(a_actor)) {
						it->second.handBack.Held();
					}
				}
			}
		}

		// What a copy is drawn as in this update.
		struct Drawing
		{
			Key                                 key;
			std::optional<StateBuffer::Sampled> sample;
			Gait::Step                          step;
			GaitDrive::Values                   legs;
			WaterRules::SwimTold                swimTold;
			std::optional<EngineDrive::HandBack::Left> left;  // how a pair just left it
			EngineDrive::Vec                    velocity;  // how fast its runner's path goes where it is drawn
			EngineDrive::HandBack::Shift        place;  // out of a pair it goes to its runner's place in a short while, not in one frame
			std::vector<NpcRules::Event>        events;
			bool                                runnerDrawn = false;  // its runner has its weapon, spells or fists out, as drawn now
			std::size_t                         logLeft = 0;          // its runner's events turned away it may still log
			bool                                sayFlight = false;    // a line of its flight is due
		};

		// Where and how its runner has it now. seated: it is on a mount or in furniture, and not placed. False: it is no copy that is moved.
		bool TakeDrawing(RE::Actor* a_actor, Clock::time_point now, RE::BSAnimationGraphManager* graph, bool sneaks, bool furnitureHeld, bool inFurniture, bool& seated, Drawing& drawing)
		{
			auto& [key, sample, step, legs, swimTold, left, velocity, place, events, runnerDrawn, logLeft, sayFlight] = drawing;
			std::scoped_lock l{ copyLock };
			const auto       byActor = copyByActor.find(a_actor);
			if (byActor == copyByActor.end()) {
				return false;
			}
			key = byActor->second;
			const auto it = copies.find(key);
			if (it == copies.end() || !it->second.mirror || it->second.actorId != a_actor->GetFormID()) {
				return false;
			}
			auto& copy = it->second;
			sample = copy.buffer.Sample(now);
			if (!sample) {
				return false;
			}
			if (furnitureHeld) {
				const auto p = a_actor->GetPosition();
				seated = NpcRules::FurnitureHolds(true, inFurniture, std::hypot(p.x - sample->state.x, p.y - sample->state.y, p.z - sample->state.z));
				copy.waitPlaced += seated ? 0 : 1;
			}
			if (copy.told.New(graph)) {
				copy.shown = Gait::Anew(sneaks, sample->state);
				copy.air = {};
			}
			const auto way = copy.buffer.PathVelocity(now, EngineDrive::MOST_SPEED);
			velocity = { way[0], way[1], way[2] };
			copy.air.See((sample->state.flags & Protocol::kJumping) != 0, copy.buffer.PathVelocity(now)[2]);
			step = Gait::Next(copy.shown, sample->state, sample->held, copy.air);
			if (seated) {
				step.events.clear();  // a rider's graph rides: its walk is told again once it is off
			} else {
				copy.shown = step.shown;
			}
			events = copy.actions.DueEvents(now - StateBuffer::Buffer::Delay());
			runnerDrawn = (sample->state.flags & Protocol::kWeaponDrawn) != 0;
			logLeft = NpcRules::RefusalsToLog(copy.refusalsLogged, refusalsLoggedAll, NpcRules::REFUSALS_LOGGED);
			// A flyer in the air: its graph's flight values are its runner's latest (they come with the states, and change
			// slowly next to the delay a copy is drawn at).
			if ((sample->state.flags & Protocol::kFlying) != 0 || NpcRules::HoldsDeath(copy.crashAt, std::nullopt, now)) {
				legs.flight = true;
				legs.turnDelta = Protocol::UnpackGraphValue(copy.graph.turnDelta, Protocol::GRAPH_DELTA_SCALE);
				legs.pitchDelta = Protocol::UnpackGraphValue(copy.graph.pitchDelta, Protocol::GRAPH_DELTA_SCALE);
				legs.targetSpeed = Protocol::UnpackGraphValue(copy.graph.targetSpeed, Protocol::GRAPH_SPEED_SCALE);
			}
			copy.lastDrawn = sample->state;
			copy.hasDrawn = true;
			sayFlight = (sample->state.flags & Protocol::kFlying) != 0 && now >= copy.nextFlightLog;
			if (sayFlight) {
				copy.nextFlightLog = now + FLIGHT_LOG_EVERY;
			}
			++copy.drawn;
			swimTold = copy.swimTold;
			if (!seated) {
				place = copy.handBack.Next(ActorEngine::ToVec(a_actor->GetPosition()), a_actor->GetAngleZ(), { sample->state.x, sample->state.y, sample->state.z }, sample->state.heading, now);
				left = copy.handBack.Took();
			}
			return true;
		}

		// How it follows its runner's flight, for the log. after: how fast its controller goes after the step.
		void LogFlight(RE::Actor* a_actor, const EngineDrive::Vec& velocity, const std::optional<float>& after)
		{
			const auto   controller = a_actor->GetCharController();
			std::int32_t graphState = -1;
			a_actor->GetGraphVariableInt(Name("iState"), graphState);
			logs::info("NPCs: copy {:08X} follows its runner's flight: path {:.0f} u/s, controller after the step {:.0f} u/s (its state {}, fly state {}, graph iState={})", a_actor->GetFormID(),
				velocity.Length(), after.value_or(-1.0f), controller ? static_cast<int>(std::to_underlying(controller->context.currentState)) : -1, std::to_underlying(FlyStateOf(a_actor)), graphState);
		}

		// Its AI does not run: put where its runner has it, turned its way (a flyer pitched too, and a swimmer under water).
		void PutCopy(RE::Actor* a_actor, const std::optional<StateBuffer::Sampled>& sample, const EngineDrive::HandBack::Shift& place, const EngineDrive::Vec& velocity)
		{
			a_actor->SetPosition(Numbers::Point(RE::NiPoint3{ sample->state.x + place.off.x, sample->state.y + place.off.y, sample->state.z + place.off.z }, a_actor->GetPosition(), "a copy's place"), true);  // engine-direct: its AI is held, so no step of the engine's moves it; this is the game's own placing, +6770A0
			ActorEngine::NotePlaced(a_actor, velocity);
			const float heading = sample->state.heading + place.turn;
			// Its pitch is set every frame (Gait::CopyPitch: a flyer's, a diver's, else level), so a dragon that lands or a
			// swimmer taken out of the water from under it is level at once.
			const float pitch = Gait::CopyPitch(sample->state);
			if (pitch != 0.0f) {
				a_actor->SetAngle(Numbers::Turn(RE::NiPoint3{ pitch, 0.0f, heading }, a_actor->GetAngle(), "a copy's turn"));  // engine-direct: the same, turned; placed as above, +6770A0
			} else {
				a_actor->SetHeading(Numbers::Angle(heading, a_actor->GetAngleZ(), "a copy's heading"));
				a_actor->data.angle.x = 0.0f;
			}
		}

		// Where its graph's landings, take-offs and perchings glide to. The engine's AI tells a graph before each (+6B6920, the
		// graph's TweenPosition, TweenRotation and TweenEntryDirection), and nobody tells a copy's, whose AI is held.
		void TellGlide(RE::Actor* a_actor, const std::optional<StateBuffer::Sampled>& sample)
		{
			using func_t = void (*)(RE::Actor*, const RE::NiPoint3*, const RE::NiPoint3*);
			static REL::Relocation<func_t> glideTo{ RELOCATION_ID(37033, 38061) };  // +6B6920; SE +60F970
			const auto                     at = Numbers::Point(RE::NiPoint3{ sample->state.x, sample->state.y, sample->state.z }, a_actor->GetPosition(), "where a copy's flight goes");
			const RE::NiPoint3             turn{ 0.0f, 0.0f, Numbers::Angle(sample->state.heading, a_actor->GetAngleZ(), "the way a copy's flight ends") };
			glideTo(a_actor, &at, &turn);
		}

		// Its swim as the engine's own update would make it (that update does not run for it): by the water here.
		void SwimCopy(RE::Actor* a_actor, const Key& key, const std::optional<StateBuffer::Sampled>& sample, WaterRules::SwimTold& swimTold)
		{
			const auto swam = Water::SwimPlaced(a_actor, (sample->state.flags & Protocol::kSwimming) != 0, swimTold);
			{
				std::uint64_t count = 0;
				{
					std::scoped_lock l{ copyLock };
					if (const auto it = copies.find(key); it != copies.end() && it->second.actorId == a_actor->GetFormID()) {
						it->second.swimTold = swimTold;
						count = it->second.swimTaken += swam.started || swam.stopped ? 1 : 0;
						it->second.swimRefused += swam.refused ? 1 : 0;
						it->second.swimNone += swam.none ? 1 : 0;
					}
				}
				if ((swam.started || swam.stopped) && count > 0 && count <= 2) {
					logs::info("NpcSync: copy {:08X} {} swimming (the engine's swim {} {})", a_actor->GetFormID(), swam.started ? "starts" : "stops",
						swam.started ? "start" : "stop", swam.refused ? "refused" : swam.none ? "not in the game's data" : "performed");
				}
			}
		}

		// In water: whether the engine kept it at its runner's depth (counted, not put back).
		void NoteDepth(RE::Actor* a_actor, const Key& key, const std::optional<StateBuffer::Sampled>& sample)
		{
			float      drift = 0.0f;
			const bool held = RemotePlayers::OffDepth(a_actor, sample->state, &drift);
			if ((sample->state.flags & Protocol::kSwimming) != 0) {
				std::scoped_lock l{ copyLock };
				if (const auto it = copies.find(key); it != copies.end() && it->second.actorId == a_actor->GetFormID()) {
					it->second.drift = drift;
					it->second.refloats += held ? 1 : 0;
				}
			}
		}
	}

	bool UpdateCopy(RE::Actor* a_actor, float a_delta)
	{
		const auto now = Clock::now();
		Drawing    drawing;
		auto& [key, sample, step, legs, swimTold, left, velocity, place, events, runnerDrawn, logLeft, sayFlight] = drawing;
		// A copy our player sits on is ridden here: the engine moves it until its runner hands it over (a mount goes
		// with its rider, NpcRules::Facts::ridden). A copy seated on its mount (Riding.h) is carried by the engine: not
		// placed, and its walk not told.
		if (const auto player = RE::PlayerCharacter::GetSingleton(); player && player->IsOnMount()) {
			if (RE::NiPointer<RE::Actor> rider; a_actor->GetMountedBy(rider) && rider.get() == player) {
				return false;
			}
		}
		// Getting in or out of furniture (Furniture.h), the engine's own update runs for it (its sit procedure is the AI's),
		// for a few seconds at most. In it, or waiting by furniture another actor is in, it is not placed, its walk not told.
		// The same in a paired animation played here (Pairs.h: a kill move): the engine's pairing places both actors.
		if (Furniture::Assisted(a_actor)) {
			return false;
		}
		// Its runner's actions meanwhile are dropped: they are its walk and its fight from before the pair, and played once
		// it is let go they would pull it out of the pair's end (its death, or where the pairing left it). The same knocked
		// down (Knocks.h): the engine's ragdoll and get-up place it, and its runner's own knock is played here.
		if (Pairs::Held(a_actor) || Knocks::Held(a_actor)) {
			DropActions(a_actor);
			return false;
		}
		const bool riding = Riding::Seated(a_actor);
		const bool furnitureHeld = !riding && Furniture::Held(a_actor);
		// In furniture, getting in or out as the engine has it (its sit state not normal), or only waiting by the furniture
		// its runner is in: then held only near its runner (NpcRules::FurnitureHolds).
		bool inFurniture = false;
		if (furnitureHeld) {
			const auto actorState = a_actor->AsActorState();
			inFurniture = !actorState || actorState->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal;
		}
		bool seated = riding || furnitureHeld;
		// The graph it has now: a new one once it was unloaded and loaded again.
		RE::BSTSmartPointer<RE::BSAnimationGraphManager> graph;
		a_actor->GetAnimationGraphManager(graph);
		const bool sneaks = a_actor->IsSneaking();
		if (!TakeDrawing(a_actor, now, graph.get(), sneaks, furnitureHeld, inFurniture, seated, drawing)) {
			return false;
		}
		if (left) {
			Pairs::NoteHandBack(a_actor, *left);
		}
		if (seated) {
			RemotePlayers::DriveLegs(a_actor, { .speed = step.speed, .direction = step.direction, .drawn = runnerDrawn });
			a_actor->UpdateNoAI(a_delta);
			TellCopy(a_actor, key, step, events, runnerDrawn, logLeft);
			return true;
		}
		ActionLog::Often("move", a_actor);
		const auto after = ActorEngine::NoteAfterStep(a_actor);
		if (sayFlight && flightsLogged.fetch_add(1, std::memory_order_relaxed) < FLIGHTS_LOGGED) {
			LogFlight(a_actor, velocity, after);
		}
		// Where its runner has it, and its legs its runner's.
		PutCopy(a_actor, sample, place, velocity);
		RemotePlayers::ShowMoves(a_actor, Gait::Bits(step, sample->state));
		legs.speed = step.speed;
		legs.direction = step.direction;
		legs.drawn = runnerDrawn;
		RemotePlayers::DriveLegs(a_actor, legs);
		if ((sample->state.flags & Protocol::kFlying) != 0 || Flying(a_actor)) {
			TellGlide(a_actor, sample);
		}
		if (RemotePlayers::SwimsAsMode(a_actor)) {
			SwimCopy(a_actor, key, sample, swimTold);
		}
		a_actor->UpdateNoAI(a_delta);
		NoteDepth(a_actor, key, sample);
		// Its weapon as its runner has it, before its runner's events: a swing has no way into a graph whose weapon is away.
		DrawAsRunner(a_actor, key, runnerDrawn, now);
		TellCopy(a_actor, key, step, events, runnerDrawn, logLeft);
		RemotePlayers::FinishDraw(a_actor, runnerDrawn);  // a draw or a sheathe still wanted, asked again as the game's own update would (its runner's wish)
		return true;
	}

	void Mades(const Protocol::NpcMades& a_msg)
	{
		if (!active || a_msg.sender == ourId) {
			return;
		}
		const auto now = Clock::now();
		if (a_msg.full) {
			theirMade.clear();
		}
		std::vector<Key> reused;  // a key whose made NPC was gone and is made again: the game gave a new NPC its free id
		for (const auto& made : a_msg.mades) {
			if (!made.key.IsSpawn() || made.key.spawner == ourId) {
				continue;
			}
			if (made.source.Gone()) {
				// gone from its maker's world: the copy of it here goes when it is let go of (not kept as ours)
				if (const auto it = theirMade.find(made.key); it != theirMade.end()) {
					it->second.source.flags = static_cast<std::uint8_t>(it->second.source.flags | Protocol::kMadeGone);
					++madeCounts.theirsGone;
				}
				Minds::SpawnGone(made.key);
				LootSync::SpawnGone(made.key);
				HeldDeadKey(made.key);
				continue;
			}
			if (theirMade.size() >= Protocol::MAX_NPCS && !theirMade.contains(made.key)) {
				continue;
			}
			if (const auto it = theirMade.find(made.key); it != theirMade.end() && it->second.source.Gone()) {
				reused.push_back(made.key);
				NewHolder(made.key);
			}
			theirMade[made.key] = TheirMade{ .source = made.source };
			++madeCounts.theirsHeard;
		}
		// What made a friend's NPC nobody runs and no copy shows is forgotten after a while.
		std::scoped_lock l{ copyLock };
		// A runtime id the maker's game gave again to a new NPC (the rig saw FF001090 deleted and the next placeatme get
		// it 2 s later): its copy's states are the new NPC's from here, never blended with the old one's last ones.
		for (const auto& key : reused) {
			if (const auto it = copies.find(key); it != copies.end()) {
				it->second.buffer.Clear();
				it->second.replace = it->second.spawned;
				it->second.NoBody();
				logs::info("NPCs: player {}'s made NPC {:08X} is a new one (its id given again): its copy's old states forgotten", key.spawner, key.id);
			}
		}
		for (auto it = theirMade.begin(); it != theirMade.end();) {
			if (owners.contains(it->first) || copies.contains(it->first)) {
				it->second.unusedSince.reset();
			} else if (!it->second.unusedSince) {
				it->second.unusedSince = now;
			} else if (now - *it->second.unusedSince >= MadeRules::THEIRS_KEPT) {
				it = theirMade.erase(it);
				continue;
			}
			++it;
		}
	}

	void MadeAnswers(const Protocol::NpcMadeAnswers& a_msg)
	{
		if (!active) {
			return;
		}
		const auto now = Clock::now();
		for (const auto& answer : a_msg.answers) {
			const auto it = answer.key.spawner == ourId ? ourMade.find(answer.key.id) : ourMade.end();
			if (it == ourMade.end()) {
				++madeCounts.staleAnswers;  // gone from our world meanwhile (a load, its quest done with it)
				continue;
			}
			auto& made = it->second;
			const auto was = made.rules.phase;
			if (!MadeRules::Answered(made.rules, answer, now)) {
				++madeCounts.staleAnswers;
				continue;
			}
			switch (answer.verdict) {
			case Protocol::MadeVerdict::kShared:
				if (was != MadeRules::Phase::kShared) {
					++madeCounts.shared;
					const auto& s = made.rules.source;
					logs::info("NPCs: our made NPC {:08X} ({}) is shared as our spawn", answer.key.id,
						s.ByAlias() ? std::format("quest {:08X} alias {}", s.quest, s.alias) : std::format("made of {:08X}", s.made));
				}
				break;
			case Protocol::MadeVerdict::kTwin:
				++madeCounts.twins;
				PairTwin(answer.key.id, made, answer.twin);
				break;
			case Protocol::MadeVerdict::kFull:
			case Protocol::MadeVerdict::kRefused:
				++madeCounts.waits;
				break;
			}
		}
		ResetLetGo();
	}

	void Hold(const Key& a_key, bool a_on)
	{
		if (a_on) {
			kept.insert(a_key);
		} else {
			kept.erase(a_key);
		}
	}

	void HoldCast(std::set<Key> a_cast) { casts = std::move(a_cast); }

	void Stand(const Key& a_key, bool a_on)
	{
		if (a_on) {
			standing.insert(a_key);
		} else {
			standing.erase(a_key);
		}
	}

	bool DiedFollower(std::uint32_t a_id)
	{
		const auto it = sessionDead.find(Key{ a_id, 0 });
		return it != sessionDead.end() && (it->second.flags & Protocol::kDeathFollower) != 0;
	}

	void TendHomes()
	{
		const auto now = Clock::now();
		if (now < nextHomes || !LocalPlayer::InWorld()) {
			return;
		}
		nextHomes = now + SCAN_EVERY;
		std::scoped_lock l{ homesLock };
		WakeLoaded();
		if (active || homes.homes.empty()) {
			return;
		}
		const auto ui = RE::UI::GetSingleton();
		const bool talk = ui && ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME);
		std::erase_if(homes.homes, [&](const auto& a_one) {
			const auto& [id, home] = a_one;
			PlaceRules::HomeFacts facts;
			const auto            own = RE::TESForm::LookupByID<RE::Actor>(id);
			if (own) {
				facts.now = PlaceOf(own);
				facts.gone = own->IsDeleted() || own->IsDead();
				facts.follows = own->IsPlayerTeammate();
				facts.directed = QuestSends(own);
				facts.free = !talk && FreeToGo(Key{ id, 0 }, own, now);
			}
			const auto what = PlaceRules::Returns(home, facts);
			if (what == PlaceRules::Return::kForget) {
				logs::info("NPCs: our {:08X} is not put back any more: it is home, or its own world has it elsewhere since", id);
				return true;
			}
			if (what == PlaceRules::Return::kWait) {
				return false;
			}
			if (!PutAt(own, home.at)) {
				return false;  // its cell is attached only just
			}
			logs::info("NPCs: our {:08X} is back where our own world had it, cell {:08X} world {:08X}: no session goes on", id, home.at.cell, home.at.worldspace);
			return true;
		});
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		GameThread::Part("NPCs: whose day we stopped, into a save", [&] {
			std::set<RE::FormID> stopped;
			{
				std::scoped_lock l{ stopsLock };
				stopped = stops.ForSave(restAgain);
			}
			if (!stopped.empty()) {
				const auto words = PlaceRules::WriteStops(stopped);
				if (!a_intf->OpenRecord(COSAVE_STOPS, PlaceRules::STOPS_VERSION) || !a_intf->WriteRecordData(words.data(), static_cast<std::uint32_t>(words.size() * sizeof(words[0])))) {
					logs::warn("Co-save: could not write whose day we stopped: they go on in the save itself");
					GameThread::SaveFailed();
				}
			}
		});
		std::scoped_lock l{ homesLock };
		if (homes.homes.empty()) {
			return;
		}
		const auto words = PlaceRules::WriteHomes(homes.homes);
		if (!a_intf->OpenRecord(COSAVE_HOMES, PlaceRules::HOMES_VERSION) || !a_intf->WriteRecordData(words.data(), static_cast<std::uint32_t>(words.size() * sizeof(words[0])))) {
			logs::warn("Co-save: could not write where our own NPCs stood before the session: after a load of this save they stay where it had them");
			GameThread::SaveFailed();
			return;
		}
		logs::info("Co-save: {} of our own NPCs, elsewhere for the session, are noted, to be put back", homes.homes.size());
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::vector<std::uint32_t> words;
		if (a_length % sizeof(std::uint32_t) == 0 && a_length <= (1 + PlaceRules::MOST_HOMES * PlaceRules::HOME_WORDS) * sizeof(std::uint32_t)) {
			words.resize(a_length / sizeof(std::uint32_t));
			if (a_intf->ReadRecordData(words.data(), a_length) != a_length) {
				words.clear();
			}
		}
		auto read = PlaceRules::ReadHomes(a_version, words, [&](std::uint32_t a_id) {
			RE::FormID now = 0;
			return a_intf->ResolveFormID(a_id, now) ? now : 0u;
		});
		if (!read) {
			logs::warn("Co-save: a list of our own NPCs to be put back that can't be read (version {}, {} bytes): they stay where the save has them", a_version, a_length);
			return;
		}
		logs::info("Co-save: {} of our own NPCs, elsewhere for a session, are to be put back", read->size());
		std::scoped_lock l{ homesLock };
		homes.homes = std::move(*read);  // whose day we stopped is SKNS's to say: a script may have put one of these to sleep since
	}

	void ReadStops(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::vector<std::uint32_t> words;
		if (a_length % sizeof(std::uint32_t) == 0 && a_length <= (1 + PlaceRules::MOST_STOPS) * sizeof(std::uint32_t)) {
			words.resize(a_length / sizeof(std::uint32_t));
			if (a_intf->ReadRecordData(words.data(), a_length) != a_length) {
				words.clear();
			}
		}
		const auto read = PlaceRules::ReadStops(a_version, words, [&](std::uint32_t a_id) {
			RE::FormID now = 0;
			return a_intf->ResolveFormID(a_id, now) ? now : 0u;
		});
		if (!read) {
			logs::warn("Co-save: a list of NPCs whose day we stopped that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::scoped_lock l{ stopsLock };
		for (const auto id : *read) {
			stops.Owe(id);
		}
	}

	void RevertCoSave()
	{
		std::scoped_lock l{ homesLock };
		homes.homes.clear();
		std::scoped_lock s{ stopsLock };
		stops.Forget();
		restAgain.clear();
	}

	void ForgetWorld()
	{
		Marks::LetAllGo();
		WakeAll();  // a load that is refused leaves this world standing
		nextHomes = {};
		borrowing.reset();
		givenBack.clear();
		if (!active) {
			return;
		}
		// Bodies our spells had up are down until the new world has them up again; friends' are raised again as they load.
		for (const auto& [key, up] : ourUps) {
			if (up.said) {
				ourDowns.push_back(key);
			}
		}
		ourUps.clear();
		wereUp.clear();
		stood.clear();
		KeepBodiesUnseen();
		// The load takes every actor of the old world: copies are found again in the new one (a spawn's copy placed
		// again); what we ran is let go of in the next frame (Frame's releases: none of it is loaded now).
		std::scoped_lock l{ copyLock };
		for (auto& [key, copy] : copies) {
			// No body comes back in the loaded world: what was taken from it before the save is in the save's bags, and the moves
			// asked for again are only those since (LootSync::AfterLoad), so it would lie there full.
			copy.NoBody();
			copy.asBody = false;
			copy.handle = {};
			copy.actorId = 0;
			copy.spawned = false;
			copy.twin = false;
			copy.mirror = false;
			copy.geared = false;
			copy.actions.Clear();
		}
		copyByActor.clear();
		RemotePlayers::SetCopies(0);
		othersCopyIds.Assign({});
		storyCopyIds.Assign({});
		storyGuardedIds.Assign({});
		placedCopyIds.Assign({});
		followingIds.Assign({});
		othersCopyList.clear();
		takenLandings.clear();
		madeEnding.clear();
		// Our spawns of the old world: the new one has them again, or their ids are nobody's or another's (TendLeft).
		endedSpawns.clear();
		leftSpawns.WorldGone();
		for (const auto& [key, npc] : loaded) {
			if (key.IsSpawn() && key.spawner == ourId) {
				leftSpawns.Leave(npc.id, 0, npc.asLeft);
			}
		}
		loaded.clear();
		leftBehind.Clear();
		// Our made NPCs and the copies kept as ours were the old world's: the new one's are seen and said afresh.
		ourMade.clear();
		adopted.clear();
		madeToSay.clear();
		// The new world's actors are new ones: the session's dead are killed again as they load; our hits were on the old.
		deadHere.Clear();
		++healthLooks;  // no copy of the old world lived at the last look (Copy::DiesAsCopy)
		{
			std::scoped_lock r{ raiseLock, heldLock };
			CopyHealth::WorldGone(raises, held);
			nobodys.Clear();
			lifts.Clear();
			npcMoves.clear();
			lastKills.clear();
		}
		hitApplied.clear();
		// Those away are let go of with the rest; what their runners said of the others holds in the new world too.
		away.clear();
		sentHere.clear();
		placeOwed.clear();
		for (auto& [key, word] : places) {
			const auto owner = owners.find(key);
			word.World(owner != owners.end() && owner->second != ourId);
		}
		std::scoped_lock f{ fightLock };
		ourHits.clear();
		struck.clear();
	}

	void WakeForSave()
	{
		std::set<RE::FormID> rested;
		{
			std::scoped_lock l{ stopsLock };
			rested = restAgain;  // two ways of saving may both say so
			rested.insert(stops.Now().begin(), stops.Now().end());
		}
		WakeAll();  // for as long as the save is written
		std::scoped_lock l{ stopsLock };
		restAgain = std::move(rested);
	}

	void LetRest(bool a_may)
	{
		mayRest = a_may;
	}

	void NoteStage()
	{
		stageMade.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
	}

	void BeforeSave()
	{
		Marks::LetAllGo();  // the save has what our own scripts set; a copy is given its runner's again next tick
		WakeForSave();
		// Our own body that shows a friend's raised one is saved as the body it is: loaded without them it lies dead. The bits
		// alone, for as long as the save is written (the engine's setter would have its 3D and its process follow).
		for (auto& [key, one] : stood) {
			const auto actor = one.placed ? nullptr : ActorOfStood(one);
			if (const auto state = actor ? actor->AsActorState() : nullptr; state && Reanimated(actor.get())) {
				state->actorState1.lifeState = RE::ACTOR_LIFE_STATE::kDead;  // engine-direct: for the save's writing alone, undone next frame by the engine's own setter, +693200
				one.inSave = true;
				logs::info("Save: {}, which a friend's spell has up, is written as the body it is", KeyText(key));
			}
		}
		{
			std::scoped_lock l{ copyLock };
			std::size_t      taken = 0;
			std::size_t      twins = 0;
			for (auto& [key, copy] : copies) {
				if (copy.spawned && copy.actorId != 0) {
					if (const auto body = copy.handle.get(); body && body->GetFormID() == copy.actorId && !body->IsDeleted() && (body->IsDead() || copy.bodyBack)) {
						copy.bodyAt = Read(body.get());
					}
					TakeAwaySpawn(key, copy, copy.bodyAt ? "a save is written; its body placed again after it" : "a save is written");
					++taken;
				} else if (copy.twin && copy.actorId != 0) {
					// Our own made NPC showing a friend's stays in the save as its quest's, as its own: let go of (the flags the
					// hook wrote cleared, its graph its AI's), shown again after the save. One we keep from a friend goes
					// below, as a copy does.
					if (adopted.contains(copy.actorId)) {
						if (!copy.OldBody()) {
							std::scoped_lock h{ heldLock };
							held.Away(copy.actorId, { key.id, key.spawner });  // still their NPC: its next copy owes the kill
						}
						copyByActor.erase(copy.handle.get().get());
						copy.twin = false;
						copy.handle = {};
						copy.actorId = 0;
						copy.mirror = false;
						copy.geared = false;
						continue;
					}
					if (const auto actor = copy.handle.get()) {
						LetCopyGo(actor.get());
					}
					copy.mirror = false;
					copy.actions.Clear();
					++twins;
				}
			}
			RemotePlayers::SetCopies(copyByActor.size());
			if (taken > 0 || twins > 0) {
				logs::info("Save: {} copy(ies) of other players' NPCs taken out of the world before the save; placed again after; {} of our own NPCs that show "
						   "friends' let go of for it",
					taken, twins);
			}
		}
		// Copies of friends' made NPCs kept as ours (MadeRules::LetGo::kAdopt) were placed by this game: taken out as copies
		// are (the stand-ins' save guard names them), their ends said so the friends' copies of them go too.
		const auto  now = Clock::now();
		std::size_t out = 0;
		for (const auto& [id, kept] : adopted) {
			const auto actor = kept.handle.get();
			if (!actor) {
				RemotePlayers::PutBy(id, kept.base);  // before the stand-ins' save guard, which names these too
			} else if (actor->GetFormID() == id && !actor->IsDeleted()) {
				RemotePlayers::TakeOut(actor.get(), now);
				++out;
			}
			OurIdGone(id);
			if (const auto made = ourMade.find(id); made != ourMade.end()) {
				if (MadeRules::SayGone(made->second.rules)) {
					auto source = made->second.rules.source;
					source.flags = static_cast<std::uint8_t>(source.flags | Protocol::kMadeGone);
					madeToSay.push_back({ Key{ id, ourId }, source });
					++madeCounts.gone;
				}
				ourMade.erase(made);
			}
			++madeCounts.adoptedOut;
		}
		adopted.clear();
		ResetLetGo();
		if (out > 0) {
			logs::info("Save: {} NPC(s) kept from friends who let them go taken out of the world before the save", out);
		}
	}

	namespace
	{
		std::string Spells(const std::vector<std::string_view>& a_words);  // `npcs spells` (below)

		std::string SourceText(const Protocol::MadeSource& a_s)
		{
			return std::format("{}made={:08X} pick={:08X} body={:08X} cell={:08X} ws={:08X} pos=({:.0f},{:.0f},{:.0f}){}",
				a_s.ByAlias() ? std::format("quest={:08X} alias={} ", a_s.quest, a_s.alias) : std::string{}, a_s.made, a_s.pick, a_s.body, a_s.cell, a_s.worldspace,
				a_s.x, a_s.y, a_s.z, a_s.Gone() ? " gone=1" : "");
		}

		// `npcs made`: the counts, then each NPC our game made that nobody commands (its local id, phase, the friend's it
		// shows as a twin, whether we kept it from a friend, what made it) and each friend's we heard of.
		// `npcs made quests [<from>]`: for the rig, quests that are not running, not done and do not start with the game,
		// with an alias that creates an NPC (or a leveled one) at another alias: the quest, the alias, what it creates,
		// the alias it is created at and that alias's fill type (forced=1: a fixed reference the rig can start it at).
		std::string Made(const std::vector<std::string_view>& a_words)
		{
			if (a_words.size() >= 2 && a_words[1] == "quests") {
				const auto handler = RE::TESDataHandler::GetSingleton();
				if (!handler) {
					return "error: no data";
				}
				std::size_t from = 0;
				if (a_words.size() >= 3) {
					static_cast<void>(std::from_chars(a_words[2].data(), a_words[2].data() + a_words[2].size(), from));
				}
				std::string out;
				std::size_t found = 0;
				std::size_t listed = 0;
				for (const auto quest : handler->GetFormArray<RE::TESQuest>()) {
					if (!quest || QuestFlags::Runs(*quest) || quest->IsCompleted() || quest->data.flags.any(RE::QuestFlag::kStartsEnabled)) {
						continue;
					}
					for (const auto alias : quest->aliases) {
						if (!alias || alias->GetVMTypeID() != RE::BGSRefAlias::VMTYPEID || alias->fillType != RE::BGSBaseAlias::FILL_TYPE::kCreated) {
							continue;
						}
						const auto& created = static_cast<const RE::BGSRefAlias*>(alias)->fillData.created;
						if (!created.object || (!created.object->Is(RE::FormType::NPC) && !created.object->Is(RE::FormType::LeveledNPC))) {
							continue;
						}
						const RE::BGSBaseAlias* at = nullptr;
						for (const auto other : quest->aliases) {
							if (other && other->aliasID == created.alias.alias) {
								at = other;
							}
						}
						if (found++ < from || listed >= 40) {
							continue;
						}
						++listed;
						const bool forced = at && at->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID && at->fillType == RE::BGSBaseAlias::FILL_TYPE::kForced;
						const auto ref = forced ? static_cast<const RE::BGSRefAlias*>(at)->fillData.forced.forcedRef.get() : RE::NiPointer<RE::TESObjectREFR>{};
						out += std::format(" | quest={:08X} edid={} alias={} creates={:08X} at={} atFill={} forced={} forcedRef={:08X}", quest->GetFormID(), quest->GetFormEditorID() ? quest->GetFormEditorID() : "",
							alias->aliasID, created.object->GetFormID(), created.alias.alias, at ? static_cast<int>(at->fillType.get()) : -1, forced ? 1 : 0, ref ? ref->GetFormID() : 0);
					}
				}
				return std::format("quests={}{}", found, out);
			}
			const auto& c = madeCounts;
			std::string out = std::format(
				"ours={} adopted={} theirs={} said={} shared={} twins={} waits={} paired={} unpaired={} copiesReplaced={} adoptedIn={} adoptedOut={} gone={} theirsGone={} theirsHeard={} "
				"noSource={} staleAnswers={}",
				ourMade.size(), adopted.size(), theirMade.size(), c.said, c.shared, c.twins, c.waits, c.paired, c.unpaired, c.copiesReplaced, c.adopted, c.adoptedOut, c.gone, c.theirsGone,
				c.theirsHeard, c.noSource, c.staleAnswers);
			std::size_t listed = 0;
			for (const auto& [id, made] : ourMade) {
				if (listed++ >= 40) {
					out += " | ...";
					break;
				}
				const auto& r = made.rules;
				out += std::format(" | ours local={:08X} phase={} adopted={} twin={} {}", id, MadeRules::PhaseName(r.phase), r.adopted ? 1 : 0,
					r.phase == MadeRules::Phase::kTwin ? std::format("{:08X}@{}", r.twin.id, r.twin.spawner) : std::string{ "none" }, SourceText(r.source));
			}
			listed = 0;
			for (const auto& [key, theirs] : theirMade) {
				if (listed++ >= 40) {
					out += " | ...";
					break;
				}
				out += std::format(" | theirs {:08X} spawner={} {}", key.id, key.spawner, SourceText(theirs.source));
			}
			return out;
		}

		// `npcs`: all there is to count.
		std::string DescribeAll()
		{
			std::array<std::size_t, static_cast<std::size_t>(NpcRules::Kind::kCount)> kinds{};
			std::size_t run = 0;
			for (const auto& [key, npc] : loaded) {
				++kinds[static_cast<std::size_t>(npc.kind)];
				run += Runs(key) ? 1 : 0;
			}
			std::string kindList;
			for (std::size_t i = 0; i < kinds.size(); ++i) {
				kindList += std::format("{}{}:{}", kindList.empty() ? "" : ",", NpcRules::KindName(static_cast<NpcRules::Kind>(i)), kinds[i]);
			}
			std::scoped_lock l{ copyLock };
			std::size_t      mirrored = 0;
			std::size_t      shown = 0;
			std::size_t      spawnCopies = 0;
			std::uint64_t    played = 0;
			std::uint64_t    refused = 0;
			std::uint64_t    walkRefused = 0;
			for (const auto& [key, copy] : copies) {
				mirrored += copy.mirror ? 1 : 0;
				shown += copy.actorId != 0 ? 1 : 0;
				spawnCopies += copy.spawned && copy.actorId != 0 ? 1 : 0;
				played += copy.played;
				refused += copy.refused;
				walkRefused += copy.walkRefused;
			}
			return std::format(
				"active={} loaded={} run={} owners={} copies={} shown={} mirrored={} spawnCopies={} kinds={} claims={} granted={} refused={} released={} hands={} handedInMenu={} letGo={} graphsReset={} landingsTold={} landingsForced={} takeOffsTold={} takeOffsForced={} landingsEnded={} statesSent={} statesIn={} "
				"actionsSent={} actionsIn={} echoesSkipped={} played={} refusedEvents={} walkRefused={} eventsLost={} gearSent={} gearIn={} gearMissing={} "
				"gearSkipped={} gearTakenOff={} spawnsEnded={} spawnsEndedLate={} spawnsGone={} keysReused={} spawnsPlaced={} spawnsTaken={} spawnsBack={} bodiesOpened={} bodiesClosed={} unshared={} lookDiffers={} fallbacks={}/{}/{} talkOwnAi={} recelled={} recelledMounts={} hooked={} "
				"hitsSent={} hitsApplied={} hitsRefused={} hitsLost={} givenBack={} takenBack={} hitsIn={} hitsInApplied={} ownBlowsSaid={} healthsSent={} healthsIn={} deathsSent={} "
				"deathsIn={} copyKills={} killsOnLoad={} deadRisen={} deadGivenUp={} keptDead={} sessionRaises={} nextLives={} raisesHooked={} saveKills={} revived={} healthSets={} dead={} "
				"pairActionsSent={} heldActionsDropped={} crashes={} crashStatesIn={} deathsHeld={} deathsHeldOurs={} heldKills={} killMovesLet={} deathsHeldScript={} "
				"scriptKills={} owedKillsPut={} deathsHeldEssential={} scriptKillsRefused={} scriptsKept={} made={} madeShared={} madeTwins={} madeAdopted={} hitTicks={} hitsAgain={} farSnaps={} ourCommanded={} ourCommandedOutside={} upsOurs={} upsTheirs={} upsShown={} placesTaken={} wentAway={} away={}",
				active ? 1 : 0, loaded.size(), run, owners.size(), copies.size(), shown, mirrored, spawnCopies, kindList, counts.claims, counts.granted, counts.refused, counts.released,
				counts.hands, counts.handedInMenu, counts.letGo, counts.graphsReset, counts.landingsTold, counts.landingsForced, counts.takeOffsTold, counts.takeOffsForced, counts.landingsEnded, counts.statesSent, counts.statesIn, counts.actionsSent, counts.actionsIn, counts.echoesSkipped, played, refused, walkRefused, eventsLost.load(), counts.gearSent, counts.gearIn,
				counts.gearMissing, counts.gearSkipped, counts.gearTakenOff, counts.spawnsEnded, counts.spawnsEndedLate, counts.spawnsGone, counts.keysReused, counts.spawnsPlaced, counts.spawnsTaken, counts.spawnsBack, counts.bodiesOpened, counts.bodiesClosed, counts.unshared, counts.lookDiffers, counts.fallbackSilent, counts.fallbackElsewhere,
				counts.fallbackFar, counts.fallbackTalking, counts.recelled, counts.recelledMounts, originalNotify ? 1 : 0, healthCounts.sent, healthCounts.applied, healthCounts.refused, healthCounts.lost,
				healthCounts.givenBack, healthCounts.takenBack, counts.hitsIn, counts.hitsApplied, counts.ownBlowsSaid, counts.healthsSent, counts.healthsIn, counts.deathsSent, counts.deathsIn,
				healthCounts.kills, counts.killsOnLoad, deadHere.risen, deadHere.givenUp, keptDead.load(), counts.sessionRaises, counts.nextLives, raisesHooked.load(), healthCounts.saveKills, healthCounts.revived,
				counts.healthSets, sessionDead.size(), pairActionsSent, heldActionsDropped.load(), counts.crashes, counts.crashStatesIn, deathsHeld.load(), deathsHeldOurs.load(),
				healthCounts.heldKills, deathsLetMoves.load(), deathsHeldScript.load(), healthCounts.scriptKills, owedKillsPut.load(), deathsHeldEssential.load(),
				scriptKillsRefused.load(), scriptsKept.load(), ourMade.size(), madeCounts.shared, madeCounts.twins, madeCounts.adopted, healthCounts.ticks, healthCounts.again, counts.farSnaps, counts.ourCommanded, counts.ourCommandedOutside, ourUps.size(),
				theirUps.size(), stood.size(), counts.placesTaken, counts.wentAway, away.size());
		}

		// Of one actor: how it is in the water, and hp=, its health here as a share of its most. Under copyLock.
		void DescribeBody(std::string& out, RE::Actor* actor, std::map<Key, Copy>::const_iterator copy)
		{
			// In water, as this game's engine has it: its actor state's swimming, its character controller's state (5:
			// swimming), its share under water, and whether the water holds it (Water::HeldByWater); for a copy, whether
			// its runner has it swimming.
			const auto  state = actor->AsActorState();
			const auto  controller = actor->GetCharController();
			const auto  cell = actor->GetParentCell();
			const float submerged = cell ? actor->GetSubmergedLevel(actor->GetPositionZ(), cell) : -1.0f;
			out += std::format(" swimming={} charState={} submerged={:.2f} waterRef={}", state && state->IsSwimming() ? 1 : 0,
				controller ? static_cast<int>(std::to_underlying(controller->context.currentState)) : -1, std::isfinite(submerged) ? submerged : -1.0f,
				Water::HeldByWater(actor) ? 1 : 0);
			if (copy != copies.end() && copy->second.hasDrawn) {
				out += std::format(" runnerSwims={}", (copy->second.lastDrawn.flags & Protocol::kSwimming) != 0 ? 1 : 0);
			}
			out += std::format(" hp={:.3f}", CopyHealth::ShareOf(HealthOf(actor), actor->GetActorValueMax(RE::ActorValue::kHealth)));
		}

		// Of the one asked for alone: its values.
		void DescribeValues(std::string& out, RE::Actor* actor)
		{
			// One NPC asked for: its base confidence and aggression too (the rig sets them for a fight and puts them back).
			if (const auto values = actor->AsActorValueOwner()) {
				out += std::format(" confidence={:.0f} aggression={:.0f}", values->GetBaseActorValue(RE::ActorValue::kConfidence), values->GetBaseActorValue(RE::ActorValue::kAggression));
				// and its health (the rig's combat step brings it low with the console before it is killed), essential or not
				out += std::format(" health={:.0f} max={:.0f} essential={} protected={}", values->GetActorValue(RE::ActorValue::kHealth), actor->GetActorValueMax(RE::ActorValue::kHealth),
					actor->IsEssential() ? 1 : 0, actor->IsProtected() ? 1 : 0);
			}
			// how many of its base died in this game, as it counts them (GetDeadCount): a copy's death adds none (KillPlaced)
			const auto dead = DeadCountOf(actor->GetObjectReference());
			out += std::format(" baseDead={}", dead ? *dead : 0);
			// whom it fights here: targetsUs, our player is its combat target; fought, this game's fight with it counts
			// (FIGHT_HOLD: what keeps this game's fight claim of it going; the rig's damage step holds its runner's)
			const auto target = actor->GetActorRuntimeData().currentCombatTarget.get();
			const auto player = RE::PlayerCharacter::GetSingleton();
			out += std::format(" targetsUs={} fought={}", target && target.get() == player ? 1 : 0, FoughtLately(actor->GetFormID(), Clock::now()) ? 1 : 0);
		}

		// Of a copy: its runner's states and events, and what it wears. Under copyLock.
		void DescribeCopy(std::string& out, RE::Actor* actor, std::map<Key, Copy>::const_iterator copy)
		{
			const auto& c = copy->second;
			std::string target = "none";
			std::string apart = "?";
			if (c.hasDrawn) {
				target = std::format("({:.0f},{:.0f},{:.0f})", c.lastDrawn.x, c.lastDrawn.y, c.lastDrawn.z);
				if (actor) {
					const auto p = actor->GetPosition();
					apart = std::format("{:.0f}", std::hypot(p.x - c.lastDrawn.x, p.y - c.lastDrawn.y, p.z - c.lastDrawn.z));
				}
			}
			float graphSpeed = 0.0f;
			const bool hasSpeed = actor && actor->GetGraphVariableFloat(Name("Speed"), graphSpeed);
			// played/refused: the runner's events; refusedLast: the last few of those turned away (NpcRules::RecentNames);
			// drawAsks/drawFixes: told to draw or put away as its runner has it (DrawAsRunner); walkRefused: the walk's own (Gait.h); gear: its runner's gear came,
			// geared: it was dressed; wears/left/hands/ammo/lacks: what it wears and holds, read back after (NpcRules::CheckGear),
			// and dressed=1 when that is all of it apart from what it lacks (?: not read back yet).
			std::string wears = " wears=? dressed=?";
			if (c.gear && c.geared && c.wears) {
				const auto& w = *c.wears;
				wears = std::format(" wears={}/{} leftOn={} hands={} ammo={} lacks={} dressed={}", w.matched, w.named, w.extra,
					w.right && w.left ? std::string{ "ok" } : std::format("{}/{}", w.right ? "ok" : "differs", w.left ? "ok" : "differs"), w.ammo ? "ok" : "differs", c.gearLacks,
					w.Complete(c.gearLacks) ? 1 : 0);
			}
			out += std::format(" runner={} mode={} target={} apart={} base={:08X} states={} drawn={} played={} refused={} walkRefused={}{} refusedLast={} drawAsks={} drawFixes={} gear={} geared={}{} graphSpeed={} twin={} adopted={} waitPlaced={}",
				c.feed.runner, NpcRules::ModeName(c.mode), target, apart, c.base, c.buffer.snapshots.size(), c.drawn, c.played, c.refused, c.walkRefused,
				c.lastRefused.empty() ? "" : " last=" + c.lastRefused, c.refusedRecent.Line(), c.drawFix.asks, c.drawFix.fixes, c.gear ? 1 : 0, c.geared ? 1 : 0, wears, hasSpeed ? std::format("{:.0f}", graphSpeed) : "none", c.twin ? 1 : 0, adopted.contains(c.actorId) ? 1 : 0, c.waitPlaced);
		}
	}

	std::string Describe(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "spells") {
			return Spells(words);
		}
		if (!words.empty() && words[0] == "made") {
			return Made(words);
		}
		if (!words.empty() && words[0] == "deaths") {
			const auto id = words.size() == 2 ? FormsCommand::ParseHex(words[1]) : std::nullopt;
			return id ? std::format("deaths={}", deathSink.Take(*id)) : "error: usage: npcs deaths <form id>";
		}
		if (words.empty()) {
			return DescribeAll();
		}
		std::scoped_lock l{ copyLock };
		// One line per NPC: `npcs list`, or `npcs <form id>` for one. Its local form id, who runs it, its kind, where its
		// actor is here (at=) and, for a copy, where its runner's state puts it (target=) and how far apart they are.
		const auto only = words[0] == "list" ? std::nullopt : FormId(words[0]);
		if (words[0] != "list" && !only) {
			return "error: usage: npcs [list | <form id>]";
		}
		std::set<Key> keys;
		for (const auto& [key, npc] : loaded) {
			keys.insert(key);
		}
		for (const auto& [key, copy] : copies) {
			keys.insert(key);
		}
		for (const auto& [key, one] : away) {
			keys.insert(key);
		}
		std::string out = std::format("npcs={}", keys.size());
		std::size_t listed = 0;
		for (const auto& key : keys) {
			const auto npc = loaded.find(key);
			const auto copy = copies.find(key);
			const auto gone = npc == loaded.end() ? away.find(key) : away.end();
			const auto localId = npc != loaded.end() ? npc->second.id : gone != away.end() ? gone->second.id : copy != copies.end() ? copy->second.actorId : 0;
			if (only && *only != key.id && *only != localId) {
				continue;
			}
			if (listed++ >= 60) {
				out += " | ...";
				break;
			}
			const auto owner = owners.find(key);
			const auto runner = owner == owners.end() ? 0u : owner->second;
			RE::Actor* actor = nullptr;
			if (npc != loaded.end()) {
				const auto held = npc->second.handle.get();
				actor = held && held->GetFormID() == npc->second.id ? held.get() : nullptr;
			} else if (gone != away.end()) {
				out += std::format(" | {:08X} local={:08X} owner={} role=run away=1", key.id, localId, runner);  // not loaded: nothing of its body to read
				continue;
			} else if (copy != copies.end() && copy->second.actorId != 0) {
				const auto held = copy->second.handle.get();
				actor = held && held->GetFormID() == copy->second.actorId ? held.get() : nullptr;
			}
			std::string at = "none";
			if (actor) {
				const auto p = actor->GetPosition();
				at = std::format("({:.0f},{:.0f},{:.0f})", p.x, p.y, p.z);
			}
			const auto role = runner == ourId ? "run" : copy != copies.end() && copy->second.mirror ? "copy" : runner != 0 ? "other" : "none";
			// child: a child (kind human includes children); weapon: its weapon or hands drawn; combat: in combat.
			out += std::format(" | {:08X}{} local={:08X} owner={} role={} kind={} at={} dead={} child={} weapon={} combat={}", key.id,
				key.IsSpawn() ? std::format(" spawner={}", key.spawner) : "", localId, runner, role, npc != loaded.end() ? NpcRules::KindName(npc->second.kind) : "?", at,
				actor && actor->IsDead() ? 1 : 0, actor && actor->IsChild() ? 1 : 0, actor && actor->AsActorState() && actor->AsActorState()->IsWeaponDrawn() ? 1 : 0, actor && actor->IsInCombat() ? 1 : 0);
			// hp: its health here, as a share of its most; for a copy, its runner's word and our hits on it not answered yet;
			// sessionDead: its runner said it died.
			if (actor) {
				DescribeBody(out, actor, copy);
			}
			if (const auto h = health.find(key); h != health.end()) {
				const auto word = h->second.RunnersWord();
				out += std::format(" word={} inFlight={} runnerDead={}", word ? std::format("{:.3f}", *word) : std::string{ "none" }, h->second.InFlight(), h->second.RunnerDead() ? 1 : 0);
			}
			if (const auto death = sessionDead.find(key); death != sessionDead.end()) {
				out += std::format(" sessionDead=1 killer={}", death->second.killer);
			} else {
				out += " sessionDead=0";
			}
			out += storyLeft.Has(key.id) && !key.IsSpawn() ? " storyLeft=1" : " storyLeft=0";
			if (only && actor) {
				DescribeValues(out, actor);
			}
			if (copy != copies.end()) {
				DescribeCopy(out, actor, copy);
			}
		}
		return out;
	}

	bool StaysInSave(const RE::Actor* a_actor)
	{
		std::scoped_lock l{ copyLock };
		const auto       by = copyByActor.find(const_cast<RE::Actor*>(a_actor));
		const auto       copy = by != copyByActor.end() ? copies.find(by->second) : copies.end();
		return LootRules::Waiting::StaysInSave(copy != copies.end() && copy->second.spawned,
			adopted.contains(a_actor->GetFormID()) || givenBack.contains(a_actor->GetFormID()) || (borrowing && borrowing->id == a_actor->GetFormID()));
	}

	std::uint32_t Borrow(const Protocol::NpcKey& a_key)
	{
		EndBorrowed();
		RE::NiPointer<RE::Actor> actor;
		{
			std::scoped_lock l{ copyLock };
			const auto       it = copies.find(a_key);
			if (it == copies.end() || !it->second.spawned || it->second.OldBody()) {
				return 0;
			}
			actor = it->second.handle.get();
			RE::NiPointer<RE::Actor> rider;
			if (!actor || actor->GetFormID() != it->second.actorId || actor->IsDeleted() || actor->IsDead() || !actor->Is3DLoaded() || (actor->GetMountedBy(rider) && rider)) {
				return 0;
			}
			borrowing = Borrowing{ actor->GetHandle(), it->second.actorId, it->second.placedBase, it->second.placedAt };
			copyByActor.erase(actor.get());
			LetCopyGo(actor.get());
			copies.erase(it);
			health.erase(a_key);
			{
				std::scoped_lock h{ heldLock };
				CopyHealth::IdGone(borrowing->id, held, lifts, nobodys, npcMoves);  // a kill held on the copy is not one of ours
			}
			RemotePlayers::SetCopies(copyByActor.size());
			NoteCopyIds();
		}
		BlockActivation(actor.get(), false);
		return borrowing->id;
	}

	RE::NiPointer<RE::Actor> Borrowed()
	{
		auto actor = borrowing ? borrowing->handle.get() : RE::NiPointer<RE::Actor>{};
		return actor && actor->GetFormID() == borrowing->id ? actor : RE::NiPointer<RE::Actor>{};
	}

	void EndBorrowed()
	{
		if (!borrowing) {
			return;
		}
		const auto actor = Borrowed();
		const auto was = *std::exchange(borrowing, std::nullopt);
		if (!actor) {
			RemotePlayers::PutBy(was.id, was.base);  // left with its cell: taken out if it comes back
			return;
		}
		givenBack[was.id] = was.handle;
		RemotePlayers::TakeOut(actor.get(), was.placedAt);
		logs::info("NPCs: the friend's horse {:08X} our player had is taken away", was.id);
	}

	bool TakeUp(RE::Actor* a_actor)
	{
		if (!active || !a_actor) {
			return false;
		}
		const auto id = a_actor->GetFormID();
		std::scoped_lock l{ copyLock };
		const auto       it = std::ranges::find_if(copies, [&](const auto& a_entry) { return a_entry.second.leftId == id; });
		if (it == copies.end()) {
			return false;
		}
		auto& [key, copy] = *it;
		copy.leftId = 0;
		const auto owner = owners.find(key);
		const auto told = health.find(key);
		const auto then = CopyBack::WhatThen({
			.othersRun = owner != owners.end() && owner->second != ourId,
			.over = copy.OldBody(),
			.shown = copy.actorId != 0,
			.loadOrder = NpcRules::OfLoadOrder(key),
			.runnerDead = told != health.end() && told->second.RunnerDead(),
			.bodyOwed = copy.bodyAt.has_value() || copy.bodyBack,
			.living = !a_actor->IsDead() && !a_actor->IsDisabled() && !a_actor->IsDeleted(),
		});
		if (then != CopyBack::Then::kTakeUp) {
			return false;
		}
		// As one just placed (TendCopies): it is mirrored, dressed and let go of by the same rules from here.
		BlockActivation(a_actor);
		ActorEngine::NotePlaced(a_actor);
		copy.handle = a_actor->GetHandle();
		copy.actorId = id;
		copy.spawned = true;
		copy.placedAt = Clock::now();
		copy.placedBase = a_actor->GetObjectReference() ? a_actor->GetObjectReference()->GetFormID() : 0;
		copy.geared = false;
		copy.mirror = false;
		copy.takenUp = true;
		copyByActor[a_actor] = key;
		{
			std::scoped_lock h{ heldLock };
			CopyHealth::IdGone(id, held, lifts, nobodys, npcMoves);
			held.Back(id, { key.id, key.spawner });
		}
		NoteCopyIds();
		RemotePlayers::SetCopies(copyByActor.size());
		++counts.spawnsBack;
		logs::info("NPCs: the copy {:08X} came back with its cell: it shows {} again", id, KeyText(key));
		return true;
	}

	std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> SpawnBodies()
	{
		std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> out;
		std::scoped_lock                                                   l{ copyLock };
		for (const auto& [key, copy] : copies) {
			if (copy.actorId == 0 || !copy.spawned || !key.IsSpawn() || key.spawner == ourId || copy.OldBody()) {
				continue;
			}
			if (auto actor = copy.handle.get(); actor && actor->GetFormID() == copy.actorId && !actor->IsDeleted() && actor->IsDead()) {
				out.emplace_back(key, std::move(actor));
			}
		}
		return out;
	}

	RE::NiPointer<RE::Actor> ActorOf(const Protocol::NpcKey& a_key)
	{
		{
			std::scoped_lock l{ copyLock };
			if (const auto it = copies.find(a_key); it != copies.end() && it->second.actorId != 0 && !it->second.OldBody()) {
				if (auto actor = it->second.handle.get(); actor && actor->GetFormID() == it->second.actorId) {
					return actor;
				}
			}
		}
		if (const auto it = loaded.find(a_key); it != loaded.end()) {
			if (auto actor = it->second.handle.get(); actor && actor->GetFormID() == it->second.id) {
				return actor;
			}
		}
		return {};
	}

	std::optional<Protocol::NpcKey> KeyOf(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return std::nullopt;
		}
		{
			std::scoped_lock l{ copyLock };
			if (const auto it = copyByActor.find(a_actor); it != copyByActor.end()) {
				const auto copy = copies.find(it->second);
				return copy != copies.end() && copy->second.OldBody() ? std::nullopt : std::optional{ it->second };
			}
		}
		const auto id = a_actor->GetFormID();
		const auto key = OwnKey(id);
		if (loaded.contains(key)) {
			return key;
		}
		return std::nullopt;
	}

	void FriendsEffect(const Protocol::NpcKey& a_key, std::uint32_t a_player)
	{
		if (!active || a_player == 0 || a_player == ourId || !Runs(a_key)) {
			return;
		}
		if (const auto npc = loaded.find(a_key); npc != loaded.end()) {
			npc->second.lastHitter = a_player;
			npc->second.lastHitAt = Clock::now();
		}
	}

	bool DeadInSession(const Protocol::NpcKey& a_key) { return sessionDead.contains(a_key); }

	std::uint32_t RunnerOf(const Protocol::NpcKey& a_key)
	{
		const auto it = owners.find(a_key);
		return it != owners.end() ? it->second : 0;
	}

	bool DrawnHere(RE::Actor* a_actor) { return NpcRules::OursHere(ReadOurs(a_actor)).drawn; }

	bool Mirrored(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		std::scoped_lock l{ copyLock };
		const auto       byActor = copyByActor.find(const_cast<RE::Actor*>(a_actor));
		if (byActor == copyByActor.end()) {
			return false;
		}
		const auto it = copies.find(byActor->second);
		return it != copies.end() && it->second.mirror && it->second.actorId == a_actor->GetFormID();
	}

	std::optional<Clock::time_point> SenderTime(const Protocol::NpcKey& a_key, std::uint32_t a_sentMs)
	{
		if (a_sentMs == 0) {
			return std::nullopt;
		}
		std::scoped_lock l{ copyLock };
		const auto       it = copies.find(a_key);
		return it != copies.end() ? it->second.buffer.sender.At(a_sentMs) : std::nullopt;
	}

	std::optional<Clock::time_point> NewestStateAt(const Protocol::NpcKey& a_key)
	{
		std::scoped_lock l{ copyLock };
		const auto       it = copies.find(a_key);
		// (One that died flying is followed as it falls: its states are a body's.)
		return it != copies.end() && !it->second.crashAt && !it->second.buffer.snapshots.empty() ? std::optional{ it->second.buffer.snapshots.back().stamp } : std::nullopt;
	}

	std::vector<Protocol::NpcKey> TakeDeathsSaid()
	{
		std::vector<Protocol::NpcKey> out;
		out.swap(deathsSaid);
		return out;
	}

	std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> RunActors()
	{
		std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> out;
		for (const auto& [key, npc] : loaded) {
			if (!Runs(key)) {
				continue;
			}
			if (auto actor = npc.handle.get(); actor && actor->GetFormID() == npc.id) {
				out.emplace_back(key, std::move(actor));
			}
		}
		return out;
	}

	std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> ShownActors()
	{
		std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> out;
		std::unordered_set<RE::FormID>                                     seen;
		const auto add = [&](const Key& a_key, const RE::ActorHandle& a_handle, RE::FormID a_id) {
			if (auto actor = a_handle.get(); actor && actor->GetFormID() == a_id && !actor->IsDeleted() && seen.insert(a_id).second) {
				out.emplace_back(a_key, std::move(actor));
			}
		};
		{
			std::scoped_lock l{ copyLock };
			for (const auto& [key, copy] : copies) {
				if (copy.actorId != 0) {
					add(key, copy.handle, copy.actorId);
				}
			}
		}
		for (const auto& [key, npc] : loaded) {
			add(key, npc.handle, npc.id);
		}
		return out;
	}

	bool StruckByUs(RE::FormID a_id)
	{
		std::scoped_lock l{ fightLock };
		const auto       it = struck.find(a_id);
		return it != struck.end() && Clock::now() - it->second < NpcRules::FIGHT_HOLD;
	}

	bool RunsHere(RE::Actor* a_actor)
	{
		if (!active) {
			return true;
		}
		const auto key = KeyOf(a_actor);
		const auto owner = key ? owners.find(*key) : owners.end();
		return owner != owners.end() && owner->second == ourId;
	}

	bool OthersCopy(const RE::Actor* a_actor)
	{
		return a_actor && othersCopyIds.Contains(a_actor->GetFormID());
	}

	bool Adrift(RE::Actor* a_actor)
	{
		return a_actor && followingIds.Contains(a_actor->GetFormID()) && !ElseMoves(a_actor);
	}

	bool RaisedElsewhere(const RE::Actor* a_actor)
	{
		const auto state = a_actor ? a_actor->AsActorState() : nullptr;
		return state && state->IsReanimated() && stoodIds.Contains(a_actor->GetFormID());
	}

	std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> CopyActors()
	{
		std::vector<std::tuple<Protocol::NpcKey, RE::ActorHandle, RE::FormID>> mirrored;
		{
			std::scoped_lock l{ copyLock };
			for (const auto& [key, copy] : copies) {
				if (copy.mirror && copy.actorId != 0) {
					mirrored.emplace_back(key, copy.handle, copy.actorId);
				}
			}
		}
		std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> out;
		for (const auto& [key, handle, id] : mirrored) {
			if (auto actor = handle.get(); actor && actor->GetFormID() == id) {
				out.emplace_back(key, std::move(actor));
			}
		}
		return out;
	}

	bool RefusesCopyMagic(const RE::Actor* a_caster, std::int32_t a_archetype)
	{
		const auto kind = SpellRules::JudgeCopyMagic(a_archetype);
		if (kind == SpellRules::CopyMagic::kLet || !a_caster || !refuseCopyMagic.load(std::memory_order_relaxed) || !othersCopyIds.Contains(a_caster->GetFormID())) {
			return false;
		}
		if (copyMagicRefused[static_cast<std::size_t>(kind)].fetch_add(1, std::memory_order_relaxed) == 0) {
			logs::info("NPCs: a copy's effect that would {} here was refused, the first of its kind ({:08X}; its runner's game makes the real one; counted in `npcs spells`)",
				SpellRules::CopyMagicName(kind), a_caster->GetFormID());
		}
		return true;
	}

	namespace
	{
		std::string HexOrNone(const RE::TESForm* a_form)
		{
			return std::format("{:08X}", a_form ? a_form->GetFormID() : 0u);
		}

		// `npcs spells find <aimed|self|summon|power>`: a spell of the load order of that kind, for the rig: aimed, a
		// one-handed spell cast at a target; self, a one-handed spell on its caster (a heal, a flesh spell; no summon, no
		// bound weapon); summon, one whose costliest effect conjures a creature; power, a lesser power or a power. The
		// lowest id of Skyrim.esm first.
		std::string FindSpell(std::string_view a_kind)
		{
			using RE::MagicSystem::Delivery;
			using RE::MagicSystem::SpellType;
			const auto dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return "none: no data yet";
			}
			if (a_kind != "aimed" && a_kind != "self" && a_kind != "summon" && a_kind != "power") {
				return "error: usage: npcs spells find <aimed|self|summon|power>";
			}
			RE::SpellItem* best = nullptr;
			for (const auto spell : dh->GetFormArray<RE::SpellItem>()) {
				if (!spell || std::string_view{ spell->GetName() }.empty()) {
					continue;
				}
				const auto effect = spell->GetCostliestEffectItem();
				const auto setting = effect ? effect->baseEffect : nullptr;
				if (!setting) {
					continue;
				}
				const auto archetype = static_cast<std::int32_t>(std::to_underlying(setting->GetArchetype()));
				const auto type = spell->GetSpellType();
				const auto delivery = spell->GetDelivery();
				const bool oneHand = type == SpellType::kSpell && !Gear::TwoHanded(spell);
				bool       fits = false;
				if (a_kind == "aimed") {
					fits = oneHand && delivery == Delivery::kAimed && archetype != SpellRules::kArchSummonCreature;
				} else if (a_kind == "self") {
					fits = oneHand && delivery == Delivery::kSelf && SpellRules::JudgeCopyMagic(archetype) == SpellRules::CopyMagic::kLet && archetype != SpellRules::kArchBoundWeapon;
				} else if (a_kind == "summon") {
					fits = type == SpellType::kSpell && archetype == SpellRules::kArchSummonCreature;
				} else {
					fits = (type == SpellType::kLesserPower || type == SpellType::kPower) && SpellRules::JudgeCopyMagic(archetype) == SpellRules::CopyMagic::kLet;
				}
				if (fits && (!best || spell->GetFormID() < best->GetFormID())) {
					best = spell;
				}
			}
			if (!best) {
				return std::format("none: no {} spell", a_kind);
			}
			return std::format("spell id={:08X} kind={} casting={} name=\"{}\"", best->GetFormID(), a_kind,
				best->GetCastingType() == RE::MagicSystem::CastingType::kConcentration ? "held" : "ff", best->GetName());
		}

		// `npcs spells arm <local id> <right|left|voice> <spell id | 0>`: the rig's set-up of an NPC this game runs: the
		// spell (or power, or shout for the voice) taught if it does not know it and put in that hand; 0 empties the hand
		// (or the voice) and takes back what arm taught it that it no longer holds.
		std::string Arm(const std::vector<std::string_view>& a_words)
		{
			const auto local = a_words.size() == 5 ? FormId(a_words[2]) : std::nullopt;
			const auto id = a_words.size() == 5 ? FormId(a_words[4]) : std::nullopt;
			const auto handWord = a_words.size() == 5 ? a_words[3] : std::string_view{};
			if (!local || !id || (handWord != "right" && handWord != "left" && handWord != "voice")) {
				return "error: usage: npcs spells arm <local id> <right|left|voice> <spell id | 0>";
			}
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(*local);
			const auto key = actor ? KeyOf(actor) : std::nullopt;
			if (!actor || !key || !Runs(*key)) {
				return std::format("error: {:08X} is no NPC this game runs", *local);
			}
			const bool voice = handWord == "voice";
			const auto hand = handWord == "left" ? NpcRules::Hand::kLeft : NpcRules::Hand::kRight;
			const auto holds = [&] {
				return voice ? HexOrNone(Gear::VoiceOf(actor)) : HexOrNone(actor->GetEquippedObject(hand == NpcRules::Hand::kLeft));
			};
			if (*id == 0) {
				if (voice) {
					Gear::SetVoice(actor, 0, false);
				} else if (const auto held = actor->GetEquippedObject(hand == NpcRules::Hand::kLeft); Gear::IsSpell(held)) {
					// DeselectSpell empties both hands of it: the other hand's, when it held the same, is put back.
					const bool other = actor->GetEquippedObject(hand != NpcRules::Hand::kLeft) == held;
					actor->DeselectSpell(held->As<RE::SpellItem>());
					if (other) {
						static_cast<void>(Gear::EquipOne(actor, held, hand == NpcRules::Hand::kLeft ? NpcRules::Hand::kRight : NpcRules::Hand::kLeft));
					}
				}
				std::size_t untaught = 0;
				for (auto it = armTaught.begin(); it != armTaught.end();) {
					const auto spell = it->first == actor->GetFormID() ? RE::TESForm::LookupByID<RE::SpellItem>(it->second) : nullptr;
					const bool held = spell && (actor->GetEquippedObject(false) == spell || actor->GetEquippedObject(true) == spell || Gear::VoiceOf(actor) == spell);
					if (spell && !held) {
						actor->RemoveSpell(spell);
						++untaught;
						it = armTaught.erase(it);
					} else {
						++it;
					}
				}
				return std::format("cleared {} holds={} untaught={}", handWord, holds(), untaught);
			}
			const auto form = RE::TESForm::LookupByID(*id);
			const auto spell = form && Gear::IsSpell(form) ? form->As<RE::SpellItem>() : nullptr;
			if (!spell && !(voice && form && form->Is(RE::FormType::Shout))) {
				return std::format("error: {:08X} is no spell{}", *id, voice ? ", power or shout" : "");
			}
			bool taught = false;
			if (spell && !actor->HasSpell(spell)) {
				actor->AddSpell(spell);
				armTaught.emplace(actor->GetFormID(), spell->GetFormID());
				taught = true;
			}
			if (voice) {
				if (!Gear::SetVoice(actor, *id, true)) {
					return std::format("error: the voice refused {:08X} (taught={})", *id, taught ? 1 : 0);
				}
			} else if (const auto why = Gear::EquipOne(actor, form, hand); !why.empty()) {
				return std::format("error: {} (taught={})", why, taught ? 1 : 0);
			}
			return std::format("armed {} {:08X} taught={} holds={}", handWord, *id, taught ? 1 : 0, holds());
		}

		// How many actors a stand-in or another game's NPC's copy commands here now (up: alive or raised; enabled), made as
		// the game ran (a summon) or of the load order (a raised corpse, a thrall).
		std::size_t MadeNow()
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			std::size_t n = 0;
			if (!lists) {
				return n;
			}
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& handle : *handles) {
					const auto actor = handle.get();
					if (!actor || actor->IsDisabled() || actor->IsDeleted() || !Up(actor.get())) {
						continue;
					}
					const auto by = actor->GetCommandingActor();
					n += by && SpellRules::EndsMade(MadeByOf(by.get())) ? 1 : 0;
				}
			}
			return n;
		}

		// `npcs spells [<form id>]`: the counts, then each copy that holds or should hold a spell or a voice (its runner's
		// against its own, each hand judged: SpellRules::JudgeHand), its magicka and the casts its graph played, and each
		// NPC this game runs that holds one, with the casts it said. One NPC asked for is listed whatever it holds.
		std::string Spells(const std::vector<std::string_view>& a_words)
		{
			if (a_words.size() >= 2 && a_words[1] == "find") {
				return a_words.size() == 3 ? FindSpell(a_words[2]) : "error: usage: npcs spells find <aimed|self|summon|power>";
			}
			if (a_words.size() >= 2 && a_words[1] == "arm") {
				return Arm(a_words);
			}
			if (a_words.size() >= 2 && a_words[1] == "refuse") {
				if (a_words.size() != 3 || (a_words[2] != "on" && a_words[2] != "off")) {
					return "error: usage: npcs spells refuse <on|off>";
				}
				refuseCopyMagic = a_words[2] == "on";
				return std::format("refuse={}", refuseCopyMagic ? 1 : 0);
			}
			if (a_words.size() >= 2 && a_words[1] == "knows") {
				// Whether an actor (any: the rig asks of a copy before its console teaches it) knows a spell, a power or a
				// shout, so the step takes back only what it taught.
				const auto local = a_words.size() == 4 ? FormId(a_words[2]) : std::nullopt;
				const auto id = a_words.size() == 4 ? FormId(a_words[3]) : std::nullopt;
				if (!local || !id) {
					return "error: usage: npcs spells knows <local id> <spell id>";
				}
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(*local);
				if (!actor) {
					return std::format("error: {:08X} is no actor", *local);
				}
				if (!Gear::IsMagic(*id)) {
					return std::format("error: {:08X} is no spell, power or shout", *id);
				}
				return std::format("knows={}", Gear::Knows(actor, *id) ? 1 : 0);
			}
			const auto only = a_words.size() == 2 ? FormId(a_words[1]) : std::nullopt;
			if (a_words.size() > 2 || (a_words.size() == 2 && !only)) {
				return "error: usage: npcs spells [<form id> | find <kind> | arm <local id> <right|left|voice> <spell id | 0> | knows <local id> <spell id> | refuse <on|off>]";
			}
			const auto  madeNow = MadeNow();
			std::string refused;
			for (std::size_t i = 1; i < copyMagicRefused.size(); ++i) {
				refused += std::format("{}{}:{}", refused.empty() ? "" : ",", SpellRules::CopyMagicName(static_cast<SpellRules::CopyMagic>(i)), copyMagicRefused[i].load());
			}
			std::uint64_t castsSent = 0;
			for (const auto& [key, npc] : loaded) {
				castsSent += npc.castsSent;
			}
			std::string   rows;
			std::size_t   others = 0;
			std::size_t   holding = 0;
			std::uint64_t played = 0;
			std::uint64_t turned = 0;
			std::array<std::size_t, 5> states{};
			{
				std::scoped_lock l{ copyLock };
				for (const auto& [key, copy] : copies) {
					if (!copy.othersRun || copy.actorId == 0) {
						continue;
					}
					++others;
					holding += copy.holdsMagic ? 1 : 0;
					played += copy.castsPlayed;
					turned += copy.castsRefused;
					const auto actor = copy.handle.get();
					if (!actor || actor->GetFormID() != copy.actorId) {
						continue;
					}
					const auto  gear = copy.gear.value_or(Protocol::NpcGear{});
					const auto  [right, left] = Gear::HeldObjects(actor.get());
					const auto  voice = Gear::VoiceOf(actor.get());
					const bool  spawned = copy.spawned;
					std::string hands;
					bool        magic = false;
					const auto  judge = [&](std::string_view a_name, std::uint32_t a_want, std::uint8_t a_bit, const RE::TESForm* a_held) {
						const auto held = a_held ? a_held->GetFormID() : 0u;
						const bool wantMagic = Gear::IsMagic(a_want);
						magic = magic || wantMagic || Gear::IsMagic(held);
						const auto state = SpellRules::JudgeHand(a_want, (gear.unnamed & a_bit) != 0, held, wantMagic, Gear::Knows(actor.get(), a_want), spawned);
						++states[static_cast<std::size_t>(state)];
						hands += std::format(" {}={:08X}/{:08X}:{}", a_name, a_want, held, SpellRules::HandName(state));
					};
					judge("right", gear.right, Protocol::kRightUnnamed, right);
					judge("left", gear.left, Protocol::kLeftUnnamed, left);
					judge("voice", gear.voice, Protocol::kVoiceUnnamed, voice);
					const bool asked = only && (*only == key.id || *only == copy.actorId);
					if ((!magic && !asked) || (only && !asked)) {
						continue;
					}
					const auto values = actor->AsActorValueOwner();
					rows += std::format(" | {:08X}{} local={:08X} role=copy runner={} mirror={} gear={}{} magicka={:.0f}/{:.0f} magickaBack={:.0f} castsPlayed={} castsRefused={} lastCast={}", key.id,
						key.IsSpawn() ? std::format(" spawner={}", key.spawner) : "", copy.actorId, copy.feed.runner, copy.mirror ? 1 : 0, copy.gear ? 1 : 0, hands,
						values ? values->GetActorValue(RE::ActorValue::kMagicka) : 0.0f, actor->GetActorValueMax(RE::ActorValue::kMagicka), copy.magickaBack, copy.castsPlayed,
						copy.castsRefused, copy.lastCast.empty() ? "none" : copy.lastCast);
				}
			}
			for (const auto& [key, npc] : loaded) {
				if (!Runs(key)) {
					continue;
				}
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id) {
					continue;
				}
				const bool asked = only && (*only == key.id || *only == npc.id);
				if ((only && !asked) || (!asked && !Gear::HoldsMagic(actor.get()))) {
					continue;
				}
				const auto [right, left] = Gear::HeldObjects(actor.get());
				rows += std::format(" | {:08X}{} local={:08X} role=run right={} left={} voice={} castsSent={}", key.id, key.IsSpawn() ? std::format(" spawner={}", key.spawner) : "", npc.id,
					HexOrNone(right), HexOrNone(left), HexOrNone(Gear::VoiceOf(actor.get())), npc.castsSent);
			}
			return std::format("spells copies={} holding={} hands=shown:{},lacks:{},unnamed:{},differs:{} castsPlayed={} castsRefused={} castsSent={} voicesSet={} voicesLacked={} "
							   "magickaTopUps={} refuse={} refused={} madeEnded={} madeDispelled={} madeRemoved={} madeRaised={} madeQuiet={} handRedresses={} madeNow={}{}",
				others, holding, states[static_cast<std::size_t>(SpellRules::Hand::kShown)], states[static_cast<std::size_t>(SpellRules::Hand::kLacks)],
				states[static_cast<std::size_t>(SpellRules::Hand::kUnnamed)], states[static_cast<std::size_t>(SpellRules::Hand::kDiffers)], played, turned, castsSent, counts.voicesSet,
				counts.voicesLacked, counts.magickaTopUps, refuseCopyMagic ? 1 : 0, refused, counts.madeEnded, counts.madeDispelled, counts.madeRemoved, counts.madeRaised, counts.madeQuiet, counts.handRedresses, madeNow, rows);
		}
	}

	std::string Swim()
	{
		constexpr std::size_t MAX_SWIM_LISTED = 8;
		std::size_t           swimming = 0;  // copies whose runner's newest state drawn has them swimming
		std::size_t           under = 0;
		std::size_t           shown = 0;  // ... shown swimming (their graph told so)
		std::uint64_t         taken = 0, refused = 0, refloats = 0;
		std::string           list;
		std::size_t           listed = 0;
		std::scoped_lock      l{ copyLock };
		for (const auto& [key, copy] : copies) {
			taken += copy.swimTaken;
			refused += copy.swimRefused;
			refloats += copy.refloats;
			if (!copy.hasDrawn) {
				continue;
			}
			const auto actor = copy.handle.get();
			const bool here = actor && actor->GetFormID() == copy.actorId;
			const bool runnerSwims = (copy.lastDrawn.flags & Protocol::kSwimming) != 0;
			const bool walks = !here || RemotePlayers::SwimsAsMode(actor.get());
			// Listed: each copy whose runner has it swimming, and each copy of a race that does not walk (a fish, never
			// given the engine's swim start: the rig checks swimTaken=0).
			if (!runnerSwims && walks) {
				continue;
			}
			if (runnerSwims) {
				++swimming;
				under += (copy.lastDrawn.flags & Protocol::kUnderwater) != 0 ? 1 : 0;
				shown += copy.shown.swimming ? 1 : 0;
			}
			if (listed < MAX_SWIM_LISTED) {
				// What the engine says of it: its actor state's swimming bit (SetSwimming's alone) and its character
				// controller's state (5 is swimming).
				int   engineSwimming = -1;
				int   charState = -1;
				int   waterRef = -1;
				float submerged = -1.0f;
				float gap = -1.0f;
				if (here) {
					waterRef = Water::HeldByWater(actor.get()) ? 1 : 0;
					if (const auto cell = actor->GetParentCell()) {
						const float level = actor->GetSubmergedLevel(actor->GetPositionZ(), cell);
						submerged = std::isfinite(level) ? level : -1.0f;
					}
					const auto p = actor->GetPosition();
					gap = std::hypot(p.x - copy.lastDrawn.x, p.y - copy.lastDrawn.y, p.z - copy.lastDrawn.z);
					const auto state = actor->AsActorState();
					engineSwimming = state && state->IsSwimming() ? 1 : 0;
					if (const auto controller = actor->GetCharController()) {
						charState = static_cast<int>(std::to_underlying(controller->context.currentState));
					}
				}
				list += std::format(" | copy {:08X}{} base={:08X} walks={} runnerSwims={} shown={} under={} engineSwimming={} charState={} swimTaken={} swimRefused={} swimNone={}"
									" refloats={} drift={:.0f} z={} runnerZ={:.0f} depthErr={} waterRef={} submerged={:.2f} gap={:.0f}",
					key.id, key.IsSpawn() ? std::format(" spawner={}", key.spawner) : "", copy.base, walks ? 1 : 0, runnerSwims ? 1 : 0,
					copy.shown.swimming ? "w" : "-", (copy.lastDrawn.flags & Protocol::kUnderwater) != 0 ? 1 : 0, engineSwimming, charState, copy.swimTaken,
					copy.swimRefused, copy.swimNone, copy.refloats, copy.drift, here ? std::format("{:.0f}", actor->GetPositionZ()) : "none", copy.lastDrawn.z,
					here ? std::format("{:.0f}", actor->GetPositionZ() - copy.lastDrawn.z) : "none", waterRef, submerged, gap);
				++listed;
			}
		}
		return std::format(" | copies swimming={} under={} shownSwimming={} swimTaken={} swimRefused={} refloats={}{}", swimming, under, shown, taken,
			refused, refloats, list);
	}
}
