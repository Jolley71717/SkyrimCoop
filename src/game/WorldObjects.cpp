#include "game/OldWords.h"
#include "game/WorldObjects.h"
#include "game/PuzzleStates.h"

#include "ActionLog.h"
#include "MainThread.h"
#include "UseMarkBook.h"

#include "DevLine.h"
#include "game/AltarScripts.h"
#include "game/ContainerEvent.h"
#include "game/GameThread.h"
#include "game/HeldScripts.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/QuestSync.h"
#include "game/RefRules.h"
#include "game/RemotePlayers.h"
#include "game/Riding.h"
#include "game/Traps.h"
#include "Config.h"
#include "game/TriggerEvents.h"
#include "game/TriggerRules.h"
#include "game/UseRules.h"
#include "game/VtableHook.h"
#include "game/WayBack.h"
#include "game/WorldRecord.h"
#include "game/WorldRecordRules.h"
#include "net/FormsCommand.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

// windows.h names GetObject a macro (GetObjectA); a Papyrus variable's GetObject is CommonLib's own, and the default objects'.
#ifdef GetObject
#	undef GetObject
#endif

namespace WorldObjects
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using RefState = Protocol::RefState;

		// An event the sinks queued, read on the next frame on the main thread.
		struct Event
		{
			enum class Kind : std::uint8_t
			{
				kOpenClose,
				kLock,
				kUse,
				kTrigger,  // our player walked into a trigger volume (TriggerRules)
				kHit,      // our player hit a thing whose script answers hits (UseRules::HitBegins)
				kChild,    // a lever a friend pressed activated `child` in turn (UseRules::ChildStarts)
			};
			Kind        kind = Kind::kOpenClose;
			RE::FormID  ref = 0;
			RE::FormID  child = 0;  // kChild
			bool        byOurPlayer = false;
			TriggerRules::Telling telling = TriggerRules::Telling::kNow;  // kTrigger: when it is said (a load's: TriggerRules::Said)
			bool        shared = false;  // kTrigger: a shared one ...
			TriggerRules::Walk walk = TriggerRules::Walk::kSay;  // ... and what this walk into it is
			// Our player's use of a mechanism, read in the activate event's sink as it was made, before the mechanism's
			// script ran (UseRules: "what a use did"): when, what it lends, and the references near it enabled or not.
			bool                                         read = false;
			Clock::time_point                            at{};
			UseRules::LendPick                           pick;
			std::vector<std::pair<std::uint32_t, bool>>  baseline;
			bool                                         holds = false;  // it holds an item (Held)
		};

		std::mutex         queueLock;
		std::vector<Event> queue;  // under queueLock
		// A frame's worth and more: past it a new event is dropped (the ones queued first are kept) and counted. A door
		// whose event was dropped is still read by the open-state scan (RefRules::OpenWatch) if it changes again.
		constexpr std::size_t MAX_QUEUED = 1024;
		std::uint64_t         queueDropped = 0;  // under queueLock

		std::uint32_t       ourId = 0;
		RefRules::Book      book;
		RefRules::Book      bookBefore;  // ... as it was before our load, until the session's words are here again
		RefRules::Outbox    outbox;
		RefRules::Pending   pending;
		RefRules::LateWords late;
		RefRules::SinceLoad sinceLoad;  // what someone did to the doors since this world was loaded
		std::unordered_set<std::uint32_t> openHere;  // the host's: the session has them shut or locked from before; told otherwise if they stand open here
		RefRules::KeyLocks  keyLocks;  // locked with a key's lock in a friend's game, not here
		OldWords::Doors     words;  // all the session said, and what of it is a last character's world's (kept across loads)
		RefRules::Again     again;     // reports the server answered busy, to send again
		RefRules::Settle    settle;    // a friend's use made here: its script runs before the words it caused apply
		RefRules::OpenWatch watch;     // open states read near our player, for changes no event told of
		bool                askAgain = false;
		bool                ownLoad = false;  // a friend's game that loaded a save of its world in this session: its own quests may have opened a door too
		std::uint32_t       listBehind = 0;  // the developer command `refs late`: the list with this area comes right behind our next walk into it
		std::atomic<bool>   newWorld{ false };  // a save loaded or a new game begun, our player not in it yet (the walk hooks ask)
		Clock::time_point   nextRetry{};
		Clock::time_point   nextReadAhead{};
		constexpr auto      READ_AHEAD_EVERY = std::chrono::seconds(1);
		constexpr float     READ_AHEAD = 6000.0f;  // units round our player: some ten seconds of running
		Clock::time_point   nextScan{};

		struct Counts
		{
			std::uint64_t events = 0;    // queued by the sinks
			std::uint64_t sent = 0;      // reports sent
			std::uint64_t withheld = 0;  // ... not sent: a friend's quest has it locked, ours has not (RefRules::KeyLocks)
			std::uint64_t paced = 0;     // ... of them held a while first (RefRules::Outbox)
			std::uint64_t heard = 0;     // words of the session
			std::uint64_t oldWorld = 0;  // ... of a last character's world: not made
			std::uint64_t applied = 0;   // ... brought a reference here to them
			std::uint64_t same = 0;      // ... found it so already
			std::uint64_t waited = 0;    // ... waited for the reference to load
			std::uint64_t stale = 0;     // ... our own, older than a report of ours still out (RefRules::Book)
			std::uint64_t usesSent = 0;  // our player's uses of a mechanism
			std::uint64_t usesMade = 0;  // a friend's, made here by their stand-in
			std::uint64_t usesRefused = 0;
			std::uint64_t usesHeld = 0;  // ... held a moment first, their stand-in not there yet (RefRules::Holds)
			std::uint64_t asks = 0;      // every kept word asked for again (a load)
			std::uint64_t notTaken = 0;  // our reports the server answered with a refusal (busy, full, refused)
			std::uint64_t resent = 0;    // ... of them sent again (busy)
			std::uint64_t settled = 0;   // words held, and changes here not reported, while a friend's use settled
			std::uint64_t scanned = 0;   // open-state changes found by the scan, not by an event
			// game writes made off the game's main thread (the tick: GameThread.h); from SKSE's save message too
		};
		Counts      counts;
		std::string lastRefused = "none";
		// Friends' uses held a moment for their stand-in (RefRules::Holds), judged again each frame: since when each was heard.
		struct HeldUse
		{
			Protocol::Activation use;
			Clock::time_point    since;
		};
		std::vector<HeldUse>  heldUses;
		constexpr std::size_t MAX_HELD_USES = 16;
		void                  Use(const Protocol::Activation& a_use, std::optional<Clock::time_point> a_heldSince);

		// ---- what a use did (UseRules; docs/DESIGN.md, "What a use did") ----
		std::uint32_t         useSeq = 0;  // our player's uses of a mechanism, numbered from 1
		UseRules::Capture     capture;     // what our player's uses did near their mechanisms
		UseRules::ChildStarts childStarts;  // the levers friends pressed whose activate children may need a start
		std::atomic<bool>     watchesLevers{ false };  // ... any: the activate event's sink looks for their children's
		Clock::time_point     leversSeen{};
		UseRules::EnableWatch enables;     // ... the references near them enabled or not, read every scan
		// What friends' uses did, made here where our stand-in's use did not: from the tick, and from the animation hook
		// (on whichever thread sends an event: a script's, the main one), which holds back this game's own repeat of an
		// animation made here before the graph gets it; so under a lock. No game call is made while it is held.
		struct LockedMirror
		{
			struct MirrorCounts
			{
				std::uint64_t heard = 0;
				std::uint64_t matched = 0;
				std::uint64_t doubled = 0;
				std::size_t   waiting = 0;
			};

			void UseHeard(std::uint32_t a_player, std::uint32_t a_seq, Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				book.UseHeard(a_player, a_seq, a_now);
			}
			void MadeHere(std::uint32_t a_player, std::uint32_t a_seq)
			{
				std::lock_guard guard{ lock };
				book.MadeHere(a_player, a_seq);
			}
			void Heard(const Protocol::UseEffects& a_msg, Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				book.Heard(a_msg, a_now);
			}
			[[nodiscard]] std::vector<UseRules::Mirror::Make> Due(Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				return book.Due(a_now);
			}
			void Made(std::uint32_t a_ref, std::string_view a_event, Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				book.Made(a_ref, a_event, a_now);
			}
			void Unmade(std::uint32_t a_ref, std::string_view a_event)
			{
				std::lock_guard guard{ lock };
				book.Unmade(a_ref, a_event);
			}
			// The hook's: only while a friend's use is heard lately, an effect waits or one was made lately.
			[[nodiscard]] bool Repeat(std::uint32_t a_ref, std::string_view a_event, Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				return book.Listening(a_now) && book.Repeat(a_ref, a_event, a_now);
			}
			void Played(std::uint32_t a_ref, std::string_view a_event, Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				if (book.Listening(a_now)) {
					book.Played(a_ref, a_event, a_now);
				}
			}
			void OurUse()
			{
				std::lock_guard guard{ lock };
				book.OurUse();
			}
			[[nodiscard]] bool Listening(Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				return book.Listening(a_now);
			}
			[[nodiscard]] std::vector<Protocol::UseEffect> TakeMatched()
			{
				std::lock_guard guard{ lock };
				return book.TakeMatched();
			}
			[[nodiscard]] bool Awaits(std::uint32_t a_ref)
			{
				std::lock_guard guard{ lock };
				return book.Awaits(a_ref);
			}
			[[nodiscard]] MirrorCounts Read()
			{
				std::lock_guard guard{ lock };
				return { book.heard, book.matched, book.doubled, book.Waiting() };
			}
			void Clear()
			{
				std::lock_guard guard{ lock };
				book.Clear();
			}

		private:
			std::mutex       lock;
			UseRules::Mirror book;
		};
		LockedMirror mirror;
		// The session's last words on pieces uses switched or moved that are not made here yet (kUseMarks, and effects on what is
		// not loaded): tried again as they load. Main thread.
		UseMarkBook       waitingMarks;
		Clock::time_point nextMarkTry{};
		RefRules::LateWords    lateMarks;     // of them, those that came while our player was in the piece's cell
		UseRules::RefusedPlays refusedPlays;  // ... and those whose animation the graph did not take
		UseRules::OwnChanges   ownChanges;
		// The kept pieces loaded here (WorldRecord::PiecesHere), whose changes are followed whoever makes them.
		UseRules::PieceWatch pieceWatch;
		UseRules::PieceSays  pieceSays;
		UseRules::PieceFlips pieceFlips;
		Clock::time_point    nextPieceScan{};
		// ... and for the animation hook, on any thread.
		struct LockedRefs
		{
			void Set(std::unordered_set<std::uint32_t> a_refs)
			{
				std::lock_guard guard{ lock };
				refs = std::move(a_refs);
				any.store(!refs.empty(), std::memory_order_relaxed);
			}
			[[nodiscard]] bool Has(std::uint32_t a_ref)
			{
				if (!any.load(std::memory_order_relaxed)) {
					return false;
				}
				std::lock_guard guard{ lock };
				return refs.contains(a_ref);
			}

		private:
			std::mutex                        lock;
			std::unordered_set<std::uint32_t> refs;
			std::atomic<bool>                 any{ false };
		};
		LockedRefs followed;
		// A friend's use's disable of the mount our player rides here, held until our player is off it (Riding::
		// HoldForOurRide: the game's own way off first; RideRules.h, "An actor leaving the world"), at most RIDE_HOLD_MOST,
		// then dropped: never disabled under our player. Main thread.
		constexpr auto RIDE_HOLD_MOST = std::chrono::seconds(60);
		std::vector<std::pair<UseRules::Mirror::Make, Clock::time_point>> heldForRide;
		// Items lent to stand-ins for a friend's use: from the tick, from SKSE's save message (BeforeSave, on the main
		// thread) and from the container event's sink (which asks whether a stand-in lends what it moved); so under a lock.
		struct LockedLoans
		{
			void Lent(std::uint32_t a_standIn, const std::vector<Protocol::LentItem>& a_items, Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				book.Lent(a_standIn, a_items, a_now);
			}
			void LentToUs(const Protocol::LentItem& a_item, std::int64_t a_held, Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				book.LentToUs(a_item, a_held, a_now);
			}
			[[nodiscard]] UseRules::Loans::Split Left(std::uint32_t a_base, std::uint32_t a_count, bool a_byHand)
			{
				std::lock_guard guard{ lock };
				return book.Left(a_base, a_count, a_byHand);
			}
			void Again(std::uint32_t a_base, std::uint32_t a_count, Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				book.Again(a_base, a_count, a_now);
			}
			[[nodiscard]] bool Lends(std::uint32_t a_standIn, std::uint32_t a_base)
			{
				std::lock_guard guard{ lock };
				return book.Lends(a_standIn, a_base);
			}
			[[nodiscard]] std::uint32_t Moved(std::uint32_t a_standIn, std::uint32_t a_base, std::uint32_t a_count)
			{
				std::lock_guard guard{ lock };
				return book.Moved(a_standIn, a_base, a_count);
			}
			[[nodiscard]] std::vector<UseRules::Loan> Due(Clock::time_point a_now)
			{
				std::lock_guard guard{ lock };
				return book.Due(a_now);
			}
			[[nodiscard]] std::vector<UseRules::Loan> All()
			{
				std::lock_guard guard{ lock };
				return book.All();
			}
			[[nodiscard]] std::size_t Out()
			{
				std::lock_guard guard{ lock };
				return book.Out();
			}
			void Clear()
			{
				std::lock_guard guard{ lock };
				book.Clear();
			}

		private:
			std::mutex      lock;
			UseRules::Loans book;
		};
		LockedLoans        loans;     // items lent to stand-ins for a friend's use
		UseRules::AnimRing animRing;  // the last animation events read here, for the developer channel
		Clock::time_point     nextEnableScan{};
		// The developer channel's `refs refuse on`: every friend's use refused here, as a script that does nothing for a
		// stand-in would; what the use did then comes by its effects alone (the rig's leg for that).
		bool refuseUses = false;

		// Atomics: the tick and SKSE's save message (BeforeSave, on the main thread) both count the loans taken back.
		struct UseCounts
		{
			using N = std::atomic<std::uint64_t>;
			N lentSent{ 0 };       // items our uses lent (said with the use)
			N keptNamed{ 0 };      // ... named and held, of a kind never lent (an NPC would equip or use it)
			N lentHere{ 0 };       // items lent here to a stand-in for a friend's use
			N lentBack{ 0 };       // ... taken back
			N lentGone{ 0 };       // ... not there to take back (its stand-in gone, or the script took it)
			N lentMoved{ 0 };      // ... handed on by the stand-in's run of the script (into a holder, dropped, used up)
			N lentUndone{ 0 };     // ... of them taken back out of a holder the session shares (loot brings the user's)
			N effectBatches{ 0 };  // what our uses did, batches sent
			N made{ 0 };           // a friend's use's effects made here
			N already{ 0 };        // ... found so here already (an enable or disable)
			N unloaded{ 0 };       // ... on a reference not loaded here (not made)
			N marksMade{ 0 };      // the session's last words on pieces made here, now or as they loaded
			N refusedKind{ 0 };    // ... an enable or disable this game does not make of that kind (a carryable's disable)
			N notes{ 0 };          // animation events read (while a use was watched or made here)
			N early{ 0 };          // ... of them read before the tick began the use's watch (the sink's start counts)
		};
		UseCounts useCounts;

		// ---- trigger areas (TriggerRules; docs/DESIGN.md, "Trigger areas") ----
		std::mutex          walksLock;  // the triggers' events come on the thread their volumes are updated on
		TriggerRules::Walks walks;      // under walksLock: our player's walks into triggers, and the friends' made here
		struct TriggerCounts
		{
			using N = std::atomic<std::uint64_t>;
			N entered{ 0 };    // our player walked into a trigger (the engine's enter event)
			N said{ 0 };       // ... a shared one, said to the session
			N notShared{ 0 };  // ... one of no other class (runtime, no OnTriggerEnter, a trap's)
			N byLoad{ 0 };     // ... one a loaded save had them stand in: not said
			N arrived{ 0 };    // ... one a door, a journey or a coc put them into: said once they were in the world
			N restored{ 0 };   // gates back on the session's word after a walk of ours into an area the group had set off before
			N heard{ 0 };      // a friend's set-off heard
			N made{ 0 };       // ... set off here
			N kept{ 0 };       // set-offs of the group's from before (the server's list), heard
			N refused{ 0 };    // ... not set off here (TriggerRules::Verdict, the last in lastTrigger)
			N dropped{ 0 };    // a stand-in's own trigger event here not sent to a shared trigger's scripts (the hook)
			N hookedEvents{ 0 };  // how many of the three sinks are hooked (0 to 3)
		};
		TriggerCounts triggerCounts;
		std::atomic<bool> inSession{ false };  // the walk hooks ask it off the main thread
		std::string   lastTrigger = "none";

		// Whether trigger areas are shared: asked for, and the script machine's three sinks hooked. Without them a stand-in's own
		// walk would set one off as well as its friend's word.
		bool Sharing() { return Config::Get().shareTriggers && triggerCounts.hookedEvents.load() == 3; }

		// The last time our player used a mechanism (the activate event's sink, Clock ticks; 0 for never): the hook reads
		// animation events for LISTEN_GRACE after it, whether or not the tick has set `listening` yet.
		std::atomic<Clock::rep> ownUseAt{ 0 };
		constexpr auto          LISTEN_GRACE = std::chrono::seconds(5);

		bool OwnUseRecent(Clock::time_point a_now)
		{
			const auto at = ownUseAt.load(std::memory_order_relaxed);
			return at != 0 && a_now.time_since_epoch().count() - at < std::chrono::duration_cast<Clock::duration>(LISTEN_GRACE).count();
		}

		// Animation events sent to a plain reference's graph, queued by the hook (below) for the next frame.
		struct AnimNote
		{
			RE::FormID        ref = 0;
			std::string       event;
			Clock::time_point at{};
		};
		std::mutex            notesLock;
		std::vector<AnimNote> notes;             // under notesLock
		std::uint64_t         notesDropped = 0;  // under notesLock
		constexpr std::size_t MAX_NOTES = 512;
		std::atomic<bool>     listening{ false };  // a use is watched, or a friend's is being made here
		thread_local bool     making = false;      // the events our own Make sends: not the game's doing

		// IAnimationGraphManagerHolder::NotifyAnimationGraph (its vtable's slot 1) of a plain reference: TESObjectREFR's
		// own vtable, which activators, doors, containers, statics and movable statics have (actors and projectiles have
		// their own). An animation event sent to the reference's graph, by a script (PlayAnimation) or by the engine. Only
		// while `listening` (or just after our player's use, which the activate event's sink marks before the mechanism's
		// script runs): this game's own repeat of an animation made here for a friend's use is not passed to the graph
		// (UseRules::Mirror::Repeat; answered as not taken, so a script's PlayAnimationAndWait does not wait for it), and
		// what the graph took is queued (the caller's thread is any: a script's, the main one) for the frame to read on
		// the tick.
		struct NotifyHook
		{
			static bool Thunk(RE::IAnimationGraphManagerHolder* a_this, const RE::BSFixedString& a_event)
			{
				if (!a_this || making) {
					return Original(a_this, a_event);
				}
				const auto now = Clock::now();
				const auto id = static_cast<RE::TESObjectREFR*>(a_this)->GetFormID();
				if (!listening.load(std::memory_order_relaxed) && !OwnUseRecent(now) && !followed.Has(id)) {
					return Original(a_this, a_event);
				}
				const char* name = a_event.c_str();
				if (!name || name[0] == '\0') {
					return Original(a_this, a_event);
				}
				if (mirror.Repeat(id, name, now)) {
					return false;  // made here already for a friend's use: the graph never plays it twice
				}
				const bool taken = Original(a_this, a_event);
				if (taken) {
					mirror.Played(id, name, now);
					std::lock_guard guard{ notesLock };
					if (notes.size() < MAX_NOTES) {
						notes.push_back({ id, name, now });
					} else {
						++notesDropped;
					}
				}
				return taken;
			}
			static inline bool (*Original)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&) = nullptr;
		};
		bool hooked = false;

		std::vector<AnimNote> TakeNotes()
		{
			std::lock_guard guard{ notesLock };
			return std::exchange(notes, {});
		}

		RE::PlayerCharacter* Player()
		{
			return RE::PlayerCharacter::GetSingleton();
		}

		// The distance between two references in the same place (a cell's interior, or one worldspace outside); -1
		// when they are not (a distance between places means nothing).
		float Distance(const RE::TESObjectREFR* a_a, const RE::TESObjectREFR* a_b)
		{
			if (!a_a || !a_b) {
				return -1.0f;
			}
			const auto cellA = a_a->GetParentCell();
			const auto cellB = a_b->GetParentCell();
			if (!cellA || !cellB) {
				return -1.0f;
			}
			if (cellA->IsInteriorCell() || cellB->IsInteriorCell()) {
				if (cellA != cellB) {
					return -1.0f;
				}
			} else if (a_a->GetWorldspace() != a_b->GetWorldspace()) {
				return -1.0f;
			}
			return a_a->GetPosition().GetDistance(a_b->GetPosition());
		}

		// Furniture its player presses and never gets into: the game says so by a keyword, one of its default objects, and skips
		// the seating for it. The pillar levers of Bleak Falls Barrow and Yngol Barrow are such, though their markers say a seat.
		bool PressedOnly(const RE::TESFurniture* a_base)
		{
			const auto objects = RE::BGSDefaultObjectManager::GetSingleton();
			const auto keyword = objects ? objects->GetObject<RE::BGSKeyword>(RE::DEFAULT_OBJECT::kKeywordActivatorFurnitureNoPlayer) : nullptr;
			return a_base && keyword && a_base->HasKeyword(keyword);
		}

		RefRules::Facts FactsOf(RE::TESObjectREFR* a_ref)
		{
			RefRules::Facts facts;
			const auto      base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return facts;
			}
			// The record's "is marker" flag (bit 23 of a base's flags): an editor marker nobody sees.
			facts.marker = (base->GetFormFlags() & (1u << 23)) != 0;
			switch (base->GetFormType()) {
			case RE::FormType::Door:
				{
					facts.base = RefRules::Base::kDoor;
					facts.loadDoor = a_ref->extraList.GetByType<RE::ExtraTeleport>() != nullptr;
					const auto door = base->As<RE::TESObjectDOOR>();
					facts.automatic = door && door->flags.any(RE::TESObjectDOOR::Flag::kAutomatic);
					break;
				}
			case RE::FormType::Activator:
				{
					facts.base = RefRules::Base::kActivator;
					const auto name = base->GetName();
					facts.named = name && name[0] != '\0';
					break;
				}
			case RE::FormType::Container:
				facts.base = RefRules::Base::kContainer;
				break;
			case RE::FormType::Furniture:
				facts.base = RefRules::Base::kFurniture;
				facts.pressed = PressedOnly(base->As<RE::TESFurniture>());
				break;
			default:
				break;
			}
			return facts;
		}

		// The cell our player is in; 0 when none.
		std::uint32_t OurCell()
		{
			const auto player = Player();
			const auto cell = player ? player->GetParentCell() : nullptr;
			return cell ? cell->GetFormID() : 0;
		}

		// A word that comes late, on a door in the cell our player is in: LateWords.
		void Late(const RefState& a_state)
		{
			late.Heard(a_state.refId, a_state.cell, OurCell());
		}

		// Its lock alone, which is read without its 3D too.
		void ReadLock(RE::TESObjectREFR* a_ref, RefState& a_out)
		{
			if (const auto lock = a_ref->GetLock()) {
				a_out.locked = lock->IsLocked() ? RefState::kYes : RefState::kNo;
				// locked: the game's own level (a leveled lock scaled to this player); unlocked: the lock's own number,
				// unless it is leveled (its level then depends on the player, so it is not said)
				if (lock->IsLocked()) {
					a_out.lockLevel = RefRules::LevelOf(static_cast<int>(lock->GetLockLevel(a_ref)));
				} else if (!lock->flags.any(RE::REFR_LOCK::Flag::kLeveled)) {
					a_out.lockLevel = RefRules::LevelOfBase(lock->baseLevel);
				}
			} else {
				a_out.locked = RefState::kNo;
			}
		}

		// What the reference reads here, whole: its open state (none for what has none) and its lock (a reference with
		// no lock reads unlocked, its level not known).
		RefState Read(RE::TESObjectREFR* a_ref)
		{
			RefState state;
			state.refId = a_ref->GetFormID();
			state.cell = WorldRecord::CellOf(a_ref);
			state.open = RefRules::OpenOf(static_cast<int>(RE::BGSOpenCloseForm::GetOpenState(a_ref)));
			ReadLock(a_ref, state);
			return state;
		}

		RE::TESObjectREFR* Find(RE::FormID a_id)
		{
			return a_id != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id) : nullptr;
		}

		// ---- what a trigger's scripts do (TriggerScripts), read from their own files ----

		// The scripts' files read so far, by type (none: it could not be read), and what each type's answer to a walk in does.
		// A script's code does not change as the game runs, so each is read once: ahead of our player, on a thread of its own
		// (ReadAhead), or by whoever asks before that. scriptsLock is over the two maps alone, never held while a file is read.
		struct ScriptAnswer
		{
			bool          answers = false;
			std::uint32_t does = TriggerScripts::kNothing;
			bool          hit = false;  // it has code for a hit (OnHit)
		};
		std::mutex                                                    scriptsLock;
		std::unordered_map<std::string, std::optional<PexRead::Script>> scriptFiles;
		std::unordered_map<std::string, ScriptAnswer>                 scriptAnswers;
		constexpr std::size_t                                         MAX_SCRIPT = 4 << 20;
		std::atomic<std::uint64_t>                                    readAhead{ 0 };   // answers read by the thread
		std::atomic<std::uint64_t>                                    readInGame{ 0 };  // ... and by the game's own, not read ahead in time

		// A type's compiled script, through the game's own file system (loose or in an archive), as the script machine's
		// own loader opens it (SkyrimScript::Store::Open +9CEAC0: "Scripts/<type>.pex").
		std::optional<PexRead::Script> ReadScript(std::string_view a_type)
		{
			RE::BSResourceNiBinaryStream stream{ std::format("Scripts\\{}.pex", a_type) };
			if (!stream.good()) {
				return std::nullopt;
			}
			std::vector<std::uint8_t> bytes;
			for (bool ended = false; !ended && bytes.size() < MAX_SCRIPT;) {
				constexpr std::uint32_t CHUNK = 4096;
				const auto              at = bytes.size();
				const auto              from = stream.tell();
				bytes.resize(at + CHUNK);
				if (!stream.read(bytes.data() + at, CHUNK)) {
					const auto to = stream.tell();
					bytes.resize(at + (to > from ? (std::min<std::size_t>)(CHUNK, to - from) : 0));
					ended = true;
				}
			}
			return PexRead::Read(bytes);
		}

		// What it returns stays where it is (a map's entries do not move, and none is ever taken out or changed).
		const PexRead::Script* ScriptOf(std::string_view a_type)
		{
			auto key = PexRead::Lowered(a_type);
			{
				std::lock_guard guard{ scriptsLock };
				if (const auto it = scriptFiles.find(key); it != scriptFiles.end()) {
					return it->second ? &*it->second : nullptr;
				}
			}
			auto            read = ReadScript(a_type);
			std::lock_guard guard{ scriptsLock };
			const auto      it = scriptFiles.try_emplace(std::move(key), std::move(read)).first;  // two may have read it: the first stays
			return it->second ? &*it->second : nullptr;
		}

		std::optional<ScriptAnswer> AnswerKnown(const std::string& a_key)
		{
			std::lock_guard guard{ scriptsLock };
			const auto      it = scriptAnswers.find(a_key);
			return it == scriptAnswers.end() ? std::nullopt : std::optional{ it->second };
		}

		ScriptAnswer AnswerOf(const std::string& a_type, bool a_ahead = false)
		{
			auto key = PexRead::Lowered(a_type);
			if (const auto known = AnswerKnown(key)) {
				return *known;
			}
			const TriggerScripts::Lookup lookup = [](std::string_view a_name) { return ScriptOf(a_name); };
			ScriptAnswer                 answer;
			if (!ScriptOf(a_type)) {
				answer = { .answers = true, .does = TriggerScripts::kUnread };  // not known to do nothing: each game's own
				logs::info("World: the script {} could not be read; an area that carries it stays each game's own", a_type);
			} else if (TriggerScripts::AnswersEnter(a_type, lookup)) {
				answer = { .answers = true, .does = TriggerScripts::Of(a_type, lookup) };
			}
			answer.hit = TriggerScripts::AnswersHit(a_type, lookup);
			++(a_ahead ? readAhead : readInGame);
			std::lock_guard guard{ scriptsLock };
			return scriptAnswers.try_emplace(std::move(key), answer).first->second;
		}

		// The script types to read ahead, handed to a thread that lives as long as the game: it reads files and nothing of
		// the game's world.
		std::mutex               aheadLock;
		std::condition_variable  aheadWake;
		std::vector<std::string> ahead;               // under aheadLock
		std::deque<std::function<void()>> aheadJobs;  // ... and what else is to be read, once no type waits
		bool                     aheadRuns = false;  // ... this too

		// Under aheadLock.
		void WakeReader()
		{
			if (!std::exchange(aheadRuns, true)) {
				std::thread([] {
					for (;;) {
						std::vector<std::string> types;
						std::function<void()>    job;
						{
							std::unique_lock wait{ aheadLock };
							aheadWake.wait(wait, [] { return !ahead.empty() || !aheadJobs.empty(); });
							types.swap(ahead);
							if (types.empty()) {
								job = std::move(aheadJobs.front());
								aheadJobs.pop_front();
							}
						}
						for (const auto& type : types) {
							AnswerOf(type, true);
						}
						if (job) {
							job();
						}
					}
				}).detach();
			}
			aheadWake.notify_one();
		}

		void ReadAhead(std::vector<std::string> a_types)
		{
			std::erase_if(a_types, [](const std::string& a_type) { return AnswerKnown(PexRead::Lowered(a_type)).has_value(); });
			if (a_types.empty()) {
				return;
			}
			std::lock_guard guard{ aheadLock };
			ahead.insert(ahead.end(), std::make_move_iterator(a_types.begin()), std::make_move_iterator(a_types.end()));
			WakeReader();
		}

		// A script bound to a reference, or to a quest alias it is in now.
		struct Bound
		{
			std::string type;
			std::string state;
			bool        alias = false;
		};

		// The scripts a trigger event of a_ref reaches: its own, and those of the reference aliases it is in, as the script
		// machine relays it (+9E3580: the reference's ExtraAliasInstanceArray, walked under its lock at +187920, each alias's
		// handle asked for by type 0x8C, a reference alias, at +9E33E0; SE +92CF90). The aliases are read under that lock, the
		// script machine's bound scripts under its own, one after the other, and nothing else is done under either.
		std::vector<Bound> ScriptsOf(RE::TESObjectREFR* a_ref)
		{
			using namespace RE::BSScript;
			std::vector<Bound> out;
			const auto         vm = Internal::VirtualMachine::GetSingleton();
			const auto         policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!a_ref || !policy) {
				return out;
			}
			std::vector<const RE::BGSBaseAlias*> aliases;
			if (const auto held = a_ref->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard guard{ held->lock };
				for (const auto* instance : held->aliases) {
					if (instance && instance->alias) {
						aliases.push_back(instance->alias);
					}
				}
			}
			std::vector<std::pair<RE::VMHandle, bool>> handles{ { policy->GetHandleForObject(a_ref->GetFormType(), a_ref), false } };
			for (const auto alias : aliases) {
				handles.emplace_back(policy->GetHandleForObject(RE::BGSRefAlias::VMTYPEID, alias), true);
			}
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			for (const auto& [handle, alias] : handles) {
				const auto it = handle == policy->EmptyHandle() ? vm->attachedScripts.end() : vm->attachedScripts.find(handle);
				if (it == vm->attachedScripts.end()) {
					continue;
				}
				for (const auto& script : it->second) {
					const auto object = script.get();
					const auto type = object ? object->GetTypeInfo() : nullptr;
					if (type && type->GetName()) {
						out.push_back({ type->GetName(), object->currentState.empty() ? std::string{} : std::string{ object->currentState.c_str() }, alias });
					}
				}
			}
			return out;
		}

		// What a_ref's scripts do together as someone walks in; the names of those that answer go to a_names when asked (the
		// developer channel). Any thread.
		struct AreaAnswer
		{
			bool          answers = false;                         // a script of its own does; an alias's alone makes no area of it
			std::uint32_t does = TriggerScripts::kNothing;
			std::uint32_t aliasDoes = TriggerScripts::kNothing;  // ... and its aliases' scripts
			std::string   state;                                  // where its own scripts that move on by themselves stand (Walks::Ours)
		};
		AreaAnswer AnswerOf(RE::TESObjectREFR* a_ref, std::string* a_names = nullptr)
		{
			AreaAnswer all;
			for (const auto& script : ScriptsOf(a_ref)) {
				const auto one = AnswerOf(script.type);
				if (!one.answers) {
					continue;
				}
				(script.alias ? all.aliasDoes : all.does) |= one.does;
				if (!script.alias) {
					all.answers = true;
					if ((one.does & TriggerScripts::kMovesOn) != 0) {
						all.state += std::format("{}:{};", script.type, script.state);
					}
				}
				if (a_names) {
					*a_names += std::format("{}{}{}", a_names->empty() ? "" : ",", script.alias ? "alias:" : "", script.type);
				}
			}
			return all;
		}

		// Whether a script of a_ref's own has code for a hit on it. Any thread.
		bool AnswersHit(RE::TESObjectREFR* a_ref)
		{
			return std::ranges::any_of(ScriptsOf(a_ref), [](const Bound& a_script) { return !a_script.alias && AnswerOf(a_script.type).hit; });
		}

		// What a reference that sent a trigger event is (TriggerRules::Of reads it).
		TriggerRules::Class TriggerClassOf(RE::TESObjectREFR* a_ref, const AreaAnswer& a_answer)
		{
			return !a_ref ? TriggerRules::Class::kNoScript :
			                TriggerRules::Of({
								.shareable = RefRules::Shareable(a_ref->GetFormID()),
								.answersEnter = a_answer.answers,
								.does = a_answer.does,
								.aliasDoes = a_answer.aliasDoes,
								.trap = Traps::IsTrap(a_ref),
							});
		}
		TriggerRules::Class TriggerClassOf(RE::TESObjectREFR* a_ref) { return TriggerClassOf(a_ref, AnswerOf(a_ref)); }

		// The trigger's cell is attached here (a trigger box has no 3D of its own to be loaded).
		bool TriggerHere(RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
			return a_ref && !a_ref->IsDeleted() && !a_ref->IsDisabled() && cell && cell->IsAttached();
		}

		// The script machine's sinks of the three trigger events (SkyrimVM+0x158 OnTrigger +9E0000, +0x160 OnTriggerEnter
		// +9E01A0, +0x168 OnTriggerLeave +9E0340: each sends the Papyrus event to the trigger's scripts and relays it to its
		// aliases, +9E3580), slot 1 of each sink's vtable: a friend's stand-in in a shared trigger is not sent to its scripts
		// (TriggerRules::DropStandInEvent), so the friend's word is the trigger's one source here. Any other reference's
		// event, and any other trigger's, goes on to the game's own sink. Our player's own walk in is judged here too
		// (OurWalk), before the scripts hear of it. On whichever thread the trigger's update runs.
		bool IsOurPlayer(const RE::TESObjectREFR* a_ref);
		bool OurWalk(RE::TESObjectREFR* a_trigger);  // whether the trigger's scripts are to have it

		template <class E>
		struct StandInTriggerHook
		{
			static RE::BSEventNotifyControl Thunk(RE::BSTEventSink<E>* a_this, const E* a_event, RE::BSTEventSource<E>* a_source)
			{
				if (a_event && a_event->caster && a_event->target && RemotePlayers::AnyStandIn() && RemotePlayers::IsStandInId(a_event->target->GetFormID()) &&
					TriggerRules::DropStandInEvent(true, TriggerClassOf(a_event->caster.get()), Sharing())) {
					++triggerCounts.dropped;
					return RE::BSEventNotifyControl::kContinue;
				}
				if constexpr (std::is_same_v<E, RE::TESTriggerEnterEvent>) {
					if (a_event && a_event->caster && IsOurPlayer(a_event->target.get()) && !OurWalk(a_event->caster.get())) {
						return RE::BSEventNotifyControl::kContinue;  // a friend's walk started it here just now
					}
				}
				return Original(a_this, a_event, a_source);
			}
			static inline RE::BSEventNotifyControl (*Original)(RE::BSTEventSink<E>*, const E*, RE::BSTEventSource<E>*) = nullptr;
		};

		template <class E>
		bool HookTriggerSink(RE::SkyrimVM* a_vm, std::string_view a_what)
		{
			const auto sink = static_cast<RE::BSTEventSink<E>*>(a_vm);
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(sink);
			return VtableHook::Slot(vtable, 0x1, StandInTriggerHook<E>::Thunk, StandInTriggerHook<E>::Original, "World"sv, a_what);
		}

		// A script event with a_actor as the one who did it, sent to a_ref's scripts and relayed to its aliases, as the game's
		// own sinks do (a trigger's at +9E01A0: SendEvent, then RelayEvent +9E3580). The script machine copies the argument as it
		// sends (the game's sink passes one on its stack), so it is ours to keep.
		bool SendTo(RE::TESObjectREFR* a_ref, std::string_view a_event, RE::TESObjectREFR* a_actor)
		{
			using namespace RE::BSScript;
			const auto skyrimVM = RE::SkyrimVM::GetSingleton();
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!skyrimVM || !policy || !a_ref || !a_actor) {
				return false;
			}
			const auto handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
			if (handle == policy->EmptyHandle()) {
				return false;
			}
			RE::BSFixedString                               name{ a_event.data() };
			RE::FunctionArguments<RE::TESObjectREFR*> args{ std::move(a_actor) };
			skyrimVM->SendAndRelayEvent(handle, &name, &args, nullptr);
			return true;
		}

		// A friend's set-off, made here: OnTriggerEnter with a_actor as the one who walked in.
		bool SetOff(RE::TESObjectREFR* a_trigger, RE::TESObjectREFR* a_actor) { return SendTo(a_trigger, TriggerRules::ENTER_EVENT, a_actor); }


		// The game writes here (the lock, the open state, a stand-in's use) are the main thread's: each asserts it
		// (MainThread::Assert: off it, logged once and counted, `refs` offmain=).
		void NoteThread(std::string_view a_what)
		{
			MainThread::Assert(std::format("World: {}", a_what));
		}

		// Brings a loaded reference to the session's word; false when it is not loaded here (it waits).
		bool Apply(const RefState& a_word)
		{
			const auto ref = Find(a_word.refId);
			if (!ref || !ref->Is3DLoaded() || ref->IsDisabled() || ref->IsDeleted()) {
				return false;
			}
			const auto shares = RefRules::Of(FactsOf(ref));
			const auto read = RefRules::Shared(Read(ref), shares);
			const auto want = RefRules::WithoutKeyLock(a_word, book.Known(a_word.refId).value_or(a_word).lockLevel, read.lockLevel);
			if (!want.Says()) {
				++counts.same;
				return true;
			}
			const auto whole = RefRules::Plan(want, read);
			const auto change = late.Holds(want.refId) ? RefRules::Gently(whole) : whole;
			const bool all = change == whole;  // else the rest waits until our player has left the cell
			if (all) {
				// This world has it, from here on (its record): the parts such a reference shares.
				auto made = RefRules::Shared(want, shares);
				made.cell = WorldRecord::CellOf(ref);
				WorldRecord::Made(made);
			}
			if (!change.Any()) {
				counts.same += all ? 1 : 0;
				return all;
			}
			NoteThread("a door's lock or open state written");
			if (change.locked || change.level) {
				auto lock = ref->GetLock();
				if (!lock && change.locked.value_or(false)) {
					lock = ref->AddLock();
				}
				if (lock) {
					if (change.level) {
						lock->baseLevel = RefRules::BaseOfLevel(*change.level);
						lock->flags.reset(RE::REFR_LOCK::Flag::kLeveled);
					}
					if (change.locked) {
						lock->SetLocked(*change.locked);
					}
					ref->AddLockChange();  // kept in this game's save, as a lock Papyrus changes is
				}
			}
			if (change.open) {
				RE::BGSOpenCloseForm::SetOpenState(ref, *change.open, false);
			}
			++counts.applied;
			logs::info("World: {:08X} ({}) brought to the session's word:{}{}{}", ref->GetFormID(), RefRules::KindName(FactsOf(ref)),
				change.open ? (*change.open ? " opened" : " closed") : "", change.locked ? (*change.locked ? " locked" : " unlocked") : "",
				change.level ? std::format(" level {}", *change.level) : "");
			return all;
		}

		// ---- what a use did: the game side of UseRules ----

		UseRules::ItemKind KindOf(const RE::TESForm* a_form)
		{
			using Kind = UseRules::ItemKind;
			switch (a_form ? a_form->GetFormType() : RE::FormType::None) {
			case RE::FormType::Misc:
				return Kind::kMisc;
			case RE::FormType::KeyMaster:
				return Kind::kKey;
			case RE::FormType::SoulGem:
				return Kind::kSoulGem;
			case RE::FormType::Book:
				return Kind::kBook;
			case RE::FormType::Ingredient:
				return Kind::kIngredient;
			case RE::FormType::AlchemyItem:
				return Kind::kPotion;
			case RE::FormType::Weapon:
			case RE::FormType::Armor:
			case RE::FormType::Ammo:
				return Kind::kGear;
			case RE::FormType::Scroll:
			case RE::FormType::Light:
				return Kind::kEquippable;
			default:
				return Kind::kNotItem;
			}
		}

		// How many of a_base our player holds now.
		std::int64_t Held(RE::TESObjectREFR* a_holder, RE::TESBoundObject* a_base)
		{
			if (!a_holder || !a_base) {
				return 0;
			}
			const auto counts = a_holder->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == a_base; });
			const auto it = counts.find(a_base);
			return it != counts.end() ? it->second : 0;
		}

		// The forms a reference's Papyrus scripts name in their variables (properties' too): each one an item, a list of
		// forms (each of them), or a reference alias (the base of the reference it holds); arrays of them as well. What a
		// mechanism's script may check its user for (a claw door's claw, a keyhole's key). At most 64 forms.
		// a_only: of these variables alone, by their script's type, both in small letters.
		using Variables = std::unordered_map<std::string, std::set<std::string>>;
		std::vector<RE::TESForm*> ScriptForms(RE::TESObjectREFR* a_ref, const Variables* a_only = nullptr)
		{
			using namespace RE::BSScript;
			std::vector<RE::TESForm*> out;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!a_ref || !policy) {
				return out;
			}
			constexpr std::size_t MAX_FORMS = 64;
			const auto add = [&](RE::TESForm* a_form) {
				if (a_form && out.size() < MAX_FORMS && std::ranges::find(out, a_form) == out.end()) {
					out.push_back(a_form);
				}
			};
			constexpr RE::FormType ITEM_TYPES[] = { RE::FormType::Misc, RE::FormType::KeyMaster, RE::FormType::SoulGem, RE::FormType::Book,
				RE::FormType::Ingredient, RE::FormType::AlchemyItem, RE::FormType::Weapon, RE::FormType::Armor, RE::FormType::Ammo,
				RE::FormType::Scroll, RE::FormType::Light };
			// One script object a variable holds: an item, a list, or an alias's reference's base.
			const auto take = [&](const RE::BSTSmartPointer<Object>& a_object) {
				if (!a_object) {
					return;
				}
				const auto handle = a_object->GetHandle();
				for (const auto type : ITEM_TYPES) {
					if (policy->HandleIsType(static_cast<RE::VMTypeID>(type), handle)) {
						add(policy->GetObjectForHandle(type, handle));
						return;
					}
				}
				if (policy->HandleIsType(static_cast<RE::VMTypeID>(RE::FormType::FormList), handle)) {
					if (const auto list = policy->GetObjectForHandle(RE::FormType::FormList, handle); list && list->Is(RE::FormType::FormList)) {
						const auto flst = static_cast<RE::BGSListForm*>(list);
						for (const auto form : flst->forms) {
							add(form);
						}
						if (flst->scriptAddedTempForms) {
							for (const auto id : *flst->scriptAddedTempForms) {
								add(RE::TESForm::LookupByID(id));
							}
						}
					}
					return;
				}
				if (policy->HandleIsType(RE::BGSRefAlias::VMTYPEID, handle)) {
					const auto alias = static_cast<RE::BGSRefAlias*>(policy->GetObjectForHandle(RE::BGSRefAlias::VMTYPEID, handle));
					const auto held = alias ? alias->GetReference() : nullptr;
					add(held ? held->GetBaseObject() : nullptr);
				}
			};
			const auto handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto it = vm->attachedScripts.find(handle);
			if (it == vm->attachedScripts.end()) {
				return out;
			}
			for (const auto& script : it->second) {
				const auto object = script.get();
				const auto type = object ? object->GetTypeInfo() : nullptr;
				const auto vars = type ? type->GetVariableIter() : nullptr;
				const std::set<std::string>* only = nullptr;
				if (a_only) {
					const auto of = type && type->GetName() ? a_only->find(PexRead::Lowered(type->GetName())) : a_only->end();
					if (of == a_only->end()) {
						continue;
					}
					only = &of->second;
				}
				for (std::uint32_t i = 0; vars && i < type->GetNumVariables(); ++i) {
					if (only && !only->contains(PexRead::Lowered(vars[i].name.c_str()))) {
						continue;
					}
					const auto value = object->GetVariable(vars[i].name);
					if (!value) {
						continue;
					}
					if (value->IsObject()) {
						take(value->GetObject());
					} else if (value->IsObjectArray()) {
						if (const auto array = value->GetArray()) {
							for (std::uint32_t k = 0; k < array->size() && k < MAX_FORMS; ++k) {
								if ((*array)[k].IsObject()) {
									take((*array)[k].GetObject());
								}
							}
						}
					}
				}
			}
			return out;
		}

		// The variables of a script's type that name what it takes from whoever uses it (AltarScripts), read once.
		std::mutex                                             takesLock;
		std::unordered_map<std::string, std::set<std::string>> scriptTakes;
		std::set<std::string>                                  TakesOf(const std::string& a_type)
		{
			const auto key = PexRead::Lowered(a_type);
			{
				std::lock_guard guard{ takesLock };
				if (const auto it = scriptTakes.find(key); it != scriptTakes.end()) {
					return it->second;
				}
			}
			auto            takes = AltarScripts::Takes(key, [](std::string_view a_name) { return ScriptOf(a_name); });
			std::lock_guard guard{ takesLock };
			return scriptTakes.try_emplace(key, std::move(takes)).first->second;
		}

		// The variables of a script's type that lead to what it holds for the player (HeldScripts), read once.
		std::mutex                                                    heldLock;
		std::unordered_map<std::string, std::vector<HeldScripts::Path>> scriptHolds;
		std::unordered_map<std::string, HeldScripts::States>            scriptStands;
		std::vector<HeldScripts::Path>                                HoldsOf(const std::string& a_type)
		{
			const auto key = PexRead::Lowered(a_type);
			{
				std::lock_guard guard{ heldLock };
				if (const auto it = scriptHolds.find(key); it != scriptHolds.end()) {
					return it->second;
				}
			}
			auto            holds = HeldScripts::Of(key, [](std::string_view a_name) { return ScriptOf(a_name); });
			std::lock_guard guard{ heldLock };
			return scriptHolds.try_emplace(key, std::move(holds)).first->second;
		}

		// The switch of the game's own slot script (DLC2defaultSlottedItemActivatorScript) that lets it ask for an item and take none:
		// Apocrypha's scrye triggers are such.
		inline constexpr const char* LEAVES_ITEM = "::doesNotRemoveItem_var";

		// ... and which of its states is a full one's, which an empty one's.
		HeldScripts::States StandsOf(const std::string& a_type)
		{
			const auto key = PexRead::Lowered(a_type);
			{
				std::lock_guard guard{ heldLock };
				if (const auto it = scriptStands.find(key); it != scriptStands.end()) {
					return it->second;
				}
			}
			auto            stands = HeldScripts::StandsOf(key, [](std::string_view a_name) { return ScriptOf(a_name); });
			std::lock_guard guard{ heldLock };
			return scriptStands.try_emplace(key, std::move(stands)).first->second;
		}

		// The state a script bound to a_ref is in, in small letters, and whether it is set to leave the item with its user.
		struct SlotScript
		{
			std::string state;
			bool        leavesItem = false;
		};
		std::optional<SlotScript> BoundOf(RE::TESObjectREFR* a_ref, std::string_view a_type)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!a_ref || !policy) {
				return std::nullopt;
			}
			const auto          handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			if (const auto it = vm->attachedScripts.find(handle); it != vm->attachedScripts.end()) {
				for (const auto& script : it->second) {
					const auto type = script.get() ? script.get()->GetTypeInfo() : nullptr;
					if (type && type->GetName() && PexRead::Same(type->GetName(), a_type)) {
						const auto& state = script.get()->currentState;
						const auto  leaves = script.get()->GetVariable(RE::BSFixedString{ LEAVES_ITEM });
						return SlotScript{ .state = PexRead::Lowered(state.c_str() ? state.c_str() : ""), .leavesItem = leaves && leaves->IsBool() && leaves->GetBool() };
					}
				}
			}
			return std::nullopt;
		}

		// Whether a thing that holds an item is linked to a_ref: a portal's door, which its gem opens. The engine keeps with a reference
		// those that link to it (+167CF0, as they are read in). How such a one stands is nobody's word: each world's own script has it so
		// with its own item. A word kept of it from before that was so could shut a portal with somebody behind it.
		bool HeldLink(RE::TESObjectREFR* a_ref)
		{
			const auto children = a_ref ? a_ref->extraList.GetByType<RE::ExtraLinkedRefChildren>() : nullptr;
			if (!children) {
				return false;
			}
			std::vector<RE::NiPointer<RE::TESObjectREFR>> from;
			for (const auto& child : children->linkedChildren) {
				if (auto ref = child.refr.get()) {
					from.push_back(std::move(ref));
				}
			}
			return std::ranges::any_of(from, [](const auto& a_one) { return HeldAt(a_one.get()).has_value(); });
		}

		// What those variables name now, in the scripts bound to a_ref: a kind of item, or one certain thing (a reference, or the one a
		// quest's alias has), each of a list or an array of them too.
		struct HeldForm
		{
			RE::TESForm* base = nullptr;
			bool         certain = false;
		};
		std::vector<HeldForm> HeldForms(RE::TESObjectREFR* a_ref, const std::unordered_map<std::string, std::vector<HeldScripts::Path>>& a_paths)
		{
			using namespace RE::BSScript;
			std::vector<HeldForm> out;
			const auto            vm = Internal::VirtualMachine::GetSingleton();
			const auto            policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!a_ref || !policy) {
				return out;
			}
			constexpr std::size_t MAX_FORMS = 64;
			const auto            add = [&](RE::TESForm* a_form) {
                const auto ref = a_form ? a_form->As<RE::TESObjectREFR>() : nullptr;
                const auto base = ref ? ref->GetBaseObject() : a_form;
                if (base && out.size() < MAX_FORMS) {
                    out.push_back({ base, ref != nullptr });
                }
			};
			const auto take = [&](const RE::BSTSmartPointer<Object>& a_object) {
				if (!a_object) {
					return;
				}
				const auto handle = a_object->GetHandle();
				if (policy->HandleIsType(RE::BGSRefAlias::VMTYPEID, handle)) {
					const auto alias = static_cast<RE::BGSRefAlias*>(policy->GetObjectForHandle(RE::BGSRefAlias::VMTYPEID, handle));
					add(alias ? alias->GetReference() : nullptr);
					return;
				}
				constexpr RE::FormType TYPES[] = { RE::FormType::Reference, RE::FormType::FormList, RE::FormType::Misc, RE::FormType::KeyMaster, RE::FormType::SoulGem,
					RE::FormType::Book, RE::FormType::Ingredient, RE::FormType::AlchemyItem, RE::FormType::Weapon, RE::FormType::Armor, RE::FormType::Ammo,
					RE::FormType::Scroll, RE::FormType::Light };
				for (const auto type : TYPES) {
					if (!policy->HandleIsType(static_cast<RE::VMTypeID>(type), handle)) {
						continue;
					}
					const auto form = policy->GetObjectForHandle(type, handle);
					if (const auto list = form ? form->As<RE::BGSListForm>() : nullptr) {
						for (const auto one : list->forms) {
							add(one);
						}
					} else {
						add(form);
					}
					return;
				}
			};
			const auto handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto it = vm->attachedScripts.find(handle);
			if (it == vm->attachedScripts.end()) {
				return out;
			}
			// The script the code takes a variable for: another on the same thing (a quest's own, where the variable is of any quest's type).
			const auto as = [&](const Object* a_object, std::string_view a_type) -> const Object* {
				const auto on = a_object ? vm->attachedScripts.find(a_object->GetHandle()) : vm->attachedScripts.end();
				if (on == vm->attachedScripts.end()) {
					return nullptr;
				}
				for (const auto& script : on->second) {
					const ObjectTypeInfo* type = script.get() ? script.get()->GetTypeInfo() : nullptr;
					for (; type; type = type->GetParent()) {
						if (type->GetName() && PexRead::Same(type->GetName(), a_type)) {
							return script.get();
						}
					}
				}
				return nullptr;
			};
			for (const auto& script : it->second) {
				const auto type = script.get() ? script.get()->GetTypeInfo() : nullptr;
				const auto of = type && type->GetName() ? a_paths.find(PexRead::Lowered(type->GetName())) : a_paths.end();
				if (of == a_paths.end()) {
					continue;
				}
				for (const auto& path : of->second) {
					const Object*   object = script.get();
					const Variable* value = nullptr;
					std::string     cast;
					for (const auto& step : path) {
						object = !value ? object : value->IsObject() ? value->GetObject().get() : nullptr;
						object = cast.empty() ? object : as(object, cast);
						const auto [name, to] = HeldScripts::StepOf(step);
						cast = to;
						value = object ? object->GetVariable(RE::BSFixedString{ name }) : nullptr;
						if (!value) {
							break;
						}
					}
					if (value && value->IsObject()) {
						take(value->GetObject());
					} else if (const auto array = value && value->IsObjectArray() ? value->GetArray() : nullptr) {
						for (std::uint32_t k = 0; k < array->size() && k < MAX_FORMS; ++k) {
							if ((*array)[k].IsObject()) {
								take((*array)[k].GetObject());
							}
						}
					}
				}
			}
			return out;
		}

		// What our player's use of a_ref lends: the items its scripts name that our player holds (UseRules::PickLent).
		// ... and says it holds of what the altars it reaches take.
		// Not what a_ref holds an item of its own for (Held): each world lays its own.
		UseRules::LendPick LendFor(RE::TESObjectREFR* a_ref, const std::vector<Altars::Place>& a_altars, const std::optional<Held::Place>& a_held)
		{
			std::vector<UseRules::Named> named;
			for (const auto& altar : a_altars) {
				for (const auto id : altar.named) {
					named.push_back({ id, UseRules::ItemKind::kGear, Held(Player(), RE::TESForm::LookupByID<RE::TESBoundObject>(id)) });
				}
			}
			for (const auto form : ScriptForms(a_ref)) {
				const auto kind = KindOf(form);
				if (kind == UseRules::ItemKind::kNotItem || !RefRules::Shareable(form->GetFormID())) {
					continue;  // not an item, or one made as the game ran (no other game has it)
				}
				if (a_held && std::ranges::find(a_held->bases, form->GetFormID()) != a_held->bases.end()) {
					continue;
				}
				named.push_back({ form->GetFormID(), kind, Held(Player(), form->As<RE::TESBoundObject>()) });
			}
			return UseRules::PickLent(named);
		}

		// A friend's lent items, given to their stand-in and to our player for the stand-in's use here (taken back by Loans).
		// The loan is in the book before the item is given: what hears our player get it (a quest's rewards) asks LentToUs.
		void Lend(RE::Actor* a_standIn, const std::vector<Protocol::LentItem>& a_items)
		{
			std::vector<Protocol::LentItem> given;
			for (const auto& item : a_items) {
				const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(item.base);
				if (!base || !UseRules::Lendable(KindOf(base))) {
					continue;  // checked again here: a session's word never makes a stand-in hold a weapon
				}
				ActionLog::Did("give an item to", a_standIn);
				a_standIn->AddObjectToContainer(base, nullptr, item.count, nullptr);
				given.push_back(item);
				if (const auto player = Player()) {
					loans.LentToUs(item, Held(player, base), Clock::now());
					ActionLog::Did("give an item to", player);
					player->AddObjectToContainer(base, nullptr, item.count, nullptr);
					useCounts.lentHere += item.count;
				}
				useCounts.lentHere += item.count;
			}
			if (!given.empty()) {
				loans.Lent(a_standIn->GetFormID(), given, Clock::now());
			}
		}

		// Set while a loan is taken back: its removal is told by the container event as any other is, in the same call.
		thread_local bool takingBack = false;

		void TakeBack(const std::vector<UseRules::Loan>& a_loans)
		{
			for (const auto& loan : a_loans) {
				const auto standIn = RE::TESForm::LookupByID<RE::TESObjectREFR>(loan.standIn);
				const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(loan.base);
				if (!standIn || !base || standIn->IsDeleted()) {
					useCounts.lentGone += loan.count;
					continue;
				}
				const auto back = UseRules::Loans::Back(loan, Held(standIn, base));
				if (back > 0) {
					NoteThread("an item lent for a friend's use taken back");
					takingBack = true;
					ActionLog::Did("take an item from", standIn);
					standIn->RemoveItem(base, back, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
					RE::SendUIMessage::SendInventoryUpdateMessage(standIn, nullptr);  // as Papyrus' RemoveItem: a menu open on it makes its rows anew
					takingBack = false;
				}
				useCounts.lentBack += static_cast<std::uint64_t>(back);
				useCounts.lentGone += loan.count - static_cast<std::uint64_t>(back);
			}
		}

		// A stand-in's move of an item it holds on loan (the container event's sink queues it; the tick or the save
		// message reads it): the stand-in's run of the mechanism's script handed it on.
		struct LentMove
		{
			std::uint32_t standIn = 0;
			std::uint32_t base = 0;
			std::uint32_t count = 0;
			std::uint32_t to = 0;       // the holder it went into; 0 for none
			bool          placed = false;  // to none, as a reference placed in the world (a drop)
			bool          booked = false;  // our player's: every one of count was lent, and is out of the book already
		};
		std::mutex            movesLock;
		std::vector<LentMove> lentMoves;  // under movesLock
		UseRules::HandPuts    handPuts;   // under movesLock: the lent items our player put in holders by hand
		constexpr std::size_t MAX_LENT_MOVES = 256;

		// Up to a_count of a_base out of a_holder's inventory here, to nobody: how many there were.
		std::int32_t TakeOut(std::uint32_t a_holder, std::uint32_t a_base, std::uint32_t a_count)
		{
			const auto holder = Find(a_holder);
			const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(a_base);
			const auto n = static_cast<std::int32_t>(std::clamp<std::int64_t>(Held(holder, base), 0, a_count));
			if (n > 0) {
				NoteThread("a lent item taken back out of the holder it went into");
				ActionLog::Did("take an item from", holder);
				holder->RemoveItem(base, n, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
				RE::SendUIMessage::SendInventoryUpdateMessage(holder, nullptr);  // as Papyrus' RemoveItem: a menu open on it makes its rows anew
				useCounts.lentUndone += static_cast<std::uint64_t>(n);
			}
			return n;
		}

		// Each lent item a stand-in's run handed on, out of the loans (not taken back from the stand-in later), and
		// taken back out of the holder it went into when that holder's moves are the session's: the user's game says its
		// own move there through loot sync, so the holder here gets it from there (UseRules::LentWent).
		// a_all (a save, the session's end): those our player put in by hand come out even while a menu shows their holder,
		// as a script's removal from an open container does (a container's own script sorting what is put in it).
		void ReadLentMoves(bool a_all = false)
		{
			std::vector<LentMove>                moves;
			std::vector<UseRules::HandPuts::Put> byHand;
			std::vector<std::uint32_t>           holders;  // of them, those no menu shows now: the others wait
			{
				std::lock_guard guard{ movesLock };
				moves = std::exchange(lentMoves, {});
				if (a_all) {
					byHand = handPuts.All();
				} else {
					holders = handPuts.Holders();
				}
			}
			if (!holders.empty()) {
				// The UI is asked with no lock held: its own thread tells the sinks of a move, and they take this one.
				std::erase_if(holders, [](std::uint32_t a_holder) { return LootSync::MenuShows(a_holder); });
				std::lock_guard guard{ movesLock };
				byHand = handPuts.Due([&](std::uint32_t a_holder) { return std::ranges::find(holders, a_holder) == holders.end(); });
			}
			for (const auto& put : byHand) {
				const auto undone = TakeOut(put.holder, put.base, put.count);
				logs::info("World: {} lent {:08X} our player put in {:08X} by hand: {} taken out of it again (a loan leaves no copy)", put.count, put.base, put.holder, undone);
			}
			for (const auto& move : moves) {
				const auto lent = move.booked ? move.count : loans.Moved(move.standIn, move.base, move.count);
				if (lent == 0) {
					continue;  // the stand-in's own item of that base, or a loan already taken back
				}
				useCounts.lentMoved += lent;
				const auto went = move.to == 0 ? (move.placed ? UseRules::LentWent::kDropped : UseRules::LentWent::kUsedUp) :
				                  LootSync::SharesPut(move.to, move.base) ? UseRules::LentWent::kSharedHolder :
				                                                             UseRules::LentWent::kOwnHolder;
				std::int32_t undone = 0;
				if (UseRules::TakeOutOfHolder(went)) {
					undone = TakeOut(move.to, move.base, lent);
				}
				logs::info("World: {} lent {:08X} handed on by {} {:08X}'s use: {}{}{}", lent, move.base, move.booked ? "a script from our player" : "the stand-in", move.standIn, UseRules::LentWentName(went),
					move.to != 0 ? std::format(" {:08X}", move.to) : std::string{},
					UseRules::TakeOutOfHolder(went) ? std::format("; {} taken back out of it (the user's own put comes by loot)", undone) : std::string{});
			}
		}

		// Whether an animation event on a_ref can be a use's effect: an activator's or a movable static's (a claw door, a
		// pillar, a gate built as one), or the used mechanism's own; not a reference whose open state is shared as a
		// door's (its animation follows its open state in every game), nor an actor's (they have their own vtable).
		bool AnimEffectOf(RE::TESObjectREFR* a_ref)
		{
			const auto base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base || a_ref->IsDeleted()) {
				return false;
			}
			const auto shares = RefRules::Of(FactsOf(a_ref));
			if (shares.open && RefRules::OpenOf(static_cast<int>(RE::BGSOpenCloseForm::GetOpenState(a_ref))) != RefState::kUnknown) {
				return false;
			}
			const auto type = base->GetFormType();
			return type == RE::FormType::Activator || type == RE::FormType::MovableStatic;
		}

		// What a_ref is, for its enabling or disabling as a use's effect (UseRules::EnableSays): a placed reference of a
		// plugin that is not an actor (NPC sync's) nor our player is fixed (a wall, a bridge, a light that can't be
		// carried) or carryable (an item, a light that can be: only its enabling is an effect, its disabling is most often
		// a pickup, loot's and drops').
		UseRules::Placed PlacedOf(RE::TESObjectREFR* a_ref)
		{
			const auto base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base || a_ref == Player() || !RefRules::Shareable(a_ref->GetFormID()) || a_ref->IsDeleted() || a_ref->Is(RE::FormType::ActorCharacter)) {
				return UseRules::Placed::kNot;
			}
			if (const auto light = base->As<RE::TESObjectLIGH>()) {
				return light->CanBeCarried() ? UseRules::Placed::kCarryable : UseRules::Placed::kFixed;
			}
			const bool item = KindOf(base) != UseRules::ItemKind::kNotItem || base->Is(RE::FormType::Note) || base->Is(RE::FormType::Apparatus);
			return item ? UseRules::Placed::kCarryable : UseRules::Placed::kFixed;
		}

		// The references within a use's reach of a_mechanism whose enabling can be an effect, each enabled or not (as
		// the sink reads them at a use, and every scan of a watched use does).
		std::vector<std::pair<std::uint32_t, bool>> EnableReads(RE::TESObjectREFR* a_mechanism)
		{
			std::vector<std::pair<std::uint32_t, bool>> out;
			const auto tes = RE::TES::GetSingleton();
			if (!tes || !a_mechanism || !(a_mechanism->Is3DLoaded() || TriggerHere(a_mechanism))) {  // a trigger box has no 3D
				return out;
			}
			tes->ForEachReferenceInRange(a_mechanism, UseRules::EFFECT_REACH, [&](RE::TESObjectREFR* a_ref) {
				if (PlacedOf(a_ref) != UseRules::Placed::kNot && Distance(a_mechanism, a_ref) >= 0.0f) {
					out.emplace_back(a_ref->GetFormID(), a_ref->IsDisabled());
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return out;
		}

		// Whether a quest holds it in an alias: what a use did to it is that quest's own to bring about (docs/DESIGN.md, "What a
		// use did").
		bool QuestHolds(RE::TESObjectREFR* a_ref)
		{
			const auto held = a_ref ? a_ref->extraList.GetByType<RE::ExtraAliasInstanceArray>() : nullptr;
			if (!held) {
				return false;
			}
			RE::BSReadLockGuard guard{ held->lock };
			return !held->aliases.empty();
		}

		// ... and so what a use did to it is remembered nowhere (UseRules::KEPT_THOUGH_HELD: but for a few, while their quest needs them).
		bool Unkept(RE::TESObjectREFR* a_ref, std::uint8_t a_what)
		{
			if (!QuestHolds(a_ref)) {
				return false;
			}
			const auto row = UseRules::KeptBy(a_ref->GetFormID(), a_what);
			return !row || !QuestSync::RunsWithNone(row->quest, row->ends);
		}

		// This world has it so now: it goes in the world's record, and no older word on it waits. A quest's is remembered nowhere.
		void Stands(const Protocol::UseMark& a_mark, bool a_quest)
		{
			waitingMarks.Drop(a_mark);
			pieceSays.Drop(a_mark);
			pieceWatch.Set(a_mark);
			if (!a_mark.event.empty()) {
				pieceWatch.Live(a_mark.ref);
			}
			if (a_mark.on != Protocol::UseMark::kUnknown) {
				lateMarks.Drop(a_mark.ref);
				pieceFlips.Used(a_mark.ref);
			}
			if (a_quest) {
				WorldRecord::Drop(a_mark);
			} else {
				WorldRecord::Made(a_mark);
			}
		}

		// What our player's use did here, to be said to the others.
		bool Did(std::uint32_t a_seq, RE::TESObjectREFR* a_ref, std::uint8_t a_what, std::string_view a_event, Clock::time_point a_at)
		{
			Protocol::UseEffect effect{ .ref = a_ref->GetFormID(), .what = a_what };
			effect.event = std::string{ a_event.substr(0, Protocol::MAX_ANIM_EVENT) };
			effect.cell = WorldRecord::CellOf(a_ref);
			effect.quest = Unkept(a_ref, a_what) || HeldLink(a_ref);
			if (!capture.Add(a_seq, effect.ref, a_what, a_event, a_at, effect.cell, effect.quest)) {
				return false;
			}
			if (capture.Told(a_seq) != UseRules::Capture::Tells::kYes) {
				return true;  // remembered once it is known that it is said (DecideHeld), or never
			}
			const auto mark = Protocol::MarkOf(effect);
			ownChanges.Note(mark, Clock::now());
			Stands(mark, effect.quest);
			return true;
		}

		// Our player's uses of things that hold an item: one that kept nothing (a pedestal that hands the cube straight back) did what
		// any mechanism does, and that is said and remembered. After one that kept or gave something each world's own script does it.
		void DecideHeld()
		{
			for (const auto& use : capture.Waiting()) {
				const auto kept = Held::Kept(use.mechanism, use.start);
				if (!kept) {
					continue;
				}
				const auto effects = capture.Decide(use.seq, !*kept);
				for (const auto& effect : effects) {
					const auto mark = Protocol::MarkOf(effect);
					ownChanges.Note(mark, Clock::now());
					Stands(mark, effect.quest);
				}
				logs::info("World: use {} of {:08X} {}", use.seq, use.mechanism,
					*kept ? "changed what it holds: each game's own script does what follows" : std::format("left it as it was: {} effect(s) near it said", effects.size()));
			}
		}

		// An animation a use played in another game, played here: the hook passes it on as no use's of this game. Whether the
		// graph took it.
		bool PlayHere(RE::TESObjectREFR* ref, const Protocol::UseEffect& effect)
		{
			making = true;
			ActionLog::Often("animation event to", ref);
			const bool taken = ref->NotifyAnimationGraph(RE::BSFixedString{ effect.event.c_str() });
			making = false;
			animRing.Add(effect.ref, effect.event, true, Clock::now());
			return taken;
		}

		// A friend's use's effect on what is not loaded here: made once it is, and owed to the host's world until then.
		void Later(const Protocol::UseEffect& a_effect)
		{
			const auto mark = Protocol::MarkOf(a_effect);
			if (mark.on != Protocol::UseMark::kUnknown) {
				pieceFlips.Used(mark.ref);
			}
			if (a_effect.quest) {
				waitingMarks.Drop(mark);  // the quest's own to bring about: an older word on it is true no more
				WorldRecord::Drop(mark);
			} else {
				WorldRecord::Owe(mark);
				(void)waitingMarks.Add(mark);
			}
		}

		// The tick time the newest use's watch began at: animation events read before it were caught only because the
		// activate event's sink began listening (counted as early).
		Clock::time_point lastBegunAt{};

		// Whether a kept animation can be played on it.
		bool Plays(RE::TESObjectREFR* a_ref) { return AnimEffectOf(a_ref) || RefRules::Of(FactsOf(a_ref)).use; }

		// A kept piece came to this with no use of ours: this world's word on it now, and the session's.
		void PieceChanged(RE::TESObjectREFR* a_ref, Protocol::UseEffect a_effect, bool a_session, Clock::time_point a_now)
		{
			a_effect.cell = WorldRecord::CellOf(a_ref);
			a_effect.quest = Unkept(a_ref, a_effect.what);
			Stands(Protocol::MarkOf(a_effect), a_effect.quest);
			logs::info("World: {:08X}, which a use moved before, {} now", a_effect.ref,
				a_effect.what == Protocol::UseEffect::kAnim ? std::format("played '{}'", a_effect.event) : a_effect.what == Protocol::UseEffect::kDisable ? "is disabled" : "is enabled");
			if (!a_session) {
				return;
			}
			if (a_effect.what != Protocol::UseEffect::kAnim) {
				if (!pieceFlips.Note(a_effect.ref, a_effect.what == Protocol::UseEffect::kDisable, UseRules::PieceFlips::By::kSelf, mirror.Listening(a_now), a_now)) {
					if (pieceFlips.Log(a_effect.ref)) {
						logs::warn("World: {:08X} is switched back and forth, here and by the session's word; not said any more until it rests", a_effect.ref);
					}
					return;
				}
				if (!pieceWatch.MaySay(a_effect.ref, WorldRecord::Hosts(), a_now)) {
					return;  // our own game's script as it loads, or against the session's word of just now
				}
			}
			pieceSays.Add(std::move(a_effect), a_now);
		}

		// The animation events read since the last frame: each to the ring, and, while our player's use is watched, to the
		// use whose mechanism is nearest in time and within reach. (The mirror's matches and repeats are read by the hook
		// itself, as each is sent.)
		void ReadNotes(bool a_session, Clock::time_point a_now)
		{
			auto read = TakeNotes();
			std::uint64_t dropped = 0;
			{
				std::lock_guard guard{ notesLock };
				dropped = std::exchange(notesDropped, 0);
			}
			if (dropped != 0) {
				logs::info("World: {} animation events read past {} in a frame were not read", dropped, MAX_NOTES);
			}
			if (read.empty()) {
				return;
			}
			const auto watched = capture.Watched(a_now);
			const auto ofUse = [&](const AnimNote& note, RE::TESObjectREFR* ref) {
				for (const auto& use : watched) {
					const auto mechanism = Find(use.mechanism);
					const auto distance = Distance(mechanism, ref);
					if (note.ref == use.mechanism || (distance >= 0.0f && distance <= UseRules::EFFECT_REACH && AnimEffectOf(ref))) {
						const bool did = Did(use.seq, ref, Protocol::UseEffect::kAnim, note.event, note.at);
						useCounts.early += did && note.at < lastBegunAt ? 1 : 0;
						return did;
					}
				}
				return false;
			};
			for (const auto& note : read) {
				++useCounts.notes;
				animRing.Add(note.ref, note.event, false, note.at);
				if ((watched.empty() && !followed.Has(note.ref)) || !RefRules::Shareable(note.ref)) {
					continue;
				}
				const auto ref = Find(note.ref);
				if (!ref || Traps::IsTrap(ref)) {
					continue;  // a trap's animation is its own word's (src/game/Traps.h), never a use's effect
				}
				if (ofUse(note, ref) || !pieceWatch.Settled(note.ref, note.at) || !Plays(ref)) {
					continue;
				}
				// A kept piece moved with no use of ours watched: by its own script, later. That runs here, so the same said by
				// another game is not made again, whether it is news to this world or not.
				pieceWatch.Live(note.ref);
				if (Protocol::UseEffect effect{ .ref = note.ref, .what = Protocol::UseEffect::kAnim, .event = note.event.substr(0, Protocol::MAX_ANIM_EVENT) };
					!WorldRecord::Has(Protocol::MarkOf(effect)).Says()) {
					PieceChanged(ref, std::move(effect), a_session, a_now);
				}
			}
		}

		// The kept pieces loaded here, read again: one that changed since, whoever switched it, is so in this world's record
		// and said to the session. (a_session: we are in one, and our world is the one it is in.)
		void FollowPieces(bool a_session, Clock::time_point a_now)
		{
			std::unordered_set<std::uint32_t> here;
			pieceWatch.Begin();
			for (const auto& piece : WorldRecord::PiecesHere()) {
				const auto ref = Find(piece.ref);
				const auto cell = ref ? ref->GetParentCell() : nullptr;
				if (!ref || ref->IsDeleted() || !cell || !cell->IsAttached() || Traps::IsTrap(ref)) {
					continue;
				}
				if (HeldLink(ref)) {
					auto all = piece;  // how it is switched too: a friend's record leaves that out of what it hands back
					all.on = Protocol::UseMark::kEnabled;
					WorldRecord::Drop(all);
					waitingMarks.Forget(piece.ref);
					continue;
				}
				here.insert(piece.ref);
				const auto waits = waitingMarks.Find(piece.ref);
				const bool disabled = ref->IsDisabled();
				if ((waits && waits->on != Protocol::UseMark::kUnknown) || mirror.Awaits(piece.ref)) {
					(void)pieceWatch.Read(piece.ref, disabled, Protocol::UseMark::kUnknown, a_now);  // it is to be switched here yet
					continue;
				}
				if (!pieceWatch.Read(piece.ref, disabled, piece.on, a_now) || !UseRules::EnableSays(PlacedOf(ref), disabled) || WayBack::Opened(piece.ref)) {
					continue;
				}
				PieceChanged(ref, { .ref = piece.ref, .what = disabled ? Protocol::UseEffect::kDisable : Protocol::UseEffect::kEnable }, a_session, a_now);
			}
			pieceWatch.End();
			followed.Set(std::move(here));
			// Switched back and forth until it wasn't said any more, and at rest now: as it is in the host's world.
			const auto waitsFor = [](std::uint32_t a_ref) {
				const auto waits = waitingMarks.Find(a_ref);
				return waits && waits->on != Protocol::UseMark::kUnknown;
			};
			for (const auto& [id, disabled] : pieceFlips.Rested(a_now, waitsFor)) {
				if (!a_session || !WorldRecord::Hosts()) {
					continue;
				}
				const auto ref = Find(id);
				logs::info("World: {:08X}, switched back and forth before, rests {}; said so", id, disabled ? "disabled" : "enabled");
				pieceSays.Add({ .ref = id, .what = disabled ? Protocol::UseEffect::kDisable : Protocol::UseEffect::kEnable, .cell = WorldRecord::CellOf(ref), .quest = Unkept(ref, disabled ? Protocol::UseEffect::kDisable : Protocol::UseEffect::kEnable) }, a_now);
			}
		}

		// The references near each watched use, enabled or not: a change since the last read (the sink's at the use, then
		// each scan's) is that use's effect, when its kind says it (UseRules::EnableSays). One whose enable parent changed
		// too follows its parent (the engine moves it), so only the parent is said.
		void ScanEnables(Clock::time_point a_now)
		{
			const auto watched = capture.Watched(a_now);
			if (watched.empty()) {
				enables.Clear();
				return;
			}
			struct Change
			{
				std::uint32_t      seq;
				RE::TESObjectREFR* ref;
				bool               disabled;
			};
			std::vector<Change> changed;
			enables.BeginScan();
			for (const auto& use : watched) {
				for (const auto& [id, disabled] : EnableReads(Find(use.mechanism))) {
					if (enables.Seen(id, disabled)) {
						if (const auto ref = Find(id)) {
							changed.push_back({ use.seq, ref, disabled });
						}
					}
				}
			}
			enables.EndScan();
			for (const auto& change : changed) {
				const auto parent = change.ref->extraList.GetByType<RE::ExtraEnableStateParent>();
				const auto parentRef = parent ? parent->parent.get() : RE::NiPointer<RE::TESObjectREFR>{};
				if (parentRef && std::ranges::any_of(changed, [&](const Change& a_c) { return a_c.ref == parentRef.get(); })) {
					continue;
				}
				if (!UseRules::EnableSays(PlacedOf(change.ref), change.disabled)) {
					continue;  // a carryable item gone: a pickup, loot's and drops'
				}
				if (WayBack::Opened(change.ref->GetFormID())) {
					continue;  // our player let out by this game: not the use's doing, and a friend's own wall stands
				}
				if (Traps::IsTrap(change.ref)) {
					continue;  // a trap disabled (a magic trap's gem, a breakaway floor): its own word's
				}
				Did(change.seq, change.ref, change.disabled ? Protocol::UseEffect::kDisable : Protocol::UseEffect::kEnable, {}, a_now);
			}
		}

		// A friend's use's effects that are due: made here, each where this game's own run of the use did not.
		void MakeEffects(Clock::time_point a_now)
		{
			std::vector<UseRules::Mirror::Make> due;
			std::erase_if(heldForRide, [&](const auto& a_held) {
				const auto ref = Find(a_held.first.effect.ref);
				if (ref && Riding::HoldForOurRide(ref, "a friend's use disables")) {
					if (a_now - a_held.second < RIDE_HOLD_MOST) {
						return false;
					}
					logs::warn("World: player {}'s use {} disables {:08X}, which our player still rides after {} s: not disabled here", a_held.first.player,
						a_held.first.seq, a_held.first.effect.ref, std::chrono::duration_cast<std::chrono::seconds>(RIDE_HOLD_MOST).count());
					return true;
				}
				due.push_back(a_held.first);
				return true;
			});
			for (auto& make : mirror.Due(a_now)) {
				due.push_back(std::move(make));
			}
			for (const auto& effect : mirror.TakeMatched()) {
				Stands(Protocol::MarkOf(effect), effect.quest || Unkept(Find(effect.ref), effect.what) || HeldLink(Find(effect.ref)));
			}
			for (const auto& make : due) {
				const auto& effect = make.effect;
				const auto  ref = Find(effect.ref);
				const auto  cell = ref ? ref->GetParentCell() : nullptr;
				if (!ref || ref->IsDeleted() || !cell || !cell->IsAttached()) {
					++useCounts.unloaded;
					Later(effect);
					continue;
				}
				const auto mark = Protocol::MarkOf(effect);
				const bool quest = effect.quest || Unkept(ref, effect.what) || HeldLink(ref);
				if (Traps::IsTrap(ref)) {
					++useCounts.refusedKind;  // a trap is made by its own word (src/game/Traps.h), never by a use's effect
					continue;
				}
				if (effect.what == Protocol::UseEffect::kAnim) {
					if (!ref->Is3DLoaded() || ref->IsDisabled()) {
						++useCounts.unloaded;
						Later(effect);
						continue;
					}
					NoteThread("a friend's use's animation played");
					mirror.Made(effect.ref, effect.event, a_now);  // before it is sent: a repeat racing it is held back too
					const bool taken = PlayHere(ref, effect);
					if (!taken) {
						mirror.Unmade(effect.ref, effect.event);  // nothing played: nothing to hold back
						(void)refusedPlays.Refused(effect.ref, a_now);
						Later(effect);  // tried again, and an older word is true no more
					} else {
						Stands(mark, quest);
					}
					++useCounts.made;
					logs::info("World: player {}'s use {} played {:08X}'s '{}' in their game; played here{}", make.player, make.seq, effect.ref, effect.event,
						taken ? "" : " (its graph did not take it)");
					continue;
				}
				const bool wantDisabled = effect.what == Protocol::UseEffect::kDisable;
				if (!UseRules::EnableSays(PlacedOf(ref), wantDisabled)) {
					++useCounts.refusedKind;  // checked again here: a session's word never takes away an item lying here
					continue;
				}
				if (ref->IsDisabled() == wantDisabled) {
					++useCounts.already;
					Stands(mark, quest);
					continue;
				}
				if (wantDisabled && Riding::HoldForOurRide(ref, "a friend's use disables")) {
					heldForRide.emplace_back(make, a_now);
					continue;
				}
				NoteThread("a friend's use's enable or disable made");
				if (wantDisabled) {
					ActionLog::Did("disable", ref);
					ref->Disable();
				} else {
					ref->Enable(false);
				}
				Stands(mark, quest);
				++useCounts.made;
				logs::info("World: player {}'s use {} {} {:08X} in their game; {} here", make.player, make.seq, wantDisabled ? "disabled" : "enabled", effect.ref,
					wantDisabled ? "disabled" : "enabled");
			}
		}

		// The session's last word on a piece, made here as far as it goes now: the parts still to be made.
		Protocol::UseMark TryMark(Protocol::UseMark a_mark, Clock::time_point a_now)
		{
			const auto ref = Find(a_mark.ref);
			const auto cell = ref ? ref->GetParentCell() : nullptr;
			if (!ref || ref->IsDeleted() || !cell || !cell->IsAttached()) {
				refusedPlays.Over(a_mark.ref);
				return a_mark;
			}
			if (mirror.Awaits(a_mark.ref)) {
				return a_mark;
			}
			const auto cant = [&](const Protocol::UseMark& a_parts) {
				WorldRecord::Drop(a_parts);
				a_mark = Protocol::WithoutUseMark(a_mark, a_parts);
			};
			const auto made = [&](const Protocol::UseMark& a_parts) {
				WorldRecord::Made(a_parts);
				pieceWatch.Made(a_parts, a_now);
				if (a_parts.on != Protocol::UseMark::kUnknown) {
					(void)pieceFlips.Note(a_parts.ref, a_parts.on == Protocol::UseMark::kDisabled, UseRules::PieceFlips::By::kWord, mirror.Listening(a_now), a_now);
				}
				a_mark = Protocol::WithoutUseMark(a_mark, a_parts);
			};
			if (Traps::IsTrap(ref) || Unkept(ref, a_mark.on == Protocol::UseMark::kEnabled ? Protocol::UseEffect::kEnable : Protocol::UseEffect::kDisable) || HeldLink(ref)) {
				cant(a_mark);
				return a_mark;
			}
			if (auto part = a_mark; part.on != Protocol::UseMark::kUnknown) {
				part.event.clear();
				const bool wantDisabled = part.on == Protocol::UseMark::kDisabled;
				if (!UseRules::EnableSays(PlacedOf(ref), wantDisabled)) {
					cant(part);
				} else if (ref->IsDisabled() == wantDisabled) {
					made(part);
				} else if (lateMarks.Holds(part.ref) && PlacedOf(ref) == UseRules::Placed::kFixed) {
					// A wall put up or a bridge taken away under our player: once they have left the cell.
				} else if (wantDisabled && Riding::HoldForOurRide(ref, "the session's word disables")) {
					return a_mark;
				} else {
					NoteThread("a kept enable or disable made");
					if (wantDisabled) {
						ActionLog::Did("disable", ref);
						ref->Disable();
					} else {
						ref->Enable(false);
					}
					made(part);
					++useCounts.marksMade;
					logs::info("World: a use in the session {} {:08X} before; {} here now", wantDisabled ? "disabled" : "enabled", part.ref, wantDisabled ? "disabled" : "enabled");
				}
			}
			if (a_mark.event.empty() || ref->IsDisabled() || !ref->Is3DLoaded()) {
				return a_mark;  // an animation waits for what plays it
			}
			auto part = a_mark;
			part.on = Protocol::UseMark::kUnknown;
			if (!Plays(ref)) {
				cant(part);
				return a_mark;
			}
			if (!refusedPlays.May(part.ref, a_now)) {
				return a_mark;
			}
			if (HeldAt(ref)) {  // a use from before our player came, that handed the item back: by its own script (Held)
				const auto played = animRing.Of(part.ref);
				const auto how = Held::LateWord(part.ref, part.event,
					played.empty() ? std::nullopt : std::optional{ std::pair{ std::string_view{ played.back().event }, played.back().at } });
				if (how == HeldRules::Passes::Late::kWait) {
					return a_mark;
				}
				if (how == HeldRules::Passes::Late::kMade) {
					++useCounts.marksMade;
					made(part);
					return a_mark;
				}
			}
			NoteThread("a kept animation played");
			const bool taken = PlayHere(ref, { .ref = a_mark.ref, .event = a_mark.event });
			if (taken) {
				refusedPlays.Over(part.ref);
				++useCounts.marksMade;
				logs::info("World: a use in the session played {:08X}'s '{}' last; played here now", part.ref, part.event);
				made(part);
			} else if (const auto times = refusedPlays.Refused(part.ref, a_now); times == 1 || times == UseRules::RefusedPlays::TRIES) {
				logs::info("World: a use in the session played {:08X}'s '{}' last; its graph did not take it here, {}", part.ref, part.event,
					times == 1 ? "tried again in a moment" : "kept for the next time it loads");
			}
			return a_mark;
		}

		void TryMarks(Clock::time_point a_now)
		{
			for (const auto& mark : waitingMarks.All()) {
				if (const auto left = TryMark(mark, a_now); left.Says()) {
					waitingMarks.Drop(Protocol::WithoutUseMark(mark, left));
				} else {
					waitingMarks.Forget(mark.ref);
				}
			}
		}

		void Report(const RefState& a_state, const SendFn& a_send)
		{
			if (keyLocks.Theirs(a_state.refId)) {
				++counts.withheld;
				return;
			}
			book.Sent(a_state);
			words.Sent(a_state);
			a_send(Protocol::Encode(a_state));
			++counts.sent;
		}

		// A state read here, cut to the parts a change was about: reported if the session doesn't know it, now or once
		// its reference's pace allows.
		void Offer(const RefState& a_read, const SendFn& a_send, Clock::time_point a_now)
		{
			if (!book.News(a_read)) {
				return;
			}
			if (outbox.Offer(a_read, a_now)) {
				Report(a_read, a_send);
			} else {
				++counts.paced;
			}
		}

		// Our player walked into a trigger (queued by OurWalk): a shared one's walk that is the group's first is said as a use of
		// it (kTrigger), and what it does near it is watched as a mechanism use's
		// effects are (UseRules::Capture), from now: its scripts' OnTriggerEnter is queued by the script machine, so it
		// runs after the sink, mostly after this read.
		void LookTrigger(const Event& a_event, const SendFn& a_send, Clock::time_point a_now)
		{
			++triggerCounts.entered;
			if (!Sharing()) {  // our walks stay ours (counted as entered only)
				return;
			}
			if (a_event.telling == TriggerRules::Telling::kNever) {
				++triggerCounts.byLoad;
				logs::info("World: our player stands in trigger {:08X} in the world just loaded, not walked in: not said", a_event.ref);
				return;
			}
			auto       walk = a_event.walk;
			const bool arrived = a_event.telling == TriggerRules::Telling::kOnArrival;
			if (arrived) {  // judged now that its cell is here: its scripts have had the walk already
				const auto ref = Find(a_event.ref);
				if (!TriggerHere(ref) || TriggerClassOf(ref) != TriggerRules::Class::kShared) {
					++triggerCounts.notShared;
					return;
				}
				++triggerCounts.arrived;
				std::lock_guard guard{ walksLock };
				walk = walks.Ours(a_event.ref, a_event.at);
			} else if (!a_event.shared) {
				++triggerCounts.notShared;
				return;
			}
			if (walk == TriggerRules::Walk::kLate) {
				settle.Late(a_now);  // the group has moved what it moves: that is not said, and goes back to the session's word
			}
			if (walk == TriggerRules::Walk::kLate || walk == TriggerRules::Walk::kSay) {
				WorldRecord::SetOff(a_event.ref, WorldRecord::CellOf(Find(a_event.ref)));  // started here: the host's save remembers it
			}
			if (walk != TriggerRules::Walk::kSay) {
				if (walk != TriggerRules::Walk::kPaced) {
					logs::info("World: our player walked into trigger {:08X}, which the group {}; not said", a_event.ref,
						walk == TriggerRules::Walk::kLate ? "set off before: it starts here for us" : "has just set off: it does not start twice");
				}
				return;
			}
			const auto at = a_event.at;
			Protocol::Activation use{ .refId = a_event.ref, .seq = ++useSeq, .kind = Protocol::Activation::kTrigger };
			a_send(Protocol::Encode(use));
			++triggerCounts.said;
			if (arrived) {  // nothing near it was read as it began (the cells were coming in): each game's own scripts do it all
				logs::info("World: our player came into the world in trigger {:08X}, use {}; the others set it off too", a_event.ref, use.seq);
				return;
			}
			capture.Begin(use.seq, a_event.ref, at);
			lastBegunAt = a_now;
			listening.store(true, std::memory_order_relaxed);
			for (const auto& [id, disabled] : a_event.baseline) {
				enables.Baseline(id, disabled);
			}
			nextEnableScan = a_now + RefRules::SCAN_EVERY;
			ScanEnables(a_now);  // what changed since the sink's read
			logs::info("World: our player walked into trigger {:08X}, use {}; the others set it off too", a_event.ref, use.seq);
		}

		// Our player's hit, read in the hit event's sink: what it does near it is watched as a use's effects are. No use is said:
		// the others' stand-ins hit nothing, and what the effects name is made there by itself.
		void LookHit(const Event& a_event, RE::TESObjectREFR* a_ref, Clock::time_point a_now)
		{
			const bool watched = std::ranges::any_of(capture.Watched(a_now), [&](const auto& a_use) { return a_use.mechanism == a_event.ref; });
			if (!Sharing() || !UseRules::HitBegins({ .shareable = true, .answers = a_event.read, .watched = watched })) {
				return;
			}
			const auto seq = ++useSeq;
			capture.Begin(seq, a_event.ref, a_event.at);
			lastBegunAt = a_now;
			listening.store(true, std::memory_order_relaxed);
			for (const auto& [id, disabled] : a_event.baseline) {
				enables.Baseline(id, disabled);
			}
			nextEnableScan = a_now + RefRules::SCAN_EVERY;
			ScanEnables(a_now);  // what changed since the sink's read
			logs::info("World: our player hit {:08X} ({}), whose script answers hits, use {}; what it does goes to the others", a_event.ref, RefRules::KindName(FactsOf(a_ref)), seq);
		}

		// A queued event, read now: the part of the reference it is about, reported if the session doesn't know it.
		void Look(const Event& a_event, const SendFn& a_send, Clock::time_point a_now)
		{
			if (a_event.kind == Event::Kind::kChild) {
				if (childStarts.Started(a_event.ref)) {
					logs::info("World: the lever {:08X} a friend pressed activated {:08X} here", a_event.ref, a_event.child);
				}
				return;
			}
			if (!RefRules::Shareable(a_event.ref)) {
				return;
			}
			if (a_event.kind == Event::Kind::kTrigger) {
				LookTrigger(a_event, a_send, a_now);
				return;
			}
			const auto ref = Find(a_event.ref);
			if (ref && a_event.kind == Event::Kind::kLock) {
				RefState here{ .refId = a_event.ref };
				ReadLock(ref, here);
				keyLocks.Changed(here);
			}
			if (!ref || !ref->Is3DLoaded()) {
				if (a_event.kind == Event::Kind::kUse && a_event.byOurPlayer && a_event.holds) {
					a_send(Protocol::Encode(Protocol::Activation{ .refId = a_event.ref, .seq = ++useSeq }));  // the server takes the word on it after a use alone
					++counts.usesSent;
				}
				return;
			}
			if (Traps::IsTrap(ref)) {
				return;  // a trap's state and its use are its own word's (src/game/Traps.h): never a door's or a mechanism's
			}
			if (a_event.kind == Event::Kind::kHit) {
				LookHit(a_event, ref, a_now);
				return;
			}
			const auto facts = FactsOf(ref);
			const auto shares = RefRules::Of(facts);
			if (a_event.kind == Event::Kind::kUse) {
				if (shares.use && a_event.byOurPlayer) {
					// The items its scripts name that our player held as it used it go with it (lent to the stand-in that
					// makes it in the others), and what it does near it is watched from the moment it was made (its
					// effects, said after). Both were read in the activate event's sink, before the mechanism's script ran
					// (a script that takes the item, plays an animation or disables a wall in that frame is caught); read
					// now only when the sink did not.
					const auto held = a_event.read ? std::nullopt : HeldAt(ref);
					const auto pick = a_event.read ? a_event.pick : LendFor(ref, AltarsOf(ref), held);
					const auto at = a_event.read ? a_event.at : a_now;
					Protocol::Activation use{ .refId = a_event.ref, .seq = ++useSeq, .lent = pick.Said() };
					a_send(Protocol::Encode(use));
					++counts.usesSent;
					// What a thing that holds an item does near it is said by nobody: each world's own script does that as it fills or empties
					// its own, when nobody is in the way (Held). Said, a gem taken out here would close a friend's portal behind them.
					// Unless it kept nothing: that is known in a moment (DecideHeld).
					const bool holds = a_event.holds || held;
					if (!holds) {
						PuzzleStates::Used(a_event.ref);
					}
					for (const auto& item : pick.lent) {
						useCounts.lentSent += item.count;
					}
					useCounts.keptNamed += pick.kept;
					capture.Begin(use.seq, a_event.ref, at, holds ? UseRules::Capture::Tells::kWaits : UseRules::Capture::Tells::kYes);
					lastBegunAt = a_now;
					listening.store(true, std::memory_order_relaxed);
					for (const auto& [id, disabled] : a_event.baseline) {
						enables.Baseline(id, disabled);
					}
					nextEnableScan = a_now + RefRules::SCAN_EVERY;
					ScanEnables(a_now);  // what changed since the sink's read (else the first read)
					logs::info("World: our player used {:08X} ({}), use {}; the others' stand-ins of them use it too{}", a_event.ref, RefRules::KindName(facts), use.seq,
						pick.lent.empty() ? "" : std::format(", holding the {} item(s) its scripts name that our player holds", pick.lent.size()));
					if (pick.kept != 0 && useCounts.keptNamed == pick.kept) {
						logs::info("World: {} item(s) the mechanism's scripts name are of a kind never lent to a stand-in (an NPC would equip or use them)", pick.kept);
					}
				}
				return;
			}
			// Only the part the event is about: the rest of what the reference reads here is this game's own.
			const auto part = a_event.kind == Event::Kind::kLock ? RefRules::Part::kLock : RefRules::Part::kOpen;
			const auto within = RefRules::Within(shares, part);
			if (!within.open && !within.lock) {
				return;
			}
			const auto whole = Read(ref);
			const auto waits = pending.Of(a_event.ref);  // a lock of the session's may wait till our player has left the cell (LateWords)
			const auto known = waits && waits->locked == RefState::kYes ? std::nullopt : book.Known(a_event.ref);
			const auto read = RefRules::WithLock(RefRules::Shared(whole, within), RefRules::Shared(whole, shares), known);
			WorldRecord::Made(read);  // this world's, whoever changed it and however far off
			if (part == RefRules::Part::kOpen && !a_event.byOurPlayer && settle.Active(a_now)) {
				++counts.settled;  // the replayed script's doing: the user's game reports what it did
				if (const auto word = RefRules::BackTo(settle, book, a_event.ref, a_now)) {
					++triggerCounts.restored;
					pending.Add(*word);
				}
				return;
			}
			if (!RefRules::Reports(a_event.byOurPlayer, Distance(Player(), ref))) {
				return;
			}
			Offer(read, a_send, a_now);
		}

		// A held or refused report read again: the parts it was about, as the reference reads them now.
		void LookAgain(const RefState& a_parts, const SendFn& a_send, Clock::time_point a_now)
		{
			const auto ref = Find(a_parts.refId);
			if (!ref || !ref->Is3DLoaded()) {
				return;
			}
			Offer(RefRules::Only(RefRules::Shared(Read(ref), RefRules::Of(FactsOf(ref))), a_parts), a_send, a_now);
		}

		// The open states near our player, read again: those that changed since the last read (RefRules::OpenWatch).
		std::vector<RE::FormID> Changed()
		{
			const auto player = Player();
			const auto tes = RE::TES::GetSingleton();
			std::vector<RE::FormID> changed;
			if (!player || !tes) {
				return changed;
			}
			watch.BeginScan();
			tes->ForEachReferenceInRange(player, RefRules::REPORT_REACH, [&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref != player && RefRules::Shareable(a_ref->GetFormID()) && a_ref->Is3DLoaded() && RefRules::Of(FactsOf(a_ref)).open) {
					const auto open = RefRules::OpenOf(static_cast<int>(RE::BGSOpenCloseForm::GetOpenState(a_ref)));
					if (open != RefState::kUnknown && watch.Seen(a_ref->GetFormID(), open)) {
						changed.push_back(a_ref->GetFormID());
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			watch.EndScan();
			return changed;
		}

		// ... a change no event told of is taken as one.
		void Scan(const SendFn& a_send, Clock::time_point a_now)
		{
			for (const auto id : Changed()) {
				const auto before = counts.sent + counts.paced;
				Look({ .kind = Event::Kind::kOpenClose, .ref = id, .byOurPlayer = false }, a_send, a_now);
				if (counts.sent + counts.paced != before) {
					++counts.scanned;  // news no event told of (one an event told of is no news by now)
				}
			}
		}

		std::vector<Event> TakeQueue()
		{
			std::lock_guard guard{ queueLock };
			return std::exchange(queue, {});
		}

		void Queue(Event a_event)
		{
			std::lock_guard guard{ queueLock };
			if (queue.size() < MAX_QUEUED) {
				queue.push_back(std::move(a_event));
			} else {
				++queueDropped;
			}
		}

		// Our player's use of a_ref, read as it is made (the activate event's sink, inside the game's activation and
		// before the mechanism's script gets its OnActivate): from now the animation hook reads what is sent, and what it
		// lends and the enabled states near it are read before the script can change them. Only for a mechanism whose use
		// is shared (as Look checks again on the tick).
		void ReadUse(RE::TESObjectREFR* a_ref, Event& a_event)
		{
			if (!a_ref || !RefRules::Shareable(a_ref->GetFormID()) || !a_ref->Is3DLoaded() || !RefRules::Of(FactsOf(a_ref)).use) {
				return;
			}
			a_event.at = Clock::now();
			ownUseAt.store(a_event.at.time_since_epoch().count(), std::memory_order_relaxed);
			mirror.OurUse();
			auto altars = AltarsOf(a_ref);
			auto held = HeldAt(a_ref);
			a_event.pick = LendFor(a_ref, altars, held);
			a_event.holds = held.has_value();
			Altars::OurUse(std::move(altars));
			if (held) {
				Held::OurUse(std::move(*held));
			}
			a_event.baseline = EnableReads(a_ref);
			a_event.read = true;
		}

		// Our player's hit on a_ref, read as the game tells of it: its script gets its OnHit after. Whether it is one to watch.
		bool ReadHit(RE::TESObjectREFR* a_ref, Event& a_event)
		{
			// (an actor is hit all the time: nothing is asked of one's scripts)
			if (!a_ref || a_ref->Is(RE::FormType::ActorCharacter) || !inSession.load(std::memory_order_relaxed) || !a_ref->Is3DLoaded() ||
				!UseRules::HitBegins({ .shareable = RefRules::Shareable(a_ref->GetFormID()), .trap = Traps::IsTrap(a_ref), .answers = AnswersHit(a_ref) })) {
				return false;
			}
			a_event.at = Clock::now();
			ownUseAt.store(a_event.at.time_since_epoch().count(), std::memory_order_relaxed);
			a_event.baseline = EnableReads(a_ref);
			a_event.read = true;
			return true;
		}

		// A stand-in's move of an item: queued when it holds a loan of it (ReadLentMoves).
		// Our player's own are asked for by the sinks that tell the session of them (LeftByUs, PutByUs).
		void QueueLentMove(const RE::TESContainerChangedEvent& a_event)
		{
			if (takingBack || a_event.oldContainer == UseRules::OUR_PLAYER || !loans.Lends(a_event.oldContainer, a_event.baseObj)) {
				return;
			}
			const bool placed = a_event.newContainer == 0 && ContainerEvent::NamedReference(a_event) != 0;
			std::lock_guard guard{ movesLock };
			if (lentMoves.size() < MAX_LENT_MOVES) {
				lentMoves.push_back({ a_event.oldContainer, a_event.baseObj, static_cast<std::uint32_t>(a_event.itemCount), a_event.newContainer, placed });
			}
		}

		bool IsOurPlayer(const RE::TESObjectREFR* a_ref)
		{
			return a_ref && a_ref == Player();
		}

		// The scripts of the trigger areas near our player, read ahead of them on a thread of its own: a first walk into a kind
		// of area does not wait for a file. From the tick.
		void LookAhead()
		{
			const auto player = Player();
			const auto tes = RE::TES::GetSingleton();
			if (!player || !tes) {
				return;
			}
			std::vector<RE::TESObjectREFR*> areas;
			tes->ForEachReferenceInRange(player, READ_AHEAD, [&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref != player && a_ref->extraList.HasType(RE::ExtraDataType::kPrimitive)) {
					areas.push_back(a_ref);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			std::set<std::string> types;
			for (const auto area : areas) {
				for (auto& script : ScriptsOf(area)) {
					types.insert(std::move(script.type));
				}
			}
			ReadAhead({ types.begin(), types.end() });
		}

		// Our player walked into a_trigger: queued for the tick, and whether the trigger's scripts are to have it (not when a
		// friend's walk has just started it here). Called by the script machine's hooked sink, before its scripts hear of it.
		bool OurWalk(RE::TESObjectREFR* a_trigger)
		{
			Event event{ .kind = Event::Kind::kTrigger, .ref = a_trigger->GetFormID(), .byOurPlayer = true, .read = true, .at = Clock::now() };
			// Not sharing: only counted (LookTrigger), nothing read. Put in during a load: said later or never, nothing read
			// near it (TriggerRules::Said).
			const bool share = Sharing() && inSession.load(std::memory_order_relaxed);
			AreaAnswer area;
			if (share) {
				event.telling = TriggerRules::Said(share, LocalPlayer::InWorld(), newWorld.load(std::memory_order_relaxed));
				if (event.telling == TriggerRules::Telling::kNow && RefRules::Shareable(event.ref) && TriggerHere(a_trigger)) {
					area = AnswerOf(a_trigger);
					event.shared = TriggerClassOf(a_trigger, area) == TriggerRules::Class::kShared;
				}
			}
			if (event.shared) {
				{
					std::lock_guard guard{ walksLock };
					event.walk = walks.Ours(event.ref, event.at, area.state);
				}
				if (event.walk != TriggerRules::Walk::kInGroup) {
					// Its neighbours' enabling is read now, before its scripts' OnTriggerEnter runs (the script machine queues
					// it), as a use's is in its activate event's sink (ReadUse); its animations from now.
					ownUseAt.store(event.at.time_since_epoch().count(), std::memory_order_relaxed);
					mirror.OurUse();
					event.baseline = EnableReads(a_trigger);
				}
			}
			const bool scripts = !event.shared || event.walk != TriggerRules::Walk::kInGroup;
			Queue(std::move(event));
			return scripts;
		}

		class Sinks :
			public RE::BSTEventSink<RE::TESOpenCloseEvent>,
			public RE::BSTEventSink<RE::TESLockChangedEvent>,
			public RE::BSTEventSink<RE::TESActivateEvent>,
			public RE::BSTEventSink<RE::TESHitEvent>,
			public RE::BSTEventSink<RE::TESContainerChangedEvent>,
			public RE::BSTEventSink<RE::TESQuestStageEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESQuestStageEvent*, RE::BSTEventSource<RE::TESQuestStageEvent>*) override
			{
				std::lock_guard guard{ walksLock };
				walks.QuestMoved(Clock::now());
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESOpenCloseEvent* a_event, RE::BSTEventSource<RE::TESOpenCloseEvent>*) override
			{
				if (a_event && a_event->ref) {
					Queue({ .kind = Event::Kind::kOpenClose, .ref = a_event->ref->GetFormID(), .byOurPlayer = IsOurPlayer(a_event->activeRef.get()) });
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESLockChangedEvent* a_event, RE::BSTEventSource<RE::TESLockChangedEvent>*) override
			{
				if (a_event && a_event->lockedObject) {
					// The event names no cause: a lock picked, opened with a key or changed by a script near our player
					// all count (RefRules::Reports by distance), our player's own lockpicking among them.
					Queue({ .kind = Event::Kind::kLock, .ref = a_event->lockedObject->GetFormID() });
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override
			{
				// What a lever a friend pressed activates in turn comes with the lever as the user.
				if (a_event && watchesLevers.load(std::memory_order_relaxed) && a_event->objectActivated && a_event->actionRef && !a_event->actionRef->Is(RE::FormType::ActorCharacter)) {
					Queue({ .kind = Event::Kind::kChild, .ref = a_event->actionRef->GetFormID(), .child = a_event->objectActivated->GetFormID() });
				}
				// Only our player's uses: a stand-in's use (a friend's, made here) or an NPC's is not reported.
				if (a_event && a_event->objectActivated && IsOurPlayer(a_event->actionRef.get())) {
					const auto ref = a_event->objectActivated.get();
					Event use{ .kind = Event::Kind::kUse, .ref = ref ? ref->GetFormID() : 0, .byOurPlayer = true };
					ReadUse(ref, use);
					Queue(std::move(use));
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				if (a_event && a_event->target && IsOurPlayer(a_event->cause.get())) {
					const auto ref = a_event->target.get();
					Event      hit{ .kind = Event::Kind::kHit, .ref = ref->GetFormID(), .byOurPlayer = true };
					if (ReadHit(ref, hit)) {
						Queue(std::move(hit));
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				// A stand-in handing on an item lent to it for a friend's use (its run of the mechanism's script did):
				// anything else moved, by anyone, is not this class's.
				if (a_event && a_event->oldContainer != 0 && a_event->oldContainer != a_event->newContainer && a_event->baseObj != 0 && a_event->itemCount > 0) {
					QueueLentMove(*a_event);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		Sinks sinks;
		bool  installed = false;

		std::uint32_t Counted(std::uint64_t a_n)
		{
			return static_cast<std::uint32_t>((std::min<std::uint64_t>)(a_n, 0xFFFFFFFF));
		}

		std::string Line(RE::TESObjectREFR* a_ref)
		{
			const auto facts = FactsOf(a_ref);
			const auto read = Read(a_ref);
			const auto known = book.Known(a_ref->GetFormID());
			const auto value = [](std::uint8_t a_v) { return a_v == RefState::kUnknown ? "-"s : std::to_string(a_v); };
			const auto level = [](std::uint8_t a_v) { return a_v == RefState::LEVEL_UNKNOWN ? "-"s : std::to_string(a_v); };
			const auto at = a_ref->GetPosition();
			const auto dist = Distance(Player(), a_ref);
			// its name as players see it, one word (spaces as _; "-" for none): the rig picks a mechanism by it
			std::string name = a_ref->GetDisplayFullName() ? a_ref->GetDisplayFullName() : "";
			std::ranges::replace_if(name, [](char a_c) { return a_c == ' ' || a_c == '|' || a_c == '=' || static_cast<unsigned char>(a_c) < 0x20; }, '_');
			if (name.empty()) {
				name = "-";
			}
			// wants=: a mechanism's scripts' named items (hex ids, comma between; "-" for none), as a use of it would lend
			// them if our player held them: the rig picks a mechanism that checks its user's items by it
			std::string wants;
			if (RefRules::Of(facts).use) {
				for (const auto form : ScriptForms(a_ref)) {
					if (KindOf(form) != UseRules::ItemKind::kNotItem && RefRules::Shareable(form->GetFormID())) {
						wants += std::format("{}{:08X}", wants.empty() ? "" : ",", form->GetFormID());
					}
				}
			}
			// children=: the references it activates when it is used (hex ids, comma between; "-" for none): the
			// game's own list on the parent, ExtraActivateRefChildren, which a reference's init builds from each
			// activate parent its record names (SE 1.7.104 +15D650 adds it to the parent through +168B30). The rig
			// picks a lever's gate by it.
			std::string children;
			if (const auto kids = a_ref->extraList.GetByType<RE::ExtraActivateRefChildren>()) {
				for (const auto data : kids->children) {
					const auto child = data ? data->activateRef.get() : RE::NiPointer<RE::TESObjectREFR>{};
					if (child) {
						children += std::format("{}{:08X}", children.empty() ? "" : ",", child->GetFormID());
					}
				}
			}
			return std::format("ref={:08X} kind={} open={} locked={} level={} loaded={} known={}/{}/{} dist={:.0f} at=({:.0f},{:.0f},{:.0f}) enabled={} wants={} children={} name={}",
				a_ref->GetFormID(), RefRules::KindName(facts), value(read.open), value(read.locked), level(read.lockLevel), a_ref->Is3DLoaded() ? 1 : 0,
				known ? value(known->open) : "-", known ? value(known->locked) : "-", known ? level(known->lockLevel) : "-", dist, at.x, at.y, at.z,
				a_ref->IsDisabled() ? 0 : 1, wants.empty() ? "-" : wants, children.empty() ? "-" : children, name);
		}
	}

	const PexRead::Script* ScriptFile(std::string_view a_type) { return ScriptOf(a_type); }

	void ReadScripts(std::vector<std::string> a_types, std::function<void(const std::string&, const PexRead::Script*, double)> a_each)
	{
		if (a_types.empty()) {
			return;
		}
		std::lock_guard guard{ aheadLock };
		for (auto& type : a_types) {
			aheadJobs.push_back([type = std::move(type), a_each] {
				const auto since = std::chrono::steady_clock::now();
				const auto script = ReadScript(type);
				a_each(type, script ? &*script : nullptr, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count());
			});
		}
		WakeReader();
	}

	void OnReader(std::function<void()> a_do)
	{
		std::lock_guard guard{ aheadLock };
		aheadJobs.push_back(std::move(a_do));
		WakeReader();
	}

	bool Install()
	{
		if (installed) {
			return true;
		}
		const auto events = RE::ScriptEventSourceHolder::GetSingleton();
		if (!events) {
			logs::warn("World: the game's event source is not there; doors and mechanisms are not shared");
			return false;
		}
		events->AddEventSink<RE::TESOpenCloseEvent>(&sinks);
		events->AddEventSink<RE::TESLockChangedEvent>(&sinks);
		events->AddEventSink<RE::TESActivateEvent>(&sinks);
		events->AddEventSink<RE::TESHitEvent>(&sinks);
		events->AddEventSink<RE::TESContainerChangedEvent>(&sinks);
		events->AddEventSink<RE::TESQuestStageEvent>(&sinks);
		installed = true;
		logs::info("World: watching doors, locks, mechanisms and trigger areas (open, close, lock, use and trigger events)");
		if (const auto vm = RE::SkyrimVM::GetSingleton(); vm && triggerCounts.hookedEvents.load() == 0) {
			// Trigger areas: a friend's stand-in sets off no shared trigger by its own walk, and our player's walk is judged
			// before the scripts have it (TriggerRules). Without these hooks trigger areas stay each game's own (Sharing).
			const int count = (HookTriggerSink<RE::TESTriggerEvent>(vm, "script machine's trigger (inside) events"sv) ? 1 : 0) +
			                  (HookTriggerSink<RE::TESTriggerEnterEvent>(vm, "script machine's trigger enter events"sv) ? 1 : 0) +
			                  (HookTriggerSink<RE::TESTriggerLeaveEvent>(vm, "script machine's trigger leave events"sv) ? 1 : 0);
			triggerCounts.hookedEvents = static_cast<std::uint64_t>(count);
		} else if (!vm) {
			logs::warn("World: the script machine is not there; trigger areas stay each game's own");
		}
		if (!hooked) {
			// What a use did: the animation events sent to plain references' graphs (activators, movable statics), read
			// while a use is watched or a friend's made here. Without it a use's animations are not said nor matched (the
			// rest of doors and mechanisms runs as before).
			REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_TESObjectREFR[3] };
			hooked = VtableHook::Slot(vtable.address(), 0x1, NotifyHook::Thunk, NotifyHook::Original, "World"sv, "references' animation events"sv);
			if (hooked) {
				logs::info("World: reading the animation events sent to references (what a mechanism's use did)");
			}
		}
		return true;
	}


	namespace
	{
		// Everything this game knew of the session's doors, forgotten (a welcome, a load, the session's end).
		void Forget()
		{
			listBehind = 0;
			sinceLoad.Clear();
			openHere.clear();
			keyLocks.Clear();
			book.Clear();
			outbox.Clear();
			pending.Clear();
			late.Clear();
			again.Clear();
			settle.Clear();
			watch.Clear();
			TakeQueue();  // what happened before is in the world as it is, not news
			// What a use did, either way: of the world before. Items still lent stay with a stand-in that is gone by now
			// (a load takes the stand-ins; the session's end too); a welcome finds none out.
			capture.Clear();
			enables.Clear();
			mirror.Clear();
			{
				std::lock_guard guard{ walksLock };
				walks.Clear();
			}
			waitingMarks.Clear();
			lateMarks.Clear();
			refusedPlays.Clear();
			ownChanges.Clear();
			pieceWatch.Clear();
			pieceSays.Clear();
			pieceFlips.Clear();
			followed.Set({});
			heldForRide.clear();
			heldUses.clear();
			childStarts.Clear();
			watchesLevers.store(false, std::memory_order_relaxed);
			loans.Clear();
			{
				std::lock_guard guard{ movesLock };
				lentMoves.clear();
				handPuts.Clear();
			}
			TakeNotes();
			listening.store(false, std::memory_order_relaxed);
		}
	}

	namespace
	{
		// Every item still lent, taken back now (the world it was lent in is still ours: never after a load).
		std::size_t TakeAllBack()
		{
			if (!LocalPlayer::InWorld()) {
				return 0;
			}
			ReadLentMoves(true);
			const auto out = loans.All();
			TakeBack(out);
			return out.size();
		}
	}

	void Welcomed(std::uint32_t a_playerId)
	{
		ourId = a_playerId;
		inSession = true;
		PuzzleStates::Clear();
		TakeAllBack();
		Forget();
		words.Clear();
		bookBefore.Clear();
		askAgain = ownLoad = false;
	}

	namespace
	{
		// The engine's own word on whether a reference's activate children are on their way (its timer is past 0), and its start
		// of them, as an animation event of the reference makes it: each after its delay, with the parent as the user, saved.
		bool ChildrenRun(RE::TESObjectREFR* a_ref)
		{
			using Func = bool (*)(RE::TESObjectREFR*);
			static const REL::Relocation<Func> run{ REL::RelocationID(19856, 20263) };  // SE +2A8C90, AE +302BC0
			return a_ref && a_ref->extraList.HasType(RE::ExtraDataType::kActivateRefChildren) && run(a_ref);
		}
		void RunChildren(RE::TESObjectREFR* a_ref)
		{
			using Func = void (*)(RE::TESObjectREFR*, RE::TESObjectREFR*);
			static const REL::Relocation<Func> start{ REL::RelocationID(19857, 20264) };  // SE +2A8CC0, AE +302BF0
			start(a_ref, nullptr);
		}

		// The levers friends pressed: their activate children started by us where nothing did (UseRules::ChildStarts).
		void StartChildren(Clock::time_point a_now)
		{
			const auto ui = RE::UI::GetSingleton();
			const auto since = std::exchange(leversSeen, a_now);
			if (childStarts.Size() == 0) {
				return;
			}
			const auto ran = ui && ui->GameIsPaused() ? Clock::duration{} : (std::min)(a_now - since, Clock::duration{ std::chrono::milliseconds(250) });
			const auto start = childStarts.Look(ran, [](std::uint32_t a_ref) { return ChildrenRun(Find(a_ref)); }, [](std::uint32_t a_ref) { return mirror.Awaits(a_ref); });
			for (const auto id : start) {
				const auto ref = Find(id);
				if (!Sharing() || !ref || ref->IsDisabled() || ref->IsDeleted() || !ref->Is3DLoaded()) {
					logs::info("World: what {:08X} activates in turn is not started here: it is not in this world now", id);
					continue;
				}
				NoteThread("a pressed lever's activate children started");
				ActionLog::Did("use", ref);
				RunChildren(ref);
				logs::info("World: what {:08X} activates in turn was started by no animation of its; started here", id);
			}
			watchesLevers.store(childStarts.Size() != 0, std::memory_order_relaxed);
		}
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		if (!LocalPlayer::InWorld()) {
			return;  // a loading screen, the main menu: the events wait in the queue (up to MAX_QUEUED)
		}
		if (std::exchange(askAgain, false)) {
			a_send(Protocol::Writer{ Protocol::MessageType::kAskRefStates }.Data());
			++counts.asks;
			const bool areas = TriggerRules::AsksAfterLoad(QuestSync::HostsWorld());
			if (areas) {
				a_send(Protocol::Writer{ Protocol::MessageType::kAskTriggers }.Data());
			}
			logs::info("World: asked the session for every door's state{} again (a load, or the host's new world)", areas ? " and the trigger areas set off" : "");
		}
		newWorld = false;  // our player is in it: a walk from here on is one
		for (auto& event : TakeQueue()) {
			if (event.kind == Event::Kind::kTrigger && QuestSync::ResetDue()) {
				Queue(std::move(event));  // a walk in the host's new world goes after the word that it is new (this frame's end)
				continue;
			}
			++counts.events;
			Look(event, a_send, now);
			if (listBehind != 0 && event.kind == Event::Kind::kTrigger && event.ref == listBehind) {
				HeardTriggers({ .refs = { std::exchange(listBehind, 0) } });
			}
		}
		if (now >= nextReadAhead && Sharing()) {
			nextReadAhead = now + READ_AHEAD_EVERY;
			LookAhead();
		}
		if (now >= nextScan) {
			nextScan = now + RefRules::SCAN_EVERY;
			Scan(a_send, now);
		}
		// What uses did: ours watched and said, friends' made where ours did not, items lent taken back.
		const bool ours = !WorldRecord::OldWorld();
		ReadNotes(ours, now);
		if (capture.Active(now) && now >= nextEnableScan) {
			nextEnableScan = now + RefRules::SCAN_EVERY;
			ScanEnables(now);
		} else if (!capture.Active(now) && enables.Size() != 0) {
			enables.Clear();
		}
		if (ours && now >= nextPieceScan) {
			nextPieceScan = now + RefRules::SCAN_EVERY;
			if (capture.Active(now)) {
				ScanEnables(now);  // what our use did is said as its doing first
			}
			FollowPieces(true, now);
		}
		for (const auto& batch : pieceSays.Due(mirror.Listening(now), now)) {
			a_send(Protocol::Encode(batch, Protocol::MessageType::kPieceChanges));
		}
		DecideHeld();
		for (const auto& batch : capture.Due(now)) {
			a_send(Protocol::Encode(batch));
			++useCounts.effectBatches;
		}
		// Friends' uses held a moment for their stand-in (RefRules::Holds): judged again, made now or at last refused.
		for (const auto& held : std::exchange(heldUses, {})) {
			Use(held.use, held.since);
		}
		StartChildren(now);
		MakeEffects(now);
		if (now >= nextMarkTry && waitingMarks.Size() != 0) {
			nextMarkTry = now + RefRules::RETRY_EVERY;
			TryMarks(now);
		}
		ReadLentMoves();
		TakeBack(loans.Due(now));
		listening.store(capture.Active(now) || mirror.Listening(now) || Held::Passing(), std::memory_order_relaxed);
		// Held a while (paced), or answered busy by the server: what the parts they were about read now goes, if the
		// session still doesn't know it.
		for (const auto& held : outbox.Due(now)) {
			if (const auto ref = Find(held.refId); ref && ref->Is3DLoaded()) {
				const auto read = RefRules::Only(RefRules::Shared(Read(ref), RefRules::Of(FactsOf(ref))), held);
				if (book.News(read)) {
					Report(read, a_send);
				}
			}
		}
		for (const auto& parts : again.Due(now)) {
			++counts.resent;
			LookAgain(parts, a_send, now);
		}
		late.At(OurCell());
		lateMarks.At(OurCell());
		// The words that wait: for their reference to load, or for a friend's use made here to settle.
		if (now >= nextRetry && (pending.Size() != 0 || !openHere.empty()) && !settle.Active(now)) {
			nextRetry = now + RefRules::RETRY_EVERY;
			pending.DropGone([](std::uint32_t a_door) { return WorldRecord::Keeps(a_door); });
			for (const auto& want : pending.All()) {
				if (Apply(want)) {
					pending.Remove(want.refId);
				}
			}
			std::size_t told = 0;
			std::erase_if(openHere, [&](std::uint32_t a_door) {
				const auto ref = Find(a_door);
				if (told >= RefRules::MAX_TOLD_OPEN || !ref || ref->IsDeleted()) {
					return false;
				}
				if (keyLocks.Theirs(a_door)) {
					return true;  // their quest keeps it shut
				}
				// Its lock is read wherever it is in memory, its open state only while it is drawn (AsTheyAre).
				const bool drawn = ref->Is3DLoaded();
				RefState   read;
				if (drawn) {
					read = Read(ref);
				} else {
					read.refId = a_door;
					read.cell = WorldRecord::CellOf(ref);
					ReadLock(ref, read);
				}
				if (const auto word = book.Known(a_door)) {
					const auto open = RefRules::MoreOpen(RefRules::Shared(read, RefRules::Of(FactsOf(ref))), sinceLoad.Old(*word));
					if (open.Says()) {
						++told;
						WorldRecord::Made(open);
						Offer(open, a_send, now);
						logs::info("World: {:08X} stands open here and the session had it shut or locked from before our load: the others are told", a_door);
					}
				}
				return drawn;
			});
		}
	}

	void Alone()
	{
		if (!LocalPlayer::InWorld()) {
			return;
		}
		const auto keep = [](RE::FormID a_id, RefRules::Part a_part) {
			const auto ref = RefRules::Shareable(a_id) ? Find(a_id) : nullptr;
			if (!ref || !ref->Is3DLoaded() || Traps::IsTrap(ref)) {
				return;
			}
			const auto within = RefRules::Within(RefRules::Of(FactsOf(ref)), a_part);
			if (within.open || within.lock) {
				WorldRecord::Made(RefRules::Shared(Read(ref), within));
			}
		};
		for (const auto& event : TakeQueue()) {
			if (event.kind == Event::Kind::kOpenClose || event.kind == Event::Kind::kLock) {
				keep(event.ref, event.kind == Event::Kind::kLock ? RefRules::Part::kLock : RefRules::Part::kOpen);
			} else if (event.kind == Event::Kind::kUse && event.byOurPlayer) {
				if (const auto ref = RefRules::Shareable(event.ref) ? Find(event.ref) : nullptr; ref && ref->Is3DLoaded() && !Traps::IsTrap(ref) && RefRules::Of(FactsOf(ref)).use) {
					PuzzleStates::Used(event.ref);
				}
			}
		}
		const auto now = Clock::now();
		ReadNotes(false, now);
		if (now >= nextScan) {
			nextScan = now + RefRules::SCAN_EVERY;
			for (const auto id : Changed()) {
				keep(id, RefRules::Part::kOpen);
			}
			FollowPieces(false, now);
		}
	}

	void Owed(const std::vector<RefState>& a_states)
	{
		for (const auto& state : a_states) {
			// An older word (one said just now waits by itself): the entry may still hold a lock of ours it was merged into.
			const auto opens = RefRules::OnlyOpens(state);
			if (opens.Says()) {
				Late(opens);
				pending.Add(opens);
			}
		}
	}

	std::vector<RefState> AsTheyAre(const std::vector<RefState>& a_states)
	{
		std::vector<RefState> out;
		for (const auto& state : a_states) {
			const auto ref = Find(state.refId);
			if (!ref || ref->IsDeleted()) {
				continue;  // not in memory: the record's word is all there is
			}
			const auto shares = RefRules::Of(FactsOf(ref));
			RefState   read;
			if (ref->Is3DLoaded()) {
				read = Read(ref);
			} else {
				read.refId = state.refId;
				ReadLock(ref, read);
			}
			auto now = Protocol::MergeRefState(state, RefRules::Shared(read, shares));
			if (!now.SameState(state)) {
				out.push_back(now);
			}
		}
		return out;
	}

	std::vector<Protocol::UseMark> AsTheyAre(const std::vector<Protocol::UseMark>& a_marks)
	{
		std::vector<Protocol::UseMark> out;
		for (const auto& mark : a_marks) {
			const auto ref = mark.on != Protocol::UseMark::kUnknown ? Find(mark.ref) : nullptr;
			if (!ref || ref->IsDeleted()) {
				continue;
			}
			const auto on = ref->IsDisabled() ? Protocol::UseMark::kDisabled : Protocol::UseMark::kEnabled;
			if (on != mark.on) {
				out.push_back({ .ref = mark.ref, .cell = mark.cell, .on = on });
			}
		}
		return out;
	}

	void Forgotten(const std::vector<std::uint32_t>& a_refs)
	{
		for (const auto id : a_refs) {
			book.Forget(id);
			bookBefore.Forget(id);
		}
		PuzzleStates::Forgotten(a_refs);
	}

	void HostWorldNew()
	{
		PuzzleStates::Clear();
		book.Clear();
		bookBefore.Clear();
		pending.Clear();
		late.Clear();
		again.Clear();
		{
			std::lock_guard guard{ walksLock };
			walks.NewWorld();
		}
		waitingMarks.Clear();
		lateMarks.Clear();
		pieceSays.Clear();
		askAgain = ourId != 0;
	}

	void Said(const std::vector<RefState>& a_states)
	{
		for (const auto& state : a_states) {
			words.Told(state);
		}
	}

	void Heard(const RefState& a_word)
	{
		if (!RefRules::Shareable(a_word.refId)) {
			return;  // a reference this game lacks (FormTranslate made it 0)
		}
		++counts.heard;
		// Noted even while it is held back: it is the last world's, should this turn out to be another one.
		const auto a_state = words.Heard(a_word, ourId, WorldRecord::AnotherWorld());
		if (WorldRecord::OldWorld() || !a_state.Says()) {
			++counts.oldWorld;
			return;
		}
		const auto fresh = (book.Known(a_state.refId) ? book : bookBefore).New(a_state);
		if (!book.Heard(a_state, ourId)) {
			++counts.stale;
			return;
		}
		if (a_state.playerId != ourId) {
			RefState here{ .refId = a_state.refId };
			if (const auto ref = Find(a_state.refId)) {
				ReadLock(ref, here);
			}
			keyLocks.Heard(book.Known(a_state.refId).value_or(a_state), here);
		}
		auto       want = book.Known(a_state.refId).value_or(a_state);
		const bool live = a_state.playerId != 0;
		if (live) {
			sinceLoad.Changed(fresh);
			want = RefRules::Live(a_state, fresh, a_state.playerId == ourId);
			if (!want.Says()) {
				++counts.same;  // our own report back, or an old word that locks: nothing to make
				return;
			}
			if (const auto waits = pending.Of(want.refId)) {  // another part of an earlier word may still wait
				want = Protocol::MergeRefState(*waits, want);
			}
		} else if (QuestSync::HostsWorld()) {
			if (const auto old = sinceLoad.Old(want); old.open == RefState::kNo || old.locked == RefState::kYes) {
				openHere.insert(want.refId);
			}
			want = sinceLoad.Cut(want);
			if (!want.Says()) {
				pending.Remove(want.refId);
				return;
			}
		} else if (ownLoad) {
			// Our own load, as a friend: a door our quest opened, with nobody near, was never told, and the session's word from
			// before the load would shut or lock it again. It only opens and unlocks, as in the host's game; the others are not
			// told, for the world is the host's.
			want = sinceLoad.Cut(want);
			if (!want.Says()) {
				pending.Remove(want.refId);
				return;
			}
		}
		const auto whole = std::exchange(want, RefRules::WithoutKeyLock(want, book.Known(a_state.refId).value_or(a_state).lockLevel));  // before it can wait, or be owed
		if (want.locked != whole.locked) {
			logs::info("World: {:08X} is locked with a key's lock in player {}'s game: not locked here", want.refId, a_state.playerId);
		}
		if (!want.Says()) {
			++counts.same;
			pending.Remove(want.refId);
			return;
		}
		if (!live) {
			Late(a_state);  // the session's word again, or the host's world's: not something done just now
		} else {
			late.Drop(a_state.refId);
		}
		if (want.open != RefState::kUnknown && settle.Active(Clock::now())) {
			// A friend's use is being made here: its script moves this first (RefRules::Settle), the word after.
			++counts.settled;
			WorldRecord::Owe(want, live);
			pending.Add(want);
			return;
		}
		if (!LocalPlayer::InWorld() || !Apply(want)) {
			++counts.waited;
			const auto wait = WorldRecordRules::Waits(WorldRecord::Owe(want, live), live, words.Friends(want.refId), LocalPlayer::InWorld());
			if (wait == WorldRecordRules::Wait::kNo) {
				pending.Remove(want.refId);  // our own world's word back: made again after a reset of the cell it would undo it
				return;
			}
			pending.Add(want, wait == WorldRecordRules::Wait::kWhileKept);
		} else {
			pending.Remove(want.refId);
		}
	}

	void Refused(const Protocol::RefRefusal& a_refusal)
	{
		if (!RefRules::Shareable(a_refusal.refId)) {
			return;  // a reference this game lacks (none of ours is: we report only our own)
		}
		++counts.notTaken;
		book.Refused(a_refusal.refId, a_refusal.Session());
		if (a_refusal.reason == Protocol::RefRefusal::kBusy) {
			again.Add(a_refusal.Said(), Clock::now());
		}
		if (counts.notTaken == 1) {
			logs::info("World: the session did not take our report on {:08X} ({}); {}", a_refusal.refId,
				a_refusal.reason == Protocol::RefRefusal::kBusy ? "busy" : a_refusal.reason == Protocol::RefRefusal::kFull ? "its book is full" : "refused",
				a_refusal.reason == Protocol::RefRefusal::kBusy ? "it goes again in a moment" : "it stays this game's own");
		}
	}

	void HostReset()
	{
		const auto notHere = WorldRecord::AreasNotHere();
		std::lock_guard guard{ walksLock };
		walks.HostReset(notHere);
	}

	void HeardTriggers(const Protocol::TriggersDone& a_done)
	{
		if (QuestSync::AwaitsReset()) {
			return;  // the host's: it may be of the world before its load; the session's list follows the reset
		}
		auto refs = a_done.refs;
		std::erase_if(refs, [](std::uint32_t a_ref) { return !RefRules::Shareable(a_ref); });
		const auto  waits = WorldRecord::HeardAreas(refs);
		std::size_t crossed = 0;
		{
			std::lock_guard guard{ walksLock };
			if (QuestSync::HostsWorld()) {
				crossed = TriggerRules::Crossed(walks, settle, refs, Clock::now());
			}
			for (const auto ref : waits) {
				walks.Missed(ref);
			}
		}
		triggerCounts.kept += a_done.refs.size();
		if (QuestSync::HostsWorld()) {
			logs::info("World: the session has {} trigger area(s) set off; {} of them this world has not had: each starts here alone as our player walks in", refs.size(), waits.size());
			if (crossed != 0) {
				logs::info("World: our player walked into {} of them before that list came: what it moves goes back to the session's word", crossed);
			}
		}
	}

	void Used(const Protocol::Activation& a_use)
	{
		if (a_use.kind == Protocol::Activation::kUse) {
			PuzzleStates::UsedByFriend(a_use.refId);
		}
		Use(a_use, std::nullopt);
	}

	namespace
	{
	void Use(const Protocol::Activation& a_use, std::optional<Clock::time_point> a_heldSince)
	{
		const auto ref = RefRules::Shareable(a_use.refId) ? Find(a_use.refId) : nullptr;
		// Their stand-in, in the world now (enabled, its 3D there): one on its way in or out uses nothing.
		const auto shown = RemotePlayers::StandInOf(a_use.playerId);
		const auto standIn = shown && !shown->IsDisabled() && !shown->IsDeleted() && shown->Is3DLoaded() ? shown.get() : nullptr;
		if (a_use.kind == Protocol::Activation::kTrigger) {
			// A trigger the friend walked into (TriggerRules): set off here through its scripts, with our player as the one who
			// walked in; its effects in their game are timed from now, made here or not.
			const auto now = Clock::now();
			++triggerCounts.heard;
			if (const auto why = TriggerRules::Refuses(Sharing(), QuestSync::AwaitsReset())) {
				++triggerCounts.refused;
				lastTrigger = why;
				logs::info("World: player {} walked into trigger {:08X}; not set off here: {}", a_use.playerId, a_use.refId, lastTrigger);
				return;
			}
			TriggerRules::Here here{ .loaded = LocalPlayer::InWorld() && TriggerHere(ref) };
			AreaAnswer         area;
			if (here.loaded) {
				area = AnswerOf(ref);
				here.trigger = TriggerClassOf(ref, area);
				here.stage = (area.does & TriggerScripts::kStage) != 0;
				here.friendNear = here.stage && QuestSync::FriendNear(a_use.playerId);
			}
			auto verdict = TriggerRules::Verdict::kNotLoaded;
			bool wasMissed = false;  // the group had set it off before, without this game
			{
				std::lock_guard guard{ walksLock };
				here.ourLately = walks.OursLately(a_use.refId, now);
				verdict = TriggerRules::Judge(here);
				if (TriggerRules::Keeps(verdict) && RefRules::Shareable(a_use.refId)) {
					walks.Missed(a_use.refId);
				} else if (verdict == TriggerRules::Verdict::kSetOff) {
					wasMissed = walks.Made(a_use.refId, now, area.state);
				}
			}
			mirror.UseHeard(a_use.playerId, a_use.seq, now);
			listening.store(true, std::memory_order_relaxed);
			NoteThread("a friend's trigger set off");
			const bool sent = verdict == TriggerRules::Verdict::kSetOff && SetOff(ref, Player());
			if (verdict == TriggerRules::Verdict::kSetOff) {
				std::lock_guard guard{ walksLock };
				TriggerRules::Sent(walks, settle, a_use.refId, now, sent, wasMissed);
			}
			WorldRecord::SetOff(a_use.refId, TriggerRules::StartedHere(verdict, sent) ? WorldRecord::CellOf(ref) : 0);
			lastTrigger = verdict == TriggerRules::Verdict::kSetOff && !sent ? "the script machine took no event" : TriggerRules::VerdictName(verdict);
			if (!sent) {
				++triggerCounts.refused;
				logs::info("World: player {} walked into trigger {:08X}; not set off here: {}", a_use.playerId, a_use.refId, lastTrigger);
				return;
			}
			++triggerCounts.made;
			mirror.MadeHere(a_use.playerId, a_use.seq);  // its own scripts do what it did, as a rule: its effects wait longer
			logs::info("World: player {} walked into trigger {:08X}, use {}; {} here", a_use.playerId, a_use.refId, a_use.seq, lastTrigger);
			return;
		}
		const auto facts = ref ? FactsOf(ref) : RefRules::Facts{};
		const auto standInDistance = ref && standIn ? Distance(standIn, ref) : -1.0f;
		const auto verdict = RefRules::JudgeUse({
			.loaded = ref && ref->Is3DLoaded() && !ref->IsDisabled(),
			.mechanism = RefRules::Of(facts).use,
			.standIn = standIn != nullptr,
			.standInDistance = standInDistance,
			.trap = Traps::IsTrap(ref),
		});
		// Its effects (what it did in the user's game) are timed from when it was first heard here, made or not: a use not
		// made here is followed by its effects alone.
		const auto now = Clock::now();
		if (!a_heldSince) {
			mirror.UseHeard(a_use.playerId, a_use.seq, now);
		}
		listening.store(true, std::memory_order_relaxed);
		if (verdict != RefRules::UseVerdict::kUse || refuseUses) {
			// Refused only for where their stand-in is right now (none in the world yet, or still on its way after a
			// jump): held and judged again each frame for a moment (RefRules::Holds). Its effects wait as for a use made
			// here meanwhile, so the stand-in's run, if it comes, is not doubled by them.
			if (!refuseUses && RefRules::Holds(verdict) && now - a_heldSince.value_or(now) < RefRules::USE_HOLD && heldUses.size() < MAX_HELD_USES) {
				if (!a_heldSince) {
					++counts.usesHeld;
					mirror.MadeHere(a_use.playerId, a_use.seq);
					logs::info("World: player {} used {:08X}; held a moment: {} (stand-in at {:.0f} u)", a_use.playerId, a_use.refId, RefRules::UseVerdictName(verdict),
						standInDistance);
				}
				heldUses.push_back({ a_use, a_heldSince.value_or(now) });
				return;
			}
			++counts.usesRefused;
			lastRefused = verdict != RefRules::UseVerdict::kUse ? RefRules::UseVerdictName(verdict) : "dev refuse";
			logs::info("World: player {} used {:08X}; not made here: {}{} (stand-in {}, at {:.0f} u)", a_use.playerId, a_use.refId, lastRefused,
				a_heldSince ? " after it was held" : "", standIn ? "in the world" : shown ? "not in the world (disabled or no 3D)" : "none", standInDistance);
			return;
		}
		// As the activate key does for a player, with the stand-in as the one who uses it: the mechanism's own script runs
		// here once, as it ran in the user's game. The stand-in's use is no use of our player's: it is not reported. The
		// words on what the script moves wait until it has run (RefRules::Settle). The stand-in holds what the user held
		// that the mechanism's scripts name (a claw, a key) while it does, so a script that checks its user finds it.
		NoteThread("a stand-in's use of a mechanism");
		Keeps::BeforeUse();
		Lend(standIn, a_use.lent);
		Altars::FriendsUse(AltarsOf(ref), standIn->GetFormID(), a_use.lent);
		ActionLog::Did("use", ref);
		// One that holds an item: its scripts that do are not sent a friend's use. Some heed anybody, and would fill or empty it for one
		// who has nothing of the kind here. The session's word brings it (Held), and what it did near it if it kept nothing.
		if (const auto held = HeldAt(ref)) {
			std::vector<std::string> others;
			for (const auto& script : ScriptsOf(ref)) {
				if (!script.alias && std::ranges::none_of(held->scripts, [&](const std::string& a_one) { return PexRead::Same(a_one, script.type); })) {
					others.push_back(script.type);
				}
			}
			if (!others.empty()) {
				(void)Altars::SendUse(ref, standIn, others);
				settle.Used(Clock::now());
			}
			if (ref->extraList.HasType(RE::ExtraDataType::kActivateRefChildren)) {  // what a use of it activates in turn, as a pressed lever's
				childStarts.Pressed(ref->GetFormID());
				watchesLevers.store(true, std::memory_order_relaxed);
			}
			++counts.usesMade;
			logs::info("World: player {} used {:08X}, which holds an item, use {}: the session's word brings what it did{}", a_use.playerId, a_use.refId, a_use.seq,
				others.empty() ? "" : std::format("; {} other script(s) of it had the use here", others.size()));
			return;
		}
		// A lever that is furniture: its own activation turns away whoever is not the player (+26F340; SE +21A4B0, ID 17034),
		// so its scripts are sent the use, once, and what it activates in turn is seen to after (StartChildren).
		const bool made = facts.pressed ? SendTo(ref, "OnActivate"sv, standIn) : ref->ActivateRef(standIn, 0, nullptr, 0, false);
		if (!made) {
			++counts.usesRefused;
			lastRefused = "the game refused it";
			logs::info("World: player {} used {:08X} ({}); the game refused their stand-in's use", a_use.playerId, a_use.refId, RefRules::KindName(facts));
			return;
		}
		if (facts.pressed) {
			if (ref->extraList.HasType(RE::ExtraDataType::kActivateRefChildren)) {
				childStarts.Pressed(ref->GetFormID());
				watchesLevers.store(true, std::memory_order_relaxed);
			}
		}
		settle.Used(Clock::now());
		mirror.MadeHere(a_use.playerId, a_use.seq);  // its own run does what the use did, as a rule: its effects wait longer
		++counts.usesMade;
		const auto lent = std::ranges::count_if(a_use.lent, [](const Protocol::LentItem& a_l) { return UseRules::Lendable(KindOf(RE::TESForm::LookupByID(a_l.base))); });
		logs::info("World: player {} used {:08X} ({}), use {}; their stand-in used it here{}", a_use.playerId, a_use.refId, RefRules::KindName(facts), a_use.seq,
			lent == 0 ? "" : std::format(", holding {} lent item(s) while it does", lent));
	}
	}

	void HeardEffects(const Protocol::UseEffects& a_effects)
	{
		// Of a thing that holds an item and moved with a use, the use handed it straight back: its own script does that here too, with all
		// that is not seen from outside (a sealed door that lets our player through). The rest waits for it, as for a stand-in's use.
		if (const auto ref = RefRules::Shareable(a_effects.mechanism) && HeldRules::HandedBack(a_effects) ? Find(a_effects.mechanism) : nullptr; ref && HeldAt(ref) && Held::HandedBack(a_effects.mechanism, a_effects.playerId, a_effects.seq)) {
			mirror.MadeHere(a_effects.playerId, a_effects.seq);
		}
		mirror.Heard(a_effects, Clock::now());
		listening.store(true, std::memory_order_relaxed);
	}

	void HeardMarks(const Protocol::UseMarks& a_marks, bool a_followed)
	{
		for (auto mark : a_marks.marks) {
			if (!RefRules::Shareable(mark.ref)) {
				continue;  // a reference this game lacks
			}
			if (a_followed && !mark.event.empty()) {
				const auto ref = Find(mark.ref);
				const auto cell = ref ? ref->GetParentCell() : nullptr;
				const auto waits = waitingMarks.Find(mark.ref);
				if (!UseRules::TakesFollowed(ref && cell && cell->IsAttached() && ref->Is3DLoaded(), waits && !waits->event.empty(), pieceWatch.Lived(mark.ref))) {
					mark.event.clear();
				}
			}
			if (const auto has = WorldRecord::Has(mark); has.Says()) {
				waitingMarks.Drop(has);  // it stands so in this world: a pillar is not turned twice
				mark = Protocol::WithoutUseMark(mark, has);
			}
			// Sent before our own use of just now, or before what this game has seen since and is about to say.
			mark = pieceSays.Without(ownChanges.Without(mark, Clock::now()));
			if (mark.on != Protocol::UseMark::kUnknown) {
				lateMarks.Heard(mark.ref, mark.cell != 0 ? mark.cell : WorldRecord::CellOf(Find(mark.ref)), OurCell());
			}
			if (mark.Says() && waitingMarks.Add(mark) != UseMarkBook::Take::kFull) {
				WorldRecord::Owe(mark);
			}
		}
	}

	bool FriendsUseMayTake(const RE::TESForm* a_form)
	{
		const auto may = [](const RE::TESForm* a_one) {
			const auto ref = a_one ? a_one->As<RE::TESObjectREFR>() : nullptr;
			return UseRules::MayTakeOurs(true, KindOf(ref ? ref->GetBaseObject() : a_one));
		};
		const auto list = a_form ? a_form->As<RE::BGSListForm>() : nullptr;
		if (!list) {
			return may(a_form);
		}
		return std::ranges::all_of(list->forms, may) &&
		       (!list->scriptAddedTempForms || std::ranges::all_of(*list->scriptAddedTempForms, [&](RE::FormID a_id) { return may(RE::TESForm::LookupByID(a_id)); }));
	}

	Altars::Place AltarOf(RE::TESObjectREFR* a_ref)
	{
		Altars::Place out{ .ref = a_ref ? a_ref->GetFormID() : 0 };
		if (!a_ref || !RefRules::Shareable(out.ref) || Traps::IsTrap(a_ref)) {
			return out;  // a trap's use is its own word's (src/game/Traps.h)
		}
		Variables takes;
		for (const auto& script : ScriptsOf(a_ref)) {
			if (script.alias) {
				continue;
			}
			if (auto of = TakesOf(script.type); !of.empty()) {
				takes.try_emplace(PexRead::Lowered(script.type), std::move(of));
				out.scripts.push_back(script.type);
			}
		}
		if (takes.empty()) {
			return out;
		}
		for (const auto form : ScriptForms(a_ref, &takes)) {
			if (KindOf(form) == UseRules::ItemKind::kGear && RefRules::Shareable(form->GetFormID())) {
				out.named.push_back(form->GetFormID());
			}
		}
		if (const auto cell = a_ref->GetParentCell()) {  // as LocalPlayer::Read says where our player is
			const auto world = cell->IsInteriorCell() ? nullptr : a_ref->GetWorldspace();
			out.cell = world ? world->GetFormID() : cell->GetFormID();
		}
		if (out.named.empty()) {
			out.scripts.clear();  // it takes a gem, a key: lent
		}
		return out;
	}

	std::optional<Held::Place> HeldAt(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref || !RefRules::Shareable(a_ref->GetFormID()) || Traps::IsTrap(a_ref)) {
			return std::nullopt;
		}
		Held::Place                                                     out{ .ref = a_ref->GetFormID() };
		bool                                                            told = false;  // a script's state says how it stands
		std::unordered_map<std::string, std::vector<HeldScripts::Path>> paths;
		for (const auto& script : ScriptsOf(a_ref)) {
			if (script.alias) {
				continue;
			}
			if (auto of = HoldsOf(script.type); !of.empty()) {
				const auto bound = BoundOf(a_ref, script.type);
				if (bound && bound->leavesItem) {
					continue;
				}
				paths.try_emplace(PexRead::Lowered(script.type), std::move(of));
				out.scripts.push_back(script.type);
				const auto stands = StandsOf(script.type);
				told = told || !stands.empty();
				if (!out.full && !stands.empty() && bound) {
					const auto is = stands.find(bound->state);
					out.full = is != stands.end() ? std::optional{ is->second } : std::nullopt;
					out.busy = is == stands.end();
				}
			}
		}
		if (paths.empty()) {
			return std::nullopt;
		}
		for (const auto& [base, certain] : HeldForms(a_ref, paths)) {
			const auto kind = KindOf(base);
			// Armor and weapons are an altar's (AltarOf); a torch in a wall is each player's own, and its holder is filled anew by itself; one
			// made as the game ran no other game has.
			if (kind == UseRules::ItemKind::kNotItem || kind == UseRules::ItemKind::kGear || kind == UseRules::ItemKind::kEquippable || !RefRules::Shareable(base->GetFormID())) {
				continue;
			}
			out.certain = out.certain || certain;
			if (std::ranges::find(out.bases, base->GetFormID()) == out.bases.end()) {
				out.bases.push_back(base->GetFormID());
			}
		}
		if (out.bases.empty()) {
			return std::nullopt;
		}
		if (out.certain && out.bases.size() > 1 && !told) {
			return std::nullopt;  // one of several certain things, picked in a box (Apocrypha's books), and nothing says which lies there
		}
		if (const auto cell = a_ref->GetParentCell()) {  // as AltarOf
			const auto world = cell->IsInteriorCell() ? nullptr : a_ref->GetWorldspace();
			out.cell = world ? world->GetFormID() : cell->GetFormID();
		}
		return out;
	}

	std::vector<Held::Place> HeldThings()
	{
		using namespace RE::BSScript;
		std::vector<Held::Place> out;
		const auto               vm = Internal::VirtualMachine::GetSingleton();
		const auto               policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		if (!policy) {
			return out;
		}
		std::vector<std::pair<RE::FormID, std::string>> bound;
		{
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			for (const auto& [handle, scripts] : vm->attachedScripts) {
				if (!policy->HandleIsType(static_cast<RE::VMTypeID>(RE::FormType::Reference), handle)) {
					continue;
				}
				const auto form = policy->GetObjectForHandle(RE::FormType::Reference, handle);
				for (const auto& script : scripts) {
					const auto type = form && script.get() ? script.get()->GetTypeInfo() : nullptr;
					if (type && type->GetName()) {
						bound.emplace_back(form->GetFormID(), type->GetName());
					}
				}
			}
		}
		std::set<RE::FormID> refs;
		for (const auto& [ref, type] : bound) {
			if (!HoldsOf(type).empty()) {
				refs.insert(ref);
			}
		}
		for (const auto ref : refs) {
			if (auto place = HeldAt(RE::TESForm::LookupByID<RE::TESObjectREFR>(ref))) {
				out.push_back(std::move(*place));
			}
		}
		return out;
	}

	std::vector<Altars::Place> AltarsOf(RE::TESObjectREFR* a_ref)
	{
		std::vector<Altars::Place> out;
		if (!a_ref) {
			return out;
		}
		if (auto own = AltarOf(a_ref); !own.named.empty()) {
			out.push_back(std::move(own));
		}
		// Those its use passes on to, one step: the game activates each reference whose record names a_ref as its activate parent,
		// with a_ref as the user (in ActivateRef, ID 19796, +2F11B0; SE +296C00), and a pedestal's script activates the one it
		// is linked to so.
		std::vector<RE::NiPointer<RE::TESObjectREFR>> next;
		if (const auto kids = a_ref->extraList.GetByType<RE::ExtraActivateRefChildren>()) {
			for (const auto data : kids->children) {
				if (auto child = data ? data->activateRef.get() : RE::NiPointer<RE::TESObjectREFR>{}) {
					next.push_back(std::move(child));
				}
			}
		}
		if (const auto links = a_ref->extraList.GetByType<RE::ExtraLinkedRef>()) {
			for (const auto& link : links->linkedRefs) {
				if (link.refr) {
					next.emplace_back(link.refr);
				}
			}
		}
		for (const auto& one : next) {
			if (one.get() == a_ref || std::ranges::find(out, one->GetFormID(), &Altars::Place::ref) != out.end()) {
				continue;
			}
			auto place = AltarOf(one.get());
			place.via = a_ref->GetFormID();
			out.push_back(std::move(place));
		}
		return out;
	}

	void EndUse(std::uint32_t a_ref) { capture.End(a_ref, Clock::now()); }

	bool LentToUs(std::uint32_t a_base)
	{
		return loans.Lends(UseRules::OUR_PLAYER, a_base);
	}

	bool TakingBack()
	{
		return takingBack;
	}

	LeftUs LeftByUs(std::uint32_t a_base, std::uint32_t a_count, bool a_byHand)
	{
		if (takingBack) {
			return {};
		}
		const auto split = loans.Left(a_base, a_count, a_byHand);
		return { split.own, split.lent };
	}

	std::uint32_t PutByUs(std::uint32_t a_holder, std::uint32_t a_base, std::uint32_t a_count, bool a_byHand)
	{
		const auto split = LeftByUs(a_base, a_count, a_byHand);
		if (split.lent != 0) {
			std::lock_guard guard{ movesLock };
			if (a_byHand) {
				handPuts.Add(a_holder, a_base, split.lent);
			} else if (lentMoves.size() < MAX_LENT_MOVES) {
				lentMoves.push_back({ .standIn = UseRules::OUR_PLAYER, .base = a_base, .count = split.lent, .to = a_holder, .booked = true });
			}
		}
		return split.own;
	}

	std::uint32_t TakenByUs(std::uint32_t a_holder, std::uint32_t a_base, std::uint32_t a_count)
	{
		std::uint32_t lent = 0;
		{
			std::lock_guard guard{ movesLock };
			lent = handPuts.BackOut(a_holder, a_base, a_count);
		}
		if (lent != 0) {
			loans.Again(a_base, lent, Clock::now());
		}
		return a_count - lent;
	}

	void BeforeSave()
	{
		// No stand-in is in a save (RemotePlayers::BeforeSave takes them out next), nor anything lent to one: what is out
		// is taken back now, while they are still there (what a stand-in's run handed on first, so it is not taken twice).
		// On the main thread, while the tick may run on the task pool: the loans, the moves and the counts it touches are
		// locked or atomic.
		ReadLentMoves(true);
		const auto out = loans.All();
		if (!out.empty()) {
			TakeBack(out);
			logs::info("World: {} item(s) lent for friends' uses taken back before the save", out.size());
		}
	}

	void AfterLoad(bool a_other)
	{
		PuzzleStates::Clear();
		if (a_other) {
			bookBefore.Clear();
		} else {
			bookBefore.Take(book);
		}
		Forget();
		newWorld = true;
		if (a_other) {
			words.NewWorld();
		}
		askAgain = ourId != 0 && !a_other;
		ownLoad = askAgain;
	}

	void Clear()
	{
		PuzzleStates::Clear();
		ourId = 0;
		inSession = false;
		TakeAllBack();  // the session ended with something lent: our player keeps none of it
		Forget();
		words.Clear();
		bookBefore.Clear();
		askAgain = ownLoad = false;
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty()) {
			std::uint64_t dropped = 0;
			{
				std::lock_guard guard{ queueLock };
				dropped = queueDropped;
			}
			const auto    seen = mirror.Read();
			std::uint64_t paced = 0, late = 0, inGroup = 0;
			std::size_t   waiting = 0;
			{
				std::lock_guard guard{ walksLock };
				paced = walks.paced;
				late = walks.late;
				inGroup = walks.inGroup;
				waiting = walks.Waiting();
			}
			return std::format("installed={} book={} outstanding={} pending={} held={} events={} sent={} paced={} heard={} applied={} same={} waited={} stale={} "
							   "dropped={} uses={}/{}/{} lastRefused={} asks={} notTaken={} resent={} settled={} scanned={} watched={} eventsDropped={} offmain={} withheld={}",
				installed ? 1 : 0, book.Size(), book.Outstanding(), pending.Size(), outbox.Held(), Counted(counts.events), Counted(counts.sent), Counted(counts.paced),
				Counted(counts.heard), Counted(counts.applied), Counted(counts.same), Counted(counts.waited), Counted(counts.stale), Counted(pending.Dropped()),
				Counted(counts.usesSent), Counted(counts.usesMade), Counted(counts.usesRefused), lastRefused, Counted(counts.asks), Counted(counts.notTaken),
				Counted(counts.resent), Counted(counts.settled), Counted(counts.scanned), watch.Size(), Counted(dropped), Counted(MainThread::OffThread()), Counted(counts.withheld)) +
			       // what uses did: lent=sent/kept/here/back/gone/out/moved/undone (items our uses lent; named, never lent;
			       // lent here to stand-ins, taken back, not there to take back, still out, handed on by the stand-in's run,
			       // of them taken back out of a holder the session shares), effects=captured/cut/batches/early (our uses';
			       // early: animations read before the tick began the watch), mirror=heard/matched/made/already/unloaded/
			       // doubled/waiting/kind (friends' uses' effects here; doubled: our own run's repeats held back; kind: an
			       // enable or disable not made for its kind), usesHeld= friends' uses held a moment for their stand-in (RefRules::Holds)
			       std::format(" lent={}/{}/{}/{}/{}/{}/{}/{} effects={}/{}/{}/{} mirror={}/{}/{}/{}/{}/{}/{}/{} notes={} refuse={} hooked={} usesHeld={}",
					   Counted(useCounts.lentSent), Counted(useCounts.keptNamed), Counted(useCounts.lentHere), Counted(useCounts.lentBack),
					   Counted(useCounts.lentGone), loans.Out(), Counted(useCounts.lentMoved), Counted(useCounts.lentUndone), Counted(capture.captured),
					   Counted(capture.cut), Counted(useCounts.effectBatches), Counted(useCounts.early), Counted(seen.heard), Counted(seen.matched),
					   Counted(useCounts.made), Counted(useCounts.already), Counted(useCounts.unloaded), Counted(seen.doubled), seen.waiting,
					   Counted(useCounts.refusedKind), Counted(useCounts.notes), refuseUses ? 1 : 0, hooked ? 1 : 0, Counted(counts.usesHeld)) +
			       // trigger areas: triggers=entered/said/paced/notShared/heard/made/0/refused/dropped/hooks/byLoad/late/inGroup/
			       // waiting/kept/arrived/restored/ahead/inGame (our player's walks into triggers, said, held within the report gap, of no shared class;
			       // friends' set-offs heard, made here, (once: with their stand-in), not made; stand-ins' own trigger events not sent to
			       // a shared trigger's scripts; the script machine's trigger sinks hooked, of 3; our player put into one
			       // by a load, not said; our walks into one the group set off before, for us alone; ... into one a friend's walk
			       // had just started here, kept from its scripts; ones the group set off that wait for our walk; the server's
			       // list heard; walks a door or a journey ended in, said on arrival; gates back on the session's word after a
			       // late walk; script types read ahead of our player, and in the game's own threads), lastTrigger= the last
			       // friend's set-off's verdict (spaces as _)
			       std::format(" oldWorld={} triggers={}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{}/{} lastTrigger={}", Counted(counts.oldWorld), Counted(triggerCounts.entered), Counted(triggerCounts.said),
					   Counted(paced), Counted(triggerCounts.notShared), Counted(triggerCounts.heard), Counted(triggerCounts.made),
					   0, Counted(triggerCounts.refused), Counted(triggerCounts.dropped), Counted(triggerCounts.hookedEvents), Counted(triggerCounts.byLoad), Counted(late), Counted(inGroup), waiting, Counted(triggerCounts.kept),
					   Counted(triggerCounts.arrived), Counted(triggerCounts.restored), readAhead.load(), readInGame.load(),
					   [] {
						   std::string s = lastTrigger;
						   std::ranges::replace(s, ' ', '_');
						   return s;
					   }());
		}
		if (words[0] == "is") {
			// One reference as the engine has it: here (its cell attached), enabled, what it is as a trigger area, open, locked
			// and shut to our player's hand (blocked=, a script's BlockActivation); an actor also whether it is in a faction.
			const auto id = words.size() == 2 || words.size() == 3 ? DevLine::Hex(words[1]) : std::nullopt;
			const auto factionId = words.size() == 3 ? DevLine::Hex(words[2]) : std::nullopt;
			if (!id || (words.size() == 3 && !factionId)) {
				return "error: usage: refs is <hex form id> [<hex id of a faction>]";
			}
			const auto ref = Find(*id);
			if (!ref) {
				return std::format("ref={:08X} found=0", *id);
			}
			const auto  cell = ref->GetParentCell();
			std::string scripts;
			const auto  does = AnswerOf(ref, &scripts).does;
			const auto actor = factionId ? ref->As<RE::Actor>() : nullptr;
			const auto faction = factionId ? RE::TESForm::LookupByID<RE::TESFaction>(*factionId) : nullptr;
			return std::format("ref={:08X} found=1 here={} enabled={} class={} enter={} does={} open={} locked={} blocked={}{}", *id, cell && cell->IsAttached() ? 1 : 0, ref->IsDisabled() ? 0 : 1,
				TriggerRules::ClassName(TriggerClassOf(ref)), scripts.empty() ? "-" : scripts,
				scripts.empty() ? "-" : TriggerScripts::VerdictName(TriggerScripts::Judge(does)),
				static_cast<int>(ref->Is3DLoaded() ? Read(ref).open : std::uint8_t{ RefState::kUnknown }), static_cast<int>(Read(ref).locked), ref->IsActivationBlocked() ? 1 : 0,
				factionId ? std::format(" faction={}", !actor || !faction ? "-" : actor->IsInFaction(faction) ? "1" : "0") : "");
		}
		if (words[0] == "late") {
			// The host's game: the session's list, with this area, is heard right behind our player's next walk into it, as when
			// they walk in while the list is on its way after a load (a moment no lane can hit).
			const auto id = words.size() == 2 ? DevLine::Hex(words[1]) : std::nullopt;
			if (!id || !RefRules::Shareable(*id)) {
				return "error: usage: refs late <hex form id>";
			}
			listBehind = *id;
			return std::format("late={:08X}", *id);
		}
		if (words[0] == "triggers") {
			// The trigger boxes within the radius (a reference with a primitive), nearest first, at most 40: each one's
			// class (TriggerRules), its scripts that answer OnTriggerEnter, where it is. The rig picks one to walk into.
			const auto radius = words.size() >= 2 ? DevLine::Number(words[1]) : std::optional<std::uint64_t>{ 3000 };
			const auto player = Player();
			const auto tes = RE::TES::GetSingleton();
			if (words.size() > 2 || !radius || *radius == 0 || *radius > 20000) {
				return "error: usage: refs triggers [radius 1-20000]";
			}
			if (!player || !tes || !LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			std::vector<std::pair<float, RE::TESObjectREFR*>> found;
			tes->ForEachReferenceInRange(player, static_cast<float>(*radius), [&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref != player && a_ref->extraList.HasType(RE::ExtraDataType::kPrimitive)) {
					found.emplace_back(Distance(player, a_ref), a_ref);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			std::ranges::sort(found, {}, &std::pair<float, RE::TESObjectREFR*>::first);
			std::string out = std::format("triggers={}", found.size());
			for (std::size_t i = 0; i < found.size() && i < 40; ++i) {
				const auto  ref = found[i].second;
				std::string scripts;
				const auto  does = AnswerOf(ref, &scripts).does;
				const auto at = ref->GetPosition();
				out += std::format(" | ref={:08X} class={} dist={:.0f} at=({:.0f},{:.0f},{:.0f}) enabled={} enter={} does={}", ref->GetFormID(),
					TriggerRules::ClassName(TriggerClassOf(ref)), found[i].first, at.x, at.y, at.z, ref->IsDisabled() ? 0 : 1, scripts.empty() ? "-" : scripts,
					scripts.empty() ? "-" : TriggerScripts::VerdictName(TriggerScripts::Judge(does)));
			}
			return out;
		}
		if (words[0] == "refuse") {
			if (words.size() != 2 || (words[1] != "on" && words[1] != "off")) {
				return "error: usage: refs refuse <on|off>";
			}
			refuseUses = words[1] == "on";
			logs::info("World: friends' uses of mechanisms are {} here (the developer channel)", refuseUses ? "refused" : "made again");
			return std::format("refuse={}", refuseUses ? 1 : 0);
		}
		if (words[0] != "near" || words.size() > 3) {
			return "error: usage: refs [near [radius [kind]] | triggers [radius] | is <hex form id> | refuse <on|off>]";
		}
		const auto radius = words.size() >= 2 ? DevLine::Number(words[1]) : std::optional<std::uint64_t>{ 3000 };
		if (!radius || *radius == 0 || *radius > 20000) {
			return "error: usage: refs near [radius 1-20000]";
		}
		const auto player = Player();
		const auto tes = RE::TES::GetSingleton();
		if (!player || !tes || !LocalPlayer::InWorld()) {
			return "error: not in the world";
		}
		// This class's references within the radius, nearest first, at most 40 (one line each, " | " between): what
		// shares a lock or a use, and what shares an open state and has one (not every trigger box an activator is). Of one
		// kind only when asked: a dungeon's forty nearest are its trigger boxes, and its levers are further in.
		const std::string kind{ words.size() == 3 ? std::string_view{ words[2] } : std::string_view{} };
		std::vector<std::pair<float, RE::TESObjectREFR*>> found;
		tes->ForEachReferenceInRange(player, static_cast<float>(*radius), [&](RE::TESObjectREFR* a_ref) {
			if (!a_ref || a_ref == player) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const auto shares = RefRules::Of(FactsOf(a_ref));
			if (shares.lock || shares.use || (shares.open && RefRules::OpenOf(static_cast<int>(RE::BGSOpenCloseForm::GetOpenState(a_ref))) != RefState::kUnknown)) {
				found.emplace_back(Distance(player, a_ref), a_ref);
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		if (!kind.empty()) {
			std::erase_if(found, [&](const auto& a_found) { return RefRules::KindName(FactsOf(a_found.second)) != kind; });
		}
		std::ranges::sort(found, {}, &std::pair<float, RE::TESObjectREFR*>::first);
		std::string out = std::format("near={}", found.size());
		for (std::size_t i = 0; i < found.size() && i < 40; ++i) {
			out += " | " + Line(found[i].second);
		}
		return out;
	}

	std::string One(std::string_view a_args)
	{
		const auto id = FormsCommand::ParseHex(a_args);
		const auto ref = id ? Find(*id) : nullptr;
		if (!ref) {
			return "error: usage: ref <hex id of a reference loaded here>";
		}
		return Line(ref);
	}

	std::string Use(std::string_view a_args)
	{
		const auto id = FormsCommand::ParseHex(a_args);
		const auto ref = id ? Find(*id) : nullptr;
		const auto player = Player();
		if (!ref || !player || !ref->Is3DLoaded()) {
			return "error: usage: use <hex id of a reference loaded here>";
		}
		logs::info("World: the developer channel has our player use {:08X}", ref->GetFormID());
		// The stack's own count, as the game passes it (+1648F0 into +2F11B0): with 0, a dropped stack gives nothing.
		// A reference whose script blocks its activation (BlockActivation: ExtraFlags bit 0, read by +172810) is used
		// all the same: +2F11B0 queues its activate event for the scripts (+2FA990) and returns false, having skipped
		// only the game's own handling (an ore vein's, a harvest's). The rig counts what the event did (refs: uses=).
		const bool blocked = ref->IsActivationBlocked();
		ActionLog::Did("use", ref);
		if (ref->ActivateRef(player, 0, nullptr, ref->extraList.GetCount(), false)) {
			return "used";
		}
		if (blocked) {
			logs::info("World: {:08X} blocks its activation: its activate event went to its scripts alone", ref->GetFormID());
			return "used";
		}
		return "error: the game refused it";
	}

	// The runs that wait now in a function that takes its time. One that waits is not run by the script machine meanwhile, so its
	// frames stand still.
	std::string ScriptsAsleep(std::string_view a_word)
	{
		const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm || a_word.empty()) {
			return "error: usage: script asleep <word>";
		}
		std::size_t all = 0;
		std::size_t found = 0;
		std::string out;
		RE::BSSpinLockGuard guard{ vm->runningStacksLock };
		for (const auto& [id, stack] : vm->allRunningStacks) {
			if (!stack || stack->state != RE::BSScript::Stack::State::kWaitingOnLatentFunction) {
				continue;
			}
			++all;
			for (auto frame = stack->top; frame; frame = frame->previousFrame) {
				const auto function = frame->owningFunction.get();
				const auto name = function ? std::format("{}.{}", function->GetObjectTypeName().c_str(), function->GetName().c_str()) : std::string{};
				if (name.contains(a_word)) {
					++found;
					out += out.size() < 600 ? std::format(" {}:{}", id, name) : "";
					break;
				}
			}
		}
		return std::format("asleep={} found={}{}", all, found, out);
	}

	std::string Scripts(std::string_view a_args)
	{
		if (const auto words = DevLine::Words(a_args); words.size() == 2 && words[0] == "asleep") {
			return ScriptsAsleep(words[1]);
		}
		const auto id = FormsCommand::ParseHex(a_args);
		const auto ref = id ? Find(*id) : nullptr;
		const auto quest = id && !ref ? RE::TESForm::LookupByID<RE::TESQuest>(*id) : nullptr;
		if (!ref && !quest) {
			return "error: usage: script <hex id of a quest or of a reference loaded here> | asleep <word>";
		}
		// Each Papyrus script bound to the reference: its name, its state, and its own whole-number and true/false
		// variables (properties' too, as "::Name_var"), in the order the script declares them. What a mechanism's use
		// changed in its script (a pillar's face, a lever's "done"), for the rig to compare between two games.
		using namespace RE::BSScript;
		const auto vm = Internal::VirtualMachine::GetSingleton();
		const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		if (!policy) {
			return "error: the script machine is not there";
		}
		std::size_t               count = 0;
		std::string               out;
		std::vector<RE::VMHandle> handles;
		if (ref) {
			handles.push_back(policy->GetHandleForObject(ref->GetFormType(), ref));
		} else {
			handles.push_back(policy->GetHandleForObject(quest->GetFormType(), quest));
			RE::BSReadLockGuard reading{ quest->aliasAccessLock };
			for (const auto alias : quest->aliases) {
				if (alias && alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID) {
					handles.push_back(policy->GetHandleForObject(alias->GetVMTypeID(), alias));
					const auto held = static_cast<RE::BGSRefAlias*>(alias)->GetReference();
					out += std::format(" {}={:08X}", alias->aliasName.c_str(), held ? held->GetFormID() : 0);
				}
			}
		}
		for (const auto handle : handles) {
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			if (const auto it = vm->attachedScripts.find(handle); it != vm->attachedScripts.end()) {
				for (const auto& script : it->second) {
					const auto object = script.get();
					const auto type = object ? object->GetTypeInfo() : nullptr;
					if (!type) {
						continue;
					}
					++count;
					out += std::format(" | {} state={}", type->GetName(), object->currentState.empty() ? "-" : object->currentState.c_str());
					const auto vars = type->GetVariableIter();
					for (std::uint32_t i = 0; vars && i < type->GetNumVariables(); ++i) {
						const auto value = object->GetVariable(vars[i].name);
						if (!value) {
							continue;
						}
						if (value->IsInt()) {
							out += std::format(" {}={}", vars[i].name.c_str(), value->GetSInt());
						} else if (value->IsBool()) {
							out += std::format(" {}={}", vars[i].name.c_str(), value->GetBool() ? 1 : 0);
						} else if (value->IsObject()) {
							if (const auto form = value->Unpack<RE::TESForm*>()) {
								out += std::format(" {}={:08X}", vars[i].name.c_str(), form->GetFormID());
							}
						}
					}
				}
			}
		}
		std::ranges::replace_if(out, [](char a_c) { return static_cast<unsigned char>(a_c) < 0x20; }, '_');
		return std::format("ref={:08X} scripts={}{}", *id, count, out.size() > (quest ? 3000u : 900u) ? out.substr(0, quest ? 3000 : 900) : out);
	}

	std::string Anims(std::string_view a_args)
	{
		const auto id = FormsCommand::ParseHex(a_args);
		if (!id || *id == 0) {
			return "error: usage: anims <hex id of a reference>";
		}
		// The animation events read on it here lately (while a use was watched or a friend's made here), oldest first, a
		// friend's use's made here marked with *: the rig compares the user's last with the watcher's.
		const auto entries = animRing.Of(*id);
		std::string events;
		for (const auto& entry : entries) {
			std::string name = entry.event;
			std::ranges::replace_if(name, [](char a_c) { return a_c == ' ' || a_c == ',' || a_c == '=' || static_cast<unsigned char>(a_c) < 0x20; }, '_');
			events += std::format("{}{}{}", events.empty() ? "" : ",", entry.made ? "*" : "", name);
		}
		std::string last = entries.empty() ? "-" : entries.back().event;
		std::ranges::replace_if(last, [](char a_c) { return a_c == ' ' || a_c == ',' || a_c == '=' || static_cast<unsigned char>(a_c) < 0x20; }, '_');
		return std::format("ref={:08X} played={} made={} last={} events={}", *id, entries.size(),
			std::ranges::count_if(entries, [](const UseRules::AnimRing::Entry& a_e) { return a_e.made; }), last, events.empty() ? "-" : events);
	}

	std::string Enables(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		const auto id = words.empty() ? std::nullopt : FormsCommand::ParseHex(words[0]);
		const auto radius = words.size() == 2 ? DevLine::Number(words[1]) : std::optional<std::uint64_t>{ static_cast<std::uint64_t>(UseRules::EFFECT_REACH) };
		const auto origin = id ? Find(*id) : nullptr;
		const auto tes = RE::TES::GetSingleton();
		if (!origin || !tes || words.size() > 2 || !radius || *radius == 0 || *radius > 20000) {
			return "error: usage: enables <hex id of a reference loaded here> [radius 1-20000]";
		}
		// The references near it whose enabling a use's effect can be (as a use's watch reads them), and which of them
		// are disabled now (hex ids, lowest first): the rig compares the two games' lists before and after a use.
		std::size_t                inRange = 0;
		std::vector<std::uint32_t> disabled;
		tes->ForEachReferenceInRange(origin, static_cast<float>(*radius), [&](RE::TESObjectREFR* a_ref) {
			if (PlacedOf(a_ref) != UseRules::Placed::kNot && Distance(origin, a_ref) >= 0.0f) {
				++inRange;
				if (a_ref->IsDisabled()) {
					disabled.push_back(a_ref->GetFormID());
				}
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		std::ranges::sort(disabled);
		std::string list;
		for (std::size_t i = 0; i < disabled.size() && i < 64; ++i) {
			list += std::format("{}{:08X}", list.empty() ? "" : ",", disabled[i]);
		}
		return std::format("ref={:08X} near={} disabled={} ids={}", *id, inRange, disabled.size(), list.empty() ? "-" : list);
	}
}
