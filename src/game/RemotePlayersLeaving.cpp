#include "game/RemotePlayers.h"

#include "FormIds.h"
#include "game/ActorEngine.h"
#include "game/CellLists.h"
#include "game/CellRules.h"
#include "game/Duels.h"
#include "game/EngineDelete.h"
#include "game/Face.h"
#include "game/Furniture.h"
#include "game/GameThread.h"
#include "game/Knocks.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/NpcSync.h"
#include "game/Pairs.h"
#include "game/PeaceRules.h"
#include "game/RaceMenu.h"
#include "game/RemotePlayersParts.h"
#include "game/Retire.h"
#include "game/RideRules.h"
#include "game/Riding.h"
#include "game/SpaceRules.h"
#include "game/ThroughSave.h"
#include "game/WornShapes.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The ways out of the world for a stand-in and for what else this game placed (Retire.h), and what a save and a load are given of
// them (ThroughSave.h; the co-save's record). The main thread.
namespace RemotePlayers
{
	inline namespace Parts
	{
		std::vector<Grave> graveyard;
		// The bodies the game took back with their cell, which it makes again when the cell loads (main thread).
		Retire::Lost  lost;
		std::uint64_t lostBack = 0;  // of them, those that came back and were sent out
		PeaceRules::IdSet<Retire::Lost::MOST> bareIds;  // of them, those to be made again without scripts: the hook on any thread asks

		void NoteBare()
		{
			std::vector<std::uint32_t> ids;
			for (const auto& body : lost.All()) {
				if (body.bare) {
					ids.push_back(body.id);
				}
			}
			bareIds.Assign(ids);
		}

		void Remember(RE::FormID a_id, RE::FormID a_base = 0, bool a_bare = false)
		{
			if (const auto dropped = lost.Add(a_id, a_base, a_bare)) {
				logs::warn("Players: more than {} bodies put by with their cells: {:08X} (made of {:08X}) is forgotten, and would be taken for this game's own if it came back",
					Retire::Lost::MOST, dropped->id, dropped->base);
			}
			NoteBare();
		}

		// Actors this game placed (stand-ins, and copies of other games' spawns) taken out of the world for the save being
		// written, for the co-save: each one's form id and its base's; and those the co-save of a loaded save named,
		// removed once the load is done if the id still names an actor of that base.
		struct Taken
		{
			RE::FormID id = 0;
			RE::FormID base = 0;  // 0: a record of version 1, which named stand-ins only (any preset base)
		};
		std::vector<Taken>      takenForSave;
		std::vector<Taken>      namedByLoad;

		// What stays in the world through the save under way, with the engine's temporary flag until the next frame
		// (ThroughSave.h), and its counts: stand-ins kept so (all saves, and the last), those taken out all the same
		// (seated, riding, out of a cell, the book full), and flags taken off after.
		ThroughSave::Book throughSave;
		std::uint64_t     keptThroughSaves = 0;
		std::uint64_t     keptLastSave = 0;
		std::uint64_t     notKeptForSave = 0;
		std::uint64_t     flagsTakenOff = 0;
		std::uint64_t     keptInRide = 0;  // graves still in a ride at a save, kept out of it all the same (Tend)
		// Stand-ins in a cell that is not attached, their change record dropped each frame while it is (no temporary bit:
		// ThroughSave::KeptOutWhileDetached), by id only, and their counts: new to a detached cell, attached again, gone.
		ThroughSave::DetachedWatch detached;
		std::uint64_t              detachedKept = 0;
		std::uint64_t     detachedBack = 0;
		std::uint64_t     detachedGone = 0;

		// BGSSaveLoadGame::RemoveChanges(form id) (+617030, id 35584): the form's entry goes from both change maps, so the
		// save's write (+618260) has nothing of it to write.
		void RemoveChanges(RE::FormID a_id)
		{
			const auto changes = RE::BGSSaveLoadGame::GetSingleton();
			if (!changes || a_id == 0) {
				return;
			}
			using func_t = void(RE::BGSSaveLoadGame*, RE::FormID);
			static REL::Relocation<func_t> func{ REL::RelocationID(34661, 35584) };  // +617030; SE +57BAD0
			func(changes, a_id);
		}

		// A form of ours (a stand-in, the copy of its preset it stands on) kept out of the save under way while it stays in
		// the world: the temporary bit first (from here on the engine adds no record for it, +616CE0), then the record it
		// has goes. False when it is not kept so (the book full, or the bit is the engine's own). A reference is listed with
		// its handle, and found again only through it (TakeFlagsOff).
		bool KeepOutOfSave(RE::TESForm* a_form)
		{
			if (!a_form) {
				return false;
			}
			if (throughSave.Has(a_form)) {
				return true;
			}
			const auto ref = a_form->AsReference();
			const auto flags = throughSave.Keep(a_form->GetFormID(), a_form, a_form->formFlags, ref ? ref->GetHandle().native_handle() : 0);
			if (!flags) {
				return false;
			}
			a_form->formFlags = *flags;
			RemoveChanges(a_form->GetFormID());
			return true;
		}

		// The temporary bit off every form kept through the last save that is still the same form. Once the save is written:
		// at the next frame, the next save's start, a load. A reference is found through its handle, never its id: one the
		// engine deleted meanwhile, with the bit, stays in the forms' map under its id, freed (ThroughSave.h,
		// KeptOutWhileDetached: +64DAB0, +1E5D60, +1E6BD0). The handle is freed before the reference is (+64DAB0), and
		// the NiPointer it gives holds the reference until its flags are written.
		void TakeFlagsOff()
		{
			if (throughSave.Empty()) {
				return;
			}
			const auto                                    kept = throughSave.Size();
			std::vector<RE::NiPointer<RE::TESObjectREFR>> held;
			held.reserve(kept);
			const auto back = throughSave.TakeBack([&](const ThroughSave::Book::Entry& a_entry) -> const void* {
				if (a_entry.handle == 0) {
					return RE::TESForm::LookupByID(a_entry.id);  // a base form of ours (a preset's copy): no unload frees it
				}
				auto ref = RE::TESObjectREFR::LookupByHandle(a_entry.handle);
				if (!ref || ref.get() != a_entry.form || ref->GetFormID() != a_entry.id) {
					if (!ref && RE::TESForm::LookupByID(a_entry.id) == a_entry.form) {
						// Deleted with the bit: its id still names its address in the forms' map (compared, never read).
						logs::warn("Save: {:08X}, kept through the save, was deleted before the bit came off: its id is left in the forms' map", a_entry.id);
					}
					return nullptr;
				}
				held.push_back(ref);
				return ref.get();
			});
			for (const auto& entry : back) {
				// The same form as it was kept (TakeBack compared it; a reference held above): only its flags are written.
				auto* const form = static_cast<RE::TESForm*>(const_cast<void*>(entry.form));
				form->formFlags = ThroughSave::Without(form->formFlags);
			}
			flagsTakenOff += back.size();
			if (back.size() != kept) {
				logs::warn("Save: {} of the {} form(s) kept through the save are no longer there after it", kept - back.size(), kept);
			}
		}

		// Of an actor reached through its handle this frame (held by the NiPointer the handle gave): a deleted reference's
		// parent cell is not read.
		ThroughSave::InCell InCellOf(RE::Actor* a_actor)
		{
			const bool there = a_actor && !a_actor->IsDeleted();
			const auto cell = there ? a_actor->GetParentCell() : nullptr;
			return { .there = there, .cell = cell != nullptr, .attached = cell && cell->IsAttached() };
		}

		// Each frame (after TakeFlagsOff): the change record of each of our stand-ins in a cell that is not attached is
		// dropped, so the cell's unload keeps nothing of it (ThroughSave::KeptOutWhileDetached, finding F2 of the TLA+
		// specs). No temporary bit, no pointer kept from one frame to the next: each actor is reached through its handle
		// (ThroughSave.h tells of the crash the bit and an id lookup made). a_all: a load; the watch is let go of.
		void KeepDetachedOut(bool a_all)
		{
			if (a_all) {
				detached.Clear();
				return;
			}
			std::vector<std::uint32_t> inDetached;
			std::vector<std::uint32_t> there;
			const auto look = [&](RE::Actor* a_actor) {
				const auto where = InCellOf(a_actor);
				if (!where.there) {
					return;
				}
				const auto formId = a_actor->GetFormID();
				there.push_back(formId);
				if (!ThroughSave::KeptOutWhileDetached(where) || throughSave.Has(a_actor)) {
					return;
				}
				RemoveChanges(formId);
				if (!detached.Has(formId) && std::ranges::find(inDetached, formId) == inDetached.end()) {
					++detachedKept;
					logs::info("Players: stand-in {:08X} is in a detached cell {:08X}: its change record is dropped each frame until it is attached again ({} so far)",
						formId, a_actor->GetParentCell()->GetFormID(), detachedKept);
				}
				inDetached.push_back(formId);
			};
			for (auto& [id, remote] : players) {
				if (remote.standInId == 0) {
					continue;
				}
				if (const auto actor = remote.standIn.get(); actor && actor->GetFormID() == remote.standInId) {
					look(actor.get());
				}
			}
			for (const auto& grave : graveyard) {
				if (const auto actor = grave.actor.get(); actor && actor->GetFormID() == grave.id && !grave.deleted) {
					look(actor.get());
				}
			}
			const auto frame = detached.Look(inDetached, there);
			detachedBack += frame.back;
			detachedGone += frame.gone;
			if (frame.gone != 0) {
				logs::info("Players: {} stand-in(s) last seen in a detached cell are no longer there ({} so far)", frame.gone, detachedGone);
			}
		}

		bool                    coSaveRecord = false;   // the loaded save's co-save has a stand-ins record

		// Whether the save and load sweeps of preset actors have a reason to run: this game placed a stand-in, the
		// loaded save was written with some taken out, or friends are in the session. Otherwise they could only find
		// another mod's actors, and walk every form for nothing.
		bool SweepWanted()
		{
			return placedThisRun || coSaveRecord || !players.empty();
		}

		// The stand-ins given their preset back as their base on the way out (so no save ever holds one standing on a copy).
		std::uint64_t                    presetsPutBack = 0;
		std::uint64_t                    presetsNamed = 0;   // stand-ins on a copy sent out, their preset named for the co-save
		std::uint64_t                    putBackLoading = 0;  // ... given their preset back before a save while their 3D was still loading
		std::uint64_t                    heldForCell = 0;     // ... left as they were for a while: their cell detached, or a load (Retire::MayTouch)

		// Whether a_base is a body's that was placed from a_placed (a form id; 0: a stand-in). A stand-in's may be its
		// preset or the copy of it that has its friend's face; an NPC placed from a leveled list stands on a base made as
		// the game ran, another one each time it is made.
		bool IsBodyBase(const RE::TESBoundObject* a_base, RE::FormID a_placed)
		{
			if (!a_base) {
				return false;
			}
			if (a_placed == 0 || IsStandInBase(RE::TESForm::LookupByID<RE::TESNPC>(a_placed))) {
				return IsStandInBase(a_base);
			}
			return a_base->GetFormID() == a_placed || (FormIds::IsRuntime(a_placed) && FormIds::IsRuntime(a_base->GetFormID()) && a_base->Is(RE::FormType::NPC));
		}

		bool InGraveyard(RE::FormID a_id)
		{
			return std::ranges::any_of(graveyard, [&](const Grave& a_grave) { return a_grave.id == a_id; });
		}

		// Sent on its way out of the world (Retire.h): disabled at the next tend, deleted once that is done. a_placedAt:
		// when it was placed (one whose 3D is still loading waits for it); long ago for one this game did not place.
		void SendOut(RE::Actor* a_actor, Clock::time_point a_placedAt, bool a_bare)
		{
			const auto id = a_actor->GetFormID();
			if (InGraveyard(id)) {
				return;
			}
			// Off its mount first, or its rider off it (Riding.h): no actor leaves the world still in a ride with one that
			// stays, above all a horse our player rides (RideRules.h, "An actor leaving the world"). The first step now;
			// the graveyard's tend asks again until it is free, and disables it only then.
			RideRules::Leave leave;
			const bool       rideFree = Riding::Release(a_actor, leave);
			// And out of its furniture (Furniture.h), for the same reason.
			Furniture::Release(a_actor);
			// And out of any paired animation playing here (Pairs.h): the other actor is let go with it.
			Pairs::Release(a_actor);
			// And out of a knock held here (Knocks.h): its Paralysis value taken back.
			Knocks::Release(a_actor);
			// The co-save names the preset even for one standing on a copy of it: it has the preset back before any save
			// (PutPresetBack), and a load looks for an actor of that base.
			const auto base = a_actor->GetObjectReference();
			const auto preset = Face::PresetOf(base);
			const auto named = preset ? static_cast<const RE::TESBoundObject*>(preset) : base;
			presetsNamed += preset ? 1 : 0;
			graveyard.push_back({ .actor = a_actor->GetHandle(),
				.id = id,
				.base = named ? named->GetFormID() : 0,
				.placedAt = a_placedAt,
				.copy = preset ? base->As<RE::TESNPC>() : nullptr,
				.leave = leave,
				.rideFree = rideFree,
				.listed = !leave.OurPlayer(),
				.bare = a_bare });
			if (leave.OurPlayer()) {
				return;  // listed as retiring once our player is off (Tend)
			}
			std::scoped_lock l{ lock };
			retiring[a_actor] = id;
			CountWatched();
		}

		// A stand-in standing on a copy of its preset (its friend's face) is given the preset back as its base on its way
		// out, so a save written while it is still there (disabled, not yet deleted) holds a plain preset actor, which loads
		// as one and the load's sweep removes: never an actor on a form made at run time (docs/DESIGN.md, "Nothing of the
		// session in a save"). Only once it is out of the world or going: at the delete step (its 3D gone) and before a save
		// (disabled in the same frame). The engine's own base setter is not called: it would set the actor up again.
		void PutPresetBack(RE::Actor* a_actor)
		{
			const auto preset = a_actor ? Face::PresetOf(a_actor->GetObjectReference()) : nullptr;
			if (!preset) {
				return;
			}
			a_actor->data.objectReference = preset;
			++presetsPutBack;
		}

		// What a lost body's id is now (Retire::Lost::Judge). One with no handle or cell is still being taken back (+2DC620
		// takes the handles; the object may stay listed for a while).
		Retire::Lost::Look LookAtLost(const Retire::Lost::Body& a_body)
		{
			const auto form = RE::TESForm::LookupByID(a_body.id);
			const auto actor = form ? form->As<RE::Actor>() : nullptr;
			const auto changes = RE::BGSSaveLoadGame::GetSingleton();
			const auto cell = actor ? actor->GetParentCell() : nullptr;
			return Retire::Lost::Judge({
				.form = form != nullptr,
				.idInUse = changes && changes->IsFormIDInUse(a_body.id),
				.ours = actor && IsBodyBase(actor->GetObjectReference(), a_body.base),
				.held = actor && (IsCurrentStandIn(actor) || actor->IsDeleted() || InGraveyard(a_body.id)),
				.here = actor && actor->IsHandleValid() && cell,
				.cellLoading = cell && !cell->IsAttached(),
			});
		}

		void LetGo(const Grave& a_grave)
		{
			{
				std::scoped_lock h{ heardLock };
				heardBy.erase(a_grave.id);
			}
			std::scoped_lock l{ lock };
			std::erase_if(retiring, [&](const auto& a_entry) { return a_entry.second == a_grave.id; });
			CountWatched();
		}

		// An actor's disable, run now. Actor::Disable (+6754E0, the vtable's 0x89) only queues a task (+6693D0, kind 0x50)
		// that the main thread runs at ProcessLists' next drain (+667270 -> +669920) as the reference's own disable,
		// +2F2D70. SKSE runs its tasks, our tick among them, right after that drain in the same hook (skse64 1.7.104
		// +198F0 calls +667270 first), so a queued disable waits a whole frame, and any load begun meanwhile (a coc, a
		// door, a fast travel, a quest's MoveTo of the player) unloads its cell first: the actor goes (id 0) and the task
		// then made a movement controller of none and read through it (+6A5360 -> +6B6F30 -> +794D20, the crash at
		// +7964D0; the gate of 2026-12-20, and the full-8 run of 2026-12-18). Run here, it is what the drain would run, on
		// the thread and at the point of the frame it would run it (and what +66BFC0 itself does when tasks are not queued).
		void DisableNow(RE::Actor* a_actor)
		{
			using disable_t = void(RE::TESObjectREFR*);
			static REL::Relocation<disable_t> disable{ REL::RelocationID(19374, 19801) };  // +2F2D70; SE +2986B0
			if (a_actor && !a_actor->IsPlayerRef()) {
				disable(a_actor);
			}
		}

		// What one that stood on for its friend's next kept so long is let go of: as it is disabled, before a save is written, or as
		// its cell lets go of it. RaceMenu must keep nothing of it (RaceMenu::Forget), and taken sooner it stood there without.
		void LooksGo(Grave& a_grave, RE::Actor* a_actor)
		{
			if (!std::exchange(a_grave.looks, false)) {
				return;
			}
			if (a_actor) {
				RaceMenu::Forget(a_actor);
			}
			std::scoped_lock held{ drawnLock };
			drawnIds.Gone(a_grave.id);
		}

		// Whether the game still fades an actor in, see-through meanwhile. Each actor's process begins so (+71B5F0, ID 39703; SE +6750F0,
		// ID 38675), and the update of its process brings it up in fActorTeleportFadeSeconds, half a second (+6FE1F0, ID 39457; SE ID 38459).
		bool FadingIn(RE::Actor* a_actor)
		{
			using State = RE::HighProcessData::FADE_STATE;
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			const auto state = process && process->high ? process->high->fadeState.get() : State::kNormal;
			return state == State::kIn || state == State::kTeleportIn;
		}

		// What is to be seen of a stand-in now, for the log and the dev channel: whether its 3D is in, how far its process has it
		// faded in (0 to 1; none: no high process), and the 3D's own fade, which the drawing raises (+14E5F60).
		std::string Seen(RE::Actor* a_actor)
		{
			const auto process = a_actor ? a_actor->GetActorRuntimeData().currentProcess : nullptr;
			const auto node = a_actor ? a_actor->Get3D() : nullptr;
			const auto fade = node ? node->AsFadeNode() : nullptr;
			return std::format("3d={} fading={} faded={} node={}", a_actor && a_actor->Is3DLoaded() ? 1 : 0, a_actor && FadingIn(a_actor) ? 1 : 0,
				process && process->high ? std::format("{:.2f}", process->high->fadeAlpha) : "none",
				fade ? std::format("{:.2f}", fade->GetRuntimeData().currentFade) : "none");
		}

		// Whether a replaced stand-in still stands, its friend's next one not to be seen yet. Never into a save.
		bool StandsStill(Grave& a_grave, bool a_save, Clock::time_point a_now)
		{
			if (!a_grave.standsFor) {
				return false;
			}
			const auto it = players.find(*a_grave.standsFor);
			const auto next = it != players.end() ? it->second.standIn.get() : nullptr;
			const auto process = next ? next->GetActorRuntimeData().currentProcess : nullptr;
			const bool seen = next && Retire::NextSeen({
				.has3D = next->Is3DLoaded(),
				.dressed = it->second.dressed,
				.process = process && process->high,
				.fadingIn = FadingIn(next.get()),
			});
			a_grave.nextTicks = seen ? a_grave.nextTicks + 1 : 0;
			const Retire::Swap swap{
				.shown = it != players.end() && it->second.why == SpaceRules::Why::kShown,
				.nextTicks = a_grave.nextTicks,
				.since = a_now - a_grave.replacedAt,
			};
			const bool stands = !a_save && Retire::Stands(swap);
			if (!stands) {
				logs::info("Players: stand-in {:08X} gives way after {} ms ({}), its friend's next one {:08X} {}", a_grave.id,
					std::chrono::duration_cast<std::chrono::milliseconds>(a_now - a_grave.replacedAt).count(), Retire::WhyGoes(swap, a_save), next ? next->GetFormID() : 0, Seen(next.get()));
				a_grave.standsFor.reset();  // for good: a later change is another body's
			}
			return stands;
		}

		// The graveyard's step for this tick: each stand-in on its way out is disabled, deleted or let go of, as
		// Retire::Next says. a_save: before a save; every one still there is named in the co-save.
		void Tend(bool a_save)
		{
			if (graveyard.empty()) {
				return;
			}
			const auto now = Clock::now();
			const auto tick = GameThread::Ticks();
			const bool inWorld = LocalPlayer::InWorld();  // a load under way: nothing is disabled or deleted (Retire.h)
			std::erase_if(graveyard, [&](Grave& a_grave) {
				const auto actor = a_grave.actor.get();
				if (!actor || actor->GetFormID() != a_grave.id) {
					logs::info("Players: stand-in {:08X} is gone{} (the game let go of it)", a_grave.id, a_grave.deleted ? "" : " before it was deleted");
					LooksGo(a_grave, nullptr);
					LetGo(a_grave);
					if (!a_grave.deleted) {
						Remember(a_grave.id, a_grave.base, a_grave.bare);  // its cell's changes may have it: it would come back with the cell
					}
					return true;
				}
				if (a_save) {
					takenForSave.push_back({ a_grave.id, a_grave.base });
				}
				if (a_grave.deleted) {
					return false;  // held until the game frees it, so the hook never runs its AI meanwhile
				}
				const auto cell = actor->GetParentCell();
				const bool attached = cell && cell->IsAttached();
				CellLists::Note(actor.get(), cell);
				const bool stands = !a_grave.disabledAt && StandsStill(a_grave, a_save, now);
				if (!stands || !attached) {
					LooksGo(a_grave, actor.get());
				}
				if (!a_grave.rideFree && !a_grave.disabledAt) {
					if (!Riding::Release(actor.get(), a_grave.leave)) {
						if (a_save) {
							// Still in a ride: kept out of the save first, as any grave is below (the engine's AddChange
							// +616CE0 adds no record for a form with the temporary bit, RemoveChanges +617030 drops the one
							// it has). Returning before that wrote it on the run-time copy of its preset, a base no load
							// has (the TLA+ spec SavePath, finding F1).
							const auto base = actor->GetObjectReference();
							const bool kept = KeepOutOfSave(actor.get()) && (!Face::PresetOf(base) || KeepOutOfSave(base));
							if (!kept) {
								PutPresetBack(actor.get());
							}
							++keptInRide;
							logs::info("Players: {:08X} is still in a ride with our player: left as it is for this save, {} (the co-save names it; {} so far)", a_grave.id,
								kept ? "kept out of it" : "on its preset", keptInRide);
						}
						return false;
					}
					a_grave.rideFree = true;
				}
				if (!a_grave.listed && !a_grave.leave.OurPlayer()) {
					a_grave.listed = true;
					std::scoped_lock l{ lock };
					retiring[actor.get()] = a_grave.id;
					CountWatched();
				}
				const Retire::Facts facts{
					.has3D = actor->Is3DLoaded(),
					.sincePlaced = now - a_grave.placedAt,
					.sinceDisabled = a_grave.disabledAt ? std::optional{ now - *a_grave.disabledAt } : std::nullopt,
					.ticksSinceDisabled = a_grave.disabledAt ? tick - a_grave.disabledTick : 0,
					.cellAttached = attached,
					.inWorld = inWorld,
					.cellTicks = CellLists::AttachedTicks(cell),
					.stands = stands,
					.inOurMenu = a_grave.disabledAt && LootSync::MenuOpenOn(a_grave.id),
				};
				if (facts.inOurMenu) {
					LootSync::ShutMenuOn(a_grave.id);  // it opened just as the body went
				}
				a_grave.heldNow = !Retire::MayTouch(facts);
				// Its 3D may come in again with the cell, and its friend's next one may stand there already.
				if (const auto root = Retire::Hides(facts) ? actor->Get3D() : nullptr; root && !root->GetAppCulled()) {
					root->SetAppCulled(true);
				}
				if (a_grave.heldNow && !a_grave.toldHeld) {
					// Its disable's task would run after the load unloads its cell (Retire.h): the game takes it with the
					// cell (it is gone, then remembered as lost), or it is disabled once the cell is attached again.
					a_grave.toldHeld = true;
					++heldForCell;
					logs::info("Players: stand-in {:08X} left as it is for now: {} ({} so far)", a_grave.id,
						!facts.inWorld ? "our player is not in the world (a load)" : cell ? std::format("its cell {:08X} is {}", cell->GetFormID(), attached ? "only just attached" : "not attached") : std::string{ "it has no cell" },
						heldForCell);
				}
				switch (Retire::Next(facts)) {
				case Retire::Step::kDisable:
					DisableNow(actor.get());
					a_grave.disabledAt = now;
					a_grave.disabledTick = tick;
					logs::info("Players: stand-in {:08X} disabled{}; deleted once the game has taken it out", a_grave.id, a_save ? " before the save" : "");
					break;
				case Retire::Step::kDelete:
					{
						if (!a_grave.refusal.Due(now)) {
							break;
						}
						if (const auto listing = EngineDelete::ListingOf(actor.get()); !CellRules::MayCollect(listing, true)) {
							const auto say = a_grave.refusal.Refused(now);
							if (say == CellRules::Refusal::Say::kFirst) {
								logs::warn("Players: stand-in {:08X} is not given to the game to free yet: {} (its cell: {:08X}); looked at again", a_grave.id,
									CellRules::Name(listing), cell ? cell->GetFormID() : 0);
							} else if (say == CellRules::Refusal::Say::kGaveUp) {
								logs::error("Players: stand-in {:08X} is left disabled and not deleted: {} (its cell: {:08X})", a_grave.id, CellRules::Name(listing),
									cell ? cell->GetFormID() : 0);
							}
							break;
						}
						if (!EngineDelete::MayNow(actor.get(), EngineDelete::Kind::kActor, a_save)) {
							break;  // kept out of this save below, as any other is; deleted at a later tick
						}
						PutPresetBack(actor.get());
						a_grave.copy = nullptr;  // its 3D is gone: the copy may hold another face now
						if (EngineDelete::Delete(actor.get(), EngineDelete::Kind::kActor, a_save) == EngineDelete::Done::kCollected) {
							// Its id may be the next placed one's: the books let go of it now, not when the actor is found gone.
							logs::info("Players: stand-in {:08X} marked for deletion and given to the game to free, {} ms and {} ticks after it was disabled", a_grave.id,
								std::chrono::duration_cast<std::chrono::milliseconds>(*facts.sinceDisabled).count(), facts.ticksSinceDisabled);
							LetGo(a_grave);
							return true;
						}
					}
					a_grave.deleted = true;
					logs::info("Players: stand-in {:08X} marked for deletion, {} ms and {} ticks after it was disabled", a_grave.id,
						std::chrono::duration_cast<std::chrono::milliseconds>(*facts.sinceDisabled).count(), facts.ticksSinceDisabled);
					break;
				case Retire::Step::kWait:
					if (Retire::Stuck(facts) && !a_grave.toldStuck) {
						a_grave.toldStuck = true;
						logs::warn("Players: stand-in {:08X} was disabled {} s ago and still has its 3D; left disabled, not deleted", a_grave.id,
							std::chrono::duration_cast<std::chrono::seconds>(*facts.sinceDisabled).count());
					} else if (a_save && !a_grave.disabledAt) {
						logs::info("Players: stand-in {:08X} is still loading its 3D: kept out of this save, deleted after it (the co-save names it too)", a_grave.id);
					}
					break;
				}
				if (a_save && !a_grave.deleted) {
					// On its way out, it is kept out of the save as one that stays is (ThroughSave.h): the save holds nothing
					// of it, whatever step it is at, even one still loading its 3D, and it goes on its way out after the
					// save. Its base is left as it is (a copy's head may still be built from it on a job thread).
					const auto base = actor->GetObjectReference();
					if (KeepOutOfSave(actor.get()) && (!Face::PresetOf(base) || KeepOutOfSave(base))) {
						return false;
					}
				}
				if (a_save) {
					// The save holds it on its preset, whatever step it is at. One still loading its 3D (never disabled)
					// may be building its head from the copy on a job thread as its base changes: counted and said, so a
					// rig run sees whether it happens (its copy stays in use, never written again, until it is deleted).
					if (!a_grave.disabledAt && a_grave.copy && actor->GetObjectReference() == a_grave.copy) {
						++putBackLoading;
						logs::warn("Players: stand-in {:08X} given its preset back for the save while its 3D was still loading from copy {:08X} ({} times so far)", a_grave.id,
							a_grave.copy->GetFormID(), putBackLoading);
					}
					PutPresetBack(actor.get());
				}
				return false;
			});
		}

		// Nothing stands here for them any more.
		void StandsNoMore(Remote& a_remote)
		{
			a_remote.standIn = {};
			a_remote.dressed = false;
			a_remote.checked = false;
			a_remote.wornShown = 0;
			a_remote.voiceShown = 0;
			a_remote.voiceWanted = 0;
			a_remote.voiceJudged = false;
			a_remote.drawFix.Reset();
			a_remote.copy = nullptr;
			a_remote.faceShown = 0;
			a_remote.faceTried = 0;
			a_remote.watch = {};
			a_remote.equipNudge.Reset();
			a_remote.drawnWatch.Reset();
			a_remote.slidersShown = a_remote.overlaysShown = a_remote.headShown = a_remote.bonesShown = a_remote.skinsShown = false;
		}

		// Out of the world, never both disabled and deleted in one frame (Retire.h): its AI stays off meanwhile. a_replaced:
		// its friend is to be shown on another at once, and this one stands until that is to be seen.
		void TakeAway(std::uint32_t a_id, Remote& a_remote, std::string_view a_why, bool a_replaced)
		{
			const auto actor = a_remote.standIn.get();
			const bool same = actor && actor->GetFormID() == a_remote.standInId;
			const bool stands = same && a_replaced && actor->Is3DLoaded();  // else one before it may still stand for them
			if (same) {
				Duels::StandInGoes(a_remote.standInId);
				drive.Erase(actor.get());
				ActorEngine::Forget(actor.get());
				a_remote.body = {};
				if (!stands) {
					RaceMenu::Forget(actor.get());
				}
				WornShapes::Gone(actor.get());
				SendOut(actor.get(), a_remote.placedAt);
				if (stands) {
					for (auto& grave : graveyard) {
						if (grave.id == a_remote.standInId) {
							grave.standsFor = a_id;
							grave.replacedAt = Clock::now();
							grave.looks = true;  // it keeps its looks, and its hands up, while it stands (LooksGo)
						} else if (grave.standsFor == a_id) {
							grave.standsFor.reset();  // one body of a friend at a time
						}
					}
				}
				logs::info("Players: player {}'s stand-in {:08X} taken away ({})", a_id, a_remote.standInId, a_why);
			} else {
				Remember(a_remote.standInId);
			}
			if (!stands) {
				std::scoped_lock held{ drawnLock };
				drawnIds.Gone(a_remote.standInId);
			}
			{
				std::scoped_lock l{ lock };
				for (auto it = byActor.begin(); it != byActor.end();) {
					it = it->second == a_id ? byActor.erase(it) : std::next(it);
				}
				CountWatched();
				a_remote.shown = {};
				a_remote.standInId = 0;
				a_remote.handBack = {};    // it was the way of the body that goes
				a_remote.actions.Clear();  // no stand-in plays them now
			}
			StandsNoMore(a_remote);
			a_remote.placeAfter = Clock::now() + (a_replaced ? Clock::duration::zero() : Clock::duration{ RESPAWN_AFTER });
		}

		// The placed actors of a preset base in the loaded game: stand-ins, or ones a save brought back.
		std::vector<RE::Actor*> PresetActors()
		{
			std::vector<RE::Actor*> out;
			const auto [map, mapLock] = RE::TESForm::GetAllForms();
			if (!map) {
				return out;
			}
			RE::BSReadLockGuard guard{ mapLock };
			for (const auto& [id, form] : *map) {
				if (!form || !form->IsActor() || id < 0xFF000000 || form->IsDeleted()) {
					continue;
				}
				const auto actor = static_cast<RE::Actor*>(form);
				if (actor != RE::PlayerCharacter::GetSingleton() && IsStandInBase(actor->GetObjectReference())) {
					out.push_back(actor);
				}
			}
			return out;
		}
	}

	void SendOutReturned()
	{
		if (!LocalPlayer::InWorld()) {
			return;  // a load is under way, which may be making them now: they stay on the list, and the scan passes over them
		}
		const auto before = lost.All().size();
		const auto returned = lost.Returned(LookAtLost);
		for (const auto id : returned) {
			if (const auto actor = RE::TESForm::LookupByID<RE::Actor>(id)) {
				if (NpcSync::TakeUp(actor)) {
					continue;  // it shows its friend's spawn again
				}
				++lostBack;
				logs::info("Players: old {} {:08X} came back with its cell: sent out ({} so far)", IsStandInBase(actor->GetObjectReference()) ? "stand-in" : "copy of an NPC", id, lostBack);
				SendOut(actor, Clock::now(), bareIds.Contains(id));
			}
		}
		if (lost.All().size() != before) {
			NoteBare();  // last: one sent out is still bare, should it go with its cell once more
		}
	}

	void TendGraveyard()
	{
		CellLists::Tick();  // first: what is attached now, and since when
		TakeFlagsOff();  // the save is written by the next frame: what stayed through it loses the temporary flag first
		RaceMenu::AfterSave();  // ... and has its looks from mods with RaceMenu again
		RaceMenu::Tend();
		KeepDetachedOut(false);
		EngineDelete::Tick();
		Tend(false);
	}

	void ReplacedLooksGo()
	{
		for (auto& grave : graveyard) {
			LooksGo(grave, grave.actor.get().get());
		}
		// And a figure's in our opening, which is no stand-in of theirs either.
		for (auto& [id, figure] : figures) {
			if (const auto actor = figure.standIn.get(); actor && figure.standInId != 0 && actor->GetFormID() == figure.standInId) {
				RaceMenu::Forget(actor.get());
			}
		}
	}

	bool DisableQueued()
	{
		return std::ranges::any_of(graveyard, [](const Grave& a_grave) {
			const auto actor = a_grave.actor.get();
			return !a_grave.deleted && actor && actor->GetFormID() == a_grave.id &&
			       Retire::DisableQueued({ .has3D = actor->Is3DLoaded(), .sinceDisabled = a_grave.disabledAt ? std::optional{ Clock::now() - *a_grave.disabledAt } : std::nullopt });
		});
	}

	void ForgetStandIns()
	{
		TakeFlagsOff();  // before anything is handed to the load: no form of ours keeps the temporary flag into it
		KeepDetachedOut(true);
		drive.Clear();
		ActorEngine::Clear();
		RaceMenu::ForgetAll();
		Face::ForgetCopies();  // a load may free the copies made before it: new ones are made
		std::scoped_lock l{ lock };
		const auto forget = [](Remote& remote) {
			remote.standIn = {};
			remote.standInId = 0;
			remote.body = {};
			remote.handBack = {};
			remote.copy = nullptr;
			remote.faceShown = 0;
			remote.faceTried = 0;
			remote.watch = {};
			remote.slidersShown = remote.overlaysShown = remote.headShown = remote.bonesShown = remote.skinsShown = false;
			remote.dressed = false;
			remote.shown = {};
			remote.buffer.Clear();  // the states before the load are of another moment
		};
		for (auto& [id, remote] : players) {
			forget(remote);
		}
		for (auto& [id, figure] : figures) {
			forget(figure);
		}
		walkers.clear();
		byActor.clear();
		// Those on their way out go with the world too: the load lets go of every reference this game placed.
		retiring.clear();
		ghosts.clear();
		graveyard.clear();
		EngineDelete::Forget();
		CellLists::Forget();
		{
			std::scoped_lock h{ heardLock };
			heardBy.clear();
		}
		{
			std::scoped_lock held{ drawnLock };
			drawnIds.Clear();
		}
		bareIds.Assign({});
		lost.Clear();  // the loaded save's own are named by its co-save (AfterLoad)
		CountWatched();
	}

	void AfterSave()
	{
		TakeFlagsOff();
	}

	void BeforeSave()
	{
		takenForSave.clear();
		TakeFlagsOff();  // a flag an earlier save left (no frame ran since) comes off first
		keptLastSave = 0;
		std::size_t taken = 0;
		std::size_t kept = 0;
		for (auto& [id, remote] : players) {
			if (remote.standInId == 0) {
				continue;
			}
			// One standing in a cell stays where it is, drawn, kept out of the save all the same (ThroughSave.h): taken out
			// and placed anew, the friend vanished at every save. One still loading its 3D stays too and finishes after.
			const auto       actor = remote.standIn.get();
			const bool       there = actor && actor->GetFormID() == remote.standInId && !actor->IsDeleted();
			const ThroughSave::StandIn facts{
				.there = there,
				.disabled = there && actor->IsDisabled(),
				.anchored = there && actor->GetParentCell() != nullptr,
				.seated = there && Furniture::Held(actor.get()),
				.riding = there && (Riding::Seated(actor.get()) || Riding::Boarding(actor.get())),
			};
			if (ThroughSave::Stays(facts)) {
				const auto base = actor->GetObjectReference();
				// The stand-in first, then the copy of its preset it stands on (its friend's face), so the save names neither.
				if (KeepOutOfSave(actor.get()) && (!Face::PresetOf(base) || KeepOutOfSave(base))) {
					++kept;
					++keptLastSave;
					++keptThroughSaves;
					// Named in the co-save all the same: should a save ever hold it, a load of that save removes it.
					takenForSave.push_back({ actor->GetFormID(), Face::PresetOf(base) ? Face::PresetOf(base)->GetFormID() : (base ? base->GetFormID() : 0) });
					logs::info("Players: player {}'s stand-in {:08X} stays in the world through the save, kept out of it", id, remote.standInId);
					continue;
				}
			}
			++notKeptForSave;
			logs::info("Players: player {}'s stand-in {:08X} is taken out for the save (there={} disabled={} in a cell={} seated={} riding={})", id, remote.standInId, facts.there,
				facts.disabled, facts.anchored, facts.seated, facts.riding);
			TakeAway(id, remote, "a save is written");
			++taken;
		}
		// The figures in our opening, which the game saves in by itself: they stay, kept out of the save, or go.
		std::vector<std::pair<RE::Actor*, RE::FormID>> standing;
		{
			std::scoped_lock l{ lock };
			standing.assign(ghosts.begin(), ghosts.end());
		}
		for (const auto& [pointer, id] : standing) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!actor || actor != pointer || actor->IsDeleted()) {
				continue;
			}
			const auto base = actor->GetObjectReference();
			// It first, then the copy of its preset it stands on, as a stand-in: the save names neither.
			const auto preset = Face::PresetOf(base);
			if (KeepOutOfSave(actor) && (!preset || KeepOutOfSave(base))) {
				takenForSave.push_back({ id, preset ? preset->GetFormID() : (base ? base->GetFormID() : 0) });
				logs::info("Opening: figure {:08X} stays through the save, kept out of it", id);
			} else {
				SendOut(actor, {});
				++taken;
			}
		}
		// A friend's horse that our player has (docs/DESIGN.md, "Your own horse") stays under them, kept out of the save: a load that
		// finds no mount there has them on foot. The last resort asks our player off it, as for any copy.
		if (const auto horse = NpcSync::Borrowed()) {
			const auto base = horse->GetObjectReference();
			if (KeepOutOfSave(horse.get())) {
				takenForSave.push_back({ horse->GetFormID(), base ? base->GetFormID() : 0 });
				logs::info("Players: the friend's horse {:08X} our player has stays through the save, kept out of it", horse->GetFormID());
			} else {
				SendOut(horse.get(), {});
				++taken;
			}
		}
		// And any other placed preset actor (one an earlier save brought back that a sweep missed): none is saved.
		for (const auto actor : SweepWanted() ? PresetActors() : std::vector<RE::Actor*>{}) {
			if (!actor->IsDisabled() && !InGraveyard(actor->GetFormID()) && !throughSave.Has(actor)) {
				SendOut(actor, {});
				++taken;
			}
		}
		RaceMenu::BeforeSave();  // those that stay: RaceMenu writes what it holds of any actor into its own co-save
		// Each taken out is disabled now, and kept out of the save while it goes; none is deleted in the same frame
		// (Retire.h: that crashed both games). Those disabled a while ago are deleted now; the others a second after the
		// save, and the co-save names them all, so a load of this save removes any it kept.
		Tend(true);
		// And those put by with an unloaded cell: the save keeps them there, and they would come back with it.
		if (const auto left = Retire::NameWithLost(takenForSave, lost.All()); left > 0) {
			logs::warn("Save: {} placed actor(s) too many for the co-save's list of {}: a load of this save may bring them back", left, Retire::SAVED_MOST);
		}
		if (taken > 0 || !takenForSave.empty() || !players.empty()) {
			logs::info("Save: {} stand-in(s) stay in the world through the save, kept out of it; {} taken out (placed again after); {} named in the co-save; {} form(s) with the temporary flag until the next frame",
				kept, taken, takenForSave.size(), throughSave.Size());
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		if (takenForSave.empty()) {
			return;
		}
		if (!a_intf->OpenRecord(COSAVE_STANDINS, COSAVE_STANDINS_VERSION)) {
			logs::warn("Co-save: could not open the stand-ins record");
			GameThread::SaveFailed();
			return;
		}
		// Version 2: the count, then each actor's form id and its base's.
		const auto count = static_cast<std::uint32_t>(takenForSave.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		for (const auto& taken : takenForSave) {
			a_intf->WriteRecordData(&taken.id, sizeof(taken.id));
			a_intf->WriteRecordData(&taken.base, sizeof(taken.base));
		}
		logs::info("Co-save: {} placed actor id(s) written (stand-ins, copies of spawns), to be removed should a load bring any back", count);
		takenForSave.clear();
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		namedByLoad.clear();
		coSaveRecord = true;
		// Version 1 (before NPC copies): the ids alone, all stand-ins. Version 2: id and base, each.
		const std::uint32_t each = a_version == 1 ? sizeof(RE::FormID) : 2 * sizeof(RE::FormID);
		std::uint32_t       count = 0;
		if ((a_version != 1 && a_version != COSAVE_STANDINS_VERSION) || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) ||
			count > Retire::SAVED_MOST || a_length != sizeof(count) + count * each) {
			logs::warn("Co-save: a stand-ins record that can't be read (version {}, {} bytes); the load's sweep still runs", a_version, a_length);
			return;
		}
		for (std::uint32_t i = 0; i < count; ++i) {
			Taken taken;
			if (a_intf->ReadRecordData(&taken.id, sizeof(taken.id)) != sizeof(taken.id) ||
				(a_version != 1 && a_intf->ReadRecordData(&taken.base, sizeof(taken.base)) != sizeof(taken.base))) {
				logs::warn("Co-save: the stand-ins record ended after {} of {} actors; the load's sweep still runs", i, count);
				break;
			}
			namedByLoad.push_back(taken);
		}
		logs::info("Co-save: this save was written with {} placed actor(s) taken out", count);
	}

	void AfterLoad()
	{
		std::size_t named = 0;
		// Backwards: the save names those put by the newest first, and past Lost::MOST the first remembered is the one forgotten.
		for (const auto& taken : std::views::reverse(namedByLoad)) {
			// Only an actor of the base it was placed from (a record of version 1: any preset base): the save's form ids
			// are its own, and one this game placed holds the id it was saved with.
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(taken.id);
			const auto base = actor ? actor->GetObjectReference() : nullptr;
			const bool ours = IsBodyBase(base, taken.base);
			if (ours && !actor->IsDeleted()) {
				SendOut(actor, {});
				++named;
			} else if (!actor) {
				Remember(taken.id, taken.base);  // in no loaded cell, if the save kept it at all: sent out when its cell loads
			}
		}
		std::size_t swept = 0;
		for (const auto actor : SweepWanted() ? PresetActors() : std::vector<RE::Actor*>{}) {
			if (!IsCurrentStandIn(actor) && !actor->IsDisabled() && !InGraveyard(actor->GetFormID())) {
				SendOut(actor, {});
				++swept;
			}
		}
		if (named + swept > 0) {
			// Those the co-save names are expected (a save is written with them on their way out); one it does not is not.
			spdlog::log(swept > 0 ? spdlog::level::warn : spdlog::level::info, "Load: removed {} stand-in(s) the save brought back ({} named by the co-save, {} found by the sweep)", named + swept, named, swept);
		} else {
			logs::info("Load: no stand-in in this save (the co-save named {}{})", namedByLoad.size(), SweepWanted() ? "" : "; no sweep: no session or stand-in in this game");
		}
		namedByLoad.clear();
		coSaveRecord = false;
	}

	void TakeOut(RE::Actor* a_actor, std::chrono::steady_clock::time_point a_placedAt, bool a_bare)
	{
		LootSync::ShutMenuOn(a_actor->GetFormID());
		drive.Erase(a_actor);
		SendOut(a_actor, a_placedAt, a_bare);
	}

	void PutBy(RE::FormID a_id, RE::FormID a_base, bool a_bare)
	{
		if (a_base != 0) {
			Remember(a_id, a_base, a_bare);
		}
	}

	void NotPutBy(RE::FormID a_id)
	{
		lost.Forget(a_id);
		NoteBare();
	}

	bool MadeAgainBare(RE::FormID a_id)
	{
		return bareIds.Contains(a_id);
	}

	bool IsPutBy(RE::FormID a_id)
	{
		return lost.Has(a_id);
	}
}
