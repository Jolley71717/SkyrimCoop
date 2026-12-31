#include "game/NpcSync.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/ActorEngine.h"
#include "game/CellKeep.h"
#include "game/CellLists.h"
#include "game/Bosses.h"
#include "game/Changes.h"
#include "game/Conversations.h"
#include "game/CopyBack.h"
#include "game/Allies.h"
#include "game/Followers.h"
#include "game/HorseRules.h"
#include "game/Horses.h"
#include "game/GameThread.h"
#include "game/Gear.h"
#include "game/LootSync.h"
#include "game/MadeRules.h"
#include "game/NpcRules.h"
#include "game/NpcSyncParts.h"
#include "game/RemotePlayers.h"
#include "game/SpaceRules.h"
#include "game/SpellRules.h"
#include "game/StateBuffer.h"

#include <atomic>
#include <map>
#include <mutex>
#include <set>

// The copies of the NPCs friends run, as our game shows them (docs/DESIGN.md, "NPCs"): which are placed or taken away (NpcRules::WhatToPlace),
// and what each needs after: its place, its cell, its gear, its magicka. How one moves is NpcSync.cpp's. Main thread.
namespace NpcSync
{
	inline namespace Parts
	{
		constexpr auto FORGET_COPY = 10s;    // a copy with no state for this long, that nobody else runs, is forgotten
		// A copy's gear is read back this long after it was dressed (the game's equips may land a frame or two later), and
		// this often after that (its own scripts may change it).
		constexpr auto WEAR_CHECK_AFTER = 500ms;
		constexpr auto WEAR_CHECK_EVERY = 2s;
		// A mirrored copy holding a spell or a voice has the magicka it spent here given back this often (SpellRules::MagickaBack).
		constexpr auto MAGICKA_EVERY = 250ms;

		bool              magicHookAsked = false;
		Clock::time_point nextMagicka{};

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
			HeldBack(copy.actorId, job.key);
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
	}
}
