#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

// An NPC's health and death in every game (docs/DESIGN.md, "NPC health and deaths"), the parts that need no game: what
// a copy of an NPC another game runs shows, and when the game that runs one says its health. F4Multiplayer's design
// after five rounds of "heal on hit" (its docs/HEALTH-SYNC.md), carried over:
// - The runner's game is the only truth of an NPC's health. A copy shows the runner's word less every hit of ours that
//   is not answered yet, however long that takes: never a heal for a hit still on its way.
// - Our player's hit on a copy is a numbered request (Protocol::NpcHit) that ends in one answer: applied (the runner's
//   health after it comes with it), or refused, which gives the drop back at once. A hit never answered is given back
//   after LOST_AFTER, the one timer left.
// - What our player took from the copy is counted as the engine takes it (src/game/Damage.h: the health-damage call names
//   who dealt it, to the point, with armor, resistances and difficulty in it): a blow, a spell, every tick of a burn, a
//   poison or a cloak (Seen::ourDamage). It is sent whole: a blow at once, however small; a lasting effect's ticks put
//   together, one hit per TICK_EVERY, and what is left of them once they stopped for TICKS_OVER, so nothing is lost to
//   rounding, to the frame a word comes in, or at a burn's end. Without that count (its hook refused), our player's hit
//   is what its hit event explains: one drop, within HIT_REACH.
// - What our player's hits did not do to a copy (a blow of an NPC's copy, a friend's stand-in, a trap, a fire, its own
//   regeneration) is set back once it has stood JUDGE_AFTER: those are the runner's game's to deal, to its NPC.
//   An NPC's blow is dealt in the game that runs the NPC it lands on, by the attacker's copy there, so a fight between
//   NPCs two games run (a follower and a bandit) is counted once, never twice.
// - Only the runner's death counts, and a copy dies here only on it (DiesHere). A blow that would kill a copy here (an
//   NPC's of this game, a friend's stand-in's shot, a fall, our player's) is held at one point of health instead; our
//   player's goes to the runner as a killing blow of all it stood at (Seen::heldByUs), and the copy dies when the
//   runner's death comes. A copy that died here first would run its own death scripts at once (a dragon's soul given,
//   its skin turned to bones; a kill counted; a quest's stage) for an NPC that may live on, and be raised after.
//   A kill move of ours is the one kill a copy takes here first (the paired move needs its victim to die): our player's
//   killing blow goes as at least all it stood at; that of an NPC we run (Seen::killedByOurNpc) as a death that names
//   nobody. A copy the runner's death reaches is killed here, after any kill move it is in.
// No game here: tests/NpcCombatTests.cpp.
namespace CopyHealth
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	inline constexpr float EPSILON = 0.005f;      // half a percent: a change below it is left until it adds up
	inline constexpr auto  JUDGE_AFTER = 100ms;   // a change no hit of ours explains stands this long before it goes back
	inline constexpr auto  HIT_REACH = 1s;        // a drop this soon after our player's hit on the copy is that hit's
	inline constexpr auto  TICK_EVERY = 250ms;    // what our lasting effects take from one copy goes as one hit this often at most
	inline constexpr auto  TICKS_OVER = 300ms;    // nothing taken by them for this long: what is left goes, however little
	inline constexpr auto  LOST_AFTER = 120s;     // a hit never answered: given back (the server answers for a runner that left)
	inline constexpr auto  REVIVE_AFTER = 5s;     // a copy dead here while its runner's NPC lives is raised after this
	inline constexpr auto  KILL_AGAIN = 2s;       // a kill the game did not take is tried again after this
	inline constexpr auto  REPORT_EVERY = 250ms;  // a runner says one NPC's health at most this often (its hits' answers: at once)
	inline constexpr std::size_t MAX_IN_FLIGHT = 64;

	// What our player took from a copy since the last look, as shares of its most (Damage.h counts it as the engine does).
	struct OurDamage
	{
		float blow = 0;    // by blows (a weapon's, an arrow's, an explosion's own)
		float effect = 0;  // by effects (a spell's, a burn's tick, a poison's, an enchantment's, a cloak's)
	};

	// What a copy shows now: its health as a share of its most, dead or not, in a kill move or not; the least share a
	// living copy is ever set to (one point of its most): a runner's NPC down at none (an essential one) is no death here;
	// what our player took from it since the last look (none: not counted in this game, its hook refused); and, dead,
	// whether our player is its killer.
	struct Seen
	{
		float share = 1;
		bool  dead = false;
		bool  inKillMove = false;
		bool  laid = false;      // laid down by a friend's kill move, its kill held (Knocks::StayDown): only its runner's word is wanting
		bool  crashing = false;  // its runner's body still crashes (NpcRules::Crash): its death waits
		float floor = 0;
		std::optional<OurDamage> ourDamage;
		bool  killedByUs = false;
		bool  killedByOurNpc = false;  // dead of the kill move of an NPC this game runs (PairRules::KillMoves)
		bool  heldByUs = false;    // our player's blow would have killed it here since the last look, and it was held (DiesHere)
		bool  heldScript = false;  // a kill of it here that no blow explains (a script's, the console's) is owed (HeldKills)
		bool  heldEssential = false;  // that kill was an essential one's: the script that killed it took its protection off (ScriptLifts)
	};

	// A kill here no blow explains (a script's Kill, the console's kill) of a copy that is essential here is the engine's
	// to refuse: Skyrim alone only knocks an essential NPC down for it. Nothing is owed for it (the copy is held, as any
	// kill of it). A KillEssential takes the essential flag off first, so its kill reaches here on a copy not essential.
	[[nodiscard]] constexpr bool OwesScriptKill(bool a_essentialHere)
	{
		return !a_essentialHere;
	}

	// What the game that runs an NPC does with a friend's kill of its copy that no blow explains (kHitScript): one not
	// essential here dies of it (the kill that keeps to the essential flag); one essential here dies only of a
	// kill whose script took its protection off there (kHitLifted; done here as the game's own KillEssential does it:
	// OnLiftedKill), and refuses any other, as Skyrim alone would only knock it down; refused, it is left as it is and the answer says it lives, so the friend sends it no more.
	enum class ScriptKill
	{
		kKill,
		kKillEssential,
		kRefuse,
	};

	[[nodiscard]] constexpr ScriptKill OnScriptKill(bool a_essentialHere, bool a_killEssential)
	{
		if (!a_essentialHere) {
			return ScriptKill::kKill;
		}
		return a_killEssential ? ScriptKill::kKillEssential : ScriptKill::kRefuse;
	}

	// Whether a copy of an NPC another game runs may die here: on its runner's word (or the session's: it is dead in the
	// session), or in a kill move of ours with it (our player's, or an NPC's this game runs: the paired move kills its
	// victim, and its runner is told). Any
	// other kill (a blow, a fall, a script's) is held: the copy is left at one point of health. A friend's companion dies
	// of no kill move of ours either: friendly fire is off (DamageRules). Nor does a body a spell of theirs has up (a_raised): a
	// kill tells every quest of its death once more, so it falls by its runner's word, which gets the move's killing blow.
	[[nodiscard]] constexpr bool DiesHere(bool a_onRunnersWord, bool a_inOurKillMove, bool a_friendsCompanion = false, bool a_raised = false)
	{
		return a_onRunnersWord || (a_inOurKillMove && !a_friendsCompanion && !a_raised);
	}

	// The engine's life states a script's call can put on an actor whatever state it was in (ACTOR_LIFE_STATE, and 9, which
	// CommonLib does not name): Papyrus's SetUnconscious, SetRestrained and SetDontMove.
	inline constexpr std::uint32_t LIFE_DYING = 1;
	inline constexpr std::uint32_t LIFE_DEAD = 2;
	inline constexpr std::uint32_t LIFE_UNCONSCIOUS = 3;
	inline constexpr std::uint32_t LIFE_RESTRAINED = 6;
	inline constexpr std::uint32_t LIFE_DONT_MOVE = 9;

	// A friend's quest's kill of an NPC essential here (kHitLifted). The engine's kill works out anew whether it is, as it
	// starts, from one base record and the quest aliases that hold the NPC (+673F30, called by +6A9E50). The record's flag is
	// taken off as the game's own KillEssential does it, for good, and only a unique NPC's: another's protects others too,
	// whom a blow could then kill. One a running quest of this game holds essential stays alive: that quest needs it (the
	// peace talks their jarls), and losing it is worse than the friend's quest waiting. Which quest asks for the kill is not
	// said in protocol 48, so this game's own of the same name refuses as well.
	enum class LiftedKill
	{
		kKill,
		kSharedRecord,
		kQuestHolds,
	};

	[[nodiscard]] constexpr LiftedKill OnLiftedKill(bool a_baseEssential, bool a_baseUnique, bool a_aliasHolds)
	{
		return a_aliasHolds                       ? LiftedKill::kQuestHolds :
		       a_baseEssential && !a_baseUnique ? LiftedKill::kSharedRecord :
		                                          LiftedKill::kKill;
	}

	// The session has an NPC dead, and it is killed here by whom its runner's game named. The engine lets a protected one die
	// only by this game's own player (+674030: the killer has to be the player itself): in the friend's game their own blow
	// killed it, but here the killer is their stand-in, and it went down on its knees until a later try. So the protection is
	// off for that one kill. An essential one is not this: its flag wins over the protection, and the tries of old go on.
	// One that lives on after that because a script holds its death back (HeldByScript), or as a child, is meant to: see KillsPastAlias.
	enum class SaidKill
	{
		kPlain,
		kUnprotected,
	};

	[[nodiscard]] constexpr SaidKill OnSaidKill(bool a_essential, bool a_protected, bool a_byOurPlayer)
	{
		return a_protected && !a_essential && !a_byOurPlayer ? SaidKill::kUnprotected : SaidKill::kPlain;
	}

	// The scripts' kills that end an essential NPC's protection, known for certain. The game's KillEssential is a script: it
	// takes the essential flag off the NPC's base record (a unique one's) and calls the ordinary Kill; quests do the same by
	// hand, or clear the alias that protects it. All of it is one run of a script, one stack of the virtual machine, whose
	// id every native call is given (NativeFunctionBase's call, +14A9C10; SE +12507F0). So a Kill is such a one when the same
	// stack took that NPC's protection off before, however long ago, and never by time. The engine kills later, from its task
	// queue (+668030), where no script is seen any more: the kill is marked as it is asked for, and the kill hook takes the
	// mark. On any thread: the caller locks.
	class ScriptLifts
	{
	public:
		static constexpr std::size_t MOST = 256;
		static constexpr auto        KILL_FRESH = 5s;  // a kill asked for that the engine never came to

		// The stack took the essential flag of base record a_id off, or cleared the alias that made actor a_id essential.
		void Lifted(std::uint32_t a_stack, std::uint32_t a_id)
		{
			if (lifts.size() >= MOST) {
				lifts.erase(lifts.begin());
			}
			lifts.push_back({ a_stack, a_id });
		}

		// The stack asks for actor a_actor's kill; a_ids: the actor and its base records. Whether it is an essential one's.
		bool Kill(std::uint32_t a_stack, std::uint32_t a_actor, std::span<const std::uint32_t> a_ids, Clock::time_point a_now)
		{
			const bool lifted = std::ranges::any_of(lifts, [&](const Lift& a_lift) { return a_lift.stack == a_stack && std::ranges::find(a_ids, a_lift.id) != a_ids.end(); });
			if (lifted && (kills.size() < MOST || kills.contains(a_actor))) {
				kills[a_actor] = a_now;
			}
			return lifted;
		}

		// The engine kills a_actor, no blow behind it: whether that kill was asked for so. The mark is taken.
		bool Take(std::uint32_t a_actor, Clock::time_point a_now)
		{
			const auto it = kills.find(a_actor);
			if (it == kills.end()) {
				return false;
			}
			const bool fresh = a_now - it->second <= KILL_FRESH;
			kills.erase(it);
			return fresh;
		}

		void Forget(Clock::time_point a_now)
		{
			std::erase_if(kills, [&](const auto& a_kill) { return a_now - a_kill.second > KILL_FRESH; });
		}

		// The actor a_id is no more: the engine gives its id to anything.
		void Gone(std::uint32_t a_id)
		{
			std::erase_if(lifts, [&](const Lift& a_lift) { return a_lift.id == a_id; });
			kills.erase(a_id);
		}

		// Another world, other stacks.
		void Clear()
		{
			lifts.clear();
			kills.clear();
		}

	private:
		struct Lift
		{
			std::uint32_t stack = 0;
			std::uint32_t id = 0;
		};
		std::vector<Lift>                                    lifts;
		std::unordered_map<std::uint32_t, Clock::time_point> kills;
	};

	// Whether a new life state would stand a dying or dead one up by one of those three calls, none of which means to: it
	// is left as it is, so it goes on dying and its quest hears of it. A raise (alive, or a thrall's or a zombie's state),
	// and dying turned to dead, are never held.
	[[nodiscard]] constexpr bool StaysDead(std::uint32_t a_now, std::uint32_t a_wanted)
	{
		return (a_now == LIFE_DYING || a_now == LIFE_DEAD) && (a_wanted == LIFE_UNCONSCIOUS || a_wanted == LIFE_RESTRAINED || a_wanted == LIFE_DONT_MOVE);
	}

	// Our player's last hit on the copy (a hit event of theirs on it, or the kill move they are in with it, paired).
	struct OurHit
	{
		Clock::time_point at{};
		std::uint8_t      flags = 0;  // Protocol::NpcHitFlags (power, sneak, bash, spell, kill move)
	};

	enum class Do
	{
		kNothing,
		kSend,    // send `hit` to the runner (it is in flight now)
		kSet,     // set the copy's health to `share` of its most
		kKill,    // kill the copy: its runner's NPC died
		kRevive,  // raise the copy, at `share` of its most: its runner's NPC lives
	};

	struct Step
	{
		Do               what = Do::kNothing;
		Protocol::NpcHit hit;
		float            share = 0;
		bool             old = false;  // kKill: its death is an old one, not one that came as it lived here (Copy::Lived, CopysKiller)
	};

	struct Counts
	{
		std::uint64_t sent = 0;       // hits of ours booked and sent
		std::uint64_t applied = 0;    // answered applied
		std::uint64_t refused = 0;    // answered refused: given back
		std::uint64_t lost = 0;       // never answered: given back
		std::uint64_t givenBack = 0;  // drops no hit of ours explains, set back
		std::uint64_t takenBack = 0;  // gains the runner never said, set back
		std::uint64_t kills = 0;      // copies killed for their runner's death
		std::uint64_t revived = 0;    // copies raised for their runner's NPC living
		std::uint64_t saveKills = 0;  // bodies of the host's save its runner had alive: killing blows sent
		std::uint64_t heldKills = 0;  // our player's blows that would have killed a copy here, held: killing blows sent
		std::uint64_t ticks = 0;        // of those sent, our lasting effects' (several ticks in one)
		std::uint64_t again = 0;        // past the server's budget: kept, and sent again a little later
		std::uint64_t scriptKills = 0;  // kills here no blow explains (a script's, the console's), held: sent as deaths
		bool operator==(const Counts&) const = default;
	};

	// One copy's health, as this game shows it.
	class Copy
	{
	public:
		// The runner's word: its NPC's health, as a share of its most (more than 0: it lives).
		void Word(float a_share)
		{
			word = std::clamp(a_share, 0.0f, 1.0f);
			runnerDead = false;
			setOwed = true;
		}

		// The runner's NPC died (its runner said so, or the session had it dead). a_before: before we came, by the list of the
		// session's dead a joiner gets (NpcDeaths::full). It comes after who runs whom, some frames later perhaps: a copy seen
		// alive here meanwhile (our save has it so) did not see that death.
		void Died(bool a_before = false)
		{
			diedBefore = a_before;
			runnerDead = true;
			killTried.reset();
		}

		[[nodiscard]] bool RunnerDead() const { return runnerDead; }

		// It lived here at this look: a_look, the number of the look over every copy (1 the first).
		void Lived(std::uint64_t a_look) { livedBefore = std::exchange(livedAt, a_look); }

		// Its runner's death found it alive before our eyes (it lived here at the last look, a_lastLook), and it was not killed
		// for it yet: this copy's own kill deals that death (Look), which knows whose it is (CopysKiller). The pass over whom
		// the session has dead leaves it: that one kills an NPC that died while it was not here, long ago perhaps, and so names
		// our player for none (their murder a second time, before whoever stands there now). It deals this one too if the
		// copy's kill does not take, or if the copy is gone from here first.
		[[nodiscard]] bool DiesAsCopy(std::uint64_t a_lastLook) const { return runnerDead && !killTried && livedAt != 0 && livedAt == a_lastLook; }
		[[nodiscard]] std::optional<float> RunnersWord() const { return word; }
		[[nodiscard]] std::size_t InFlight() const { return inFlight.size(); }

		// What the copy should show: the runner's word less our hits not answered yet (none: no word yet).
		[[nodiscard]] std::optional<float> Expected() const
		{
			if (!word) {
				return std::nullopt;
			}
			float share = *word;
			for (const auto& hit : inFlight) {
				share -= hit.share;
			}
			return (std::max)(share, 0.0f);
		}

		// The answer to one of our hits on it. Applied: the runner's health after it is its word. Refused: the drop goes
		// back (the next Look sets it). kYours: our game runs the NPC now, and what the copy took stands. (What an
		// answer to a script's kill says of what is owed: HeldKills::Answered.)
		void Answer(std::uint32_t a_seq, Protocol::HitVerdict a_verdict, float a_share, Counts& a_counts)
		{
			const auto it = std::ranges::find_if(inFlight, [&](const Flying& a_f) { return a_f.seq == a_seq; });
			if (it == inFlight.end()) {
				return;  // given up on already, or not ours
			}
			const auto taken = it->share;
			const bool counted = it->counted;
			inFlight.erase(it);
			if (counted && a_verdict == Protocol::HitVerdict::kBusy) {
				// Past our budget at the server: what our player took is still ours to say. Kept, and sent again.
				++a_counts.again;
				pendingEffect += taken;
				holdTicks = true;
				return;
			}
			switch (a_verdict) {
			case Protocol::HitVerdict::kApplied:
				++a_counts.applied;
				word = std::clamp(a_share, 0.0f, 1.0f);
				break;
			case Protocol::HitVerdict::kYours:
				word = (std::max)(word.value_or(1.0f) - taken, 0.0f);
				break;
			default:
				++a_counts.refused;
				break;
			}
			setOwed = true;
		}

		// Looked at once a frame or so: what to do about what the copy shows. a_ourHit: our player's last hit on it, if
		// any; a_nextSeq gives our next hit's number; a_mayRevive: the copy may be raised when it is dead here and its
		// runner's NPC lives (it was seen alive here this session, or this game is not the host's); a_hostsSave: this
		// game is the host's, whose save is the truth of who is dead: a body here never seen alive this session is killed in
		// its runner's game (a killing blow of no flags) rather than raised here.
		template <class NextSeq>
		Step Look(const Protocol::NpcKey& a_key, const Seen& a_seen, const std::optional<OurHit>& a_ourHit, NextSeq&& a_nextSeq, bool a_mayRevive, bool a_hostsSave,
			Clock::time_point a_now, Counts& a_counts)
		{
			// Hits never answered: given back.
			const auto before = inFlight.size();
			std::erase_if(inFlight, [&](const Flying& a_f) { return a_now - a_f.at >= LOST_AFTER; });
			if (inFlight.size() != before) {
				a_counts.lost += before - inFlight.size();
				setOwed = true;
			}
			if (heldKill && std::ranges::none_of(inFlight, [&](const Flying& a_f) { return a_f.seq == *heldKill; })) {
				heldKill.reset();  // answered or given up on: a later held blow of ours is sent again
			}
			std::optional<OurHit> ours;
			if (a_ourHit && a_now - a_ourHit->at <= HIT_REACH) {
				ours = a_ourHit;
			}
			// What our player took since the last look, counted as the engine took it.
			if (a_seen.ourDamage) {
				pendingBlow += Amount(a_seen.ourDamage->blow);
				if (const auto effect = Amount(a_seen.ourDamage->effect); effect > 0.0f) {
					pendingEffect += effect;
					tickedAt = a_now;
				}
			}
			if (runnerDead || a_seen.dead) {
				ForgetPending();  // dead: its killing blow, if ours, is all it stood at
			}
			const auto book = [&](float a_share, std::uint8_t a_flags, bool a_counted = false) {
				Step step{ .what = Do::kSend };
				step.hit = { .key = a_key, .seq = a_nextSeq(), .share = std::clamp(a_share, 0.0f, 1.0f), .flags = a_flags };
				if (inFlight.size() < MAX_IN_FLIGHT) {
					inFlight.push_back({ step.hit.seq, step.hit.share, a_now, a_counted });
				}
				++a_counts.sent;
				changeSince.reset();
				return step;
			};

			if (runnerDead) {
				// Its runner's NPC is dead: the copy dies too, once out of any kill move (the move kills it itself), and once its
				// runner's body, shot down in flight, lies still (it is killed where that body came to rest).
				// (One laid down has had the move's own kill, held here: the word waits for no end of the move.)
				if (a_seen.dead || (a_seen.inKillMove && !a_seen.laid) || a_seen.crashing) {
					return {};
				}
				if (killTried && a_now - *killTried < KILL_AGAIN) {
					return {};
				}
				// Old: killed for it before (a spawn's body taken out for a save and placed again alive, a kill that did not take),
				// not here, alive, at the look before (a save loaded in which it still lived, one just come to), or dead before
				// we came (Died).
				const bool old = diedBefore || killTried || livedBefore == 0 || livedBefore + 1 != livedAt;
				killTried = a_now;
				++a_counts.kills;
				return { .what = Do::kKill, .old = old };
			}

			if (a_seen.dead) {
				deadSince = deadSince.value_or(a_now);
				// Killed by our player here (its killer is our player, or its hit's event, which may come a frame after the
				// death, is fresh): the killing blow goes as at least all it stood at, once, so it dies in its runner's game
				// too. Killed by anything else: its runner's game deals that, or the copy is raised.
				const auto left = Expected().value_or(a_seen.share);
				if (!killBooked && a_seen.killedByOurNpc) {
					// Our NPC's kill move: no blow of our player's, so its runner hears it as a death that names nobody.
					killBooked = true;
					++a_counts.scriptKills;
					return book((std::max)(left, a_seen.floor), Protocol::kHitScript | Protocol::kHitKillMove);
				}
				const bool saveSays = a_hostsSave && !SeenAlive() && word.has_value();
				const bool ourKill = ours || a_seen.killedByUs;
				if (!killBooked && (ourKill || saveSays) && left > 0.0f) {
					killBooked = true;
					const auto flags = ours ? ours->flags : std::uint8_t{ 0 };
					const auto killMove = ourKill && (a_seen.inKillMove || (flags & Protocol::kHitKillMove) != 0);
					a_counts.saveKills += ourKill ? 0 : 1;
					return book(left, static_cast<std::uint8_t>((flags & ~Protocol::kHitKillMove) | Protocol::kHitKilling | (killMove ? Protocol::kHitKillMove : 0)));
				}
				// Raised only to some health: a runner's NPC at none is down (an essential one), not up.
				if (word && *word > EPSILON && inFlight.empty() && a_mayRevive && a_now - *deadSince >= REVIVE_AFTER) {
					deadSince.reset();
					killBooked = false;
					++a_counts.revived;
					setOwed = false;
					return { .what = Do::kRevive, .share = *word };
				}
				return {};
			}
			deadSince.reset();
			killBooked = false;
			seenAlive = true;

			if (!word) {
				// No word yet: what it shows is where it starts, and what our player just took from it is still to be said.
				word = std::clamp(a_seen.share + pendingBlow + pendingEffect, 0.0f, 1.0f);
				return {};
			}
			// Our player's blow would have killed it, and it was held at one point: a killing blow of all it stood at goes to
			// its runner, once while it is on its way; the copy stays at its floor until the answer (applied: the runner's death
			// kills it here; refused or lost: given back). A kill here no blow explains (a script's Kill or KillEssential, the
			// console's kill; HeldKills) goes the same way, as a death (kHitScript: it dies there, even with no health left,
			// unless it is essential there and the kill was no KillEssential: OnScriptKill), our player its killer only if the
			// script named them.
			if ((a_seen.heldByUs || a_seen.heldScript) && !heldKill) {
				const auto left = *Expected();
				// (Counted, all it stood at may be on its way already, in hits that do not say it dies.)
				if (left > EPSILON || a_seen.heldScript || (a_seen.ourDamage && !inFlight.empty())) {
					ForgetPending();
					if (ours) {
						bookedHit = ours->at;  // its drop is this blow's: not booked again
					}
					const auto flags = a_seen.heldScript ? static_cast<std::uint8_t>(Protocol::kHitScript | (a_seen.heldEssential ? Protocol::kHitLifted : 0) |
					                                                                 (a_seen.heldByUs ? Protocol::kHitKilling : 0)) :
					                                       static_cast<std::uint8_t>((ours ? ours->flags : 0) | Protocol::kHitKilling);
					auto step = book(a_seen.heldScript ? (std::max)(left, a_seen.floor) : left, flags);
					heldKill = step.hit.seq;
					++(a_seen.heldScript ? a_counts.scriptKills : a_counts.heldKills);
					return step;
				}
			}
			const bool fresh = ours && (!bookedHit || ours->at > *bookedHit);
			if (a_seen.ourDamage) {
				// Our player's, counted: sent whatever the copy shows this frame (a word or an answer about to be set changes
				// nothing of what was taken), never more than it has left.
				const auto left = *Expected();
				pendingBlow = (std::min)(pendingBlow, left);
				pendingEffect = (std::min)(pendingEffect, left - pendingBlow);
				if (pendingBlow > 0.0f) {
					if (fresh) {
						bookedHit = ours->at;
					}
					return book(std::exchange(pendingBlow, 0.0f), fresh ? static_cast<std::uint8_t>(ours->flags & ~Protocol::kHitKilling) : std::uint8_t{ 0 }, true);
				}
				if (std::exchange(holdTicks, false)) {
					sentTicksAt = a_now;
				}
				const bool over = !tickedAt || a_now - *tickedAt >= TICKS_OVER;
				if (pendingEffect > 0.0f && (pendingEffect >= EPSILON || over) && (!sentTicksAt || a_now - *sentTicksAt >= TICK_EVERY)) {
					sentTicksAt = a_now;
					++a_counts.ticks;
					return book(std::exchange(pendingEffect, 0.0f), Protocol::kHitSpell, true);
				}
			}
			const auto expected = (std::max)(*Expected() - pendingEffect, a_seen.floor);
			const auto diff = a_seen.share - expected;
			// Not counted here: a drop our player's hit explains is booked and sent at once. A hit event explains one drop (a
			// runner's word that differs from what the copy took is set, never sent again as more hits). What our player's
			// kill move takes before it kills has no blow of its own, counted or not.
			if (diff < -EPSILON && fresh && (!a_seen.ourDamage || (ours->flags & Protocol::kHitKillMove) != 0)) {
				bookedHit = ours->at;
				return book(-diff, static_cast<std::uint8_t>(ours->flags & ~Protocol::kHitKilling));
			}
			if (std::fabs(diff) <= EPSILON) {
				setOwed = false;
				changeSince.reset();
				return {};
			}
			// The runner's new word, or a refused hit: set at once.
			if (setOwed) {
				setOwed = false;
				changeSince.reset();
				return { .what = Do::kSet, .share = expected };
			}
			// Anything else: set back once it has stood a moment (our hit's event may come a frame after its drop).
			if (!changeSince) {
				changeSince = a_now;
				return {};
			}
			if (a_now - *changeSince < JUDGE_AFTER) {
				return {};
			}
			changeSince.reset();
			++(diff < 0.0f ? a_counts.givenBack : a_counts.takenBack);
			return { .what = Do::kSet, .share = expected };
		}

		[[nodiscard]] bool SeenAlive() const { return seenAlive || raised; }

		// The actor that shows a load-order NPC at this look (its form id): this game's own, or a copy placed for it while ours
		// is elsewhere (NpcRules::WhoShows). Another one than at the last look, however long ago and whatever took that one away
		// (a door, a save, ours drawn here): what was seen of the one says nothing of the other. Our own, dead in our save, was
		// not alive here because the copy was. Its runner's word and our hits on their way stay.
		void ShownBy(std::uint32_t a_actor)
		{
			const auto was = std::exchange(shownBy, a_actor);
			if (was == 0 || was == a_actor) {
				return;
			}
			seenAlive = false;
			livedAt = 0;
			livedBefore = 0;
			killBooked = false;
			deadSince.reset();
			killTried.reset();
			changeSince.reset();
			setOwed = true;
		}

		// The session raised it (its runner says it lives after the session had it dead): a body here is raised as any
		// copy whose runner's NPC lives, in the host's game too (the save's death there was the session's, now ended).
		void SessionRaised() { raised = true; }

	private:
		struct Flying
		{
			std::uint32_t     seq = 0;
			float             share = 0;
			Clock::time_point at{};
			bool              counted = false;  // what our player took, counted: sent again if the server is busy
		};

		[[nodiscard]] static float Amount(float a_share) { return std::isfinite(a_share) ? std::clamp(a_share, 0.0f, 1.0f) : 0.0f; }

		void ForgetPending()
		{
			pendingBlow = 0.0f;
			pendingEffect = 0.0f;
			holdTicks = false;
		}

		std::optional<float>             word;
		std::vector<Flying>              inFlight;
		bool                             runnerDead = false;
		bool                             diedBefore = false;  // ... since before we came (Died)
		bool                             setOwed = false;
		bool                             seenAlive = false;   // the actor that shows it now, alive here
		std::uint64_t                    livedAt = 0;         // the last look it lived at (Lived; 0: none)
		std::uint64_t                    livedBefore = 0;     // the one it lived at before that
		bool                             raised = false;      // by the session (SessionRaised)
		std::uint32_t                    shownBy = 0;         // the actor that showed it at the last look
		bool                             killBooked = false;  // dead here: our killing blow went (once a death)
		std::optional<std::uint32_t>     heldKill;  // alive here: our held killing blow on its way (its number)
		std::optional<Clock::time_point> bookedHit;  // the hit event whose drop was booked last
		float                            pendingBlow = 0;    // what our player took of it, not sent yet (shares): by blows,
		float                            pendingEffect = 0;  // and by effects
		bool                             holdTicks = false;  // the server was busy: the next goes TICK_EVERY from now
		std::optional<Clock::time_point> tickedAt;           // our effects last took from it
		std::optional<Clock::time_point> sentTicksAt;        // what they took was last sent
		std::optional<Clock::time_point> changeSince;
		std::optional<Clock::time_point> deadSince;
		std::optional<Clock::time_point> killTried;
	};

	// When the game that runs an NPC says its health: the first time it runs it, after each hit of a friend's it applied
	// (with that hit's answer), and when it changed by more than EPSILON, at most every REPORT_EVERY.
	class Reporter
	{
	public:
		[[nodiscard]] bool Due(float a_share, bool a_hitApplied, Clock::time_point a_now) const
		{
			if (!sent || a_hitApplied) {
				return true;
			}
			return std::fabs(a_share - *sent) > EPSILON && a_now - sentAt >= REPORT_EVERY;
		}

		void Sent(float a_share, Clock::time_point a_now)
		{
			sent = a_share;
			sentAt = a_now;
		}

		void Reset() { sent.reset(); }

	private:
		std::optional<float> sent;
		Clock::time_point    sentAt{};
	};

	// A friend's hit on an NPC this game runs: the health it takes off, as the same share of this NPC's most as it took
	// off the friend's copy (so it takes as many hits to kill in every game, whatever each rolled), never below 0.
	[[nodiscard]] inline float DamageOf(float a_share, float a_max)
	{
		if (!std::isfinite(a_share) || !std::isfinite(a_max) || a_max <= 0.0f) {
			return 0.0f;
		}
		return std::clamp(a_share, 0.0f, 1.0f) * a_max;
	}

	// A friend's hit on an NPC this game runs, in points: the health it took off the friend's copy (a_points, protocol 46),
	// the blow their player dealt, taken off this NPC's own health, which may differ from their copy's (a leveled NPC made
	// at each player's level, a potion, a perk, the console's modav); a hit that says none (a blow the server passes on
	// after a takeover, NpcFates::RouteAnswer: a share of the last runner's NPC) is its share of this NPC's most.
	[[nodiscard]] inline float PointsOf(float a_share, float a_points, float a_max)
	{
		if (std::isfinite(a_points) && a_points > 0.0f) {
			return a_points;
		}
		return DamageOf(a_share, a_max);
	}

	// The points our hit on a copy says it took (NpcHit::points), the copy's most being a_max: its share of that, or, for a
	// killing blow (kHitKilling, no script kill), what our player dealt it as the engine counted it this look (a_ours, in
	// shares of a_max: Damage::TakeOurs), when more: the copy had less to lose than the blow took.
	[[nodiscard]] inline float HitPoints(float a_share, std::uint8_t a_flags, const std::optional<OurDamage>& a_ours, float a_max)
	{
		if (!std::isfinite(a_max) || a_max <= 0.0f || !std::isfinite(a_share)) {
			return 0.0f;
		}
		float points = (std::max)(a_share, 0.0f) * a_max;
		if ((a_flags & Protocol::kHitKilling) != 0 && (a_flags & Protocol::kHitScript) == 0 && a_ours) {
			const float dealt = (a_ours->blow + a_ours->effect) * a_max;
			if (std::isfinite(dealt) && dealt > points) {
				points = dealt;
			}
		}
		return points;
	}

	// Whether the NPC this game runs dies of a friend's hit: a kill no blow explains (kHitScript, judged by OnScriptKill), a
	// kill move that killed the copy (the paired move kills its victim in the hitter's game, and its animation is played
	// in every game), or its own health brought to nothing by a_damage. The copy brought to nothing in the hitter's game
	// (kHitKilling alone) is not enough: the copy may have had far less health than the NPC here, and the runner's game is
	// the truth of its health. The copy, held at a point of health meanwhile (KillHook), is set to what the answer says.
	[[nodiscard]] constexpr bool DiesOf(std::uint8_t a_flags, float a_health, float a_damage)
	{
		if ((a_flags & Protocol::kHitScript) != 0) {
			return true;
		}
		if ((a_flags & Protocol::kHitKilling) != 0 && (a_flags & Protocol::kHitKillMove) != 0) {
			return true;
		}
		return a_health - a_damage <= 0.0f;
	}

	// The health to set to show a_share of a_max, as a change from a_now (positive: restored, negative: damaged).
	[[nodiscard]] inline float ChangeTo(float a_share, float a_max, float a_now)
	{
		if (!std::isfinite(a_share) || !std::isfinite(a_max) || !std::isfinite(a_now) || a_max <= 0.0f) {
			return 0.0f;
		}
		return std::clamp(a_share, 0.0f, 1.0f) * a_max - a_now;
	}

	// A share of the most health (0 when the most is none).
	[[nodiscard]] inline float ShareOf(float a_health, float a_max)
	{
		if (!std::isfinite(a_health) || !std::isfinite(a_max) || a_max <= 0.0f) {
			return 0.0f;
		}
		return std::clamp(a_health / a_max, 0.0f, 1.0f);
	}

	// Whether a game kills an NPC alive in it that the session has dead (a death reported while it was not loaded here,
	// or before this game joined): every game but the host's does; the host's own save is the truth about its own kills
	// (a death its game reported, from an older save, lives), and a friend's kill is replayed to it as to anyone.
	[[nodiscard]] constexpr bool KillsOnLoad(bool a_weAreHost, bool a_weReportedIt)
	{
		return !(a_weAreHost && a_weReportedIt);
	}

	// What a session-dead NPC is here, for DeadHere: a body (dead, or a spell's thrall or zombie, which is still a body:
	// its caster's summon until it ends), alive by no word of the session's (this game's respawn of its cell: killed
	// again), or the session's raise (left alone): a deliberate raise (a quest's Resurrect, the console's resurrect) in
	// any game, seen by Raises, or a raise in the game that runs it of one it saw die while it ran it. The session's raise
	// has it alive in every game (NpcSync: the game that raised it runs it, and its health says it lives).
	enum class DeadLooks : std::uint8_t
	{
		kBody,
		kRisen,
		kSessionsRaise,
	};

	[[nodiscard]] constexpr DeadLooks LookOfDead(bool a_dead, bool a_reanimated, bool a_weRunIt, bool a_weSawItDie, bool a_raisedHere)
	{
		if (a_dead || a_reanimated) {
			return DeadLooks::kBody;
		}
		return a_raisedHere || (a_weRunIt && a_weSawItDie) ? DeadLooks::kSessionsRaise : DeadLooks::kRisen;
	}

	// Whether it was a raise for the session, of one the session has dead. a_seen: Raises::Look's word (hooked, or dead here and then
	// alive); a_word: SessionDead::RaisedBy's of a stage's word, none without one. The word decides, either way: a friend's stage
	// made here late raises the body in front of us as well, and the death it does not answer must stand. Only for a quest every game
	// of the session shares (a_shared): of one each player has alone the word tells nothing, and what was seen here does.
	[[nodiscard]] constexpr bool RaisedOnPurpose(bool a_seen, std::optional<bool> a_word, bool a_shared)
	{
		return a_shared ? a_word.value_or(a_seen) : a_seen;
	}

	// Whether one loaded here that lives again was raised on purpose (a quest's Resurrect, the console's resurrect, in
	// whichever game: the session's raise) or came back by this game's respawn of its cell (killed again for the
	// session's death), by form id. Three signs. The word of a shared quest's stage (the third) decides where there is one, else either of the others is
	// enough (RaisedOnPurpose):
	// - the engine's resurrect (Actor::Resurrect, hooked: where Papyrus's Resurrect and the console's end) of a dead one
	//   whose 3D is loaded, not one of ours (a copy raised for its runner's word), up to RAISE_FRESH before it is seen
	//   alive;
	// - seen dead here and then alive while it stayed loaded: a cell's respawn only happens across an unload (its
	//   respawn timer runs while nobody is there), so a body that rises in front of us was raised.
	// A body a spell has up as a thrall or a zombie is still a body, never a raise.
	// The third is for one a quest raises where nobody is: a stage that puts them somewhere else and raises them there, which
	// neither of the others tells. A stage's own word of it is kept (Asked, KeepRules::StageRaises), loaded or not and whether it
	// lay dead here or not, until it is next seen here: alive, it was raised; dead, for longer than the raise takes, it was not. A
	// death of it heard after that word ends it (Died), and one heard after a friend's stage itself, which may have waited here to be
	// made, stands (SessionDead::RaisedBy): both but for the first seconds after the stage (ANSWERS).
	class Raises
	{
	public:
		static constexpr auto        RAISE_FRESH = 10s;
		static constexpr std::size_t MOST = 1024;
		// A death heard this soon after a stage is the one the stage answers. A script sets the stage the moment they die, while the
		// death goes out with its runner's next scan of them (250 ms) and stages are taken in before deaths, so the stage is mostly
		// heard first; the rest is for a slow line.
		// The accepted miss: a new death of one just raised, heard within three seconds of the stage, is taken for the old one: they live
		// again, and can be killed again. The other way round, one the quest needs would stay dead for good.
		static constexpr auto ANSWERS = 3s;

		// The engine's resurrect of a dead one, loaded (the hook, any thread: the caller locks).
		void Hooked(std::uint32_t a_id, Clock::time_point a_now)
		{
			if (auto* s = State(a_id)) {
				s->hookedAt = a_now;
			}
		}

		struct Word
		{
			std::uint32_t     quest = 0;
			bool              friends = false;  // a friend's stage, made here for the session
			Clock::time_point at{};             // the fragment asked
			Clock::time_point heard{};          // the stage was heard: before it was made here, for a friend's
		};

		// A stage's fragment asks for its raise (any thread: the caller locks). a_heard: when a friend's stage was heard; none: now.
		void Asked(std::uint32_t a_id, std::uint32_t a_quest, bool a_friends, Clock::time_point a_now, Clock::time_point a_heard = {})
		{
			if (words.size() < MOST || words.contains(a_id)) {
				words[a_id] = { a_quest, a_friends, a_now, a_heard != Clock::time_point{} ? a_heard : a_now };
			}
		}

		// The same look: that word, once, as it is seen alive. One the session has alive keeps it for the seconds the death it answers
		// may still be on its way.
		std::optional<Word> Told(std::uint32_t a_id, bool a_dead, bool a_reanimated, bool a_sessionDead, Clock::time_point a_now)
		{
			const auto it = words.find(a_id);
			if (it == words.end() || ((a_dead || a_reanimated) && a_now - it->second.at < RAISE_FRESH)) {
				return std::nullopt;
			}
			if (!a_dead && !a_reanimated && !a_sessionDead && a_now <= it->second.heard + ANSWERS) {
				return std::nullopt;
			}
			const auto word = it->second;
			words.erase(it);
			return a_dead || a_reanimated ? std::nullopt : std::optional{ word };
		}

		// The session says that it died, and had it alive before: no raise of a stage's before that, but the death it answers.
		void Died(std::uint32_t a_id, Clock::time_point a_now)
		{
			if (const auto it = words.find(a_id); it != words.end() && a_now > it->second.heard + ANSWERS) {
				words.erase(it);
			}
		}

		// Each scan's look at one loaded here: true once, as it is seen alive after a raise.
		bool Look(std::uint32_t a_id, bool a_dead, bool a_reanimated, Clock::time_point a_now)
		{
			if (a_dead && !a_reanimated) {
				if (auto* s = State(a_id)) {
					s->seenDead = true;
				}
				return false;
			}
			const auto it = states.find(a_id);
			if (it == states.end()) {
				return false;
			}
			if (a_reanimated) {
				it->second.hookedAt.reset();  // a thrall's or a zombie's, not a raise
				return false;
			}
			const bool raised = it->second.seenDead || (it->second.hookedAt && a_now - *it->second.hookedAt < RAISE_FRESH);
			states.erase(it);
			return raised;
		}

		// Gone from this game's loaded world: what was seen of it is forgotten (a respawn comes after an unload).
		void Unloaded(std::uint32_t a_id) { states.erase(a_id); }

		// Hooked raises of ones never seen here in time.
		void Forget(Clock::time_point a_now)
		{
			std::erase_if(states, [&](const auto& a_s) { return !a_s.second.seenDead && (!a_s.second.hookedAt || a_now - *a_s.second.hookedAt >= RAISE_FRESH); });
		}

		void Clear()
		{
			states.clear();
			words.clear();
		}
		[[nodiscard]] std::size_t Size() const { return states.size(); }

	private:
		struct Seen
		{
			bool                             seenDead = false;
			std::optional<Clock::time_point> hookedAt;
		};

		Seen* State(std::uint32_t a_id)
		{
			if (states.size() >= MOST && !states.contains(a_id)) {
				return nullptr;
			}
			return &states[a_id];
		}

		std::map<std::uint32_t, Seen> states;
		std::map<std::uint32_t, Word> words;
	};

	// The session's dead that live here (KillsOnLoad), each looked at as it is loaded here: killed; a kill the game did not
	// take tried again every KILL_AGAIN, up to KILL_TRIES (then given up, said once: this game keeps it from dying, an
	// essential flag the runner's game had off); and killed again whenever one seen dead here lives again by no word of the
	// session's (this game's own respawn of its cell, which each game times from its own last visit, the host's included
	// for a friend's kill; a script's or the console's raise in a game that does not run it). The session's word is that it
	// is dead: a body risen in a friend's game and fought there would be run alive and raise it in every game. Never looked
	// at (NpcSync's claim pass): a raise in the game that runs it, of one it saw die while it ran it, which is the session's
	// raise (its health said again ends the session's death, and Forget with it, in every game); and a body a spell has up
	// as a thrall or a zombie (life state kReanimate), which is still a body, its caster's summon until it ends.
	inline constexpr int  KILL_TRIES = 5;

	// A death held back (a script's StartDeferredKill; the engine's own for a kill move): the process counts the kills that wait, one
	// for the hold itself, and says whose hold it is. The scripts' two functions both pass 1 (+A03B90, +A03BA0), the engine 0, and
	// only the same word ends it (+6CC950, ID 38618; +728620). Whether it is a script's, which the word of an NPC's death ends.
	inline constexpr std::uint8_t SCRIPTS_HOLD = 1;
	[[nodiscard]] constexpr bool HeldByScript(std::uint32_t a_waiting, std::uint8_t a_whose) { return a_waiting != 0 && a_whose == SCRIPTS_HOLD; }

	// One only a player may kill lived through its said kill with the flag off its record (OnSaidKill). By an alias's protection: the
	// kill that asks nobody follows. The engine's kill refuses two others itself (+6A9E50), a death held back and a child: these live on.
	// a_blow: a friend's fresh blow, for which any hold counts: the kill waits and is done as the hold ends, the engine's own too (one that
	// flies comes down first, +6AE9C0). For one the session has dead only a script's does, and that was ended before its kill.
	[[nodiscard]] constexpr bool KillsPastAlias(bool a_dead, bool a_blow, std::uint32_t a_waiting, std::uint8_t a_whose, bool a_child)
	{
		return !a_dead && !(a_blow ? a_waiting != 0 : HeldByScript(a_waiting, a_whose)) && !a_child;
	}

	enum class DeadDo : std::uint8_t
	{
		kNothing,
		kKill,    // kill it (the first, or another try: Tries says which)
		kGiveUp,  // the last try did not take: say so, once
	};

	class DeadHere
	{
	public:
		// a_alive: it lives here now. Only for one the session has dead and this game kills (KillsOnLoad).
		[[nodiscard]] DeadDo Look(std::uint32_t a_id, bool a_alive, Clock::time_point a_now)
		{
			auto& s = states[a_id];
			if (!a_alive) {
				s.sawDead = true;
				s.tries = 0;
				s.toldGiveUp = false;
				return DeadDo::kNothing;
			}
			if (s.sawDead) {
				s.sawDead = false;
				++risen;
			}
			if (s.tries >= KILL_TRIES) {
				if (s.toldGiveUp) {
					return DeadDo::kNothing;
				}
				s.toldGiveUp = true;
				++givenUp;
				return DeadDo::kGiveUp;
			}
			if (s.tries == 0 || a_now - s.last >= KILL_AGAIN) {
				++s.tries;
				s.last = a_now;
				++kills;
				return DeadDo::kKill;
			}
			return DeadDo::kNothing;
		}

		// The tries so far on a_id since it was last seen dead (1 after the first kill).
		[[nodiscard]] int Tries(std::uint32_t a_id) const
		{
			const auto it = states.find(a_id);
			return it != states.end() ? it->second.tries : 0;
		}

		// Not dead for the session any more, or not this game's to kill.
		void Forget(std::uint32_t a_id) { states.erase(a_id); }
		// A load or the session's end: the world's actors are new ones.
		void Clear() { states.clear(); }
		[[nodiscard]] std::size_t Size() const { return states.size(); }

		std::uint64_t kills = 0;
		std::uint64_t risen = 0;
		std::uint64_t givenUp = 0;

	private:
		struct State
		{
			int               tries = 0;
			Clock::time_point last{};
			bool              sawDead = false;
			bool              toldGiveUp = false;
		};
		std::map<std::uint32_t, State> states;
	};

	// Every NPC the session has dead, by its runner's word, and what this game does with one of them alive here.
	// A spawn of our own lives in this game's world alone, and only this game says its death: what the session says of it is
	// an echo of that word, never news. The engine gives a deleted reference's run-time form id to the next one it makes, so
	// a living spawn of ours under a dead one's id is another being: it never inherits the death, whichever comes first, the
	// old one's end or the new one (Ended, Born, Word). Loaded from an older save it lives too, as the host's own kills do.
	struct SessionDead
	{
		using Key = Protocol::NpcKey;

		std::map<Key, Protocol::NpcDeath> dead;  // and how each died
		std::set<Key>                     ours;  // of those, the ones this game said
		DeadHere                          here;  // those killed here, since the world loaded
		std::map<Key, Clock::time_point>  since;  // of the dead: when each death was heard here, or said by this game

		void Forget(const Key& a_key)
		{
			Rose(a_key);
			here.Forget(a_key.id);
		}

		// The session has it alive again: raised, here or in another game.
		void Rose(const Key& a_key)
		{
			dead.erase(a_key);
			ours.erase(a_key);
			since.erase(a_key);
		}

		// This game says a death, of one it runs.
		void Said(const Protocol::NpcDeath& a_death, Clock::time_point a_now)
		{
			Keep(a_death, a_now);
			ours.insert(a_death.key);
		}

		// Whether a stage's word of a raise (Raises::Asked) ends the death the session has now. A friend's stage may be made here long
		// after they set it (our player was in a talk), and who it raises may have died since: a death heard after the stage stands,
		// whether the stage raises a dead one or, as most that do, one who lives. One heard within Raises::ANSWERS of the stage is
		// the death it answers (or, the accepted miss there, a new one).
		// a_shared: every game of the session runs that quest's stages.
		[[nodiscard]] bool RaisedBy(const Key& a_key, const Raises::Word& a_word, bool a_shared) const
		{
			const auto died = since.find(a_key);
			return a_shared && (!a_word.friends || died == since.end() || died->second <= a_word.heard + Raises::ANSWERS);
		}

		// It is in the life a_life now, brought back by its cell here or in another game: a death of a life before is over, and with it
		// this game's hand in it. False: none such is held (one of that life itself stays, whichever was heard first).
		bool NextLife(const Key& a_key, std::uint32_t a_life)
		{
			const auto was = dead.find(a_key);
			if (was == dead.end() || was->second.life >= a_life) {
				return false;
			}
			Rose(a_key);
			here.Forget(a_key.id);
			return true;
		}

		// Our spawn was deleted by our engine: its death ends with it, as the server's does (NpcFates::Gone).
		void Ended(const Key& a_key) { Forget(a_key); }

		// One loaded here, looked at: a living spawn of ours that the session has dead is a new one under an old one's id.
		// True when a death was forgotten for it.
		bool Born(const Key& a_key, DeadLooks a_looks, std::uint32_t a_ourId)
		{
			if (a_looks == DeadLooks::kBody || !a_key.IsSpawn() || a_key.spawner != a_ourId || !dead.contains(a_key)) {
				return false;
			}
			Forget(a_key);
			return true;
		}

		// The session's word of a death. False for a spawn of our own: nothing is to be done with it (one said late, the
		// server's word to everyone, may name an id a new spawn of ours has by now), and for one of a life that is over (a_life: the
		// one a levelled NPC is in now).
		bool Word(const Protocol::NpcDeath& a_death, std::uint32_t a_ourId, std::uint32_t a_life = 0, Clock::time_point a_now = {})
		{
			if ((a_death.key.IsSpawn() && a_death.key.spawner == a_ourId) || a_death.life < a_life) {
				return false;
			}
			if (dead.size() < Protocol::MAX_NPCS || dead.contains(a_death.key)) {
				Keep(a_death, a_now);
			}
			return true;
		}

		// Whether this game sees to it that one loaded here is dead (DeadHere says how).
		[[nodiscard]] bool Kills(const Key& a_key, DeadLooks a_looks, bool a_weAreHost) const
		{
			return dead.contains(a_key) && a_looks != DeadLooks::kSessionsRaise && KillsOnLoad(a_weAreHost, ours.contains(a_key));
		}

		void Clear()
		{
			dead.clear();
			ours.clear();
			since.clear();
			here.Clear();
		}

	private:
		// The same death said again keeps its time; one of a later life is another.
		void Keep(const Protocol::NpcDeath& a_death, Clock::time_point a_now)
		{
			if (const auto was = dead.find(a_death.key); was == dead.end() || was->second.life < a_death.life) {
				since[a_death.key] = a_now;
			}
			dead[a_death.key] = a_death;
		}
	};

	// Kills of copies held here (DiesHere) and still owed, by the copy's form id (the kill hook adds them on any thread:
	// the caller locks).
	// - Our player's blow: sent as a killing blow at the copy's next look with its runner's word (Seen::heldByUs). Owed for
	//   OUR_BLOW_FRESH only, so a copy that unloads, or that this game comes to run, before such a look never sends a blow
	//   from long ago.
	// - A kill no blow explains (a script's Kill or KillEssential, a scene's execution, the console's kill: its health was
	//   not brought to nothing; Seen::heldScript). Its runner's game runs only its own quests and would never deal it, so
	//   it is owed until the NPC dies: sent to its runner as a death, again each SCRIPT_RESEND while it is a copy here that
	//   lives (a runner that could not apply it: not loaded there, handed on), and put on here at once if this game comes to
	//   run the NPC (Run). A quest here waiting on that death never waits for ever.
	//   A kill of a copy essential here is the engine's refusal and owes nothing (OwesScriptKill: the caller does not add
	//   it). One whose script took its protection off here first (ScriptLifts) is sent with kHitLifted, so its runner kills
	//   it essential or not.
	//   Its runner's answer ends it for good (EndsKill): one refused is never put on here later, when this
	//   game comes to run the NPC, as the runner's quest may need it alive still. The quest here may ask again. Not refused,
	//   it is sent SCRIPT_SENDS_MOST times at most and stays owed for a take-over (one on its way then waits for its answer:
	//   Run), and a death of it said anywhere (Dead) ends it, so it never kills an NPC raised after.
	class HeldKills
	{
	public:
		static constexpr auto        OUR_BLOW_FRESH = 2s;
		static constexpr auto        SCRIPT_RESEND = 2s;
		static constexpr int         SCRIPT_SENDS_MOST = 10;
		static constexpr auto        ANSWER_WAIT = 3s;  // at a take-over (the server passes no later answer on: DEATH_GRACE)
		static constexpr std::size_t MOST = 256;

		void Blow(std::uint32_t a_id, Clock::time_point a_now)
		{
			if (auto* entry = Entry(a_id)) {
				entry->blowAt = a_now;
			}
		}

		// a_lifted: its script took its protection off first. False: too many owed already, dropped.
		bool Script(std::uint32_t a_id, bool a_byUs, bool a_lifted)
		{
			auto* entry = Entry(a_id);
			if (!entry) {
				return false;
			}
			entry->script = true;
			entry->scriptByUs = entry->scriptByUs || a_byUs;
			if (a_lifted) {
				entry->essential = true;  // no answer to a kill before it ends this one
				entry->sends = 0;
				entry->sentAt.reset();
			}
			return true;
		}

		struct Due
		{
			bool blow = false;       // our player's held blow: send a killing blow
			bool script = false;     // a held kill no blow explains: send it as a death
			bool essential = false;  // that kill was an essential one's
			bool byUs = false;       // our player is its killer
		};

		// A look at a living copy. a_canSend: its runner's word is here (what is owed waits for it otherwise). The blow is taken;
		// the script's kill stays owed, due again SCRIPT_RESEND after until its runner settles it or it went SCRIPT_SENDS_MOST
		// times.
		Due Look(std::uint32_t a_id, bool a_canSend, Clock::time_point a_now)
		{
			const auto it = entries.find(a_id);
			if (it == entries.end() || !a_canSend) {
				return {};
			}
			Due   due;
			auto& entry = it->second;
			entry.ranAt.reset();  // a copy here
			if (entry.blowAt) {
				due.blow = a_now - *entry.blowAt < OUR_BLOW_FRESH;
				entry.blowAt.reset();
			}
			if (entry.script && entry.sends < SCRIPT_SENDS_MOST && (!entry.sentAt || a_now - *entry.sentAt >= SCRIPT_RESEND)) {
				entry.sentAt = a_now;
				++entry.sends;
				due.script = true;
				due.essential = entry.essential;
			}
			due.byUs = due.blow || (due.script && entry.scriptByUs);
			if (!entry.script) {
				entries.erase(it);
			}
			return due;
		}

		// The kill due went out as our hit a_seq, an essential one's (a_lifted: kHitLifted) or a plain one.
		void Sent(std::uint32_t a_id, std::uint32_t a_seq, bool a_lifted)
		{
			if (const auto it = entries.find(a_id); it != entries.end() && it->second.script) {
				auto& sent = it->second.sent;
				if (sent.size() >= static_cast<std::size_t>(SCRIPT_SENDS_MOST)) {
					sent.erase(sent.begin());
				}
				sent.push_back({ a_seq, a_lifted });
			}
		}

		// The answer to one of our hits, found by its number alone: this game may run the NPC by now, and its copy's book be gone.
		// a_ends (EndsKill): it is owed no more, not for a take-over here either; but the answer to a plain kill, sent before,
		// ends no essential one's. Any other answer (not loaded there; handed on) leaves it owed.
		// A spawn's whose copy is not in the world as the answer comes (a save is written) is ended as well.
		void Answered(std::uint32_t a_seq, bool a_ends)
		{
			if (!AnsweredIn(entries, a_seq, a_ends)) {
				AnsweredIn(away, a_seq, a_ends);
			}
		}

		// This game runs the NPC now: a kill no blow explains that is still owed is put on here (true: our player its
		// killer). One on its way as this game took the NPC over waits for its answer, ANSWER_WAIT at most: it may be a refusal
		// that crossed the take-over. Asked again each scan. a_dead: it is dead here, so nothing is owed, though it died
		// in that wait: raised later, it is not killed for it. Whatever else was held of it is owed no more.
		std::optional<bool> Run(std::uint32_t a_id, bool a_dead, Clock::time_point a_now)
		{
			const auto it = entries.find(a_id);
			if (it == entries.end()) {
				return std::nullopt;
			}
			if (a_dead) {
				entries.erase(it);
				return std::nullopt;
			}
			auto& entry = it->second;
			if (entry.script && !entry.sent.empty()) {
				entry.ranAt = entry.ranAt.value_or(a_now);
				if (a_now - *entry.ranAt < ANSWER_WAIT) {
					return std::nullopt;
				}
			}
			const auto owed = entry.script ? std::optional<bool>{ entry.scriptByUs } : std::nullopt;
			entries.erase(it);
			return owed;
		}

		// A spawn is told apart by its key (its id in its spawner's game, the spawner): the copy that shows it is taken away
		// around a save and placed again under another id, and the engine gives the old id to anything.
		// An NPC of the load order (no spawner) may be shown by a copy placed for it and by our own reference in turn
		// (NpcRules::WhoShows). While no placed copy shows it, what it owes is held under its own id, which is never another's:
		// our own owes it as it is drawn (Look) or run here (Run), and the next copy placed takes it over (Back).
		using Spawn = std::pair<std::uint32_t, std::uint32_t>;

		// The copy a_id of a_spawn is taken out of the world: a script's kill still owed waits for its next copy, and nothing is
		// owed under that id.
		void Away(std::uint32_t a_id, const Spawn& a_spawn)
		{
			if (InLoadOrder(a_spawn)) {
				Hand(a_id, a_spawn.first);
			} else if (const auto it = entries.find(a_id); it != entries.end()) {
				if (it->second.script && (away.size() < MOST || away.contains(a_spawn))) {
					away[a_spawn] = it->second;
				}
				entries.erase(it);
			}
		}

		// a_spawn is shown by a new copy, a_id: what it owes is that copy's, and what was held under the id is not.
		void Back(std::uint32_t a_id, const Spawn& a_spawn)
		{
			if (InLoadOrder(a_spawn)) {
				if (a_id != a_spawn.first) {
					Dead(a_id);
					Hand(a_spawn.first, a_id);
				}
				return;
			}
			Dead(a_id);
			if (const auto it = away.find(a_spawn); it != away.end()) {
				if (auto* entry = Entry(a_id)) {
					*entry = it->second;
				}
				away.erase(it);
			}
		}

		// a_spawn is no more (it died, or its spawner's game deleted it): its next copy owes nothing.
		void Ended(const Spawn& a_spawn) { away.erase(a_spawn); }

		// It died (here, or its runner or the session said so): nothing is owed, and it is raised, if ever, owing nothing.
		void Dead(std::uint32_t a_id)
		{
			entries.erase(a_id);
		}

		// Our blows that were not looked at in time are owed no more.
		void Forget(Clock::time_point a_now)
		{
			std::erase_if(entries, [&](auto& a_entry) {
				auto& entry = a_entry.second;
				if (entry.blowAt && a_now - *entry.blowAt >= OUR_BLOW_FRESH) {
					entry.blowAt.reset();
				}
				return !entry.blowAt && !entry.script;
			});
		}

		void Clear()
		{
			entries.clear();
			away.clear();
		}
		[[nodiscard]] bool        Owes(std::uint32_t a_id) const { return entries.contains(a_id); }
		[[nodiscard]] std::size_t Size() const { return entries.size(); }

	private:
		struct Way
		{
			std::uint32_t seq = 0;
			bool          lifted = false;
		};

		struct Owed
		{
			std::optional<Clock::time_point> blowAt;
			bool                             script = false;
			bool                             scriptByUs = false;
			bool                             essential = false;  // a KillEssential
			int                              sends = 0;
			std::optional<Clock::time_point> sentAt;
			std::vector<Way>                 sent;   // our hits that carried it, not answered yet
			std::optional<Clock::time_point> ranAt;  // this game came to run the NPC with one of them on its way
		};

		[[nodiscard]] static bool InLoadOrder(const Spawn& a_spawn) { return a_spawn.second == 0; }

		// A script's kill owed under a_from is owed under a_to; our player's blow there is not handed on.
		void Hand(std::uint32_t a_from, std::uint32_t a_to)
		{
			const auto it = entries.find(a_from);
			if (a_from == a_to || it == entries.end()) {
				return;
			}
			auto owed = std::move(it->second);
			entries.erase(it);
			if (owed.script) {
				owed.blowAt.reset();
				entries[a_to] = std::move(owed);
			}
		}

		// Whether the hit a_seq carried one of a_owed's kills.
		template <class Map>
		static bool AnsweredIn(Map& a_owed, std::uint32_t a_seq, bool a_ends)
		{
			for (auto it = a_owed.begin(); it != a_owed.end(); ++it) {
				auto&      entry = it->second;
				const auto one = std::ranges::find(entry.sent, a_seq, &Way::seq);
				if (one == entry.sent.end()) {
					continue;
				}
				const bool lifted = one->lifted;
				entry.sent.erase(one);
				if (a_ends && (lifted || !entry.essential)) {
					entry = Owed{ .blowAt = entry.blowAt };  // (our player's blow is not the script's)
					if (!entry.blowAt) {
						a_owed.erase(it);
					}
				}
				return true;
			}
			return false;
		}

		Owed* Entry(std::uint32_t a_id)
		{
			if (entries.size() >= MOST && !entries.contains(a_id)) {
				return nullptr;
			}
			return &entries[a_id];
		}

		std::unordered_map<std::uint32_t, Owed> entries;
		std::map<Spawn, Owed>                   away;  // spawns' whose copy is not in the world now
	};

	// Whether an answer to a script's kill ends it, so it is owed no more. Taken by its runner, always: it died there, and that
	// death is said to all, or it lives there, and it was refused. A runner older than 0.4.0 never makes an essential one's
	// kill, yet may answer as if it died (no health left, the hit's flags): it says nothing more of it, so nothing more is sent.
	// a_weRun: this game has taken the NPC over meanwhile. Then no death of it may come, as its last runner may have lost it
	// first, so an answer that says it died there leaves the kill owed, to be put on here. (That older runner's answer is not
	// told from a death then, and the kill is put on: accepted.) The engine's kill marks its victim dying before it returns
	// (+6A9E50 calls +693200, which IsDead reads, +6879A0; SE +603B30 calls +5EDEF0), so an answer made after it that says it
	// lives (LivingShare) is a kill that did not take. A refusal carries none of the hit's flags.
	[[nodiscard]] constexpr bool EndsKill(const Protocol::NpcHitAnswer& a_answer, bool a_weRun)
	{
		return a_answer.verdict == Protocol::HitVerdict::kApplied && (!a_weRun || a_answer.share > 0.0f || (a_answer.flags & Protocol::kHitScript) == 0);
	}

	// The answer to one of our hits. The kills owed come first, by the hit's number: a_copy, the book of the copy it was made
	// on, is gone (null) once this game has taken the NPC over. The caller locks a_held.
	inline void TakeAnswer(HeldKills& a_held, Copy* a_copy, const Protocol::NpcHitAnswer& a_answer, bool a_weRun, Counts& a_counts)
	{
		a_held.Answered(a_answer.seq, EndsKill(a_answer, a_weRun));
		if (a_copy) {
			a_copy->Answer(a_answer.seq, a_answer.verdict, a_answer.share, a_counts);
		}
	}

	// The share said of an NPC that lives: never none, which would say it died (one down stands at no health).
	[[nodiscard]] constexpr float LivingShare(float a_share)
	{
		return (std::max)(a_share, 0.001f);
	}

	// A friend's hit on an NPC we run counts as theirs at its death for this long (their burn or poison kills with no killer
	// the engine knows).
	inline constexpr auto KILLER_HOLD = 5s;

	// Kills with nobody behind them, of NPCs this game runs and of the copies here whose kill it sent, by form id: a kill no
	// blow explains (a script's Kill, a scene's execution, the console's kill) that named no killer, dealt here or in a friend's game (kHitScript without
	// kHitKilling). Such a death stays nobody's: named after the friend whose game it came from, their copy would die by
	// their player's hand there: the engine's kill (+6A9E50; SE +603B30, ID 36872) given a killer sets the murder alarm of a
	// victim that has a crime faction, and its death then tells the witnesses (+6A1170).
	// The kill hook adds them on any thread: the caller locks.
	class NobodysKills
	{
	public:
		static constexpr std::size_t MOST = 256;

		void Add(std::uint32_t a_id, Clock::time_point a_now)
		{
			if (kills.size() < MOST || kills.contains(a_id)) {
				kills[a_id] = a_now;
			}
		}

		// Whether the death of a_id seen now is such a kill's; it is taken. One the engine refused (an essential NPC's) is
		// too old for a later death.
		bool Take(std::uint32_t a_id, Clock::time_point a_now)
		{
			const auto it = kills.find(a_id);
			if (it == kills.end()) {
				return false;
			}
			const bool fresh = a_now - it->second <= KILLER_HOLD;
			kills.erase(it);
			return fresh;
		}

		void Forget(Clock::time_point a_now)
		{
			std::erase_if(kills, [&](const auto& a_kill) { return a_now - a_kill.second > KILLER_HOLD; });
		}

		void                      Gone(std::uint32_t a_id) { kills.erase(a_id); }  // the actor is no more, its id anyone's
		void                      Clear() { kills.clear(); }
		[[nodiscard]] std::size_t Size() const { return kills.size(); }

	private:
		std::unordered_map<std::uint32_t, Clock::time_point> kills;
	};

	// The actor a_id (a spawn of ours, a copy of a friend's) is no more, and the engine gives its id to anything: nothing noted
	// of its kills is the next one's. a_moves: the copies an NPC's kill move killed here. The caller locks.
	inline void IdGone(std::uint32_t a_id, HeldKills& a_held, ScriptLifts& a_lifts, NobodysKills& a_nobodys, std::unordered_map<std::uint32_t, Clock::time_point>& a_moves)
	{
		a_held.Dead(a_id);
		a_lifts.Gone(a_id);
		a_nobodys.Gone(a_id);
		a_moves.erase(a_id);
	}

	// Whether a kill of an NPC this game runs is nobody's. a_noBlow: its health was not brought to nothing before it (a blow,
	// a burn, a fall do that first); a_named: the engine was given a killer; a_ourEffect: inside our player's effect.
	[[nodiscard]] constexpr bool IsNobodysKill(bool a_noBlow, bool a_named, bool a_ourEffect)
	{
		return a_noBlow && !a_named && !a_ourEffect;
	}

	// The player a death of an NPC we ran is named after (0: none). First the player the engine names its killer (a_engines, by
	// their player: 0 inside, an NPC; none: nobody). Then, only when it names nobody, the one whose kill move it died in (a_move, as
	// PairRules::MoveOwner has it; 0 inside: an NPC's): a move's kill can come with no killer, and once its flag is gone it looks nobody's
	// to the kill hook. Then nobody, if the kill was nobody's. Last the friend whose hit or effect it took last, a moment ago.
	[[nodiscard]] constexpr std::uint32_t Killer(std::optional<std::uint32_t> a_engines, std::optional<std::uint32_t> a_move, bool a_nobodys,
		std::uint32_t a_lastHitter, Clock::duration a_since)
	{
		if (a_engines && *a_engines != 0) {
			return *a_engines;
		}
		if (!a_engines && a_move) {
			return *a_move;
		}
		return !a_nobodys && a_lastHitter != 0 && a_since <= KILLER_HOLD ? a_lastHitter : 0;
	}

	// The player a copy here dies by, as its runner said it (a_said; 0: nobody). A runner on 0.3.1 to 0.3.3 names whoever sent
	// it the kill: our own player for a kill our game sent as nobody's (a_nobodys), which would be their murder. An old death
	// (a_old, Step::old) is not named after our player either: they killed it once, and would be charged with it again at
	// every save, before whoever stands there now.
	[[nodiscard]] constexpr std::uint32_t CopysKiller(std::uint32_t a_said, std::uint32_t a_us, bool a_nobodys, bool a_old)
	{
		return (a_nobodys || a_old) && a_said == a_us ? 0 : a_said;
	}

	// Whether the pass over whom the session has dead (as this game asks to run NPCs) leaves one that lives here to its copy's
	// own kill, the same frame's (Copy::DiesAsCopy). a_copy: none if no copy of it was looked at.
	[[nodiscard]] inline bool LeftToCopy(bool a_alive, const Copy* a_copy, std::uint64_t a_lastLook)
	{
		return a_alive && a_copy && a_copy->DiesAsCopy(a_lastLook);
	}

	// Whether a friend's hit is their player's (their stand-in the attacker, the NPC turned on it, its death theirs): any but
	// a kill no blow explains that named no killer.
	[[nodiscard]] constexpr bool IsHittersOwn(std::uint8_t a_flags)
	{
		return (a_flags & Protocol::kHitScript) == 0 || (a_flags & Protocol::kHitKilling) != 0;
	}

	// A load or a new game takes the world: what was seen of its raises, and the kills owed in it, go with it. A kill owed
	// was that world's story: the one loaded may not be there yet, and put on in it (HeldKills::Run) the next save would
	// keep the NPC dead. Whom the session has dead comes back by the server's word. The caller locks both.
	inline void WorldGone(Raises& a_raises, HeldKills& a_held)
	{
		a_raises.Clear();
		a_held.Clear();
	}
}
