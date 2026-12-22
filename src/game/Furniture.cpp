#include "game/Furniture.h"

#include "DevLine.h"
#include "FormIds.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/RideRules.h"
#include "game/SitRules.h"
#include "game/VtableHook.h"
#include "net/FormsCommand.h"

#include <intrin.h>

#include <atomic>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Furniture
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Rider = SitRules::Said::Rider;
		using Key = Protocol::NpcKey;
		using SitState = SitRules::SitState;

		bool          active = false;
		std::uint32_t ourId = 0;

		// An actor another game says is in furniture (a friend, an NPC that game runs), and how this game puts it in.
		struct Wanted
		{
			Protocol::Sit                    sit;          // as said (on false: it got up)
			std::uint32_t                    sender = 0;   // the game that said it (0: the server's list for a joiner)
			SitRules::Seat                   seat;
			std::optional<Clock::time_point> readySince;   // actor and furniture both here with their 3D, and near
			RideRules::Handover              handover;     // an NPC's sit while its runner changes
			bool                             held = false;  // kept as it was for its new runner to say (`sit`: handover=1)
			SitRules::Marks                  marks;         // the actor that shows it here, held or assisted in the sets
			RE::ObjectRefHandle              cached;        // the furniture found here for this sit (no walk while usable)
			std::optional<Clock::time_point> lastScan;      // the last walk of the cell for it (SitRules::RESCAN_EVERY)
			// What was found and seen, last tick (for `sit`).
			RE::FormID                       found = 0;     // the furniture here (0: none found)
			bool                             taken = false;  // every place in it is somebody else's here
			bool                             nearBy = false;
			float                            dist = -1.0f;  // the actor from the furniture
			std::uint32_t                    state = 0;     // its sit/sleep state
			RE::FormID                       occupies = 0;  // what its process names
			bool                             inWanted = false;
			bool                             inOther = false;
			std::uint32_t                    markerHere = Protocol::NO_MARKER;
			bool                             saidLacked = false;  // said once in the log
			bool                             saidTaken = false;   // said once in the log
			std::uint64_t                    heard = 0;
		};
		std::map<Rider, Wanted> wanted;
		SitRules::Said          said;

		// The actors held and assisted this tick, and those to be stood up in their next update (any thread reads them).
		std::mutex                     setLock;
		std::unordered_set<RE::FormID> heldIds;
		std::unordered_set<RE::FormID> assistedIds;
		std::unordered_set<RE::FormID> standIds;
		// Actors let go of (SitRules::Act::kFree): out of their furniture in their next update, on its thread.
		std::unordered_set<RE::FormID> freeIds;
		// Actors whose own AI may not get them up (SitRules::KeepsSeat).
		std::unordered_set<RE::FormID> keptIds;
		// Get-ups refused for each actor (never set back), and who asked, each caller said once (at most REFUSALS_SAID).
		std::unordered_map<RE::FormID, std::uint32_t>        refusedIds;
		std::set<std::pair<RE::FormID, std::uintptr_t>>      refusalsSaid;
		constexpr std::size_t                                REFUSALS_SAID = 64;
		// Whether each set holds any actor: the update hooks ask for every actor every frame, and skip the lock when none.
		std::atomic<bool> anyHeld{ false };
		std::atomic<bool> anyAssisted{ false };
		std::atomic<bool> anyStand{ false };
		std::atomic<bool> anyFree{ false };
		std::atomic<bool> anyKept{ false };

		// After a change to the sets (setLock held).
		void Published()
		{
			anyHeld.store(!heldIds.empty(), std::memory_order_release);
			anyAssisted.store(!assistedIds.empty(), std::memory_order_release);
			anyStand.store(!standIds.empty(), std::memory_order_release);
			anyFree.store(!freeIds.empty(), std::memory_order_release);
			anyKept.store(!keptIds.empty(), std::memory_order_release);
		}

		struct Counts
		{
			std::uint64_t sent = 0, heard = 0, notBelieved = 0, lacked = 0, taken = 0, scans = 0;
			std::uint64_t puts = 0, putsTaken = 0, stands = 0, quicks = 0, frees = 0, releases = 0, handedToUs = 0;
		};
		Counts                     counts;
		std::atomic<std::uint64_t> eventsKept{ 0 };     // graph events of ours not sent: the engine's furniture play
		std::atomic<std::uint64_t> assistFrames{ 0 };   // updates the engine ran in full for an actor getting in or up
		std::atomic<std::uint64_t> standsWritten{ 0 };  // stands started in the actor's own update (kStand)
		std::atomic<std::uint64_t> freesWritten{ 0 };   // actors let go of in their own update (kFree)
		std::atomic<std::uint64_t> freesForced{ 0 };    // of those, still in it after the engine's quick stop

		std::atomic<std::uint64_t> getUpsRefused{ 0 };  // of an actor's own AI, its friend or runner still in its seat

		std::string KeyText(const Key& a_key)
		{
			if (a_key.id == 0) {
				return "none";
			}
			return a_key.IsSpawn() ? std::format("{:08X}@{}", a_key.id, a_key.spawner) : std::format("{:08X}", a_key.id);
		}

		std::string RiderText(const Rider& a_rider)
		{
			return a_rider.player != 0 ? std::format("player={}", a_rider.player) : std::format("npc={}", KeyText(a_rider.npc));
		}

		float Distance(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b)
		{
			const auto d = a_a - a_b;
			return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
		}

		// What an actor activating a seat or a mount is like as it does, for the log: how far it is, its graph's jump state
		// (bInJumpState), its character controller's state (0 on the ground, 1 jumping, 2 in the air, 5 swimming) and its sit
		// state. Said as one is put in furniture, nothing decided by it.
		std::string PutReadings(RE::Actor* a_actor, const RE::TESObjectREFR* a_target)
		{
			bool jumps = false;
			const bool hasJump = a_actor->GetGraphVariableBool("bInJumpState", jumps);
			const auto controller = a_actor->GetCharController();
			const auto state = a_actor->AsActorState();
			return std::format("dist={:.0f} jump={} charState={} sitState={} gettingOnOff={}", a_target ? Distance(a_actor->GetPosition(), a_target->GetPosition()) : -1.0f,
				hasJump ? (jumps ? "1" : "0") : "-", controller ? static_cast<int>(std::to_underlying(controller->context.currentState)) : -1,
				state ? static_cast<int>(std::to_underlying(state->GetSitSleepState())) : -1,
				a_actor->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount) ? 1 : 0);
		}

		void SetIn(std::unordered_set<RE::FormID>& a_set, RE::FormID a_id, bool a_in)
		{
			if (a_in) {
				a_set.insert(a_id);
			} else {
				a_set.erase(a_id);
			}
		}

		// What a sit's marks tell the sets (SitRules::Marks): an actor no longer its own is let go of, a stand waiting
		// for it too.
		void Apply(const std::vector<SitRules::Marks::Change>& a_changes)
		{
			if (a_changes.empty()) {
				return;
			}
			std::scoped_lock l{ setLock };
			for (const auto& change : a_changes) {
				SetIn(heldIds, change.id, change.held);
				SetIn(assistedIds, change.id, change.assisted);
				SetIn(keptIds, change.id, change.kept);
				if (change.dropped) {
					standIds.erase(change.id);
				}
			}
			Published();
		}

		void Mark(SitRules::Marks& a_marks, RE::FormID a_id, bool a_held, bool a_assisted, bool a_kept = false)
		{
			Apply(a_marks.Set(a_id, a_held, a_assisted, a_kept));
		}

		bool GettingOnOrOffMount(const RE::Actor* a_actor)
		{
			return a_actor->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kGettingOnOffMount);
		}

		// Its sit/sleep state as furniture goes: a rider's (the saddle's) is none.
		SitState StateOf(const RE::Actor* a_actor)
		{
			const auto state = a_actor ? a_actor->AsActorState() : nullptr;
			if (!state || a_actor->IsOnMount() || GettingOnOrOffMount(a_actor)) {
				return SitState::kNormal;
			}
			return SitRules::StateOf(static_cast<std::uint32_t>(std::to_underlying(state->GetSitSleepState())));
		}

		RE::NiPointer<RE::TESObjectREFR> OccupiedBy(RE::Actor* a_actor)
		{
			if (!a_actor || a_actor->IsOnMount()) {
				return {};
			}
			const auto ref = a_actor->GetOccupiedFurniture().get();
			if (!ref || ref.get() == a_actor) {
				return {};
			}
			return ref;
		}

		std::uint32_t MarkerOf(RE::Actor* a_actor)
		{
			const auto process = a_actor ? a_actor->GetActorRuntimeData().currentProcess : nullptr;
			const auto middleHigh = process ? process->middleHigh : nullptr;
			return middleHigh ? middleHigh->currentFurnitureMarkerID : Protocol::NO_MARKER;
		}

		const RE::TESFurniture* FurnitureBase(const RE::TESObjectREFR* a_ref)
		{
			const auto base = a_ref ? a_ref->GetBaseObject() : nullptr;
			return base ? base->As<RE::TESFurniture>() : nullptr;
		}

		std::uint32_t Markers(RE::TESObjectREFR* a_ref)
		{
			const auto root = a_ref ? a_ref->Get3D() : nullptr;
			return root ? RE::BSFurnitureMarkerNode::GetNumFurnitureMarkers(root) : 0;
		}

		// Whether nobody but a_actor is at that marker, as the engine keeps who is on the reference (ExtraUsedMarkers), read by
		// its own function under the reference's lock: +2FF140 as its Sit package asks it (+485A50); true: those in it only,
		// not one an NPC on its way has reserved.
		bool MarkerFree(RE::TESObjectREFR* a_furniture, std::uint32_t a_marker, const RE::Actor* a_actor)
		{
			using By = RE::ObjectRefHandle* (*)(RE::TESObjectREFR*, RE::ObjectRefHandle*, std::uint32_t, bool);
			static REL::Relocation<By> whoIsAt{ REL::RelocationID(19763, 20158) };  // +2FF140; SE +2A5350
			RE::ObjectRefHandle handle;
			whoIsAt(a_furniture, &handle, a_marker, true);
			const auto by = handle.get();
			return !by || by.get() == a_actor;
		}

		// A marker of that furniture the actor may use, as the engine's Sit package picks one (+485A50): -1 when none is.
		std::int32_t FreeMarker(RE::TESObjectREFR* a_furniture, RE::Actor* a_actor)
		{
			using Free = std::int32_t (*)(RE::TESObjectREFR*, RE::Actor*, bool);
			static REL::Relocation<Free> free{ REL::RelocationID(19767, 20162) };  // +2FF700; SE +2A5910
			return free(a_furniture, a_actor, true);
		}

		// How often this game has put each actor in a seat (PutIn), for describe: seated from standing in one step is right
		// only then (specs/tla/BodyTable.tla, PutSteps). Never set back. Main thread, as PutIn and describe are.
		std::unordered_map<RE::FormID, std::uint32_t> seatPuts;

		// The actor put in that furniture at that marker now, by the engine's own call: the marker taken for it (+2FF270),
		// the furniture's action started at its end, the sit state sitting or sleeping (+7246A0) and the actor at the
		// marker (+6790A0); out again (+6D2A40) if the action is refused. The engine's Sit package started at once does the
		// same (+485A50). Activating the furniture is the player's way only: TESFurniture::Activate (+26F340, SE +21A4B0)
		// answers no at once to anyone else, so ActivateRef and the console's activate never sat a stand-in.
		bool PutIn(RE::Actor* a_actor, RE::TESObjectREFR* a_furniture, std::uint32_t a_marker)
		{
			using Put = bool (*)(RE::Actor*, RE::TESObjectREFR*, std::uint32_t);
			static REL::Relocation<Put> put{ REL::RelocationID(36334, 37324) };  // +678B10; SE +5D5870
			++seatPuts[a_actor->GetFormID()];
			return put(a_actor, a_furniture, a_marker);
		}

		// The engine's own animated getting up started, by the procedure its AI gets up with when it is done sitting: the
		// furniture's action performed at the seat, then want-to-stand or want-to-wake through the process's setter
		// (+7246A0, which also starts its 15 s limit); the exit clip's end event makes the state normal and frees the
		// furniture (+7CD1F0). Out at once (+6D2A40) if the action is refused. Not Actor::StopInteractingQuick(false), which
		// is how the engine gets up a seated actor that is hit (+6CCC50): it marks the interaction quick (+725B00), and the
		// game's idles then pick a chair's quick exits (IsExitingInteractionQuick, +33DC70): the same clips at twice the speed.
		void GetUp(RE::Actor* a_actor)
		{
			using Procedure = bool (*)(RE::AIProcess*, RE::Actor*);
			static REL::Relocation<Procedure> getUp{ REL::RelocationID(38835, 39865) };  // +722E10; SE +67CA00
			if (const auto process = a_actor->GetActorRuntimeData().currentProcess) {
				getUp(process, a_actor);
			}
		}

		// ---- ours ----

		SitRules::Own ReadOwn(RE::Actor* a_actor)
		{
			SitRules::Own own;
			own.state = StateOf(a_actor);
			own.onMount = a_actor->IsOnMount() || GettingOnOrOffMount(a_actor);
			if (const auto ref = OccupiedBy(a_actor)) {
				own.found = true;
				own.ref = ref->GetFormID();
				own.runtimeRef = FormIds::IsRuntime(own.ref);
				if (const auto furniture = FurnitureBase(ref.get())) {
					own.furniture = true;
					own.base = furniture->GetFormID();
					own.flags = furniture->furnFlags.underlying();
					own.benchType = furniture->workBenchData.benchType.underlying();
				}
				const auto at = ref->GetPosition();
				own.x = at.x;
				own.y = at.y;
				own.z = at.z;
				own.marker = MarkerOf(a_actor);
			}
			return own;
		}

		// What our player and each NPC we run is in now (none listed: in nothing).
		std::map<Rider, Protocol::Sit> OursNow()
		{
			std::map<Rider, Protocol::Sit> out;
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				if (const auto sit = SitRules::Tell(ReadOwn(player))) {
					out[Rider{ ourId, {} }] = *sit;
				}
			}
			for (const auto& [npc, actor] : NpcSync::RunActors()) {
				if (const auto sit = SitRules::Tell(ReadOwn(actor.get()))) {
					out[Rider{ 0, npc }] = *sit;
				}
			}
			return out;
		}

		void SendOurs(const SendFn& a_send)
		{
			auto changes = said.Changes(OursNow());
			for (std::size_t first = 0; first < changes.size(); first += Protocol::MAX_SITS) {
				Protocol::Sits msg;
				const auto     end = (std::min)(changes.size(), first + Protocol::MAX_SITS);
				msg.sits.assign(changes.begin() + static_cast<std::ptrdiff_t>(first), changes.begin() + static_cast<std::ptrdiff_t>(end));
				counts.sent += msg.sits.size();
				for (const auto& sit : msg.sits) {
					if (sit.player != 0) {
						if (sit.on) {
							logs::info("Furniture: our player is in {:08X} (base {:08X}, {}, marker {})", sit.furniture, sit.base, SitRules::KindName(sit.kind), sit.marker);
						} else {
							logs::info("Furniture: our player got up");
						}
					}
				}
				a_send(Protocol::Encode(msg), true);
			}
		}

		// ---- theirs ----

		// The actor that shows them here: a friend's stand-in, or the copy of an NPC another game runs (none for one we
		// run: our own AI has it).
		RE::NiPointer<RE::Actor> ActorFor(const Rider& a_rider)
		{
			if (a_rider.player != 0) {
				return RemotePlayers::StandInOf(a_rider.player);
			}
			const auto runner = NpcSync::RunnerOf(a_rider.npc);
			if (runner == 0 || runner == ourId) {
				return {};
			}
			return NpcSync::ActorOf(a_rider.npc);
		}

		bool StillBelieved(const Rider& a_rider, const Wanted& a_wanted)
		{
			if (a_rider.player != 0) {
				return true;
			}
			const auto runner = NpcSync::RunnerOf(a_rider.npc);
			return runner != 0 && runner != ourId && (a_wanted.sender == 0 || a_wanted.sender == runner);
		}

		// The furniture here that the sit names, near a_actor: the reference when this game has it, else one of that base
		// where it stands (SitRules::Pick). Looked for only when the actor is within 2 x HOLD_RADIUS of where it stands.
		// The reference named is a lookup; one found before is kept while it is usable there; only else is the cell
		// walked for one of that base, at most once a second (SitRules::RESCAN_EVERY).
		RE::NiPointer<RE::TESObjectREFR> Find(Wanted& a_wanted, RE::Actor* a_actor, Clock::time_point a_now)
		{
			const auto&        sit = a_wanted.sit;
			const RE::NiPoint3 at{ sit.x, sit.y, sit.z };
			if (Distance(a_actor->GetPosition(), at) > 2.0f * SitRules::HOLD_RADIUS) {
				return {};
			}
			std::vector<SitRules::Candidate>                        candidates;
			std::map<RE::FormID, RE::NiPointer<RE::TESObjectREFR>> refs;
			const auto add = [&](RE::TESObjectREFR* a_ref) {
				if (!a_ref || refs.contains(a_ref->GetFormID())) {
					return;
				}
				const auto furniture = FurnitureBase(a_ref);
				const auto pos = a_ref->GetPosition();
				candidates.push_back({ .id = a_ref->GetFormID(),
					.base = furniture ? furniture->GetFormID() : 0,
					.x = pos.x,
					.y = pos.y,
					.z = pos.z,
					.usable = furniture && !a_ref->IsDisabled() && !a_ref->IsDeleted() });
				refs.emplace(a_ref->GetFormID(), RE::NiPointer<RE::TESObjectREFR>{ a_ref });
			};
			const auto pickOf = [&]() {
				const auto pick = SitRules::Pick(sit, candidates);
				return pick ? refs[*pick] : RE::NiPointer<RE::TESObjectREFR>{};
			};
			const auto restart = [&]() {
				candidates.clear();
				refs.clear();
			};
			// The reference named, when this game has it: no walk.
			if (sit.furniture != 0) {
				add(RE::TESForm::LookupByID<RE::TESObjectREFR>(sit.furniture));
				if (auto named = pickOf()) {
					return named;
				}
			}
			// The one found before, while it is there and usable, of that base and where they said.
			if (const auto before = a_wanted.cached.get()) {
				restart();
				add(before.get());
				if (auto kept = pickOf()) {
					return kept;
				}
				a_wanted.cached = {};
			}
			if (sit.base == 0 || !SitRules::ScanDue(a_wanted.lastScan, a_now)) {
				return {};
			}
			a_wanted.lastScan = a_now;
			++counts.scans;
			restart();
			if (const auto tes = RE::TES::GetSingleton()) {
				const float radius = Distance(a_actor->GetPosition(), at) + SitRules::MATCH_RADIUS;
				tes->ForEachReferenceInRange(a_actor, radius, [&](RE::TESObjectREFR* a_ref) {
					if (a_ref && a_ref->GetBaseObject() && a_ref->GetBaseObject()->GetFormID() == sit.base) {
						add(a_ref);
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			auto found = pickOf();
			if (found) {
				a_wanted.cached = found->GetHandle();
			}
			return found;
		}

		void Tend(const Rider& a_rider, Wanted& a_wanted, Clock::time_point a_now)
		{
			const auto actor = ActorFor(a_rider);
			const auto believed = StillBelieved(a_rider, a_wanted);
			const RE::FormID id = actor ? actor->GetFormID() : 0;
			// An NPC's sit said by a game that runs it no more: kept as it is a moment, for its new runner to say it.
			a_wanted.held = a_rider.player == 0 && a_wanted.sit.on && a_wanted.handover.Holds(!believed, a_now);
			if (!actor) {
				// No actor shows it here (its friend left, its runner went): the one that did is let go of, none is held.
				a_wanted.readySince.reset();
				Mark(a_wanted.marks, 0, false, false);
				return;
			}
			if (a_wanted.held) {
				// Kept where it is (held as it was, when it is the same actor), but the engine's full update no longer runs
				// for it: its new runner says what comes next.
				a_wanted.readySince.reset();
				const bool same = a_wanted.marks.Id() == id;
				Mark(a_wanted.marks, id, same && a_wanted.marks.Holding(), false, same && a_wanted.marks.Keeping());
				return;
			}
			const bool saidIn = a_wanted.sit.on && believed;
			auto       furniture = saidIn ? Find(a_wanted, actor.get(), a_now) : RE::NiPointer<RE::TESObjectREFR>{};
			a_wanted.found = furniture ? furniture->GetFormID() : 0;
			if (saidIn && !furniture && !a_wanted.saidLacked) {
				a_wanted.saidLacked = true;
				++counts.lacked;
				logs::info("Furniture: {} is in {:08X} (base {:08X}), which this game has not got near it: shown standing by it", RiderText(a_rider), a_wanted.sit.furniture,
					a_wanted.sit.base);
			}
			const SitState state = StateOf(actor.get());
			const auto     occupies = OccupiedBy(actor.get());
			// Its place in it: the one they said when it is free here, else another; all of them somebody else's (our player,
			// an NPC, another friend): theirs waits beside it until one is free.
			a_wanted.taken = false;
			std::optional<std::uint32_t> place;
			if (furniture && furniture->Is3DLoaded()) {
				const auto marker = a_wanted.sit.marker;
				place = SitRules::PutMarker(marker, Markers(furniture.get()), MarkerFree(furniture.get(), marker, actor.get()), FreeMarker(furniture.get(), actor.get()));
				a_wanted.taken = SitRules::Taken(occupies && occupies.get() == furniture.get() && state != SitState::kNormal, place);
				if (a_wanted.taken) {
					if (!std::exchange(a_wanted.saidTaken, true)) {
						++counts.taken;
						logs::info("Furniture: {} is in {:08X}, where every place is taken here: shown standing by it until one is free", RiderText(a_rider), furniture->GetFormID());
					}
					furniture.reset();
				}
			}
			const RE::NiPoint3 spot{ a_wanted.sit.x, a_wanted.sit.y, a_wanted.sit.z };
			a_wanted.dist = furniture ? Distance(actor->GetPosition(), furniture->GetPosition()) : Distance(actor->GetPosition(), spot);
			a_wanted.nearBy = a_wanted.dist <= SitRules::HOLD_RADIUS;
			const bool ready = furniture && a_wanted.nearBy && actor->Is3DLoaded() && furniture->Is3DLoaded() && !actor->IsDead();
			if (ready) {
				a_wanted.readySince = a_wanted.readySince.value_or(a_now);
			} else {
				a_wanted.readySince.reset();
			}
			SitRules::SeatFacts facts;
			facts.actor = id;
			facts.wanted = furniture != nullptr;
			facts.ready = ready && a_now - *a_wanted.readySince >= SitRules::READY_AFTER;
			facts.state = state;
			facts.inWanted = occupies && furniture && occupies.get() == furniture.get();
			facts.inOther = occupies && !facts.inWanted;
			a_wanted.state = static_cast<std::uint32_t>(state);
			a_wanted.occupies = occupies ? occupies->GetFormID() : 0;
			a_wanted.inWanted = facts.inWanted;
			a_wanted.inOther = facts.inOther;
			const auto act = a_wanted.seat.Step(facts, a_now);
			switch (act) {
			case SitRules::Act::kPut:
				{
					const auto before = PutReadings(actor.get(), furniture.get());
					const auto said = a_wanted.sit.marker;
					if (!place) {
						break;  // ready means the furniture's 3D is here, and wanted that a place is free: never
					}
					++counts.puts;
					// Kept before it is in: its process's part of the AI runs on other threads and may ask for its get-up at once.
					Mark(a_wanted.marks, id, true, a_wanted.seat.Assist(), true);
					const bool took = PutIn(actor.get(), furniture.get(), *place);
					counts.putsTaken += took ? 1 : 0;
					logs::info("Furniture: {} is put in {:08X} ({}) at marker {} (said {}): taken={} sitState={} (before: {})", RiderText(a_rider), furniture->GetFormID(),
						SitRules::KindName(a_wanted.sit.kind), *place, said, took ? 1 : 0, static_cast<std::uint32_t>(StateOf(actor.get())), before);
				}
				break;
			case SitRules::Act::kStand:
				++counts.stands;
				logs::info("Furniture: {} gets up from {:08X}", RiderText(a_rider), a_wanted.occupies);
				{
					// Started in its own update (BeforeUpdate), on the thread that updates it: never from here.
					std::scoped_lock l{ setLock };
					standIds.insert(id);
					Published();
				}
				break;
			case SitRules::Act::kQuick:
				++counts.quicks;
				{
					// What +6D2A40 needs to get it out: a process (+0xF8), a middle-high one (+7246A0), and no interaction
					// on it (extra data 0xA9: then it ends only that).
					const auto process = actor->GetActorRuntimeData().currentProcess;
					logs::info("Furniture: {} out of {:08X} at once (state {}, try {}, process={} middleHigh={} interaction={})", RiderText(a_rider), a_wanted.occupies,
						a_wanted.state, a_wanted.seat.Quicks(), process ? 1 : 0, process && process->middleHigh ? 1 : 0,
						actor->extraList.HasType(RE::ExtraDataType::kInteraction) ? 1 : 0);
				}
				actor->StopInteractingQuick(true);
				break;
			case SitRules::Act::kFree:
				// The engine's ways out did not get it out: let go of, so it is placed where its friend or runner is (the
				// update hooks place an actor not held), and out of its furniture in its own update (BeforeUpdate).
				++counts.frees;
				if (facts.wanted && facts.inWanted && a_wanted.seat.GivenUp()) {
					// Stalled getting in, round after round (SitRules::Seat: state 2 never moved on to 3).
					logs::info("Furniture: {} stalled getting in {:08X} in {} rounds (state {}): let go of, no more tries until its sit changes", RiderText(a_rider),
						a_wanted.occupies, SitRules::MAX_ROUNDS, a_wanted.state);
				} else {
					logs::info("Furniture: {} still in {:08X} after {} tries at once (state {}): let go of, placed where it is said to be", RiderText(a_rider), a_wanted.occupies,
						SitRules::QUICK_MAX, a_wanted.state);
				}
				{
					std::scoped_lock l{ setLock };
					standIds.erase(id);
					freeIds.insert(id);
					Published();
				}
				break;
			default:
				break;
			}
			a_wanted.markerHere = a_wanted.seat.Seated() ? MarkerOf(actor.get()) : Protocol::NO_MARKER;
			Mark(a_wanted.marks, id, SitRules::Held(saidIn, a_wanted.nearBy, state, SitRules::Occupying(facts.inWanted, facts.inOther, state), a_wanted.seat.Freed()),
				a_wanted.seat.Assist(), SitRules::KeepsSeat(facts.wanted, facts.ready, a_wanted.seat.Freed()));
		}

		// The actor's own get-up (Actor's vtable slot 0xDE, 222: +691370; SE the same slot, +5EC540): every way its AI has out
		// of a seat but the quick stop. It gives the actor a get-up package, which its process plays two frames later. Ours
		// (kStand: +722E10) does not come through here. Any thread.
		constexpr std::size_t GET_UP_INDEX = 0xDE;
		using GetUpFn = void (*)(RE::Actor*);
		GetUpFn originalGetUp = nullptr;

		void GetUpHook(RE::Actor* a_actor)
		{
			if (a_actor && anyKept.load(std::memory_order_acquire)) {
				bool kept = false;
				{
					std::scoped_lock l{ setLock };
					kept = keptIds.contains(a_actor->GetFormID());
				}
				const auto state = kept ? a_actor->AsActorState() : nullptr;
				if (state && SitRules::RefusesGetUp(kept, SitRules::GettingUp(StateOf(a_actor)), a_actor->IsDead(), state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal, a_actor->IsInKillMove())) {
					getUpsRefused.fetch_add(1, std::memory_order_relaxed);
					const auto from = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - REL::Module::get().base();
					bool       say = false;
					{
						std::scoped_lock l{ setLock };
						++refusedIds[a_actor->GetFormID()];
						say = refusalsSaid.size() < REFUSALS_SAID && refusalsSaid.emplace(a_actor->GetFormID(), from).second;
					}
					// Whose it was: the caller's place in the game and the package the actor is on.
					if (say) {
						const auto process = a_actor->GetActorRuntimeData().currentProcess;
						const auto package = process ? process->currentPackage.package : nullptr;
						logs::info("Furniture: {:08X} kept in its seat: its own AI would get it up (from game+{:X}, package {:08X} type {}, sitState={})", a_actor->GetFormID(),
							from, package ? package->GetFormID() : 0,
							package ? static_cast<int>(std::to_underlying(package->packData.packType.get())) : -1, static_cast<std::uint32_t>(StateOf(a_actor)));
					}
					return;
				}
			}
			originalGetUp(a_actor);
		}

		void HookGetUp()
		{
			static bool tried = false;
			if (std::exchange(tried, true)) {
				return;
			}
			REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_Character[0] };
			if (!VtableHook::Slot(vtable.address(), GET_UP_INDEX, &GetUpHook, originalGetUp, "Furniture", "Character get-up")) {
				logs::warn("Furniture: a stand-in's own AI may get it out of its seat");
			}
		}

		// An actor's sit state made normal as the engine's own exit handler does it (+7CD1F0; SE +721590): through its
		// process's setter while it has a middle-high process (+7246A0: state 0 sends the furniture's exit event, frees the
		// marker and the furniture named, and writes the state), else through ActorState's own setter alone (+6C2CC0, vtable
		// slot 0x14; SE the same slot). The setter frees the furniture only from a sit state and with a character controller
		// (+7246A0's +71FEC0 is behind both), so furniture still named after it is let go of by +71FEC0 itself, the step
		// +6D2A40 takes right after the setter: it gives the marker back (+2FF270) and clears the process's furniture.
		void SitStateNormal(RE::Actor* a_actor)
		{
			const auto actorState = a_actor->AsActorState();
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			if (!SitRules::ProcessSets(process != nullptr, process && process->middleHigh)) {
				actorState->DoSetSitSleepState(RE::SIT_SLEEP_STATE::kNormal);
				return;
			}
			using SetState = void (*)(RE::AIProcess*, RE::Actor*, RE::SIT_SLEEP_STATE, const RE::ObjectRefHandle*, std::uint32_t);
			static REL::Relocation<SetState> setState{ REL::RelocationID(38871, 39912) };  // +7246A0; SE +67E450
			using LeaveFurniture = void (*)(RE::AIProcess*, RE::Actor*);
			static REL::Relocation<LeaveFurniture> leaveFurniture{ REL::RelocationID(38773, 39798) };  // +71FEC0; SE +679C10
			const RE::ObjectRefHandle none;
			setState(process, a_actor, RE::SIT_SLEEP_STATE::kNormal, &none, static_cast<std::uint32_t>(-1));
			if (OccupiedBy(a_actor)) {
				leaveFurniture(process, a_actor);
			}
		}

		// Out of its furniture now, the furniture free for others: the engine's quick stop (+6D2A40), then, when that left
		// it in (an interaction on it: +6D2A40 ends only that, +78CCE0), what the quick stop would have done. Never one on a
		// mount: OccupiedBy and StateOf say none of it. True when the quick stop alone did not do it.
		bool OutNow(RE::Actor* a_actor)
		{
			const auto in = [&] { return OccupiedBy(a_actor) || StateOf(a_actor) != SitState::kNormal; };
			if (!in()) {
				return false;
			}
			// engine-direct: the engine's own way out at once, as its Disable +2F2D70 and death +6A9E50 take an actor out, +6D2A40
			a_actor->StopInteractingQuick(true);
			if (!in()) {
				return false;
			}
			SitStateNormal(a_actor);
			return true;
		}

		// An actor let go of (SitRules::Act::kFree), in its own update on the thread that updates it: out now (OutNow: from
		// the tick the quick stop may have met the actor's update writing the same word), and its graph back to its default
		// state (the event the engine's furniture play leaves it waiting in otherwise), so it walks where it is placed.
		void FreeHere(RE::Actor* a_actor)
		{
			const auto actorState = a_actor->AsActorState();
			if (!actorState || a_actor->IsOnMount() || GettingOnOrOffMount(a_actor)) {
				return;
			}
			if (OutNow(a_actor)) {
				freesForced.fetch_add(1, std::memory_order_relaxed);
			}
			static const RE::BSFixedString defaultState{ "IdleForceDefaultState" };
			a_actor->NotifyAnimationGraph(defaultState);
			freesWritten.fetch_add(1, std::memory_order_relaxed);
		}

		void Forget(Wanted& a_wanted)
		{
			if (const auto change = a_wanted.marks.Drop()) {
				Apply({ *change });
			}
		}

		// ---- `sit find` and `sit off` ----

		std::optional<Protocol::SitKind> KindNamed(std::string_view a_name)
		{
			for (std::uint8_t i = 0; i < Protocol::SIT_KIND_COUNT; ++i) {
				const auto kind = static_cast<Protocol::SitKind>(i);
				if (SitRules::KindName(kind) == a_name) {
					return kind;
				}
			}
			return std::nullopt;
		}

		// Every furniture reference an actor here is in (ours, NPCs', stand-ins').
		std::unordered_set<RE::FormID> InUse()
		{
			std::unordered_set<RE::FormID> out;
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				if (const auto ref = OccupiedBy(player)) {
					out.insert(ref->GetFormID());
				}
			}
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
					for (const auto& handle : *handles) {
						if (const auto actor = handle.get()) {
							if (const auto ref = OccupiedBy(actor.get())) {
								out.insert(ref->GetFormID());
							}
						}
					}
				}
			}
			return out;
		}

		std::string Find(std::string_view a_kind, float a_radius, bool a_markers)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto tes = RE::TES::GetSingleton();
			// station: a work spot that opens a crafting menu (a bench type), the only kind a player uses with no tool.
			const bool station = a_kind == "station";
			// bench: a seat with a place for more than one.
			const bool bench = a_kind == "bench";
			const auto kind = station ? std::optional{ Protocol::SitKind::kWork } : bench ? std::optional{ Protocol::SitKind::kSit } : KindNamed(a_kind);
			if (!player || !tes || (!kind && a_kind != "any")) {
				return "usage: sit find <sit|bench|sleep|lean|work|station|perch|any> [radius] [markers]";
			}
			const auto                       inUse = InUse();
			const auto                       at = player->GetPosition();
			RE::NiPointer<RE::TESObjectREFR> best;
			float                            bestDistance = a_radius;
			tes->ForEachReferenceInRange(player, a_radius, [&](RE::TESObjectREFR* a_ref) {
				const auto furniture = FurnitureBase(a_ref);
				if (!furniture || a_ref->IsDisabled() || a_ref->IsDeleted() || !a_ref->Is3DLoaded() || inUse.contains(a_ref->GetFormID())) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				// An invisible marker (an idle spot only NPCs use: most lean spots) is not one a player can see or use: found only
				// with `markers` (the rig's NPC legs).
				if ((!a_markers && (furniture->formFlags & RE::TESFurniture::RecordFlags::kIsMarker) != 0) || Markers(a_ref) == 0) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const auto itsKind = SitRules::KindOf(SitState::kNormal, furniture->furnFlags.underlying(), furniture->workBenchData.benchType.underlying());
				if ((kind && itsKind != *kind) || (station && !SitRules::IsStation(furniture->workBenchData.benchType.underlying())) ||
					(bench && Markers(a_ref) < 2)) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const float d = Distance(a_ref->GetPosition(), at);
				if (d <= bestDistance) {
					bestDistance = d;
					best = RE::NiPointer<RE::TESObjectREFR>{ a_ref };
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			if (!best) {
				return "furniture none";
			}
			const auto furniture = FurnitureBase(best.get());
			const auto pick = RE::CrosshairPickData::GetSingleton();
			const auto target = pick ? pick->GetActiveTarget().get() : RE::NiPointer<RE::TESObjectREFR>{};
			const auto pos = best->GetPosition();
			const auto itsKind = SitRules::KindOf(SitState::kNormal, furniture->furnFlags.underlying(), furniture->workBenchData.benchType.underlying());
			return std::format("furniture id={:08X} base={:08X} kind={} bench={} markers={} dist={:.0f} x={:.0f} y={:.0f} z={:.0f} aimed={}", best->GetFormID(), furniture->GetFormID(),
				SitRules::KindName(itsKind), furniture->workBenchData.benchType.underlying(), Markers(best.get()), bestDistance, pos.x, pos.y, pos.z,
				target && target.get() == best.get() ? 1 : 0);
		}

		// `sit marks <id>`: the places taken in a furniture reference, as the engine keeps them on it (its extra data
		// ExtraUsedMarkers, which +2FF270 adds a marker's taker to and removes it from): none once it is free.
		std::string Marks(std::string_view a_id)
		{
			const auto id = FormsCommand::ParseHex(a_id);
			const auto ref = id ? RE::TESForm::LookupByID<RE::TESObjectREFR>(*id) : nullptr;
			if (!ref || !FurnitureBase(ref)) {
				return "usage: sit marks <furniture reference's form id>";
			}
			const auto  used = ref->extraList.GetByType<RE::ExtraUsedMarkers>();
			std::string by;
			if (used) {
				for (const auto& marker : used->usedMarkers) {
					const auto actor = marker.actorinMarker.get();
					by += std::format("{}{}:{:08X}", by.empty() ? "" : ",", marker.markerID, actor ? actor->GetFormID() : 0u);
				}
			}
			return std::format("marks id={:08X} markers={} taken={} by={}", *id, Markers(ref), used ? used->usedMarkers.size() : 0, by.empty() ? "-" : by);
		}

		// `sit off <id>`: an NPC this game runs gets up (set-up for the rig's NPC legs). Refused for any other actor: a
		// stand-in or a copy follows its own game's word.
		std::string Off(std::string_view a_id)
		{
			const auto id = FormsCommand::ParseHex(a_id);
			if (!id) {
				return "usage: sit off <form id>";
			}
			for (const auto& [npc, actor] : NpcSync::RunActors()) {
				if (actor->GetFormID() != *id) {
					continue;
				}
				if (!OccupiedBy(actor.get()) && StateOf(actor.get()) == SitState::kNormal) {
					return std::format("off: {:08X} is in no furniture", *id);
				}
				actor->StopInteractingQuick(true);
				logs::info("Furniture: the developer channel gets {} ({:08X}) up", KeyText(npc), *id);
				return std::format("off: {:08X}", *id);
			}
			return std::format("off: {:08X} is no NPC this game runs", *id);
		}

		std::string Ours()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return "ours none";
			}
			const auto own = ReadOwn(player);
			const auto sit = SitRules::Tell(own);
			return std::format("ours in={} state={} furn={:08X} base={:08X} kind={} marker={} said={} sent={}", sit ? 1 : 0, static_cast<std::uint32_t>(own.state), own.ref, own.base,
				sit ? SitRules::KindName(sit->kind) : std::string_view{ "-" }, own.marker, said.Count(), counts.sent);
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		HookGetUp();
		ourId = a_ourId;
		active = true;
		said.Clear();
		wanted.clear();
	}

	void Frame(const SendFn& a_send)
	{
		if (!active) {
			return;
		}
		// An NPC handed to this game that another game said is in furniture is ours to say now: what it is in here goes
		// out, even nothing (its end), and its copy is let go of (our own AI has it now).
		for (auto it = wanted.begin(); it != wanted.end();) {
			if (it->first.player == 0 && NpcSync::RunnerOf(it->first.npc) == ourId) {
				if (it->second.sit.on) {
					said.HandedOver(it->first);
				}
				Forget(it->second);
				++counts.handedToUs;
				logs::info("Furniture: {} was handed to this game {}: said from here now", RiderText(it->first), it->second.sit.on ? "in furniture" : "up");
				it = wanted.erase(it);
			} else {
				++it;
			}
		}
		SendOurs(a_send);
		const auto now = Clock::now();
		for (auto it = wanted.begin(); it != wanted.end();) {
			Tend(it->first, it->second, now);
			// An end, once its actor is out of furniture (or not here), is forgotten.
			if (!it->second.sit.on && !it->second.marks.Holding() && !it->second.marks.Assisting()) {
				Forget(it->second);
				it = wanted.erase(it);
			} else {
				++it;
			}
		}
	}

	void Sits(const Protocol::Sits& a_msg)
	{
		if (!active) {
			return;
		}
		if (a_msg.full) {
			for (auto& [rider, want] : wanted) {
				want.sit.on = false;
			}
		}
		for (const auto& sit : a_msg.sits) {
			++counts.heard;
			if (sit.player == ourId) {
				continue;
			}
			const auto rider = sit.player != 0 ? Rider{ sit.player, {} } : Rider{ 0, sit.rider };
			const auto runner = sit.player != 0 ? 0 : NpcSync::RunnerOf(sit.rider);
			if (sit.player == 0 && runner == ourId) {
				continue;  // ours to say
			}
			// A player's only from that player, an NPC's only from the game that runs it now (as riding's).
			if (sit.player != 0 ? (a_msg.sender != 0 && a_msg.sender != sit.player) : (a_msg.sender != 0 && a_msg.sender != runner)) {
				++counts.notBelieved;
				continue;
			}
			auto&      want = wanted[rider];
			const bool other = want.sit.furniture != sit.furniture || want.sit.base != sit.base || want.sit.x != sit.x || want.sit.y != sit.y || want.sit.z != sit.z;
			if (other) {
				want.seat = {};
				want.saidLacked = false;
				want.saidTaken = false;
				want.cached = {};
				want.lastScan.reset();
			}
			want.sit = sit;
			want.sender = a_msg.sender;
			++want.heard;
		}
	}

	void Left(std::uint32_t a_playerId)
	{
		for (auto& [rider, want] : wanted) {
			if (rider.player == a_playerId || want.sender == a_playerId) {
				want.sit.on = false;
			}
		}
	}

	void Clear()
	{
		for (const auto& [rider, want] : wanted) {
			const auto actor = ActorFor(rider);
			if (actor) {
				OutNow(actor.get());
			}
		}
		wanted.clear();
		said.Clear();
		{
			std::scoped_lock l{ setLock };
			heldIds.clear();
			assistedIds.clear();
			standIds.clear();
			freeIds.clear();
			keptIds.clear();
			Published();
		}
		active = false;
		ourId = 0;
	}

	void ForgetWorld()
	{
		for (auto& [rider, want] : wanted) {
			want.seat = {};
			want.readySince.reset();
			want.marks = {};
			want.cached = {};
			want.lastScan.reset();
		}
		std::scoped_lock l{ setLock };
		heldIds.clear();
		assistedIds.clear();
		standIds.clear();
		freeIds.clear();
		keptIds.clear();
		Published();
	}

	void Release(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}
		if (OccupiedBy(a_actor) || StateOf(a_actor) != SitState::kNormal) {
			OutNow(a_actor);
			++counts.releases;
		}
		std::scoped_lock l{ setLock };
		heldIds.erase(a_actor->GetFormID());
		assistedIds.erase(a_actor->GetFormID());
		standIds.erase(a_actor->GetFormID());
		freeIds.erase(a_actor->GetFormID());
		keptIds.erase(a_actor->GetFormID());
		Published();
	}

	std::uint32_t SeatPuts(const RE::Actor* a_actor)
	{
		const auto it = a_actor ? seatPuts.find(a_actor->GetFormID()) : seatPuts.end();
		return it != seatPuts.end() ? it->second : 0;
	}

	std::uint32_t GetUpsRefused(const RE::Actor* a_actor)
	{
		std::scoped_lock l{ setLock };
		const auto       it = a_actor ? refusedIds.find(a_actor->GetFormID()) : refusedIds.end();
		return it != refusedIds.end() ? it->second : 0;
	}

	void BeforeUpdate(RE::Actor* a_actor)
	{
		if (!a_actor || (!anyStand.load(std::memory_order_acquire) && !anyFree.load(std::memory_order_acquire))) {
			return;
		}
		bool stand = false;
		bool letGo = false;
		{
			std::scoped_lock l{ setLock };
			stand = standIds.erase(a_actor->GetFormID()) != 0;
			letGo = freeIds.erase(a_actor->GetFormID()) != 0;
			if (!stand && !letGo) {
				return;
			}
			Published();
		}
		if (letGo) {
			FreeHere(a_actor);
			return;
		}
		const auto actorState = a_actor->AsActorState();
		if (!actorState || a_actor->IsOnMount() || GettingOnOrOffMount(a_actor)) {
			return;
		}
		const auto now = SitRules::StateOf(static_cast<std::uint32_t>(std::to_underlying(actorState->GetSitSleepState())));
		if (SitRules::StandState(now)) {
			GetUp(a_actor);
			standsWritten.fetch_add(1, std::memory_order_relaxed);
		}
	}

	bool Held(const RE::Actor* a_actor)
	{
		if (!a_actor || !anyHeld.load(std::memory_order_acquire)) {
			return false;
		}
		std::scoped_lock l{ setLock };
		return heldIds.contains(a_actor->GetFormID());
	}

	bool Assisted(const RE::Actor* a_actor)
	{
		if (!a_actor || !anyAssisted.load(std::memory_order_acquire)) {
			return false;
		}
		bool in = false;
		{
			std::scoped_lock l{ setLock };
			in = assistedIds.contains(a_actor->GetFormID());
		}
		if (in) {
			assistFrames.fetch_add(1, std::memory_order_relaxed);
		}
		return in;
	}

	bool EngineOwnsEvents(RE::Actor* a_actor)
	{
		const auto state = a_actor ? a_actor->AsActorState() : nullptr;
		if (!state) {
			return false;
		}
		const auto raw = SitRules::StateOf(static_cast<std::uint32_t>(std::to_underlying(state->GetSitSleepState())));
		if (!SitRules::EngineOwnsEvents(raw, a_actor->IsOnMount(), GettingOnOrOffMount(a_actor))) {
			return false;
		}
		eventsKept.fetch_add(1, std::memory_order_relaxed);
		return true;
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "find") {
			float radius = 3000.0f;
			if (words.size() > 2) {
				if (const auto number = DevLine::Number(words[2])) {
					radius = static_cast<float>(*number);
				}
			}
			return Find(words.size() > 1 ? std::string_view{ words[1] } : std::string_view{ "any" }, radius, words.size() > 3 && words[3] == "markers");
		}
		if (!words.empty() && words[0] == "marks") {
			return Marks(words.size() == 2 ? words[1] : std::string_view{});
		}
		if (!words.empty() && words[0] == "off") {
			return words.size() == 2 ? Off(words[1]) : "usage: sit off <form id>";
		}
		std::string out = Ours();
		for (const auto& [rider, sit] : said.Sits()) {
			if (rider.player == 0) {
				out += std::format(" | said npc={} furn={:08X} base={:08X} kind={}", KeyText(rider.npc), sit.furniture, sit.base, SitRules::KindName(sit.kind));
			}
		}
		for (const auto& [rider, want] : wanted) {
			const auto& sit = want.sit;
			out += std::format(
				" | sitter {} on={} kind={} furn={:08X} base={:08X} found={:08X} lacked={} taken={} near={} dist={:.0f} here={:08X} state={} occupies={:08X} inWanted={} inOther={} "
				"seated={} held={} assist={} rounds={} tried={} seatedBy={} givenUp={} stands={} quicks={} stalls={} freed={} frees={} marker={} markerHere={} sender={} handover={} heard={}",
				RiderText(rider), sit.on ? 1 : 0, SitRules::KindName(sit.kind), sit.furniture, sit.base, want.found, sit.on && want.found == 0 ? 1 : 0, want.taken ? 1 : 0,
				want.nearBy ? 1 : 0, want.dist, want.marks.Id(), want.state, want.occupies, want.inWanted ? 1 : 0, want.inOther ? 1 : 0, want.seat.Seated() ? 1 : 0,
				want.marks.Holding() ? 1 : 0, want.marks.Assisting() ? 1 : 0, want.seat.Rounds(), SitRules::ActName(want.seat.LastTried()), SitRules::ActName(want.seat.SeatedBy()),
				want.seat.GivenUp() ? 1 : 0, want.seat.Stands(), want.seat.Quicks(), want.seat.Stalls(), want.seat.Freed() ? 1 : 0, want.seat.Frees(), sit.marker, want.markerHere, want.sender, want.held ? 1 : 0, want.heard);
		}
		std::size_t heldNow = 0, assistedNow = 0, standsWaiting = 0, freesWaiting = 0;
		{
			std::scoped_lock l{ setLock };
			heldNow = heldIds.size();
			assistedNow = assistedIds.size();
			standsWaiting = standIds.size();
			freesWaiting = freeIds.size();
		}
		out += std::format(
			" | sits sent={} heard={} notBelieved={} lacked={} taken={} scans={} puts={} putsTaken={} stands={} standsWritten={} standsWaiting={} quicks={} frees={} "
			"freesWritten={} freesForced={} freesWaiting={} releases={} "
			"handedToUs={} heldNow={} assistedNow={} assistFrames={} eventsKept={} getUpsRefused={}",
			counts.sent, counts.heard, counts.notBelieved, counts.lacked, counts.taken, counts.scans, counts.puts, counts.putsTaken, counts.stands,
			standsWritten.load(std::memory_order_relaxed), standsWaiting, counts.quicks, counts.frees, freesWritten.load(std::memory_order_relaxed),
				freesForced.load(std::memory_order_relaxed), freesWaiting, counts.releases, counts.handedToUs, heldNow, assistedNow,
			assistFrames.load(std::memory_order_relaxed), eventsKept.load(std::memory_order_relaxed), getUpsRefused.load(std::memory_order_relaxed));
		return out;
	}
}
