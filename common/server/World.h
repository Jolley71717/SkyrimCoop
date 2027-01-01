#pragma once

// The session as the server's thread has it: who is connected, and what is known of the world they share. Server::Run makes one for
// each run, in that thread, which alone uses it. Serve is its loop (common/Server.cpp); what a topic needs is a member too, in a .cpp of
// this folder. Each of these is built once more under other names by tests/CountedServer.h, where a new one is to be added.

#include "Server.h"

#include "BanList.h"
#include "DropStore.h"
#include "DuelBook.h"
#include "GroupBook.h"
#include "GuessPace.h"
#include "HouseBook.h"
#include "JoinBook.h"
#include "JoinProof.h"
#include "KeyMaker.h"
#include "LootLog.h"
#include "MapBook.h"
#include "MadeBook.h"
#include "FollowerBook.h"
#include "HorseBook.h"
#include "DragonBook.h"
#include "MindBook.h"
#include "ModLooks.h"
#include "DeathAge.h"
#include "NpcBook.h"
#include "NpcFates.h"
#include "NpcUps.h"
#include "PickupBook.h"
#include "GiftBook.h"
#include "GuardBook.h"
#include "PrintBook.h"
#include "TrapBook.h"
#include "AltarBook.h"
#include "TriggerBook.h"
#include "PuzzleBook.h"
#include "UseMarkBook.h"
#include "QuestBook.h"
#include "ApartRules.h"
#include "BodyBook.h"
#include "ObjectBook.h"
#include "QuestRuns.h"
#include "RefBook.h"
#include "RestBook.h"
#include "RideBook.h"
#include "RollBook.h"
#include "RoomBook.h"
#include "SceneBook.h"
#include "ServerVital.h"
#include "SideBook.h"
#include "SitBook.h"
#include "TalkBook.h"
#include "TickRules.h"
#include "TokenBucket.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// Where the tests put a failure in and the bench takes the time (tests/CountedServer.h, tools/server-bench): nothing at all in the
// server that ships.
#ifndef SERVER_PROBE
#	define SERVER_PROBE(...)
#endif

namespace SessionServer
{
	using Clock = std::chrono::steady_clock;
	using MT = Protocol::MessageType;
	using ServerVital::Step;

	// A connection, known by the transport it came in on and that transport's id for it.
	using PeerKey = std::pair<std::size_t, PeerId>;

	// The most bytes of what games pass to one another (ModLooks::PassedOn) that wait for one of them: past it a shape is not
	// passed on, and asked for again later. A friend with many large pieces of clothing has a few MB.
	inline constexpr std::size_t MAX_PASSED_ON = 32 * 1024 * 1024;

	// What the books say that a game is told anew after a message that failed (ServerVital::After::kToldAgain).
	enum class Again : std::uint8_t
	{
		kMade,       // what made each made NPC
		kOwners,     // who runs each NPC
		kDead,       // the dead, then those of them a spell has up
		kLevels,     // the session's level, the zones, the rolls
		kRefs,       // doors, moved pieces, puzzles
		kTriggers,
		kPickups,
		kTraps,
		kRests,      // where things and the dead lie
		kFollowers,
		kHorses,
		kMarks,
		kRoom,
		kDowns,      // who is down
		kCount
	};
	inline constexpr auto AGAINS = static_cast<std::size_t>(Again::kCount);
	inline constexpr auto AGAIN_EVERY = std::chrono::seconds(3);  // each of them, however many messages fail

	struct Peer
	{
		std::array<bool, AGAINS>              againOwed{};
		std::array<Clock::time_point, AGAINS> againNext{};
		Clock::time_point connectedAt;
		bool              joined = false;
		// Its player plays their own opening (common/ApartRules.h): it neither says nor hears anything of the world.
		bool              apart = false;
		std::uint32_t     playerId = 0;
		std::string       name;
		std::uint64_t     identity = 0;
		// Waiting for the host's answer (JoinBook): the request's number (0: not waiting), and the hello, which is gone through
		// again once the host lets them in.
		std::uint32_t             request = 0;
		// The password challenge (kChallenge): the nonce they were sent, good for one answer, and the key their answer proved.
		std::optional<JoinProof::Nonce> nonce;
		std::optional<JoinProof::Key>   proved;
		int                             challenges = 0;  // sent it
		// A hello whose proof is still to be looked at: the password's key is being made, or its place has guessed wrong too
		// often (GuessPace). Gone through again from the server's loop, the oldest first.
		struct Held
		{
			std::uint64_t             number = 0;  // in the order they came
			std::vector<std::uint8_t> hello;
			bool                      approved = false;
		};
		std::optional<Held> held;
		std::vector<std::uint8_t> hello;
		TickRules::Failures       failures;         // of the timed steps that are theirs
		bool                      letGo = false;    // these went on failing: their connection is closing
		bool                      refused = false;  // told no, and its connection is closing: nothing more is heard from it
		bool              anyState = false;
		std::uint32_t     lastSequence = 0;
		// The player's newest looks, for whoever joins after (none until the first come). Always the newest: looks are
		// state, and the last of a burst is the one that counts.
		std::optional<Protocol::PlayerLooks> looks;
		std::optional<Protocol::BlowDamage>  blows;
		// What the game's detection reads of the player (kSneakSelf), the newest, for whoever joins later. A game looks four
		// times a second at most; past the budget the newest is owed, as the looks are.
		std::optional<Protocol::SneakSelf> sneaks;
		TokenBucket                        sneakBudget{ 8.0, 5.0 };
		bool                               sneakOwed = false;
		// Looks passed on: a burst of ten, then four a second (a game sends them when its player changes clothes, or
		// what a hand holds: a sword for a bow, a spell for a torch). Past it, the newest are kept and owed: passed on from
		// the server's loop once the budget has room.
		TokenBucket looksBudget{ 10.0, 4.0 };
		bool        looksOwed = false;
		// The player's newest face, kept and passed on like the looks: a game sends it once it settles after a change (a
		// barber, a mirror, a race menu), so a burst of four, then one a second, and the newest owed past that.
		std::optional<Protocol::PlayerFace> face;
		std::vector<std::string>            plugins;  // their load order as the hello gave it: for the others' Compare mods page
		TokenBucket                         faceBudget{ 4.0, 1.0 };
		bool                                faceOwed = false;
		// What looks mods add to the player (common/ModLooks.h), kept whole, each kind's newest, for whoever joins later;
		// the parts still coming in; and what this game is still to be sent of the others', a part at a time behind all else.
		// Parts in: a burst of 256, then 64 a second (a game sends 32 a second): past it the run is dropped, said once.
		std::array<ModLooks::Shared, Protocol::MOD_LOOK_KINDS>      modLooks;
		std::array<ModLooks::Assembler, Protocol::MOD_LOOK_KINDS>   modLooksIn;
		ModLooks::Outbox                                            modLooksOut;
		TokenBucket                                                 modLookBudget{ 256.0, 64.0 };
		TokenBucket                                                 modLookPace{ 2.0, 32.0 };
		bool                                                        toldModLooksDropped = false;
		// The player's newest status (health, travel, the way in on the map: kPlayerStatus), kept and passed on like the face: a game
		// sends it when it changes, at most a few a second (MarkerRules::Worth), so a burst of eight, then four a second, and
		// the newest owed past that.
		std::optional<Protocol::PlayerStatus> status;
		TokenBucket                           statusBudget{ 8.0, 4.0 };
		bool                                  statusOwed = false;
		// The player's level and whether its game rolls the session's way (kMyLevel); 0: not heard yet. Its rolls and zones: a
		// burst of 256 messages (a host's save can hold every zone, a game that walks into a city rolls dozens at once), then
		// 16 a second; past it dropped (said once, counted): every other game rolls the same by itself.
		std::uint16_t rollLevel = 0;
		TokenBucket   rollBudget{ 256.0, 16.0 };
		std::uint64_t rollsDropped = 0;
		// Trips passed on (kTrip): a burst of 4, then one every 2 s. Past it a trip is dropped: an offer to follow is for
		// then, and no player fast travels that often.
		TokenBucket tripBudget{ 4.0, 0.5 };
		std::uint64_t tripsDropped = 0;
		// The waiting room of a new game together (kRoomWord, kRoomStart): a player presses ready, the host start. A burst
		// of 8, then 2 a second; past it a word is dropped (a game says its state again when it changes).
		TokenBucket roomBudget{ 8.0, 2.0 };
		// New names (kName): a game says one at most every 5 s; past the budget dropped.
		TokenBucket nameBudget{ 4.0, 0.25 };
		// Bring my friends (kBring): asks to all, a burst of 3 then one every 5 s (a game waits 10 s between its own);
		// answers to one asker, a burst of 8 then 2 a second. Past either dropped.
		TokenBucket bringAskBudget{ 3.0, 0.2 };
		TokenBucket bringAnswerBudget{ 8.0, 2.0 };
		std::uint64_t bringsDropped = 0;
		// NPCs taken from another game for our player's effect (ClaimWhy::kChange): a burst of 6, then one every 2 s (a staff is
		// not cast faster at new ones for long). Past it refused: the effect is lost.
		TokenBucket changeBudget{ 6.0, 0.5 };
		// Raised dead (kNpcUp): whether this game reads them, and its words that one is up or of its health: a burst of 64, then
		// 32 a second (four a second of each at most). Past it dropped; that one fell is always taken.
		bool        readsUps = false;
		TokenBucket upBudget{ 64.0, 32.0 };
		// What it says of its own opening, a budget for each kind (ApartRules::CARRIED), where in it it last was, and when its place
		// is due for those elsewhere in theirs.
		std::vector<TokenBucket>    openingBudgets = [] {
			std::vector<TokenBucket> out;
			for (const auto& kind : ApartRules::CARRIED) {
				out.emplace_back(kind.burst, kind.perSecond);
			}
			return out;
		}();
		std::optional<std::uint8_t> openingPlace;
		TokenBucket                 openingWhere{ ApartRules::WHERE_BURST, ApartRules::WHERE_PER_SECOND };
		std::uint64_t openingsDropped = 0;
		// Pings passed on (kPing): of the moment, so past the budget dropped (said once).
		TokenBucket   pingBudget{ Protocol::PING_BURST, Protocol::PING_PER_SECOND };
		std::uint64_t pingsDropped = 0;
		// Words about them (kPingWord): of the last ping passed on alone, so none of one the others did not get.
		TokenBucket pingWordBudget{ Protocol::PING_WORD_BURST, Protocol::PING_WORDS_PER_SECOND };
		bool        pingPassed = false;  // the last ping they sent went to the others, and they have not taken it away
		std::set<std::uint32_t> pingAnswered;  // who said that they are on their way to it
		// The player's own custom map marker (kWaypoint; worldspace 0: none), kept for whoever joins and passed on like the
		// status: the same again is not, and past the budget the newest is owed.
		Protocol::Waypoint waypoint;
		TokenBucket        waypointBudget{ Protocol::WAYPOINT_BURST, Protocol::WAYPOINT_PER_SECOND };
		bool               waypointOwed = false;
		// Heartbeats answered: a burst of twenty, then ten a second (the game sends a few a second at most).
		TokenBucket heartbeats{ 20.0, 10.0 };
		// Doors and mechanisms (docs/DESIGN.md, "Doors, locks and mechanisms"): reports of a reference's state, a burst of
		// 32 then 8 a second (a game paces each reference itself: src/game/RefRules.h); uses of a mechanism, 8 then 4 a
		// second (a player pulls a lever by hand); asks for every kept state again, 2 then one in 5 s (one per load).
		// A report past its budget is answered "busy" (kRefRefused), and the game reports it again later; an ask past
		// its budget is owed, and answered from the server's loop once the budget has room.
		TokenBucket refBudget{ 32.0, 8.0 };
		TokenBucket actBudget{ 8.0, 4.0 };
		TokenBucket askBudget{ 2.0, 0.2 };
		bool        asksOwed = false;
		std::uint64_t refsDropped = 0;  // past the budget: said once in the log, counted after
		std::uint64_t actsDropped = 0;
		// Quests (docs/DESIGN.md, "Quests"): batches of entries, a burst of 64 then 8 a second (the host's game says its
		// whole world at its welcome and after a load, a few dozen batches; play makes a few a minute). A batch past its
		// budget is answered busy, entry by entry, and the game sends it again later. Asks for every kept entry again, as
		// for doors.
		TokenBucket questBudget{ 64.0, 8.0 };
		// The host's world (kQuestWorld) goes at once: up to 1024 batches (65536 entries: a long game's world, its ended
		// quests too, is a few thousand), then 8 a second; past it, busy as ever. Only the host's game says it.
		TokenBucket questWorldBudget{ 1024.0, 8.0 };
		// The host's resets this game has not said it heard (kQuestResetSeen): its quest reports are dropped until then.
		std::uint32_t questResetsOwed = 0;
		// How many of those until the last one that came with another world: its walks into trigger areas are dropped until
		// then. A reset of the same world (an older save of it) leaves its areas as they are.
		std::uint32_t worldResetsOwed = 0;
		std::uint64_t questsStale = 0;
		// What its mods' quests look like (kQuestPlan): said once at its welcome, a few messages; past it dropped.
		TokenBucket questPlanBudget{ 128.0, 1.0 };
		bool        toldPlanApart = false;
		bool        toldRulesNotHost = false;
		// The side its world is on in the stories with two (kOwnSides): at its welcome, a load, an oath. Past it dropped: the
		// game says the whole of it again with its next word.
		TokenBucket sideBudget{ 32.0, 1.0 };
		bool        toldSidesNotHost = false;
		TokenBucket sideAskBudget{ 8.0, 0.1 };  // ... and it is about to choose: a few stages of a whole game; past it dropped
		TokenBucket questAskBudget{ 2.0, 0.2 };
		bool        questAsksOwed = false;
		std::uint64_t questsDropped = 0;
		// Quest runs (docs/DESIGN.md, "Quests", "Runs and aliases"): the host's game alone says them, one per quest
		// started, a few with its snapshot, and again when an alias changes; past a burst of 512 then 64 a second one is
		// dropped (said once, counted): a game saying more is broken, not busy.
		TokenBucket runBudget{ 512.0, 64.0 };
		TokenBucket friendRunBudget{ 32.0, 1.0 };  // the quests a friend's game asks the host's to start
		std::uint64_t runsDropped = 0;
		// Quest rewards (docs/DESIGN.md, "Quests", "Rewards"): a conversation gives a few items at most; a burst of 32 then
		// one a second, past it dropped (said once, counted): a game saying more is broken, not generous.
		TokenBucket rewardBudget{ 32.0, 1.0 };
		std::uint64_t rewardsDropped = 0;
		std::uint64_t rewardsStale = 0;  // said before its game heard the host's reset
		std::uint64_t giftsStale = 0;    // ... of a quest's object
		bool          toldNotRunHost = false;
		bool toldNotRecordHost = false;  // ... and that its world's record is ignored
		// The clock (docs/DESIGN.md, "Time and weather"): every game says its own every 5 s and on a change; only the
		// clock owner's is passed on, a burst of 4 then one a second. Past the budget the newest is kept and owed, as looks.
		Clock::time_point joinedAt{};
		TokenBucket       clockBudget{ 4.0, 1.0 };
		bool              clockOwed = false;
		bool              toldNotClockOwner = false;
		// Loot (docs/DESIGN.md, "Containers and loot"): batches of moves, a burst of 64 then 16 a second (a Take All is one
		// or two batches; play makes a few a minute). A batch past its budget is answered busy, move by move, and the game
		// sends it again later. Asks for the moves from a number (a welcome, a load): 4 then one in 2 s; one past its
		// budget is owed (the newest kept) and answered from the server's loop once the budget has room.
		TokenBucket                         lootBudget{ 64.0, 16.0 };
		TokenBucket                         lootAskBudget{ 4.0, 0.5 };
		TokenBucket                         houseBudget{ 8.0, 2.0 };
		std::optional<Protocol::HouseClaim> housesOwed;  // its newest word on its houses, past that budget
		bool                                housesHeard = false;  // it has said its player's houses since it came
		std::vector<std::uint8_t>           housesSaid;  // the rights last told to it (kHouseRights)
		Houses::Book::Refusals              claimsRefused;  // of its last word, what was not taken
		bool                                toldClosed = false;
		std::optional<Protocol::LootAsk>    lootAskOwed;
		std::uint64_t                       lootDropped = 0;
		// Dropped items (docs/DESIGN.md, "Dropped items"): reports, a burst of 32 then 4 a second (a player drops by hand);
		// one past its budget is refused, and the item stays its dropper's own. Claims are not budgeted: a claim lost
		// would leave an item in two worlds or none, and each answers one item. Records (a welcome, a load) 4 then one in
		// 2 s; one past its budget is owed (the newest kept) and answered from the server's loop once there is room.
		TokenBucket                         dropBudget{ 32.0, 4.0 };
		TokenBucket                         dropRecordBudget{ 4.0, 0.5 };
		std::optional<Protocol::DropRecord> dropRecordOwed;
		std::optional<Protocol::DropsSaved> dropsSavedOwed;  // said after that record: told once it has been gone through
		std::uint64_t                       dropsRefused = 0;
		// A friend's weather magic asked of the clock owner (kWeatherAsk): a burst of 4, then one every 2 s. A release is
		// never dropped (one follows each held ask at most), so the owner is never left holding a friend's weather.
		TokenBucket       weatherAskBudget{ 4.0, 0.5 };
		bool              toldOwnAsk = false;
		// Sleep and wait together (docs/DESIGN.md): every word of a player's about it, a burst of 16 then 4 a second (a game
		// says what keeps its player from it at most twice a second, and only while an ask stands); past it dropped (said
		// once, counted). How often a player may ask at all is the book's rule (common/RestBook.h).
		TokenBucket   restBudget{ 16.0, 4.0 };
		std::uint64_t restsDropped = 0;
		// Conversations (docs/DESIGN.md, "Conversations"): lines, a burst of 16 then 4 a second (an NPC says a response
		// every second or two; a player skipping through them says more); past it dropped (said once, counted): a line is
		// of the moment, never owed. Talks, 8 then 2 a second (a game says its talk every 5 s); past it dropped: the game
		// says it again. A line of an NPC from a player who does not talk with it (another player does) is dropped too.
		// Lines said near a player (kNear, protocol 40), a budget of their own, a burst of 8 then 2 a second (the game
		// sends at most that: Conversations' near budget), so a crowd's chatter never takes a talk's lines' room; one of an
		// NPC the sender does not run (nor talk with) is dropped.
		TokenBucket   lineBudget{ 16.0, 4.0 };
		TokenBucket   nearBudget{ 8.0, 2.0 };
		TokenBucket   talkBudget{ 8.0, 2.0 };
		std::uint64_t linesDropped = 0;
		std::uint64_t linesNotTheirs = 0;
		std::uint64_t nearDropped = 0;
		std::uint64_t nearNotRun = 0;
		std::uint64_t talksDropped = 0;
		// Text chat (docs/DESIGN.md, "Text chat"): lines typed by hand, a burst of 5, then one every 2 s. Past it, and one that
		// breaks the rules (ChatText::Passes), a line is not passed on and its sender is told, on a budget of its own so that
		// a flood is not answered with one.
		TokenBucket   chatBudget{ 5.0, 0.5 };
		TokenBucket   chatRefusalBudget{ 5.0, 0.5 };
		std::uint64_t chatsTooFast = 0;
		std::uint64_t chatsNotAllowed = 0;
		// What a mechanism's use did (docs/DESIGN.md, "Doors, locks and mechanisms", "What a use did"): batches, a burst
		// of 16 then 4 a second (a use's go out every half second for 10 s, a few uses at once); past it dropped (said
		// once, counted): the other games keep what their own stand-in's use did.
		TokenBucket   useEffectBudget{ 16.0, 4.0 };
		PuzzleUses    puzzleUses;
		bool          toldNoUse = false;
		TokenBucket   puzzleBudget{ 16.0, 2.0 };  // how puzzles stand after its uses: a group a use, and each group said again as it comes to rest
		TokenBucket   pieceBudget{ 160.0, 2.0 };  // kept pieces that changed since; the host says up to the book's most after a load
		std::uint64_t effectsDropped = 0;
		// What a player took from the world (docs/DESIGN.md, "Taken from the world"): batches, a burst of 32 then 8 a second
		// (a game sends at most four a second, each up to 64 entries: an auto-loot mod's sweep); past it dropped (said once,
		// counted): a game saying more is broken, not busy. Asks for every kept one again, as for doors: owed past the budget.
		TokenBucket   pickupBudget{ 32.0, 8.0 };
		TokenBucket   pickupAskBudget{ 2.0, 0.2 };
		bool          pickupAsksOwed = false;
		std::uint64_t pickupsDropped = 0;
		// World traps (docs/DESIGN.md, "Traps"): batches, a burst of 16 then 4 a second (a game sends at most four a second,
		// and a dungeon's traps go off a few at a time); past it dropped (said once, counted). Asks for every kept one again,
		// as for pickups: owed past the budget.
		TokenBucket   trapBudget{ 16.0, 4.0 };
		TokenBucket   trapAskBudget{ 2.0, 0.2 };
		bool          trapAsksOwed = false;
		TokenBucket   triggerAskBudget{ 2.0, 0.2 };  // as trapAskBudget, for the trigger areas set off
		bool          triggerAsksOwed = false;
		std::uint64_t trapsDropped = 0;
		// What lies on altars (docs/DESIGN.md, "Altars that take armor or weapons"): batches, as the traps'. Past the budget a word
		// is dropped (said once, counted): the others' altar stays as it was until the next use of it.
		TokenBucket   altarBudget{ 40.0, 4.0 };  // the host says all its world's at once: up to 32 batches
		TokenBucket   heldBudget{ 40.0, 4.0 };   // ... and of the things every world has its own item for, which are said by themselves
		HeldUses      heldUses;
		bool          toldNoHeldUse = false;
		TokenBucket   altarAskBudget{ 2.0, 0.2 };
		std::optional<Protocol::AltarAsk> altarAskOwed;
		std::uint64_t altarsDropped = 0;
		std::uint32_t place = 0;             // the interior cell the player is in, else their worldspace, as last told (0: not yet)
		bool          toldElsewhere = false;  // a word that takes something off an altar somewhere else (said once)
		bool        toldNotHost = false;       // a quest reset from a player not the host (said once)
		bool        toldWorldNotHost = false;  // ... a quest world (said once)
		// Hits on copies sent on (NpcFates.h): a burst of 64, then 60 a second (a flurry of daggers; a wall of flames and
		// a cloak on fifteen copies, each one's ticks four hits a second). Past it, a hit is answered kBusy, never dropped:
		// the hitter sends it again (CopyHealth), or gives the drop back.
		TokenBucket hitBudget{ 64.0, 60.0 };
		// A player's graph events passed on, each one: a burst of 96, then 48 a second (a player's fight sends a few a
		// second: a swing is two or three, a cast two). Past it, an event is dropped, never kept: a stand-in shows
		// the next one.
		TokenBucket actionBudget{ 96.0, 48.0 };
		bool        toldActionsDropped = false;
		// Ride changes passed on (common/RideBook.h): a burst of 64, then 16 a second (a player gets on or off a horse now
		// and then, the NPCs a game runs a few at a time). Past it a change is kept and owed, never dropped.
		TokenBucket rideBudget{ 64.0, 16.0 };
		// Furniture changes passed on (common/SitBook.h): a burst of 64, then 16 a second (a player sits or gets up now and
		// then; an inn's NPCs sit and rise a few at a time). Past it a change is kept and owed, never dropped.
		TokenBucket sitBudget{ 64.0, 16.0 };
		// Projectiles passed on (kShots): a burst of 96, then 48 a second (a player's bow or spell sends one a second or
		// two, a concentration spell about ten while held, and the NPCs a game runs a few more in a fight). Past it a shot
		// is dropped, never kept: its flight is over by the time a budget would let it go.
		TokenBucket shotBudget{ 96.0, 48.0 };
		bool        toldShotsDropped = false;
		// Paired animations passed on (kPairs): a burst of 16, then 8 a second (a kill move takes seconds; a fight's NPCs
		// begin a few at a time). Past it one is dropped, never kept: the pair is over by the time a budget would let it go.
		TokenBucket pairBudget{ 16.0, 8.0 };
		bool        toldPairsDropped = false;
		// Magic effects on NPCs other games run passed to their runners (kNpcEffects, kMadeEffects, one budget): a burst of
		// 96, then 64 a second (a shout's cone or an explosion reaches a crowd at once, a few effects each; a flame stream, a
		// wall of flames or a cloak puts its effect on each again, which a game sends at most four times a second). Past it
		// one is dropped (said once): a spell cast again is the player's to do, and its health went as a hit.
		TokenBucket effectBudget{ 96.0, 64.0 };
		bool        toldEffectsDropped = false;
		// Words on NPCs' minds passed on (kNpcMinds), each NPC one: a burst of 96, then 48 a second (a game says an NPC's
		// twice a second at most, and only as it changes or every MindRules::AGAIN; a mass calm or frenzy reaches a crowd at
		// once). Past it dropped (said once): the next word of that NPC says all of it, and an end is said again a few times
		// (MindRules::END_AGAIN).
		TokenBucket mindBudget{ 96.0, 48.0 };
		bool        toldMindsDropped = false;
		// Words on dragon attacks, each message one: a burst of 16, then 2 a second (days lie between two attacks; a fight's
		// dragons are said every few seconds). Past it dropped.
		TokenBucket dragonBudget{ 16.0, 2.0 };
		// Slow Times passed on (kSlowTimes): a burst of 4, then one a second (a shout's cooldown is longer).
		TokenBucket slowTimeBudget{ 4.0, 1.0 };
		// Looks of effects passed on (kLooks), each one: a burst of 64, then 32 a second (each is said about once a second
		// at most while it lasts). Past it one is dropped, never kept: a burn still burning is said again.
		TokenBucket lookBudget{ 64.0, 32.0 };
		// A player's companions (kAllies): a burst of 8, then 2 a second (a change now and then, and all of them every few
		// seconds). Past it dropped: the next says them all.
		TokenBucket allyBudget{ 8.0, 2.0 };
		TokenBucket duelBudget{ 6.0, 0.5 };    // a duel asked for, answered or stopped: past it dropped (a stop never is)
		TokenBucket blowBudget{ 20.0, 10.0 };  // a game says it at most ten times a second
		// Beast forms (kHover, kNpcRace): a burst of 16, then 4 a second (each is a change seen, seconds apart). Past it dropped.
		TokenBucket beastBudget{ 16.0, 4.0 };
		// Scenes (kScene): each a game plays is said every 2 s and at each phase; eight at once are 4 a second. Past it dropped.
		TokenBucket sceneBudget{ 64.0, 16.0 };
		// What scripts did of NPCs' protection (kNpcGuard): a stage may do a dozen at once. Past it dropped.
		TokenBucket guardBudget{ 32.0, 4.0 };
		bool        hovers = false;
		// A player's followers (kFollowers), as their companions: past it dropped, said again by their game in a few seconds.
		TokenBucket followerBudget{ 8.0, 2.0 };
		TokenBucket horseBudget{ 8.0, 2.0 };  // kHorses, likewise
		bool        horsesAnew = false;       // one past it said that game loaded a world: the next one taken says so for it
		// What NPCs a game runs did to friends' stand-ins, passed to each friend's game (kPlayerHits): a burst of 32, then 16 a
		// second (a few NPCs' target-actor spells at once). Past it dropped (said once): the NPC's next does it again.
		TokenBucket playerHitBudget{ 32.0, 16.0 };
		bool        toldPlayerHitsDropped = false;
		// Combat skill XP shared with the others (kSkillShare): a game says it about once a second while it earns any. Past the
		// budget dropped (said once).
		TokenBucket skillShareBudget{ 5.0, 2.0 };
		bool        toldSkillSharesDropped = false;
		// What friends' heals restored, passed to each healer's game (kHealsRestored), each heal: as many as the heals themselves
		// may be (above). Past it dropped (said once): that heal gives no experience.
		TokenBucket healsRestoredBudget{ 32.0, 16.0 };
		bool        toldHealsRestoredDropped = false;
		// Its player's down (kDowned): the last said, kept while it waits for help or gets up, for a joiner. Downs said
		// pass a burst of 8, then 2 a second (a change now and then, a wait's seconds every 5 s); helps asked a burst of 4,
		// then 1 a second (one per downed friend every 3 s). Past either, dropped (the next says it again), said once.
		std::optional<Protocol::Downed> downed;
		Clock::time_point               downedAt{};    // when its game last said so
		TokenBucket                     downBudget{ 8.0, 2.0 };
		TokenBucket                     helpBudget{ 4.0, 1.0 };
		bool                            toldDownsDropped = false;
		// Its player's trouble with the law, passed on for a notice (kCrimeNews): a burst of 8, then one every 2 s (a game
		// says a hold's bounty once in CrimeRules::BOUNTY_EVERY at most). Past it dropped, never kept.
		TokenBucket crimeBudget{ 8.0, 0.5 };
		// Copies' hit reactions sent on to their runners (kNpcReactions): a burst of 32, then 16 a second (a blow staggers one
		// NPC once, a block makes one recoil; a fight with a few NPCs sends a few a second). Past it one is dropped, never
		// kept: the moment is over by the time a budget would let it go.
		TokenBucket reactionBudget{ 32.0, 16.0 };
		// How far NPCs a game runs have noticed sneaking friends (kSneakSeen), each NPC: a crowd of 60 looked at four times a
		// second, and as many again. Past it dropped: a word is said again within SneakRules::SAY_AGAIN.
		TokenBucket sneakSeenBudget{ 512.0, 512.0 };
		bool        toldReactionsDropped = false;
		bool        toldAnswersDropped = false;  // hit answers for NPCs it does not run (kNpcHitAnswers): said once
		// Knockdowns passed on (kKnocks): a burst of 64, then 32 a second of downs and asks (an explosion throws a crowd at
		// once). Past it one is dropped, never kept: the actor is up by the time a budget would let it go. An up is never
		// dropped: the others hold their actor down until it comes.
		TokenBucket knockBudget{ 64.0, 32.0 };
		bool        toldKnocksDropped = false;
		// Loose objects (common/ObjectBook.h): holds of what the player holds, 20 a second (a game sends 15 while it
		// moves), past it dropped (the next one says it); let-gos and rests, a burst of 24, then 6 a second (a blast
		// throws a room's clutter about), past it kept and owed, never dropped.
		TokenBucket objectHoldBudget{ 20.0, 20.0 };
		TokenBucket objectRestBudget{ 24.0, 6.0 };
		// Bodies of the dead (common/BodyBook.h): a burst of 16, then 4 a second (a game says each death's fall and its
		// rest once); past it kept and owed, never dropped.
		TokenBucket bodyBudget{ 16.0, 4.0 };
		bool        toldUnknown = false;
		bool        toldNoCommand = false;  // it asked for what only the host may
	};

	// What the failure being caught says of itself.
	inline std::string Why() noexcept
	{
		try {
			try {
				throw;
			} catch (const std::exception& e) {
				return e.what();
			} catch (...) {
				return "no word why";
			}
		} catch (...) {  // no memory for its words
			return {};
		}
	}

	struct World
	{
		World(const Server::LogFn& a_log, Server::Options& a_options, std::mutex& a_passwordLock, std::vector<std::unique_ptr<ServerTransport>>& a_transports,
			const std::atomic<bool>& a_stopRequested, std::atomic<std::size_t>& a_players, std::function<void(std::string_view, std::string_view)> a_broken);
		World(const World&) = delete;
		World& operator=(const World&) = delete;

		// Blows to be told to an NPC's new runner, by hitter (handOver).
		using Unsaid = std::map<std::uint32_t, Protocol::NpcHits>;
		// The loop's guard round a timed step (Serve), for what has steps of its own.
		using Guard = std::function<void(std::string_view, Step, const std::function<void()>&)>;

		static constexpr std::string_view KEPT_FAILING = "reject.kept_failing";

		void Serve();  // the session, until it is stopped or can't go on (common/Server.cpp)

		// World.cpp. The time and the random numbers: the system's, or what the options say.
		[[nodiscard]] Clock::time_point timeNow() const;
		[[nodiscard]] bool              randomBytes(std::span<std::uint8_t> a_out) const;
		[[nodiscard]] std::uint32_t     random();
		[[nodiscard]] std::string       passwordNow();
		void                            wantKey(const std::string& a_password);

		// Say.cpp
		void send(const PeerKey& a_to, const std::vector<std::uint8_t>& a_packet, bool a_reliable);
		void broadcast(const std::vector<std::uint8_t>& a_packet, bool a_reliable, const PeerKey* a_except);
		void refuse(const PeerKey& a_key, std::string a_reason, std::string_view a_logged);
		void tellHost(const PeerKey& a_key, Protocol::HostResult a_result);
		[[nodiscard]] std::optional<PeerKey> peerOf(std::uint32_t a_playerId);

		// Players.cpp. owed...: what waited for its budget, from the loop.
		void onPlayerState(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onPlayerLooks(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedLooks(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onPlayerFace(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedFace(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onModLook(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedModLooks(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onPlayerStatus(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedStatus(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onPlayerActions(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onSneakSelf(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedSneaking(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onSneakSeen(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onWaypoint(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedWaypoint(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onMapMarkers(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onChat(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onPing(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onPingWord(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);

		// Things.cpp. owed...: an answer that waited for its budget, from the loop.
		void onRefState(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onActivate(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onUseEffects(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onPieceChanges(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onPuzzles(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendRefs(const PeerKey& a_to);
		void onAskRefStates(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedDoors(const PeerKey& key, Peer& peer, Clock::time_point now);
		[[nodiscard]] std::optional<double> sessionDay();
		void onPickups(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendPickups(const PeerKey& a_to, std::uint32_t a_playerId);
		void onAskPickups(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedPickups(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onTraps(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendTraps(const PeerKey& a_to, std::uint32_t a_playerId);
		void onAskTraps(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedTraps(const PeerKey& key, Peer& peer, Clock::time_point now);
		void sendTriggers(const PeerKey& a_to);
		void onAskTriggers(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedTriggers(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onAltars(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendAltars(const PeerKey& a_to, std::uint32_t a_player, const Protocol::AltarAsk& a_ask);
		void onAskAltars(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedAltars(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onHostRecord(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onObjectHolds(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onObjectRests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendObjectRests(const PeerKey* a_to, const PeerKey* a_except, const std::vector<Protocol::ObjectRest>& a_rests, bool a_full, std::uint32_t a_sender = 0);
		void judgeObjectRests(const PeerKey& a_key, const Peer& a_peer, const std::vector<Protocol::ObjectRest>& a_rests, Clock::time_point a_now);
		void owedObjects(const PeerKey& key, Peer& peer, Clock::time_point now);

		// Drops.cpp. owed...: a record that waited for its budget, from the loop.
		void onReportDrop(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onClaimDrop(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void reconcileDrops(const PeerKey& a_key, const Peer& a_peer, const Protocol::DropRecord& a_record);
		void onDropRecord(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void dropsSaved(const Peer& a_peer, const Protocol::DropsSaved& a_saved);
		void onDropsSaved(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedDrops(const PeerKey& key, Peer& peer, Clock::time_point now);

		// Loot.cpp. owed...: what waited for its budget, from the loop.
		void onLoot(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendLoot(const PeerKey& a_to, std::uint32_t a_player, const Protocol::LootAsk& a_ask);
		void onAskLoot(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedLoot(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onHouses(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sayHouses(Peer& a_peer, const Protocol::HouseClaim& a_claim);
		void leaves(std::uint32_t a_player, std::uint32_t a_what);  // a house, or a container they claimed
		void owedHouses(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onHouseChests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onHouseDefault(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void tellRights(const PeerKey& a_key, Peer& a_peer);
		void tellHouses();
		void forgetHouses(std::uint32_t a_player);

		// Duels.cpp
		void onDuel(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void tellDuels(const DuelBook::Said& a_said);
		void onDowned(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onHelpUp(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onGroupDown(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void startGroupAgain(Clock::time_point a_now);
		void onRest(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendRests(Clock::time_point a_now);

		// Horses.cpp
		void onHorses(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onHorseAsk(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void tellHorses();
		void tellLoansEnded();
		void partHorses(const PeerKey& a_key, const Peer& a_peer);
		void tendHorses(Clock::time_point now);

		// Npcs.cpp
		void endChange(const Protocol::NpcKey& a_key);
		void handOver(std::uint32_t a_player, const Protocol::NpcKey& a_npc, std::uint32_t a_was, Clock::time_point a_now, Protocol::NpcOwners& a_changes, Unsaid& a_unsaid);
		void sendUnsaid(const PeerKey& a_to, std::uint32_t a_player, const Unsaid& a_unsaid);
		void onNpcClaims(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcStates(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcMades(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void mergeMade(Clock::time_point a_now);
		void sendMade(const PeerKey& a_key);
		void endLife(const Protocol::NpcKey& a_key, std::vector<Protocol::Ride>& a_ridesEnded, std::vector<Protocol::Sit>& a_sitsEnded, std::vector<Protocol::NpcKey>& a_racesEnded);
		void endNpc(const Protocol::NpcKey& a_key, std::vector<Protocol::Ride>& a_ridesEnded, std::vector<Protocol::Sit>& a_sitsEnded, std::vector<Protocol::NpcKey>& a_racesEnded);
		void onNpcActions(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcGear(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcChanged(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcRace(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendRacesEnded(const std::vector<Protocol::NpcKey>& a_npcs);
		void onHover(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onLooks(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onMyLevel(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void updateLevel(std::uint32_t a_except = 0);
		void onZoneLevels(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onRolls(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void nextLives(std::uint32_t a_player, const std::vector<Protocol::Roll>& a_rolls, Clock::time_point a_now);
		std::uint32_t lifeOf(const Protocol::NpcKey& a_npc);
		void onNpcMinds(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onDragonAttacks(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onDragonWait(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onDragonsUp(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onAllies(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onFollowers(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void partFollowers(const PeerKey& a_key, const Peer& a_peer, bool a_goodbye);

		// Quests.cpp. owed...: an answer that waited for its budget, from the loop.
		void onQuests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendQuests(const PeerKey& a_to);
		void onAskQuests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedQuests(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onQuestPlan(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onQuestRules(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onSideRows(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onOwnSides(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onSideAsk(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void saySides();
		void onQuestReset(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onQuestResetSeen(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onQuestRun(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onFriendRun(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onFriendRunAnswer(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onQuestReward(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onQuestGifts(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcGuard(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);

		// Scenes.cpp
		void onScene(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void scenesLost(const std::vector<std::uint32_t>& a_scenes, const PeerKey* a_except);
		void onTalk(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onLine(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);

		// NpcFights.cpp. owed...: what waited for its budget, from the loop.
		void onNpcHits(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcReactions(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcHitAnswers(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onPlayerHits(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onHealsRestored(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onShots(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcEffects(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onMadeEffects(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onKnocks(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onPairs(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcHealths(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onNpcDeaths(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendDead(const PeerKey& a_key, const Peer& a_peer);
		void onNpcUp(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendDowns(const std::vector<Protocol::NpcKey>& a_npcs, std::uint32_t a_player, Protocol::UpEnd a_end, const PeerKey* a_except);
		void onBodies(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void judgeBodies(const PeerKey& a_key, const Peer& a_peer, std::vector<Protocol::Body> a_bodies, Clock::time_point a_now);
		void owedBodies(const PeerKey& key, Peer& peer, Clock::time_point now);
		std::vector<Protocol::Body> deadBodies();
		void sendBodies(const PeerKey& a_to, std::vector<Protocol::Body> a_bodies, bool a_full);
		void onAskObjectRests(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onRides(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendRides(const PeerKey* a_to, const PeerKey* a_except, std::vector<Protocol::Ride> a_rides, bool a_full, std::uint32_t a_sender = 0);
		void owedRides(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onSits(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void sendSits(const PeerKey* a_to, const PeerKey* a_except, std::vector<Protocol::Sit> a_sits, bool a_full, std::uint32_t a_sender = 0);
		void owedSits(const PeerKey& key, Peer& peer, Clock::time_point now);

		// Clock.cpp
		std::uint32_t clockOwner();
		void onClock(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void owedClock(const PeerKey& key, Peer& peer, Clock::time_point now);
		void onWeatherAsk(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);

		// PassedOn.cpp
		void onTrip(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onBring(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onOpening(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onSkillShare(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onSlowTime(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onCrimeNews(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onBlowDamage(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);

		// WorldReset.cpp
		void newWorld();
		void sendWorld(const PeerKey& a_key, Peer& a_peer);
		void sayAgain(const PeerKey& a_key, const Peer& a_peer, Again a_what);
		void oweAgain(std::initializer_list<Again> a_what);

		// Leaving.cpp
		void leaveWorld(const PeerKey& a_key, const Peer& a_peer, bool a_goodbye = false);
		void left(const PeerKey& a_key, const Peer& a_peer, std::string_view a_why, bool a_goodbye = false);
		void onApart(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);

		// Joining.cpp
		void shutOut(const PeerKey& a_key, std::string_view a_why);
		void askHost(const PeerKey& a_key, Peer& a_peer, const Protocol::Hello& a_hello, std::span<const std::uint8_t> a_data);
		void onHello(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data, bool a_approved = false, bool a_look = false);
		void hearHello(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data, bool a_approved = false, bool a_look = false);
		void heldAnswers();
		void noHello(const PeerKey& key, Peer& peer, Clock::time_point now);
		std::map<PeerKey, Peer>::iterator waiter(std::uint32_t a_request);
		void admit(std::uint32_t a_request);
		void joinAnswer(const PeerKey& a_host, const Protocol::JoinAnswer& a_answer);
		void joinRule(bool a_ask);
		void onJoinWord(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void tellRequests(Clock::time_point a_now, const Guard& step);
		void lateAsks(Clock::time_point now, const Guard& step);

		// Session.cpp
		std::size_t countPlayers();
		JoinBook::Known knownAs(const PeerKey& a_key, std::uint64_t a_identity);
		void pause(const JoinBook::Known& a_known, std::string_view a_reason);
		void endSession(std::string_view a_what, std::string_view a_why);
		bool saveBans();
		void remove(const PeerKey& a_key, bool a_banned);
		const BanList::Entry* addBan(std::uint64_t a_account, std::uint64_t a_identity, const std::string& a_name);
		Protocol::HostResult hostCommand(const Protocol::HostCommand& a_command);
		void onHostCommand(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onRules(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onRoom(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onName(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);
		void onHeartbeat(const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data);

		// The server's own (common/Server.h).
		const Server::LogFn&                           log;
		Server::Options&                               options;
		std::mutex&                                    passwordLock;  // options.password, which the host may change while it runs
		std::vector<std::unique_ptr<ServerTransport>>& transports;
		const std::atomic<bool>&                       stopRequested;
		std::atomic<std::size_t>&                      players;
		std::function<void(std::string_view, std::string_view)> Broken;  // the session can't go on: what failed, and why

		// Set up in this order: the random numbers are drawn as it goes.
		std::random_device device;
		std::map<PeerKey, Peer> peers;
		// A player who comes back (the same Hello::identity) gets the same player id for this server's run.
		std::unordered_map<std::uint64_t, std::uint32_t> knownIds;
		std::uint32_t                                    nextPlayerId = 1;
		std::uint32_t                                    hostId = 0;
		BanList                                          bans = options.randomBytes ? BanList{ random() | std::uint64_t{ random() } << 32 } : BanList{};
		Protocol::Rules                                  rules;  // the host's (kRules); the defaults without one
		DuelBook                                         duels;  // who asked whom, and who fights
		GroupBook                                        groupDown;  // whether anybody is left to help
		// Whether the host is asked before a player is let in (kJoinRule); never on a dedicated server, which has none.
		bool askToJoin = options.askToJoin && options.hostIdentity != 0;
		using Known = JoinBook::Known;
		struct Pause
		{
			Clock::time_point until;
			std::string_view  reason;  // the reject.* text they are told until then
		};
		JoinBook               askers;
		std::set<Known>        letIn;   // the host let them in, or they were in, in this run, and not removed since: not asked about again
		std::map<Known, Pause> paused;  // the host said no, or nothing
		Protocol::JoinRequests saidRequests;            // the list the host's game has
		bool                   requestsChanged = true;  // to be looked at again at once
		Clock::time_point      nextRequests{};          // ... and by itself then, as an account's name can come late
		Clock::time_point      nextSaid{};              // no list goes before then
		// The session's load order: the first player's to join (its hash), and the session's plugin table, which numbers
		// every form ID on the wire (Protocol::PluginTable, common/FormIds.h): that load order with every later joiner's
		// other plugins added after it. A joiner with another load order is let in when both lists are known: their game
		// translates its form IDs by plugin name. Without a list (a tool's hello, or one too long to carry) nothing can
		// translate theirs, so they must have the session's load order.
		std::optional<std::uint32_t> sessionHash;
		// The password's key under this run's salt, made beside this loop: now, and again once the password is another.
		JoinProof::Salt              joinSalt{};
		const bool                   salted = randomBytes(joinSalt);
		KeyMaker                     joinKey{ options.deriveKey };
		GuessPace                    guesses{ options.guessWait };
		std::uint64_t                heldSoFar = 0;
		// The key of the password before this one: a friend who still answers under it has not guessed.
		std::string                   keyOf;
		std::optional<JoinProof::Key> keyBefore;
		std::vector<std::string>     sessionTable;
		// The session's word on each door's open state and lock (common/RefBook.h), in the table's numbering: a new session
		// (its first player in) starts it again with the table.
		UseMarkBook marks;  // the pieces uses switched or moved (docs/DESIGN.md, "What a use did")
		bool        marksFullSaid = false;
		PuzzleBook  puzzles{ Protocol::MAX_PUZZLES, options.puzzlesEach };  // how puzzles stand (docs/DESIGN.md, "Puzzles")
		bool        puzzlesFullSaid = false;
		RefBook refs;
		bool    refsFullSaid = false;
		bool    triggersFullSaid = false;
		// The session's word on each shared quest (common/QuestBook.h), in the table's numbering: started again with a new
		// session, and cleared when the host's game says its world is new (kQuestReset).
		QuestBook quests;
		bool      questsFullSaid = false;
		// ... and what the quests mods add look like in it (common/PrintBook.h): a new session starts it again; a load of the
		// host's changes nothing in it.
		PrintBook prints;
		bool      printsFullSaid = false;
		// ... and the host's co-op rules (docs/COOP-RULES.md), as its game last said them.
		std::vector<Protocol::QuestRule> coopRules;
		// ... and the stories with two sides, of which the group takes one (common/SideBook.h): which, as the host's game says,
		// and the group's side in each, which is the host's world's: started again with each new world of it.
		SideRules::SideBook sides;
		// ... and the runs of its quests (common/QuestRuns.h): the host's word on each quest its game started, the
		// references in its aliases, and the radiant jobs stopped. Kept and cleared with the quests.
		QuestRuns questRuns;
		bool      questRunsFullSaid = false;
		// ... and what its quests' objects gave whoever used them (common/GiftBook.h): kept and cleared with the quests.
		GiftBook gifts;
		bool     giftsFullSaid = false;
		// The session's clock: the clock owner's last report, kept for whoever joins (a new session starts with none).
		std::optional<Protocol::ClockState> sessionClock;
		DeathAge::SessionDays               sessionDays;  // what the deaths' ages are counted by, whoever keeps the clock
		// Who asks for hours to pass, who agreed, and whose game moves the clock by them (common/RestBook.h).
		RestBook rests;
		// Who runs each NPC (common/NpcBook.h), and the last gear each runner reported of its NPCs, for whoever joins after.
		// Only an NPC's runner's states, events and gear are passed on.
		NpcBook::Book                                  npcs;
		// Whose follower each NPC is (common/FollowerBook.h), for whoever joins after.
		FollowerBook::Book followers;
		HorseBook::Book    horses;
		std::map<Protocol::NpcKey, Protocol::NpcGear> npcGear;
		// NPCs a script changed (kNpcRace) and who said so, and those that hover (kHover), for whoever joins after.
		static constexpr std::size_t              MAX_NPC_FORMS = 256;
		struct NpcForm
		{
			std::uint32_t race = 0;
			std::uint32_t by = 0;
		};
		std::map<Protocol::NpcKey, NpcForm>       npcRaces;
		std::set<Protocol::NpcKey>                npcHovers;
		// NPCs out of the world in their runners' games, something else in their place (kNpcChanged): so while that game runs them.
		std::set<Protocol::NpcKey> npcsChanged;
		// Which game leads each scene a quest waits for, and the cast it runs meanwhile (common/SceneBook.h).
		SceneBook::Book scenes;
		// Whom a script in some game lets be hurt (common/GuardBook.h), for whoever joins after.
		GuardBook::Book guards;
		// The health of the NPCs run and those dead (common/NpcFates.h), for whoever joins after, and where each hit on a copy goes.
		NpcFates::Book fates;
		// Of those dead, the ones a player's spell has up again, and whose each is (common/NpcUps.h), for whoever joins after.
		NpcUps::Book ups;
		// The session's levelled NPCs (docs/DESIGN.md, "Shared enemy rolls"): the level they are rolled at (0: none), what each
		// was rolled as and each zone's level (common/RollBook.h), for the games that meet them later.
		std::uint16_t   sessionLevel = 0;
		RollBook::Rolls rolls;
		RollBook::Zones zoneLevels;
		bool            rollsFullSaid = false;
		// Who rides what (common/RideBook.h), for whoever joins after.
		RideBook::Book rides;
		// Who is in what furniture (common/SitBook.h), for whoever joins after.
		SitBook::Book sits;
		// The NPCs the games made as they ran (common/MadeBook.h): what made each, for pairing a later game's own with it and
		// for whoever joins after; two of one alias are looked at for a merge every MERGE_EVERY.
		MadeBook::Book    made;
		DragonBook::Book  dragons;  // the dragon attacks the games' own quests started (DragonBook.h)
		DragonBook::Wait  dragonWait;  // ... and how long until the next
		MindBook::Book    minds;  // what calms, frightens or enrages the session's NPCs (MindBook.h)
		Clock::time_point nextMerge{};
		// The map markers the session's players discovered (common/MapBook.h), for whoever joins after.
		MapBook::Book mapBook;
		// Loose objects: who holds or threw what, and where each came to rest (common/ObjectBook.h), for whoever joins after.
		ObjectBook::Book objects;
		// Bodies of the dead: each one's last rest, from its runner (common/BodyBook.h), for whoever joins or loads after.
		BodyBook::Book bodies;

		const std::uint64_t sessionId = (std::uint64_t{ random() } << 32) | random();
		// The session's moves of loot (common/LootLog.h), numbered in the table's numbering: a new session starts it again
		// under a new id, so a game's ledger of the old one is caught up from the first move.
		LootLog loot;
		Houses::Book houses{ options.houseGrace };  // who owns which house, and whom they let at its chests
		Houses::Chests chests;  // which house each chest moved at is in
		Houses::Held houseHeld;  // which of them a quest needs
		bool houseHeldLeft = false;  // one who said some has left: the others are told from the loop
		// From which move of the log on a player who owned a house, or claimed a container, does so no more (their save of before). Past
		// the most kept one counts from the first move: their copy then keeps more, never less.
		static constexpr std::size_t MAX_HOUSES_LEFT = 8192;
		std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> housesLeft;
		bool    lootFullSaid = false;
		// The items dropped for the others to take (common/DropStore.h): the server grants each one to a single taker.
		DropStore     drops;
		std::uint64_t dropBook = 0;  // this book's id: another each time it is emptied (newWorld), as the run's id stays
		std::uint64_t dupRisk = 0;
		// Who talks with which NPC (common/TalkBook.h): one player at a time. A new session starts it empty.
		TalkBook talks;
		// What players took from the world (common/PickupBook.h), in the table's numbering: a new session starts it empty.
		PickupBook pickups;
		bool       pickupsFullSaid = false;
		// What became of the world's traps (common/TrapBook.h), in the table's numbering: a new session starts it empty.
		TrapBook traps;
		bool     trapsFullSaid = false;
		// What lies on the altars that take armor or weapons (common/AltarBook.h), in the table's numbering: cleared with the doors.
		AltarBook altars{ Protocol::MAX_ALTARS, sessionId };
		bool      altarsFullSaid = false;
		// The trigger areas the group set off (common/TriggerBook.h), in the table's numbering: cleared with the doors.
		TriggerBook triggers;
		// Which world the host's game last said it is in (kHostWorld): the doors, traps and areas above are that world's.
		std::optional<std::uint64_t> hostWorld;
		bool                         otherWorld = false;  // it is another one, and its reset (kQuestReset) is still to come
		// The waiting room of a new game together (common/RoomBook.h): a new session starts it empty.
		RoomBook::Book room;

		std::optional<PeerKey> unheard;  // whose connection did not take what was last sent

		TickRules::Failures failures;  // of the session's own timed steps
		TickRules::Skipped  skipped;   // the messages left out
		bool                over = false;
		bool                entering = false;  // the hello gone through is let in, and changes the session from here on
	};
}
