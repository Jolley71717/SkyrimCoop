#include "Server.h"

#include "BanList.h"

#include "DropStore.h"
#include "DuelBook.h"
#include "GroupBook.h"
#include "EnetTransport.h"
#include "FormIds.h"
#include "GuessPace.h"
#include "HouseBook.h"
#include "JoinBook.h"
#include "JoinProof.h"
#include "KeyMaker.h"
#include "LootLog.h"
#include "MapBook.h"
#include "Name.h"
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
#include "ChatText.h"
#include "ObjectBook.h"
#include "QuestRuns.h"
#include "Redact.h"
#include "RefBook.h"
#include "RestBook.h"
#include "RideBook.h"
#include "RollBook.h"
#include "ServerVital.h"
#include "SessionLevel.h"
#include "RoomBook.h"
#include "SceneBook.h"
#include "SideBook.h"
#include "SitBook.h"
#include "TalkBook.h"
#include "Text.h"
#include "TickRules.h"
#include "TokenBucket.h"

#include <algorithm>
#include <array>
#include <bit>
#include <exception>
#include <format>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// Where the tests put a failure in and the bench takes the time (tests/CountedServer.h, tools/server-bench): nothing at all in the
// server that ships.
#ifndef SERVER_PROBE
#	define SERVER_PROBE(...)
#endif

namespace
{
	using Clock = std::chrono::steady_clock;
	using MT = Protocol::MessageType;

	// A connection, known by the transport it came in on and that transport's id for it.
	using PeerKey = std::pair<std::size_t, PeerId>;

	// The most bytes of what games pass to one another (ModLooks::PassedOn) that wait for one of them: past it a shape is not
	// passed on, and asked for again later. A friend with many large pieces of clothing has a few MB.
	constexpr std::size_t MAX_PASSED_ON = 32 * 1024 * 1024;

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
	constexpr auto AGAINS = static_cast<std::size_t>(Again::kCount);
	constexpr auto AGAIN_EVERY = std::chrono::seconds(3);  // each of them, however many messages fail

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
	std::string Why() noexcept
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

	// How a joiner's load order differs from the session's table, for the log: counts only. A plugin's name is the
	// player's own business (a host can name one after themselves), and the plugins that differ are named in each game's
	// own log (src/net/Session.cpp), where they are that player's. Names are looked up, not searched for: each list may
	// hold thousands (Protocol::MAX_PLUGINS), and any game that connects can send one.
	std::string LoadOrderDifference(const std::vector<std::string>& a_table, const std::vector<std::string>& a_joiner)
	{
		const auto table = FormIds::Table::Of(a_table);
		const auto joiner = FormIds::Table::Of(a_joiner);
		const auto missing = [](const FormIds::Table& a_from, const FormIds::Table& a_in) {
			std::size_t count = 0;
			for (const auto* kind : { &a_from.full, &a_from.light }) {
				count += static_cast<std::size_t>(std::ranges::count_if(*kind, [&](const std::string& a_name) { return !a_in.Find(a_name); }));
			}
			return count;
		};
		const auto theirs = missing(joiner, table);
		const auto lacking = missing(table, joiner);
		if (theirs == 0 && lacking == 0) {
			return "the same plugins, in another order";
		}
		return std::format("{} plugins the session has not, {} of the session's it lacks", theirs, lacking);
	}
}

// Every line goes through Redact::Scrub. The lines name players by number and mask addresses already, but a
// transport's description or a plugin's name (a host can name one after a SteamID64) is not the server's to vouch
// for, and the dedicated server prints its lines as they come.
Server::Server(LogFn a_log) :
	log([a_log = std::move(a_log)](std::string_view a_line) {
		try {
			a_log(Redact::Scrub(a_line));
		} catch (...) {  // a line that is not written is no reason to stop
		}
	})
{}

Server::~Server()
{
	Stop();
}

bool Server::Start(const Options& a_options, std::vector<std::unique_ptr<ServerTransport>> a_extraTransports)
{
	if (running && !broke) {
		return true;
	}
	Stop();  // one that broke down: its thread is over, or about to be

	options = a_options;
	options.maxPlayers = std::clamp<std::size_t>(options.maxPlayers, 1, Protocol::MAX_PLAYERS);

	// Allow a couple of extra connections so full servers can still send a rejection, and those who wait for the host.
	std::string error;
	auto        enet = EnetServerTransport::Create(options.port, options.maxPlayers + 2 + (options.hostIdentity != 0 ? Protocol::MAX_JOIN_WAITING : 0),
		options.udpLoopbackOnly, error);
	if (!enet) {
		log("server: " + error);
		return false;
	}
	transports.clear();
	transports.push_back(std::move(enet));
	for (auto& transport : a_extraTransports) {
		transports.push_back(std::move(transport));
	}

	stopRequested = false;
	broke = false;
	players = 0;
	try {
		SERVER_PROBE("start");
		thread = std::thread([this] { Run(); });
	} catch (...) {
		transports.clear();
		log("server: its thread could not be started: " + Why());
		return false;
	}
	running = true;
	log(std::format("server: listening on UDP port {}{} (max {} players, {} transports, protocol {}{})", options.port,
		options.udpLoopbackOnly ? " (this machine only)" : "", options.maxPlayers, transports.size(), Protocol::VERSION,
		options.password.empty() ? "" : ", password set"));
	return true;
}

void Server::Stop()
{
	if (!running) {
		return;
	}
	stopRequested = true;
	if (thread.joinable()) {
		thread.join();
	}
	transports.clear();
	players = 0;
	running = false;
	log("server: stopped");
}

void Server::SetPassword(std::string a_password)
{
	std::scoped_lock l{ passwordLock };
	if (options.password != a_password) {
		options.password = std::move(a_password);
		log(options.password.empty() ? "server: no password is asked from now on" : "server: a new password is asked of whoever joins from now on");
	}
}

void Server::Broken(std::string_view a_what, std::string_view a_why) noexcept
{
	try {
		log(std::format("server: the session is ended, as it can't go on: {} failed: {}", a_what, a_why));
	} catch (...) {  // no memory for the line
	}
	broke = true;
}

// The thread. Whatever fails in it, it ends here: the connections are closed, which tells everybody that the session is over, and
// whoever started the server sees it broke down (Broke).
void Server::Run()
{
	try {
		Serve();
	} catch (...) {
		Broken("the server", Why());
	}
	for (const auto& transport : transports) {
		try {
			transport->Close();
		} catch (...) {
			log("server: a transport could not be closed");
		}
	}
}

void Server::Serve()
{
	// The time and the random numbers: the system's, or what the options say.
	const auto         timeNow = [&] { return options.timeNow ? options.timeNow() : Clock::now(); };
	const auto         randomBytes = [&](std::span<std::uint8_t> a_out) { return options.randomBytes ? options.randomBytes(a_out) : JoinProof::Random(a_out); };
	std::random_device device;
	const auto         random = [&]() -> std::uint32_t {
		if (!options.randomBytes) {
			return device();
		}
		std::array<std::uint8_t, 4> bytes{};
		if (!options.randomBytes(bytes)) {
			throw std::runtime_error("no random numbers");
		}
		return std::bit_cast<std::uint32_t>(bytes);
	};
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
	if (!options.banFile.empty()) {
		if (const auto wrong = bans.Load(options.banFile); !wrong.empty()) {
			log("server: bans: " + wrong);
		}
		if (bans.Size() != 0) {
			log(std::format("server: {} banned", bans.Size()));
		}
	}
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
	const auto                   passwordNow = [&] {
		std::scoped_lock l{ passwordLock };
		return options.password;
	};
	// The key of the password before this one: a friend who still answers under it has not guessed.
	std::string                   keyOf;
	std::optional<JoinProof::Key> keyBefore;
	const auto                    wantKey = [&](const std::string& a_password) {
		if (a_password != keyOf) {
			if (joinKey.Ready() && joinKey.Get()) {
				keyBefore = joinKey.Get();
			}
			keyOf = a_password;
		}
		joinKey.Want(a_password, joinSalt, options.passwordRounds);
	};
	if (const auto password = passwordNow(); salted && !password.empty()) {
		wantKey(password);
	}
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
	constexpr std::size_t                     MAX_NPC_FORMS = 256;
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

	const auto         sessionId = (std::uint64_t{ random() } << 32) | random();
	// The session's moves of loot (common/LootLog.h), numbered in the table's numbering: a new session starts it again
	// under a new id, so a game's ledger of the old one is caught up from the first move.
	LootLog loot;
	Houses::Book houses{ options.houseGrace };  // who owns which house, and whom they let at its chests
	houses.SetDefault(options.houses, timeNow());
	Houses::Chests chests;  // which house each chest moved at is in
	Houses::Held houseHeld;  // which of them a quest needs
	bool houseHeldLeft = false;  // one who said some has left: the others are told from the loop
	// From which move of the log on a player who owned a house does so no more (their save of before they bought it).
	std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> housesLeft;
	bool    lootFullSaid = false;
	loot.Restart((std::uint64_t{ random() } << 32) | random());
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
	const auto send = [&](const PeerKey& a_to, const std::vector<std::uint8_t>& a_packet, bool a_reliable) {
		try {
			transports[a_to.first]->Send(a_to.second, a_packet, a_reliable);
		} catch (...) {
			unheard = a_to;
			throw;
		}
	};
	// One it can't be sent to does not take it from the others: it fails once they all have it.
	const auto broadcast = [&](const std::vector<std::uint8_t>& a_packet, bool a_reliable, const PeerKey* a_except) {
		const auto type = Protocol::PeekType(a_packet);
		const bool everyone = type && ApartRules::OfTheSession(*type);  // the world's goes to those in it
		std::exception_ptr failed;
		for (const auto& [key, peer] : peers) {
			if (peer.joined && (everyone || !peer.apart) && (!a_except || key != *a_except)) {
				try {
					send(key, a_packet, a_reliable);
				} catch (...) {
					failed = std::current_exception();
				}
			}
		}
		if (failed) {
			std::rethrow_exception(failed);
		}
	};
	const auto endChange = [&](const Protocol::NpcKey& a_key) {
		if (npcsChanged.erase(a_key) != 0) {
			broadcast(Protocol::Encode(Protocol::NpcChanged{ .key = a_key }), true, nullptr);
		}
	};
	// The connection of a player in the session (none: not in it).
	const auto peerOf = [&](std::uint32_t a_playerId) -> std::optional<PeerKey> {
		for (const auto& [key, peer] : peers) {
			if (peer.joined && peer.playerId == a_playerId) {
				return key;
			}
		}
		return std::nullopt;
	};
	const auto countPlayers = [&] {
		return static_cast<std::size_t>(std::ranges::count_if(peers, [](const auto& a_entry) { return a_entry.second.joined; }));
	};
	const auto refuse = [&](const PeerKey& a_key, std::string a_reason, std::string_view a_logged) {
		// Never fails: the others have no part in it.
		try {
			log(std::format("server: refused {}: {}", transports[a_key.first]->Describe(a_key.second), a_logged));
			send(a_key, Protocol::Encode(Protocol::Reject{ std::move(a_reason) }), true);
		} catch (...) {
			log("server: a connection turned away could not be told why");
		}
		bool closing = false;
		try {
			transports[a_key.first]->Disconnect(a_key.second);
			closing = true;
		} catch (...) {
			log("server: a connection turned away could not be closed; tried again later");
		}
		if (const auto it = peers.find(a_key); it != peers.end()) {
			it->second.refused = true;
			it->second.request = 0;
			it->second.hello = {};
			it->second.connectedAt = closing ? Clock::time_point::max() : timeNow();  // it said hello: not dropped again for saying none
		}
	};
	const auto knownAs = [&](const PeerKey& a_key, std::uint64_t a_identity) {
		const auto account = transports[a_key.first]->Identity(a_key.second);
		return account != 0 ? Known{ account, 0 } : Known{ 0, a_identity };
	};
	// Told no again for a while, for that reason: whom the host turned away or never answered, and whoever was let go of.
	const auto pause = [&](const Known& a_known, std::string_view a_reason) {
		const auto now = timeNow();
		std::erase_if(paused, [&](const auto& a_entry) { return a_entry.second.until <= now; });
		if (a_known != Known{} && paused.size() < 4096) {
			paused[a_known] = { now + options.askAgainAfter, a_reason };
		}
	};
	constexpr std::string_view KEPT_FAILING = "reject.kept_failing";
	// What fails stays where it fails (docs/DESIGN.md, "What fails in the server"): one message, one timed step of one player, one
	// connection. Without some of them the session can't go on (common/ServerVital.h): it ends in good order.
	using ServerVital::Step;
	TickRules::Failures failures;  // of the session's own timed steps
	TickRules::Skipped  skipped;   // the messages left out
	bool                over = false;
	bool                entering = false;  // the hello gone through is let in, and changes the session from here on
	const auto endSession = [&](std::string_view a_what, std::string_view a_why) {
		if (!std::exchange(over, true)) {
			Broken(a_what, a_why);
		}
	};
	const auto step = [&](std::string_view a_name, Step a_step, auto&& a_run) {
		if (over) {
			return;
		}
		try {
			SERVER_PROBE(a_name);
			a_run();
		} catch (...) {
			const auto why = Why();
			if (a_step == Step::kEnds) {
				endSession(a_name, why);
				return;
			}
			try {
				const auto what = failures.Failed(a_name, timeNow(), a_step == Step::kLasting);
				if (what == TickRules::Do::kSay) {
					log(std::format("server: {} failed and is left out: {} (said once; the rest goes on)", a_name, why));
				} else if (what == TickRules::Do::kEnd) {
					endSession(a_name, why);
				}
			} catch (...) {  // no memory for the words
			}
		}
	};
	// A timed step of one player's. One whose steps go on failing loses the connection, and the session goes on: that is whoever could
	// not be told, or else the player whose step it is.
	const auto stepOf = [&](const PeerKey& a_key, std::string_view a_name, auto&& a_run) {
		if (over) {
			return;
		}
		unheard.reset();
		try {
			SERVER_PROBE(a_name);
			a_run();
		} catch (...) {
			const auto why = Why();
			const auto it = peers.find(unheard.value_or(a_key));
			if (it == peers.end() || it->second.letGo) {
				return;
			}
			auto& [key, peer] = *it;
			try {
				const auto what = peer.failures.Failed(a_name, timeNow(), true);
				if (what == TickRules::Do::kSay) {
					log(std::format("server: {} failed and is left out: {} (player {}; said once, the rest goes on)", a_name, why, peer.playerId));
				}
				if (what != TickRules::Do::kEnd) {
					return;
				}
				log(std::format("server: player {} loses the connection, as {} goes on failing: {}", peer.playerId, a_name, why));
			} catch (...) {  // no memory for the words
				return;
			}
			if (hostId != 0 && peer.playerId == hostId) {  // the session is its game's own
				endSession(a_name, why);
				return;
			}
			peer.letGo = true;
			try {  // told why, so its game does not try to get back in; should even that fail, it hears it with its next hello
				pause(knownAs(key, peer.identity), KEPT_FAILING);
				send(key, Protocol::Encode(Protocol::Reject{ Text::GetEnglish(KEPT_FAILING) }), true);
			} catch (...) {
			}
			try {
				transports[key.first]->Disconnect(key.second);  // its kDisconnect event takes them out of the session
			} catch (...) {
				endSession("closing a connection", Why());
			}
		}
	};
	// One not let in, whose own hello, wait or connection failed. Never fails.
	const auto shutOut = [&](const PeerKey& a_key, std::string_view a_why) {
		if (const auto it = peers.find(a_key); it != peers.end()) {
			it->second.held.reset();
			if (it->second.request != 0) {
				askers.Gone(it->second.request, timeNow());
				requestsChanged = true;
			}
		}
		std::string reason;
		try {
			reason = Text::GetEnglish("reject.no_answer");
			log(std::format("server: a connection not let in failed and is left out: {}", a_why));
		} catch (...) {
		}
		refuse(a_key, std::move(reason), "something failed as it was looked at");
	};
	// Rides passed on in messages of at most MAX_RIDES each: to one player (a_to), or to everyone but a_except. a_full: a
	// joiner's list (its first message says so). a_sender: the game that said them (0: the server's own word).
	const auto sendRides = [&](const PeerKey* a_to, const PeerKey* a_except, std::vector<Protocol::Ride> a_rides, bool a_full, std::uint32_t a_sender = 0) {
		for (std::size_t first = 0; first < a_rides.size(); first += Protocol::MAX_RIDES) {
			Protocol::Rides msg{ .sender = a_sender, .full = a_full && first == 0 };
			const auto      end = (std::min)(a_rides.size(), first + Protocol::MAX_RIDES);
			msg.rides.assign(a_rides.begin() + static_cast<std::ptrdiff_t>(first), a_rides.begin() + static_cast<std::ptrdiff_t>(end));
			if (a_to) {
				send(*a_to, Protocol::Encode(msg), true);
			} else {
				broadcast(Protocol::Encode(msg), true, a_except);
			}
		}
	};
	// Raised dead that are down: said to all in the session, a_except aside.
	const auto sendDowns = [&](const std::vector<Protocol::NpcKey>& a_npcs, std::uint32_t a_player, Protocol::UpEnd a_end, const PeerKey* a_except) {
		for (const auto& npc : a_npcs) {
			broadcast(Protocol::Encode(Protocol::NpcUp{ .player = a_player, .key = npc, .what = Protocol::UpWhat::kDown, .end = a_end }), true, a_except);
		}
	};
	// The same for who is in what furniture (MAX_SITS each).
	const auto sendSits = [&](const PeerKey* a_to, const PeerKey* a_except, std::vector<Protocol::Sit> a_sits, bool a_full, std::uint32_t a_sender = 0) {
		for (std::size_t first = 0; first < a_sits.size(); first += Protocol::MAX_SITS) {
			Protocol::Sits msg{ .sender = a_sender, .full = a_full && first == 0 };
			const auto     end = (std::min)(a_sits.size(), first + Protocol::MAX_SITS);
			msg.sits.assign(a_sits.begin() + static_cast<std::ptrdiff_t>(first), a_sits.begin() + static_cast<std::ptrdiff_t>(end));
			if (a_to) {
				send(*a_to, Protocol::Encode(msg), true);
			} else {
				broadcast(Protocol::Encode(msg), true, a_except);
			}
		}
	};
	// A spawn's end: its spawner's game deleted it, or its maker says it is gone from its world. Everything kept under its
	// key goes, in every book, for the key may be the spawner's next spawn's: the engine gives its run-time form ids out
	// again. A book kept by NPC keys is cleared here. The ends of its ride, its sit and its other race are the caller's to
	// send, after its word of who runs what: the games keep a race by key too, and the next one under the key says none.
	// (Let go of, it only unloaded there: what is kept of it stays.)
	// Everything but its loot and what made it: a levelled NPC in its next life is another too (nextLives).
	const auto endLife = [&](const Protocol::NpcKey& a_key, std::vector<Protocol::Ride>& a_ridesEnded, std::vector<Protocol::Sit>& a_sitsEnded, std::vector<Protocol::NpcKey>& a_racesEnded) {
		npcGear.erase(a_key);
		if (npcRaces.erase(a_key) != 0) {
			a_racesEnded.push_back(a_key);
		}
		npcHovers.erase(a_key);
		guards.Gone(a_key);
		fates.Gone(a_key);
		ups.Gone(a_key);
		minds.Gone(a_key);
		dragons.Gone(a_key);
		bodies.Forget(a_key);
		endChange(a_key);  // something else in its place: not so of the next one
		std::ranges::move(rides.Gone(a_key), std::back_inserter(a_ridesEnded));
		std::ranges::move(sits.Gone(a_key), std::back_inserter(a_sitsEnded));
	};
	const auto endNpc = [&](const Protocol::NpcKey& a_key, std::vector<Protocol::Ride>& a_ridesEnded, std::vector<Protocol::Sit>& a_sitsEnded, std::vector<Protocol::NpcKey>& a_racesEnded) {
		endLife(a_key, a_ridesEnded, a_sitsEnded, a_racesEnded);
		made.Erase(a_key);
		loot.Ended(a_key);
	};
	const auto sendRacesEnded = [&](const std::vector<Protocol::NpcKey>& a_npcs) {
		for (const auto& npc : a_npcs) {
			broadcast(Protocol::Encode(Protocol::NpcRace{ .key = npc, .race = 0 }), true, nullptr);
		}
	};
	// Levelled NPCs whose cell brought them back in a_player's game, after their rolls went out: those the session had dead of
	// a life before live again, and nothing kept of the dead one is the new one's. A game that still ran the old body runs it no
	// more (it would hold the living one still), so the next claim takes it. The moves of loot stay in the log: each says its life.
	const auto nextLives = [&](std::uint32_t a_player, const std::vector<Protocol::Roll>& a_rolls, Clock::time_point a_now) {
		std::vector<Protocol::Ride>   ridesEnded;
		std::vector<Protocol::Sit>    sitsEnded;
		std::vector<Protocol::NpcKey> racesEnded;
		Protocol::NpcOwners           free;
		std::size_t                   back = 0;
		for (const auto& roll : a_rolls) {
			const Protocol::NpcKey key{ roll.ref, 0 };
			if (!fates.NextLife(key, roll.life)) {
				continue;
			}
			++back;
			// A body of the last life that a spell has up is one in its caster's world alone from now: everywhere else it is down.
			if (const auto caster = ups.Whose(key); caster != 0) {
				const auto to = peerOf(caster);
				sendDowns({ key }, caster, Protocol::UpEnd::kLeft, to ? &*to : nullptr);
				if (to && caster != a_player) {
					send(*to, Protocol::Encode(Protocol::NpcUp{ .player = a_player, .key = key, .what = Protocol::UpWhat::kLives }), true);
				}
			}
			endLife(key, ridesEnded, sitsEnded, racesEnded);
			const auto owner = npcs.Owner(key);
			if (owner != 0 && owner != a_player && npcs.Claim(owner, { key, Protocol::ClaimWhy::kRelease }, a_now) == NpcBook::Outcome::kReleased) {
				free.owners.push_back({ key, 0 });
			}
		}
		if (back == 0) {
			return;
		}
		log(std::format("server: {} levelled NPC(s) the session had dead came back with their cell in player {}'s game: they live", back, a_player));
		if (!free.owners.empty()) {
			broadcast(Protocol::Encode(free), true, nullptr);
		}
		sendRides(nullptr, nullptr, std::move(ridesEnded), false);
		sendSits(nullptr, nullptr, std::move(sitsEnded), false);
		sendRacesEnded(racesEnded);
	};
	// The same for loose objects' rests (as many as one message holds: Protocol::ObjectRestsFit, by count and parts);
	// sender 0 is the session's word.
	const auto sendObjectRests = [&](const PeerKey* a_to, const PeerKey* a_except, const std::vector<Protocol::ObjectRest>& a_rests, bool a_full, std::uint32_t a_sender = 0) {
		for (std::size_t first = 0;;) {
			const auto end = Protocol::ObjectRestsFit(a_rests, first);
			if (end == first && !(a_full && first == 0)) {
				break;
			}
			Protocol::ObjectRests msg{ .sender = a_sender, .full = a_full && first == 0 };
			msg.rests.assign(a_rests.begin() + static_cast<std::ptrdiff_t>(first), a_rests.begin() + static_cast<std::ptrdiff_t>(end));
			if (a_to) {
				send(*a_to, Protocol::Encode(msg), true);
			} else {
				broadcast(Protocol::Encode(msg), true, a_except);
			}
			if (end == first) {
				break;  // a full list of none: its empty first alone
			}
			first = end;
		}
	};
	// Bodies, MAX_BODIES a message; sender 0 is the session's word. Every body the session still has dead, to a_to.
	const auto sendBodies = [&](const PeerKey& a_to, std::vector<Protocol::Body> a_bodies, bool a_full) {
		for (std::size_t first = 0; first < a_bodies.size() || (a_full && first == 0); first += Protocol::MAX_BODIES) {
			Protocol::Bodies msg{ .sender = 0, .full = a_full && first == 0 };
			const auto       end = (std::min)(a_bodies.size(), first + Protocol::MAX_BODIES);
			for (auto i = first; i < end; ++i) {
				msg.bodies.push_back(std::move(a_bodies[i]));
			}
			send(a_to, Protocol::Encode(msg), true);
		}
	};
	// The life a levelled NPC is in (0: any other).
	const auto lifeOf = [&](const Protocol::NpcKey& a_npc) {
		const auto* roll = a_npc.IsSpawn() ? nullptr : rolls.Of(a_npc.id);
		return roll ? roll->life : 0u;
	};
	const auto deadBodies = [&]() { return bodies.All([&](const Protocol::NpcKey& a_npc) { return fates.IsDead(a_npc); }); };
	// A game's bodies within its budget: only from the NPC's runner (or anyone's while nobody runs it, or the game that said
	// its fall, for its rest) and while the session has it dead, to the others with the sender named; a rest kept.
	const auto judgeBodies = [&](const PeerKey& a_key, const Peer& a_peer, std::vector<Protocol::Body> a_bodies, Clock::time_point a_now) {
		std::erase_if(a_bodies, [&](const Protocol::Body& a_body) {
			const auto owner = npcs.Owner(a_body.key);
			const bool mayTell = owner == 0 || owner == a_peer.playerId || (a_body.kind == Protocol::BodyKind::kRest && bodies.FellBy(a_body.key, a_peer.playerId));
			return bodies.Take(a_peer.playerId, a_body, mayTell, fates.IsDead(a_body.key), a_now, lifeOf(a_body.key)) != BodyBook::Verdict::kPass;
		});
		for (std::size_t first = 0; first < a_bodies.size(); first += Protocol::MAX_BODIES) {
			Protocol::Bodies msg{ .sender = a_peer.playerId };
			const auto       end = (std::min)(a_bodies.size(), first + Protocol::MAX_BODIES);
			msg.bodies.assign(a_bodies.begin() + static_cast<std::ptrdiff_t>(first), a_bodies.begin() + static_cast<std::ptrdiff_t>(end));
			broadcast(Protocol::Encode(msg), true, &a_key);
		}
	};
	// A player's let-gos and rests judged by the book (common/ObjectBook.h): those that stand go to the others (the
	// sender named), and a rest that came second is answered with the one that stands, to its game alone.
	const auto judgeObjectRests = [&](const PeerKey& a_key, const Peer& a_peer, const std::vector<Protocol::ObjectRest>& a_rests, Clock::time_point a_now) {
		std::vector<Protocol::ObjectRest> pass;
		std::vector<Protocol::ObjectRest> answers;
		for (const auto& rest : a_rests) {
			const auto answer = objects.Rest(a_peer.playerId, rest, a_now);
			if (answer.Passes()) {
				pass.push_back(rest);
			} else if (answer.rest) {
				answers.push_back(*answer.rest);
			}
		}
		if (!pass.empty()) {
			sendObjectRests(nullptr, &a_key, pass, false, a_peer.playerId);
		}
		if (!answers.empty()) {
			sendObjectRests(&a_key, nullptr, answers, false);
		}
	};
	const auto tellDuels = [&](const DuelBook::Said& a_said) {
		for (const auto& [to, news] : a_said) {
			if (news.what >= Protocol::DuelWhat::kBegan) {
				log(std::format("server: duel of players {} and {}: {}", news.first, news.second, Protocol::Name(news.what)));
			}
			if (to == 0) {
				broadcast(Protocol::Encode(news), true, nullptr);
			} else if (const auto key = peerOf(to)) {
				send(*key, Protocol::Encode(news), true);
			}
		}
	};
	// The session's enemy level after who is here now (but a_except, on their way out) and what they said, to everyone when
	// it changed. It counts for rolls from here on: what the books hold stays.
	const auto updateLevel = [&](std::uint32_t a_except = 0) {
		std::vector<SessionLevel::Player> here;
		for (const auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart && peer.playerId != a_except) {
				here.push_back({ peer.rollLevel, peer.playerId == hostId });
			}
		}
		const auto next = SessionLevel::Next(options.npcLevel, sessionLevel, here, options.hostIdentity != 0);
		if (next == sessionLevel) {
			return;
		}
		sessionLevel = next;
		log(std::format("server: levelled NPCs are rolled at level {} from now on ({} of {} player(s))", sessionLevel, SessionLevel::Name(options.npcLevel), here.size()));
		broadcast(Protocol::Encode(Protocol::SessionLevelIs{ sessionLevel, options.npcLevel }), true, nullptr);
	};

	// A player's followers as that player leaves: without a goodbye they are kept for them a while yet, if they come back.
	const auto partFollowers = [&](const PeerKey& a_key, const Peer& a_peer, bool a_goodbye) {
		if (followers.Left(a_peer.playerId, timeNow(), a_goodbye)) {
			broadcast(Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true, &a_key);
		}
	};
	// Their horses go with them at once, and one they had borrowed goes back.
	const auto partHorses = [&](const PeerKey& a_key, const Peer& a_peer) {
		if (horses.Left(a_peer.playerId)) {
			broadcast(Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true, &a_key);
		}
	};
	// To each whose loan of a horse ended from outside that it did.
	const auto tellLoansEnded = [&] {
		// Said once: one who can't be told does not take it from the others.
		std::exception_ptr failed;
		for (const auto& [horse, by] : horses.TakeEnded()) {
			for (const auto& [key, peer] : peers) {
				if (peer.joined && peer.playerId == by) {
					try {
						send(key, Protocol::Encode(Protocol::HorseAnswer{ horse.owner, horse.id, Protocol::HorseWord::kEnded }), true);
					} catch (...) {
						failed = std::current_exception();
					}
				}
			}
		}
		if (failed) {
			std::rethrow_exception(failed);
		}
	};
	// The book of horses to everyone, then those: also when somebody could not be told of the book, as they sit on a horse that is no more.
	const auto tellHorses = [&] {
		std::exception_ptr failed;
		try {
			broadcast(Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true, nullptr);
		} catch (...) {
			failed = std::current_exception();
		}
		tellLoansEnded();
		if (failed) {
			std::rethrow_exception(failed);
		}
	};
	// The game that led these scenes leads them no more: whoever still plays one asks for it.
	const auto scenesLost = [&](const std::vector<std::uint32_t>& a_scenes, const PeerKey* a_except) {
		for (const auto scene : a_scenes) {
			broadcast(Protocol::Encode(Protocol::Scene{ .scene = scene, .what = Protocol::SceneWhat::kLost }), true, a_except);
		}
	};
	// An NPC is a_player's to run from now, whoever ran it: everything kept of its runner starts over. a_unsaid: the blows the
	// last runner dealt with no health said since (NpcFates::TakeUnsaid), by hitter, for the new one after it heard a_changes.
	using Unsaid = std::map<std::uint32_t, Protocol::NpcHits>;
	const auto handOver = [&](std::uint32_t a_player, const Protocol::NpcKey& a_npc, std::uint32_t a_was, Clock::time_point a_now, Protocol::NpcOwners& a_changes, Unsaid& a_unsaid) {
		a_changes.owners.push_back({ a_npc, a_player });
		npcGear.erase(a_npc);  // the new runner reports its own
		loot.Born(a_npc);
		rides.Granted(a_npc, a_now);
		sits.Granted(a_npc, a_now);
		if (a_was == a_player) {
			return;
		}
		endChange(a_npc);  // in the last one's world it was
		fates.HandedOver(a_npc, a_was, a_now);
		for (const auto& blow : fates.TakeUnsaid(a_npc, a_player)) {
			auto& hits = a_unsaid[blow.hitter];
			hits.hitter = blow.hitter;
			if (hits.hits.size() < Protocol::MAX_NPC_HITS) {
				hits.hits.push_back(blow.hit);
			}
		}
	};
	// After the owners: the claimant deals them as the runner (TLA+ NpcBlow F6, F7).
	const auto sendUnsaid = [&](const PeerKey& a_to, std::uint32_t a_player, const Unsaid& a_unsaid) {
		for (const auto& [hitter, hits] : a_unsaid) {
			send(a_to, Protocol::Encode(hits), true);
		}
		if (!a_unsaid.empty()) {
			log(std::format("server: blow(s) of {} hitter(s) the last runner dealt with no health said since passed on to player {}, who took the NPC(s) over", a_unsaid.size(), a_player));
		}
	};
	// What a player holds of the session's world goes with them: as they leave the session, or their game goes apart.
	const auto leaveWorld = [&](const PeerKey& a_key, const Peer& a_peer, bool a_goodbye = false) {
		// The NPC they talked with is free for the others.
		(void)talks.Left(a_peer.playerId);
		// Their drops still lying go with them: their game puts each back in its world as it leaves the session.
		const auto withdrawn = drops.Left(a_peer.playerId);
		for (const auto& gone : withdrawn) {
			broadcast(Protocol::Encode(gone), true, &a_key);
		}
		if (!withdrawn.empty()) {
			log(std::format("server: {} item(s) player {} dropped went with them", withdrawn.size(), a_peer.playerId));
		}
		// The dead their spells had up lie again, before they are nobody's.
		sendDowns(ups.Left(a_peer.playerId), a_peer.playerId, Protocol::UpEnd::kLeft, &a_key);
		scenesLost(scenes.Leave(a_peer.playerId), &a_key);
		guards.Left(a_peer.playerId);
		// The NPCs their game ran are nobody's now: the games that have them loaded claim them again. Their spawns go.
		if (const auto released = npcs.Leave(a_peer.playerId); !released.empty()) {
			Protocol::NpcOwners told;
			for (const auto& key : released) {
				told.owners.push_back({ key, 0 });
				npcGear.erase(key);
				npcHovers.erase(key);
				endChange(key);
				fates.Released(key);
				rides.Left(key, timeNow());
				sits.Left(key, timeNow());
			}
			broadcast(Protocol::Encode(told), true, &a_key);
			log(std::format("server: the {} NPC(s) player {} ran are nobody's now", released.size(), a_peer.playerId));
		}
		// What their game made goes from the book: a friend's game that shows one keeps its copy as its own (their twin of it
		// was its own all along) and says it again as its made NPC.
		if (const auto gone = made.Leave(a_peer.playerId); !gone.empty()) {
			log(std::format("server: the {} NPC(s) player {}'s game made are no longer shared from it", gone.size(), a_peer.playerId));
		}
		fates.Left(a_peer.playerId);
		minds.Leave(a_peer.playerId);
		dragons.Leave(a_peer.playerId);
		// What their scripts made of NPCs is over with their world; a game whose own scripts did the same says it again.
		std::erase_if(npcRaces, [&](const auto& a_npc) {
			if (a_npc.first.spawner != a_peer.playerId && a_npc.second.by != a_peer.playerId) {
				return false;
			}
			broadcast(Protocol::Encode(Protocol::NpcRace{ .key = a_npc.first }), true, &a_key);
			return true;
		});
		std::erase_if(npcHovers, [&](const auto& a_npc) { return a_npc.spawner == a_peer.playerId; });
		// Their ride, and those of the NPCs their game ran, end: the others get the riders off.
		if (auto ended = rides.Leave(a_peer.playerId); !ended.empty()) {
			sendRides(nullptr, &a_key, std::move(ended), false);
		}
		// And whatever furniture they and their NPCs were in: the others stand them up.
		if (auto ended = sits.Leave(a_peer.playerId); !ended.empty()) {
			sendSits(nullptr, &a_key, std::move(ended), false);
		}
		// What they held or threw is nobody's now (the others' games end a hold that stops coming).
		objects.Leave(a_peer.playerId);
		bodies.Leave(a_peer.playerId);
		chests.Left(a_peer.playerId);
		houseHeldLeft = houseHeld.Left(a_peer.playerId) || houseHeldLeft;
		partFollowers(a_key, a_peer, a_goodbye);
		sides.Left(a_peer.playerId);
		groupDown.Up(a_peer.playerId);
		partHorses(a_key, a_peer);
		rests.Left(a_peer.playerId, timeNow());  // their yes is not waited for any more, and their own ask ends
		updateLevel(a_peer.playerId);
	};
	// A joined player is gone: the others hear it.
	const auto left = [&](const PeerKey& a_key, const Peer& a_peer, std::string_view a_why, bool a_goodbye = false) {
		log(std::format("server: player {} left ({})", a_peer.playerId, a_why));
		tellDuels(duels.Left(a_peer.playerId));  // before the others forget them: the notice has their name
		broadcast(Protocol::Encode(Protocol::PlayerLeft{ a_peer.playerId }), true, &a_key);
		for (auto& [key, peer] : peers) {
			peer.modLooksOut.Forget(a_peer.playerId);
		}
		room.Left(a_peer.playerId);
		if (room.Known()) {
			broadcast(Protocol::Encode(room.Room()), true, &a_key);
		}
		if (a_peer.playerId == hostId) {
			hostId = 0;  // the rules stay: the session goes on as it was played
			saidRequests = {};  // it comes back with no list
			requestsChanged = true;
			nextSaid = {};
		}
		if (!a_peer.apart) {
			leaveWorld(a_key, a_peer, a_goodbye);  // one apart holds nothing of it
		} else if (a_goodbye) {
			partFollowers(a_key, a_peer, true);  // but their followers, kept since they went apart
		}
	};

	// Whose clock is the session's: the host's game while it is in, else the player in the session longest (a dedicated
	// server's session, or the host gone or apart), the lower player id on a tie; 0 with nobody in. As the sister project's.
	const auto clockOwner = [&]() -> std::uint32_t {
		const Peer* longest = nullptr;
		for (const auto& [key, peer] : peers) {
			if (!peer.joined || peer.apart) {
				continue;
			}
			if (hostId != 0 && peer.playerId == hostId) {
				return hostId;
			}
			if (!longest || peer.joinedAt < longest->joinedAt || (peer.joinedAt == longest->joinedAt && peer.playerId < longest->playerId)) {
				longest = &peer;
			}
		}
		return longest ? longest->playerId : 0;
	};

	// Everybody down, and nobody left to help (common/GroupBook.h): each one's own game is told where they start again.
	const auto startGroupAgain = [&](Clock::time_point a_now) {
		if (!rules.groupUp || std::ranges::none_of(peers, [](const auto& a_entry) { return a_entry.second.downed.has_value(); })) {
			return;
		}
		std::vector<GroupBook::Seen> seen;
		for (const auto& [key, peer] : peers) {
			if (!peer.joined || peer.apart) {
				continue;  // not of this world: no help from there
			}
			constexpr auto  AWAY = Protocol::kStatusTravelling | Protocol::kStatusInMenu;
			GroupBook::Seen one{ .player = peer.playerId, .inWorld = peer.status.has_value() };
			one.waiting = peer.downed && peer.downed->state == 1;
			one.away = !peer.downed && (!peer.status || (peer.status->flags & AWAY) != 0);
			one.dead = !peer.downed && peer.status && peer.status->health == 0 && (peer.status->flags & Protocol::kStatusTravelling) == 0;
			if (one.waiting) {
				one.left = std::chrono::seconds{ peer.downed->secondsLeft } - std::chrono::duration_cast<std::chrono::seconds>(a_now - peer.downedAt);
			}
			seen.push_back(one);
		}
		for (const auto& start : groupDown.Tick(seen, a_now)) {
			if (const auto key = peerOf(start.player)) {
				log(std::format("server: everybody is down: player {} starts again {}", start.player, start.word.spot ? "at a safe spot" : "where they lie"));
				send(*key, Protocol::Encode(start.word), true);
			}
		}
	};

	// What the rest book has to say: to one player, or to everyone (the asker too). An ask's turns are in the log by number.
	const auto sendRests = [&](Clock::time_point a_now) {
		using State = Protocol::RestState;
		for (const auto& [to, state] : rests.Take(a_now)) {
			const auto packet = Protocol::Encode(state);
			if (to != 0) {
				if (const auto key = peerOf(to)) {
					send(*key, packet, true);
				}
			} else {
				broadcast(packet, true, nullptr);
			}
			if (state.phase == State::kPassed) {
				log(std::format("server: rest {}: {:.2f} hours passed, player {}'s of {} agreed; player {} moves the session's clock", state.ask, state.passed, state.asker,
					state.hours, state.by));
			} else if (state.phase == State::kEnded && state.end != State::kTooSoon) {
				log(std::format("server: rest {}: player {}'s ask for {} hours ended with none passed (why {}, by player {})", state.ask, state.asker, state.hours, state.end, state.by));
			}
		}
	};

	// Every kept door state to one game, the session's word (player id 0), in the order first reported.
	// ... and every piece uses switched or moved.
	const auto sendRefs = [&](const PeerKey& a_to) {
		for (const auto& state : refs.All()) {
			send(a_to, Protocol::Encode(state, MT::kRemoteRefState), true);
		}
		for (const auto& packet : Protocol::UseMarkBatches(marks.All(), MT::kUseMarks)) {
			send(a_to, packet, true);
		}
		for (auto& group : puzzles.All()) {
			send(a_to, Protocol::Encode(Protocol::Puzzles{ .group = std::move(group) }, MT::kPuzzleWords), true);
		}
	};

	// The group's sides are others now: every game hears them, and how it stands (common/SideBook.h).
	const auto saySides = [&]() {
		for (std::size_t story = 0; story < Protocol::MAX_SIDE_STORIES; ++story) {
			if (const auto group = sides.Of(story); group.side != Protocol::kNoSide) {
				log(std::format("server: in story {} the group is on side {}{}{}", story, group.side,
					group.from != Protocol::kNoSide ? std::format(", it was on {}", group.from) : std::string{},
					group.by != 0 ? std::format(" (player {} chose)", group.by) : std::string{ " (the host's world)" }));
			}
		}
		for (const auto& [key, peer] : peers) {
			if (const auto word = peer.joined && !peer.apart ? sides.For(peer.playerId) : std::nullopt) {
				send(key, Protocol::Encode(*word), true);
			}
		}
	};

	// Every run that is on, then every kept quest entry to one game, the session's word (player id 0), in the books'
	// order: the runs first, so a game starts a quest with the host's references in its aliases before its stages.
	const auto sendQuests = [&](const PeerKey& a_to) {
		for (const auto& run : questRuns.Live()) {
			send(a_to, Protocol::Encode(run, MT::kRemoteQuestRun), true);
		}
		for (const auto& packet : Protocol::Batches(quests.All(), MT::kRemoteQuests, 0)) {
			send(a_to, packet, true);
		}
		// ... and what their objects gave: that game gives its player what they lack of it once it has made the stages
		for (const auto& packet : Protocol::GiftBatches(gifts.All(), MT::kRemoteQuestGifts, 0, true)) {
			send(a_to, packet, true);
		}
	};

	// The session clock's day now (the owner's GameDaysPassed, a report at most a few seconds old), by which a harvest is
	// dated and aged: none without a clock.
	const auto sessionDay = [&]() -> std::optional<double> {
		if (!sessionClock) {
			return std::nullopt;
		}
		return static_cast<double>(sessionClock->daysPassed);
	};

	// Every kept pickup not that player's own to one game (a joiner, or one that loaded a save), each harvest aged by the
	// session's clock, marked a catch-up.
	const auto sendPickups = [&](const PeerKey& a_to, std::uint32_t a_playerId) {
		for (const auto& packet : Protocol::PickupBatches(pickups.For(a_playerId, sessionDay()), MT::kRemotePickups, true)) {
			send(a_to, packet, true);
		}
	};

	// Every trigger area set off, that player's own too: a save of theirs from before has it to walk into again, which starts it
	// for them alone (the others had it).
	const auto sendTriggers = [&](const PeerKey& a_to) {
		for (const auto& packet : Protocol::TriggerBatches(triggers.All())) {
			send(a_to, packet, true);
		}
	};

	// Every kept trap not that player's own to one game (a joiner, or one that loaded a save), marked a catch-up.
	const auto sendTraps = [&](const PeerKey& a_to, std::uint32_t a_playerId) {
		for (const auto& packet : Protocol::TrapBatches(traps.For(a_playerId), MT::kRemoteTraps, true)) {
			send(a_to, packet, true);
		}
	};

	// What lies on every altar, once the game's own changes that its world does not hold (a load took them back) are put right, and
	// what is its player's by that. The others hear of an altar that is another now.
	const auto sendAltars = [&](const PeerKey& a_to, std::uint32_t a_player, const Protocol::AltarAsk& a_ask) {
		auto                         since = altars.Since(a_player, a_ask.known);
		std::vector<Protocol::Altar> news;
		for (const auto ref : since.changed) {
			news.push_back(*altars.Find(ref));
		}
		for (const auto& packet : Protocol::AltarBatches(news, MT::kRemoteAltars)) {
			broadcast(packet, true, &a_to);
		}
		if (!since.handed.empty()) {
			log(std::format("server: player {} has a world from before they took {} thing(s) off its altars: handed to them", a_player, since.handed.size()));
		}
		const Protocol::AltarBatch answer{ .ask = a_ask.ask, .session = altars.Session(), .stamp = since.stamp, .handed = std::move(since.handed) };
		for (const auto& packet : Protocol::AltarBatches(altars.All(), MT::kRemoteAltars, false, &answer)) {
			send(a_to, packet, true);
		}
	};

	// The moves from a game's ledger on (its world holds the ones before), as a catch-up named by its ask, then the log's
	// id and next number: the game makes the catch-up's moves its world lacks (a load took them from its world, its own
	// among them), and takes the moves passed on after it as they come.
	const auto sendLoot = [&](const PeerKey& a_to, std::uint32_t a_player, const Protocol::LootAsk& a_ask) {
		const auto start = loot.StartFor(a_ask.logId, a_ask.from);
		for (const auto& packet : Protocol::LootBatches(loot.For(a_player, start), MT::kRemoteLoot, a_ask.ask)) {
			send(a_to, packet, true);
		}
		send(a_to, Protocol::Encode(Protocol::LootCaughtUp{ .ask = a_ask.ask, .logId = loot.Id(), .from = start, .next = loot.Next() }), true);
		loot.Told(a_player);
	};

	// To each game what its player may of the houses, when it is news to it (kHouseRights).
	const auto tellRights = [&](const PeerKey& a_key, Peer& a_peer) {
		Protocol::HouseRights rights{ .session = houses.Default() };
		if (const auto own = houses.Of(a_peer.playerId)) {
			rights.rule = own->rule;
			rights.chosen.assign(own->chosen.begin(), own->chosen.end());
		}
		for (auto& [house, owner] : houses.ClosedTo(a_peer.playerId)) {
			rights.closed.push_back({ house, std::move(owner) });
		}
		rights.held = houseHeld.All();
		auto packet = Protocol::Encode(rights);
		if (packet != a_peer.housesSaid) {
			send(a_key, packet, true);
			a_peer.housesSaid = std::move(packet);
		}
	};
	const auto tellHouses = [&] {
		for (auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart) {
				tellRights(key, peer);
			}
		}
	};
	const auto sayHouses = [&](Peer& a_peer, const Protocol::HouseClaim& a_claim) {
		a_peer.housesHeard = true;
		const auto own = [&] {
			const auto owner = houses.Of(a_peer.playerId);
			return owner ? owner->houses : std::set<std::uint32_t>{};
		};
		const auto was = own();
		const auto refused = houses.Refused();
		const bool changed = houses.Say(a_peer.playerId, { a_peer.name, { a_claim.houses.begin(), a_claim.houses.end() }, a_claim.rule, { a_claim.chosen.begin(), a_claim.chosen.end() } }, timeNow());
		if (refused == 0 && houses.Refused() != 0) {
			log(std::format("server: {} players own houses in this session, its most; player {}'s chests stay open to all (said once)", Houses::Book::MAX_OWNERS, a_peer.playerId));
		}
		const auto now = own();
		for (const auto house : was) {
			if (!now.contains(house)) {
				housesLeft[{ a_peer.playerId, house }] = loot.Next();
				chests.Lost(a_peer.playerId, house);
			}
		}
		// A house theirs from now on: what was taken from its chests while the session didn't know that is not taken from their own
		// copy, if their rule shuts its maker out (Houses::BeforeOwner). (Their game asks for the moves it lacks only after this word.)
		std::size_t withheld = 0;
		for (const auto house : now) {
			if (was.contains(house)) {
				continue;
			}
			const auto          left = housesLeft.find({ a_peer.playerId, house });
			Houses::BeforeOwner before;
			withheld += loot.Withhold(a_peer.playerId, left != housesLeft.end() ? left->second : 1, [&](const Protocol::LootEntry& a_move) {
				return a_move.spawner == 0 && (a_move.house != 0 ? a_move.house == house : chests.In(a_move.holderId, house)) && !houses.LetsIn(a_peer.playerId, a_move.playerId) &&
				       before.Withholds(a_move);
			});
			if (left != housesLeft.end()) {
				housesLeft.erase(left);
			}
		}
		if (withheld != 0) {
			log(std::format("server: {} move(s) at the chests of player {}'s houses, made by others before their game said the houses are theirs, are kept out of their copies", withheld, a_peer.playerId));
		}
		if (changed) {
			log(std::format("server: player {} owns {} houses, their chests' rule {} with {} chosen", a_peer.playerId, a_claim.houses.size(), static_cast<unsigned>(a_claim.rule), a_claim.chosen.size()));
		}
		if (houseHeld.Say(a_peer.playerId, a_claim.held) || changed) {
			tellHouses();
		}
	};

	// A game's record of what its world holds of the drops (a welcome, a load): the book made to agree with it, every
	// game told what changed (its own offers its world still has to it alone), then every item lying there, to it.
	const auto reconcileDrops = [&](const PeerKey& a_key, const Peer& a_peer, const Protocol::DropRecord& a_record) {
		const auto result = drops.Reconcile(a_peer.playerId, a_record, dropBook);
		for (const auto& gone : result.withdrawn) {
			broadcast(Protocol::Encode(gone), true, nullptr);
		}
		for (const auto& drop : result.returned) {
			broadcast(Protocol::Encode(drop, MT::kDropPlaced), true, nullptr);
		}
		for (const auto& drop : result.confirmed) {
			broadcast(Protocol::Encode(drop, MT::kDropPlaced), true, nullptr);
		}
		for (const auto& gone : result.unoffered) {
			send(a_key, Protocol::Encode(gone), true);
		}
		if (result.dupRisk != 0) {
			dupRisk += result.dupRisk;
			log(std::format("server: player {}'s world holds {} item(s) another player took too (a save from before they dropped it); both keep it ({} so far)",
				a_peer.playerId, result.dupRisk, dupRisk));
		}
		if (!result.withdrawn.empty() || !result.returned.empty()) {
			log(std::format("server: player {}'s world: {} dropped item(s) are in it, {} lie there again", a_peer.playerId, result.withdrawn.size(),
				result.returned.size()));
		}
		for (const auto& drop : result.yours) {
			send(a_key, Protocol::Encode(drop, MT::kDropYours), true);
		}
		if (!result.yours.empty()) {
			log(std::format("server: {} item(s) player {} took go into their own world: it lacks them, and whose they were has left", result.yours.size(), a_peer.playerId));
		}
		for (const auto& packet : Protocol::DropLists(drops.Lying())) {
			send(a_key, packet, true);
		}
		for (const auto& packet : Protocol::DropLists(result.lent, MT::kDropsLent)) {
			send(a_key, packet, true);
		}
	};

	const auto dropsSaved = [&](const Peer& a_peer, const Protocol::DropsSaved& a_saved) {
		// Told first, then written down: one who could not be told hears it with the taker's next save, which says all of them.
		for (const auto& [owner, ids] : drops.NewlySaved(a_peer.playerId, a_saved.ids)) {
			if (const auto to = peerOf(owner)) {
				send(*to, Protocol::Encode(Protocol::DropsSaved{ ids }), true);
			}
			(void)drops.Saved(a_peer.playerId, ids);
		}
	};

	// Two of one quest's alias, shared by two games, that came to stand as twins (MadeBook::Merges): the later one's maker
	// lets it go (everyone hears it is nobody's: their copies of it go) and shows the earlier through it.
	const auto mergeMade = [&](Clock::time_point a_now) {
		if (a_now < nextMerge || made.Size() < 2) {
			return;
		}
		nextMerge = a_now + MadeBook::MERGE_EVERY;
		for (const auto& merge : made.Merges()) {
			const auto maker = merge.later.spawner;
			// The maker hears it first (so it never claims it back as its own on hearing it is nobody's), then everyone.
			if (const auto to = peerOf(maker)) {
				send(*to, Protocol::Encode(Protocol::NpcMadeAnswers{ .answers = { { merge.later, Protocol::MadeVerdict::kTwin, merge.earlier } } }), true);
			}
			if (npcs.Claim(maker, Protocol::NpcClaim{ merge.later, Protocol::ClaimWhy::kRelease }, a_now) == NpcBook::Outcome::kReleased) {
				npcGear.erase(merge.later);
				npcRaces.erase(merge.later);
				npcHovers.erase(merge.later);
				fates.Released(merge.later);
				fates.HandedOver(merge.later, maker, a_now);
				rides.Left(merge.later, a_now);
				sits.Left(merge.later, a_now);
				broadcast(Protocol::Encode(Protocol::NpcOwners{ .owners = { { merge.later, 0 } } }), true, nullptr);
			}
			log(std::format("server: player {}'s made NPC {:08X} stands as the twin of player {}'s {:08X}: it shows that one now", maker, merge.later.id, merge.earlier.spawner,
				merge.earlier.id));
		}
	};

	// Nothing kept of any world: a session's first player came in, or everyone starts a new game together.
	const auto newWorld = [&] {
		refs.Clear();
		refsFullSaid = false;
		quests.Clear();        // the quests
		questsFullSaid = false;
		questRuns.Clear();     // their runs
		questRunsFullSaid = false;
		gifts.Clear();         // what their objects gave
		giftsFullSaid = false;
		prints.Clear();        // what they look like
		printsFullSaid = false;
		coopRules.clear();     // and how they are judged
		sides.Clear();         // and which side it was on
		sessionClock.reset();  // its clock was another world's
		sessionDays.Clear();
		dragonWait = {};       // as was its wait for a dragon
		minds.Clear();         // and what was on its NPCs' minds
		dragons = {};          // and its dragon attacks
		loot.Restart((std::uint64_t{ random() } << 32) | random());  // its loot, under a new log id
		lootFullSaid = false;
		houses.Clear();        // and who owned a house in it
		houseHeld.Clear();
		chests.Clear();
		housesLeft.clear();
		drops.Clear();         // what lay about in it (its numbers go on), under a new book's id
		dropBook = (std::uint64_t{ random() } << 32) | random() | 1;
		broadcast(Protocol::Encode(Protocol::DropBook{ dropBook }), true, nullptr);
		npcRaces.clear();      // what its NPCs had become
		npcHovers.clear();
		npcsChanged.clear();   // nor which of them were something else
		scenes.Clear();        // nor who led its scenes
		guards.Clear();        // nor whom its scripts let be hurt
		for (const auto& up : ups.All()) {
			sendDowns({ up.key }, up.player, Protocol::UpEnd::kLeft, nullptr);
		}
		ups.Clear();           // nor whom a spell had up in it
		fates.Clear();         // the deaths and wounds of the last one are not this one's
		rides.Clear();         // nor its rides
		sits.Clear();          // nor who sat where
		objects.Clear();       // nor where its loose objects lay
		bodies.Clear();        // nor how its dead lie
		talks.Clear();         // nor who talked with whom
		pickups.Clear();       // nor what was taken from its world
		pickupsFullSaid = false;
		traps.Clear();         // nor what became of its traps
		altars.Clear();        // nor what lay on its altars
		altarsFullSaid = false;
		trapsFullSaid = false;
		triggers.Clear();      // nor the areas walked into
		triggersFullSaid = false;
		marks.Clear();         // nor what uses switched and moved in it
		marksFullSaid = false;
		puzzles.Clear();       // nor how its puzzles stood
		puzzlesFullSaid = false;
		hostWorld.reset();     // nor which world the host was in
		otherWorld = false;
		if (!followers.All().empty()) {
			broadcast(Protocol::Encode(Protocol::FollowerOwners{}), true, nullptr);  // the games still in it would keep the old word
		}
		followers = {};        // nor whose its followers were
		if (!horses.Entries().empty()) {
			broadcast(Protocol::Encode(Protocol::HorseOwners{}), true, nullptr);
		}
		horses = {};           // ... and its horses
		rests.NewWorld(timeNow());  // nor who would sleep in it: an ask ends for all, and who is in the new one may ask at once
		for (const auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart) {
				rests.Joined(peer.playerId, timeNow());
			}
		}
		mapBook = {};          // nor the places found in it
		sessionLevel = 0;      // nor its enemies: their level, and what they were rolled as
		rolls.Clear();
		zoneLevels.Clear();
		rollsFullSaid = false;
	};

	const auto sendMade = [&](const PeerKey& a_key) {
		if (auto all = made.All(); !all.empty()) {
			for (std::size_t first = 0; first < all.size(); first += Protocol::MAX_NPC_MADES) {
				Protocol::NpcMades msg{ .full = first == 0 };
				const auto         end = (std::min)(all.size(), first + Protocol::MAX_NPC_MADES);
				msg.mades.assign(all.begin() + static_cast<std::ptrdiff_t>(first), all.begin() + static_cast<std::ptrdiff_t>(end));
				send(a_key, Protocol::Encode(msg), true);
			}
		}
	};
	const auto sendDead = [&](const PeerKey& a_key, const Peer& a_peer) {
		if (auto dead = fates.Dead(sessionDays.Now()); !dead.empty()) {
			send(a_key, Protocol::Encode(Protocol::NpcDeaths{ .full = true, .deaths = std::move(dead) }), true);
		}
		// Of those dead, the ones a spell has up: to one that said so already (it was apart); a joiner's game asks (kReads).
		if (a_peer.readsUps) {
			for (const auto& up : ups.All()) {
				send(a_key, Protocol::Encode(up), true);
			}
		}
	};

	// The session's world, all of it, to one game: a joiner's after its welcome, or one that was apart and is back.
	const auto sendWorld = [&](const PeerKey& a_key, Peer& a_peer) {
		send(a_key, Protocol::Encode(Protocol::PingWord{ .word = Protocol::PingWord::kPassedOn }), true);  // so its game says what its pings mean
		a_peer.housesSaid.clear();
		tellRights(a_key, a_peer);  // before anything of a chest
		send(a_key, Protocol::Encode(Protocol::DropBook{ dropBook }), true);  // its game's record of drops is of this book
		for (const auto& [key, peer] : peers) {
			if (peer.joined && !peer.apart && key != a_key) {
				if (peer.looks) {
					send(a_key, Protocol::Encode(Protocol::RemoteLooks{ peer.playerId, *peer.looks }), true);
				}
				if (peer.blows) {
					send(a_key, Protocol::Encode(*peer.blows), true);
				}
				if (peer.sneaks) {
					send(a_key, Protocol::Encode(*peer.sneaks), true);
				}
				if (peer.face) {
					send(a_key, Protocol::Encode(Protocol::RemoteFace{ peer.playerId, *peer.face }), true);
				}
				if (peer.status) {
					send(a_key, Protocol::Encode(Protocol::RemoteStatus{ peer.playerId, *peer.status }), true);
				}
				if (peer.hovers) {
					send(a_key, Protocol::Encode(Protocol::Hover{ .player = peer.playerId, .hovers = true }), true);
				}
				if (peer.waypoint.worldspace != 0) {
					send(a_key, Protocol::Encode(peer.waypoint), true);
				}
				for (std::size_t kind = 0; kind < peer.modLooks.size(); ++kind) {
					a_peer.modLooksOut.Put(peer.playerId, static_cast<Protocol::ModLookKind>(kind), peer.modLooks[kind]);
				}
			}
		}
		// The session's enemies, after the players and before anything that could bring one into the joiner's world: the level
		// (always: its game rolls its own until it hears one), the zones' and what each NPC was rolled as.
		send(a_key, Protocol::Encode(Protocol::SessionLevelIs{ sessionLevel, options.npcLevel }), true);
		for (const auto& packet : Protocol::ZoneBatches(zoneLevels.All(), false)) {
			send(a_key, packet, true);
		}
		for (const auto& packet : Protocol::RollBatches(rolls.All(), MT::kSessionRolls)) {
			send(a_key, packet, true);
		}
		// The session's doors, after the players: what was opened, closed, locked and picked before they came.
		sendRefs(a_key);
		for (const auto& packet : Protocol::PlanBatches(prints.All())) {
			send(a_key, packet, true);  // ... and what its mods' quests look like: ahead of what was done in them
		}
		if (!coopRules.empty()) {
			for (const auto& packet : Protocol::RuleBatches(coopRules)) {
				send(a_key, packet, true);  // ... and how the host's rules files have them judged
			}
		}
		if (!sides.Marks().empty()) {
			for (const auto& packet : Protocol::SideRowBatches(sides.Marks())) {
				send(a_key, packet, true);  // ... and which of them have two sides: its game says its own before it makes anything of them
			}
		}
		sendQuests(a_key);  // ... and its quests: the stages done, the objectives, the ends
		sendPickups(a_key, a_peer.playerId);  // ... and what the others took from the world (theirs is in their world)
		sendTraps(a_key, a_peer.playerId);    // ... and the traps the others set off or disarmed
		sendTriggers(a_key);                  // ... and the trigger areas the group walked into
		// ... and its clock, while the game that said it still owns it (a report is at most a few seconds old)
		if (sessionClock && sessionClock->playerId != a_peer.playerId && sessionClock->playerId == clockOwner()) {
			send(a_key, Protocol::Encode(*sessionClock, MT::kRemoteClock), true);
		}
		// What made each NPC the games made as they ran (a full list first, in the order heard, so the joiner's own made
		// NPCs are told apart from them), then who runs each NPC (a full list; a game forgets what it knew at each
		// welcome), and their gear. Nothing when there are none: there is nothing to forget.
		sendMade(a_key);
		if (auto all = followers.All(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::FollowerOwners{ std::move(all) }), true);
		}
		if (auto all = horses.Entries(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::HorseOwners{ std::move(all) }), true);
		}
		if (auto all = npcs.All(); !all.empty()) {
			send(a_key, Protocol::Encode(Protocol::NpcOwners{ .full = true, .owners = std::move(all) }), true);
		}
		for (const auto& [npc, gear] : npcGear) {
			send(a_key, Protocol::Encode(gear), true);
		}
		for (const auto& [npc, form] : npcRaces) {
			send(a_key, Protocol::Encode(Protocol::NpcRace{ .key = npc, .race = form.race }), true);
		}
		for (const auto& npc : npcHovers) {
			if (npcs.Owner(npc) != 0) {
				send(a_key, Protocol::Encode(Protocol::Hover{ .key = npc, .hovers = true }), true);
			}
		}
		for (const auto& npc : npcsChanged) {
			send(a_key, Protocol::Encode(Protocol::NpcChanged{ .key = npc, .changed = true }), true);
		}
		for (const auto& word : guards.All()) {
			send(a_key, Protocol::Encode(word), true);
		}
		// The health of the NPCs run now and those the session has dead (NpcFates.h): a joiner's copies show them so (one
		// its save has dead is raised), and its game kills the dead ones it has alive. Nothing when there are none.
		if (auto said = fates.Healths(); !said.empty()) {
			send(a_key, Protocol::Encode(Protocol::NpcHealths{ .npcs = std::move(said) }), true);
		}
		sendDead(a_key, a_peer);
		// What is on the NPCs' minds, with what is left of each (after the owners: who runs an NPC goes on with it).
		for (const auto& packet : Protocol::MindMessages(minds.All(timeNow()))) {
			send(a_key, packet, true);
		}
		for (std::size_t at = 0; at < dragons.All().size(); at += Protocol::MAX_DRAGON_ATTACKS) {
			const auto begin = dragons.All().begin() + static_cast<std::ptrdiff_t>(at);
			const auto count = (std::min)(dragons.All().size() - at, Protocol::MAX_DRAGON_ATTACKS);
			send(a_key, Protocol::Encode(Protocol::DragonAttacks{ .attacks = { begin, begin + static_cast<std::ptrdiff_t>(count) } }), true);
		}
		// And the wait for the next: a host's game says it for each who joins, a dedicated server has none.
		if (const auto left = dragonWait.Left(); left && hostId == 0) {
			send(a_key, Protocol::Encode(*left), true);
		}
		// Who rides what (after the owners: an NPC rider's ride is read against its runner).
		if (auto all = rides.All(); !all.empty()) {
			sendRides(&a_key, nullptr, std::move(all), true);
		}
		// Who is in what furniture (after the owners, as the rides).
		if (auto all = sits.All(); !all.empty()) {
			sendSits(&a_key, nullptr, std::move(all), true);
		}
		// Who is down now (a joiner's game kneels their stand-ins and may help them up).
		for (const auto& [key, other] : peers) {
			if (other.joined && key != a_key && other.downed) {
				send(a_key, Protocol::Encode(*other.downed), true);
			}
		}
		// The map markers the session found, as the session's (finder 0: no notice of who found each).
		for (auto& part : mapBook.All()) {
			send(a_key, Protocol::Encode(Protocol::MapMarkers{ 0, std::move(part) }), true);
		}
		// Where the session's loose objects came to rest (the session's word: sender 0).
		if (auto all = objects.All(); !all.empty()) {
			sendObjectRests(&a_key, nullptr, all, true);
		}
		// How its dead lie (after the deaths: a copy is laid once it is dead).
		if (auto all = deadBodies(); !all.empty()) {
			sendBodies(a_key, std::move(all), true);
		}
		rests.Joined(a_peer.playerId, timeNow());  // an ask that stands is theirs to answer too: said to them with the loop's next word
	};

	// The host's bans for the host's own game: its menu lists them, the newest first.
	const auto tellHost = [&](const PeerKey& a_key, Protocol::HostResult a_result) {
		Protocol::HostInfo info{ .result = a_result };
		for (auto it = bans.Entries().rbegin(); it != bans.Entries().rend() && info.bans.size() < Protocol::MAX_BANS_SENT; ++it) {
			info.bans.push_back({ it->Id(), it->bannedAt, it->name });
		}
		send(a_key, Protocol::Encode(info), true);
	};
	const auto saveBans = [&] {
		if (options.banFile.empty()) {
			return true;
		}
		if (bans.Save(options.banFile)) {
			return true;
		}
		log("server: the ban list could not be written; it holds until the server stops");
		return false;
	};
	// Takes a player out of the session with the reason, as a leave: the others hear it.
	const auto remove = [&](const PeerKey& a_key, bool a_banned) {
		const auto it = peers.find(a_key);
		letIn.erase(knownAs(a_key, it->second.identity));  // the host is asked about them again
		send(a_key, Protocol::Encode(Protocol::Removed{ a_banned }), true);
		const auto peer = std::move(it->second);
		peers.erase(it);  // what it still sends is from nobody
		left(a_key, peer, a_banned ? "banned by the host" : "removed by the host");
		transports[a_key.first]->Disconnect(a_key.second);
		players = countPlayers();
	};
	// Puts one on the ban list; none when there is nothing to know them by, or the list is full.
	const auto addBan = [&](std::uint64_t a_account, std::uint64_t a_identity, const std::string& a_name) {
		const auto now = std::chrono::duration_cast<std::chrono::seconds>((options.dateNow ? options.dateNow() : std::chrono::system_clock::now()).time_since_epoch()).count();
		return bans.Add(a_account, a_identity, static_cast<std::uint64_t>(now), a_name);
	};
	// One the host sent away: the chests of their houses are nobody's again, until they are back and say so.
	const auto forgetHouses = [&](std::uint32_t a_player) {
		const auto owner = houses.Of(a_player);
		if (!owner) {
			return;
		}
		const auto were = owner->houses;
		(void)houses.Say(a_player, {}, timeNow());
		chests.Left(a_player);
		for (const auto house : were) {
			housesLeft[{ a_player, house }] = loot.Next();
		}
		tellHouses();
	};

	// The host's own game asks (kHostCommand). Log lines name players by number and bans by alias.
	const auto hostCommand = [&](const Protocol::HostCommand& a_command) {
		using Result = Protocol::HostResult;
		if (a_command.action == Protocol::HostAction::kUnban) {
			if (!bans.Remove(a_command.ban)) {
				return Result::kRefused;
			}
			log(std::format("server: ban {} lifted by the host ({} left)", BanList::AliasOf(a_command.ban), bans.Size()));
			return saveBans() ? Result::kDone : Result::kNotSaved;
		}
		const auto target = std::ranges::find_if(peers, [&](const auto& a_entry) { return a_entry.second.joined && a_entry.second.playerId == a_command.playerId; });
		if (target == peers.end() || a_command.playerId == hostId) {
			return Result::kRefused;
		}
		const auto key = target->first;
		if (a_command.action == Protocol::HostAction::kKick) {
			remove(key, false);
			forgetHouses(a_command.playerId);
			return Result::kDone;
		}
		const auto entry = addBan(transports[key.first]->Identity(key.second), target->second.identity, target->second.name);
		if (!entry) {
			log(std::format("server: player {} can't be banned (nothing to know them by, or the list is full); removed", a_command.playerId));
			remove(key, false);
			forgetHouses(a_command.playerId);
			return Result::kNotBanned;
		}
		log(std::format("server: player {} is banned ({}; {} in the list)", a_command.playerId, entry->Alias(), bans.Size()));
		remove(key, true);
		forgetHouses(a_command.playerId);
		return saveBans() ? Result::kDone : Result::kNotSaved;
	};

	// One who may come in but for the host's word: they wait for it, or are told no at once.
	const auto askHost = [&](const PeerKey& a_key, Peer& a_peer, const Protocol::Hello& a_hello, std::span<const std::uint8_t> a_data) {
		const auto now = timeNow();
		const auto known = knownAs(a_key, a_hello.identity);
		if (const auto it = paused.find(known); it != paused.end() && it->second.until > now) {
			refuse(a_key, Text::GetEnglish(it->second.reason), "the host turned them away, or did not answer, a moment ago");
			return;
		}
		// The same player on a new connection: the old one, which may be dead, waits no more. Their place in the list is the same.
		if (known != Known{}) {
			const auto older = std::ranges::find_if(peers, [&](const auto& a_entry) {
				return a_entry.second.request != 0 && a_entry.first != a_key && knownAs(a_entry.first, a_entry.second.identity) == known;
			});
			if (older != peers.end()) {
				refuse(older->first, Text::GetEnglish("reject.elsewhere"), "asked to join again on a new connection");
			}
		}
		const auto asker = askers.Ask(known, transports[a_key.first]->Identity(a_key.second), a_hello.identity, a_hello.name, now);
		if (!asker) {
			refuse(a_key, Text::GetEnglish("reject.many_waiting"), "too many wait for the host's answer");
			return;
		}
		a_peer.request = asker->number;
		a_peer.hello.assign(a_data.begin(), a_data.end());
		a_peer.identity = a_hello.identity;
		send(a_key, Protocol::EncodeJoinWait(), true);
		requestsChanged = true;
		log(std::format("server: {} waits for the host's answer (request {})", transports[a_key.first]->Describe(a_key.second), a_peer.request));
	};

	// a_approved: the host let them in; everything else is looked at again, as it may have changed while they waited.
	// a_look: a held one whose turn it is (Peer::Held).
	const auto onHello = [&](const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data, bool a_approved = false, bool a_look = false) {
		if (a_peer.joined || a_peer.refused || a_peer.request != 0 || a_peer.held) {
			return;
		}
		const auto hello = Protocol::DecodeHello(a_data);
		if (!hello) {
			refuse(a_key, Text::GetEnglish("reject.unreadable"), "a hello that could not be read");
			return;
		}
		if (hello->magic != Protocol::MAGIC) {
			refuse(a_key, Text::GetEnglish("reject.not_this_mod"), "not this mod's hello");
			return;
		}
		if (hello->version != Protocol::VERSION) {
			refuse(a_key, Text::FormatSent("reject.version", { { "you", hello->version }, { "host", Protocol::VERSION } }),
				std::format("protocol {} (ours is {})", hello->version, Protocol::VERSION));
			return;
		}
		// Before the password: a banned player is not told whether theirs is right.
		const bool firstHost = options.hostFirst && options.hostIdentity == 0 && hello->identity != 0 && transports[a_key.first]->IsLocal(a_key.second);  // tests: from its joining on
		const bool isHost = firstHost || (options.hostIdentity != 0 && hello->identity == options.hostIdentity && transports[a_key.first]->IsLocal(a_key.second) &&
		                                      (options.hostToken.empty() || JoinProof::Equal(options.hostToken, hello->proof)));
		if (const auto ban = isHost ? nullptr : bans.Find(transports[a_key.first]->Identity(a_key.second), hello->identity)) {
			refuse(a_key, Text::GetEnglish("reject.banned"), std::format("banned ({})", ban->Alias()));
			return;
		}
		// The host's identity from any other game, on a server a game runs: a copy of its file. It would take the host's place, and
		// with it end the session. A server of its own can't tell: there it may be the host, on another PC today, and is an
		// ordinary player.
		if (!isHost && !options.hostToken.empty() && options.hostIdentity != 0 && hello->identity == options.hostIdentity) {
			refuse(a_key, Text::GetSent("reject.host_identity"), "it has the host's identity, and is not the host's game");
			return;
		}
		if (const auto it = isHost ? paused.end() : paused.find(knownAs(a_key, hello->identity)); it != paused.end() && it->second.reason == KEPT_FAILING && it->second.until > timeNow()) {
			refuse(a_key, Text::GetEnglish(KEPT_FAILING), "what the session had for them went on failing a moment ago");
			return;
		}
		const auto password = passwordNow();
		if (!password.empty() && !(isHost && !options.hostToken.empty())) {  // the server's own game has proved more
			if (salted) {
				wantKey(password);
			}
			const bool answers = a_peer.nonce && !hello->proof.empty();
			if (salted && !answers && !a_approved) {
				// Said nothing of it yet, or an answer to no nonce of ours: asked (the time for a hello begins again with the first challenge only).
				if (a_peer.challenges >= Server::Options::MAX_CHALLENGES) {
					refuse(a_key, Text::GetEnglish("reject.unreadable"), "it asks for one challenge after another");
					return;
				}
				if (JoinProof::Nonce fresh{}; randomBytes(fresh)) {
					// The answer goes out from the game's frame, which a loading screen holds up: its time begins with the first challenge.
					if (a_peer.challenges++ == 0) {
						a_peer.connectedAt = timeNow();
					}
					a_peer.nonce = fresh;
					send(a_key, Protocol::Encode(Protocol::Challenge{ options.passwordRounds, { joinSalt.begin(), joinSalt.end() }, { fresh.begin(), fresh.end() } }), true);
					return;
				}
				log("server: the system gave no random numbers for the password's challenge");
				refuse(a_key, Text::GetEnglish("reject.no_answer"), "the password can't be asked for");
				return;
			}
			// Looked at from the loop, in turn, once the key is there.
			if (salted && (!a_look || !joinKey.Ready())) {
				a_peer.held = Peer::Held{ ++heldSoFar, { a_data.begin(), a_data.end() }, a_approved };
				return;
			}
			const auto& key = joinKey.Get();
			if (!key) {
				log(salted ? "server: the password's key could not be made; nobody can join until it is, and it is tried again with the next to ask" :
				             "server: the system gave no random numbers for the password's salt as this server started: nobody can join with a password until it is started anew");
				refuse(a_key, Text::GetEnglish("reject.no_answer"), "the password can't be checked");
				joinKey.Failed();
				return;
			}
			// One nonce, one answer.
			if (const auto nonce = std::exchange(a_peer.nonce, std::nullopt); key && nonce && answers) {
				const auto under = [&](const JoinProof::Key& a_under) {
					const auto right = JoinProof::Answer(a_under, *nonce);
					return right && JoinProof::Equal(*right, hello->proof);
				};
				if (under(*key)) {
					a_peer.proved = key;
				} else if (keyBefore && under(*keyBefore)) {
					// The host has just changed it: refused, and no guess.
				} else if (guesses.Wrong(transports[a_key.first]->Source(a_key.second), timeNow())) {
					log(std::format("server: {} wrong passwords from where {} comes from: answers from there are looked at one at a time, with a wait after each wrong one",
						GuessPace::FREE, transports[a_key.first]->Describe(a_key.second)));
				}
			}
			// One the host let in proved the password as they asked: it may be another by now.
			if (!key || !a_peer.proved || !JoinProof::Equal(*a_peer.proved, *key)) {
				refuse(a_key, Text::GetEnglish("reject.password"), "wrong password");
				return;
			}
		}
		// Someone coming back while their old connection still stands (it has not timed out yet) takes its place.
		std::optional<PeerKey> replaced;
		if (hello->identity != 0) {
			for (const auto& [key, peer] : peers) {
				if (peer.joined && peer.identity == hello->identity) {
					replaced = key;
					break;
				}
			}
		}
		// Not the host's own, in the session from this machine: its place goes to no other (a server of its own, see above).
		if (replaced && !isHost && hostId != 0 && peers.at(*replaced).playerId == hostId) {
			refuse(a_key, Text::GetEnglish("reject.elsewhere"), "it has the host's identity, and the host is in");
			return;
		}
		if (!replaced && countPlayers() >= options.maxPlayers) {
			refuse(a_key, Text::FormatEnglish("reject.full", { { "n", options.maxPlayers } }), "the session is full");
			return;
		}
		const bool othersIn = countPlayers() > (replaced ? 1u : 0u);
		const bool otherOrder = othersIn && sessionHash && *sessionHash != hello->contentHash;
		if (otherOrder && (sessionTable.empty() || hello->plugins.empty())) {
			refuse(a_key, Text::GetEnglish("reject.mods"), "another load order, and no list of it to translate by");
			return;
		}
		const auto known = knownAs(a_key, hello->identity);
		if (askToJoin && !isHost && !a_approved && !letIn.contains(known)) {
			askHost(a_key, a_peer, *hello, a_data);
			return;
		}
		if (!isHost && known != Known{} && letIn.size() < 4096) {
			letIn.insert(known);
		}

		entering = true;
		if (replaced) {
			const auto old = peers.find(*replaced);
			left(*replaced, old->second, "joined again on a new connection");
			// Still there to hear it, it is another game with this player's identity: told why, it does not come back to do
			// the same to this one. A connection that is dead hears nothing.
			send(*replaced, Protocol::Encode(Protocol::Reject{ Text::GetEnglish("reject.elsewhere") }), true);
			transports[replaced->first]->Disconnect(replaced->second);
			peers.erase(old);
		}
		if (!othersIn) {
			sessionHash = hello->contentHash;
			sessionTable.clear();  // the first player's load order numbers the new session
			newWorld();            // ... and everything kept of the old one was numbered by it
			rules = {};            // ... and its host's rules
			duels.Clear();
			groupDown.Clear();
		} else if (otherOrder) {
			// Not their name, and no player number yet: where they come from (masked) says which joiner it was.
			log(std::format("server: {} has another load order ({}); its form IDs are translated by plugin name", transports[a_key.first]->Describe(a_key.second),
				LoadOrderDifference(sessionTable, hello->plugins)));
		}
		// Their plugins the table lacks get places after the rest of their kind (an ID it gave stays what it was). The
		// players already in hear the grown table first, on the reliable channel, ahead of anything numbered by it; the
		// joiner hears it before the welcome. A state on the state channel can still come before it: one that names a
		// place of a plugin new to the table reads as nowhere there, once.
		if (const auto added = FormIds::Extend(sessionTable, hello->plugins); added != 0) {
			log(std::format("server: the session's plugin table has {} plugins ({} new)", FormIds::Table::Of(sessionTable).Size(), added));
			if (othersIn) {
				broadcast(Protocol::Encode(Protocol::PluginTable{ sessionTable }), true, &a_key);
			}
		}
		if (!sessionTable.empty()) {
			send(a_key, Protocol::Encode(Protocol::PluginTable{ sessionTable }), true);
		}

		// a_peer is still valid: std::map keeps its other entries where they are.
		if (const auto known = hello->identity != 0 ? knownIds.find(hello->identity) : knownIds.end(); known != knownIds.end()) {
			a_peer.playerId = known->second;
		} else {
			a_peer.playerId = nextPlayerId++;
			if (hello->identity != 0 && knownIds.size() < 4096) {
				knownIds.emplace(hello->identity, a_peer.playerId);
			}
		}
		a_peer.joined = true;
		a_peer.identity = hello->identity;
		a_peer.name = Name::Shown(hello->name, a_peer.playerId);
		a_peer.anyState = false;
		a_peer.plugins = hello->plugins;
		a_peer.joinedAt = timeNow();
		a_peer.clockOwed = false;
		if (firstHost) {
			options.hostIdentity = hello->identity;
		}
		if (isHost) {
			hostId = a_peer.playerId;
		}

		send(a_key, Protocol::Encode(Protocol::Welcome{ a_peer.playerId, sessionId, hostId, options.rules }), true);
		for (const auto& [key, peer] : peers) {
			if (peer.joined && key != a_key) {
				send(a_key, Protocol::Encode(Protocol::PlayerJoined{ peer.playerId, peer.name }), true);
				if (!peer.plugins.empty()) {
					send(a_key, Protocol::Encode(Protocol::PlayerMods{ peer.playerId, peer.plugins }), true);
				}
				if (peer.apart) {
					send(a_key, Protocol::Encode(Protocol::Apart{ .playerId = peer.playerId, .on = true }), true);
				}
			}
		}
		send(a_key, Protocol::Encode(rules), true);  // the host's rules
		sendWorld(a_key, a_peer);
		broadcast(Protocol::Encode(Protocol::PlayerJoined{ a_peer.playerId, a_peer.name }), true, &a_key);
		if (!a_peer.plugins.empty()) {
			broadcast(Protocol::Encode(Protocol::PlayerMods{ a_peer.playerId, a_peer.plugins }), true, &a_key);
		}
		if (isHost) {
			tellHost(a_key, Protocol::HostResult::kNone);
		}
		// In the waiting room. Everyone hears the room while it is open or started; else nothing is said of it (a game
		// knows none till told: closed and empty).
		room.Joined(a_peer.playerId, a_peer.name, a_peer.playerId == hostId);
		if (room.Known()) {
			broadcast(Protocol::Encode(room.Room()), true, nullptr);
		}
		players = countPlayers();
		log(std::format("server: player {} joined from {}{} ({} in the session)", a_peer.playerId, transports[a_key.first]->Describe(a_key.second),
			a_peer.playerId == hostId ? ", the host" : "", countPlayers()));
	};

	// A hello under its own guard. Until it is let in (its password proved, the host asked) only its own connection is refused, whatever
	// fails: nobody outside the session can end it. From then on it has changed the books, and the session can't go on.
	const auto hearHello = [&](const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data, bool a_approved = false, bool a_look = false) {
		if (over) {
			return;
		}
		entering = false;
		try {
			SERVER_PROBE("hello");
			onHello(a_key, a_peer, a_data, a_approved, a_look);
		} catch (...) {
			const auto why = Why();
			if (entering) {
				endSession("a player's joining", why);
			} else {
				shutOut(a_key, why);
			}
		}
	};

	const auto waiter = [&](std::uint32_t a_request) {
		return std::ranges::find_if(peers, [&](const auto& a_entry) { return a_entry.second.request == a_request; });
	};
	// The host lets in one of the askers. One whose connection dropped comes in without a question once they are back.
	const auto admit = [&](std::uint32_t a_request) {
		const auto known = askers.Find(a_request)->known;
		askers.Forget(a_request);
		requestsChanged = true;
		const auto it = waiter(a_request);
		if (it == peers.end()) {
			if (known != Known{} && letIn.size() < 4096) {
				letIn.insert(known);
			}
			return;
		}
		const auto key = it->first;  // not a reference into the map: a joiner can take the place of another connection
		const auto hello = std::exchange(it->second.hello, {});
		it->second.request = 0;
		it->second.connectedAt = timeNow();
		hearHello(key, it->second, hello, true);
	};
	// The host's own game answers a request (kJoinAnswer); one that is gone by now is none.
	const auto joinAnswer = [&](const PeerKey& a_host, const Protocol::JoinAnswer& a_answer) {
		const auto found = askers.Find(a_answer.number);
		if (!found) {
			return;
		}
		if (a_answer.verdict == Protocol::JoinVerdict::kLetIn) {
			log(std::format("server: the host lets in request {}", a_answer.number));
			admit(a_answer.number);
			return;
		}
		const auto asker = *found;
		askers.Forget(asker.number);
		requestsChanged = true;
		const auto turnAway = [&](std::string_view a_reason, const std::string& a_logged) {
			if (const auto it = waiter(asker.number); it != peers.end()) {
				refuse(it->first, Text::GetEnglish(a_reason), a_logged);
			} else {
				log(std::format("server: request {}, whose connection dropped: {}", asker.number, a_logged));
			}
		};
		if (a_answer.verdict == Protocol::JoinVerdict::kBan) {
			if (const auto entry = addBan(asker.account, asker.identity, asker.name)) {
				turnAway("reject.banned", std::format("banned by the host ({}; {} in the list)", entry->Alias(), bans.Size()));
				tellHost(a_host, saveBans() ? Protocol::HostResult::kDone : Protocol::HostResult::kNotSaved);
				return;
			}
			tellHost(a_host, Protocol::HostResult::kNotBanned);
		}
		pause(asker.known, "reject.refused");
		turnAway("reject.refused", "turned away by the host");
	};
	// Turned off, all who wait come in, the first to ask first.
	const auto joinRule = [&](bool a_ask) {
		if (a_ask == askToJoin || options.hostIdentity == 0) {
			return;
		}
		askToJoin = a_ask;
		log(a_ask ? "server: the host is asked before a player is let in" : "server: players are let in without asking the host");
		if (!a_ask) {
			std::vector<std::uint32_t> waiting;
			for (const auto& asker : askers.All()) {
				waiting.push_back(asker.number);
			}
			for (const auto request : waiting) {
				// One who is not there was not let in by the host: asked about again, should the host want that again.
				if (waiter(request) != peers.end()) {
					admit(request);
				} else {
					askers.Forget(request);
				}
			}
			requestsChanged = true;
		}
	};
	// Who waits, for the host's own game: on a change, but never one list right after another, however fast somebody comes and goes.
	const auto tellRequests = [&](Clock::time_point a_now) {
		const auto host = hostId != 0 && a_now >= nextSaid && (requestsChanged || a_now >= nextRequests) ? peerOf(hostId) : std::nullopt;
		if (!host) {
			return;
		}
		requestsChanged = false;
		nextRequests = a_now + std::chrono::seconds(1);
		for (const auto& [key, peer] : peers) {
			if (const auto asker = peer.request != 0 ? askers.Find(peer.request) : nullptr; asker && asker->account != 0) {
				step("an asker's account", Step::kLeftOut, [&] {
					auto account = transports[key.first]->Account(key.second);
					asker->accountName = Name::Sanitize(account.name);
					asker->steamFriend = account.steamFriend;
				});
			}
		}
		Protocol::JoinRequests now;
		for (const auto& asker : askers.All()) {
			now.requests.push_back({ asker.number, asker.name, asker.accountName, asker.account != 0, asker.steamFriend, asker.gone.has_value() });
		}
		if (now != saidRequests) {
			send(*host, Protocol::Encode(now), true);
			saidRequests = std::move(now);
			nextSaid = a_now + options.requestsEvery;
		}
	};

	const auto onPacket = [&](const PeerKey& a_key, Peer& a_peer, std::span<const std::uint8_t> a_data) {
		const auto type = Protocol::PeekType(a_data);
		if (!type) {
			return;
		}
		if (*type == MT::kHello) {
			hearHello(a_key, a_peer, a_data);
			return;
		}
		if (!a_peer.joined) {
			return;  // nothing is heard from a connection before its hello
		}
		if (a_peer.apart && !ApartRules::OfTheSession(*type)) {
			return;  // of its own opening, or said before it: none of it is the session's world
		}
		switch (*type) {
		case MT::kPlayerState:
			if (const auto state = Protocol::DecodePlayerState(a_data)) {
				// Older than the last one passed on (the state channel can reorder): dropped. The difference is
				// taken as signed, so the sequence may wrap.
				if (a_peer.anyState && static_cast<std::int32_t>(state->sequence - a_peer.lastSequence) <= 0) {
					break;
				}
				a_peer.anyState = true;
				a_peer.lastSequence = state->sequence;
				a_peer.place = state->cell != 0 ? state->cell : state->worldspace;
				broadcast(Protocol::Encode(Protocol::RemoteState{ a_peer.playerId, *state }), false, &a_key);
			}
			break;
		case MT::kPlayerLooks:
			// Kept for whoever joins later, and passed on to those there now. Reliable, and on the reliable channel, so
			// it comes after the join it belongs to.
			if (auto looks = Protocol::DecodePlayerLooks(a_data)) {
				if (a_peer.looks && *a_peer.looks == *looks) {
					break;  // the same again: nothing for the others, and no budget spent
				}
				a_peer.looks = std::move(*looks);
				a_peer.looksOwed = true;  // until the others have it: now, or the newest once the budget allows
				if (a_peer.looksBudget.Take(timeNow())) {
					broadcast(Protocol::Encode(Protocol::RemoteLooks{ a_peer.playerId, *a_peer.looks }), true, &a_key);
					a_peer.looksOwed = false;
				}
			}
			break;
		case MT::kRefState:
			// Passed on to every game, the reporter's too, in the order heard: each applies the last word, so two players
			// at one door at once end on the same state. One that changes nothing goes back to the reporter alone (its
			// game counts its reports answered, src/game/RefRules.h). Every report is answered: one not taken goes back
			// to its reporter alone as kRefRefused, with why and the session's word, so its game neither waits for an echo
			// that is not coming nor takes its own report for the session's word.
			if (const auto report = Protocol::DecodeRefState(a_data)) {
				using Refusal = Protocol::RefRefusal;
				const auto refuse = [&](Refusal::Reason a_reason) { send(a_key, Protocol::Encode(Refusal::Of(*report, a_reason, refs.Find(report->refId))), true); };
				if (!a_peer.refBudget.Take(timeNow())) {
					if (a_peer.refsDropped++ == 0) {
						log(std::format("server: player {} reports doors faster than the server passes them on; the rest are answered busy", a_peer.playerId));
					}
					refuse(Refusal::kBusy);
					break;
				}
				auto       said = *report;
				said.playerId = a_peer.playerId;
				Protocol::RefState out;
				switch (refs.Report(said, out)) {
				case RefBook::Take::kNews:
					broadcast(Protocol::Encode(out, MT::kRemoteRefState), true, nullptr);
					break;
				case RefBook::Take::kSame:
					send(a_key, Protocol::Encode(out, MT::kRemoteRefState), true);
					break;
				case RefBook::Take::kFull:
					if (!std::exchange(refsFullSaid, true)) {
						log(std::format("server: the session keeps {} doors' states, its most; a new one is not kept or passed on", refs.Size()));
					}
					refuse(Refusal::kFull);
					break;
				case RefBook::Take::kRefused:
					refuse(Refusal::kRefused);
					break;
				}
			}
			break;
		case MT::kActivate:
			// Not kept: a use is an event. What it changes in the host's world is the host's save's, and a door it
			// opens is a door's state as any other.
			if (const auto use = Protocol::DecodeActivation(a_data); use && use->refId != 0 && !FormIds::IsRuntime(use->refId)) {
				if (use->kind == Protocol::Activation::kUse) {
					a_peer.heldUses.Used(use->refId, a_peer.place, timeNow());  // passed on or not: their word on it follows
				}
				if (!a_peer.actBudget.Take(timeNow())) {
					if (a_peer.actsDropped++ == 0) {
						log(std::format("server: player {} uses mechanisms faster than the server passes them on; the rest are dropped", a_peer.playerId));
					}
					break;
				}
				auto passed = *use;  // its number and the items it lends go with it
				passed.playerId = a_peer.playerId;
				if (passed.kind == Protocol::Activation::kUse) {
					a_peer.puzzleUses.Used(passed.refId, timeNow());
					puzzles.Unsay(passed.refId, a_peer.playerId);  // how its puzzle stands is not known till their word on it comes
				}
				if (passed.kind == Protocol::Activation::kTrigger) {
					if (a_peer.worldResetsOwed != 0) {
						break;  // walked into before their game heard that the host is in another world: it is none of that world's
					}
					// Kept, unlike a use: that the group set this area off, for whoever was not there.
					if (triggers.Add(passed.refId) == TriggerBook::Take::kFull && !std::exchange(triggersFullSaid, true)) {
						log(std::format("server: the session keeps {} trigger areas set off, its most; a new one is passed on but not kept", triggers.Size()));
					}
				}
				broadcast(Protocol::Encode(passed, MT::kRemoteActivate), true, &a_key);
			}
			break;
		case MT::kUseEffects:
			// What a use did in its user's game: passed on to the others, and the last word on each piece kept for who joins or
			// loads, but one a quest holds (a door it moved is a door's state, kept as any other).
			if (auto effects = Protocol::DecodeUseEffects(a_data)) {
				if (!a_peer.useEffectBudget.Take(timeNow())) {
					if (a_peer.effectsDropped++ == 0) {
						log(std::format("server: player {} says what its uses did faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				effects->playerId = a_peer.playerId;
				for (const auto& effect : effects->effects) {
					if (marks.Add(effect) == UseMarkBook::Take::kFull && !std::exchange(marksFullSaid, true)) {
						log(std::format("server: the session keeps {} pieces uses switched or moved, its most; a new one is not kept", marks.Size()));
					}
				}
				broadcast(Protocol::Encode(*effects, MT::kRemoteUseEffects), true, &a_key);
			}
			break;
		case MT::kPieceChanges:
			// Kept pieces a game saw change since a use moved them: the last word follows them, for who joins or loads. What
			// is another now goes to the others: a game that has the piece loaded leaves an animation of it to its own script.
			if (const auto changes = Protocol::DecodeUseEffects(a_data)) {
				if (!a_peer.pieceBudget.Take(timeNow())) {
					if (a_peer.effectsDropped++ == 0) {
						log(std::format("server: player {} says what its uses did faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				std::vector<Protocol::UseMark> news;
				for (const auto& change : changes->effects) {
					Protocol::UseMark now;
					if (marks.Follow(change, now); now.Says()) {
						news.push_back(std::move(now));
					}
				}
				for (const auto& packet : Protocol::UseMarkBatches(news, MT::kPieceMarks)) {
					broadcast(packet, true, &a_key);
				}
			}
			break;
		case MT::kPuzzles:
			// How a puzzle's things stand after a player's use: kept, one group with all that were said with any of them, and that
			// group, whole, goes to the others. A puzzle's state follows a use, and the book has a fair share for each player. The host's
			// world's record fills in what the session has no word on, as its doors do.
			if (const auto said = Protocol::DecodePuzzles(a_data)) {
				if (said->record && (a_peer.playerId != hostId || hostId == 0)) {
					if (!std::exchange(a_peer.toldNotRecordHost, true)) {
						log(std::format("server: player {} is not the host: its world's record is ignored", a_peer.playerId));
					}
					break;
				}
				if (!said->record && !a_peer.puzzleBudget.Take(timeNow())) {
					if (a_peer.effectsDropped++ == 0) {
						log(std::format("server: player {} says what its uses did faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				if (said->moved) {
					// What stood so has moved on with no use (a trigger, a timer, a quest): its word would undo that for who joins or
					// loads. The host's game says so of its world; another player's of a place, unless the host is in that very interior and
					// so sees for themselves. Nothing of it is taken over but that the word no longer holds.
					Protocol::Puzzles gone{ .playerId = a_peer.playerId, .moved = true };
					const auto        hostSees = [&](std::uint32_t a_cell) {
						return hostId != 0 && a_cell != 0 && std::ranges::any_of(peers, [&](const auto& a_e) { return a_e.second.joined && !a_e.second.apart && a_e.second.playerId == hostId && a_e.second.place == a_cell; });
					};
					for (const auto& part : said->group.parts) {
						const auto kept = puzzles.Kept(part.ref);
						if (a_peer.playerId != hostId && kept && hostSees(kept->cell)) {
							continue;
						}
						if (puzzles.Moved(part)) {
							gone.group.parts.push_back(part);
						}
					}
					if (!gone.group.parts.empty()) {
						broadcast(Protocol::Encode(gone, MT::kPuzzleWords), true, &a_key);
					}
					break;
				}
				if (!said->record && !a_peer.puzzleUses.Follows(said->group, timeNow())) {
					if (!std::exchange(a_peer.toldNoUse, true)) {
						log(std::format("server: player {} says how a puzzle stands with no use of it before; not kept (said once)", a_peer.playerId));
					}
					break;
				}
				Protocol::Puzzles word{ .playerId = said->record ? 0 : a_peer.playerId, .group = said->group };
				const auto        take = said->record ? puzzles.Fill(said->group) : puzzles.Add(said->group, word.group, a_peer.playerId);
				if (take == PuzzleBook::Take::kNews) {
					broadcast(Protocol::Encode(word, MT::kPuzzleWords), true, &a_key);
				} else if (take == PuzzleBook::Take::kFull && !std::exchange(puzzlesFullSaid, true)) {
					log(std::format("server: the session keeps how {} puzzles stand, its most; a new one is not kept", puzzles.Size()));
				} else if (take == PuzzleBook::Take::kTooBig) {
					log("server: a puzzle's things are more than one message holds; how it stands is not kept");
				}
			}
			break;
		case MT::kPickups:
			// Each entry new to the session is kept and goes to the others (never back to its picker: its world has it); the
			// rest are what the session holds already. Never answered: a game paces itself well under the budget, and one past
			// it is dropped (said once, counted).
			if (const auto batch = Protocol::DecodePickupBatch(a_data)) {
				if (!a_peer.pickupBudget.Take(timeNow())) {
					if (a_peer.pickupsDropped++ == 0) {
						log(std::format("server: player {} says what it took from the world faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				std::vector<Protocol::Pickup> news;
				const auto                    day = sessionDay();
				for (const auto& entry : batch->entries) {
					Protocol::Pickup out;
					switch (pickups.Report(entry, a_peer.playerId, day, out)) {
					case PickupBook::Take::kNews:
						news.push_back(out);
						break;
					case PickupBook::Take::kFull:
						if (!std::exchange(pickupsFullSaid, true)) {
							log(std::format("server: the session keeps {} things taken from the world, its most; a new one is not kept or passed on", pickups.Size()));
						}
						break;
					case PickupBook::Take::kSame:
					case PickupBook::Take::kRefused:
						break;
					}
				}
				for (const auto& packet : Protocol::PickupBatches(news, MT::kRemotePickups)) {
					broadcast(packet, true, &a_key);
				}
			}
			break;
		case MT::kAskPickups:
			if (a_data.size() == 1) {
				a_peer.pickupAsksOwed = true;  // until it is answered: here, or from the loop once the budget has room
				if (a_peer.pickupAskBudget.Take(timeNow())) {
					sendPickups(a_key, a_peer.playerId);
					a_peer.pickupAsksOwed = false;
				}
			}
			break;
		case MT::kTraps:
			// Each entry new to the session is kept and goes to the others (never back to its reporter: its world spent the
			// trap); the rest are what the session holds already. Never answered: a game paces itself well under the budget,
			// and one past it is dropped (said once, counted).
			if (const auto batch = Protocol::DecodeTrapBatch(a_data)) {
				if (!a_peer.trapBudget.Take(timeNow())) {
					if (a_peer.trapsDropped++ == 0) {
						log(std::format("server: player {} says what became of its traps faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				std::vector<Protocol::Trap> news;
				for (const auto& entry : batch->entries) {
					Protocol::Trap out;
					switch (traps.Report(entry, a_peer.playerId, out)) {
					case TrapBook::Take::kNews:
						news.push_back(out);
						break;
					case TrapBook::Take::kFull:
						if (!std::exchange(trapsFullSaid, true)) {
							log(std::format("server: the session keeps {} traps, its most; a new one is not kept or passed on", traps.Size()));
						}
						break;
					case TrapBook::Take::kSame:
					case TrapBook::Take::kRefused:
						break;
					}
				}
				for (const auto& packet : Protocol::TrapBatches(news, MT::kRemoteTraps)) {
					broadcast(packet, true, &a_key);
				}
			}
			break;
		case MT::kAltars:
			// What lies on each altar is kept, and goes to everyone, the sayer too: what others said at the same time is in it. One
			// that changed nothing is answered with what lies there. The host's record fills only what has no word yet.
			if (const auto batch = Protocol::DecodeAltarBatch(a_data)) {
				if (batch->record && (a_peer.playerId != hostId || hostId == 0)) {
					if (!std::exchange(a_peer.toldNotRecordHost, true)) {
						log(std::format("server: player {} is not the host: its world's record is ignored", a_peer.playerId));
					}
					break;
				}
				const bool held = std::ranges::any_of(batch->altars, &Protocol::Altar::each);
				const bool lies = batch->altars.empty() || !std::ranges::all_of(batch->altars, &Protocol::Altar::each);
				if ((held && !a_peer.heldBudget.Take(timeNow())) || (lies && !a_peer.altarBudget.Take(timeNow()))) {
					if (a_peer.altarsDropped++ == 0) {
						log(std::format("server: player {} says what lies on its altars faster than the server passes it on; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				std::vector<Protocol::Altar> news;
				std::vector<Protocol::Altar> back;
				const auto                   answer = [&](std::uint32_t a_ref) {
                    if (const auto word = altars.Find(a_ref)) {
                        back.push_back(*word);
                    }
				};
				for (const auto& altar : batch->altars) {
					const bool used = altar.each && ((hostId != 0 && a_peer.playerId == hostId) || a_peer.heldUses.Follows(altar, a_peer.place, timeNow()));
					if (altar.each && !batch->record && !used && !std::exchange(a_peer.toldNoHeldUse, true)) {
						log(std::format("server: player {} says how {:08X} stands with no use of it before; not kept (said once)", a_peer.playerId, altar.ref));
					}
					switch (batch->record ? altars.Fill(altar, a_peer.playerId) : altars.Report(altar, a_peer.playerId, a_peer.place, used)) {
					case AltarBook::Take::kNews:
						news.push_back(*altars.Find(altar.ref));
						break;
					case AltarBook::Take::kElsewhere:
						if (!std::exchange(a_peer.toldElsewhere, true)) {
							log(std::format("server: player {} says they took something off altar {:08X}, which is not where they are; refused", a_peer.playerId, altar.ref));
						}
						answer(altar.ref);
						break;
					case AltarBook::Take::kSame:
						answer(altar.ref);
						break;
					case AltarBook::Take::kFull:
						if (!std::exchange(altarsFullSaid, true)) {
							log(std::format("server: the session keeps {} altars, its most; a new one is not kept or passed on", altars.Size()));
						}
						break;
					case AltarBook::Take::kRefused:
						break;
					}
				}
				for (const auto& packet : Protocol::AltarBatches(news, MT::kRemoteAltars)) {
					broadcast(packet, true, nullptr);
				}
				for (const auto& packet : Protocol::AltarBatches(back, MT::kRemoteAltars)) {
					send(a_key, packet, true);
				}
			}
			break;
		case MT::kAskAltars:
			if (const auto ask = Protocol::DecodeAltarAsk(a_data)) {
				if (a_peer.altarAskBudget.Take(timeNow())) {
					a_peer.altarAskOwed.reset();
					sendAltars(a_key, a_peer.playerId, *ask);
				} else {
					a_peer.altarAskOwed = ask;  // the newest is answered from the loop, as the traps
				}
			}
			break;
		case MT::kAskTriggers:
			if (a_data.size() == 1) {
				a_peer.triggerAsksOwed = true;  // until it is answered: here, or from the loop once the budget has room
				if (a_peer.triggerAskBudget.Take(timeNow())) {
					sendTriggers(a_key);
					a_peer.triggerAsksOwed = false;
				}
			}
			break;
		case MT::kHostWorld:
		case MT::kHostForgot:
		case MT::kHostRefs:
		case MT::kHostTraps:
		case MT::kHostTriggers:
		case MT::kHostMarks:
			// What the host's world remembers from before this session (docs/DESIGN.md, "The world's record"): it fills in
			// what the session has no word on yet, for the friends here and those who join later. Never said back: it is the
			// host's own world. No budget: only the host's game says it, and the books hold their most.
			if (a_peer.playerId != hostId || hostId == 0) {
				if (!std::exchange(a_peer.toldNotRecordHost, true)) {
					log(std::format("server: player {} is not the host: its world's record is ignored", a_peer.playerId));
				}
				break;
			}
			if (const auto now = Protocol::DecodeHostWorld(a_data)) {
				// Another character loaded, or a new game: the session's doors, traps and trigger areas were the old world's. An
				// older save of the same one keeps them (a gate stays open, so the area that opened it stays set off), and is brought to them. The host hears it back after every word passed on before it: its
				// game makes none of those (they are of the world before).
				if (hostWorld && *hostWorld != now->world) {
					log(std::format("server: the host is in another world: {} doors' states, {} traps and {} trigger areas of the last one forgotten", refs.Size(), traps.Size(), triggers.Size()));
					refs.Clear();
					refsFullSaid = false;
					traps.Clear();
					trapsFullSaid = false;
					altars.Clear();
					altarsFullSaid = false;
					triggers.Clear();
					triggersFullSaid = false;
					otherWorld = true;
					marks.Clear();
					marksFullSaid = false;
					puzzles.Clear();
					puzzlesFullSaid = false;
					broadcast(Protocol::Encode(*now), true, &a_key);
				}
				hostWorld = now->world;
				send(a_key, Protocol::Encode(*now), true);
			} else if (const auto gone = Protocol::DecodeHostForgot(a_data)) {
				for (const auto ref : gone->refs) {
					refs.Forget(ref);
					traps.Forget(ref);
					triggers.Forget(ref);
					marks.Forget(ref);
					puzzles.Forget(ref);
				}
			} else if (const auto areas = Protocol::DecodeTriggersDone(a_data); areas && *type == MT::kHostTriggers) {
				std::vector<std::uint32_t> fresh;
				for (const auto ref : areas->refs) {
					const auto take = triggers.Add(ref);
					if (take == TriggerBook::Take::kNew) {
						fresh.push_back(ref);
					} else if (take == TriggerBook::Take::kFull && !std::exchange(triggersFullSaid, true)) {
						log(std::format("server: the session keeps {} trigger areas set off, its most; one of the host's world is not kept", triggers.Size()));
					}
				}
				for (const auto& packet : Protocol::TriggerBatches(fresh)) {
					broadcast(packet, true, &a_key);
				}
			} else if (const auto moved = Protocol::DecodeUseMarks(a_data)) {
				std::vector<Protocol::UseMark> news;
				for (const auto& mark : moved->marks) {
					Protocol::UseMark out;
					const auto        take = marks.Fill(mark, out);
					if (take == UseMarkBook::Take::kNews) {
						news.push_back(std::move(out));
					} else if (take == UseMarkBook::Take::kFull && !std::exchange(marksFullSaid, true)) {
						log(std::format("server: the session keeps {} pieces uses switched or moved, its most; a new one is not kept", marks.Size()));
					}
				}
				for (const auto& packet : Protocol::UseMarkBatches(news, MT::kUseMarks)) {
					broadcast(packet, true, &a_key);
				}
			} else if (const auto batch = Protocol::DecodeHostRefs(a_data)) {
				for (const auto& state : batch->states) {
					Protocol::RefState out;
					const auto         take = refs.Fill(state, out);
					if (take == RefBook::Take::kNews) {
						out.playerId = 0;
						broadcast(Protocol::Encode(out, MT::kRemoteRefState), true, &a_key);
					} else if (take == RefBook::Take::kFull && !std::exchange(refsFullSaid, true)) {
						log(std::format("server: the session keeps {} doors' states, its most; a new one is not kept or passed on", refs.Size()));
					}
				}
			} else if (const auto spent = Protocol::DecodeTrapBatch(a_data)) {
				std::vector<Protocol::Trap> news;
				for (const auto& entry : spent->entries) {
					Protocol::Trap out;
					const auto     take = traps.Fill(entry, a_peer.playerId, out);
					if (take == TrapBook::Take::kNews) {
						news.push_back(out);
					} else if (take == TrapBook::Take::kFull && !std::exchange(trapsFullSaid, true)) {
						log(std::format("server: the session keeps {} traps, its most; a new one is not kept or passed on", traps.Size()));
					}
				}
				// Marked a catch-up: spent long ago, made quietly.
				for (const auto& packet : Protocol::TrapBatches(news, MT::kRemoteTraps, true)) {
					broadcast(packet, true, &a_key);
				}
			}
			break;
		case MT::kAskTraps:
			if (a_data.size() == 1) {
				a_peer.trapAsksOwed = true;  // until it is answered: here, or from the loop once the budget has room
				if (a_peer.trapAskBudget.Take(timeNow())) {
					sendTraps(a_key, a_peer.playerId);
					a_peer.trapAsksOwed = false;
				}
			}
			break;
		case MT::kAskRefStates:
			if (a_data.size() == 1) {
				a_peer.asksOwed = true;  // until it is answered: here, or from the loop once the budget has room
				if (a_peer.askBudget.Take(timeNow())) {
					sendRefs(a_key);
					a_peer.asksOwed = false;
				}
			}
			break;
		case MT::kQuests:
		case MT::kQuestWorld:
			// Each entry new to the session goes to every game, the reporter's too, with who said it; the rest go back to
			// the reporter alone (kQuestAnswer), each with why: every entry is answered, so a game never waits for an
			// echo that is not coming. A batch past the budget is answered busy, all of it. The host's world (kQuestWorld,
			// its snapshot at its welcome and after a load) is the session's word, not news of play: the others hear it as
			// a joiner does (player 0), the host as its own.
			if (const auto batch = Protocol::DecodeQuestBatch(a_data)) {
				using E = Protocol::QuestEntry;
				const bool world = *type == MT::kQuestWorld;
				if (world && (a_peer.playerId != hostId || hostId == 0)) {
					if (!std::exchange(a_peer.toldWorldNotHost, true)) {
						log(std::format("server: player {} is not the host: its quest world is ignored", a_peer.playerId));
					}
					break;
				}
				if (!world && a_peer.questResetsOwed != 0) {
					// sent before its game heard the host's reset: the old world's word, not taken into the new one (its
					// game's view was cleared with the reset: nothing waits for an answer)
					if (a_peer.questsStale == 0) {
						log(std::format("server: player {} reported quests of the world before the host's reset; dropped until its game hears the reset",
							a_peer.playerId));
					}
					a_peer.questsStale += batch->entries.size();
					for (const auto& e : batch->entries) {
						if (e.kind == E::kStage) {
							sides.Keep(a_peer.playerId, e.questId, e.index);  // but for an oath given while the host loaded (heardSides)
						}
					}
					break;
				}
				std::vector<E> news;
				std::vector<E> answers;
				if (!(world ? a_peer.questWorldBudget : a_peer.questBudget).Take(timeNow())) {
					if (a_peer.questsDropped++ == 0) {
						log(std::format("server: player {} reports quests faster than the server passes them on; the rest are answered busy", a_peer.playerId));
					}
					for (auto e : batch->entries) {
						e.value = E::kBusy;
						answers.push_back(e);
					}
				} else {
					for (const auto& e : batch->entries) {
						E out;
						auto answer = e;
						if (questRuns.Stopped(e.questId)) {
							// a radiant job whose run is over: a word from that run must not start it again anywhere
							answer.value = E::kRefused;
							answers.push_back(answer);
							continue;
						}
						if (!world && e.kind == E::kStage && sides.Commit(a_peer.playerId, e.questId, e.index, a_peer.playerId == hostId && hostId != 0)) {
							saySides();  // ahead of the stage: every game knows how it stands as it hears it
						}
						if (const auto word = sides.Judge(a_peer.playerId, e.questId); word != SideRules::SideBook::Word::kTaken) {
							// a story with two sides: this player's is not the group's, or not known yet
							answer.value = word == SideRules::SideBook::Word::kWait ? E::kBusy : E::kRefused;
							answers.push_back(answer);
							continue;
						}
						switch (quests.Report(e, out)) {
						case QuestBook::Take::kNews:
							news.push_back(out);
							continue;
						case QuestBook::Take::kSame:
							answer.value = E::kSame;
							break;
						case QuestBook::Take::kFull:
							if (!std::exchange(questsFullSaid, true)) {
								log(std::format("server: the session keeps {} quests ({} entries), its most; a new one is not kept or passed on", quests.Quests(), quests.Entries()));
							}
							answer.value = E::kFull;
							break;
						case QuestBook::Take::kRefused:
							answer.value = E::kRefused;
							break;
						}
						answers.push_back(answer);
					}
				}
				if (world) {
					for (const auto& packet : Protocol::Batches(news, MT::kRemoteQuests, a_peer.playerId)) {
						send(a_key, packet, true);
					}
					for (const auto& packet : Protocol::Batches(news, MT::kRemoteQuests, 0)) {
						broadcast(packet, true, &a_key);
					}
				} else {
					for (const auto& packet : Protocol::Batches(news, MT::kRemoteQuests, a_peer.playerId)) {
						broadcast(packet, true, nullptr);
					}
				}
				for (const auto& packet : Protocol::Batches(answers, MT::kQuestAnswer)) {
					send(a_key, packet, true);
				}
			}
			break;
		case MT::kQuestPlan:
			// What the quests of mods look like in a game: the first said is the session's, and goes to the others; a game that
			// says another hears the session's, and does not share that quest.
			if (const auto plan = Protocol::DecodeQuestPlan(a_data); plan && a_peer.questPlanBudget.Take(timeNow())) {
				const auto took = prints.Report(plan->entries);
				for (const auto& packet : Protocol::PlanBatches(took.news)) {
					broadcast(packet, true, &a_key);
				}
				for (const auto& packet : Protocol::PlanBatches(took.apart)) {
					send(a_key, packet, true);
				}
				if (took.apart.size() > took.over && !std::exchange(a_peer.toldPlanApart, true)) {
					log(std::format("server: player {} has another version of a mod than the session: its quests that differ are not shared with them ({} so far)",
						a_peer.playerId, took.apart.size() - took.over));
				}
				if (took.over != 0 && !std::exchange(printsFullSaid, true)) {
					log(std::format("server: the session keeps what {} quests of mods look like, its most; {} more so far can't be compared, and are each player's own", prints.Size(), took.over));
				}
			}
			break;
		case MT::kQuestRules:
			// The host's co-op rules files, their quests found: one set for the session.
			if (auto rules = Protocol::DecodeQuestRules(a_data)) {
				if (a_peer.playerId != hostId || hostId == 0) {
					if (!std::exchange(a_peer.toldRulesNotHost, true)) {
						log(std::format("server: player {} is not the host: its co-op rules are not the session's", a_peer.playerId));
					}
					break;
				}
				if (rules->first) {
					coopRules.clear();
				}
				if (coopRules.size() + rules->rules.size() > Protocol::MAX_SESSION_QUEST_RULES) {
					break;  // the host's game sends no more than that
				}
				coopRules.insert(coopRules.end(), rules->rules.begin(), rules->rules.end());
				broadcast(Protocol::Encode(*rules), true, &a_key);
			}
			break;
		case MT::kSideRows:
			// The stories with two sides, as the host's game has them; none: every quest is judged as without.
			if (auto rows = Protocol::DecodeSideRows(a_data)) {
				if (a_peer.playerId != hostId || hostId == 0) {
					if (!std::exchange(a_peer.toldSidesNotHost, true)) {
						log(std::format("server: player {} is not the host: its stories with two sides are not the session's", a_peer.playerId));
					}
					break;
				}
				sides.Rows(*rows);
				broadcast(Protocol::Encode(*rows), true, &a_key);
			}
			break;
		case MT::kOwnSides:
			if (const auto said = Protocol::DecodeOwnSides(a_data); said && a_peer.sideBudget.Take(timeNow())) {
				bool changed = sides.Say(a_peer.playerId, *said, a_peer.playerId == hostId && hostId != 0, a_peer.questResetsOwed != 0,
					[&](const Protocol::SideMark& a_mark) { return quests.Find({ a_mark.questId, Protocol::QuestEntry::kStage, a_mark.stage, 0 }) != nullptr; });
				// an oath given while the host was loading, heard now that the host's world has said none
				std::vector<std::pair<std::uint32_t, Protocol::QuestEntry>> late;
				for (const auto& oath : sides.Ripe()) {
					Protocol::QuestEntry out;
					if (sides.Commit(oath.player, oath.quest, oath.stage, oath.player == hostId)) {
						changed = true;
						if (quests.Report({ oath.quest, Protocol::QuestEntry::kStage, oath.stage, 0 }, out) == QuestBook::Take::kNews) {
							late.emplace_back(oath.player, out);
						}
					}
				}
				if (changed) {
					saySides();
				} else if (const auto word = sides.For(a_peer.playerId)) {
					send(a_key, Protocol::Encode(*word), true);
				}
				for (const auto& [player, entry] : late) {
					log(std::format("server: player {}'s oath, given while the host was loading, is heard now", player));
					for (const auto& packet : Protocol::Batches({ entry }, MT::kRemoteQuests, player)) {
						broadcast(packet, true, nullptr);
					}
				}
			}
			break;
		case MT::kSideAsk:
			if (auto ask = Protocol::DecodeSideAsk(a_data); ask && a_peer.sideAskBudget.Take(timeNow()) && sides.Ask(a_peer.playerId, *ask)) {
				ask->playerId = a_peer.playerId;
				broadcast(Protocol::Encode(*ask), true, nullptr);
			}
			break;
		case MT::kAskQuests:
			if (a_data.size() == 1) {
				if (a_peer.questAskBudget.Take(timeNow())) {
					a_peer.questAsksOwed = false;
					sendQuests(a_key);
				} else {
					a_peer.questAsksOwed = true;  // answered from the loop once the budget has room: never dropped
				}
			}
			break;
		case MT::kQuestReset:
			// The host's world is new (its welcome, a load): the session's quests are what its game says next. Only the
			// host's game may say so; a friend's world is never the session's.
			if (Protocol::DecodeQuestReset(a_data, false)) {
				if (a_peer.playerId != hostId || hostId == 0) {
					if (!std::exchange(a_peer.toldNotHost, true)) {
						log(std::format("server: player {} is not the host: its quest reset is ignored", a_peer.playerId));
					}
					break;
				}
				quests.Clear();
				sides.NewWorld();  // its game says next which side this one is on
				questsFullSaid = false;
				questRuns.Clear();
				questRunsFullSaid = false;
				gifts.Clear();
				giftsFullSaid = false;
				guards.Clear();  // what the stages that are gone took off
				// Another world: a walk said between its number (kHostWorld) and this was the last world's too.
				const bool other = std::exchange(otherWorld, false);
				if (other) {
					triggers.Clear();
					triggersFullSaid = false;
				}
				// The reset is a line no quest word crosses: each other game's reports are dropped until it says it heard
				// the reset (kQuestResetSeen; the ones in flight were of the old world), and the host hears its reset back
				// after every word the server passed on before it (its game makes none of those in its new world).
				for (auto& [key, peer] : peers) {
					if (peer.joined && !peer.apart && key != a_key) {
						++peer.questResetsOwed;
						if (other) {
							peer.worldResetsOwed = peer.questResetsOwed;
						}
					}
				}
				broadcast(Protocol::Encode(Protocol::QuestReset{ a_peer.playerId }, true), true, &a_key);
				send(a_key, Protocol::Encode(Protocol::QuestReset{ a_peer.playerId }, true), true);
				// An older save of the same world: its game hears what the session has, for that save may lack some of it.
				sendTriggers(a_key);
			}
			break;
		case MT::kQuestResetSeen:
			if (a_data.size() == 1 && a_peer.questResetsOwed > 0) {
				--a_peer.questResetsOwed;
				if (a_peer.worldResetsOwed > 0) {
					--a_peer.worldResetsOwed;
				}
			}
			break;
		case MT::kQuestRun:
			// The host's game started a quest, read its aliases or stopped a radiant job: kept, and passed on to the others
			// when new. Only the host's game says runs: a quest a friend's game started is asked of it (kFriendRun).
			if (auto run = Protocol::DecodeQuestRun(a_data)) {
				if (a_peer.playerId != hostId || hostId == 0) {
					if (!std::exchange(a_peer.toldNotRunHost, true)) {
						log(std::format("server: player {} is not the host: its quest runs are not passed on", a_peer.playerId));
					}
					break;
				}
				if (!a_peer.runBudget.Take(timeNow())) {
					if (a_peer.runsDropped++ == 0) {
						log(std::format("server: player {} says quest runs faster than the server passes them on; the rest are dropped", a_peer.playerId));
					}
					break;
				}
				const auto result = questRuns.Report(*run);
				if (result.take == QuestRuns::Take::kFull && !std::exchange(questRunsFullSaid, true)) {
					log(std::format("server: the session keeps {} quests' runs, its most; a new one is not kept or passed on", questRuns.Quests()));
				}
				if (result.take != QuestRuns::Take::kNews) {
					break;
				}
				if (result.forget) {
					quests.Forget(run->questId);  // a radiant job begun again or stopped: what the session had of it was another run's
				}
				run->playerId = a_peer.playerId;
				broadcast(Protocol::Encode(*run, MT::kRemoteQuestRun), true, &a_key);
			}
			break;
		case MT::kFriendRun:
			// A friend's game started a quest: the host's is asked to start it with what that one's aliases hold. One sent before
			// its game heard the host's reset is of the old world, as its quest reports are.
			if (auto run = Protocol::DecodeQuestRun(a_data); run && a_peer.playerId != hostId && a_peer.questResetsOwed == 0) {
				// Of a story with two sides, only from one who is with the group in it: an oath starts its side's next quest within its
				// own stage, so the second of two in a tie would start the other side's in the host's world. What was asked before
				// may be called back all the same, but not by who stands apart.
				const auto stands = sides.Judge(a_peer.playerId, run->questId);
				const bool over = (run->flags & Protocol::QuestRun::kStopped) != 0;
				if (over && stands == SideRules::SideBook::Word::kRefused) {
					break;
				}
				const auto theHost = std::ranges::find_if(peers, [&](const auto& a_p) { return hostId != 0 && a_p.second.joined && !a_p.second.apart && a_p.second.playerId == hostId; });
				if ((!over && stands != SideRules::SideBook::Word::kTaken) || theHost == peers.end() || !a_peer.friendRunBudget.Take(timeNow())) {
					send(a_key, Protocol::Encode(Protocol::FriendRunAnswer{ a_peer.playerId, run->questId, run->run, Protocol::FriendRunAnswer::kNotNow }), true);
					break;
				}
				run->playerId = a_peer.playerId;
				send(theHost->first, Protocol::Encode(*run, MT::kFriendRun), true);
			}
			break;
		case MT::kFriendRunAnswer:
			// ... and the host's answer goes to that friend alone.
			if (const auto answer = Protocol::DecodeFriendRunAnswer(a_data); answer && a_peer.playerId == hostId && hostId != 0) {
				const auto asker = std::ranges::find_if(peers, [&](const auto& a_p) { return a_p.second.joined && a_p.second.playerId == answer->playerId; });
				if (asker != peers.end()) {
					send(asker->first, Protocol::Encode(*answer), true);
				}
			}
			break;
		case MT::kQuestReward:
			// A player got a shared quest's reward in a conversation: passed on to the others, who give it to their players
			// (docs/DESIGN.md, "Quests", "Rewards"); never kept. One sent before its game heard the host's reset is of the
			// old world (the host's game, loaded back, must not get it), and dropped as its quest reports are.
			if (auto reward = Protocol::DecodeQuestReward(a_data)) {
				if (a_peer.questResetsOwed != 0) {
					if (a_peer.rewardsStale++ == 0) {
						log(std::format("server: player {} said a quest reward of the world before the host's reset; dropped", a_peer.playerId));
					}
					break;
				}
				if (!a_peer.rewardBudget.Take(timeNow())) {
					if (a_peer.rewardsDropped++ == 0) {
						log(std::format("server: player {} says quest rewards faster than a conversation gives them; the rest are dropped", a_peer.playerId));
					}
					break;
				}
				reward->playerId = a_peer.playerId;
				broadcast(Protocol::Encode(*reward, MT::kRemoteQuestReward), true, &a_key);
			}
			break;
		case MT::kQuestGifts:
			// What an object of a quest gave the player who used it: the first word on it is the session's, kept as the stage
			// it came with is, and goes to the others. The host's game says its world's with its quests.
			if (const auto said = Protocol::DecodeQuestGifts(a_data)) {
				if (a_peer.questResetsOwed != 0) {
					if (a_peer.giftsStale++ == 0) {
						log(std::format("server: player {} said a quest object's gift of the world before the host's reset; dropped", a_peer.playerId));
					}
					break;
				}
				if (said->past && (a_peer.playerId != hostId || hostId == 0)) {
					break;  // a friend's world is never the session's
				}
				// no budget as a talk's rewards have: one dropped here would never be said again. Each is kept and passed on
				// once, and the book has its most.
				const auto took = gifts.Report(said->gifts);
				if (took.over != 0 && !std::exchange(giftsFullSaid, true)) {
					log(std::format("server: the session keeps {} gifts of quests' objects, its most; a new one is not kept or passed on", gifts.Size()));
				}
				for (const auto& packet : Protocol::GiftBatches(took.news, MT::kRemoteQuestGifts, said->past ? 0 : a_peer.playerId, said->past)) {
					broadcast(packet, true, &a_key);
				}
			}
			break;
		case MT::kClock:
			// Every game says its clock; only the owner's is the session's (kept, and passed on to the others). The
			// others' are read and dropped, said once for each connection: a friend's wait, sleep or console never moves
			// anyone else's time, and their game is brought back to the owner's.
			if (auto said = Protocol::DecodeClockState(a_data)) {
				if (const auto owner = clockOwner(); a_peer.playerId != owner) {
					if (!std::exchange(a_peer.toldNotClockOwner, true)) {
						log(std::format("server: player {} does not keep the session's clock (player {} does): its clock is not passed on", a_peer.playerId, owner));
					}
					break;
				}
				said->playerId = a_peer.playerId;
				sessionClock = *said;
				sessionDays.Heard(said->playerId, said->daysPassed);
				dragonWait.Clock(said->playerId, said->daysPassed);
				a_peer.clockOwed = true;  // until the others have it: now, or the newest once the budget allows
				if (a_peer.clockBudget.Take(timeNow())) {
					broadcast(Protocol::Encode(*said, MT::kRemoteClock), true, &a_key);
					a_peer.clockOwed = false;
				}
			}
			break;
		case MT::kLoot:
			// Each move the log takes is numbered and goes to every game, the reporter's too, with who made it; the rest go
			// back to the reporter alone (kLootAnswer), each with why: every move is answered, so a game never waits for
			// an echo that is not coming. A batch past the budget is answered busy, all of it.
			if (const auto batch = Protocol::DecodeLootBatch(a_data)) {
				using E = Protocol::LootEntry;
				std::vector<E> news;
				std::vector<E> answers;
				if (!a_peer.lootBudget.Take(timeNow())) {
					if (a_peer.lootDropped++ == 0) {
						log(std::format("server: player {} reports loot faster than the server passes it on; the rest is answered busy", a_peer.playerId));
					}
					for (auto e : batch->entries) {
						e.answer = E::kBusy;
						answers.push_back(e);
					}
				} else {
					for (auto e : batch->entries) {
						E    out;
						auto answer = e;
						if (e.spawner == 0 && houses.Owns(a_peer.playerId, e.house)) {
							chests.Say(a_peer.playerId, e.holderId, e.house);
						}
						// At a chest of a house whose owner doesn't let them in: not taken, but for the undoing of a take, which only
						// brings back what they took there. (Their game closes the chest; this is a move of just then, or a game that doesn't.)
						const auto now = timeNow();
						const bool undoes = e.undo && e.spawner == 0 && (e.kind == E::kPut || e.kind == E::kTake);
						const auto undone = undoes ? loot.UndoneBy(a_peer.playerId, e) : LootLog::Undoes{};
						const bool closed = e.house != 0 && !houses.Takes(a_peer.playerId, e.house, now);
						const bool returns = undoes && e.kind == E::kPut && undone.all > 0;
						if (closed && returns) {
							e.count = static_cast<std::uint32_t>((std::min)(std::int64_t{ e.count }, undone.all));
						} else if (closed) {
							if (!std::exchange(a_peer.toldClosed, true)) {
								log(std::format("server: player {} moved something at a house's chest that is closed to them; not taken (said once)", a_peer.playerId));
							}
							answer.answer = E::kClosed;
							answers.push_back(answer);
							continue;
						}
						auto notFor = e.house != 0 ? houses.NotFor(a_peer.playerId, e.house, now, e.undo) : std::vector<std::uint32_t>{};
						for (const auto& [player, house] : e.spawner == 0 ? chests.Others(e.holderId, e.house) : std::vector<std::pair<std::uint32_t, std::uint32_t>>{}) {
							const auto theirs = houses.NotFor(a_peer.playerId, house, now, e.undo);
							if (std::ranges::find(theirs, player) != theirs.end() && std::ranges::find(notFor, player) == notFor.end()) {
								notFor.push_back(player);
							}
						}
						for (const auto& [player, heard] : undone.heard) {
							// Their copy never saw what this undoes.
							if (heard <= 0 && std::ranges::find(notFor, player) == notFor.end()) {
								notFor.push_back(player);
							}
						}
						switch (loot.Report(e, a_peer.playerId, out, std::move(notFor))) {
						case LootLog::Take::kNews:
							news.push_back(out);
							continue;
						case LootLog::Take::kFull:
							if (!std::exchange(lootFullSaid, true)) {
								log(std::format("server: the session keeps {} moves of loot, its most; a new one is not kept or passed on", loot.Size()));
							}
							answer.answer = E::kFull;
							break;
						case LootLog::Take::kRefused:
							answer.answer = E::kRefused;
							break;
						}
						answers.push_back(answer);
					}
				}
				if (!news.empty()) {
					for (const auto& [key, peer] : peers) {
						// An owner who doesn't let them in never hears of it. One whose houses aren't known yet hears of it in the catch-up it asks for after it has said them.
						if (!peer.joined || peer.apart || !peer.housesHeard) {
							continue;
						}
						auto theirs = news;
						std::erase_if(theirs, [&](const E& a_e) { return !loot.Hears(peer.playerId, a_e.number); });
						loot.Told(peer.playerId);
						for (const auto& packet : Protocol::LootBatches(theirs, MT::kRemoteLoot)) {
							send(key, packet, true);
						}
					}
				}
				for (const auto& packet : Protocol::LootBatches(answers, MT::kLootAnswer)) {
					send(a_key, packet, true);
				}
			}
			break;
		case MT::kHouses:
			if (const auto claim = Protocol::DecodeHouseClaim(a_data)) {
				if (a_peer.houseBudget.Take(timeNow())) {
					a_peer.housesOwed.reset();
					sayHouses(a_peer, *claim);
				} else {
					a_peer.housesOwed = *claim;  // the newest counts, once the budget allows
				}
			}
			break;
		case MT::kHouseChests:
			if (const auto list = Protocol::DecodeHouseChestList(a_data); list && a_peer.houseBudget.Take(timeNow()) && houses.Owns(a_peer.playerId, list->house)) {
				for (const auto chest : list->chests) {
					chests.Say(a_peer.playerId, chest, list->house);
				}
			}
			break;
		case MT::kHouseDefault:
			if (hostId == 0 || a_peer.playerId != hostId) {
				if (!a_peer.toldNoCommand) {
					a_peer.toldNoCommand = true;
					log(std::format("server: player {} is not the host, and set a rule of the session; nothing done (said once)", a_peer.playerId));
				}
			} else if (const auto rule = Protocol::DecodeHouseDefault(a_data)) {
				if (houses.SetDefault(rule->rule, timeNow())) {
					log(std::format("server: the chests of an owner who set nothing are now {}", rule->rule == Protocol::HouseRule::kOwner ? "their own" : "everyone's"));
					tellHouses();
				}
			}
			break;
		case MT::kAskLoot:
			if (const auto ask = Protocol::DecodeLootAsk(a_data)) {
				// Not before it has said its player's houses: what others did there meanwhile may be none of theirs (sayHouses).
				if (a_peer.housesHeard && !a_peer.housesOwed && a_peer.lootAskBudget.Take(timeNow())) {
					a_peer.lootAskOwed.reset();
					sendLoot(a_key, a_peer.playerId, *ask);
				} else {
					// Answered from the loop once the budget has room. A newer ask replaces one owed: the game asked again for
					// a world since replaced, and goes by the answer to its newest ask alone (LootAsk::ask).
					a_peer.lootAskOwed = *ask;

				}
			}
			break;
		case MT::kReportDrop:
			// Offered to its dropper alone; it lies there for everyone once their game says the item left its world
			// (kClaimDrop kPlaced). A report not taken is answered with no number: the item stays its dropper's own.
			if (auto drop = Protocol::DecodeDroppedItem(a_data)) {
				const auto refuse = [&](std::string_view a_why) {
					if (a_peer.dropsRefused++ == 0) {
						log(std::format("server: an item player {} dropped is not given ({}); it stays theirs", a_peer.playerId, a_why));
					}
					auto answer = *drop;
					answer.dropId = 0;
					answer.ownerId = a_peer.playerId;
					send(a_key, Protocol::Encode(answer, MT::kDropPlaced), true);
				};
				if (!a_peer.dropBudget.Take(timeNow())) {
					refuse("dropped faster than the server takes them");
					break;
				}
				const auto added = drops.Add(a_peer.playerId, *drop);
				switch (added.outcome) {
				case DropStore::Outcome::kAdded:
					send(a_key, Protocol::Encode(*added.drop, MT::kDropPlaced), true);
					break;
				case DropStore::Outcome::kRepeat:
					if (added.drop) {
						send(a_key, Protocol::Encode(*added.drop, MT::kDropPlaced), true);  // the offer again, or that it lies there
					}
					break;
				case DropStore::Outcome::kFull:
					refuse("the session holds as many dropped items as it keeps");
					break;
				case DropStore::Outcome::kOwnerFull:
					refuse("they have as many items lying about as one player may");
					break;
				case DropStore::Outcome::kInvalid:
					refuse("an item or a place the session can't name");
					break;
				}
			}
			break;
		case MT::kClaimDrop:
			if (const auto claim = Protocol::DecodeClaimDrop(a_data)) {
				using C = Protocol::DropClaim;
				switch (claim->op) {
				case C::kPlaced:
					if (const auto drop = drops.Confirm(a_peer.playerId, claim->dropId)) {
						broadcast(Protocol::Encode(*drop, MT::kDropPlaced), true, nullptr);  // its dropper's game hears it too
					}
					break;
				case C::kKept:
					(void)drops.Keep(a_peer.playerId, claim->dropId);
					break;
				case C::kTake:
					// Each answer echoes the claim's number of its world (ClaimDrop::nonce): the claimer picks up only a
					// grant of a claim it made since its last load (DropRules::AnswersClaim).
					if (auto gone = drops.Take(a_peer.playerId, claim->dropId)) {
						gone->nonce = claim->nonce;
						broadcast(Protocol::Encode(*gone), true, nullptr);
						// Their own, back with them: no loan of theirs any more (their game keeps no second one of it).
						if (auto back = drops.TakenBack(claim->dropId); !back.empty()) {
							send(a_key, Protocol::Encode(Protocol::DropsSaved{ std::move(back) }), true);
						}
					} else {
						// Taken already (or never lying): the claimer alone hears who has it, so it stops asking.
						send(a_key, Protocol::Encode(Protocol::DropGone{ claim->dropId, drops.TakerOf(claim->dropId), claim->nonce }), true);
					}
					break;
				case C::kGiveBack:
					{
						const bool ended = !drops.TakenBack(claim->dropId).empty();
						for (const auto& drop : drops.GiveBack(a_peer.playerId, claim->dropId)) {
							broadcast(Protocol::Encode(drop, MT::kDropPlaced), true, nullptr);
						}
						// It had come back to them and ended their loan of it, which stands again: their game let go of it.
						if (ended) {
							for (const auto& packet : Protocol::DropLists(drops.LentBy(a_peer.playerId), MT::kDropsLent)) {
								send(a_key, packet, true);
							}
						}
					}
					break;
				}
			}
			break;
		case MT::kDropRecord:
			// What it says is of the book it names; one of another book says only that this world holds nothing of ours.
			if (const auto record = Protocol::DecodeDropRecord(a_data)) {
				if (a_peer.dropRecordBudget.Take(timeNow())) {
					a_peer.dropRecordOwed.reset();
					a_peer.dropsSavedOwed.reset();
					reconcileDrops(a_key, a_peer, *record);
				} else {
					a_peer.dropsSavedOwed.reset();
					a_peer.dropRecordOwed = *record;  // the newest: its world is the one that counts
				}
			}
			break;
		case MT::kDropsSaved:
			// A save of theirs holds what they took: each one's owner, if still in, need not keep it any longer.
			if (auto saved = Protocol::DecodeDropsSaved(a_data)) {
				if (a_peer.dropRecordOwed) {
					a_peer.dropsSavedOwed = std::move(*saved);  // of the world that record is of; each says all of them
				} else {
					dropsSaved(a_peer, *saved);
				}
			}
			break;
		case MT::kPlayerFace:
			// As the looks: kept for whoever joins later, passed on to those there now, the same again ignored.
			if (auto face = Protocol::DecodePlayerFace(a_data)) {
				if (a_peer.face && *a_peer.face == *face) {
					break;
				}
				a_peer.face = std::move(*face);
				a_peer.faceOwed = true;  // until the others have it: now, or the newest once the budget allows
				if (a_peer.faceBudget.Take(timeNow())) {
					broadcast(Protocol::Encode(Protocol::RemoteFace{ a_peer.playerId, *a_peer.face }), true, &a_key);
					a_peer.faceOwed = false;
				}
			}
			break;
		case MT::kModLook:
			// As the face, but in parts: a run is kept and passed on once it is whole and reads; one that does not is dropped
			// whole, and what was kept before stays.
			if (const auto part = Protocol::DecodeModLookPart(a_data)) {
				const auto kind = static_cast<std::size_t>(part->kind);
				auto&      in = a_peer.modLooksIn[kind];
				if (!a_peer.modLookBudget.Take(timeNow())) {
					in.Reset();
					if (!std::exchange(a_peer.toldModLooksDropped, true)) {
						log(std::format("server: player {} sends looks from mods too fast: dropped", a_peer.playerId));
					}
					break;
				}
				auto whole = in.Add(*part);
				if (ModLooks::PassedOn(part->kind)) {
					// To the one game it is for, and not kept: gone once sent.
					const auto to = std::ranges::find_if(peers, [&](const auto& a_other) { return a_other.second.joined && !a_other.second.apart && a_other.second.playerId == part->player; });
					if (whole && ModLooks::Valid(part->kind, *whole) && to != peers.end() && to->first != a_key && to->second.modLooksOut.Waiting() + whole->size() <= MAX_PASSED_ON) {
						to->second.modLooksOut.Put(a_peer.playerId, part->kind, std::make_shared<const ModLooks::Bytes>(std::move(*whole)));
					}
					break;
				}
				if (!whole || !ModLooks::Valid(part->kind, *whole) || (a_peer.modLooks[kind] && *a_peer.modLooks[kind] == *whole)) {
					break;
				}
				a_peer.modLooks[kind] = std::make_shared<const ModLooks::Bytes>(std::move(*whole));
				for (auto& [key, peer] : peers) {
					if (peer.joined && !peer.apart && key != a_key) {
						peer.modLooksOut.Put(a_peer.playerId, part->kind, a_peer.modLooks[kind]);
					}
				}
			}
			break;
		case MT::kPlayerStatus:
			// As the face: kept for whoever joins later, passed on to those there now, the same again ignored.
			if (const auto status = Protocol::DecodePlayerStatus(a_data)) {
				if (a_peer.status && *a_peer.status == *status) {
					break;
				}
				a_peer.status = *status;
				a_peer.statusOwed = true;  // until the others have it: now, or the newest once the budget allows
				if (a_peer.statusBudget.Take(timeNow())) {
					broadcast(Protocol::Encode(Protocol::RemoteStatus{ a_peer.playerId, *a_peer.status }), true, &a_key);
					a_peer.statusOwed = false;
				}
			}
			break;
		case MT::kMapMarkers:
			// Markers a player discovered (MapBook.h): what is new to the session goes to the others with the finder
			// named, at most twice a marker (seen, then discovered) whoever sends it; the same again passes nothing.
			if (const auto msg = Protocol::DecodeMapMarkers(a_data)) {
				if (auto gained = mapBook.Take(msg->markers); !gained.empty()) {
					broadcast(Protocol::Encode(Protocol::MapMarkers{ a_peer.playerId, std::move(gained) }), true, &a_key);
				}
			}
			break;
		case MT::kTrip:
			// A player's trip: to the others with the traveller named, within its budget.
			if (auto trip = Protocol::DecodeTrip(a_data)) {
				if (!a_peer.tripBudget.Take(timeNow())) {
					if (a_peer.tripsDropped++ == 0) {
						log(std::format("server: player {} sent trips past their budget; those are dropped", a_peer.playerId));
					}
					break;
				}
				trip->traveller = a_peer.playerId;
				broadcast(Protocol::Encode(*trip), true, &a_key);
			}
			break;
		case MT::kRoomWord:
		case MT::kRoomStart:
			// A new game together (common/RoomBook.h): the host opens the room and starts it, everyone says ready. Within one
			// budget; past it the word is dropped.
			if (!a_peer.roomBudget.Take(timeNow())) {
				break;
			}
			if (*type == MT::kRoomWord) {
				if (const auto word = Protocol::DecodeRoomWord(a_data); word && room.Word(a_peer.playerId, *word, a_peer.playerId == hostId)) {
					broadcast(Protocol::Encode(room.Room()), true, nullptr);
				}
			} else if (*type == MT::kRoomStart) {
				if (Protocol::DecodeRoomStart(a_data)) {
					if (const auto run = room.Start(a_peer.playerId == hostId)) {
						log(std::format("server: the host started a new game together (run {}, {} player(s))", *run, room.Size()));
						newWorld();  // everyone's world is a new one: nothing taken, opened or killed before is of it
						updateLevel();  // by who is in it still
						broadcast(Protocol::Encode(room.Room()), true, nullptr);
						broadcast(Protocol::Encode(Protocol::RoomStart{ *run }), true, nullptr);
					}
				}
			}
			break;
		case MT::kName:
			// A player's name is another now: cleaned as the hello's was, kept for who joins later, and told to the others.
			if (const auto msg = a_peer.nameBudget.Take(timeNow()) ? Protocol::DecodePlayerJoined(a_data) : std::nullopt) {
				if (auto shown = Name::Shown(msg->name, a_peer.playerId); shown != a_peer.name) {
					a_peer.name = std::move(shown);
					broadcast(Protocol::EncodeName({ a_peer.playerId, a_peer.name }), true, &a_key);
					room.Named(a_peer.playerId, a_peer.name);
					if (room.Known()) {
						broadcast(Protocol::Encode(room.Room()), true, nullptr);
					}
				}
			}
			break;
		case MT::kApart:
			// A game goes apart for its player's own opening, or is back (common/ApartRules.h). Going, it takes what it held of
			// the world with it, as a player who leaves does; back, it is sent the world as a joiner is. Each word is
			// answered to its game with its turn (the answer to "back" comes before the world), the others hear a change.
			if (const auto word = Protocol::DecodeApart(a_data)) {
				const bool changed = word->on != a_peer.apart;
				const auto said = Protocol::Encode(Protocol::Apart{ a_peer.playerId, word->on, word->turn });
				if (word->on) {
					if (changed) {
						log(std::format("server: player {} plays their own opening: apart from the world until it is over", a_peer.playerId));
						tellDuels(duels.Left(a_peer.playerId));  // while the others still show them, and they still hear it
						a_peer.apart = true;
						a_peer.openingPlace.reset();
						broadcast(said, true, &a_key);
						for (auto& [key, peer] : peers) {
							peer.modLooksOut.Forget(a_peer.playerId);
						}
						leaveWorld(a_key, a_peer);
						// Said afresh as it comes back, as after a welcome.
						a_peer.looks.reset();
						a_peer.face.reset();
						a_peer.status.reset();
						a_peer.downed.reset();
						a_peer.blows.reset();
						a_peer.sneaks.reset();
						a_peer.sneakOwed = false;
						a_peer.hovers = false;
						a_peer.waypoint = {};
						a_peer.pingPassed = false;
						a_peer.modLooks = {};
						a_peer.modLooksIn = {};
						a_peer.modLooksOut.Clear();
						a_peer.rollLevel = 0;
						a_peer.looksOwed = a_peer.faceOwed = a_peer.statusOwed = a_peer.waypointOwed = false;
						a_peer.asksOwed = a_peer.pickupAsksOwed = a_peer.trapAsksOwed = a_peer.triggerAsksOwed = a_peer.questAsksOwed = a_peer.clockOwed = false;
						a_peer.lootAskOwed.reset();
						a_peer.altarAskOwed.reset();
						a_peer.housesOwed.reset();
						a_peer.housesHeard = false;
						a_peer.dropRecordOwed.reset();
						a_peer.dropsSavedOwed.reset();
						a_peer.questResetsOwed = a_peer.worldResetsOwed = 0;
					}
					send(a_key, said, true);
				} else {
					a_peer.apart = false;
					send(a_key, said, true);
					if (changed) {
						log(std::format("server: player {}'s opening is over: in the world with the others", a_peer.playerId));
						broadcast(said, true, &a_key);
						sendWorld(a_key, a_peer);
					}
				}
			}
			break;
		case MT::kBring:
			// Bring my friends: an ask to the others, an answer to its asker alone (never to the sender itself), the sender
			// named, within its budget, as a trip is passed on.
			if (auto msg = Protocol::DecodeBring(a_data)) {
				const bool ask = msg->kind == Protocol::Bring::kAsk;
				const auto to = ask || msg->to == a_peer.playerId ? std::nullopt : peerOf(msg->to);
				if (!ask && !to) {
					break;
				}
				if (!(ask ? a_peer.bringAskBudget : a_peer.bringAnswerBudget).Take(timeNow())) {
					if (a_peer.bringsDropped++ == 0) {
						log(std::format("server: player {} sent brings past their budget; those are dropped", a_peer.playerId));
					}
					break;
				}
				msg->from = a_peer.playerId;
				if (ask) {
					msg->to = 0;
					log(std::format("server: player {} asks the others to come to them", a_peer.playerId));
					broadcast(Protocol::Encode(*msg), true, &a_key);
				} else {
					send(*to, Protocol::Encode(*msg), true);
				}
			}
			break;
		case MT::kOpening:
			// Between games in their own openings alone, and never kept: who is in the world neither says nor hears it.
			if (auto part = Protocol::DecodeOpeningPart(a_data); part && a_peer.apart) {
				const auto now = timeNow();
				const auto type = Protocol::PeekType(part->said).value_or(MT::kOpening);
				const auto kind = ApartRules::CarriedAt(type, part->said.size());
				if (!kind || !a_peer.openingBudgets[*kind].Take(now)) {
					if (a_peer.openingsDropped++ == 0) {
						log(std::format("server: player {} says more of their opening than the server passes on; the rest is dropped", a_peer.playerId));
					}
					break;
				}
				if (type == MT::kPlayerActions) {
					// A stagger is what a blow did to them: of the fight in their own game, and nobody else's.
					auto acts = Protocol::DecodePlayerActions(part->said);
					std::erase_if(acts->actions, [](const Protocol::PlayerAction& a_act) { return a_act.stagger.has_value(); });
					if (acts->actions.empty()) {
						break;
					}
					part->said = Protocol::Encode(*acts);
				}
				a_peer.openingPlace = part->place;
				part->playerId = a_peer.playerId;
				const auto packet = Protocol::Encode(*part);
				const bool where = type == MT::kPlayerState && a_peer.openingWhere.Take(now);
				for (const auto& [key, peer] : peers) {
					if (peer.joined && peer.apart && key != a_key && ApartRules::GoesTo(type, part->place, peer.openingPlace, where)) {
						send(key, packet, ApartRules::CARRIED[*kind].reliable);  // as the message it carries goes
					}
				}
			}
			break;
		case MT::kPing:
			// Something a player points out: to the others with the player named, within its budget. One in a place the
			// session can't name is nowhere for anyone.
			a_peer.pingPassed = false;  // what is said next is of this one
			if (auto ping = Protocol::DecodePing(a_data); ping && (ping->cell != 0 || ping->worldspace != 0)) {
				if (!a_peer.pingBudget.Take(timeNow())) {
					if (a_peer.pingsDropped++ == 0) {
						log(std::format("server: player {} pings faster than the server passes them on; the rest are dropped", a_peer.playerId));
					}
					break;
				}
				ping->playerId = a_peer.playerId;
				broadcast(Protocol::Encode(*ping), true, &a_key);
				a_peer.pingPassed = true;
				a_peer.pingAnswered.clear();
			}
			break;
		case MT::kPingWord:
			if (auto answer = Protocol::DecodePingWord(a_data); answer && answer->about != 0) {
				// To somebody else's ping, once for each that is up. It goes to its sender too, whose game shows it only then: one that
				// crosses with that ping's end, or with their next one, reads the same on every screen.
				const auto to = answer->about != a_peer.playerId ? peerOf(answer->about) : std::nullopt;
				const auto pinger = to ? peers.find(*to) : peers.end();
				if (pinger == peers.end() || !pinger->second.pingPassed || pinger->second.pingAnswered.contains(a_peer.playerId) || !a_peer.pingWordBudget.Take(timeNow())) {
					break;
				}
				pinger->second.pingAnswered.insert(a_peer.playerId);
				answer->playerId = a_peer.playerId;
				broadcast(Protocol::Encode(*answer), true, nullptr);
				break;
			}
			if (auto said = Protocol::DecodePingWord(a_data); said && said->word != Protocol::PingWord::kPassedOn && a_peer.pingPassed && a_peer.pingWordBudget.Take(timeNow())) {
				said->playerId = a_peer.playerId;
				a_peer.pingPassed = said->word != Protocol::PingWord::kGone;
				broadcast(Protocol::Encode(*said), true, &a_key);
			}
			break;
		case MT::kWaypoint:
			// As the status: kept for whoever joins later, passed on to those there now, the same again ignored.
			if (auto point = Protocol::DecodeWaypoint(a_data)) {
				point->playerId = a_peer.playerId;
				if (a_peer.waypoint == *point || (a_peer.waypoint.worldspace == 0 && point->worldspace == 0)) {
					break;
				}
				a_peer.waypoint = *point;
				a_peer.waypointOwed = true;  // as the looks
				if (a_peer.waypointBudget.Take(timeNow())) {
					broadcast(Protocol::Encode(a_peer.waypoint), true, &a_key);
					a_peer.waypointOwed = false;
				}
			}
			break;
		case MT::kNpcClaims:
			// Each claim as NpcBook rules: everyone hears who runs an NPC that changed hands (the claimant too: its
			// answer), and a refused claimant hears who runs it instead.
			if (const auto msg = Protocol::DecodeNpcClaims(a_data)) {
				const auto          now = timeNow();
				Protocol::NpcOwners changes;
				Protocol::NpcOwners refused;
				std::vector<Protocol::Ride> ridesEnded;  // of the spawns deleted, and their sits
				std::vector<Protocol::Sit>  sitsEnded;
				std::vector<Protocol::NpcKey> racesEnded;  // of those that were of another race
				Unsaid unsaid;
				for (auto claim : msg->claims) {
					// One that follows two players goes with its owner alone (FollowerBook): the other's game has it, no more. Nor
					// does a crime seen take a follower from their owner's game, one told to wait either.
					const auto follows = claim.key.IsSpawn() ? 0 : followers.Owner(claim.key.id);
					if ((claim.why == Protocol::ClaimWhy::kFollower || claim.why == Protocol::ClaimWhy::kCrime) && follows != 0 && follows != a_peer.playerId) {
						claim.why = Protocol::ClaimWhy::kHave;
					}
					// Who ran it: a death in that game a moment after it lost the NPC still counts (NpcFates::DEATH_GRACE).
					const auto was = npcs.Owner(claim.key);
					if (!claim.key.IsSpawn() && FormIds::IsRuntime(claim.key.id)) {
						continue;  // a number one game made as it ran, with no game named: in another it is somebody else
					}
					// One that is something else in its runner's game is that game's until it is itself again, whoever wants it.
					if (was != a_peer.playerId && claim.why != Protocol::ClaimWhy::kRelease && claim.why != Protocol::ClaimWhy::kGone &&
						(npcsChanged.contains(claim.key) || (claim.why == Protocol::ClaimWhy::kChange && !a_peer.changeBudget.Take(now)))) {
						refused.owners.push_back({ claim.key, was });
						continue;
					}
					// One of a scene's cast stays with the game that leads it, whoever fights it or has it follow them.
					if (const auto leader = scenes.HeldBy(claim.key, now); leader != 0 && leader != a_peer.playerId && claim.why != Protocol::ClaimWhy::kRelease &&
																		   claim.why != Protocol::ClaimWhy::kGone) {
						refused.owners.push_back({ claim.key, was });
						continue;
					}
					// A body a player's spell has up is their game's until it falls, loaded there or on its way through a door.
					if (ups.Has(claim.key) && claim.why != Protocol::ClaimWhy::kGone) {
						if (was != a_peer.playerId && claim.why != Protocol::ClaimWhy::kRelease) {
							refused.owners.push_back({ claim.key, was });
						}
						continue;
					}
					switch (npcs.Claim(a_peer.playerId, claim, now)) {
					case NpcBook::Outcome::kGranted:
						handOver(a_peer.playerId, claim.key, was, now, changes, unsaid);
						break;
					case NpcBook::Outcome::kReleased:
						changes.owners.push_back({ claim.key, 0 });
						npcGear.erase(claim.key);
						endChange(claim.key);
						fates.Released(claim.key);
						fates.HandedOver(claim.key, was, now);
						rides.Left(claim.key, now);
						sits.Left(claim.key, now);
						made.Erase(claim.key);  // its maker let go of it: said again if it loads there again
						break;
					case NpcBook::Outcome::kGone:
						// Its spawner's engine deleted it (protocol 45): run by nobody, and the copies go at once, a body too.
						changes.owners.push_back({ claim.key, 0 });
						if (changes.gone.size() < Protocol::MAX_NPC_CLAIMS) {
							changes.gone.push_back(claim.key);
						}
						endNpc(claim.key, ridesEnded, sitsEnded, racesEnded);
						break;
					case NpcBook::Outcome::kRefused:
						refused.owners.push_back({ claim.key, npcs.Owner(claim.key) });
						break;
					case NpcBook::Outcome::kKept:
					case NpcBook::Outcome::kIgnored:
						break;
					}
				}
				if (!changes.owners.empty()) {
					broadcast(Protocol::Encode(changes), true, nullptr);
				}
				sendRides(nullptr, nullptr, std::move(ridesEnded), false);
				sendSits(nullptr, nullptr, std::move(sitsEnded), false);
				sendRacesEnded(racesEnded);
				sendUnsaid(a_key, a_peer.playerId, unsaid);
				if (!refused.owners.empty()) {
					send(a_key, Protocol::Encode(refused), true);
				}
			}
			break;
		case MT::kNpcStates:
			// Only the states of NPCs the sender runs, the sender named as their runner.
			if (auto msg = Protocol::DecodeNpcStates(a_data)) {
				std::erase_if(msg->npcs, [&](const Protocol::NpcState& a_npc) { return !npcs.Runs(a_peer.playerId, a_npc.key); });
				if (!msg->npcs.empty()) {
					for (const auto& npc : msg->npcs) {
						if (npc.key.IsSpawn()) {
							made.Moved(npc.key, npc.state);  // where a made NPC stands now, for its merges and twins
						}
					}
					msg->runner = a_peer.playerId;
					if (std::ranges::none_of(msg->npcs, [&](const Protocol::NpcState& a_npc) { return ups.Has(a_npc.key); })) {
						broadcast(Protocol::Encode(*msg), false, &a_key);
					} else {
						// Of a raised body only to the games that read of those: another would show it alive where it has no body.
						auto less = *msg;
						std::erase_if(less.npcs, [&](const Protocol::NpcState& a_npc) { return ups.Has(a_npc.key); });
						const auto whole = Protocol::Encode(*msg);
						const auto rest = Protocol::Encode(less);
						for (const auto& [key, peer] : peers) {
							if (peer.joined && !peer.apart && key != a_key && (peer.readsUps || !less.npcs.empty())) {
								send(key, peer.readsUps ? whole : rest, false);
							}
						}
					}
				}
				mergeMade(timeNow());
			}
			break;
		case MT::kNpcMades:
			// Each made NPC as MadeBook rules (only the maker's own spawns): shared ones are granted to their maker at once
			// (everyone hears who runs it before the maker hears its answer) and passed on to the others, the maker named; a
			// twin's maker hears which NPC its own shows; each one is answered.
			if (const auto msg = Protocol::DecodeNpcMades(a_data)) {
				const auto               now = timeNow();
				Protocol::NpcMades       shared{ .sender = a_peer.playerId };
				Protocol::NpcMadeAnswers answers;
				Protocol::NpcOwners      granted;
				std::vector<Protocol::Ride> ridesEnded;  // of the ones gone, and their sits
				std::vector<Protocol::Sit>  sitsEnded;
				std::vector<Protocol::NpcKey> racesEnded;  // of those that were of another race
				for (const auto& said : msg->mades) {
					if (said.source.Gone()) {
						// gone from its maker's world: the others' copies go with it (passed on), nothing to answer
						if (made.Gone(a_peer.playerId, said)) {
							shared.mades.push_back(said);
						}
						if (said.key.IsSpawn() && said.key.spawner == a_peer.playerId) {
							endNpc(said.key, ridesEnded, sitsEnded, racesEnded);
						}
						continue;
					}
					const auto answer = made.Report(a_peer.playerId, said);
					if (answer.verdict == Protocol::MadeVerdict::kShared) {
						loot.Born(said.key);  // the claim below is no news while its maker still runs the one before
						if (npcs.Claim(a_peer.playerId, Protocol::NpcClaim{ said.key, Protocol::ClaimWhy::kHave }, now) == NpcBook::Outcome::kGranted) {
							granted.owners.push_back({ said.key, a_peer.playerId });
							rides.Granted(said.key, now);
							sits.Granted(said.key, now);
						}
						shared.mades.push_back(said);
					} else if (answer.verdict == Protocol::MadeVerdict::kTwin) {
						log(std::format("server: player {}'s made NPC {:08X} is the twin of player {}'s {:08X}", a_peer.playerId, said.key.id, answer.twin.spawner, answer.twin.id));
					}
					answers.answers.push_back({ said.key, answer.verdict, answer.twin });
				}
				if (!granted.owners.empty()) {
					broadcast(Protocol::Encode(granted), true, nullptr);
				}
				if (!shared.mades.empty()) {
					broadcast(Protocol::Encode(shared), true, &a_key);
				}
				sendRides(nullptr, nullptr, std::move(ridesEnded), false);
				sendSits(nullptr, nullptr, std::move(sitsEnded), false);
				sendRacesEnded(racesEnded);
				if (!answers.answers.empty()) {
					send(a_key, Protocol::Encode(answers), true);
				}
			}
			break;
		case MT::kNpcMadeAnswers:
			break;  // the server's own word: never taken from a game
		case MT::kNpcActions:
			if (auto msg = Protocol::DecodeNpcActions(a_data)) {
				std::erase_if(msg->actions, [&](const Protocol::NpcAction& a_action) { return !npcs.Runs(a_peer.playerId, a_action.key); });
				if (!msg->actions.empty()) {
					msg->runner = a_peer.playerId;
					broadcast(Protocol::Encode(*msg), true, &a_key);
				}
			}
			break;
		case MT::kNpcGear:
			// Kept for whoever joins later while it has this runner.
			if (auto msg = Protocol::DecodeNpcGear(a_data); msg && npcs.Runs(a_peer.playerId, msg->key)) {
				msg->runner = a_peer.playerId;
				npcGear[msg->key] = *msg;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kNpcHits:
			// Each hit to its NPC's runner alone, by the server's own book (NpcFates.h), the hitter named; one that can go
			// nowhere (nobody runs it, the hitter does, the session has it dead, past the hitter's budget) is answered here.
			if (const auto msg = Protocol::DecodeNpcHits(a_data)) {
				const auto                                  now = timeNow();
				Protocol::NpcHitAnswers                     answers;
				std::map<std::uint32_t, Protocol::NpcHits> toRunners;
				for (const auto& hit : msg->hits) {
					auto route = fates.RouteHit(a_peer.playerId, npcs.Owner(hit.key), hit, ups.Has(hit.key));
					if (!route.refused && (npcsChanged.contains(hit.key) || !peerOf(route.runner))) {  // nobody is there to be hit
						route.refused = Protocol::HitVerdict::kNobody;
					}
					if (!route.refused && !a_peer.hitBudget.Take(now)) {
						route.refused = Protocol::HitVerdict::kBusy;
					}
					if (route.refused) {
						answers.answers.push_back({ hit.key, a_peer.playerId, hit.seq, *route.refused, 0.0f });
						continue;
					}
					auto& out = toRunners[route.runner];
					out.hitter = a_peer.playerId;
					out.hits.push_back(hit);
				}
				for (const auto& [runner, hits] : toRunners) {
					if (const auto to = peerOf(runner)) {
						send(*to, Protocol::Encode(hits), true);
					}
				}
				if (!answers.answers.empty()) {
					send(a_key, Protocol::Encode(answers), true);
				}
			}
			break;
		case MT::kNpcReactions:
			// Each reaction to its NPC's runner alone, by the server's own book, the player named. One of an NPC nobody runs, the
			// sender runs (its copy was the NPC a moment ago: what it showed stands), or the session has dead goes nowhere.
			if (const auto msg = Protocol::DecodeNpcReactions(a_data)) {
				const auto                                       now = timeNow();
				std::map<std::uint32_t, Protocol::NpcReactions> toRunners;
				for (const auto& reaction : msg->reactions) {
					const auto runner = npcs.Owner(reaction.key);
					if (runner == 0 || runner == a_peer.playerId || (fates.IsDead(reaction.key) && !ups.Has(reaction.key)) || !peerOf(runner)) {
						continue;
					}
					if (!a_peer.reactionBudget.Take(now)) {
						if (!a_peer.toldReactionsDropped) {
							a_peer.toldReactionsDropped = true;
							log(std::format("server: player {} sends hit reactions faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
						}
						continue;
					}
					auto& out = toRunners[runner];
					out.player = a_peer.playerId;
					out.reactions.push_back(reaction);
				}
				for (const auto& [runner, reactions] : toRunners) {
					if (const auto to = peerOf(runner)) {
						send(*to, Protocol::Encode(reactions), true);
					}
				}
			}
			break;
		case MT::kSneakSelf:
			// To the others, the player named, and kept for whoever joins later.
			if (auto msg = Protocol::DecodeSneakSelf(a_data)) {
				msg->player = a_peer.playerId;
				a_peer.sneaks = *msg;
				a_peer.sneakOwed = true;  // as the looks
				if (a_peer.sneakBudget.Take(timeNow())) {
					broadcast(Protocol::Encode(*msg), true, &a_key);
					a_peer.sneakOwed = false;
				}
			}
			break;
		case MT::kSneakSeen:
			// Only an NPC's runner knows what it has noticed, by the server's own book; to the one who sneaks alone.
			if (auto msg = Protocol::DecodeSneakSeen(a_data); msg && msg->player != a_peer.playerId) {
				const auto to = peerOf(msg->player);
				const auto now = timeNow();
				std::erase_if(msg->npcs, [&](const Protocol::SneakSight& a_npc) {
					return npcs.Owner(a_npc.key) != a_peer.playerId || fates.IsDead(a_npc.key) || !a_peer.sneakSeenBudget.Take(now);
				});
				if (to && !msg->npcs.empty()) {
					msg->player = a_peer.playerId;
					send(*to, Protocol::Encode(*msg), true);
				}
			}
			break;
		case MT::kNpcHitAnswers:
			// A runner's answers, each to its hitter alone. Only an NPC's runner answers for it, as only a runner's word
			// of its health and deaths is passed on (kNpcHealths, kNpcDeaths): the game that runs it now by the server's
			// own book, or the one that let go of it a moment ago (NpcFates::RanLately), which answers a hit sent to it
			// before the hand-over. Any other game's answer would set the copy's health in the hitter's game (a forged
			// kApplied undoes the hitter's hit, a kDead or refusal gives it back): dropped, said once a player.
			if (const auto msg = Protocol::DecodeNpcHitAnswers(a_data)) {
				const auto                                       now = timeNow();
				std::map<std::uint32_t, Protocol::NpcHitAnswers> toHitters;
				// A blow the last runner dealt after it lost the NPC, to the runner now as the hitter's hit (NpcFates::
				// RouteAnswer): by runner, then by hitter.
				std::map<std::uint32_t, std::map<std::uint32_t, Protocol::NpcHits>> passOn;
				std::size_t                                      refused = 0;
				std::size_t                                      passed = 0;
				for (const auto& answer : msg->answers) {
					const auto owner = npcs.Owner(answer.key);
					const auto route = fates.RouteAnswer(a_peer.playerId, owner, answer, now);
					if (route.refused) {
						++refused;
						continue;
					}
					fates.Dealt(a_peer.playerId, owner, answer);  // until its health with it: a takeover first passes it on
					if (route.toHitter) {
						toHitters[answer.hitter].answers.push_back(answer);
					}
					if (route.passOn && peerOf(owner)) {
						auto& hits = passOn[owner][answer.hitter];
						hits.hitter = answer.hitter;
						if (hits.hits.size() < Protocol::MAX_NPC_HITS) {
							hits.hits.push_back(*route.passOn);
							++passed;
						}
					}
				}
				for (const auto& [runner, byHitter] : passOn) {
					if (const auto to = peerOf(runner)) {
						for (const auto& [hitter, hits] : byHitter) {
							send(*to, Protocol::Encode(hits), true);
						}
					}
				}
				if (passed != 0) {
					log(std::format("server: {} blow(s) player {} dealt after it lost the NPC(s) passed on to their runner now", passed, a_peer.playerId));
				}
				if (refused != 0 && !a_peer.toldAnswersDropped) {
					a_peer.toldAnswersDropped = true;
					log(std::format("server: player {} answered {} hit(s) on NPCs it does not run: dropped (said once)", a_peer.playerId, refused));
				}
				for (const auto& [hitter, answers] : toHitters) {
					if (const auto to = peerOf(hitter)) {
						send(*to, Protocol::Encode(answers), true);
					}
				}
			}
			break;
		case MT::kNpcHealths:
			// Only a runner's word of its own NPCs, named as its; one it says lives that the session had dead is back.
			if (auto msg = Protocol::DecodeNpcHealths(a_data)) {
				// One said alive just after its last runner's death reached us (NpcFates::Health::kStale) is dropped.
				const auto  now = timeNow();
				std::size_t revived = 0;
				std::erase_if(msg->npcs, [&](const Protocol::NpcHealth& a_npc) {
					if (ups.Has(a_npc.key)) {
						return true;  // up by a spell is not alive: its health goes by kNpcUp
					}
					const auto taken = fates.Said(a_peer.playerId, npcs.Owner(a_npc.key), a_npc, now);
					revived += taken == NpcFates::Health::kRevived ? 1 : 0;
					return taken == NpcFates::Health::kRefused || taken == NpcFates::Health::kStale;
				});
				if (revived != 0) {
					log(std::format("server: player {} says {} NPC(s) the session had dead live again", a_peer.playerId, revived));
				}
				if (!msg->npcs.empty()) {
					msg->runner = a_peer.playerId;
					broadcast(Protocol::Encode(*msg), true, &a_key);
				}
			}
			break;
		case MT::kNpcDeaths:
			// Only a runner's word, once for each NPC: no game kills one twice. A death from the game that ran it a moment
			// ago (NpcFates::Death::kLate: it died there before that game heard it lost it) goes to every game as the
			// server's word, that game too: its body is a copy now, and the new runner kills the NPC it has alive.
			if (auto msg = Protocol::DecodeNpcDeaths(a_data); msg && !msg->full) {
				const auto                  now = timeNow();
				Protocol::NpcDeaths         late;
				const auto                  day = sessionDays.Now();
				const bool                  host = hostId != 0 && a_peer.playerId == hostId;
				std::vector<Protocol::Roll> over;  // levelled ones: their rolls marked dead, so their next is another life
				for (auto& death : msg->deaths) {
					const bool follower = !death.key.IsSpawn() && followers.Owner(death.key.id) != 0;
					death.flags = static_cast<std::uint8_t>((death.flags & ~Protocol::kDeathFollower) | (follower ? Protocol::kDeathFollower : 0));
					death.life = (std::min)(death.life, lifeOf(death.key));  // no life the session has not heard begin
					death.ago = host ? death.ago : 0;  // the host's world is the session's; any other death is as old as the session's word of it
				}
				std::erase_if(msg->deaths, [&](const Protocol::NpcDeath& a_death) {
					if (ups.Has(a_death.key)) {
						return true;  // it died before it was raised: its fall is no death
					}
					const auto died = day ? std::optional{ *day - a_death.ago / 24.0 } : std::nullopt;
					if (a_death.ago != 0 && died && fates.DiedBefore(a_death, *died)) {
						return true;  // the host's save had that body before a friend's game said the death
					}
					const auto taken = fates.Died(a_peer.playerId, npcs.Owner(a_death.key), a_death, now, lifeOf(a_death.key), died);
					if (taken == NpcFates::Death::kLate) {
						late.deaths.push_back(a_death);
					}
					if (taken == NpcFates::Death::kNew || taken == NpcFates::Death::kLate) {
						if (const auto roll = a_death.key.IsSpawn() ? std::nullopt : rolls.Died(a_death.key.id)) {
							over.push_back(*roll);
						}
					}
					if (taken == NpcFates::Death::kOld) {
						return true;  // the one that lives now keeps what is its own
					}
					if (taken != NpcFates::Death::kRefused && a_death.key.IsSpawn()) {
						made.Erase(a_death.key);  // a dead one is no twin of a later one made of the same
					}
					if (taken != NpcFates::Death::kRefused) {
						minds.Gone(a_death.key);
						dragons.Gone(a_death.key);
					}
					return taken != NpcFates::Death::kNew;
				});
				if (!msg->deaths.empty()) {
					msg->runner = a_peer.playerId;
					broadcast(Protocol::Encode(*msg), true, &a_key);
				}
				if (!late.deaths.empty()) {
					log(std::format("server: player {} says {} NPC(s) it ran a moment ago died there: everyone is told", a_peer.playerId, late.deaths.size()));
					broadcast(Protocol::Encode(late), true, nullptr);
				}
				for (const auto& packet : Protocol::RollBatches(over, MT::kSessionRolls)) {
					broadcast(packet, true, nullptr);
				}
			}
			break;
		case MT::kMyLevel:
			if (const auto msg = Protocol::DecodeMyLevel(a_data)) {
				if (a_peer.rollLevel == 0) {
					log(std::format("server: player {} is level {} and {}", a_peer.playerId, msg->level,
						msg->ourWay ? "rolls the session's way" : "can't roll the session's way: its game takes the others' rolls"));
				}
				if (a_peer.rollLevel != msg->level) {
					a_peer.rollLevel = msg->level;
					updateLevel();
				}
			}
			break;
		case MT::kZoneLevels:
			// Zones first met in a game, or locked in the host's save: each new one goes to everyone, and a game that says
			// another level than the one that stands hears that one.
			if (const auto msg = Protocol::DecodeZoneLevels(a_data)) {
				const bool host = hostId != 0 && a_peer.playerId == hostId;
				if (options.npcLevel == Protocol::NpcLevelRule::kOwn || (msg->saved && !host)) {
					break;  // nobody's level counts, or a friend's save, which is not the session's world
				}
				if (!a_peer.rollBudget.Take(timeNow())) {
					if (a_peer.rollsDropped++ == 0) {
						log(std::format("server: player {} says rolls past their budget; those are dropped", a_peer.playerId));
					}
					break;
				}
				std::vector<Protocol::ZoneLevel> fresh;
				std::vector<Protocol::ZoneLevel> answers;
				for (const auto& zone : msg->zones) {
					switch (zoneLevels.Take(zone, msg->saved)) {
					case RollBook::Taken::kReplaced:
						answers.push_back(zone);  // its sender may have heard the one it replaces
						[[fallthrough]];
					case RollBook::Taken::kNew:
						fresh.push_back(zone);
						break;
					case RollBook::Taken::kStands:
						answers.push_back({ zone.zone, zoneLevels.Of(zone.zone) });
						break;
					case RollBook::Taken::kSame:
					case RollBook::Taken::kRefused:
						break;
					}
				}
				for (const auto& packet : Protocol::ZoneBatches(fresh, false)) {
					broadcast(packet, true, &a_key);
				}
				for (const auto& packet : Protocol::ZoneBatches(answers, false)) {
					send(a_key, packet, true);
				}
			}
			break;
		case MT::kRolls:
			// What levelled NPCs were rolled as in a game: each that stands goes to the others, and a game that says another
			// than the one that stands hears that one (common/RollBook.h).
			if (const auto msg = Protocol::DecodeRolls(a_data)) {
				const auto now = timeNow();
				if (options.npcLevel == Protocol::NpcLevelRule::kOwn) {
					break;
				}
				if (!a_peer.rollBudget.Take(now)) {
					if (a_peer.rollsDropped++ == 0) {
						log(std::format("server: player {} says rolls past their budget; those are dropped", a_peer.playerId));
					}
					break;
				}
				std::vector<Protocol::Roll> fresh;
				std::vector<Protocol::Roll> answers;
				std::size_t                 others = 0;  // of the answers, those that tell it of another
				Protocol::NpcDeaths         stand{ .full = true };
				const auto                  day = sessionDays.Of(a_peer.playerId, msg->day);
				for (const auto& roll : msg->rolls) {
					// A next life ends a death only once it is as old as the engine's wait (DeathAge.h). A younger one stands: nobody hears
					// of that life, and the game that rolled it hears which one the session has, and that it is dead.
					if (const auto* was = rolls.Of(roll.ref); was && (was->flags & Protocol::kRollDead) != 0 && roll.life == was->life + 1 &&
						!fates.MayEnd({ roll.ref, 0 }, roll.life, day, roll.wait)) {
						answers.push_back(*was);
						if (const auto death = fates.DeathOf({ roll.ref, 0 }, day)) {
							stand.deaths.push_back(*death);
						}
						continue;
					}
					switch (rolls.Take(roll, hostId != 0 && a_peer.playerId == hostId, now)) {
					case RollBook::Taken::kReplaced:
						answers.push_back(*rolls.Of(roll.ref));  // its sender may have heard the one it replaces, and holds that
						[[fallthrough]];
					case RollBook::Taken::kNew:
						fresh.push_back(*rolls.Of(roll.ref));
						break;
					case RollBook::Taken::kStands:
						++others;
						answers.push_back(*rolls.Of(roll.ref));
						break;
					case RollBook::Taken::kSame:
						break;
					case RollBook::Taken::kRefused:
						if (rolls.Size() >= RollBook::MAX_ROLLS && !rollsFullSaid) {
							rollsFullSaid = true;
							log("server: the book of levelled NPCs is full; the rest are each game's own (said once)");
						}
						break;
					}
				}
				for (const auto& packet : Protocol::RollBatches(fresh, MT::kSessionRolls)) {
					broadcast(packet, true, &a_key);
				}
				nextLives(a_peer.playerId, fresh, now);
				if (others != 0) {
					log(std::format("server: {} levelled NPC(s) of player {} rolled otherwise than the session has them: told", others, a_peer.playerId));
				}
				for (const auto& packet : Protocol::RollBatches(answers, MT::kSessionRolls)) {
					send(a_key, packet, true);
				}
				if (!stand.deaths.empty()) {
					log(std::format("server: {} levelled NPC(s) came back with their cell in player {}'s game, and died too lately in the session: they stay dead", stand.deaths.size(), a_peer.playerId));
					send(a_key, Protocol::Encode(stand), true);
				}
			}
			break;
		case MT::kPlayerActions:
			// To the others, the sender named, each event within the sender's budget.
			if (auto msg = Protocol::DecodePlayerActions(a_data)) {
				const auto now = timeNow();
				const auto before = msg->actions.size();
				std::erase_if(msg->actions, [&](const Protocol::PlayerAction&) { return !a_peer.actionBudget.Take(now); });
				if (msg->actions.size() < before && !a_peer.toldActionsDropped) {
					a_peer.toldActionsDropped = true;
					log(std::format("server: player {} sends graph events faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
				}
				if (!msg->actions.empty()) {
					broadcast(Protocol::Encode(Protocol::RemoteActions{ a_peer.playerId, std::move(msg->actions) }), true, &a_key);
				}
			}
			break;
		case MT::kRides:
			// A player's own ride and the rides of the NPCs its game runs (RideBook.h), each change once, the sender named;
			// past its budget a change is owed (the loop below passes it on).
			if (const auto msg = Protocol::DecodeRides(a_data)) {
				const auto                  now = timeNow();
				std::vector<Protocol::Ride> pass;
				for (auto& ride : rides.Take(a_peer.playerId, msg->rides, [&](const Protocol::NpcKey& a_npc) { return npcs.Runs(a_peer.playerId, a_npc); })) {
					if (!rides.Owes(a_peer.playerId) && a_peer.rideBudget.Take(now)) {
						pass.push_back(ride);
					} else {
						rides.Owe(a_peer.playerId, ride);
					}
				}
				if (!pass.empty()) {
					sendRides(nullptr, &a_key, std::move(pass), false, a_peer.playerId);
				}
				// An owner who was on it before a friend's asking came has it.
				for (const auto& ride : msg->rides) {
					if (ride.on && ride.player == a_peer.playerId && ride.mount.spawner == a_peer.playerId && horses.Recall({ a_peer.playerId, ride.mount.id })) {
						tellHorses();
					}
				}
			}
			break;
		case MT::kSits:
			// Who is in what furniture: a player's own and the NPCs' its game runs (SitBook.h), as the rides above.
			if (const auto msg = Protocol::DecodeSits(a_data)) {
				const auto                 now = timeNow();
				std::vector<Protocol::Sit> pass;
				for (auto& sit : sits.Take(a_peer.playerId, msg->sits, [&](const Protocol::NpcKey& a_npc) { return npcs.Runs(a_peer.playerId, a_npc); })) {
					if (!sits.Owes(a_peer.playerId) && a_peer.sitBudget.Take(now)) {
						pass.push_back(sit);
					} else {
						sits.Owe(a_peer.playerId, sit);
					}
				}
				if (!pass.empty()) {
					sendSits(nullptr, &a_key, std::move(pass), false, a_peer.playerId);
				}
			}
			break;
		case MT::kObjectHolds:
			// What a player holds: passed on with the holder named, unless another player holds it (that game alone hears
			// the holder's last hold, reliably, so it lets go); past the budget dropped (the next hold says it).
			if (const auto msg = Protocol::DecodeObjectHolds(a_data)) {
				const auto                       now = timeNow();
				std::vector<Protocol::ObjectHold> pass;
				for (const auto& hold : msg->holds) {
					if (!a_peer.objectHoldBudget.Take(now)) {
						continue;
					}
					const auto answer = objects.Hold(a_peer.playerId, hold, now);
					if (answer.Passes()) {
						pass.push_back(hold);
					} else if (answer.hold) {
						send(a_key, Protocol::Encode(Protocol::ObjectHolds{ .sender = answer.holder, .holds = { *answer.hold } }), true);
					}
				}
				if (!pass.empty()) {
					broadcast(Protocol::Encode(Protocol::ObjectHolds{ .sender = a_peer.playerId, .holds = std::move(pass) }), false, &a_key);
				}
			}
			break;
		case MT::kObjectRests:
			// Let-gos, rests and pickups of a player's game: judged and passed on within the budget, the rest owed.
			if (const auto msg = Protocol::DecodeObjectRests(a_data); msg && !msg->full) {
				const auto                        now = timeNow();
				std::vector<Protocol::ObjectRest> due;
				for (const auto& rest : msg->rests) {
					if (!objects.Owes(a_peer.playerId) && a_peer.objectRestBudget.Take(now)) {
						due.push_back(rest);
					} else {
						objects.Owe(a_peer.playerId, rest);
					}
				}
				judgeObjectRests(a_key, a_peer, due, now);
			}
			break;
		case MT::kAskObjectRests:
			// After a load: every kept place again, the whole list (a game forgets the places it was waiting to put).
			if (Protocol::DecodeAskObjectRests(a_data)) {
				auto& owed = a_peer.againOwed[static_cast<std::size_t>(Again::kRests)];
				owed = true;  // until it is answered: here, or from the loop
				sendObjectRests(&a_key, nullptr, objects.All(), true);
				sendBodies(a_key, deadBodies(), true);
				owed = false;
			}
			break;
		case MT::kBodies:
			// A body's fall and rest, only from its NPC's runner (or anyone's while nobody runs it) and while the session has
			// it dead: to the others with the sender named, a rest kept for joiners.
			if (auto msg = Protocol::DecodeBodies(a_data); msg && !msg->full) {
				const auto                  now = timeNow();
				std::vector<Protocol::Body> due;
				for (const auto& body : msg->bodies) {
					if (!bodies.Owes(a_peer.playerId) && a_peer.bodyBudget.Take(now)) {
						due.push_back(body);
					} else {
						bodies.Owe(a_peer.playerId, body);
					}
				}
				judgeBodies(a_key, a_peer, std::move(due), now);
			}
			break;
		case MT::kShots:
			// To the others, the sender named: a player's own shots and those of the NPCs its game runs, each within the
			// sender's budget (past it dropped, said once).
			if (auto msg = Protocol::DecodeShots(a_data)) {
				const auto now = timeNow();
				std::erase_if(msg->shots, [&](const Protocol::Shot& a_shot) {
					return a_shot.player != 0 ? a_shot.player != a_peer.playerId : !npcs.Runs(a_peer.playerId, a_shot.npc);
				});
				const auto believed = msg->shots.size();
				std::erase_if(msg->shots, [&](const Protocol::Shot&) { return !a_peer.shotBudget.Take(now); });
				if (msg->shots.size() < believed && !a_peer.toldShotsDropped) {
					a_peer.toldShotsDropped = true;
					log(std::format("server: player {} sends shots faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
				}
				if (!msg->shots.empty()) {
					msg->sender = a_peer.playerId;
					broadcast(Protocol::Encode(*msg), true, &a_key);
				}
			}
			break;
		case MT::kNpcEffects:
			// Each effect to its NPC's runner alone, by the server's own book, the caster named: one on an NPC nobody runs, or
			// whose runner is gone, goes nowhere. One on an NPC the caster's own game runs by now (the hand-over crossed it on
			// its way) goes back to that game, which held it back from its copy. Each within the caster's budget (past it
			// dropped, said once).
			if (const auto msg = Protocol::DecodeNpcEffects(a_data)) {
				const auto                                     now = timeNow();
				std::map<std::uint32_t, Protocol::NpcEffects> toRunners;
				bool                                           dropped = false;
				for (const auto& effect : msg->effects) {
					const auto runner = npcs.Owner(effect.key);
					if (runner == 0 || !peerOf(runner)) {
						continue;
					}
					if (!a_peer.effectBudget.Take(now)) {
						dropped = true;
						continue;
					}
					minds.Cast(a_peer.playerId, effect.key);
					auto& out = toRunners[runner];
					out.caster = a_peer.playerId;
					out.effects.push_back(effect);
				}
				if (dropped && !a_peer.toldEffectsDropped) {
					a_peer.toldEffectsDropped = true;
					log(std::format("server: player {} sends magic effects on NPCs faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
				}
				for (const auto& [runner, effects] : toRunners) {
					if (const auto to = peerOf(runner)) {
						send(*to, Protocol::Encode(effects), true);
					}
				}
			}
			break;
		case MT::kMadeEffects:
			// As kNpcEffects, within the same budget.
			if (const auto msg = Protocol::DecodeMadeEffects(a_data)) {
				const auto                                     now = timeNow();
				std::map<std::uint32_t, Protocol::MadeEffects> toRunners;
				for (const auto& effect : msg->effects) {
					const auto runner = npcs.Owner(effect.key);
					if (runner == 0 || !peerOf(runner) || !a_peer.effectBudget.Take(now)) {
						continue;
					}
					minds.Cast(a_peer.playerId, effect.key);
					auto& out = toRunners[runner];
					out.caster = a_peer.playerId;
					out.effects.push_back(effect);
				}
				for (const auto& [runner, effects] : toRunners) {
					if (const auto to = peerOf(runner)) {
						send(*to, Protocol::Encode(effects), true);
					}
				}
			}
			break;
		case MT::kNpcUp:
			// A dead NPC a player's spell has up again (common/NpcUps.h), from its caster's game: that game runs it from then, and
			// everyone hears it, its health and its fall. The first to say it has it; whoever else raised the same body hears so.
			if (auto msg = Protocol::DecodeNpcUp(a_data)) {
				using What = Protocol::UpWhat;
				if (msg->what == What::kReads) {
					if (!std::exchange(a_peer.readsUps, true)) {
						send(a_key, Protocol::Encode(Protocol::NpcUp{}), true);
						for (const auto& up : ups.All()) {
							send(a_key, Protocol::Encode(up), true);
						}
					}
					break;
				}
				msg->player = a_peer.playerId;
				if (msg->what == What::kDown) {
					if (ups.Down(a_peer.playerId, msg->key)) {
						broadcast(Protocol::Encode(*msg), true, &a_key);
						log(std::format("server: the raised body {:08X} of player {} is down", msg->key.id, a_peer.playerId));
						// Dead in that player's world alone: whoever has it alive may run it again.
						if (!fates.IsDead(msg->key) && npcs.Runs(a_peer.playerId, msg->key)) {
							(void)npcs.Claim(a_peer.playerId, Protocol::NpcClaim{ msg->key, Protocol::ClaimWhy::kRelease }, timeNow());
							npcGear.erase(msg->key);
							broadcast(Protocol::Encode(Protocol::NpcOwners{ .owners = { { msg->key, 0 } } }), true, nullptr);
						}
					}
					break;
				}
				const auto now = timeNow();
				if (msg->what != What::kUp || !a_peer.upBudget.Take(now)) {
					break;
				}
				const auto was = npcs.Owner(msg->key);
				if (npcsChanged.contains(msg->key)) {
					break;
				}
				msg->life = msg->key.IsSpawn() ? 0 : msg->life;
				if (msg->life < lifeOf(msg->key)) {
					// The body of a life that is over, whatever became of the next one: up in its caster's world alone.
					send(a_key, Protocol::Encode(Protocol::NpcUp{ .player = was, .key = msg->key, .what = What::kLives }), true);
					break;
				}
				msg->life = lifeOf(msg->key);
				switch (ups.Up(a_peer.playerId, *msg, was, fates.IsDead(msg->key))) {
				case NpcUps::Took::kUp:
					if (was != a_peer.playerId) {
						if (!npcs.Give(a_peer.playerId, msg->key, now)) {
							(void)ups.Down(a_peer.playerId, msg->key);
							break;
						}
						npcGear.erase(msg->key);  // the new runner reports its own
						rides.Granted(msg->key, now);
						sits.Granted(msg->key, now);
						broadcast(Protocol::Encode(Protocol::NpcOwners{ .owners = { { msg->key, a_peer.playerId } } }), true, nullptr);
					}
					log(std::format("server: the body {:08X} is up again by a spell of player {}, whose game runs it", msg->key.id, a_peer.playerId));
					broadcast(Protocol::Encode(*msg), true, &a_key);
					break;
				case NpcUps::Took::kHealth:
					broadcast(Protocol::Encode(*msg), true, &a_key);
					break;
				case NpcUps::Took::kTaken:
					send(a_key, Protocol::Encode(Protocol::NpcUp{ .player = ups.Whose(msg->key), .key = msg->key, .what = What::kTaken }), true);
					log(std::format("server: player {} raised the body {:08X} too, which player {} has up", a_peer.playerId, msg->key.id, ups.Whose(msg->key)));
					break;
				case NpcUps::Took::kLives:
					send(a_key, Protocol::Encode(Protocol::NpcUp{ .player = was, .key = msg->key, .what = What::kLives }), true);
					break;
				case NpcUps::Took::kRefused:
					break;
				}
			}
			break;
		case MT::kNpcChanged:
			// From its runner, of an NPC every game has (a spawn that goes is its runner's to say gone), to the others.
			if (auto msg = Protocol::DecodeNpcChanged(a_data); msg && !msg->key.IsSpawn() && npcs.Runs(a_peer.playerId, msg->key)) {
				if (msg->changed ? npcsChanged.size() >= Protocol::MAX_CHANGED || !npcsChanged.insert(msg->key).second : npcsChanged.erase(msg->key) == 0) {
					break;
				}
				msg->runner = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kScene:
			// A scene of a shared quest a game plays: the first to say so leads it and is given its cast to run; the others hear
			// how far that one is (common/SceneBook.h).
			if (const auto msg = Protocol::DecodeScene(a_data); msg && a_peer.sceneBudget.Take(timeNow())) {
				using What = Protocol::SceneWhat;
				const auto now = timeNow();
				const auto player = a_peer.playerId;
				if (msg->what == What::kOver || msg->what == What::kLost) {  // played to its end, or cut off before it
					if (scenes.End(player, msg->scene)) {
						broadcast(Protocol::Encode(Protocol::Scene{ .player = player, .scene = msg->scene, .quest = msg->quest, .what = msg->what }), true, &a_key);
					}
					break;
				}
				if (msg->what != What::kPlays || msg->quest == 0) {
					break;
				}
				const auto before = scenes.Leader(msg->scene) == player ? std::optional{ scenes.At(msg->scene) } : std::nullopt;
				const auto free = [&](const Protocol::NpcKey& a_npc) {
					const auto owner = npcs.Owner(a_npc);
					if (fates.IsDead(a_npc) || (a_npc.IsSpawn() ? a_npc.spawner != player : FormIds::IsRuntime(a_npc.id))) {
						return false;
					}
					if (owner == player) {
						return true;
					}
					const auto follows = a_npc.IsSpawn() ? 0 : followers.Owner(a_npc.id);
					return (follows == 0 || follows == player) && !npcsChanged.contains(a_npc) && !ups.Has(a_npc) && !npcs.InPair(a_npc, now);
				};
				const auto together = [&](std::uint32_t a_leader) {
					using Word = SideRules::SideBook::Word;
					return sides.Judge(player, msg->quest) == Word::kTaken && sides.Judge(a_leader, msg->quest) == Word::kTaken;
				};
				const SceneBook::Place at{ msg->round, msg->phase };
				const auto             said = scenes.Say(player, msg->scene, at, msg->cast, free, together, now, msg->quest);
				Protocol::Scene        answer{ .player = said.leader, .scene = msg->scene, .quest = msg->quest, .what = What::kRefused };
				if (said.answer == SceneBook::Answer::kLeads) {
					Protocol::NpcOwners changes;
					Unsaid              unsaid;
					for (const auto& npc : said.given) {
						if (const auto was = npcs.Owner(npc); was != player && npcs.Give(player, npc, now)) {
							handOver(player, npc, was, now, changes, unsaid);
						}
					}
					if (!before) {
						log(std::format("server: player {} leads the scene {:08X} with {} of its cast", player, msg->scene, said.given.size()));
					}
					if (!changes.owners.empty()) {
						broadcast(Protocol::Encode(changes), true, nullptr);
					}
					sendUnsaid(a_key, player, unsaid);
				}
				const auto leaderAt = scenes.At(msg->scene);
				answer.round = static_cast<std::uint16_t>(leaderAt.round);
				answer.phase = static_cast<std::uint16_t>(leaderAt.phase);
				if (said.answer == SceneBook::Answer::kLeads) {
					if (before != at) {
						answer.what = What::kFollows;
						const auto packet = Protocol::Encode(answer);
						for (const auto& [key, peer] : peers) {
							if (peer.joined && !peer.apart && key != a_key && sides.Judge(peer.playerId, msg->quest) == SideRules::SideBook::Word::kTaken) {
								send(key, packet, true);
							}
						}
					}
					answer.what = What::kLeads;
					answer.cast = said.given;
				} else if (said.answer == SceneBook::Answer::kFollows) {
					answer.what = What::kFollows;
				} else if (said.answer == SceneBook::Answer::kWaits) {
					answer.what = What::kWaits;
				}
				send(a_key, Protocol::Encode(answer), true);
			}
			break;
		case MT::kNpcGuard:
			// A script in a game took an NPC's protection off, or put it on (common/GuardBook.h). Not one said before its game heard
			// of the host's new world: it was of the last one, as its quest reports.
			if (auto msg = Protocol::DecodeNpcGuard(a_data); msg && !msg->key.IsSpawn() && !FormIds::IsRuntime(msg->key.id) && a_peer.questResetsOwed == 0 && a_peer.guardBudget.Take(timeNow())) {
				// How it stands in the host's world, whoever runs it: said after a load, of a word the reset ended.
				const bool stands = hostId != 0 && a_peer.playerId == hostId && msg->player == hostId;
				const auto took = guards.Say(a_peer.playerId, *msg, stands || npcs.Runs(a_peer.playerId, msg->key));
				if (took == GuardBook::Took::kNews) {
					msg->player = a_peer.playerId;
					broadcast(Protocol::Encode(*msg), true, &a_key);
				} else if (took == GuardBook::Took::kRefused) {
					send(a_key, Protocol::Encode(Protocol::NpcGuard{ .key = msg->key, .guard = msg->guard, .on = false }), true);
				}
			}
			break;
		case MT::kNpcMinds:
			// Each NPC's, from its runner or the game that ran it until a moment ago (MindBook::Book::Said), to the others, the
			// sender named; kept for the next runner and for joiners.
			if (auto msg = Protocol::DecodeNpcMinds(a_data)) {
				const auto                     now = timeNow();
				std::vector<Protocol::NpcMind> said;
				std::vector<Protocol::NpcMind> last;
				bool                           dropped = false;
				for (auto& npc : msg->npcs) {
					const auto runner = npcs.Owner(npc.key);
					const bool lately = fates.RanLately(npc.key, a_peer.playerId, now);
					if (fates.IsDead(npc.key) || (runner != a_peer.playerId && !lately)) {
						continue;
					}
					if (!a_peer.mindBudget.Take(now)) {
						dropped = true;
						continue;
					}
					minds.CheckCasters(a_peer.playerId, npc);
					npc.leftOut = false;  // the reader's own to say (FormTranslate)
					const auto taken = minds.Said(a_peer.playerId, runner, lately, npc, now);
					if (taken != MindBook::Taken::kRefused) {
						(taken == MindBook::Taken::kSaid ? said : last).push_back(std::move(npc));
					}
				}
				if (dropped && !a_peer.toldMindsDropped) {
					a_peer.toldMindsDropped = true;
					log(std::format("server: player {} says what is on NPCs' minds faster than it is passed on: the rest is dropped (said once)", a_peer.playerId));
				}
				for (const bool isLast : { false, true }) {
					for (const auto& packet : Protocol::MindMessages(isLast ? last : said, a_peer.playerId, isLast)) {
						broadcast(packet, true, &a_key);
					}
				}
			}
			break;
		case MT::kDragonAttacks:
			// By the server's book: one that stands goes to the others, the player named; the game of one that began where
			// another player's is on is told to end it.
			if (const auto msg = Protocol::DecodeDragonAttacks(a_data); msg && a_peer.dragonBudget.Take(timeNow())) {
				Protocol::DragonAttacks passed;
				for (auto attack : msg->attacks) {
					attack.player = a_peer.playerId;
					std::uint32_t by = 0;
					if (attack.over) {
						dragons.Ended(a_peer.playerId, attack);  // forgotten already when its dragon died: said all the same
						passed.attacks.push_back(attack);
						continue;
					}
					switch (dragons.Began(a_peer.playerId, attack, by)) {
					case DragonBook::Verdict::kStands:
						passed.attacks.push_back(attack);
						break;
					case DragonBook::Verdict::kStandDown:
						log(std::format("server: player {}'s dragon attack began where player {}'s is on: it is told to end its own", a_peer.playerId, by));
						send(a_key, Protocol::Encode(Protocol::DragonStandDown{ .by = by, .quest = attack.quest, .key = attack.key }), true);
						break;
					case DragonBook::Verdict::kRefused:
					case DragonBook::Verdict::kKnown:
						break;
					}
				}
				if (!passed.attacks.empty()) {
					broadcast(Protocol::Encode(passed), true, &a_key);
				}
			}
			break;
		case MT::kDragonWait:
			if (auto msg = Protocol::DecodeDragonWait(a_data); msg && a_peer.dragonBudget.Take(timeNow())) {
				msg->player = a_peer.playerId;
				dragonWait.Said(*msg);
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kDragonsUp:
			// Each from its runner alone, by the server's own book; that its mound raises one, from any game it does so in.
			if (auto msg = Protocol::DecodeDragonsUp(a_data); msg && a_peer.dragonBudget.Take(timeNow())) {
				msg->runner = a_peer.playerId;
				std::erase_if(msg->dragons, [&](auto& a_up) {
					const bool theirs = npcs.Owner(a_up.key) == a_peer.playerId;
					const bool raised = std::exchange(a_up.raised, a_up.raised && !theirs);
					return (!theirs && !raised) || fates.IsDead(a_up.key);
				});
				if (!msg->dragons.empty()) {
					broadcast(Protocol::Encode(*msg), true, &a_key);
				}
			}
			break;
		case MT::kLooks:
			// To the others, the sender named: on its own player, or on any NPC somebody runs (its player's spell took hold on
			// its copy there). It only shows, so it goes unreliably.
			if (auto msg = Protocol::DecodeLooks(a_data)) {
				const auto now = timeNow();
				std::erase_if(msg->looks, [&](const Protocol::Look& a_look) {
					const bool holds = a_look.player != 0 ? a_look.player == a_peer.playerId : npcs.Owner(a_look.key) != 0;
					return !holds || !a_peer.lookBudget.Take(now);
				});
				if (!msg->looks.empty()) {
					msg->sender = a_peer.playerId;
					broadcast(Protocol::Encode(*msg), false, &a_key);
				}
			}
			break;
		case MT::kHover:
			// To the others: the sender's own player, or an NPC its game runs.
			if (auto msg = Protocol::DecodeHover(a_data); msg && a_peer.beastBudget.Take(timeNow())) {
				if (msg->key.id == 0) {
					msg->player = a_peer.playerId;
					a_peer.hovers = msg->hovers;
				} else if (!npcs.Runs(a_peer.playerId, msg->key)) {
					break;
				} else if (!msg->hovers) {
					npcHovers.erase(msg->key);
				} else if (npcHovers.size() < MAX_NPC_FORMS) {
					npcHovers.insert(msg->key);
				}
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kNpcRace:
			// To the others, from the game that runs the NPC. The last word is the session's; the same again goes nowhere.
			// One that does not run it is answered with the word there is: it has taken its own for the session's.
			if (auto msg = Protocol::DecodeNpcRace(a_data); msg && a_peer.beastBudget.Take(timeNow())) {
				const auto known = npcRaces.find(msg->key);
				if (!npcs.Runs(a_peer.playerId, msg->key)) {
					// No player named: the word may be their own from before, which they would take for an echo.
					send(a_key, Protocol::Encode(Protocol::NpcRace{ .key = msg->key, .race = known != npcRaces.end() ? known->second.race : 0 }), true);
					break;
				}
				if ((known != npcRaces.end() ? known->second.race : 0) == msg->race || (known == npcRaces.end() && npcRaces.size() >= MAX_NPC_FORMS)) {
					break;
				}
				if (msg->race == 0) {
					npcRaces.erase(known);
				} else {
					npcRaces[msg->key] = { msg->race, a_peer.playerId };
				}
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kAllies:
			// To the others, the player named: those its game runs, all of them each time, none too (none follows it now).
			if (auto msg = Protocol::DecodeAllies(a_data); msg && a_peer.allyBudget.Take(timeNow())) {
				std::erase_if(msg->npcs, [&](const Protocol::NpcKey& a_npc) { return !npcs.Runs(a_peer.playerId, a_npc); });
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kFollowers:
			// Each game says all of its player's; everyone hears whose each is when that changed (the sayer too: its answer).
			if (const auto msg = Protocol::DecodeFollowers(a_data); msg && a_peer.followerBudget.Take(timeNow()) && followers.Say(a_peer.playerId, msg->ids)) {
				broadcast(Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true, nullptr);
			}
			break;
		case MT::kHorses:
			if (const auto msg = Protocol::DecodeHorses(a_data)) {
				a_peer.horsesAnew = a_peer.horsesAnew || msg->anew;
				if (!a_peer.horseBudget.Take(timeNow()) || !horses.Say(a_peer.playerId, msg->ids, std::exchange(a_peer.horsesAnew, false), msg->keeps)) {
					break;
				}
				tellHorses();
			}
			break;
		// The book first, then the answer: a borrower who hears yes knows it as theirs. Giving back waits for no budget.
		case MT::kHorseAsk:
			if (const auto msg = Protocol::DecodeHorseAsk(a_data); msg && (msg->GivesBack() || a_peer.horseBudget.Take(timeNow()))) {
				if (msg->GivesBack()) {
					if (horses.Back(a_peer.playerId)) {
						broadcast(Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true, nullptr);
					}
					break;
				}
				if (msg->owner == a_peer.playerId && horses.CallBack({ msg->owner, msg->id }, timeNow() + options.horseCalledWait)) {
					tellHorses();
				}
				const auto all = rides.All();
				const bool ownerOn = std::ranges::any_of(all, [&](const Protocol::Ride& a_ride) {
					return a_ride.player == msg->owner && a_ride.mount == Protocol::NpcKey{ .id = msg->id, .spawner = msg->owner };
				});
				const auto before = horses.Entries();
				const auto word = horses.Ask(a_peer.playerId, { msg->owner, msg->id }, ownerOn, timeNow());
				if (auto now = horses.Entries(); now != before) {
					broadcast(Protocol::Encode(Protocol::HorseOwners{ std::move(now) }), true, nullptr);
				}
				send(a_key, Protocol::Encode(Protocol::HorseAnswer{ msg->owner, msg->id, word }), true);
			}
			break;
		case MT::kPlayerHits:
			// To the victim's game alone, the sender named: only hits by an NPC the sender's game runs (the server's own book) or by
			// the sender itself (a heal: the friend's game takes only what helps), on another player who is here. Each within the sender's budget (past it dropped, said once).
			if (auto msg = Protocol::DecodePlayerHits(a_data); msg && msg->victim != a_peer.playerId && peerOf(msg->victim)) {
				const auto now = timeNow();
				bool       dropped = false;
				std::erase_if(msg->hits, [&](const Protocol::PlayerHit& a_hit) {
					if (!Protocol::FromSender(a_hit) && !npcs.Runs(a_peer.playerId, a_hit.attacker)) {
						return true;
					}
					if (!a_peer.playerHitBudget.Take(now)) {
						dropped = true;
						return true;
					}
					return false;
				});
				if (dropped && !a_peer.toldPlayerHitsDropped) {
					a_peer.toldPlayerHitsDropped = true;
					log(std::format("server: player {} sends its hits and heals on players faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
				}
				if (!msg->hits.empty()) {
					msg->sender = a_peer.playerId;
					if (const auto to = peerOf(msg->victim)) {
						send(*to, Protocol::Encode(*msg), true);
					}
				}
			}
			break;
		case MT::kSkillShare:
			// To the others, the player named, only while the host shares it.
			if (auto msg = Protocol::DecodeSkillShare(a_data); msg && options.rules.shareCombatXp != 0) {
				if (!a_peer.skillShareBudget.Take(timeNow())) {
					if (!std::exchange(a_peer.toldSkillSharesDropped, true)) {
						log(std::format("server: player {} sends shared XP faster than it is passed on: the rest is dropped (said once)", a_peer.playerId));
					}
					break;
				}
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;

		case MT::kHealsRestored:
			// To the healer's game alone, the sender named: another player who is here. No share over the most a heal has. Each
			// heal within the sender's budget (past it dropped, said once). Whether there was such a heal, the healer's game knows.
			if (auto msg = Protocol::DecodeHealsRestored(a_data); msg && msg->healer != a_peer.playerId && peerOf(msg->healer)) {
				const auto now = timeNow();
				const auto dropped = std::erase_if(msg->heals, [&](const Protocol::HealRestored&) { return !a_peer.healsRestoredBudget.Take(now); });
				if (dropped != 0 && !a_peer.toldHealsRestoredDropped) {
					a_peer.toldHealsRestoredDropped = true;
					log(std::format("server: player {} says what heals restored faster than it is passed on: the rest is dropped (said once)", a_peer.playerId));
				}
				for (auto& heal : msg->heals) {
					heal.share = (std::min)(heal.share, Protocol::MAX_HEAL_SHARE);
				}
				if (!msg->heals.empty()) {
					msg->sender = a_peer.playerId;
					if (const auto to = peerOf(msg->healer)) {
						send(*to, Protocol::Encode(*msg), true);
					}
				}
			}
			break;
		case MT::kSlowTimes:
			// To the others, the player named (each game judges whether its player is near enough to share it).
			if (auto msg = Protocol::DecodeSlowTime(a_data); msg && a_peer.slowTimeBudget.Take(timeNow())) {
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kPairs:
			// To the others, the sender named: a pair its own player began, or an NPC its game runs. A player on the other
			// side is the sender's own (an NPC of its game's on its player): in its game every other player is a stand-in no
			// actor fights. Each within the sender's budget (past it dropped, said once).
			if (auto msg = Protocol::DecodePairs(a_data)) {
				const auto now = timeNow();
				const auto ours = [&](const Protocol::PairSide& a_side) {
					return a_side.player != 0 ? a_side.player == a_peer.playerId : npcs.Runs(a_peer.playerId, a_side.npc);
				};
				std::erase_if(msg->pairs, [&](const Protocol::Pair& a_pair) {
					return !ours(a_pair.attacker) || (a_pair.victim.player != 0 && a_pair.victim.player != a_peer.playerId);
				});
				const auto believed = msg->pairs.size();
				std::erase_if(msg->pairs, [&](const Protocol::Pair&) { return !a_peer.pairBudget.Take(now); });
				if (msg->pairs.size() < believed && !a_peer.toldPairsDropped) {
					a_peer.toldPairsDropped = true;
					log(std::format("server: player {} sends paired animations faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
				}
				for (const auto& pair : msg->pairs) {
					for (const auto& side : { pair.attacker, pair.victim }) {
						if (side.player == 0) {
							npcs.Paired(side.npc, now);
						}
					}
				}
				if (!msg->pairs.empty()) {
					msg->sender = a_peer.playerId;
					broadcast(Protocol::Encode(*msg), true, &a_key);
				}
			}
			break;
		case MT::kDowned:
			// Its own player's down, the sender named, to the others; kept while it is on the ground, for a joiner. An up that
			// ends a kept down always goes (a friend's stand-in must not be left kneeling), and one that ends nothing is
			// dropped (the others have it up), so ups are bounded by downs; a down past the budget is dropped (said again).
			if (auto msg = Protocol::DecodeDowned(a_data)) {
				msg->player = a_peer.playerId;
				const bool up = msg->state == static_cast<std::uint8_t>(0);
				if (msg->state != 1) {
					groupDown.Up(a_peer.playerId);  // whatever becomes of the word below
				}
				if (up && !a_peer.downed) {
					break;
				}
				if (!up && !a_peer.downBudget.Take(timeNow())) {
					if (!a_peer.toldDownsDropped) {
						a_peer.toldDownsDropped = true;
						log(std::format("server: player {} says its down faster than it is passed on: the rest are dropped (said once)", a_peer.playerId));
					}
					break;
				}
				const bool was = a_peer.downed.has_value();
				a_peer.downed = up ? std::nullopt : std::optional{ *msg };
				a_peer.downedAt = timeNow();
				if (was != a_peer.downed.has_value()) {
					log(std::format("server: player {} is {}", a_peer.playerId, up ? "up again" : msg->state == 1 ? "down, waiting for help" : "down, getting up"));
				}
				rests.Down(a_peer.playerId, !up, timeNow());
				broadcast(Protocol::Encode(*msg), true, &a_key);
				if (!up) {
					tellDuels(duels.Down(a_peer.playerId));
				}
			}
			break;
		case MT::kGroupDown:
			// Where a downed player lies and the safe spot their game knows: for the book, which counts it while they wait for
			// help. With no budget: it is one entry written over and passed on to nobody, and one dropped would be the newest,
			// the one that counts (several may come at once after a stall).
			if (const auto msg = Protocol::DecodeGroupDown(a_data); msg && msg->kind == Protocol::GroupDown::kOffer) {
				groupDown.Offer(a_peer.playerId, *msg);
			}
			break;
		case MT::kHelpUp:
			// A help, to the downed player alone, the helper named. Never one's own; never to a player not waiting for help
			// by the server's book (one getting up, up, or gone); within the helper's budget.
			if (const auto msg = Protocol::DecodeHelpUp(a_data)) {
				const auto to = msg->player != a_peer.playerId ? peerOf(msg->player) : std::nullopt;
				const auto target = to ? peers.find(*to) : peers.end();
				const bool waits = target != peers.end() && target->second.downed && target->second.downed->state == 1;
				if (!waits || !a_peer.helpBudget.Take(timeNow())) {
					log(std::format("server: player {}'s help for player {} dropped ({})", a_peer.playerId, msg->player,
						msg->player == a_peer.playerId ? "itself" : !to ? "no such player" : !waits ? "not waiting for help" : "too many"));
					break;
				}
				log(std::format("server: player {} helps player {} up", a_peer.playerId, msg->player));
				send(*to, Protocol::Encode(Protocol::HelpUp{ a_peer.playerId }), true);
			}
			break;
		case MT::kKnocks:
			// A down or an up to the others, the sender named: its own player's, or an NPC its game runs. An ask to the NPC's
			// runner alone: a knock the sender's game gave a copy of an NPC another game runs; an ask-up too (the paralysis
			// it asked is over there). Downs and asks within the sender's budget (past it dropped, said once); an up or an
			// ask-up never dropped (an actor is held down until it comes).
			if (auto msg = Protocol::DecodeKnocks(a_data)) {
				const auto                                now = timeNow();
				Protocol::Knocks                          others;
				std::map<std::uint32_t, Protocol::Knocks> asks;
				std::size_t                               over = 0;
				for (const auto& knock : msg->knocks) {
					const bool ask = Protocol::KnockToRunner(knock.phase);
					const auto runner = knock.actor.player != 0 ? 0u : npcs.Owner(knock.actor.npc);
					if (ask) {
						if (runner == 0 || runner == a_peer.playerId || !peerOf(runner)) {
							continue;
						}
					} else if (knock.actor.player != 0 ? knock.actor.player != a_peer.playerId : runner != a_peer.playerId) {
						continue;
					}
					if (knock.phase != Protocol::KnockPhase::kUp && knock.phase != Protocol::KnockPhase::kAskUp && !a_peer.knockBudget.Take(now)) {
						++over;
						continue;
					}
					(ask ? asks[runner] : others).knocks.push_back(knock);
				}
				if (over != 0 && !a_peer.toldKnocksDropped) {
					a_peer.toldKnocksDropped = true;
					log(std::format("server: player {} sends knockdowns faster than they are passed on: the rest are dropped (said once)", a_peer.playerId));
				}
				if (!others.knocks.empty()) {
					others.sender = a_peer.playerId;
					broadcast(Protocol::Encode(others), true, &a_key);
				}
				for (auto& [runner, knocks] : asks) {
					if (const auto to = peerOf(runner)) {
						knocks.sender = a_peer.playerId;
						send(*to, Protocol::Encode(knocks), true);
					}
				}
			}
			break;
		case MT::kCrimeNews:
			// A player's bounty or jail, to the others for a notice, whose it is named by the server. Never kept: it is news,
			// and the bounty itself is in that player's own game alone.
			if (auto msg = Protocol::DecodeCrimeNews(a_data)) {
				if (!a_peer.crimeBudget.Take(timeNow())) {
					break;
				}
				msg->player = a_peer.playerId;
				broadcast(Protocol::Encode(*msg, MT::kRemoteCrimeNews), true, &a_key);
			}
			break;
		case MT::kWeatherAsk:
			// A friend's weather magic goes to the clock owner alone, whose game sets it (its sky is the session's). The
			// owner's own magic is its own weather, said by its clock: an ask from it is dropped (logged once).
			if (auto ask = Protocol::DecodeWeatherAsk(a_data)) {
				const auto owner = clockOwner();
				if (owner == 0 || a_peer.playerId == owner) {
					if (!std::exchange(a_peer.toldOwnAsk, true)) {
						log(owner == 0 ? std::format("server: player {} asked for a weather with no clock owner in the session: dropped", a_peer.playerId)
						                : std::format("server: player {} asked for a weather while keeping the session's clock itself: dropped", a_peer.playerId));
					}
					break;
				}
				if (!ask->release && !a_peer.weatherAskBudget.Take(timeNow())) {
					break;  // past the budget: a later ask (or the release) says the rest
				}
				ask->playerId = a_peer.playerId;
				for (const auto& [key, peer] : peers) {
					if (peer.joined && peer.playerId == owner) {
						send(key, Protocol::Encode(*ask, MT::kRemoteWeatherAsk), true);
						break;
					}
				}
			}
			break;
		case MT::kRestAsk:
		case MT::kRestAnswer:
		case MT::kRestSelf:
		case MT::kRestDo:
			// Sleep and wait together: into the book, as this connection's player whatever the message holds; what comes of it
			// goes out from the loop (sendRests).
			{
				const auto now = timeNow();
				if (!a_peer.restBudget.Take(now)) {
					if (a_peer.restsDropped++ == 0) {
						log(std::format("server: player {} speaks of rests faster than the server takes it; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				if (*type == MT::kRestAsk) {
					if (const auto msg = Protocol::DecodeRestAsk(a_data)) {
						rests.Ask(a_peer.playerId, msg->hours, now);
					}
				} else if (*type == MT::kRestAnswer) {
					if (const auto msg = Protocol::DecodeRestAnswer(a_data)) {
						rests.Answer(a_peer.playerId, msg->ask, msg->word, now);
					}
				} else if (*type == MT::kRestSelf) {
					if (const auto msg = Protocol::DecodeRestSelf(a_data)) {
						rests.Self(a_peer.playerId, msg->block, now);
					}
				} else if (const auto msg = Protocol::DecodeRestDo(a_data)) {
					switch (msg->what) {
					case Protocol::RestDo::kBegun:
						rests.Begun(a_peer.playerId, msg->ask, now);
						break;
					case Protocol::RestDo::kDone:
						rests.Done(a_peer.playerId, msg->ask, msg->hours, now);
						break;
					default:
						rests.Passed(a_peer.playerId, msg->ask);
						break;
					}
				}
			}
			break;
		case MT::kTalk:
			// One talker for each NPC (common/TalkBook.h): every "on" is answered to the asker alone with who talks with it
			// (themselves: theirs; another player: busy, and their game ends its own talk). Past the budget it is dropped,
			// unanswered: the game says it again in a few seconds, and talks on meanwhile.
			if (const auto talk = Protocol::DecodeTalk(a_data)) {
				const auto now = timeNow();
				if (!a_peer.talkBudget.Take(now)) {
					if (a_peer.talksDropped++ == 0) {
						log(std::format("server: player {} says who it talks with faster than the server takes it; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				if (!talk->on) {
					(void)talks.Release(a_peer.playerId, talk->ref);
					break;
				}
				const auto claimed = talks.Claim(a_peer.playerId, talk->ref, now);
				if (!claimed.granted) {
					log(std::format("server: player {} would talk with {:08X}, which player {} talks with: told it is busy", a_peer.playerId, talk->ref, claimed.holder));
				}
				send(a_key, Protocol::Encode(Protocol::TalkAnswer{ talk->ref, claimed.holder }), true);
			}
			break;
		case MT::kChat:
			// Never kept (a joiner hears what is said after it joined), and never in the log, not even its length. It goes to
			// its sender too: all games have the lines in one order, and the sender sees that theirs was passed on.
			if (const auto said = Protocol::DecodeChatSay(a_data)) {
				const auto now = timeNow();
				const bool room = a_peer.chatBudget.Take(now);  // a line that breaks the rules costs as much
				if (room && ChatText::Passes(said->text)) {
					broadcast(Protocol::Encode(Protocol::ChatLine{ a_peer.playerId, said->text }), true, nullptr);
					break;
				}
				if (!room && a_peer.chatsTooFast++ == 0) {
					log(std::format("server: player {} sends chat lines faster than the server passes them on; refused (counted after this)", a_peer.playerId));
				}
				if (room && a_peer.chatsNotAllowed++ == 0) {
					log(std::format("server: player {} sent a chat line that breaks the rules for one; refused (counted after this)", a_peer.playerId));
				}
				if (a_peer.chatRefusalBudget.Take(now)) {
					const auto why = room ? Protocol::ChatRefusal::kNotAllowed : Protocol::ChatRefusal::kTooFast;
					send(a_key, Protocol::Encode(Protocol::ChatRefusal{ said->number, why }), true);
				}
			}
			break;
		case MT::kLine:
			// A line is of the moment: passed on to the others as it comes, never kept (a joiner hears what is said after it
			// joined). An NPC's line only from the player who talks with it; one the session cannot name passes (nobody else
			// can talk with it). Past the budget it is dropped.
			if (auto line = Protocol::DecodeLine(a_data)) {
				const auto now = timeNow();
				if (line->speakerKind == Protocol::Line::kNear) {
					// A line said near the sender's player: only from the NPC's runner (or who talks with it), whom every
					// other game shows a copy of; an NPC the session cannot name has no copy anywhere, and is dropped.
					if (line->speaker == 0 || (!npcs.Runs(a_peer.playerId, Protocol::NpcKey{ line->speaker, 0 }) && !talks.Holds(a_peer.playerId, line->speaker, now))) {
						if (a_peer.nearNotRun++ == 0) {
							log(std::format("server: player {} sent a line said near them by {:08X}, which they do not run (player {} does); not passed on (counted after this)",
								a_peer.playerId, line->speaker, npcs.Owner(Protocol::NpcKey{ line->speaker, 0 })));
						}
						break;
					}
					if (!a_peer.nearBudget.Take(now)) {
						if (a_peer.nearDropped++ == 0) {
							log(std::format("server: player {} sends lines said near them faster than the server passes them on; dropped (counted after this)", a_peer.playerId));
						}
						break;
					}
					line->playerId = a_peer.playerId;
					broadcast(Protocol::Encode(*line, MT::kRemoteLine), true, &a_key);
					break;
				}
				if (line->kind == Protocol::Line::kSay && line->speakerKind == Protocol::Line::kRef && line->speaker != 0 &&
					!talks.Holds(a_peer.playerId, line->speaker, now)) {
					if (a_peer.linesNotTheirs++ == 0) {
						log(std::format("server: player {} sent a line of {:08X}, whom they do not talk with (player {} does); not passed on (counted after this)",
							a_peer.playerId, line->speaker, talks.HolderOf(line->speaker, now)));
					}
					break;
				}
				if (!a_peer.lineBudget.Take(now)) {
					if (a_peer.linesDropped++ == 0) {
						log(std::format("server: player {} sends lines faster than the server passes them on; dropped (counted after this)", a_peer.playerId));
					}
					break;
				}
				line->playerId = a_peer.playerId;
				broadcast(Protocol::Encode(*line, MT::kRemoteLine), true, &a_key);
			}
			break;
		case MT::kRules:
			if (hostId == 0 || a_peer.playerId != hostId) {
				if (!a_peer.toldNoCommand) {
					a_peer.toldNoCommand = true;
					log(std::format("server: player {} is not the host, and sent rules; not taken (said once)", a_peer.playerId));
				}
			} else if (const auto said = Protocol::DecodeRules(a_data); said && *said != rules) {
				rules = *said;
				log(std::format("server: the host's rules: friendly fire {}, duels {}, {} s to be helped up, a new start with everybody down {}, difficulty {}", rules.friendlyFire ? "on" : "off", rules.duels ? "allowed" : "off", rules.downSeconds, rules.groupUp ? "on" : "off",
					rules.difficulty == Protocol::Rules::OWN_DIFFICULTY ? std::string{ "each player's own" } : std::to_string(rules.difficulty)));
				broadcast(Protocol::Encode(rules), true, nullptr);
				if (!rules.duels) {
					tellDuels(duels.Off());
				}
			}
			break;
		case MT::kDuel:
			if (const auto msg = Protocol::DecodeDuelSay(a_data); msg && (msg->word == Protocol::DuelWord::kStop || a_peer.duelBudget.Take(timeNow()))) {
				tellDuels(duels.Say(a_peer.playerId, *msg, timeNow(), [&](std::uint32_t a_player) {
					const auto key = peerOf(a_player);
					return rules.duels && key && !peers.at(*key).apart && !peers.at(*key).downed;
				}));
			}
			break;
		case MT::kBlowDamage:
			// To the others, the player named, and kept for whoever joins later.
			if (auto msg = Protocol::DecodeBlowDamage(a_data); msg && a_peer.blowBudget.Take(timeNow())) {
				msg->player = a_peer.playerId;
				a_peer.blows = *msg;
				broadcast(Protocol::Encode(*msg), true, &a_key);
			}
			break;
		case MT::kHostCommand:
			if (hostId == 0 || a_peer.playerId != hostId) {
				if (!a_peer.toldNoCommand) {
					a_peer.toldNoCommand = true;
					log(std::format("server: player {} is not the host, and asked for what only the host may; nothing done (said once)", a_peer.playerId));
				}
			} else if (const auto command = Protocol::DecodeHostCommand(a_data)) {
				tellHost(a_key, hostCommand(*command));
			}
			break;
		case MT::kJoinRule:
		case MT::kJoinAnswer:
			if (hostId == 0 || a_peer.playerId != hostId) {
				if (!a_peer.toldNoCommand) {
					a_peer.toldNoCommand = true;
					log(std::format("server: player {} is not the host, and spoke for them on who joins; nothing done (said once)", a_peer.playerId));
				}
			} else if (const auto rule = *type == MT::kJoinRule ? Protocol::DecodeJoinRule(a_data) : std::nullopt) {
				joinRule(rule->ask);
			} else if (const auto answer = *type == MT::kJoinAnswer ? Protocol::DecodeJoinAnswer(a_data) : std::nullopt) {
				joinAnswer(a_key, *answer);
			}
			break;
		case MT::kHeartbeat:
			if (const auto beat = Protocol::DecodeHeartbeat(a_data); beat && a_peer.heartbeats.Take(timeNow())) {
				// Unreliable, as the heartbeat itself is sent: a resend would measure the resend, not the connection.
				send(a_key, Protocol::Encode(*beat, MT::kHeartbeatAck), false);
			}
			break;
		default:
			// A message only the server sends, or one this version does not know. Said once for each connection.
			if (!a_peer.toldUnknown) {
				a_peer.toldUnknown = true;
				log(std::format("server: player {} sent message type {}, which the server does not take", a_peer.playerId, static_cast<unsigned>(*type)));
			}
			break;
		}
	};

	// What the books say of a_what, to one game, as one that joins hears it.
	const auto sayAgain = [&](const PeerKey& a_key, const Peer& a_peer, Again a_what) {
		switch (a_what) {
		case Again::kMade:
			sendMade(a_key);
			break;
		case Again::kOwners:
			send(a_key, Protocol::Encode(Protocol::NpcOwners{ .full = true, .owners = npcs.All() }), true);
			break;
		case Again::kDead:
			sendDead(a_key, a_peer);
			break;
		case Again::kLevels:
			send(a_key, Protocol::Encode(Protocol::SessionLevelIs{ sessionLevel, options.npcLevel }), true);
			for (const auto& packet : Protocol::ZoneBatches(zoneLevels.All(), false)) {
				send(a_key, packet, true);
			}
			for (const auto& packet : Protocol::RollBatches(rolls.All(), MT::kSessionRolls)) {
				send(a_key, packet, true);
			}
			break;
		case Again::kRefs:
			sendRefs(a_key);
			break;
		case Again::kTriggers:
			sendTriggers(a_key);
			break;
		case Again::kPickups:
			sendPickups(a_key, a_peer.playerId);
			break;
		case Again::kTraps:
			sendTraps(a_key, a_peer.playerId);
			break;
		case Again::kRests:
			sendObjectRests(&a_key, nullptr, objects.All(), true);
			sendBodies(a_key, deadBodies(), true);
			break;
		case Again::kFollowers:
			send(a_key, Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true);
			break;
		case Again::kHorses:
			send(a_key, Protocol::Encode(Protocol::HorseOwners{ horses.Entries() }), true);
			break;
		case Again::kMarks:
			for (auto& part : mapBook.All()) {
				send(a_key, Protocol::Encode(Protocol::MapMarkers{ 0, std::move(part) }), true);
			}
			break;
		case Again::kRoom:
			send(a_key, Protocol::Encode(room.Room()), true);
			break;
		case Again::kDowns:
			for (const auto& [key, other] : peers) {
				if (other.joined && !other.apart && key != a_key) {
					send(a_key, Protocol::Encode(other.downed.value_or(Protocol::Downed{ .player = other.playerId })), true);
				}
			}
			break;
		case Again::kCount:
			break;
		}
	};
	const auto oweAgain = [&](std::initializer_list<Again> a_what) {
		for (auto& [key, peer] : peers) {
			for (const auto what : a_what) {
				peer.againOwed[static_cast<std::size_t>(what)] = peer.joined && !peer.apart;  // one apart hears it all as it comes back
			}
		}
	};
	// After a message left out that may have changed a book with a game not told (ServerVital::After::kToldAgain): what is told
	// anew, to all of them, from the loop.
	const auto tellAgain = [&](MT a_type) {
		switch (a_type) {
		case MT::kNpcMades:
			oweAgain({ Again::kMade, Again::kOwners });
			break;
		case MT::kNpcClaims:
			oweAgain({ Again::kOwners });
			break;
		case MT::kScene:  // its cast's runners; who leads it goes to the games that ask, and a leader unheard for a while leads no more
			oweAgain({ Again::kOwners });
			break;
		case MT::kNpcUp:
			oweAgain({ Again::kOwners, Again::kDead });
			break;
		case MT::kNpcDeaths:
			oweAgain({ Again::kDead });
			break;
		case MT::kMyLevel:
		case MT::kZoneLevels:
		case MT::kRolls:
			oweAgain({ Again::kLevels });
			break;
		case MT::kRefState:
		case MT::kUseEffects:
		case MT::kPieceChanges:
		case MT::kPuzzles:
			oweAgain({ Again::kRefs });
			break;
		case MT::kActivate:
			oweAgain({ Again::kTriggers });
			break;
		case MT::kPickups:
			oweAgain({ Again::kPickups });
			break;
		case MT::kTraps:
			oweAgain({ Again::kTraps });
			break;
		case MT::kObjectRests:
		case MT::kBodies:
			oweAgain({ Again::kRests });
			break;
		case MT::kFollowers:
			oweAgain({ Again::kFollowers });
			break;
		case MT::kHorses:
		case MT::kHorseAsk:
			oweAgain({ Again::kHorses });
			break;
		case MT::kMapMarkers:
			oweAgain({ Again::kMarks });
			break;
		case MT::kRoomWord:
			oweAgain({ Again::kRoom });
			break;
		case MT::kDowned:
			oweAgain({ Again::kDowns });
			step("duels", Step::kLasting, [&] {  // of one who is down, over all the same
				for (const auto& [key, peer] : peers) {
					if (peer.joined && peer.downed) {
						tellDuels(duels.Down(peer.playerId));
					}
				}
			});
			break;
		default:
			break;
		}
	};

	// What a transport said happened.
	const auto onEvent = [&](const PeerKey& key, TransportEvent& event) {
		switch (event.type) {
		case TransportEvent::Type::kConnect:
			peers[key] = Peer{ .connectedAt = timeNow() };
			break;
		case TransportEvent::Type::kDisconnect:
			if (const auto it = peers.find(key); it != peers.end()) {
				const auto peer = std::move(it->second);
				peers.erase(it);
				if (peer.request != 0) {
					askers.Gone(peer.request, timeNow());
					requestsChanged = true;
				}
				if (peer.joined) {
					left(key, peer, event.goodbye ? "said goodbye" : "disconnected", event.goodbye);
					players = countPlayers();
				}
			}
			break;
		case TransportEvent::Type::kPacket:
			if (const auto it = peers.find(key); it != peers.end()) {
				onPacket(key, it->second, event.data);
			}
			break;
		}
	};
	// The same under its own guard.
	const auto hearEvent = [&](const PeerKey& a_key, TransportEvent& a_event) {
		const auto from = peers.find(a_key);
		const bool in = from != peers.end() && from->second.joined;
		const auto type = a_event.type == TransportEvent::Type::kPacket ? Protocol::PeekType(a_event.data) : std::nullopt;
		try {
			SERVER_PROBE("message", type ? static_cast<int>(*type) : -1);
			onEvent(a_key, a_event);
		} catch (...) {
			const auto why = Why();
			if (!in) {
				shutOut(a_key, why);
			} else if (!type) {
				endSession("a player's leaving", why);  // what they held may still be theirs in the books
			} else if (const auto after = ServerVital::Of(*type); after == ServerVital::After::kEnds) {
				endSession(std::format("message {}", static_cast<unsigned>(*type)), why);
			} else {
				if (skipped.Failed(static_cast<std::uint32_t>(*type)).log) {
					log(std::format("server: message {} failed and is left out: {} (said once for its kind)", static_cast<unsigned>(*type), why));
				}
				if (after == ServerVital::After::kToldAgain) {
					tellAgain(*type);
				}
			}
		}
	};

	auto                        nextBookSizes = timeNow();
	std::vector<TransportEvent> events;
	while (!stopRequested && !over) {
		step("scenes", Step::kLasting, [&] { scenesLost(scenes.Lapsed(timeNow()), nullptr); });
		step("followers", Step::kLasting, [&] {
			if (followers.Lapse(timeNow())) {
				broadcast(Protocol::Encode(Protocol::FollowerOwners{ followers.All() }), true, nullptr);
			}
		});
		step("book sizes", Step::kLeftOut, [&] {
			if (options.bookSizes.count() > 0 && timeNow() >= nextBookSizes) {
				nextBookSizes = timeNow() + options.bookSizes;
				log(std::format("server: books players={} connections={} identities={} refs={} npcs={} gear={} fates={} rides={} talks={} loot={} "
								"drops={} offers={} dropsTaken={} quests={} questEntries={} questRuns={} objects={} moves={} bodies={} pickups={} traps={} altars={} triggers={} map={} made={} rolls={} zones={} sits={}",
					countPlayers(), peers.size(), knownIds.size(), refs.Size(), npcs.Size(), npcGear.size(), fates.Size(), rides.Count(), talks.Size(), loot.Size(),
					drops.LyingCount(), drops.OfferCount(), drops.TakenCount(), quests.Quests(), quests.Entries(), questRuns.Quests(), objects.Places(), objects.Moves(),
					bodies.Size(), pickups.Size(), traps.Size(), altars.Size(), triggers.Size(), mapBook.Size(), made.Size(), rolls.Size(), zoneLevels.Size(), sits.Count()));
			}
		});
		for (std::size_t index = 0; index < transports.size(); ++index) {
			events.clear();
			// Only the first transport waits (a few ms, so the thread does not spin); the others are asked in passing.
			std::optional<std::string> broken;
			try {
				transports[index]->Poll(events, index == 0 ? static_cast<int>(options.pollWait.count()) : 0);
			} catch (...) {
				broken = Why();
			}
			for (auto& event : events) {
				if (over) {
					break;
				}
				hearEvent({ index, event.peer }, event);
			}
			if (broken) {  // what it read before that has been heard
				endSession("reading a transport", *broken);
			}
			if (over) {
				break;
			}
		}

		// The answers to the password's challenge, the oldest first. From one place that guessed wrong too often, one at a time.
		step("answers", Step::kLeftOut, [&] {
			if (std::vector<std::pair<std::uint64_t, PeerKey>> turns; std::ranges::any_of(peers, [](const auto& a_entry) { return a_entry.second.held.has_value(); }) && joinKey.Ready()) {
				for (const auto& [key, peer] : peers) {
					if (peer.held) {
						turns.emplace_back(peer.held->number, key);
					}
				}
				std::ranges::sort(turns);
				std::map<std::uint64_t, int> waits;  // by where they come from
				for (const auto& [number, key] : turns) {
					const auto it = peers.find(key);  // a joiner can take the place of another connection
					if (it == peers.end() || !it->second.held) {
						continue;
					}
					try {
						const auto source = transports[key.first]->Source(key.second);
						if (!it->second.held->approved && !guesses.MayLook(source, timeNow())) {
							// A few wait; more would hold every free connection for one who guesses.
							if (++waits[source] > Server::Options::MAX_WAITING_ANSWERS) {
								it->second.held.reset();
								refuse(key, Text::GetEnglish("reject.many_waiting"), "too many answers from there wait for their turn");
							}
						} else {
							const auto held = *std::exchange(it->second.held, std::nullopt);
							hearHello(key, it->second, held.hello, held.approved, true);
						}
					} catch (...) {  // no longer first in the row: the others get their turn
						shutOut(key, Why());
					}
				}
			}
		});

		// A connection that never says hello holds one of the few spare slots: dropped after a while. Its kDisconnect
		// event removes it; until then it is not asked again. And looks and faces held back by the budget go once it has
		// room.
		const auto now = timeNow();
		step("rest", Step::kLasting, [&] {
			rests.Tick(clockOwner(), now);
			sendRests(now);
		});
		step("duels", Step::kLasting, [&] { tellDuels(duels.Tick(timeNow())); });
		step("group down", Step::kLasting, [&] { startGroupAgain(now); });
		step("horses", Step::kLasting, [&] {
			if (horses.AnyLent()) {
				const auto all = rides.All();
				if (horses.Tick(now, options.horseWait, [&](std::uint32_t a_by) {
						return std::ranges::any_of(all, [&](const Protocol::Ride& a_ride) { return a_ride.player == a_by && a_ride.mount.spawner == a_by; });
					})) {
					tellHorses();
				}
			}
		});
		// The rides and sits of NPCs let go of that nobody said anew (RideBook.h).
		step("rides", Step::kLasting, [&] { sendRides(nullptr, nullptr, rides.Overdue(now, options.rideWait), false); });
		step("sits", Step::kLasting, [&] { sendSits(nullptr, nullptr, sits.Overdue(now, options.rideWait), false); });
		step("houses", Step::kEnds, [&] {
			if (std::exchange(houseHeldLeft, false)) {
				tellHouses();
			}
		});
		for (auto& [key, peer] : peers) {
			stepOf(key, "owed looks", [&] {
				if (peer.joined && peer.looksOwed && peer.looks && peer.looksBudget.Take(now)) {
					broadcast(Protocol::Encode(Protocol::RemoteLooks{ peer.playerId, *peer.looks }), true, &key);
					peer.looksOwed = false;
				}
			});
			stepOf(key, "owed doors", [&] {
				if (peer.joined && peer.asksOwed && peer.askBudget.Take(now)) {
					sendRefs(key);
					peer.asksOwed = false;
				}
			});
			stepOf(key, "owed pickups", [&] {
				if (peer.joined && peer.pickupAsksOwed && peer.pickupAskBudget.Take(now)) {
					sendPickups(key, peer.playerId);
					peer.pickupAsksOwed = false;
				}
			});
			stepOf(key, "owed triggers", [&] {
				if (peer.joined && peer.triggerAsksOwed && peer.triggerAskBudget.Take(now)) {
					sendTriggers(key);
					peer.triggerAsksOwed = false;
				}
			});
			step("owed altars", Step::kEnds, [&] {
				if (peer.joined && peer.altarAskOwed && peer.altarAskBudget.Take(now)) {
					const auto ask = *std::exchange(peer.altarAskOwed, std::nullopt);
					sendAltars(key, peer.playerId, ask);
				}
			});
			stepOf(key, "owed traps", [&] {
				if (peer.joined && peer.trapAsksOwed && peer.trapAskBudget.Take(now)) {
					sendTraps(key, peer.playerId);
					peer.trapAsksOwed = false;
				}
			});
			stepOf(key, "owed clock", [&] {
				if (peer.joined && peer.clockOwed && sessionClock && sessionClock->playerId == peer.playerId && peer.clockBudget.Take(now)) {
					broadcast(Protocol::Encode(*sessionClock, MT::kRemoteClock), true, &key);
					peer.clockOwed = false;
				}
			});
			step("owed quests", Step::kEnds, [&] {
				if (peer.joined && peer.questAsksOwed && peer.questAskBudget.Take(now)) {
					peer.questAsksOwed = false;
					sendQuests(key);
				}
			});
			step("owed loot", Step::kEnds, [&] {
				if (peer.joined && peer.lootAskOwed && peer.housesHeard && !peer.housesOwed && peer.lootAskBudget.Take(now)) {
					const auto ask = *std::exchange(peer.lootAskOwed, std::nullopt);
					sendLoot(key, peer.playerId, ask);
				}
			});
			step("owed houses", Step::kEnds, [&] {
				if (peer.joined && !peer.apart && peer.housesOwed && peer.houseBudget.Take(now)) {
					sayHouses(peer, *std::exchange(peer.housesOwed, std::nullopt));
				}
			});
			step("owed drops", Step::kEnds, [&] {
				if (peer.joined && peer.dropRecordOwed && peer.dropRecordBudget.Take(now)) {
					const auto record = *std::exchange(peer.dropRecordOwed, std::nullopt);
					reconcileDrops(key, peer, record);
					if (const auto saved = std::exchange(peer.dropsSavedOwed, std::nullopt)) {
						dropsSaved(peer, *saved);
					}
				}
			});
			stepOf(key, "owed face", [&] {
				if (peer.joined && peer.faceOwed && peer.face && peer.faceBudget.Take(now)) {
					broadcast(Protocol::Encode(Protocol::RemoteFace{ peer.playerId, *peer.face }), true, &key);
					peer.faceOwed = false;
				}
			});
			stepOf(key, "telling the books again", [&] {
				for (std::size_t i = 0; i < AGAINS && peer.joined && !peer.apart; ++i) {
					if (peer.againOwed[i] && now >= peer.againNext[i]) {
						peer.againNext[i] = now + std::chrono::seconds(1);  // should it fail
						sayAgain(key, peer, static_cast<Again>(i));
						peer.againOwed[i] = false;
						peer.againNext[i] = now + AGAIN_EVERY;
					}
				}
			});
			stepOf(key, "owed mod looks", [&] {
				while (peer.joined && !peer.modLooksOut.Empty() && peer.modLookPace.Take(now)) {
					send(key, Protocol::Encode(*peer.modLooksOut.Next()), true);
				}
			});
			stepOf(key, "owed sneaking", [&] {
				if (peer.joined && peer.sneakOwed && peer.sneaks && peer.sneakBudget.Take(now)) {
					broadcast(Protocol::Encode(*peer.sneaks), true, &key);
					peer.sneakOwed = false;
				}
			});
			stepOf(key, "owed status", [&] {
				if (peer.joined && peer.statusOwed && peer.status && peer.statusBudget.Take(now)) {
					broadcast(Protocol::Encode(Protocol::RemoteStatus{ peer.playerId, *peer.status }), true, &key);
					peer.statusOwed = false;
				}
			});
			stepOf(key, "owed waypoint", [&] {
				if (peer.joined && peer.waypointOwed && peer.waypointBudget.Take(now)) {
					broadcast(Protocol::Encode(peer.waypoint), true, &key);
					peer.waypointOwed = false;
				}
			});
			stepOf(key, "owed rides", [&] {
				if (peer.joined && rides.Owes(peer.playerId)) {
					std::vector<Protocol::Ride> pass;
					Protocol::Ride              ride;
					while (pass.size() < Protocol::MAX_RIDES && rides.Owes(peer.playerId) && peer.rideBudget.Take(now) && rides.NextOwed(peer.playerId, ride)) {
						pass.push_back(ride);
					}
					if (!pass.empty()) {
						sendRides(nullptr, &key, std::move(pass), false, peer.playerId);
					}
				}
			});
			stepOf(key, "owed sits", [&] {
				if (peer.joined && sits.Owes(peer.playerId)) {
					std::vector<Protocol::Sit> pass;
					Protocol::Sit              sit;
					while (pass.size() < Protocol::MAX_SITS && sits.Owes(peer.playerId) && peer.sitBudget.Take(now) && sits.NextOwed(peer.playerId, sit)) {
						pass.push_back(sit);
					}
					if (!pass.empty()) {
						sendSits(nullptr, &key, std::move(pass), false, peer.playerId);
					}
				}
			});
			stepOf(key, "owed objects", [&] {
				if (peer.joined && objects.Owes(peer.playerId)) {
					std::vector<Protocol::ObjectRest> due;
					Protocol::ObjectRest              rest;
					while (due.size() < Protocol::MAX_OBJECT_RESTS && objects.Owes(peer.playerId) && peer.objectRestBudget.Take(now) && objects.NextOwed(peer.playerId, rest)) {
						due.push_back(rest);
					}
					if (!due.empty()) {
						judgeObjectRests(key, peer, due, now);
					}
				}
			});
			stepOf(key, "owed bodies", [&] {
				if (peer.joined && bodies.Owes(peer.playerId)) {
					std::vector<Protocol::Body> due;
					Protocol::Body              body;
					while (due.size() < Protocol::MAX_BODIES && bodies.Owes(peer.playerId) && peer.bodyBudget.Take(now) && bodies.NextOwed(peer.playerId, body)) {
						due.push_back(body);
					}
					if (!due.empty()) {
						judgeBodies(key, peer, std::move(due), now);
					}
				}
			});
			step("no hello", Step::kLeftOut, [&] {
				if (peer.request == 0 && !peer.held && !peer.joined && peer.connectedAt != Clock::time_point::max() && now - peer.connectedAt > options.helloTimeout) {
					peer.connectedAt = now;  // tried again after as long, should it fail
					log(std::format("server: dropped {}: no hello", transports[key.first]->Describe(key.second)));
					transports[key.first]->Disconnect(key.second);
					peer.connectedAt = Clock::time_point::max();
				}
			});
		}
		step("asks nobody answered", Step::kLeftOut, [&] {
			for (const auto& late : askers.Tick(now, options.answerTimeout, options.rememberAsker)) {
				step("an ask nobody answered", Step::kLeftOut, [&] {
					if (!late.gone) {
						pause(late.known, "reject.no_answer");  // one who lost the connection meanwhile is asked about afresh when back
					}
					if (const auto it = waiter(late.number); it != peers.end()) {
						refuse(it->first, Text::GetEnglish("reject.no_answer"), "the host did not answer in time");
					}
				});
			}
		});
		step("who waits", Step::kLeftOut, [&] { tellRequests(now); });
	}
}
