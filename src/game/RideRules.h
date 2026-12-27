#pragma once

#include "Protocol.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

// Riding, the rules (docs/DESIGN.md, "Riding"; the game's side is src/game/Riding.cpp, the server's common/RideBook.h).
// A game says who of its own rides what: its player, and each NPC it runs. Every other game seats the actor that shows
// that rider (a friend's stand-in, a copy of the NPC) on the actor that shows the mount (its copy of the horse) through
// the engine's own way onto a mount, so the engine carries the rider in the saddle and plays the getting on and off:
// - Seat: a rider that should be on a mount and is not is put on in rounds: the mount activated by the rider (what the
//   game does when a player presses the button on a horse), the console's activate a moment later if that did not take
//   (both with the mount's activation unblocked); each round waits for the rider's and the mount's 3D, and 3 rounds 5 s
//   apart are tried before it is given up (said in `ride`). One on another mount, or on one it should not be on, is got
//   off.
// - Saddle: a seated rider far from its saddle is first finished onto it by the engine's quick put-on (which takes no
//   mount: it finishes the mount the rider's interaction names, so it is no way onto a mount for a rider that has none),
//   then put back on it by the update hook if that did not take.
// - Handover: an NPC's ride said by a game that no longer runs it is kept as it is for a moment, while its new runner
//   says it again (the same ride, or its end), so a copy is not pulled off its horse at every handover.
// - Ours: what our player and the NPCs we run ride, said again only when it changes.
// No game here: tests/RideTests.cpp.
namespace RideRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// A round starts once rider and mount have had their 3D this long (a seat on a skeleton still loading does not hold).
	inline constexpr auto READY_AFTER = 1s;
	// In a round: the console's activate this long after the first try, and the round over this long after it began.
	inline constexpr auto CONSOLE_AFTER = 2s;
	inline constexpr auto DIRECT_AFTER = 4s;  // a dragon only: the engine's seat without the climb, this long after the first try
	inline constexpr auto BUSY_MAX = 9s;  // a dragon only: a climb still on then hangs (the engine gives one up after 8 s itself)
	inline constexpr auto ROUND_LENGTH = 6s;
	inline constexpr auto JUMP_STUCK = 10s;  // in the air, where it waits with no end: said in the log (Seat::TellJump)
	inline constexpr auto JUMP_WAIT = 3s;  // a try held for its rider's graph's landing at most (Seat)
	inline constexpr auto ROUND_GAP = 5s;
	inline constexpr int  MAX_ROUNDS = 3;
	// A rider is got off no more often than this (the engine's getting off takes a moment to show).
	inline constexpr auto DISMOUNT_EVERY = 1s;
	// A seated rider this far from its mount (units, the two positions apart) for SADDLE_HOLD_AFTER is finished onto its
	// saddle (the quick put-on), and if still far SADDLE_HOLD_AFTER later, put back on it by the update hook, each second
	// it stays far: the engine carries a rider it seated, but not always one whose AI never runs. The rig's ride step
	// fails a ride in which either was needed.
	inline constexpr float SADDLE_FAR = 150.0f;
	inline constexpr auto  SADDLE_HOLD_AFTER = 1s;
	// An NPC's ride said by a game that no longer runs it is kept this long for its new runner to say it again.
	inline constexpr auto HANDOVER_WAIT = 3s;

	// What the engine says of one rider this game shows (a stand-in, a copy) and the mount it should be on.
	struct SeatFacts
	{
		bool wanted = false;     // its player or runner says it rides, on a mount this game shows
		bool ready = false;      // rider and mount are here with their 3D, for READY_AFTER
		bool onWanted = false;   // the engine has it on that mount
		bool onOther = false;    // the engine has it on another mount, or on one while it should be on foot
		bool busy = false;       // the engine is getting it on or off now: wait
		bool jumping = false;    // its graph is in a jump (bInJumpState): a try waits for its landing
		bool direct = false;     // the engine's seat without the climb may be tried last in a round (a dragon: DragonSeat::Direct)
		bool air = false;        // its game says that its mount is in the air: only the seat without the climb, and with a mount that can be got on so
		bool aloft = false;      // not on the wanted mount, which is in the air: nothing is tried, and all of it anew once it is down
	};

	enum class Act : std::uint8_t
	{
		kNone,
		kActivate,  // the mount activated by the rider (TESObjectREFR::ActivateRef)
		kConsole,   // the console's `<mount>.activate <rider>`
		kQuick,     // the engine's quick put-on (Actor::PutActorOnMountQuick): a seated rider finished onto its saddle
		kDismount,  // off whatever it is on (Actor::StopInteractingQuick)
		kHold,      // a seated rider put back on its saddle (placed where its mount is)
		kDirect,    // seated without the climb (DragonSeat::Direct)
		kFree,      // a climb that hangs is ended (DragonSeat::Free)
	};

	[[nodiscard]] constexpr std::string_view ActName(Act a_act)
	{
		switch (a_act) {
		case Act::kNone:
			return "none";
		case Act::kActivate:
			return "activate";
		case Act::kConsole:
			return "console";
		case Act::kQuick:
			return "quick";
		case Act::kDismount:
			return "dismount";
		case Act::kHold:
			return "hold";
		case Act::kDirect:
			return "direct";
		case Act::kFree:
			return "free";
		}
		return "?";
	}

	// Whether a stand-in shows its weapon, spells or fists out: as its player has them, but away while the engine gets
	// it on. The mount package's own step (+704C70, ID 39637, its procedure 0x16; SE +6707F0, ID 38638) puts no rider on a
	// horse whose weapon state is kDrawn or past it: it calls DrawWeaponMagicHands(false) and waits for the weapon to be away.
	// A player may draw in the saddle, so a stand-in made while its friend rides so (one who joins, loads or comes near) had
	// its sword out before it got on; the engine's sheathe was turned away for it (StandInRules::HoldsOffSheathe), and it
	// stood by the horse until its rounds were given up (seen on 0.3.0 and 0.3.1: three rounds, never on). Out again once it sits.
	[[nodiscard]] constexpr bool ShowsDrawn(bool a_drawn, bool a_gettingOn) { return a_drawn && !a_gettingOn; }

	// The climb of a rider the engine has on its mount: while the engine says it still gets on, and CLIMB_MAX at most, so a
	// flag the engine never clears does not keep its weapon away for the whole ride.
	inline constexpr auto CLIMB_MAX = 10s;

	class Climb
	{
	public:
		bool Step(bool a_seated, bool a_busy, Clock::time_point a_now)
		{
			if (!a_seated || !a_busy) {
				since.reset();
				return false;
			}
			since = since.value_or(a_now);
			return a_now - *since < CLIMB_MAX;
		}

	private:
		std::optional<Clock::time_point> since;
	};

	// One rider's seat: what to do each tick to have it where its player or runner says it is.
	//
	// Boarding: wanted on a mount here, not on it yet, and a round of tries under way or the engine getting it on or off.
	// A boarding rider is left to the engine as a seated one is (not placed where its friend is): its friend in the saddle
	// is about 128 u above the ground, and a stand-in put there falls, is in a jump when the next try comes, and is put up
	// there again each time the movement drive finds it below its path (the f6 run: 15 s of that after a save re-made it).
	// A rider or mount that loses its readiness in a round (its 3D gone, or not had for READY_AFTER again) is tried no
	// more in it, is not boarding (nothing the engine can get on), and its round still ends ROUND_LENGTH after it began:
	// a round once waited for readiness before its console's try and its end, so a rider that lost it after the round's
	// activate stayed boarding with one round and nothing tried for good (the 9e4870e gate's and gate030o's ride: rounds=1
	// tried=activate busy=0, no console, no give-up).
	// A rider whose graph is in a jump (bInJumpState) is not tried: the engine's mount (+6ABE40, ID 37905, its mount check +6D3720,
	// ID 38706) sets both actors getting on (boolFlags kGettingOnOffMount) and hands the rider the mount
	// package, whose getting on is its graph's; a graph in a jump turns it away, and the stand-in stays short of the
	// saddle (gate070432's ride save: the activate at jump=1 right after its landing, then busy=1 seated=0 for good). It
	// is boarding meanwhile (ready, wanted), so its graph is landed (RemotePlayers' Compare) and no walk is told it; the
	// round's clock waits with it (jumpWaits counts the ticks a try was held), for JUMP_WAIT at most: a graph its
	// landing never reaches is tried all the same.
	class Seat
	{
	public:
		Act Step(const SeatFacts& a_facts, Clock::time_point a_now)
		{
			const auto act = Next(a_facts, a_now);
			// In the air it is shown at its friend's place until it sits: left to the engine it would fall.
			boarding = a_facts.wanted && !seated && !givenUp && (a_facts.busy || (a_facts.ready && !a_facts.air && (roundStart.has_value() || (a_facts.jumping && jumpSince && a_now - *jumpSince < JUMP_WAIT))));
			return act;
		}

		[[nodiscard]] bool Seated() const { return seated; }
		[[nodiscard]] bool Boarding() const { return boarding; }
		[[nodiscard]] bool GivenUp() const { return givenUp; }
		[[nodiscard]] int  Rounds() const { return rounds; }
		[[nodiscard]] Act  LastTried() const { return tried; }
		[[nodiscard]] Act  SeatedBy() const { return seatedBy; }  // the last try before it was seen seated (none: it was on already)
		[[nodiscard]] std::uint32_t Dismounts() const { return dismounts; }
		[[nodiscard]] std::uint32_t UnreadyRounds() const { return unreadyRounds; }  // rounds in which rider or mount lost readiness
		// In the air, its graph in a jump for JUMP_STUCK: true once, for the log. It is not tried until that ends, and it may not.
		[[nodiscard]] bool TellJump(Clock::time_point a_now)
		{
			if (jumpTold || !waitsForJump || !jumpSince || a_now - *jumpSince < JUMP_STUCK) {
				return false;
			}
			return jumpTold = true;
		}
		[[nodiscard]] std::uint64_t JumpWaits() const { return jumpWaits; }  // ticks a try waited for its graph's landing

	private:
		Act Next(const SeatFacts& a_facts, Clock::time_point a_now)
		{
			waitsForJump = false;
			if (!a_facts.jumping) {
				jumpSince.reset();
				jumpTold = false;
			} else {
				jumpSince = jumpSince.value_or(a_now);
			}
			const bool jumping = a_facts.jumping && a_now - *jumpSince < JUMP_WAIT;
			seated = a_facts.wanted && a_facts.onWanted;
			if (a_facts.onOther || (!a_facts.wanted && a_facts.onWanted)) {
				const auto climbs = busySince;
				Reset();
				if (a_facts.busy && a_facts.direct) {  // a climb that hangs would keep it on for good
					busySince = climbs.value_or(a_now);
					if (a_now - *busySince >= BUSY_MAX) {
						busySince = a_now;
						return Act::kFree;
					}
				}
				if (a_facts.busy || (lastDismount && a_now - *lastDismount < DISMOUNT_EVERY)) {
					return Act::kNone;
				}
				lastDismount = a_now;
				++dismounts;
				return Act::kDismount;
			}
			if (!a_facts.wanted) {
				Reset();
				givenUp = false;
				rounds = 0;
				return Act::kNone;
			}
			if (seated) {
				if (!seatedSince) {
					seatedSince = a_now;
					seatedBy = tried;
				}
				const auto climbs = busySince;
				const auto freed = frees;
				Reset();
				rounds = 0;
				givenUp = false;
				if (a_facts.busy && a_facts.direct) {  // linked to a dragon, the climb still on
					busySince = climbs.value_or(a_now);
					frees = freed;
					if (a_now - *busySince >= BUSY_MAX && frees < MAX_ROUNDS) {
						busySince = a_now;
						++frees;
						return Act::kFree;
					}
				}
				return Act::kNone;
			}
			seatedSince.reset();
			if (std::exchange(air, a_facts.air) != a_facts.air) {
				Reset();  // up or down: another way, tried anew
				rounds = 0;
				givenUp = false;
			}
			if (a_facts.aloft) {
				Reset();
				rounds = 0;
				givenUp = false;
				return Act::kNone;
			}
			busySince = a_facts.busy ? std::optional{ busySince.value_or(a_now) } : std::nullopt;
			if (a_facts.busy && a_facts.direct && !givenUp && a_now - *busySince >= BUSY_MAX) {
				busySince.reset();  // looked at again before anything else is tried
				if (++frees >= MAX_ROUNDS) {
					givenUp = true;
				}
				return Act::kFree;
			}
			if (a_facts.busy || givenUp) {
				return Act::kNone;
			}
			if (!roundStart) {
				if (!a_facts.ready || (nextRound && a_now < *nextRound)) {
					return Act::kNone;
				}
				if (jumping || (air && a_facts.jumping)) {  // in the air for as long as it takes: the seat there asks for no jump, and takes no other way
					++jumpWaits;
					waitsForJump = true;
					return Act::kNone;
				}
				roundStart = a_now;
				if (air) {
					step = 3;
					unreadyInRound = false;
					return Tried(Act::kDirect);
				}
				step = 1;
				unreadyInRound = false;
				return Tried(Act::kActivate);
			}
			const auto in = a_now - *roundStart;
			if (!a_facts.ready) {
				unreadyInRound = true;
			} else if (jumping && !air) {
				++jumpWaits;
				if (step == 1 && in >= CONSOLE_AFTER) {
					roundStart = a_now - CONSOLE_AFTER;  // its console's try once landed, the round's end after it
				}
				return Act::kNone;
			} else if (a_facts.direct && step < 3 && in >= DIRECT_AFTER) {
				step = 3;  // past the round's length too: the engine may have been busy with the climb all of it
				return Tried(Act::kDirect);
			} else if (step == 1 && in >= CONSOLE_AFTER && in < ROUND_LENGTH) {
				step = 2;
				return Tried(Act::kConsole);
			}
			if (in >= ROUND_LENGTH) {
				roundStart.reset();
				step = 0;
				++rounds;
				unreadyRounds += unreadyInRound ? 1 : 0;
				unreadyInRound = false;
				if (rounds >= MAX_ROUNDS) {
					givenUp = true;
				} else {
					nextRound = a_now + ROUND_GAP;
				}
			}
			return Act::kNone;
		}

		Act Tried(Act a_act)
		{
			tried = a_act;
			return a_act;
		}
		void Reset()
		{
			roundStart.reset();
			nextRound.reset();
			busySince.reset();
			frees = 0;
			step = 0;
		}

		bool                             seated = false;
		bool                             boarding = false;
		bool                             givenUp = false;
		bool                             air = false;  // SeatFacts::air at the last look that wanted a seat
		int                              rounds = 0;
		int                              step = 0;
		std::optional<Clock::time_point> roundStart;
		std::optional<Clock::time_point> nextRound;
		std::optional<Clock::time_point> busySince;
		int                              frees = 0;  // climbs ended since it was last seated, or tried anew
		std::optional<Clock::time_point> lastDismount;
		std::optional<Clock::time_point> seatedSince;
		Act                              tried = Act::kNone;
		Act                              seatedBy = Act::kNone;
		std::uint32_t                    dismounts = 0;
		bool                             unreadyInRound = false;
		std::uint32_t                    unreadyRounds = 0;
		std::uint64_t                    jumpWaits = 0;
		std::optional<Clock::time_point> jumpSince;
		bool                             jumpTold = false;
		bool                             waitsForJump = false;  // at the last tick
	};

	// A seated rider far from its saddle: SADDLE_FAR from its mount for SADDLE_HOLD_AFTER, it is finished onto it by the
	// engine (kQuick), once in each far stretch; still far SADDLE_HOLD_AFTER later, put back on it (kHold), and again
	// each SADDLE_HOLD_AFTER it stays far. Near again: a new stretch.
	class SaddleWatch
	{
	public:
		// a_far: a dragon's saddle is farther from its feet (DragonSeatRules::SADDLE_FAR).
		Act Step(float a_gap, Clock::time_point a_now, float a_far = SADDLE_FAR)
		{
			if (!(a_gap > a_far)) {
				farSince.reset();
				finished = false;
				return Act::kNone;
			}
			farSince = farSince.value_or(a_now);
			if (a_now - *farSince < SADDLE_HOLD_AFTER) {
				return Act::kNone;
			}
			farSince = a_now;  // the next try a second on
			if (!finished) {
				finished = true;
				++quicks;
				return Act::kQuick;
			}
			++holds;
			return Act::kHold;
		}
		[[nodiscard]] std::uint64_t Quicks() const { return quicks; }
		[[nodiscard]] std::uint64_t Holds() const { return holds; }

	private:
		std::optional<Clock::time_point> farSince;
		bool                             finished = false;
		std::uint64_t                    quicks = 0;
		std::uint64_t                    holds = 0;
	};

	// What a rider got off its mount is read by, once the engine has it on none.
	struct GraphLeftFacts
	{
		bool onMount = false;  // the engine has it on a mount again
		bool busy = false;     // the engine is getting it on or off, it is boarding, or something else has its body: a kill
		                       // move, a fall (thrown by its horse), furniture
		bool sits = false;     // its sit state is not normal: the engine is not done with the ride, or furniture has it
		bool riding = false;   // its graph's bIsRiding
	};

	// A graph left riding by a rider the engine has on nothing. The quick way off (StopInteractingQuick, +6D2A40; SE
	// +62E390) sends the graph back to standing by an action of its own and ends the ride whether or not it was taken; and
	// every action is refused while a graph's bIsSynced is on and the actor is in a paired animation (+6E1CA0; SE +63CAA0),
	// as the climb onto a horse is. So a rider got off as it still climbs is on foot for the engine, while its graph goes
	// on into the saddle for good (seen on 0.3.1-rc1: bIsSynced 1 and bIsRiding 0 as it was got off; bIsSynced 0 and
	// bIsRiding 1 half a second later, and still after it had walked), and turned the kneeling away. A rider is watched
	// for GRAPH_WATCH after its ride ends, however it ended, and a graph that rides for GRAPH_STILL with nothing under it is
	// reset by the engine's own action (ActionResetGraph), up to GRAPH_TRIES times, GRAPH_AGAIN apart.
	inline constexpr auto        GRAPH_WATCH = 5s;
	inline constexpr auto        GRAPH_STILL = 300ms;
	inline constexpr auto        GRAPH_AGAIN = 1s;
	inline constexpr std::size_t GRAPH_TRIES = 5;

	class GraphLeft
	{
	public:
		enum class Do : std::uint8_t
		{
			kWatch,
			kReset,  // its graph reset now
			kDone,   // no longer watched
		};

		Do Step(const GraphLeftFacts& a_facts, Clock::time_point a_now)
		{
			if (a_facts.onMount) {
				return Do::kDone;  // another ride: its own end begins a new watch
			}
			if (a_facts.busy || !since) {
				since = a_now;
			}
			if (a_facts.busy || !a_facts.riding || a_facts.sits) {
				ridingSince.reset();
				return a_now - *since < GRAPH_WATCH ? Do::kWatch : Do::kDone;
			}
			ridingSince = ridingSince.value_or(a_now);
			if (a_now - *ridingSince < GRAPH_STILL || (askedAt && a_now - *askedAt < GRAPH_AGAIN)) {
				return Do::kWatch;
			}
			if (tries >= GRAPH_TRIES) {
				return Do::kDone;
			}
			askedAt = a_now;
			++tries;
			return Do::kReset;
		}

		[[nodiscard]] std::size_t Tries() const { return tries; }

	private:
		std::optional<Clock::time_point> since;        // the engine has it on nothing, and is done with it
		std::optional<Clock::time_point> ridingSince;  // and its graph rides
		std::optional<Clock::time_point> askedAt;
		std::size_t                      tries = 0;
	};

	// Whether a rider that got off is forgotten: its graph is done with (GraphLeft::Do::kDone) and its weapon no longer
	// watched since a reset (StandInRules::LostDraw), or it is on a mount again.
	[[nodiscard]] constexpr bool ForgetGotOff(bool a_graphDone, bool a_weaponWatched, bool a_onMount) { return a_onMount || (a_graphDone && !a_weaponWatched); }

	// An NPC's ride kept while its runner changes (HANDOVER_WAIT): a_stale, the ride was said by a game that does not run
	// the NPC now (as this game was told). True while it is kept as it is (nothing tried on the rider); false once it is
	// not stale, or stale for HANDOVER_WAIT (no longer believed: its rider is got off).
	class Handover
	{
	public:
		bool Holds(bool a_stale, Clock::time_point a_now)
		{
			if (!a_stale) {
				staleSince.reset();
				return false;
			}
			staleSince = staleSince.value_or(a_now);
			return a_now - *staleSince < HANDOVER_WAIT;
		}

	private:
		std::optional<Clock::time_point> staleSince;
	};

	// Who of ours rides, as this game said it last: each change is said once (an end too, of a ride it said began).
	// Rider: Protocol::Ride's player (ours) or an NPC key.
	class Said
	{
	public:
		struct Mount
		{
			Mount() = default;
			Mount(Protocol::NpcKey a_key, bool a_air = false) :
				key(a_key), air(a_air) {}

			Protocol::NpcKey key;
			bool             air = false;  // Protocol::Ride::air
			bool operator==(const Mount&) const = default;
		};
		struct Rider
		{
			std::uint32_t    player = 0;
			Protocol::NpcKey npc;
			auto operator<=>(const Rider&) const = default;
		};

		// a_now: every rider of ours and what it rides now (mount id 0: on foot, or on a mount that is shared with no
		// game). Returns the rides to send: each that began, changed mount, took off or landed, and the end of each said before and not on
		// now (gone from the list, or on foot).
		std::vector<Protocol::Ride> Changes(const std::map<Rider, Mount>& a_now)
		{
			std::vector<Protocol::Ride> out;
			for (const auto& [rider, mount] : a_now) {
				const auto said = mounts.find(rider);
				if (mount.key.id == 0) {
					continue;
				}
				if (said != mounts.end() && said->second == mount) {
					continue;
				}
				mounts[rider] = mount;
				out.push_back(Protocol::Ride{ .player = rider.player, .rider = rider.npc, .mount = mount.key, .on = true, .air = mount.air });
			}
			// Handed to us on a horse another game said it rode, and on foot here: its end, said once.
			for (const auto& rider : handed) {
				if (!mounts.contains(rider)) {
					out.push_back(Protocol::Ride{ .player = rider.player, .rider = rider.npc, .mount = {}, .on = false });
				}
			}
			handed.clear();
			for (auto it = mounts.begin(); it != mounts.end();) {
				const auto now = a_now.find(it->first);
				if (now == a_now.end() || now->second.key.id == 0) {
					out.push_back(Protocol::Ride{ .player = it->first.player, .rider = it->first.npc, .mount = {}, .on = false });
					it = mounts.erase(it);
				} else {
					++it;
				}
			}
			return out;
		}

		// An NPC handed to this game that another game said rides: the next Changes says what it rides here, even on
		// foot (its end), so the session hears it from its new runner. On a mount here it is said as any new ride is.
		void HandedOver(const Rider& a_rider) { handed.insert(a_rider); }

		// A new session, or a world gone: nothing said yet (an NPC handed to another game is said by that game).
		void Forget(const Rider& a_rider) { mounts.erase(a_rider); }
		void Clear()
		{
			mounts.clear();
			handed.clear();
		}
		[[nodiscard]] std::size_t Count() const { return mounts.size(); }
		[[nodiscard]] const std::map<Rider, Mount>& Mounts() const { return mounts; }

	private:
		std::map<Rider, Mount> mounts;
		std::set<Rider>        handed;
	};

	// ---- An actor leaving the world while in a ride ----
	//
	// The engine does not get a rider off a mount that is disabled or deleted: our player stays in the saddle of a horse
	// with no AI process left, the camera's target still that horse (PlayerCamera::SetMountCamera, +8F9AA0, sets the
	// target to the mount), and the next time the third-person camera's free rotation ends
	// (ThirdPersonState::SetFreeRotationMode, +8FDB50, AE 50904, from PlayerCamera::Update +8F8680) it turns that horse
	// (Actor::SetHeading, +693050, AE 37611), which, for a mount whose rider is the player, writes the heading into the
	// mount's process (+723430, AE 39879) and reads a null one: the crash the rig saw 100 s after its console deleted the
	// horse the host rode. So nothing of ours leaves the world while our player rides it.
	//
	// Leave: an actor this game sends out of the world (a stand-in, a copy of a spawn: RemotePlayers' graveyard) is
	// disabled only once it is in no ride. Our player on it: got off the game's own way (Actor::Dismount, +6AC260, AE
	// 37906, the Papyrus Actor.Dismount's body: the dismount package and animation on both, the camera back through the
	// engine's own end of the ride), asked again every LEAVE_ASK_EVERY while the engine refuses (no room to get off, a
	// jump), and waited for however long it takes: never quick (StopInteractingQuick ends the interaction; that it also ends the
	// camera's horse mode is not shown). A stand-in or a copy on it, or it on a mount: the engine's quick end (StopInteractingQuick,
	// +6D2A40, AE 38697), asked again each LEAVE_ASK_EVERY, and after LEAVE_WAIT_OTHERS it goes anyway (no camera of ours
	// reads either of them; as before this rule). While the engine gets anyone on or off, it waits.
	inline constexpr auto LEAVE_ASK_EVERY = 3s;
	inline constexpr auto LEAVE_WAIT_OTHERS = 5s;
	// Our player still on it this long: the log says so once (it stays in the world until our player is off).
	inline constexpr auto LEAVE_STUCK = 15s;

	struct LeaveFacts
	{
		bool ourPlayer = false;  // our player rides it
		bool other = false;      // it rides a mount, or another actor (a stand-in, a copy, an NPC) rides it
		bool busy = false;       // the engine is getting it, or its rider, on or off now
	};

	enum class LeaveAct : std::uint8_t
	{
		kGo,        // in no ride (or its other rider's wait is over): on its way out
		kWait,      // not yet
		kDismount,  // our player off it, the game's way (Actor::Dismount)
		kQuick,     // off its mount, or its rider off it, at once (Actor::StopInteractingQuick)
	};

	[[nodiscard]] constexpr std::string_view LeaveActName(LeaveAct a_act)
	{
		switch (a_act) {
		case LeaveAct::kGo:
			return "go";
		case LeaveAct::kWait:
			return "wait";
		case LeaveAct::kDismount:
			return "dismount";
		case LeaveAct::kQuick:
			return "quick";
		}
		return "?";
	}

	class Leave
	{
	public:
		LeaveAct Step(const LeaveFacts& a_facts, Clock::time_point a_now)
		{
			ourPlayer = a_facts.ourPlayer;
			if (!a_facts.ourPlayer && !a_facts.other) {
				return LeaveAct::kGo;
			}
			since = since.value_or(a_now);
			if (!a_facts.ourPlayer && a_now - *since >= LEAVE_WAIT_OTHERS) {
				return LeaveAct::kGo;
			}
			if (a_facts.busy) {
				return LeaveAct::kWait;
			}
			if (asked && a_now - *asked < LEAVE_ASK_EVERY) {
				return LeaveAct::kWait;
			}
			asked = a_now;
			++asks;
			return a_facts.ourPlayer ? LeaveAct::kDismount : LeaveAct::kQuick;
		}

		// Our player on it for LEAVE_STUCK since it was sent out: true once (the log says so).
		[[nodiscard]] bool TellStuck(const LeaveFacts& a_facts, Clock::time_point a_now)
		{
			if (told || !a_facts.ourPlayer || !since || a_now - *since < LEAVE_STUCK) {
				return false;
			}
			told = true;
			return true;
		}

		[[nodiscard]] bool          Waited() const { return since.has_value(); }  // it was in a ride when sent out, or since
		[[nodiscard]] std::uint32_t Asks() const { return asks; }
		// Our player was on it at the last step (its AI is left running meanwhile).
		[[nodiscard]] bool OurPlayer() const { return ourPlayer; }

	private:
		bool                             ourPlayer = false;
		std::optional<Clock::time_point> since;
		std::optional<Clock::time_point> asked;
		std::uint32_t                    asks = 0;
		bool                             told = false;
	};

	// LostMount: our player's mount taken out of the world by anything else (a script, a quest, the console, a friend's
	// use): seen disabled or deleted while our player is still on it. The game's own way off (Actor::Dismount) is tried
	// while the mount still has its AI process (Dismount reads it only behind its own null checks, but the engine's way off
	// plays on both), every LEAVE_ASK_EVERY, LOST_TRIES times. A mount with no process left, or still refused after those
	// tries: nothing the game offers gets our player off safely (StopInteractingQuick's end of the ride reads the mount's
	// movement controller, +73CD00, and is not shown to end the camera's horse mode): the log says so once, nothing done.
	inline constexpr int LOST_TRIES = 5;

	struct LostFacts
	{
		bool aboard = false;      // our player is on a mount
		bool gone = false;        // that mount is disabled or deleted
		bool hasProcess = false;  // and still has its AI process
		bool busy = false;        // the engine is getting our player on or off now
	};

	enum class LostAct : std::uint8_t
	{
		kNone,
		kDismount,  // Actor::Dismount on our player
		kCannot,    // no safe way off: said once
	};

	class LostMount
	{
	public:
		LostAct Step(const LostFacts& a_facts, Clock::time_point a_now)
		{
			if (!a_facts.aboard || !a_facts.gone) {
				*this = {};
				return LostAct::kNone;
			}
			if (a_facts.busy) {
				return LostAct::kNone;
			}
			if (!a_facts.hasProcess || tries >= LOST_TRIES) {
				if (told) {
					return LostAct::kNone;
				}
				told = true;
				return LostAct::kCannot;
			}
			if (asked && a_now - *asked < LEAVE_ASK_EVERY) {
				return LostAct::kNone;
			}
			asked = a_now;
			++tries;
			return LostAct::kDismount;
		}
		[[nodiscard]] int Tries() const { return tries; }

	private:
		std::optional<Clock::time_point> asked;
		int                              tries = 0;
		bool                             told = false;
	};

	// Why the engine's way off a mount (Actor::Dismount, +6AC260, AE 37906) would refuse a rider now, read from the same
	// facts it reads, in its order: the rider on a mount at all (+285A30: alive, with an interaction), not getting on or off
	// already (the actor's flag 8), a mount found through that interaction (+6D32C0), the mount not in the air (+6747F0: its
	// character controller's state 2), the rider's graph not in a jump (bInJumpState). kNone: none of those; for the player
	// the engine then asks only for room beside the mount (+725C00, +1063E80), which is not read here. A refusal of the
	// button and of the console's DismountActor (+36A6D0, the same call) both come from one of these. For `ride`'s line.
	// `ride order` (the rig's and the lanes' set-up): which horse of the load order is picked. Only one the engine lets
	// anybody mount: a horse in a carriage's harness is a horse by its race, but no mount by its flag (kIsAMount), so no
	// rider ever gets on it. Of the others the nearest with its 3D, else the nearest the game holds.
	struct HorseSeen
	{
		bool  mount = false;
		bool  loaded = false;
		float distance = 0.0f;
	};

	[[nodiscard]] inline bool BetterHorse(const HorseSeen& a_horse, const HorseSeen* a_best)
	{
		if (!a_horse.mount) {
			return false;
		}
		return !a_best || (a_horse.loaded != a_best->loaded ? a_horse.loaded : a_horse.distance < a_best->distance);
	}

	inline constexpr int CHARACTER_IN_AIR = 2;  // hkpCharacterStateType's in the air, as +6747F0 compares it

	struct DismountFacts
	{
		bool onMount = false;   // the engine has the rider on a mount (+285A30)
		bool busy = false;      // getting on or off now (flag 8)
		bool hasMount = false;  // its mount is found (+6D32C0)
		int  mountState = -1;   // the mount's character controller's state; -1: none
		bool jumping = false;   // the rider's graph's bInJumpState
	};

	enum class DismountBlock : std::uint8_t
	{
		kNone,
		kNotOn,
		kBusy,
		kNoMount,
		kMountInAir,
		kJump,
	};

	[[nodiscard]] constexpr DismountBlock DismountBlocked(const DismountFacts& a_facts)
	{
		if (!a_facts.onMount) {
			return DismountBlock::kNotOn;
		}
		if (a_facts.busy) {
			return DismountBlock::kBusy;
		}
		if (!a_facts.hasMount) {
			return DismountBlock::kNoMount;
		}
		if (a_facts.mountState == CHARACTER_IN_AIR) {
			return DismountBlock::kMountInAir;
		}
		return a_facts.jumping ? DismountBlock::kJump : DismountBlock::kNone;
	}

	[[nodiscard]] constexpr std::string_view DismountBlockName(DismountBlock a_block)
	{
		switch (a_block) {
		case DismountBlock::kNone:
			return "none";
		case DismountBlock::kNotOn:
			return "notOn";
		case DismountBlock::kBusy:
			return "busy";
		case DismountBlock::kNoMount:
			return "noMount";
		case DismountBlock::kMountInAir:
			return "mountInAir";
		case DismountBlock::kJump:
			return "jump";
		}
		return "?";
	}

	// A ride a friend's game says, as this game takes it: a player's only from that player, an NPC's only from the game
	// that runs it now (a_runner: who this game was told runs it; 0 nobody).
	[[nodiscard]] inline bool Believed(const Protocol::Ride& a_ride, std::uint32_t a_sender, std::uint32_t a_runner)
	{
		if (a_ride.player != 0) {
			return a_sender == 0 || a_ride.player == a_sender;
		}
		return a_sender == 0 || a_runner == a_sender;
	}
}
