#pragma once

#include "Protocol.h"
#include "game/CopyHealth.h"
#include "game/EngineDrive.h"
#include "game/Gait.h"
#include "game/MadeRules.h"
#include "game/NpcRules.h"
#include "game/PairRules.h"
#include "game/PeaceRules.h"
#include "game/PlaceRules.h"
#include "game/RaisedRules.h"
#include "game/SpellRules.h"
#include "game/StandInRules.h"
#include "game/StateBuffer.h"
#include "game/StoryLives.h"
#include "game/WaterRules.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// What the files of NpcSync share among themselves, and nobody else: another module asks NpcSync.h. What only one of them
// uses stays in that one.
namespace NpcSync
{
	inline namespace Parts
	{
		using Clock = std::chrono::steady_clock;
		using Key = Protocol::NpcKey;

		constexpr auto SCAN_EVERY = 250ms;   // the loaded NPCs are looked over this often
		// Skyrim.esm's keyword for people (every race a person is of has it).
		constexpr RE::FormID ACTOR_TYPE_NPC = 0x00013794;

		// One this game has loaded and shares (loaded).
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

		// One we run that went out of our loaded world by itself (away).
		struct AwayOne
		{
			RE::ActorHandle   handle;
			RE::FormID        id = 0;
			Clock::time_point nextState{};
		};

		// The copy of an NPC another game runs (copies). The hook reads it: under copyLock.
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

		// A body up here by a spell of ours (ourUps).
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

		// ... and one up by a friend's (theirUps).
		struct TheirUp
		{
			std::uint32_t                    player = 0;
			std::optional<Clock::time_point> noStatesSince;
			bool                             waitsForMenu = false;  // said once: our player looks into the body
		};

		// The actor here that shows such a one (stood).
		struct Stood
		{
			RE::ActorHandle handle;
			RE::FormID      id = 0;
			bool            placed = false;  // a copy placed for it, not our own body
			bool            unseen = false;  // our own, lying out of sight while it is elsewhere with its caster
			bool            inSave = false;  // written dead into a save: up again next frame
		};

		// Who rides a mount here (docs/DESIGN.md, "Riding"): our player or an NPC we run (kOurs), a friend's stand-in or a
		// copy of an NPC another game runs (kTheirs), or nobody (an NPC nobody runs is nobody's word).
		enum class RiddenBy
		{
			kNobody,
			kOurs,
			kTheirs,
		};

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

		// One our game made as it ran that nobody commands (ourMade).
		struct OurMade
		{
			RE::ActorHandle  handle;
			MadeRules::Ours  rules;
			bool             saidNoSource = false;  // logged once: it can't be said (no race, nowhere)
		};

		// ... and what is known of a friend's (theirMade).
		struct TheirMade
		{
			Protocol::MadeSource             source;
			std::optional<Clock::time_point> unusedSince;
		};

		// A copy of a friend's made NPC that is ours now (adopted).
		struct Adoptee
		{
			RE::ActorHandle handle;
			RE::FormID      base = 0;  // of the actor as it was placed (RemotePlayers::PutBy)
		};

		// Counts of those, for the developer channel.
		struct MadeCounts
		{
			std::uint64_t said = 0, shared = 0, twins = 0, waits = 0, paired = 0, unpaired = 0, copiesReplaced = 0, adopted = 0, adoptedOut = 0, gone = 0, theirsGone = 0,
						  theirsHeard = 0, noSource = 0, staleAnswers = 0;
		};

		// The effect that made a_made: a summon's (on its caster), or a raised corpse's or a command's (on itself). Read on
		// the main thread and used at once: never kept (the engine frees an effect as it ends).
		struct Maker
		{
			RE::ActiveEffect*          effect = nullptr;
			RE::SummonCreatureEffect* summon = nullptr;  // set when it is a summon's
		};

		// An actor a stand-in or another game's NPC's copy made here, as the scan found it: ended after the scan's loop
		// over the process lists (EndMades), never inside it.
		struct MadeOne
		{
			RE::ActorHandle    actor;
			RE::FormID         id = 0;
			RE::ActorHandle    commander;
			SpellRules::MadeBy by = SpellRules::MadeBy::kNobody;
		};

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

		// ---- NpcSync.cpp's (main thread, but where it says otherwise) ----
		extern std::atomic<bool>            active;
		extern std::uint32_t                ourId;
		extern std::uint32_t                hostId;
		extern std::map<Key, Loaded>        loaded;
		extern std::map<Key, std::uint32_t> owners;
		extern NpcRules::Sequences          sequences;
		extern std::mutex                   copyLock;
		extern std::map<Key, Copy>          copies;  // under copyLock
		extern std::unordered_map<RE::Actor*, Key> copyByActor;  // under copyLock
		extern std::atomic<std::uint64_t>   eventsLost;
		extern std::atomic<std::uint64_t>   heldActionsDropped;
		extern std::uint64_t                pairActionsSent;

		extern StoryLives::Left                   storyLeft;
		extern Counts                             counts;
		extern DeathSink                          deathSink;
		extern std::atomic<std::uint64_t>         raisesHooked, keptDead;
		extern std::atomic<std::uint32_t>         scriptsKept;

		extern std::array<std::atomic<std::uint64_t>, static_cast<std::size_t>(SpellRules::CopyMagic::kCount)> copyMagicRefused;
		extern std::atomic<bool>                                                                               refuseCopyMagic;
		extern std::set<std::pair<RE::FormID, RE::FormID>>                                                     armTaught;

		extern std::set<Key> kept, standing;  // Hold, Stand

		extern bool (*originalNotify)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&);

		const RE::BSFixedString&   Name(std::string_view a_text);
		bool                       FoughtLately(RE::FormID a_id, Clock::time_point a_now, std::optional<Clock::duration> a_stopped = std::nullopt);
		bool                       Runs(const Key& a_key);
		bool                       Up(RE::Actor* a_actor);
		std::uint16_t*             DeadCountOf(const RE::TESForm* a_base);

		std::optional<Protocol::PlayerState> Space(const RE::Actor* a_actor);
		bool                                 SameSpace(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b);
		float                                Distance(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b);
		std::optional<float>                 FromUs(const std::optional<Protocol::PlayerState>& a_at, const std::optional<Protocol::PlayerState>& a_here);
		bool                                 OverLoadedCell(const Protocol::PlayerState& a_state);
		NpcRules::OursRead                   ReadOurs(RE::Actor* a_actor);
		std::uint32_t                        BaseOf(RE::Actor* a_actor);
		bool                                 Reanimated(RE::Actor* a_actor);
		RiddenBy                             RiddenByOf(RE::Actor* a_mount, RE::PlayerCharacter* a_player);

		std::optional<Protocol::PlayerState> Read(RE::Actor* a_actor);
		Copy&                                CopyOf(const Key& a_key, std::uint32_t a_runner);  // under copyLock
		void                                 TakeAwaySpawn(const Key& a_key, Copy& a_copy, std::string_view a_why);
		void                                 LetCopyGo(RE::Actor* a_actor);
		void                                 ResetLetGo(bool a_ending = false);
		void                                 OurIdGone(RE::FormID a_id);
		void                                 HeldDeadKey(const Key& a_key);
		void                                 NewHolder(const Key& a_key);

		std::string                          KeyText(const Key& a_key);
		NpcRules::Commander                  CommanderOf(RE::Actor* a_actor, RE::PlayerCharacter* a_player);

		constexpr std::size_t                  MAX_COPY_IDS = 512;  // far above any scene's; past it, the rest are not judged (said once)
		extern PeaceRules::IdSet<MAX_COPY_IDS> othersCopyIds;
		extern PeaceRules::IdSet<MAX_COPY_IDS> storyCopyIds;
		extern PeaceRules::IdSet<MAX_COPY_IDS> storyGuardedIds;
		extern PeaceRules::IdSet<MAX_COPY_IDS> placedCopyIds;
		extern std::mutex                      raiseLock;
		extern CopyHealth::Raises              raises;  // under raiseLock

		bool                              InKillMoveWith(RE::PlayerCharacter* a_player, RE::Actor* a_actor);
		std::uint32_t                     DeadFor(RE::Actor* a_actor);
		std::optional<CopyHealth::OurHit> OurHitOn(RE::FormID a_id);
		bool                              Flying(RE::Actor* a_actor);
		void                              EndFlight(RE::Actor* a_actor);
		void                              BlockActivation(RE::Actor* a_actor, bool a_on = true);
		StoryLives::Word                  StoryWord(const Key& a_key, RE::Actor* a_actor);

		// The resurrects this thread asks for while one of these lives are ours, not a deliberate raise of the session's dead (ResurrectHook).
		class OurRaise
		{
		public:
			OurRaise();
			~OurRaise();
			OurRaise(const OurRaise&) = delete;
			OurRaise& operator=(const OurRaise&) = delete;
		};

		// ---- NpcSyncHealth.cpp's (main thread) ----
		extern std::map<Key, CopyHealth::Copy>    health;
		extern CopyHealth::Counts                 healthCounts;
		extern std::uint64_t                      healthLooks;
		extern std::map<Key, Protocol::NpcDeath>& sessionDead;
		extern std::set<Key>                      hitApplied;
		extern CopyHealth::SessionDead            theDead;
		extern CopyHealth::DeadHere&              deadHere;

		float HealthOf(RE::Actor* a_actor);
		void  SendFates(const SendFn& a_send, Clock::time_point a_now);
		void  TendCopyHealth(const SendFn& a_send, Clock::time_point a_now);
		void  ClearHealth();      // Clear's
		void  HealthWorldGone();  // ForgetWorld's

		// ---- NpcSyncKills.cpp's (main thread, but for its hooks) ----
		extern std::atomic<std::uint64_t> deathsHeld, deathsHeldOurs, deathsLetMoves, deathsHeldScript, owedKillsPut, deathsHeldEssential, scriptKillsRefused;
		// This thread kills a copy on its runner's (or the session's) word while one of these lives: the kill hook lets it through.
		class OnWord
		{
		public:
			OnWord();
			~OnWord();
			OnWord(const OnWord&) = delete;
			OnWord& operator=(const OnWord&) = delete;
		};

		RE::TESActorBase*          EssentialBase(RE::Actor* a_actor);
		bool                       NativeRefusesKill(RE::Actor* a_actor);
		bool                       EssentialNow(RE::Actor* a_actor);
		void                       NobodyKills(RE::FormID a_id, Clock::time_point a_now);
		bool                       TakeNobodys(RE::FormID a_id, Clock::time_point a_now);
		CopyHealth::HeldKills::Due LookHeld(RE::FormID a_id, bool a_canSend, Clock::time_point a_now);
		bool                       TakeNpcMove(RE::FormID a_id);
		void                       HeldDead(RE::FormID a_id);
		std::optional<bool>        OwedKill(RE::FormID a_id, bool a_dead, Clock::time_point a_now);
		void                       EndDeferredKill(RE::Actor* a_actor);
		std::string                KillEssential(RE::Actor* a_actor, RE::Actor* a_killer, float a_damage);
		void                       KillAsSaid(RE::Actor* a_actor, RE::Actor* a_by, float a_damage = 0.0f, bool a_blow = false);
		NpcRules::Kill             LastKill(RE::FormID a_id);
		void                       HeldIdGone(RE::FormID a_id, const Key* a_key = nullptr);  // these three: under copyLock or not
		void                       HeldAway(RE::FormID a_id, const Key& a_key);
		void                       HeldBack(RE::FormID a_id, const Key& a_key);
		void                       HeldSent(RE::FormID a_id, std::uint32_t a_seq, bool a_essential);
		void                       TakeAnswer(CopyHealth::Copy* a_copy, const Protocol::NpcHitAnswer& a_answer, bool a_runs);
		void                       ForgetOldKills(Clock::time_point a_now);  // TendCopyHealth's
		void                       ClearKills();                             // Clear's
		void                       KillsWorldGone();                         // ForgetWorld's
		void                       InstallKills();                           // Install's

		// ---- NpcSyncRaised.cpp's (main thread; stoodIds: any) ----
		constexpr std::size_t MAX_STOOD_IDS = 512;

		extern std::map<Key, OurUp>             ourUps;
		extern std::set<Key>                    wereUp;
		extern std::map<Key, TheirUp>           theirUps;
		extern std::map<Key, Stood>             stood;
		extern PeaceRules::IdSet<MAX_STOOD_IDS> stoodIds;

		bool          KeptOurs(const Key& a_key, RE::Actor* a_actor, bool a_placed);
		void          KeepBodiesUnseen();
		void          StandUp(const Key& a_key, RE::Actor* a_actor, bool a_placed, bool a_told);
		bool          ShowsRaised(const Key& a_key, RE::Actor* a_actor, bool a_placed, bool a_noStates, Clock::time_point a_now);
		void          FriendsFell(const Key& a_key);
		void          TendStood();        // Frame's
		void          TendOurUps(const SendFn& a_send, Clock::time_point a_now);
		void          ClearRaised();      // Clear's
		void          RaisedWorldGone();  // ForgetWorld's
		void          StoodGoForSave();   // BeforeSave's

		// ---- NpcSyncCopies.cpp's (main thread) ----
		// This thread places a copy for an NPC of the load order, or a body again: its base, and whether the scripts of that base were kept off
		// it yet (ScriptsHook).
		struct Placing
		{
			const RE::TESForm* base = nullptr;
			bool               kept = false;
		};
		extern thread_local Placing placingOurs;    // NpcSync.cpp's, for ScriptsHook
		extern bool                 scriptsHooked;  // NpcSync.cpp's

		void        NoteCopyIds();  // under copyLock
		std::string OursText(RE::FormID a_id);
		void        TendCopies(Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here);  // Frame's

		// ---- NpcSyncOurs.cpp's (main thread), and what it shares with NpcSync.cpp ----
		struct Heard
		{
			RE::FormID    id = 0;
			std::uint32_t sentMs = 0;
			std::string   event;
			std::optional<Protocol::Stagger> stagger;  // a stagger's size and way (Reactions::StaggerOf)
		};
		struct Borrowing
		{
			RE::ActorHandle   handle;
			RE::FormID        id = 0;
			RE::FormID        base = 0;
			Clock::time_point placedAt{};
		};
		constexpr std::uint64_t FLIGHTS_LOGGED = 400;
		extern std::atomic<std::uint64_t>          flightsLogged;
		extern NpcRules::LeftBehind                leftBehind;
		extern NpcRules::LeftSpawns<std::uint32_t> leftSpawns;
		extern std::set<Key>                       endedSpawns, deletedSpawns;
		extern std::optional<Borrowing>            borrowing;
		extern std::map<RE::FormID, RE::ActorHandle> givenBack;
		extern std::mutex                          eventLock;
		extern std::unordered_set<RE::FormID>      runIds;  // under eventLock
		extern std::vector<Heard>                  heard;   // under eventLock
		extern std::atomic<std::size_t>            recording;
		extern std::set<Key>                       casts;

		Key  OwnKey(RE::FormID a_id);
		bool IdHeld(RE::FormID a_id);
		float GraphFloat(RE::Actor* a_actor, std::string_view a_name, float a_default);
		void NoteFight(RE::FormID a_id, Clock::time_point a_now);
		void Scan(Clock::time_point a_now);
		void NoteStory();
		void SendClaims(const SendFn& a_send, Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here, const std::vector<Protocol::PlayerState>& a_friends,
			std::optional<Clock::duration> a_stopped);
		void SendOurs(const SendFn& a_send, Clock::time_point a_now, const std::vector<Protocol::PlayerState>& a_friends);

		// ---- NpcSyncMade.cpp's (main thread) ----
		extern std::map<RE::FormID, OurMade> ourMade;
		extern std::map<Key, TheirMade>      theirMade;
		extern std::map<RE::FormID, Adoptee> adopted;
		extern MadeCounts                    madeCounts;

		SpellRules::MadeBy MadeByOf(RE::Actor* a_commander);
		Maker              FindMaker(RE::Actor* a_made, RE::Actor* a_commander);
		void               EndMades(const std::vector<MadeOne>& a_made, Clock::time_point a_now);
		MadeRules::Seen    SeeMade(RE::Actor* a_actor, Clock::time_point a_now);
		void               TendOurMade(const std::set<RE::FormID>& a_seen, Clock::time_point a_now);
		void               SendMades(const SendFn& a_send);
		void               ForgetEndings();     // Clear's and ForgetWorld's
		void               ClearMades();        // Clear's
		void               MadesWorldGone();    // ForgetWorld's
		std::size_t        AdoptedGoForSave();  // BeforeSave's

		// ---- NpcSyncPlaces.cpp's (main thread; what the co-save reads is its own) ----
		extern std::map<Key, AwayOne>          away;
		extern std::map<Key, PlaceRules::Word> places;
		extern std::set<Key>                   sentHere;
		extern std::set<Key>                   placeOwed;

		std::optional<PlaceRules::Space> SpaceNow(RE::Actor* a_actor);
		float                            HoursNow();
		void                             GoesAway(const Key& a_key, const Loaded& a_npc);
		void                             TendAway(const SendFn& a_send, Clock::time_point a_now, const std::vector<Protocol::PlayerState>& a_friends);
		void                             SetRest(RE::FormID a_id, RE::Actor* a_actor, bool a_rest);
		void                             TendPlaces(Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here);
		void                             RestAgain();        // Frame's
		void                             WakeHomes();        // Clear's and ForgetWorld's, first
		void                             ClearPlaces();      // Clear's
		void                             PlacesWorldGone();  // ForgetWorld's
	}
}
