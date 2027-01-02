#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What each game decides about the NPCs near its player (docs/DESIGN.md, "NPCs"): which to ask to run and which to let
// go of, how often to send the states of the ones it runs, when a copy of another game's NPC follows its runner and
// when it is left to its own AI, which of the runner's graph events its copies play and when, and what gear a copy puts
// on. The server's side is common/NpcBook.h; the game's is src/game/NpcSync.cpp. No game here: tests/NpcTests.cpp.
namespace NpcRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// ---- who runs it ----

	// A game asks again for an NPC it was refused, or got no answer for, no sooner than this.
	inline constexpr auto CLAIM_EVERY = 1s;
	// An NPC nobody runs is asked for by the game whose player is nearest it (within CLAIM_MARGIN of the nearest friend),
	// so it starts in the game where it is most likely to be fought; after CLAIM_ANYWAY_AFTER by any game that has it
	// (the nearest friend's game may not have it loaded).
	inline constexpr float CLAIM_MARGIN = 500.0f;
	inline constexpr auto  CLAIM_ANYWAY_AFTER = 2s;
	// A game whose player fights an NPC claims it this often (the server keeps it with the first fighter; its own
	// fights keep it there).
	inline constexpr auto FIGHT_EVERY = 2s;
	// A fight with our player counts this long after its last blow, or after the NPC last targeted our player.
	inline constexpr auto FIGHT_HOLD = 10s;
	// The runner lets go of an NPC its player is this far from when a friend is HANDOFF_MARGIN nearer, so the NPC runs
	// where it is seen from close by: the friend's game asks for it (an NPC fought here or following our player stays).
	inline constexpr float HANDOFF_FAR = 6000.0f;
	inline constexpr float HANDOFF_MARGIN = 1000.0f;
	// An NPC that follows our player but is run by another game is asked for this often (it may follow theirs too). One
	// we run that follows our player is said to (kFollower) as it starts following and this often after, however we got
	// it, so the server's book (common/NpcBook.h, FOLLOWS_LAPSE) keeps it from a friend's stray blow or talk; once it
	// stops following, we say kHave once, and a friend who hired it can have it.
	inline constexpr auto FOLLOWER_EVERY = 15s;

	// Our world stands still while a menu that pauses the game is up (Main::Update, +658870, AE ID 36564; SE +5B2FF0,
	// 35565, skips the actors' updates then), but goes on telling the session of the NPCs it runs: they stood where they
	// were in every friend's game. So once it has stood this long, the NPCs a friend is near go to that friend's game
	// (F4Multiplayer's rule and its times, PauseHandOff.h). Not:
	// - one that follows our player, carries them, or is what the menu is about (the merchant, whose pocket it is: held);
	// - one our player fights: let go of, its fight would go on against whoever is there, or end. Our game stops saying it
	//   fights it, though, so a friend whose player fights it too has it as soon as the book's own wait is over
	//   (NpcBook::TAKEOVER_COOLDOWN).
	// - one that saw our player's crime or is after them, and a guard in a scene here: only our game knows of the crime, and
	//   the scene is ours. Both go on being said, so a friend's crime takes neither.
	// - one in a scene of ours at all (held): its lines and walks are made here, and wait with our world.
	// And a game that stands still asks for no NPC a friend could run. Once it goes on, the usual rules hold again: an NPC
	// handed over stays with the friend until they leave it behind, so it never trades back and forth.
	inline constexpr auto  STOPPED_AFTER = 5s;
	inline constexpr float STOPPED_FRIEND_WITHIN = 6000.0f;

	// Whether our player fought it within FIGHT_HOLD. a_stopped: how long our world has stood still. A fight does not pass
	// while nothing in our world moves: one whose last blow was just before the menu is still on, however long the menu.
	[[nodiscard]] inline bool FoughtLately(Clock::time_point a_last, Clock::time_point a_now, std::optional<Clock::duration> a_stopped)
	{
		return a_now - a_stopped.value_or(Clock::duration::zero()) - a_last < FIGHT_HOLD;
	}
	// ... and once it goes on, after a_stood: that time is no part of the fight's ten seconds then either. The moment its last
	// blow counts from.
	[[nodiscard]] inline Clock::time_point FightGoesOn(Clock::time_point a_last, Clock::time_point a_now, Clock::duration a_stood)
	{
		return std::min(a_last + a_stood, a_now);
	}

	enum class Owner
	{
		kNobody,
		kUs,
		kOther,
	};

	enum class Ask
	{
		kNone,
		kHave,
		kFight,
		kRelease,
		kFollower,
		kCrime,
		kScene,
	};

	struct Facts
	{
		Owner                            owner = Owner::kNobody;
		std::optional<Clock::time_point> unownedSince;  // when this game first saw it with nobody running it
		std::optional<float>             ours;          // our player's distance from it; none in another space
		std::optional<float>             nearestFriend;  // the nearest friend's distance from it, in its space, one whose own world stands still left out; none: no friend there
		bool                             fighting = false;    // our player fought or talked to it within FIGHT_HOLD
		// It saw our player's crime, warns them, or is a guard who is after them (src/game/CrimeRules.h, Concerned): what it
		// does about it (the bounty, the warning, the arrest) runs in its own AI, so in the game that runs it, and only our
		// game knows of the crime.
		bool                             sought = false;
		bool                             staged = false;      // a guard we run in a scene here: said, so no friend's crime calls it away
		// We are the host, and a quest of ours sent it where it is while another game ran it elsewhere (PlaceRules::Do::kAsk).
		bool                             sent = false;
		// In a fight where another game runs it, which a script there leads it through (FightRules::StaysInFight).
		bool                             ledThere = false;
		bool                             followsUs = false;   // it follows our player (a follower, a summon, a mount)
		bool                             spawn = false;       // made as this game ran (a summon): no other game has it to run
		// A mount ridden here (docs/DESIGN.md, "Riding"): by our player or an NPC we run (ridden: it goes with its rider
		// at once, not at the follower's pace), or by an NPC another game runs (riddenThere: that game runs it).
		bool                             ridden = false;
		bool                             riddenThere = false;
		// A body we ran that died flying and still falls (Crash): kept until it lies still, so its crash states go on from
		// one game (handed over now, its new runner would never send them).
		bool                             crashing = false;
		bool                             inPair = false;  // in a paired animation here (a kill move): it changes hands after it, not in it
		std::optional<Clock::time_point> lastClaim;     // our last claim of it, of any kind
		// Our last kFollower claim of it, kept until we say kHave or kRelease of it: none, the book has not heard from us
		// that it follows our player (or has heard that it stopped).
		std::optional<Clock::time_point> saidFollows;
		std::optional<Clock::duration>   stopped;       // how long our world has stood still (a menu that pauses it); none: it runs
		bool                             cast = false;  // of a scene our game leads (Scenes): however far our player gets, it stays while our world runs
		bool                             held = false;  // whatever our world does, it stays: the menu up is about it, or its death is ours to say
	};

	// How long our world has stood still, from a look every frame.
	class StoppedClock
	{
	public:
		std::optional<Clock::duration> See(bool a_stopped, Clock::time_point a_now)
		{
			if (!a_stopped) {
				over = since ? a_now - *since : Clock::duration::zero();
				since.reset();
				return std::nullopt;
			}
			over = Clock::duration::zero();
			since = since.value_or(a_now);
			return a_now - *since;
		}
		// How long it stood still, at the one look that finds it going on again; else nothing.
		[[nodiscard]] Clock::duration Over() const { return over; }

	private:
		std::optional<Clock::time_point> since;
		Clock::duration                  over{ 0 };
	};

	// A friend's game is the better place for it: our player is in another space than it (it walked through a door our
	// player didn't) or far from it, and a friend is in its space, HANDOFF_MARGIN nearer.
	[[nodiscard]] inline bool BetterThere(const Facts& a_facts)
	{
		if (!a_facts.nearestFriend) {
			return false;
		}
		return !a_facts.ours || (*a_facts.ours > HANDOFF_FAR && *a_facts.nearestFriend + HANDOFF_MARGIN < *a_facts.ours);
	}

	[[nodiscard]] inline Ask Decide(const Facts& a_facts, Clock::time_point a_now)
	{
		const auto since = [&](Clock::duration a_every) { return !a_facts.lastClaim || a_now - *a_facts.lastClaim >= a_every; };
		// Our world stands still, and a friend near it could run it.
		const bool stands = a_facts.stopped && !a_facts.held;
		const bool theirs = stands && a_facts.nearestFriend && *a_facts.nearestFriend <= STOPPED_FRIEND_WITHIN;
		if (a_facts.spawn) {
			// Ours alone (common/NpcBook.h refuses it to anyone else): kept while it is loaded here, and asked for at once
			// when nobody runs it. Letting it go would only have it asked for again.
			return a_facts.owner == Owner::kNobody && since(CLAIM_EVERY) ? Ask::kHave : Ask::kNone;
		}
		switch (a_facts.owner) {
		case Owner::kUs:
			if (a_facts.crashing || a_facts.inPair) {
				return Ask::kNone;
			}
			if (a_facts.riddenThere && !a_facts.ridden) {
				// A mount an NPC of another game's rides goes with its rider: that game asks for it (as its follower).
				return since(CLAIM_EVERY) ? Ask::kRelease : Ask::kNone;
			}
			if (a_facts.followsUs) {
				// The book hears it follows our player, whether we got it as a follower or hired it after.
				if (!a_facts.saidFollows || a_now - *a_facts.saidFollows >= FOLLOWER_EVERY) {
					return Ask::kFollower;
				}
			} else if (a_facts.saidFollows) {
				// It stopped following our player (dismissed): the book hears so.
				return Ask::kHave;
			}
			if (a_facts.fighting) {
				return since(FIGHT_EVERY) && !theirs ? Ask::kFight : Ask::kNone;
			}
			if (a_facts.followsUs) {
				return Ask::kNone;
			}
			if (a_facts.sought) {
				// Kept however far our player gets, and said, so a friend it is after as well does not take it meanwhile.
				return since(FIGHT_EVERY) ? Ask::kCrime : Ask::kNone;
			}
			if (theirs && *a_facts.stopped >= STOPPED_AFTER) {
				return since(CLAIM_EVERY) ? Ask::kRelease : Ask::kNone;
			}
			// With no friend near, nobody needs it run elsewhere more than here.
			if (!a_facts.cast && BetterThere(a_facts)) {
				return Ask::kRelease;
			}
			return a_facts.staged && a_facts.nearestFriend && since(FIGHT_EVERY) ? Ask::kScene : Ask::kNone;
		case Owner::kOther:
			if (a_facts.inPair) {
				return Ask::kNone;
			}
			if (a_facts.ledThere) {
				return Ask::kNone;
			}
			if (a_facts.fighting && !stands) {
				return since(FIGHT_EVERY) ? Ask::kFight : Ask::kNone;
			}
			if (a_facts.followsUs) {
				// A mount our rider sits on is asked for at the claim rate: rider and mount move in one game.
				return since(a_facts.ridden ? CLAIM_EVERY : FOLLOWER_EVERY) ? Ask::kFollower : Ask::kNone;
			}
			if (a_facts.sent && !stands) {
				// As for a crime: refused while its runner's player fights or talks to it, it follows them, or it is a guard after
				// them or in a scene there. A fight would take it from the last two.
				return since(FIGHT_EVERY) ? Ask::kCrime : Ask::kNone;
			}
			return a_facts.sought && !stands && since(FIGHT_EVERY) ? Ask::kCrime : Ask::kNone;
		case Owner::kNobody:
			break;
		}
		if (!since(CLAIM_EVERY)) {
			return Ask::kNone;
		}
		if (a_facts.followsUs) {
			return Ask::kFollower;
		}
		if (theirs) {
			return Ask::kNone;
		}
		if (a_facts.fighting) {
			return Ask::kFight;
		}
		if (a_facts.sought) {
			return Ask::kCrime;
		}
		const bool nearest = !a_facts.nearestFriend || (a_facts.ours && *a_facts.ours <= *a_facts.nearestFriend + CLAIM_MARGIN);
		// After the wait, any game that has it asks (the nearest friend's game may not list it: disabled in that save, or
		// not among its loaded actors), but never one that would let go of it again at once (BetterThere): that would
		// trade it back and forth every few seconds. Nobody runs it then, and each game's own AI shows it.
		const bool waited = a_facts.unownedSince && a_now - *a_facts.unownedSince >= CLAIM_ANYWAY_AFTER && !BetterThere(a_facts);
		return nearest || waited ? Ask::kHave : Ask::kNone;
	}

	[[nodiscard]] constexpr Protocol::ClaimWhy WhyOf(Ask a_ask)
	{
		switch (a_ask) {
		case Ask::kFight:
			return Protocol::ClaimWhy::kFight;
		case Ask::kRelease:
			return Protocol::ClaimWhy::kRelease;
		case Ask::kFollower:
			return Protocol::ClaimWhy::kFollower;
		case Ask::kCrime:
			return Protocol::ClaimWhy::kCrime;
		case Ask::kScene:
			return Protocol::ClaimWhy::kScene;
		default:
			return Protocol::ClaimWhy::kHave;
		}
	}

	// ---- its states ----

	// The runner sends an NPC's state this often: 20 a second with a friend near it, or in a fight in a space a friend is in (a
	// copy is drawn StateBuffer's delay behind, which holds two of them), else 10. With no friend in its space nobody sees a copy
	// move, whatever goes on around our own player: only its place is kept known, as one that went away says it (PlaceRules'
	// AWAY_EVERY). The readers of that place take five seconds for recent (StateBuffer::STALE_AFTER, PlaceRules' RECENT,
	// PLACED_WAITS), so a few lost ones do no harm. One that died in the air is followed as before until it lies still: our own
	// game reads by these looks when that is.
	inline constexpr auto  FAST_EVERY = 50ms;
	inline constexpr auto  SLOW_EVERY = 100ms;
	inline constexpr auto  ALONE_EVERY = 1000ms;
	inline constexpr float FAST_WITHIN = 3000.0f;

	// a_nearestFriend: of those in its space; none there: none.
	[[nodiscard]] inline Clock::duration SendEvery(bool a_inCombat, std::optional<float> a_nearestFriend, bool a_crashing = false)
	{
		if (!a_nearestFriend) {
			return a_crashing ? Clock::duration{ SLOW_EVERY } : Clock::duration{ ALONE_EVERY };
		}
		return a_inCombat || *a_nearestFriend < FAST_WITHIN ? Clock::duration{ FAST_EVERY } : Clock::duration{ SLOW_EVERY };
	}

	// Whether its state goes out now: when its time has come, or at once as a friend comes into its space, or it into theirs.
	[[nodiscard]] constexpr bool SendsNow(bool a_due, bool a_wasAlone, bool a_friendInSpace)
	{
		return a_due || (a_wasAlone && a_friendInSpace);
	}

	// When the one after it is due. One sent before its time (SendsNow) begins its pace anew: held to the old one, the friend who just
	// came in would have nothing more until the slow second is over.
	[[nodiscard]] constexpr Clock::time_point NextState(Clock::time_point a_now, Clock::time_point a_wasDue, Clock::duration a_every)
	{
		return a_now >= a_wasDue && a_now - a_wasDue < a_every ? a_wasDue + a_every : a_now + a_every;
	}

	// The numbers of each NPC's states, for the whole session. A copy takes only a state newer than the newest it holds
	// (StateBuffer::Push), so a runner that let go of an NPC and has it again (a scan that missed it for a moment: a
	// script disabled it, its 3D was not loaded for a frame; a load; a door there and back) goes on from its last number
	// instead of starting at 1 again, which a copy would refuse until it passed the old count.
	class Sequences
	{
	public:
		std::uint32_t Next(const Protocol::NpcKey& a_key) { return ++numbers[a_key]; }
		void          Clear() { numbers.clear(); }

	private:
		std::map<Protocol::NpcKey, std::uint32_t> numbers;
	};

	// ---- its copies ----

	// Whose states a copy holds. They are dropped, to start over from the next one, when states come from another runner
	// than the one held, or from the same runner after the NPC changed hands (through nobody too): whatever the runner
	// numbered them, the copy never refuses its runner's new states for being older than ones it was sent before.
	struct Feed
	{
		std::uint32_t runner = 0;
		bool          handsChanged = false;

		// The server said someone else runs it now, or nobody.
		void HandsChanged() { handsChanged = true; }

		// States (or gear) of it from a_runner came: true when the copy's states and events must be dropped first.
		bool From(std::uint32_t a_runner)
		{
			const bool over = handsChanged || runner != a_runner;
			runner = a_runner;
			handsChanged = false;
			return over;
		}
	};

	// A copy follows its runner's states (its AI off, placed where the runner's NPC is, its graph told what that NPC's
	// does) while there is a recent state in the space our player is in, within reach of our loaded world. Else it is
	// left to its own AI and walks its own way until the states come back (it is put where they say then): a runner
	// whose game is on a loading screen, an NPC that went through a door ours did not, one moved far by a script.
	inline constexpr float MIRROR_WITHIN = 8000.0f;
	// A flyer in the air (its state says it flies, or it crashes: Crash) is followed further. A dragon circles wide over
	// a fight, high up: left to its own AI past MIRROR_WITHIN it would fly its own way in each game, and come back to the
	// fight from another side than its runner's (or land elsewhere). Up to FLYER_MIRROR_WITHIN, and only over cells this
	// game has loaded: the loaded grid's edge can be as near as two cells (8192 u) along an axis at the default grid, and a
	// copy placed beyond it would lose its 3D and its cell.
	inline constexpr float FLYER_MIRROR_WITHIN = 12000.0f;

	enum class Mode
	{
		kMirror,
		kSilent,     // no recent state
		kElsewhere,  // its runner has it in another space than our player's
		kFar,        // its runner has it further from our player than MIRROR_WITHIN (in the air: FLYER_MIRROR_WITHIN, or not over a loaded cell)
		kTalking,    // our player talks with it here (a_talksWithUs)
	};

	// a_overLoaded: where its runner has it is over a cell this game has loaded (asked only of a flyer past MIRROR_WITHIN).
	// a_talksWithUs: it is the speaker of our player's conversation (MenuTopicManager::speaker, the Dialogue Menu open),
	// or the actor our player just activated (Conversations::TalkTarget: the greeting begins on the activation).
	// Such a copy is left to its own AI for the talk, whoever runs it: a mirrored copy gets UpdateNoAI in place of
	// Actor::Update (slot 0xAD, +67A7E0), which tends its sounds. The speaker's lines do not come from that update: the
	// MenuTopicManager calls Actor::UpdateInDialogue (+68CC00, slot 0x4C) itself, on an advance (+5EFE90) and each frame
	// while the menu is open (+5F0730), and the per-actor process update (+679D50, from the process lists) sets its
	// sound and voice done (UpdateSoundCallBack +68E150, Actor+0xE8 0x180), mirrored or not. So this alone did not give
	// the rig's talk with a copy its greeting (said=0 again with it). The talk claims the NPC meanwhile (a talk is a
	// fight: Decide), which the server may
	// hold with its runner for a while (common/NpcBook.h, TAKEOVER_COOLDOWN); the talk goes on regardless.
	// Never one placed for an NPC whose own is elsewhere here (a_placed): it is shut to activation, so no talk begins, but the
	// engine sends the activate event before it looks at that (+2F11B0, ID 19796; SE +296C00, ID 19369), and that event names our
	// player's TalkTarget. Such a copy counted as talking, was mirrored no longer, and was taken away in front of our player at
	// each press, and placed again a second later (seen in a game).
	[[nodiscard]] constexpr bool TalksWithUs(bool a_isTarget, bool a_spawn, bool a_placed) { return a_isTarget && !a_spawn && !a_placed; }
	[[nodiscard]] inline Mode CopyMode(bool a_recentState, bool a_sameSpace, std::optional<float> a_fromOurPlayer, bool a_inTheAir = false, bool a_overLoaded = true,
		bool a_talksWithUs = false)
	{
		if (a_talksWithUs) {
			return Mode::kTalking;
		}
		if (!a_recentState) {
			return Mode::kSilent;
		}
		if (!a_sameSpace) {
			return Mode::kElsewhere;
		}
		if (!a_fromOurPlayer) {
			return Mode::kFar;
		}
		if (*a_fromOurPlayer > MIRROR_WITHIN && !(a_inTheAir && a_overLoaded && *a_fromOurPlayer <= FLYER_MIRROR_WITHIN)) {
			return Mode::kFar;
		}
		return Mode::kMirror;
	}

	// A copy left to its own AI for being far (kFar: past MIRROR_WITHIN of our player) is still loaded here when it stands
	// in the loaded grid (five by five cells: 8192 u along an axis, more on a slant), and walks its own way there while its
	// runner's NPC walks its own: the rig saw grazing elk and wolves 8000-11000 u off its player shown nowhere near their
	// runners'. Such a copy, alive, is placed where its runner has it once it is FAR_SNAP off, at most every FAR_SNAP_EVERY,
	// its AI left running (the update hook places only mirrored copies, and an actor this far is not updated each frame).
	// So whoever looks out that far, or walks up to it, sees it about where it is in its runner's game.
	inline constexpr float FAR_SNAP = 512.0f;
	inline constexpr auto  FAR_SNAP_EVERY = 2s;
	// Never a player's follower (a_follower): their owner goes any distance, and ours would be thrown after them across the
	// land, with what our player gave them, and be saved there.
	[[nodiscard]] constexpr bool FarSnaps(Mode a_mode, bool a_alive, float a_offRunner, bool a_follower = false)
	{
		return a_mode == Mode::kFar && a_alive && !a_follower && a_offRunner > FAR_SNAP;
	}

	// A spawn's copy is there only while it is mirrored: left to its own AI, another game's summon is nobody's here and
	// fights our player (a 2 s grace for every copy not mirrored, on the rig, left summons' copies up to shoot the friend
	// and to die here as bodies kept, never taken away). It is taken away at the first
	// tick it is not, but for one placed less than SPAWN_LEAVE_AFTER ago and now elsewhere: the rig saw a made horse's copy
	// placed and taken away as elsewhere 0.26 s later (its runner's id given again to a new horse, its first states read
	// against the old one's), then the VM's own horse made at the same spot was no twin of it (the horse twice in both
	// games). A spawn whose runner sends no states (kSilent: dead, gone) or far is never kept for it.
	inline constexpr auto SPAWN_LEAVE_AFTER = 2s;
	// A copy let go of has its graph reset (NpcSync ResetLetGo: NotifyAnimationGraph "IdleForceDefaultState") only once our
	// player is in the world and has been for LOAD_SETTLE: the tick once ran from SKSE's task queue, not always on the game's main
	// thread (GameThread.h; now only the frame hook ticks), and a VM's tick froze for good just after a coc handed it 11 NPCs, inside the load (a trigger
	// entered "during a load" in that tick). An actor's graph read then may be one its loader is still building. Kept
	// pending meanwhile, reset after.
	inline constexpr auto LOAD_SETTLE = 3s;
	[[nodiscard]] constexpr bool GraphResetWaits(bool a_inWorld, Clock::duration a_sinceInWorld)
	{
		return !a_inWorld || a_sinceInWorld < LOAD_SETTLE;
	}

	// One in a paired animation is let go of after it. The reset takes its graph out of its half, and a kill move's victim is killed
	// by that half's own event alone (KillActor, +7CD430; SE +7217B0, ID 41757, or KillMoveEnd, +7CE420 to +6CC840; SE +722770, ID 41790, to +628190):
	// one that changed hands in the move was reset in it, and stood there alive with its kill move flag up (seen in a game).
	[[nodiscard]] constexpr bool ResetWaitsForPair(bool a_alive, bool a_inKillMove, bool a_held) { return a_alive && (a_inKillMove || a_held); }

	// A spawn's body placed again after a save (NpcSync BeforeSave) is placed alive and killed by its runner's word
	// (TendCopyHealth's kKill) once its 3D is loaded, a few frames later. Its runner sends no states of a body, so its mode
	// is silent from its first tick: the rig saw such a copy taken away (silent) 48 ms after it came back. It stays until
	// it dies here (then the body keep holds it, KeepsSpawnBody), or BODY_BACK_WAIT if the kill never comes.
	inline constexpr auto BODY_BACK_WAIT = 5s;
	// a_takenUp: it came back with its cell and shows its spawn again (CopyBack.h), and was not moved by its runner's states yet: they
	// are on their way, as our player is only just back near it. Silent, it stays as long as one just placed does.
	[[nodiscard]] constexpr bool SpawnLeaves(Mode a_mode, Clock::duration a_placedFor, bool a_bodyBack = false, bool a_takenUp = false)
	{
		if (a_bodyBack) {
			return a_placedFor >= BODY_BACK_WAIT;
		}
		return !(a_mode == Mode::kElsewhere || (a_takenUp && a_mode == Mode::kSilent)) || a_placedFor >= SPAWN_LEAVE_AFTER;
	}

	// Which actor shows an NPC of the load order that another game runs near our player: this game's own reference when it
	// is drawn here; else a copy placed for the time, as a spawn's is. Ours at home far away, in another cell, switched off
	// or dead in our story is never fetched, switched on or raised for it: our save keeps it as it is, and a copy is in no
	// save (NpcSync::BeforeSave). Only fetching what was drawn, a friend's follower, or an NPC a quest or an encounter had
	// moved in their game, was seen by nobody else.
	struct Ours
	{
		bool drawn = false;   // on, its 3D loaded, in a cell of the scene
		bool coming = false;  // on, its 3D not loaded or its cell not in the scene yet: drawn in a moment
		bool dead = false;
	};
	// What is read of ours for that. Its 3D alone says nothing: a cell our player left is only taken out of the scene
	// (TESObjectCELL::Detach, +2C73B0, ID 19130; SE +26C5D0, ID 18655: its state from attached to unattached) and kept in the
	// game's cell buffer with its actors and their 3D, seen by nobody. A friend's follower whose home we had just left, or who
	// left it with both of us, was held to be shown by that one.
	struct OursRead
	{
		bool on = false;  // in memory, in a cell, neither deleted nor switched off
		bool has3D = false;
		bool attached = false;   // its cell is in the scene
		bool attaching = false;  // and is being put there
		bool overHere = false;   // outside, over an attached cell of our player's worldspace: its own was let go under it as it was moved along (CellKeep)
		bool dead = false;
		Clock::duration waited{};  // how long it has been coming
	};
	// How long a copy waits for ours that is coming: one whose 3D never comes though its cell is here would hide the friend's.
	inline constexpr auto OURS_WAITS = 5s;
	[[nodiscard]] constexpr Ours OursHere(const OursRead& a_read)
	{
		const bool drawn = a_read.on && a_read.has3D && (a_read.attached || a_read.overHere);
		return { .drawn = drawn, .coming = a_read.on && !drawn && (a_read.attached || a_read.attaching) && a_read.waited < OURS_WAITS, .dead = a_read.dead };
	}
	// Whether this game has an NPC of the load order to run (Scan). The same question from the other side: the engine keeps an
	// actor that has its 3D in middle-high process though its cell was only let go into the buffer (Actor's process level,
	// +688E40, ID 37503; SE +5E4380, ID 36503), so the process lists alone still held one whose home our player had just left. It
	// stayed ours to run there, seen by nobody, and a friend's game that has it elsewhere was never asked for it.
	// What keeps one there ours a while longer: it follows our player, or fought them just now, and may come after them through
	// the door; or, run by us, it is in the middle of something that must end in one game.
	struct Held
	{
		bool followsUs = false;
		bool runHere = false;   // this game runs it; the rest counts only then
		bool fighting = false;  // our player fought it within FIGHT_HOLD
		bool ridden = false;    // by our player or an NPC we run: a mount goes with its rider
		bool inPair = false;    // a kill move or another pair, or a kill of one still owed
		bool crashing = false;  // a flyer's body still falls
		bool deathOwed = false;  // it died there, and the session was not told (LeftBehind); whoever runs it
	};
	[[nodiscard]] constexpr bool HereToRun(const OursRead& a_read, const Held& a_held)
	{
		const auto ours = OursHere(a_read);
		const bool held = a_held.followsUs || a_held.deathOwed || (a_held.runHere && (a_held.fighting || a_held.ridden || a_held.inPair || a_held.crashing));
		return a_read.on && a_read.has3D && (ours.drawn || ours.coming || held);
	}
	// The NPCs of a cell our player left that the engine still keeps in its buffer. One that was alive as we left and dies there
	// is this game's to say while nobody runs it, as it was when the NPC was still ours to run. Asked for as a fight until it is
	// said, or for AWAY_DEATH_FOR (the server refuses it: a friend's follower, one a friend fights).
	// A friend who runs it alive has the word on it, unless the kill is one only this game knows of (Kill). Any other death there
	// gives way to them, and ours is raised as we come back: the engine goes on with the fights in that buffer (an actor not in high process
	// fights by its "LowCombat" tree, +563850, ID 33271; SE +500080), where a chance is rolled and a hit dealt with no swing
	// (+8B2D00, ID 49044; SE +808110, ID 48029), so the beasts of a plain kill each other while nobody looks. That is no word on
	// the fight a friend standing there sees.
	inline constexpr auto AWAY_DEATH_FOR = 30s;
	// What the last kill of one here was, as the kill hook saw it.
	struct Kill
	{
		bool noBlow = false;  // no blow explains it: a script's (a quest's that waits on it), the console's
		bool ours = false;    // our player dealt it
	};
	class LeftBehind
	{
	public:
		// At each scan, for one not here to run otherwise. a_aliveUnrun: this game last had it alive with no other game running
		// it (Loaded::aliveUnrun). a_friendRuns: another game runs it now. a_said: the session has it dead.
		// Whether its death is owed.
		[[nodiscard]] bool Owes(std::uint32_t a_id, bool a_dead, bool a_aliveUnrun, Kill a_kill, bool a_friendRuns, bool a_said, Clock::time_point a_now)
		{
			seen.insert(a_id);
			if (!a_dead) {
				left[a_id].reset();
				return false;
			}
			auto it = left.find(a_id);
			const bool theirs = a_friendRuns && !a_kill.noBlow && !a_kill.ours;
			if (a_said || theirs || (it == left.end() && !a_aliveUnrun)) {
				left.erase(a_id);
				return false;  // told, the word of the friend who has it alive, or dead before we left
			}
			if (it == left.end()) {
				it = left.emplace(a_id, std::nullopt).first;
			}
			if (!it->second) {
				it->second = a_now;
			}
			return a_now - *it->second < AWAY_DEATH_FOR;
		}
		// After each scan: one it did not ask of is here again, or out of the buffer.
		void ScanDone()
		{
			std::erase_if(left, [&](const auto& a_one) { return !seen.contains(a_one.first); });
			seen.clear();
		}
		void Clear()
		{
			left.clear();
			seen.clear();
		}

	private:
		std::map<std::uint32_t, std::optional<Clock::time_point>> left;  // since when it is dead there: none, alive
		std::set<std::uint32_t>                                   seen;
	};
	// Whether a body another game does not have as ours is this game's to say (asked for as a fight, said once granted).
	[[nodiscard]] constexpr bool SaysDeath(bool a_owned, bool a_aliveUnrun, bool a_sessionDead, bool a_deathOwed)
	{
		return !a_sessionDead && (a_deathOwed || (!a_owned && a_aliveUnrun));
	}
	enum class ShownBy
	{
		kOurs,
		kWaits,  // for ours, coming: no copy is placed for that moment (one placed already stays for it)
		kPlaced,
		kNobody,  // it is something else in its runner's game, which is seen in its place: a copy placed for it goes, none is placed
	};
	// a_changed: its runner's game has it out of the world, something else in its place (Changes::Told). Ours, drawn, stands for
	// it unseen (Changes); a placed copy would be seen beside what it became.
	// a_bodyLies: the copy placed for it lies dead near our player (KeepsSpawnBody): it stays the one until it goes, or until
	// ours, drawn here, is dead too (the session's death reached it): never two bodies of one.
	[[nodiscard]] constexpr ShownBy WhoShows(Ours a_ours, bool a_bodyLies, bool a_changed = false)
	{
		if (a_bodyLies && !(a_ours.drawn && a_ours.dead)) {
			return ShownBy::kPlaced;
		}
		return a_ours.drawn ? ShownBy::kOurs : a_changed ? ShownBy::kNobody : a_ours.coming ? ShownBy::kWaits : ShownBy::kPlaced;
	}
	// Whether a_key is one of the load order, there once in each world: named by its reference alone, or with its owner (a player's
	// own horse: docs/DESIGN.md, "Your own horse"). A copy of it takes no scripts, unlike one of an NPC made as a game ran.
	[[nodiscard]] constexpr bool OfLoadOrder(const Protocol::NpcKey& a_key) { return !FormIds::IsRuntime(a_key.id); }

	// Whether the game may give an actor its base's own scripts as it is made or made ready again (TESInitScriptEvent, sent in
	// the placing call itself). Not a copy of a load-order NPC, while it is placed (a_placing) or since (a_placed): its base is
	// one of a kind, its scripts tell its story (a quest's stage at its death, a global, a rented room, a body cleaned away),
	// and our own runs them once, when the session's word reaches it. Told by what the copy is, so any mod's scripts are covered.
	// Nor a body placed again (after a save, or as our player comes back to it): its scripts ran when it died here. With them, the
	// second kill is a second death to them: a dragon's gives its soul again.
	[[nodiscard]] constexpr bool TakesScripts(bool a_placing, bool a_placed)
	{
		return !a_placing && !a_placed;
	}
	// How many such copies are placed in one tick (a friend coming with a whole party places them over a few).
	inline constexpr std::size_t PLACED_A_TICK = 2;

	// Whether a placed copy of a load-order NPC stays though it is not mirrored now: its runner's states stopped a short
	// while ago (a hand-over to another friend, a bad line: a_sinceState, since the last one). Its own AI has it meanwhile, so
	// not for long. A spawn's goes at once (SpawnLeaves).
	inline constexpr auto PLACED_WAITS = 5s;
	[[nodiscard]] constexpr bool PlacedWaits(bool a_spawn, Mode a_mode, Clock::duration a_sinceState)
	{
		return !a_spawn && a_mode == Mode::kSilent && a_sinceState < PLACED_WAITS;
	}

	// The engine's count of the dead of a base after a placed copy's kill (a_after; a_before: before it): as before it. Our own
	// of that base counts when the session's death reaches it, once, as without a copy.
	[[nodiscard]] constexpr std::uint16_t DeadCountKept(std::uint16_t a_before, std::uint16_t a_after)
	{
		return a_after > a_before ? static_cast<std::uint16_t>(a_after - 1) : a_after;
	}

	// A copy the furniture holds (Furniture::Held: not placed by its runner's states) only waiting by the furniture its
	// runner is in, not in it (its sit state normal: ActorState's word at +8, bits 14-17, as SetSitSleepState +6C2CC0
	// writes it), stays held only within WAIT_BY_MOST of where its runner is. Farther, it is placed where its runner is
	// (in its runner's furniture's spot, standing, until a way in takes), and held there from then on. Held where it
	// stood, it was left up to Furniture's HOLD_RADIUS (256 u) off its runner for as long as no way in took: every round
	// tried (3 x 8 s, 5 s apart), or for good when they were given up, or when the furniture is not here (the rig saw
	// copies 59-252 u off their seated runners and off where they were drawn).
	inline constexpr float WAIT_BY_MOST = 32.0f;
	[[nodiscard]] constexpr bool FurnitureHolds(bool a_held, bool a_inFurniture, float a_fromRunner)
	{
		return a_held && (a_inFurniture || a_fromRunner <= WAIT_BY_MOST);
	}

	// ---- a flyer's crash ----

	// A flyer that dies in the air (a dragon shot down) falls and slides along the ground before it lies still, in its
	// runner's game. A copy killed at once, where it was drawn, would drop straight down in each other game and lie there,
	// far from its runner's body (a dragon's body is where its soul is absorbed and its bones are looted). So its runner
	// goes on sending where its body is while it moves (NpcGraph::crash), every copy is kept alive and follows it, and
	// it is killed where its runner's body came to rest (HoldsDeath).
	//
	// The body lies still once it moved less than CRASH_STILL in CRASH_STILL_FOR; its crash is over after CRASH_MOST
	// whatever it does (a body caught on a slope that twitches).
	inline constexpr auto  CRASH_MOST = 20s;
	inline constexpr float CRASH_STILL = 5.0f;
	inline constexpr auto  CRASH_STILL_FOR = 1s;
	// A copy holds its runner's death while its last crash state is this fresh (its runner sends them 20 a second).
	inline constexpr auto  CRASH_FRESH = 500ms;

	// The runner's side: one NPC's crash, from the death it sees.
	class Crash
	{
	public:
		// Its NPC is dead (each frame it is seen dead): a_wasFlying, the last state sent of it before said it flew. Only
		// the first call after a Reset counts, so one that died on the ground and is lifted by a spell never crashes.
		void Died(bool a_wasFlying, Clock::time_point a_now)
		{
			if (started) {
				return;
			}
			started = true;
			active = a_wasFlying;
			since = a_now;
			stillSince = a_now;
			at.reset();
		}

		// Where its body is now: true while it still crashes (a state goes out), false once it lies still or it crashed for
		// CRASH_MOST, and from then on.
		bool Follow(float a_x, float a_y, float a_z, Clock::time_point a_now)
		{
			if (!active) {
				return false;
			}
			if (a_now - since >= CRASH_MOST) {
				active = false;
				return false;
			}
			const auto moved = [&] {
				const float dx = a_x - (*at)[0], dy = a_y - (*at)[1], dz = a_z - (*at)[2];
				return !(dx * dx + dy * dy + dz * dz <= CRASH_STILL * CRASH_STILL);
			};
			if (!at || moved()) {
				at = std::array<float, 3>{ a_x, a_y, a_z };
				stillSince = a_now;
			} else if (a_now - stillSince >= CRASH_STILL_FOR) {
				active = false;
				return false;
			}
			return true;
		}

		// It lives (or was never seen dead).
		void Reset() { *this = {}; }

		[[nodiscard]] bool Started() const { return started; }
		[[nodiscard]] bool Active() const { return active; }

	private:
		bool                                started = false;
		bool                                active = false;
		Clock::time_point                   since{};
		Clock::time_point                   stillSince{};
		std::optional<std::array<float, 3>> at;
	};

	// A copy's side: its runner's death is held (it is kept alive and followed) while its runner's crash states come, and
	// while its last state that said it flies is that fresh: the death (sent reliably) may come before the first crash
	// state (sent as states are), and a flyer that died in the air is followed from its first one.
	[[nodiscard]] inline bool HoldsDeath(std::optional<Clock::time_point> a_lastCrashState, std::optional<Clock::time_point> a_lastFlyingState, Clock::time_point a_now)
	{
		const auto fresh = [&](const std::optional<Clock::time_point>& a_at) { return a_at && a_now - *a_at < CRASH_FRESH; };
		return fresh(a_lastCrashState) || fresh(a_lastFlyingState);
	}

	// ---- a landing a copy missed ----

	// A flyer's copy lands and takes off by its runner's graph events. One that came while the copy's graph could not take
	// it is gone: seen in a game, a dragon left its perch and landed (FlyStopHasty) while its copy was still perched here.
	// Its furniture let go of the copy seconds later, it rose, and flew on the spot for the rest of the fight, turning away
	// each of its runner's attacks on the ground. It died flying, and its body fell through the ground.
	//
	// So a copy that flies while its runner stands is told to land: straight down where it is, then the game's other landing
	// (the only two of Skyrim.esm's idles for it that are no perch's and no crash's), then its flying is ended in the engine.
	class Grounding
	{
	public:
		enum class Step : std::uint8_t
		{
			kNone,
			kStraight,  // FlyStopHastyVertical
			kHasty,     // FlyStopHasty
			kState,     // the engine's own state of its flight
		};
		static constexpr auto AFTER = 1s;    // its runner's own events may still land it
		static constexpr auto BETWEEN = 3s;  // a landing takes its time

		// a_held: something else has it now (furniture, a pair, a knock).
		[[nodiscard]] Step Next(bool a_runnerStands, bool a_flies, bool a_held, Clock::time_point a_now)
		{
			if (!a_runnerStands || !a_flies || a_held) {
				*this = {};
				return Step::kNone;
			}
			if (!due) {
				due = a_now + AFTER;
			}
			if (a_now < *due) {
				return Step::kNone;
			}
			due = a_now + BETWEEN;
			told = told == Step::kNone ? Step::kStraight : told == Step::kStraight ? Step::kHasty : Step::kState;
			return told;
		}

	private:
		std::optional<Clock::time_point> due;
		Step                             told = Step::kNone;
	};

	// The mirror of it: a copy that stands while its runner flies. Its runner's take-off is one graph event too, and one that
	// came while the copy still landed was turned away (seen in a game): the copy followed its runner through the air for
	// 40 s with the graph and the controller of one on the ground. Such a controller takes no speed from the step it is
	// handed (Actor::Move's, +1064D20: only a flying one's speed is its step's), so whoever shot at it aimed where it was.
	//
	// So it is told to take off: straight up, then the game's other take-off, then its flight is begun in the engine, as the
	// engine's own combat does for a flyer that is not in the air yet (+46DE80). One turned away is not waited for.
	class TakingOff
	{
	public:
		enum class Step : std::uint8_t
		{
			kNone,
			kStraight,  // TakeOff_Vertical
			kPlain,     // TakeOff
			kState,     // the engine's own state of its flight
		};
		static constexpr auto AFTER = 1s;    // its runner's own events may still lift it
		static constexpr auto BETWEEN = 3s;  // a take-off takes its time

		// a_runnerFlies: never of one that perches. a_held: something else has it now (furniture, a pair, a knock, a rider's seat).
		[[nodiscard]] Step Next(bool a_runnerFlies, bool a_stands, bool a_held, Clock::time_point a_now)
		{
			if (!a_runnerFlies || !a_stands || a_held) {
				*this = {};
				return Step::kNone;
			}
			if (!due) {
				due = a_now + AFTER;
			}
			if (a_now < *due) {
				return Step::kNone;
			}
			due = a_now + BETWEEN;
			told = told == Step::kNone ? Step::kStraight : told == Step::kStraight ? Step::kPlain : Step::kState;
			return told;
		}

		// Its graph turned the last one away: the next one now.
		void TurnedAway(Clock::time_point a_now) { due = a_now; }

	private:
		std::optional<Clock::time_point> due;
		Step                             told = Step::kNone;
	};

	// An NPC's fly state, as the engine numbers them (+6AE9C0).
	enum class Fly : std::uint8_t
	{
		kNone,
		kTakeOff,
		kCruising,
		kHovering,
		kLanding,
		kPerching,
		kAction,
	};
	[[nodiscard]] constexpr bool InTheAir(Fly a_fly) { return a_fly != Fly::kNone && a_fly != Fly::kPerching; }

	// An NPC this game took over while it landed as a copy. The engine's AI ends a landing nowhere (it takes off from
	// standing, hovering and perching: +722E10): only the graph's own word of it does, and a graph cut short never says it.
	// Given this long, then its flight is ended; but one still on its way down from high up would fall the rest of it, so not before it
	// has been at one height for a moment, or for ever so long.
	inline constexpr auto LANDING_LASTS = 5s;
	inline constexpr auto LANDING_STILL = 1s;
	inline constexpr auto LANDING_MOST = 30s;
	enum class Landing
	{
		kOver,  // it landed, rose again, or is no longer ours to look at
		kWait,
		kEnd,
	};
	// a_still: how long its height has not changed.
	[[nodiscard]] constexpr Landing AfterTakeOver(bool a_landing, bool a_copyAgain, Clock::duration a_since, Clock::duration a_still)
	{
		if (!a_landing || a_copyAgain) {
			return Landing::kOver;
		}
		return a_since >= LANDING_MOST || (a_since >= LANDING_LASTS && a_still >= LANDING_STILL) ? Landing::kEnd : Landing::kWait;
	}

	// A copy's flight beside its runner's, each tick: whether it missed a landing or a take-off, and what it is told.
	//
	// A copy may be down before its runner: seen in a game, it was told to take off as its runner touched down, and flew on
	// the spot for 12 s. So a runner that is landing asks for no take-off, nor does one whose copy landed this short a time
	// ago (LANDING_LASTS): the runner, who began the same landing, is about to be down too.
	class FlightMend
	{
	public:
		struct Told
		{
			Grounding::Step land = Grounding::Step::kNone;
			TakingOff::Step rise = TakingOff::Step::kNone;
		};

		// a_held: something else has it now.
		[[nodiscard]] Told Next(bool a_runnerStands, bool a_runnerLands, Fly a_copy, bool a_held, Clock::time_point a_now)
		{
			if (a_copy == Fly::kLanding) {
				landedAt = a_now;
			}
			const bool flies = InTheAir(a_copy);
			const bool lands = a_runnerLands || (landedAt && a_now - *landedAt < LANDING_LASTS);
			return { grounding.Next(a_runnerStands, flies, a_held, a_now), takingOff.Next(!a_runnerStands && !lands, !flies, a_held, a_now) };
		}

		// Its graph turned a take-off away.
		void TurnedAway(Clock::time_point a_now) { takingOff.TurnedAway(a_now); }

	private:
		Grounding                        grounding;
		TakingOff                        takingOff;
		std::optional<Clock::time_point> landedAt;
	};

	// Whether this game kills now an NPC alive here that the session has dead (CopyHealth::KillsOnLoad): not while it is in
	// a kill move (the move kills it), nor while it is a copy whose runner's body crashes (HoldsDeath: it follows that body
	// and is killed where it came to rest). Either is killed afterwards if it still lives; meanwhile it stays the
	// session's dead and is never asked for, so nobody takes a falling body over mid-crash.
	[[nodiscard]] constexpr bool KillsSessionDeadNow(bool a_inKillMove, bool a_crashing)
	{
		return !a_inKillMove && !a_crashing;
	}

	[[nodiscard]] constexpr std::string_view ModeName(Mode a_mode)
	{
		switch (a_mode) {
		case Mode::kMirror:
			return "mirror";
		case Mode::kSilent:
			return "silent";
		case Mode::kElsewhere:
			return "elsewhere";
		case Mode::kFar:
			return "far";
		case Mode::kTalking:
			return "talking";
		}
		return "?";
	}

	// The runner's graph events its copies play: all but the walk's own (Gait.h works those out on each copy from the
	// states, as it does for a stand-in, so they would come twice) and names no graph takes. A graph's event names are
	// compared without case, as the game's string cache keeps them. An idle's end (IdleStop) is played: an actor's AI ends
	// its idle before it walks (+6F0E30, the actions IdleStop and IdleStopInstant), a copy's does not, and an idle that
	// drives it and is never ended turns the walk away. CyclicFreeze and CyclicCrossBlend are the movement controller's own
	// (its MovementMessageFreezeDirection handler, +6A92A0: state 0 or 3 sends CyclicFreeze, state 1 CyclicCrossBlend),
	// sent by every actor's engine as it walks and turns, never by its AI: a copy at weapon state 0 turned them away by the
	// dozen, and each was counted as a refusal of its runner's fight.
	inline constexpr std::array<std::string_view, 20> LOCAL_EVENTS{
		"moveStart",
		"moveStop",
		"SneakStart",
		"SneakStop",
		"SprintStart",
		"SprintStop",
		"JumpStandingStart",
		"JumpDirectionalStart",
		"JumpFall",
		"JumpFallDirectional",
		"JumpLand",
		"JumpLandDirectional",
		"JumpLandEnd",
		"SwimStart",  // the copy's own engine sends them, by its swim action (Water::SwimPlaced)
		"SwimStop",
		"turnStart",
		"turnStop",
		"StartIdleAnimationDriven",  // each game's engine sends its own (+725EF0), and it is kept from these (Gait::KeptFrom)
		"CyclicFreeze",              // the movement controller's (+6A92A0), on every actor
		"CyclicCrossBlend",          // the same
	};

	[[nodiscard]] inline bool SameName(std::string_view a_a, std::string_view a_b)
	{
		return std::ranges::equal(a_a, a_b, [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
	}

	// A graph event of getting on or off a mount, or of riding one (a rider's "HorseEnter", "HorseExit", its mounted
	// locomotion, a dragon rider's): each game's engine plays those itself as it seats a rider (docs/DESIGN.md, "Riding"),
	// so a friend's or a runner's are never played again on a stand-in or a copy, which may not be on its mount yet. Names
	// that, less a paired idle's "pa_" (the rider's "pa_HorseEnter"), start with "horse", or hold "mount" or "dragonrid",
	// in any case.
	[[nodiscard]] inline bool MountEvent(std::string_view a_event)
	{
		const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
		std::string name(a_event.size(), '\0');
		std::ranges::transform(a_event, name.begin(), lower);
		if (name.starts_with("pa_")) {
			name.erase(0, 3);
		}
		return name.starts_with("horse") || name.find("mount") != std::string::npos || name.find("dragonrid") != std::string::npos;
	}

	[[nodiscard]] inline bool Replayed(std::string_view a_event)
	{
		if (a_event.empty() || a_event.size() > Protocol::MAX_EVENT_NAME) {
			return false;
		}
		if (std::ranges::any_of(a_event, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; })) {
			return false;
		}
		if (MountEvent(a_event)) {
			return false;
		}
		return std::ranges::none_of(LOCAL_EVENTS, [&](std::string_view a_local) { return SameName(a_local, a_event); });
	}

	// A graph event to play again on a stand-in or a copy, and a stagger's size and way when it is one (set on the graph
	// before it, so it staggers as far and the same way: game/ReactionRules.h).
	struct Event
	{
		std::string                      name;
		std::optional<Protocol::Stagger> stagger;
		bool operator==(const Event&) const = default;
	};

	// A copy's events, each played when the copy is drawn at the moment its runner's graph took it: the copy is drawn a
	// delay behind its states (StateBuffer), so an attack starts where the runner's NPC started it, not ahead of its
	// walk. An event that says no time, or comes later than that point, plays at once; one that waited more than STALE
	// before the copy was drawn at it (a copy not drawn: its AI was its own meanwhile) is dropped.
	class ActionQueue
	{
	public:
		static constexpr std::size_t MAX = 32;
		static constexpr auto        STALE = 2s;

		void Push(std::string a_event, std::optional<Clock::time_point> a_at, Clock::time_point a_now) { Push(Event{ std::move(a_event), std::nullopt }, a_at, a_now); }

		void Push(Event a_event, std::optional<Clock::time_point> a_at, Clock::time_point a_now)
		{
			const auto at = (std::min)(a_at.value_or(a_now), a_now + STALE);  // a clock read wrong never holds the queue up
			auto       pos = std::upper_bound(queue.begin(), queue.end(), at, [](Clock::time_point a_t, const Entry& a_e) { return a_t < a_e.at; });
			queue.insert(pos, Entry{ at, std::move(a_event) });
			while (queue.size() > MAX) {
				queue.pop_front();
				++dropped;
			}
		}

		// The events due when the copy is drawn at a_drawn (now less the delay), in their order: their names.
		[[nodiscard]] std::vector<std::string> Due(Clock::time_point a_drawn)
		{
			std::vector<std::string> out;
			for (auto& event : DueEvents(a_drawn)) {
				out.push_back(std::move(event.name));
			}
			return out;
		}

		// The same, each with its stagger.
		[[nodiscard]] std::vector<Event> DueEvents(Clock::time_point a_drawn)
		{
			std::vector<Event> out;
			while (!queue.empty() && queue.front().at <= a_drawn) {
				if (a_drawn - queue.front().at > STALE) {
					++dropped;
				} else {
					out.push_back(std::move(queue.front().event));
				}
				queue.pop_front();
			}
			return out;
		}

		// Events no copy will play: the copy left the world, or its AI is its own.
		void Clear() { queue.clear(); }
		[[nodiscard]] std::size_t   Size() const { return queue.size(); }
		[[nodiscard]] std::uint64_t Dropped() const { return dropped; }

	private:
		struct Entry
		{
			Clock::time_point at;
			Event             event;
		};
		std::deque<Entry> queue;
		std::uint64_t     dropped = 0;
	};

	// ---- its runner's events its graph turned away ----

	// The last few names of a copy's runner's events its graph turned away, oldest first, for the dev reply
	// (refusedLast=): one word, the names joined by commas, a space or a comma in a name made an underscore; "none" before
	// any.
	class RecentNames
	{
	public:
		static constexpr std::size_t MAX = 4;

		void Add(std::string_view a_name)
		{
			std::string name{ a_name.substr(0, Protocol::MAX_EVENT_NAME) };
			std::ranges::replace_if(name, [](char a_c) { return a_c == ' ' || a_c == ','; }, '_');
			names.push_back(std::move(name));
			while (names.size() > MAX) {
				names.pop_front();
			}
		}

		[[nodiscard]] std::string Line() const
		{
			if (names.empty()) {
				return "none";
			}
			std::string out;
			for (const auto& name : names) {
				out += out.empty() ? "" : ",";
				out += name.empty() ? "_" : name;
			}
			return out;
		}

	private:
		std::deque<std::string> names;
	};

	// Each turned-away event is logged with the copy's graph state, the first REFUSALS_LOGGED of each copy and no more
	// than REFUSALS_LOGGED_ALL in a session: how many of a_new more to log, a_copy and a_all logged so far.
	inline constexpr std::uint64_t REFUSALS_LOGGED = 12;
	inline constexpr std::uint64_t REFUSALS_LOGGED_ALL = 200;

	[[nodiscard]] constexpr std::size_t RefusalsToLog(std::uint64_t a_copy, std::uint64_t a_all, std::size_t a_new)
	{
		const auto copyLeft = a_copy < REFUSALS_LOGGED ? REFUSALS_LOGGED - a_copy : 0;
		const auto allLeft = a_all < REFUSALS_LOGGED_ALL ? REFUSALS_LOGGED_ALL - a_all : 0;
		return static_cast<std::size_t>((std::min)({ copyLeft, allLeft, static_cast<std::uint64_t>(a_new) }));
	}

	// A spawn's copy that lies dead here (a summoned or commanded dragon, shot down; a friend's horse) is kept, though its
	// runner sends no more states for it, while our player is in its space within MIRROR_WITHIN of it, however long: its runner
	// has it as long, and says when it is gone or lets go of it. Its own death scripts run here as a load-order NPC's body's do (a dragon's soul absorbed once our player comes near, its skin
	// turned to bones; docs/DESIGN.md, "Dragon souls and word walls"), and taking it away would cut them off. And while our
	// player's container menu shows it (a_inOurMenu: LootSync's menu holder), however long or far: taken away under the
	// open menu, the takes after it named a container no longer there (the TLA+ spec KillLoot, finding F3).
	// a_gone: its runner said its engine deleted it (protocol 45, ClaimWhy::kGone): a summon's end, SummonCreatureEffect::
	// Finish (+5E3540, AE ID 34991) deleting it at once, or, for one in a high process, the fade it starts (+6FE170, AE ID
	// 39456) deleting it as the fade ends (+6FE1F0, AE ID 39457); both SetDelete, TESForm vtable slot 0x23. That body lies in
	// no world now, so the keep is not for it: only the open menu holds it. A dragon's or any other body its runner still
	// has keeps the keep.
	// a_fromOurPlayer: none in another space.
	[[nodiscard]] constexpr bool NearBody(std::optional<float> a_fromOurPlayer) { return a_fromOurPlayer && *a_fromOurPlayer <= MIRROR_WITHIN; }

	[[nodiscard]] constexpr bool KeepsSpawnBody(bool a_dead, std::optional<float> a_fromOurPlayer, bool a_inOurMenu = false, bool a_gone = false)
	{
		return a_dead && (a_inOurMenu || (!a_gone && NearBody(a_fromOurPlayer)));
	}

	// Whether a body that is no longer here, or goes now, is owed: placed again where it lay (PlacesBody) as our player comes
	// back, until its spawner's game says it is gone (a_gone, as above). Its runner may have let go of it or left the session
	// meanwhile (a_theirs: a friend's spawn whoever runs it, or one of the load order a friend runs): what it carries is still to be
	// had, and nobody else shows it. Only one our player went away from: one that went from beside them the game itself took
	// (a dead summon dissolved, before its runner's word of its end came).
	[[nodiscard]] constexpr bool OwesBody(bool a_wasDead, bool a_theirs, bool a_gone, std::optional<float> a_fromOurPlayer)
	{
		return a_wasDead && a_theirs && !a_gone && !NearBody(a_fromOurPlayer);
	}

	// Whether what is kept of a friend's spawn that nobody runs any more stays, though its copy is not here: its body is owed
	// (a_owed), or was placed a_placedFor ago and is not dead yet (a_comingBack). a_others: how many are kept so already.
	inline constexpr std::size_t MAX_UNRUN_BODIES = 64;  // as many as the loot of such bodies is held for (LootRules::SpawnBook)
	[[nodiscard]] constexpr bool KeepsUnrunBody(bool a_gone, bool a_owed, bool a_comingBack, Clock::duration a_placedFor, std::size_t a_others)
	{
		return !a_gone && (a_owed || (a_comingBack && a_placedFor < BODY_BACK_WAIT)) && a_others < MAX_UNRUN_BODIES;
	}

	// Whether a spawn's copy is placed at its runner's last state (a_mirrored), alive and with its scripts. Not one whose body is
	// owed: that state is up to StateBuffer::STALE_AFTER old and from before its death, and its scripts had that death already.
	// a_runnerDead: its runner's last word has it dead (raised since: it says it lives, and is placed as any).
	[[nodiscard]] constexpr bool PlacesLiving(bool a_mirrored, bool a_owed, bool a_runnerDead) { return a_mirrored && !(a_owed && a_runnerDead); }

	// A body owed (after a save, or our player's way back) is placed once our player is near it and the ground under it
	// is there: placed far off it would be taken away again at the next tick, and one in a cell not loaded falls through it.
	// A step nearer than it goes at, so our player walking along that edge does not have it come and go.
	inline constexpr float BODY_PLACED_WITHIN = 7000.0f;
	[[nodiscard]] constexpr bool PlacesBody(std::optional<float> a_fromOurPlayer, bool a_overLoadedCell)
	{
		return a_fromOurPlayer && *a_fromOurPlayer <= BODY_PLACED_WITHIN && a_overLoadedCell;
	}

	// What a copy that only we can show an NPC by needs now (NpcSync::PlaceOrTakeAway), and all that is asked for it.
	enum class Placing
	{
		kNothing,
		kPlace,       // alive, at its runner's last state
		kPlaceBody,   // the body it left, where it lay
		kForgetBody,  // that body never comes back: more was taken from it, or put into it, than is remembered for a new one
		kTakeAway,
	};
	[[nodiscard]] constexpr std::string_view PlacingName(Placing a_what)
	{
		switch (a_what) {
		case Placing::kNothing:
			return "nothing";
		case Placing::kPlace:
			return "place";
		case Placing::kPlaceBody:
			return "place its body";
		case Placing::kForgetBody:
			return "forget its body";
		case Placing::kTakeAway:
			return "take away";
		}
		return "?";
	}
	struct PlaceFacts
	{
		bool want = false;       // it is to be shown alive (PlacesLiving, and not a horse that is lent)
		bool spawn = false;      // its key names a spawner
		bool loadOrder = false;  // OfLoadOrder
		Mode mode = Mode::kMirror;
		bool here = false;           // an actor shows it here
		bool horseHeld = false;      // lent to us: the answer to our asking takes it up (HorseRules::CopyIs::kHeld)
		bool scriptsHooked = false;  // a copy can be placed without its base's scripts (TakesScripts)
		// To place it. The two that ask the game are asked only while no actor shows it.
		bool        mayPlace = false;    // the wait after the last one is over
		std::size_t placing = 0;         // how many were placed this tick already (PLACED_A_TICK)
		bool        made = false;        // one of the load order: its base is an NPC of this game's
		bool        overLoaded = false;  // its runner's place for it is in a cell that is loaded here
		bool        changed = false;     // it is something else in its runner's game (WhoShows)
		bool        oursComing = false;  // Ours::coming
		bool        comesBack = false;   // the copy it had is made again with its cell (CopyBack::Awaited)
		// The body it left.
		bool                 bodyOwed = false;  // OwesBody
		bool                 hasBase = false;
		bool                 cutShort = false;  // LootRules::SpawnBook::Cut
		std::optional<float> bodyFrom;          // how far from our player it lay; none: in another space
		bool                 bodyOverLoaded = false;
		// To take it away.
		bool                           keepBody = false;  // KeepsSpawnBody
		bool                           bodyLies = false;  // it is dead here, and a friend's game made it
		std::optional<Clock::duration> sinceState;        // since its runner's last state; none: there is none
		Clock::duration                placedFor{};
		bool                           bodyBack = false;  // SpawnLeaves
		bool                           takenUp = false;
	};
	[[nodiscard]] constexpr Placing WhatToPlace(const PlaceFacts& a_facts)
	{
		const auto& f = a_facts;
		if (f.want) {
			const bool ground = f.scriptsHooked && f.overLoaded;
			const bool can = f.spawn ? !f.comesBack && (!f.loadOrder || ground) :
			                           f.made && !f.changed && !f.oursComing && f.placing < PLACED_A_TICK && ground;
			return !f.here && f.mayPlace && can ? Placing::kPlace : Placing::kNothing;
		}
		if (f.bodyOwed && f.spawn && f.cutShort) {
			return Placing::kForgetBody;
		}
		if (!f.here) {
			// Placed alive, with no scripts, and killed at once by its runner's word (NpcSync, TendCopyHealth's kKill).
			const bool can = f.bodyOwed && f.hasBase && !f.changed && !f.oursComing && f.mayPlace && f.scriptsHooked && f.placing < PLACED_A_TICK;
			return can && PlacesBody(f.bodyFrom, f.bodyOverLoaded) ? Placing::kPlaceBody : Placing::kNothing;
		}
		// A spawn's copy is there only while it is mirrored: left to its own AI, another game's summon would be nobody's here.
		// A made NPC's body stays (its runner sends no states of a body).
		const bool stays = f.keepBody || f.bodyLies || f.horseHeld || (f.sinceState && PlacedWaits(f.spawn, f.mode, *f.sinceState));
		return !stays && SpawnLeaves(f.mode, f.placedFor, f.bodyBack, f.takenUp) ? Placing::kTakeAway : Placing::kNothing;
	}

	// Whether a copy no other game runs goes now: one run here now goes (our NPC shows it), one nobody runs goes once its
	// last state is old (kept a short while meanwhile, its own AI showing it, until another game takes it), and a spawn
	// its runner said gone (a_gone, above) goes at once; a body kept (KeepsSpawnBody) stays.
	[[nodiscard]] constexpr bool CopyGoes(bool a_nobody, bool a_fresh, bool a_gone, bool a_keepBody)
	{
		return (!a_nobody || !a_fresh || a_gone) && !a_keepBody;
	}

	// Whether a spawn's key is another NPC's now: the engine gives a run-time form id out again. The spawner says the old one
	// gone and runs one under the key again, or its own word of the NPC's base changed (one it only let go of, deleted since).
	// The spawner's word alone: another game that runs it reads the base off its own copy. The copy that shows the old one
	// goes then, a body too, and a new one is placed. One of the same base with no word of the old one's end is not known here.
	class KeyHolder
	{
	public:
		// It is run (again); a_gone: it was said gone, and its copy still stands here.
		[[nodiscard]] static constexpr bool Granted(bool a_gone, bool a_placedByUs) { return a_gone && a_placedByUs; }

		// A state of it, from a_runner of a spawn of a_spawner's: true once when it is another NPC than the one before.
		bool Said(std::uint32_t a_base, std::uint32_t a_runner, std::uint32_t a_spawner)
		{
			if (a_spawner == 0 || a_runner != a_spawner || a_base == 0) {
				return false;
			}
			const auto was = std::exchange(base, a_base);
			return was != 0 && was != a_base;
		}

	private:
		std::uint32_t base = 0;  // as its spawner last said
	};

	// A spawn of ours this game let go of as it unloaded (ClaimWhy::kRelease), or ours of the world a load has replaced: it may
	// be deleted while nobody looks, and its form id given to the next spawn, so its end is said then, before the next one is.
	struct LeftSpawn
	{
		std::uint32_t base = 0;  // as it was let go of (0: one no other game knows)
		bool          dead = false;

		// a_there: its handle still finds it, not deleted. a_idHeld: the engine would not give its id out now (a form has it, or
		// the save's records keep an unloaded one's). a_baseNow, a_deadNow: the NPC loaded under its id now (none: none is; 0: a base no other game knows).
		// One of the same base, no less alive, is taken for the same one loaded again.
		[[nodiscard]] constexpr bool Ended(bool a_there, bool a_idHeld, std::optional<std::uint32_t> a_baseNow, bool a_deadNow) const
		{
			if (a_there) {
				return false;
			}
			if (!a_idHeld) {
				return true;
			}
			return a_baseNow && ((*a_baseNow != 0 && base != 0 && *a_baseNow != base) || (dead && !a_deadNow));
		}
	};

	// Those watched, by form id. An NPC found under such an id is judged as it is seen (Seen), shared or not, before anything is
	// said of it: an end said later would end the new one in every book.
	template <class Handle>
	class LeftSpawns
	{
	public:
		static constexpr std::size_t MOST = Protocol::MAX_NPCS;

		void Leave(std::uint32_t a_id, Handle a_handle, LeftSpawn a_was)
		{
			if (watched.size() < MOST || watched.contains(a_id)) {
				watched[a_id] = { a_handle, a_was };
			}
		}
		// A load: every reference is another one now.
		void WorldGone()
		{
			for (auto& [id, one] : watched) {
				one.handle = {};
			}
		}
		// The NPC a_handle is loaded under a_id. True: it is another one, and the old one's end is to be said first. The same one
		// stays watched as it is now: it may not be shared again (a body is not), and end later all the same.
		bool Seen(std::uint32_t a_id, Handle a_handle, std::uint32_t a_base, bool a_dead)
		{
			const auto it = watched.find(a_id);
			if (it == watched.end()) {
				return false;
			}
			auto& [handle, was] = it->second;
			if (was.Ended(handle == a_handle, true, a_base, a_dead)) {
				watched.erase(it);
				return true;
			}
			handle = a_handle;
			was = { a_base != 0 ? a_base : was.base, a_dead };
			return false;
		}
		void Forget(std::uint32_t a_id) { watched.erase(a_id); }
		// The ones not seen that are no more. a_waits(id): not to be judged yet; a_there(id, handle); a_held(id): see Ended.
		std::vector<std::uint32_t> Ends(auto a_waits, auto a_there, auto a_held)
		{
			std::vector<std::uint32_t> out;
			std::erase_if(watched, [&](const auto& a_entry) {
				const auto& [id, one] = a_entry;
				const bool there = a_there(id, one.handle);
				if (a_waits(id) || !one.was.Ended(there, there || a_held(id), std::nullopt, false)) {
					return false;
				}
				out.push_back(id);
				return true;
			});
			return out;
		}
		void                      Clear() { watched.clear(); }
		[[nodiscard]] std::size_t Size() const { return watched.size(); }

	private:
		struct One
		{
			Handle    handle{};
			LeftSpawn was;
		};
		std::map<std::uint32_t, One> watched;
	};

	// A spawn's copy placed here blocked to activation (a living one is nothing to say to here) has the block lifted once it
	// lies dead, to be searched. Should it live again (raised in its runner's game, then here: CopyHealth's kRevive), the
	// block goes back on at once: else our player could talk to it, pickpocket it or open its inventory as a container
	// (the TLA+ spec KillLoot, finding F5). a_opened: its block was lifted as a body.
	[[nodiscard]] constexpr bool BlocksAgain(bool a_opened, bool a_deadNow)
	{
		return a_opened && !a_deadNow;
	}

	// ---- its gear ----

	// Whether a copy is dressed in its runner's gear now. A body is not: each game's own death scripts change what a body
	// wears in that game, at their own time (a dragon's, as its soul is absorbed by the player there: its skin taken off,
	// its bones put on; docs/DESIGN.md, "Dragon souls and word walls"), and its runner's gear, sent as its runner's own
	// scripts change it, would put a dragon's skin back on in a game whose player already took its soul (or take it off
	// in one whose player has not come near yet). A copy that stands again (raised in its runner's game, or a corpse
	// raised here) is dressed again, whatever it wore as a body.
	class Dressing
	{
	public:
		// a_up: the copy stands (alive, or raised). True: its runner's gear may be put on and checked now. A copy back up
		// from a body has its a_geared cleared, so it is dressed again.
		bool Allowed(bool a_up, bool& a_geared)
		{
			if (!a_up) {
				down = true;
				return false;
			}
			if (down) {
				down = false;
				a_geared = false;
			}
			return true;
		}

		[[nodiscard]] bool Down() const { return down; }

	private:
		bool down = false;
	};

	// What a copy takes off and puts on to wear and hold what its runner's NPC does. A copy of a load-order NPC is a real
	// NPC of this game, which goes into its saves: it equips only what it carries already, and nothing is ever added to it
	// (a corpse holds only its own game's roll). A spawn's copy is this game's own and never saved
	// (src/game/RemotePlayersLeaving.cpp's save guard takes it out): it is given what it lacks. Taking off is the same for both
	// (nothing leaves its inventory): what it wears or holds that its runner's NPC does not, so a torch put away, a helmet
	// taken off, a shield put on the back or a bow swapped for a sword is seen in every game. What the runner's game could
	// not name to this one (a form made as it ran, a mod's this game lacks) is never taken off: the copy keeps its own
	// there (Protocol::NpcGear's unnamed and unnamedSlots). Nor is what sits in a body slot or a hand where the runner's
	// NPC has an item this copy lacks and may not be given (a leveled outfit rolled differently in each game): it keeps
	// its own there rather than stand bare. Runtime forms (FF) name nothing here and are never looked at.
	enum class Hand : std::uint8_t
	{
		kNone,  // worn armor, the ammunition, or whatever hand the game picks (a torch, a shield)
		kRight,
		kLeft,
	};

	struct GearItem
	{
		std::uint32_t id = 0;
		Hand          hand = Hand::kNone;
		bool operator==(const GearItem&) const = default;
	};

	// What a copy wears and holds now: each worn armor as its own form, the form its runner's game names it by (its
	// plugin form, or the one a runtime armor was made from; 0: none) and its body slots; each hand's object and its
	// ammunition (0: none).
	struct Wearing
	{
		struct Armor
		{
			std::uint32_t id = 0;
			std::uint32_t shared = 0;
			std::uint32_t slots = 0;
		};
		std::vector<Armor> armor;
		std::uint32_t      right = 0;
		std::uint32_t      left = 0;
		std::uint32_t      ammo = 0;
	};

	struct Count
	{
		std::uint32_t id = 0;
		std::int32_t  count = 0;
		bool operator==(const Count&) const = default;
	};

	// The hands as one report each, for both what a runner's NPC holds (NpcSync's GearOf) and what its copy holds now
	// (Dress). The game may report a two-handed object (a greatsword, a battleaxe, a warhammer, a bow, a crossbow, a ritual
	// spell, a mod's weapon of any of these) in both hands; taken as it is, a copy would want a second one for its left
	// hand (a load-order copy counting one missing each time an archer draws, a spawn's copy given a second greatsword).
	// So a two-handed object is the right hand's alone and the left is empty, whichever way the game reports it. One-handed
	// weapons or spells in both hands (dual wielding, dual casting) stay in both.
	struct Hands
	{
		std::uint32_t right = 0;
		std::uint32_t left = 0;
		bool operator==(const Hands&) const = default;
	};

	[[nodiscard]] constexpr Hands OneReportEach(std::uint32_t a_right, std::uint32_t a_left, bool a_rightTwoHanded, bool a_leftTwoHanded)
	{
		if (a_left != 0 && a_leftTwoHanded && (a_right == 0 || a_right == a_left)) {
			return { a_left, 0 };  // reported in the left alone: it is still the right hand's
		}
		if (a_right != 0 && a_rightTwoHanded && a_left == a_right) {
			return { a_right, 0 };
		}
		return { a_right, a_left };
	}

	struct GearPlan
	{
		std::vector<GearItem> unequip;  // first, so a hand or a slot is free for what comes
		std::vector<Count>    add;      // then given (a spawn's copy only): each form and how many
		std::vector<GearItem> equip;    // then put on: worn armor, then the right hand, the left, the ammunition
		std::size_t           missing = 0;  // the runner's items this copy lacks and may not be given
	};

	[[nodiscard]] inline GearPlan PlanGear(const Protocol::NpcGear& a_gear, const Wearing& a_now, const std::vector<Count>& a_carried, bool a_mayAdd)
	{
		GearPlan   plan;
		const auto named = [](std::uint32_t a_id) { return a_id != 0 && !FormIds::IsRuntime(a_id); };
		const auto inGear = [&](std::uint32_t a_id) { return std::ranges::any_of(a_gear.worn, [&](const Protocol::WornItem& a_w) { return a_w.id == a_id; }); };
		const auto wearsAsArmor = [&](std::uint32_t a_id) { return std::ranges::any_of(a_now.armor, [&](const Wearing::Armor& a_a) { return a_a.id == a_id || a_a.shared == a_id; }); };
		const auto takeOff = [&](std::uint32_t a_id, Hand a_hand) {
			if (std::ranges::none_of(plan.unequip, [&](const GearItem& a_i) { return a_i.id == a_id && a_i.hand == a_hand; })) {
				plan.unequip.push_back({ a_id, a_hand });
			}
		};
		const auto has = [&](std::uint32_t a_id) {
			std::int32_t n = 0;
			for (const auto& c : a_carried) {
				n += c.id == a_id ? c.count : 0;
			}
			for (const auto& c : plan.add) {
				n += c.id == a_id ? c.count : 0;
			}
			return n;
		};
		// What the runner's NPC wears or holds that this copy can't put on (it lacks it and may not be given it): the copy
		// keeps its own there, as it does where the runner's game could not name an item. An outfit rolled from a leveled
		// list differs in each game (a bandit in hide armor in one, in fur in the other); taken off with nothing to put
		// on, the copy would stand bare in that slot, or fight barehanded.
		const auto lacks = [&](std::uint32_t a_id, std::int32_t a_need) { return named(a_id) && !a_mayAdd && has(a_id) < a_need; };
		std::uint32_t lackedSlots = 0;
		for (const auto& item : a_gear.worn) {
			if (std::ranges::none_of(a_now.armor, [&](const Wearing::Armor& a_a) { return a_a.shared == item.id; }) && lacks(item.id, 1)) {
				lackedSlots |= item.slots;
			}
		}
		// ---- off ----
		for (const auto& armor : a_now.armor) {
			// Only what the runner's game named, and not over a slot it could not name to us or one the copy can't fill.
			if (named(armor.shared) && !inGear(armor.shared) && (armor.slots & (a_gear.unnamedSlots | lackedSlots)) == 0) {
				takeOff(armor.id, Hand::kNone);
			}
		}
		const auto hand = [&](std::uint32_t a_now, std::uint32_t a_wanted, std::int32_t a_need, std::uint8_t a_unnamedBit, Hand a_hand) {
			// A shield is worn armor too: the armor's own rule takes it off. A hand the copy can't fill keeps its own.
			if (a_now != 0 && a_now != a_wanted && (a_gear.unnamed & a_unnamedBit) == 0 && !wearsAsArmor(a_now) && !lacks(a_wanted, a_need)) {
				takeOff(a_now, a_hand);
			}
		};
		hand(a_now.right, a_gear.right, 1, Protocol::kRightUnnamed, Hand::kRight);
		hand(a_now.left, a_gear.left, a_gear.left == a_gear.right ? 2 : 1, Protocol::kLeftUnnamed, Hand::kLeft);
		hand(a_now.ammo, a_gear.ammo, 1, Protocol::kAmmoUnnamed, Hand::kNone);
		// ---- on ----
		const auto putOn = [&](std::uint32_t a_id, Hand a_hand, std::int32_t a_need) {
			const auto have = has(a_id);
			if (have >= a_need) {
				plan.equip.push_back({ a_id, a_hand });
			} else if (a_mayAdd) {
				plan.add.push_back({ a_id, a_need - have });
				plan.equip.push_back({ a_id, a_hand });
			} else {
				++plan.missing;
			}
		};
		std::vector<std::uint32_t> seen;
		for (const auto& item : a_gear.worn) {
			if (!named(item.id) || std::ranges::find(seen, item.id) != seen.end()) {
				continue;
			}
			seen.push_back(item.id);
			if (std::ranges::none_of(a_now.armor, [&](const Wearing::Armor& a_a) { return a_a.shared == item.id; })) {
				putOn(item.id, Hand::kNone, 1);
			}
		}
		// The hands: a shield the worn list has put on already. One weapon in both hands needs two of it.
		if (named(a_gear.right) && a_gear.right != a_now.right && !inGear(a_gear.right)) {
			putOn(a_gear.right, Hand::kRight, 1);
		}
		if (named(a_gear.left) && a_gear.left != a_now.left && !inGear(a_gear.left)) {
			putOn(a_gear.left, Hand::kLeft, a_gear.left == a_gear.right ? 2 : 1);
		}
		if (named(a_gear.ammo) && a_gear.ammo != a_now.ammo) {
			putOn(a_gear.ammo, Hand::kNone, 1);
		}
		return plan;
	}

	// How a plan's hands are done when a spell is in one. The engine takes a spell out of a hand only by deselecting it
	// (Actor::DeselectSpell), which takes no hand: the spell leaves both. So, for every actor dressed (a copy of any NPC,
	// a stand-in), a spell in a hand the plan fills again is not taken off at all (equipping into that hand's slot
	// replaces it: a dual-casting mage drawing a sword in its right keeps its spell in its left, one raising a ward in its
	// left keeps its spell in its right); a spell taken off for an empty hand is deselected once; and a spell the plan
	// keeps in the other hand (it held the same one there) is put back in that hand after.
	struct HandSteps
	{
		std::vector<GearItem> unequip;   // the plan's take-offs that are no spell in a hand (UnequipObject), in its order
		std::vector<GearItem> deselect;  // each spell taken out of every hand (DeselectSpell), once
		std::vector<GearItem> reselect;  // after the deselects: a spell put back in the hand the plan keeps it in
	};

	// a_isSpell(id): whether that id is a spell (held in a hand, in no inventory).
	template <class IsSpell>
	[[nodiscard]] HandSteps StepsOf(const GearPlan& a_plan, const Wearing& a_now, const Protocol::NpcGear& a_gear, IsSpell&& a_isSpell)
	{
		HandSteps  steps;
		const auto heldIn = [&](Hand a_hand) { return a_hand == Hand::kLeft ? a_now.left : a_now.right; };
		const auto wantedIn = [&](Hand a_hand) { return a_hand == Hand::kLeft ? a_gear.left : a_gear.right; };
		// Something goes into that hand: equipped into it, or a shield (put on with the worn armor) that its hand wants.
		const auto filled = [&](Hand a_hand) {
			return std::ranges::any_of(a_plan.equip, [&](const GearItem& a_e) {
				return a_e.hand == a_hand || (a_e.hand == Hand::kNone && a_e.id != 0 && a_e.id == wantedIn(a_hand));
			});
		};
		const auto takenFrom = [&](std::uint32_t a_id, Hand a_hand) {
			return std::ranges::any_of(a_plan.unequip, [&](const GearItem& a_u) { return a_u.id == a_id && a_u.hand == a_hand; });
		};
		for (const auto& item : a_plan.unequip) {
			if (item.hand == Hand::kNone || !a_isSpell(item.id)) {
				steps.unequip.push_back(item);
			} else if (!filled(item.hand) && std::ranges::none_of(steps.deselect, [&](const GearItem& a_d) { return a_d.id == item.id; })) {
				steps.deselect.push_back(item);
			}
		}
		for (const auto& gone : steps.deselect) {
			for (const auto hand : { Hand::kRight, Hand::kLeft }) {
				if (heldIn(hand) == gone.id && !takenFrom(gone.id, hand) && !filled(hand)) {
					steps.reselect.push_back({ gone.id, hand });
				}
			}
		}
		return steps;
	}

	// What a copy wears and holds, read back from it a while after it was dressed, against its runner's gear: the equip
	// and unequip calls say nothing of what the game did (an equip it refused, a bow left on the back by an unequip of
	// the wrong slot). Judged as PlanGear plans: what the runner's game could not name to this one (an unnamed hand,
	// unnamed slots, a runtime form) is not looked at.
	struct GearShown
	{
		std::size_t named = 0;    // the runner's NPC's worn items this game can name
		std::size_t matched = 0;  // of those, worn by the copy
		std::size_t extra = 0;    // worn by the copy, named by the runner's game, and not worn by the runner's NPC: left on
		bool        right = true;  // the right hand holds what the runner's NPC's does
		bool        left = true;
		bool        ammo = true;

		// What is not on that should be.
		[[nodiscard]] std::size_t Short() const { return (named - matched) + (right ? 0 : 1) + (left ? 0 : 1) + (ammo ? 0 : 1); }
		// All of it on, apart from what the copy lacks (a_missing: PlanGear's count when it was dressed), and nothing left
		// on that its runner's NPC took off.
		[[nodiscard]] bool Complete(std::size_t a_missing) const { return extra == 0 && Short() <= a_missing; }
	};

	[[nodiscard]] inline GearShown CheckGear(const Protocol::NpcGear& a_gear, const Wearing& a_now)
	{
		GearShown  out;
		const auto named = [](std::uint32_t a_id) { return a_id != 0 && !FormIds::IsRuntime(a_id); };
		const auto inGear = [&](std::uint32_t a_id) { return std::ranges::any_of(a_gear.worn, [&](const Protocol::WornItem& a_w) { return a_w.id == a_id; }); };
		const auto wears = [&](std::uint32_t a_id) { return std::ranges::any_of(a_now.armor, [&](const Wearing::Armor& a_a) { return a_a.shared == a_id; }); };
		std::vector<std::uint32_t> seen;
		std::uint32_t              notOnSlots = 0;  // the slots of the runner's items the copy doesn't wear (lacked, or refused)
		for (const auto& item : a_gear.worn) {
			if (!named(item.id) || std::ranges::find(seen, item.id) != seen.end()) {
				continue;
			}
			seen.push_back(item.id);
			++out.named;
			if (wears(item.id)) {
				++out.matched;
			} else {
				notOnSlots |= item.slots;
			}
		}
		// The copy's own armor where the runner's item is not on is kept there (PlanGear keeps it where the copy lacks the
		// item): not left on. That item is short already, so a slot the copy could have filled still fails the check.
		for (const auto& armor : a_now.armor) {
			if (named(armor.shared) && !inGear(armor.shared) && (armor.slots & (a_gear.unnamedSlots | notOnSlots)) == 0) {
				++out.extra;
			}
		}
		const auto same = [&](std::uint32_t a_held, std::uint32_t a_wanted, std::uint8_t a_unnamedBit) {
			if ((a_gear.unnamed & a_unnamedBit) != 0 || (a_wanted != 0 && !named(a_wanted))) {
				return true;
			}
			// A shield is worn armor too: the worn items count it, on or lacking; the hand need only hold nothing else,
			// unless the shield is not on (then the hand keeps its own, and the shield is short once already).
			return a_held == a_wanted || (inGear(a_wanted) && (a_held == 0 || !wears(a_wanted)));
		};
		out.right = same(a_now.right, a_gear.right, Protocol::kRightUnnamed);
		out.left = same(a_now.left, a_gear.left, Protocol::kLeftUnnamed);
		out.ammo = same(a_now.ammo, a_gear.ammo, Protocol::kAmmoUnnamed);
		return out;
	}

	// Whether a copy whose hands, read back, hold other than its runner's NPC's is dressed again. Its own game can equip
	// over what the dressing put there (a copy dressed with its runner's spells was read back holding its own warhammer,
	// so its runner's casts were never shown), and the check only said so. Its hands are dressed again, at most
	// HAND_REDRESSES times for one gear (a hand the copy lacks and cannot be given would never match): a gear the runner
	// sends again starts the count again.
	inline constexpr std::uint8_t HAND_REDRESSES = 3;

	[[nodiscard]] constexpr bool RedressesHands(const GearShown& a_shown, std::uint8_t a_done)
	{
		return (!a_shown.right || !a_shown.left) && a_done < HAND_REDRESSES;
	}

	// ---- which actors made as a game ran are shared ----

	// Who commands an actor this game made as it ran (a runtime reference, FF).
	enum class Commander
	{
		kNobody,
		kOurPlayer,
		kOurNpc,  // an NPC this game runs (a load-order one, or a spawn of ours)
		kOther,   // a friend's stand-in, an NPC another game runs, one nobody runs, or one not shared
	};

	// Such an actor is shared as this game's spawn when our player or an NPC this game runs commands it: every summon,
	// raised corpse and thrall, whoever cast it (a conjurer the host's game runs, a follower, our player). Any other (a
	// quest's or an encounter's, which every game makes its own of; one a copy conjured while its own AI ran) is not.
	[[nodiscard]] constexpr bool SharedAsSpawn(Commander a_commander)
	{
		return a_commander == Commander::kOurPlayer || a_commander == Commander::kOurNpc;
	}

	// Whether the actor found now under a run-time form id is another than the one known under it (a_held: what its handle
	// finds, nullptr once the engine freed it): the engine gives a deleted one's id to the next it makes.
	[[nodiscard]] constexpr bool Reborn(const void* a_held, const void* a_now) { return a_held != a_now; }

	// The same, and a mount of ours (docs/DESIGN.md, "Riding"): one our player or an NPC this game runs rides, or our
	// player's last ridden horse (a horse bought or placed as the game ran is a runtime reference), so the others have a
	// copy of it to seat that rider on.
	[[nodiscard]] constexpr bool SharedRuntime(Commander a_commander, bool a_ourMount)
	{
		return SharedAsSpawn(a_commander) || a_ourMount;
	}

	// ---- what kind of NPC ----

	// Every kind is run and copied the same way; the kind is said in the developer channel so the rig can tell which
	// kinds it saw.
	enum class Kind : std::uint8_t
	{
		kHuman,     // a person of a playable race (and the elder, child and other people races)
		kCreature,  // an animal, a monster, the undead, an automaton
		kDragon,    // a creature of a race that flies
		kHorse,     // a creature that can be ridden
		kFollower,  // anyone following a player
		kSummon,    // anyone a player or an NPC commands (a conjured atronach, a raised corpse, a thrall)
		kCount,
	};

	[[nodiscard]] constexpr std::string_view KindName(Kind a_kind)
	{
		constexpr std::array<std::string_view, static_cast<std::size_t>(Kind::kCount)> names{ "human", "creature", "dragon", "horse", "follower", "summon" };
		const auto                                                                     i = static_cast<std::size_t>(a_kind);
		return i < names.size() ? names[i] : "?";
	}

	// The kind from what the game says of it: the most telling first (a summoned dragon priest is a summon).
	[[nodiscard]] constexpr Kind KindOf(bool a_commanded, bool a_follower, bool a_flies, bool a_mount, bool a_person)
	{
		if (a_commanded) {
			return Kind::kSummon;
		}
		if (a_follower) {
			return Kind::kFollower;
		}
		if (a_flies) {
			return Kind::kDragon;
		}
		if (a_mount) {
			return Kind::kHorse;
		}
		return a_person ? Kind::kHuman : Kind::kCreature;
	}
}
