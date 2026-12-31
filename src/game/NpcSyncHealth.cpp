#include "game/ApocryphaRules.h"
#include "game/NpcSync.h"

#include "ActionLog.h"
#include "Numbers.h"
#include "game/Allies.h"
#include "game/Bosses.h"
#include "game/Changes.h"
#include "game/CopyHealth.h"
#include "game/Damage.h"
#include "game/FightRules.h"
#include "game/Followers.h"
#include "game/HitWord.h"
#include "game/HitWordRules.h"
#include "game/Knocks.h"
#include "game/LootSync.h"
#include "game/NpcRules.h"
#include "game/NpcSyncParts.h"
#include "game/PairRules.h"
#include "game/Pairs.h"
#include "game/QuestSync.h"
#include "game/RaisedRules.h"
#include "game/RemotePlayers.h"
#include "game/SharedRolls.h"
#include "game/StandInPeace.h"
#include "game/StoryLives.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

// The health and deaths of the NPCs we run and of friends' copies here (docs/DESIGN.md, "NPC health and deaths"; CopyHealth.h), the game's
// side: what is said of ours, what our player's blows on a copy ask of its runner, and what a runner's word does to its copy. Kills
// themselves are NpcSyncKills.cpp's. Main thread.
namespace NpcSync
{
	inline namespace Parts
	{
		// ---- health and deaths (docs/DESIGN.md, "NPC health and deaths"; main thread) ----
		std::map<Key, CopyHealth::Copy>  health;  // each copy's (CopyHealth.h), by its NPC
		CopyHealth::Counts               healthCounts;
		std::uint64_t                    healthLooks = 0;  // looks over every copy so far (TendCopyHealth), a world's going counted as one
		std::uint32_t                    hitSeq = 0;      // our hits on copies, numbered for the session
		Protocol::NpcHitAnswers          answersOwed;     // to friends' hits on NPCs we run: sent next frame, before healths
		std::set<Key>                    hitApplied;      // NPCs we run whose health goes out at once (a friend's hit applied)
		CopyHealth::SessionDead          theDead;         // every NPC the session has dead
		std::map<Key, Protocol::NpcDeath>& sessionDead = theDead.dead;  // its runner's word, and how
		auto&                            ourDeaths = theDead.ours;    // of those, the ones this game said
		std::vector<Key>                 deathsSaid;      // said since Bodies last took them (TakeDeathsSaid)
		std::vector<Protocol::NpcDeath>  diedBefore;      // hosting: deaths heard of whom our save had dead already, and since when (not sent yet)
		CopyHealth::DeadHere& deadHere = theDead.here;     // the session's dead killed here, since the world loaded
		std::atomic<std::uint64_t>  killsLeftAlive{ 0 };       // a friend's killing blow on an NPC we run that left it alive here
		std::atomic<std::uint64_t>  hitsThrough{ 0 };          // a friend's blows on a ghost we run
		std::atomic<std::uint64_t>  killsOutlived{ 0 };        // a friend's blow that killed their copy, less than the NPC's health here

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

		// Whom the engine has as a_actor's killer, living or dead (none: nobody). The field itself: the library's GetKiller answers
		// nobody for anyone dead. The engine's kill writes it, empty when it was given no killer, before it marks the actor dying
		// (+6A9E50 writes +108, then calls +693200; SE +603B30, ID 36872, writes +100, then calls +5EDEF0). It names our player for a
		// kill by their follower (the teammate bit) or their summon (its commander), as Skyrim counts it. KillImmediate (+6A1170;
		// SE +5FB640) and the few deaths the engine marks without that kill leave the field as it was: nobody, nearly always.
		RE::NiPointer<RE::Actor> KillerRef(RE::Actor* a_actor)
		{
			return a_actor->GetActorRuntimeData().myKiller.get();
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
				const auto by = ActorOfPlayer(kill.by, hold);
				if (!Pairs::KillForMove(actor.get(), by) && kill.by != 0 && !EssentialNow(actor.get())) {
					KillAsSaid(actor.get(), by);  // one only a player may kill: a friend is one
				}
				const bool died = actor->IsDead();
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
				HeldSent(one.id, step.hit.seq, owed.essential);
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
			KillAsSaid(actor.get(), by);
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
			ForgetOldKills(a_now);
		}

		// Clear's.
		void ClearHealth()
		{
			health.clear();
			healthCounts = {};
			hitSeq = 0;
			answersOwed.answers.clear();
			hitApplied.clear();
			theDead.Clear();
			diedBefore.clear();
			deathsSaid.clear();
		}

		// ForgetWorld's.
		void HealthWorldGone()
		{
			deadHere.Clear();
			++healthLooks;  // no copy of the old world lived at the last look (Copy::DiesAsCopy)
			hitApplied.clear();
		}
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
				if (theirs) {
					KillAsSaid(actor.get(), by, damage, true);  // killed first, so the friend is its killer; their blow is a player's, for one only a player may kill
				} else {
					actor->KillImpl(nullptr, damage, true, false);
				}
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
			TakeAnswer(it != health.end() ? &it->second : nullptr, answer, Runs(answer.key));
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

	std::vector<Protocol::NpcKey> TakeDeathsSaid()
	{
		std::vector<Protocol::NpcKey> out;
		out.swap(deathsSaid);
		return out;
	}
}
